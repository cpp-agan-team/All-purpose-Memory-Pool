#include "test_utils.hpp"

#include "universal_memory_pool/memory_pool.hpp"

#include <array>
#include <future>
#include <memory>
#include <thread>
#include <vector>

namespace {

void require_span_accounting_invariant(const ump::memory_pool_stats& stats,
                                       const char* message) {
    require(stats.span_total_blocks ==
                stats.span_live_blocks + stats.span_central_free_blocks +
                    stats.span_thread_cached_blocks + stats.span_remote_pending_blocks +
                    stats.span_quarantine_blocks + stats.span_uninitialized_blocks,
            message);
}

} // namespace

void memory_pool_multithread_same_thread_release_is_stable() {
    ump::memory_pool pool;
    constexpr int kThreads = 4;
    constexpr int kIterations = 1000;

    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    for (int thread = 0; thread < kThreads; ++thread) {
        workers.emplace_back([&pool] {
            for (int index = 0; index < kIterations; ++index) {
                void* ptr = pool.allocate(48);
                pool.deallocate(ptr);
            }
        });
    }

    for (auto& worker : workers) {
        worker.join();
    }

    const auto stats = pool.stats();
    require(stats.allocation_count == stats.deallocation_count,
            "multithread same-thread release should balance allocations");
    require(stats.current_bytes == 0, "current bytes should return to zero after joins");
}

void memory_pool_thread_cache_hit_miss_and_refill_are_observable() {
    ump::memory_pool pool;

    void* first = pool.allocate(24);
    pool.deallocate(first);
    void* second = pool.allocate(24);
    pool.deallocate(second);

    const auto stats = pool.stats();
    require(stats.thread_cache_misses >= 1, "first small allocation should miss thread cache");
    require(stats.thread_cache_refill_count >= 1, "miss should trigger refill");
    require(stats.thread_cache_hits >= 1, "second allocation should hit thread cache");
}

void memory_pool_thread_cache_limit_triggers_release_batch() {
    ump::pool_options options;
    options.thread_cache_limit = 128;
    ump::memory_pool pool(options);

    std::vector<void*> pointers;
    for (int index = 0; index < 64; ++index) {
        pointers.push_back(pool.allocate(48));
    }
    for (void* ptr : pointers) {
        pool.deallocate(ptr);
    }

    require(pool.stats().thread_cache_release_count > 0,
            "thread cache limit should trigger release batch");
}

void memory_pool_release_flushes_current_thread_cache_to_central() {
    ump::memory_pool pool;

    void* ptr = pool.allocate(24);
    pool.deallocate(ptr);
    pool.release();

    const auto before = pool.stats().central_cache_hits;
    void* next = pool.allocate(24);
    const auto after = pool.stats().central_cache_hits;
    pool.deallocate(next);

    require(after > before, "release should flush cached block to central cache for reuse");
}

void memory_pool_thread_cache_can_outlive_pool_destruction() {
    auto pool = std::make_unique<ump::memory_pool>();
    ump::memory_pool* raw_pool = pool.get();
    std::promise<bool> cache_ready;
    std::future<bool> cache_ready_done = cache_ready.get_future();
    std::promise<void> allow_thread_exit;
    std::future<void> thread_exit_allowed = allow_thread_exit.get_future();

    std::thread worker([raw_pool, &cache_ready, &thread_exit_allowed] {
        void* ptr = raw_pool->allocate(48);
        raw_pool->deallocate(ptr);
        cache_ready.set_value(ptr != nullptr);
        thread_exit_allowed.wait();
    });

    require(cache_ready_done.get(),
            "worker should create a thread-local cache before pool destruction");
    pool.reset();
    allow_thread_exit.set_value();
    worker.join();
}

void memory_pool_thread_cache_metadata_storage_survives_pool_destruction() {
    ump::pool_options options;
    options.thread_cache_limit = 1024 * 1024;
    auto pool = std::make_unique<ump::memory_pool>(options);
    ump::memory_pool* raw_pool = pool.get();
    std::promise<bool> cache_ready;
    std::future<bool> cache_ready_done = cache_ready.get_future();
    std::promise<void> allow_thread_exit;
    std::future<void> thread_exit_allowed = allow_thread_exit.get_future();

    std::thread worker([raw_pool, &cache_ready, &thread_exit_allowed] {
        constexpr std::array<std::size_t, 5> sizes{8, 24, 40, 96, 192};
        std::vector<void*> pointers;
        pointers.reserve(sizes.size() * 32);
        for (std::size_t size : sizes) {
            for (int index = 0; index < 32; ++index) {
                pointers.push_back(raw_pool->allocate(size));
            }
        }
        for (void* ptr : pointers) {
            raw_pool->deallocate(ptr);
        }
        cache_ready.set_value(!pointers.empty());
        thread_exit_allowed.wait();
    });

    require(cache_ready_done.get(),
            "worker should populate thread-local cache metadata before pool destruction");
    pool.reset();
    allow_thread_exit.set_value();
    worker.join();
}

void memory_pool_remote_free_drains_to_owner_thread_cache() {
    ump::memory_pool pool;
    std::promise<void*> pointer_ready;
    std::future<void*> pointer = pointer_ready.get_future();
    std::promise<void> released;
    std::future<void> released_done = released.get_future();
    bool reused_remote_block = false;

    std::thread owner([&] {
        std::vector<void*> live;
        live.reserve(64);
        for (int index = 0; index < 64; ++index) {
            live.push_back(pool.allocate(48));
        }

        void* remote_ptr = live.front();
        pointer_ready.set_value(remote_ptr);
        released_done.wait();

        void* next = pool.allocate(48);
        reused_remote_block = next == remote_ptr;
        pool.deallocate(next);

        for (std::size_t index = 1; index < live.size(); ++index) {
            pool.deallocate(live[index]);
        }
    });

    std::thread releaser([&] {
        void* ptr = pointer.get();
        pool.deallocate(ptr);
        released.set_value();
    });

    owner.join();
    releaser.join();

    const auto stats = pool.stats();
    require(reused_remote_block, "owner should reuse a drained remote free");
    require(stats.remote_free_count >= 1, "remote free should be counted");
    require(stats.remote_free_drained >= 1, "remote free drain should be counted");
    require(stats.current_bytes == 0, "remote free test should finish with no live bytes");
}

void memory_pool_abandoned_owner_remote_free_is_drained_to_central() {
    ump::memory_pool pool;
    std::promise<void*> pointer_ready;
    std::future<void*> pointer = pointer_ready.get_future();

    std::thread owner([&] {
        pointer_ready.set_value(pool.allocate(48));
    });
    owner.join();

    void* ptr = pointer.get();
    pool.deallocate(ptr);

    const auto before = pool.stats().central_cache_hits;
    void* next = pool.allocate(48);
    const auto after = pool.stats().central_cache_hits;
    pool.deallocate(next);

    const auto stats = pool.stats();
    require(stats.remote_free_count >= 1, "abandoned owner free should use remote path");
    require(stats.remote_free_drained >= 1, "abandoned owner queue should be drained");
    require(after > before, "drained abandoned remote free should be reusable by central cache");
    require(stats.current_bytes == 0, "abandoned owner test should finish with no live bytes");
}

void memory_pool_span_accounting_tracks_remote_pending_blocks() {
    ump::memory_pool pool;
    std::promise<void*> pointer_ready;
    std::future<void*> pointer = pointer_ready.get_future();
    std::promise<void> remote_free_done;
    std::future<void> remote_free = remote_free_done.get_future();
    std::promise<void> inspected;
    std::future<void> inspect_done = inspected.get_future();

    std::thread owner([&] {
        void* ptr = pool.allocate(48);
        pointer_ready.set_value(ptr);
        inspect_done.wait();

        void* reused = pool.allocate(48);
        pool.deallocate(reused);
    });

    std::thread releaser([&] {
        void* ptr = pointer.get();
        pool.deallocate(ptr);
        remote_free_done.set_value();
    });

    remote_free.wait();
    const auto pending = pool.stats();
    require(pending.span_live_blocks == 0,
            "remote free should remove the block from live span accounting");
    require(pending.span_remote_pending_blocks >= 1,
            "remote free should be visible as pending span accounting");
    require_span_accounting_invariant(pending,
                                      "span accounting should balance with remote pending");

    inspected.set_value();
    owner.join();
    releaser.join();

    const auto drained = pool.stats();
    require(drained.span_remote_pending_blocks == 0,
            "owner drain should clear remote pending span accounting");
    require_span_accounting_invariant(drained,
                                      "span accounting should balance after remote drain");
}
