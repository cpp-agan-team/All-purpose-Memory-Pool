#include "test_utils.hpp"

#include "universal_memory_pool/detail/metadata_allocator.hpp"
#include "universal_memory_pool/detail/metadata_stl_allocator.hpp"
#include "universal_memory_pool/memory_pool.hpp"
#include "universal_memory_pool/page_provider.hpp"

#include <array>
#include <cstring>
#include <cstdint>
#include <deque>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

class counting_page_provider final : public ump::page_provider {
public:
    explicit counting_page_provider(bool fail_reserve = false) : fail_reserve_(fail_reserve) {}

    [[nodiscard]] ump::page_allocation reserve(std::size_t size,
                                               std::size_t alignment) noexcept override {
        if (reserve_count < requested_sizes.size()) {
            requested_sizes[reserve_count] = size;
        }
        ++reserve_count;
        last_requested_size = size;
        last_requested_alignment = alignment;
        if (fail_reserve_) {
            return {};
        }

        ump::page_allocation allocation =
            ump::default_page_provider().reserve(size, alignment);
        reserved_bytes += allocation.size;
        return allocation;
    }

    [[nodiscard]] bool commit(void* ptr, std::size_t size) noexcept override {
        ++commit_count;
        return ump::default_page_provider().commit(ptr, size);
    }

    [[nodiscard]] bool decommit(void* ptr, std::size_t size) noexcept override {
        ++decommit_count;
        return ump::default_page_provider().decommit(ptr, size);
    }

    [[nodiscard]] bool reset(void* ptr, std::size_t size) noexcept override {
        ++reset_count;
        return ump::default_page_provider().reset(ptr, size);
    }

    void release(void* ptr, std::size_t size) noexcept override {
        ++release_count;
        released_bytes += size;
        ump::default_page_provider().release(ptr, size);
    }

    [[nodiscard]] std::size_t page_size() const noexcept override {
        return ump::default_page_provider().page_size();
    }

    [[nodiscard]] bool saw_reserve_size(std::size_t size) const noexcept {
        for (std::size_t index = 0; index < reserve_count && index < requested_sizes.size();
             ++index) {
            if (requested_sizes[index] == size) {
                return true;
            }
        }
        return false;
    }

    void set_fail_reserve(bool fail_reserve) noexcept {
        fail_reserve_ = fail_reserve;
    }

    std::size_t reserve_count = 0;
    std::size_t release_count = 0;
    std::size_t commit_count = 0;
    std::size_t decommit_count = 0;
    std::size_t reset_count = 0;
    std::size_t reserved_bytes = 0;
    std::size_t released_bytes = 0;
    std::size_t last_requested_size = 0;
    std::size_t last_requested_alignment = 0;
    std::array<std::size_t, 16> requested_sizes{};

private:
    bool fail_reserve_ = false;
};

void require_span_accounting_invariant(const ump::memory_pool_stats& stats,
                                       const char* message) {
    require(stats.span_total_blocks ==
                stats.span_live_blocks + stats.span_central_free_blocks +
                    stats.span_thread_cached_blocks + stats.span_remote_pending_blocks +
                    stats.span_quarantine_blocks + stats.span_uninitialized_blocks,
            message);
}

} // namespace

void memory_pool_small_allocation_reuses_size_class_block() {
    ump::memory_pool pool;
    void* first = pool.allocate(24);
    pool.deallocate(first);
    void* second = pool.allocate(24);

    require(first == second, "small allocation should reuse size class block");
    pool.deallocate(second);
}

void memory_pool_unsized_deallocate_uses_radix_metadata() {
    ump::memory_pool pool;
    void* ptr = pool.allocate(40);
    pool.deallocate(ptr);

    require(pool.stats().current_bytes == 0, "unsized deallocate should update current bytes");
    require(pool.stats().deallocation_count == 1, "unsized deallocate should be counted");
}

void memory_pool_large_allocation_uses_page_provider() {
    ump::memory_pool pool;
    void* ptr = pool.allocate(64 * 1024);
    require(ptr != nullptr, "large allocation should succeed");
    pool.deallocate(ptr);
    require(pool.stats().os_deallocations == 1, "large deallocation should release via OS path");
}

void memory_pool_central_bins_use_metadata_provider_on_construction() {
    counting_page_provider provider;
    {
        ump::pool_options options;
        options.provider = &provider;
        ump::memory_pool pool(options);

        require(provider.reserve_count >= 1,
                "central bin metadata should reserve through configured provider");
    }

    require(provider.release_count == provider.reserve_count,
            "central bin metadata chunks should release with pool destruction");
    require(provider.released_bytes == provider.reserved_bytes,
            "central bin metadata should release the same bytes it reserved");
}

void memory_pool_small_spans_use_configured_page_provider() {
    counting_page_provider provider;
    {
        ump::pool_options options;
        options.provider = &provider;
        options.enable_thread_cache = false;

        ump::memory_pool pool(options);
        void* ptr = pool.allocate(24);

        require(ptr != nullptr, "small allocation should succeed with custom provider");
        require(provider.reserve_count >= 2,
                "small allocation should reserve metadata and user span through provider");
        require(provider.last_requested_alignment >= alignof(std::max_align_t),
                "small span reserve should request at least default alignment");

        pool.deallocate(ptr);
        pool.trim();

        require(provider.release_count >= 1,
                "trim should release empty small span through provider");
    }

    require(provider.release_count == provider.reserve_count,
            "pool destruction should release user spans and metadata chunks");
    require(provider.released_bytes == provider.reserved_bytes,
            "provider should release the same reserved bytes for small span metadata");
}

void memory_pool_small_central_span_uses_configured_span_size() {
    counting_page_provider provider;
    ump::pool_options options;
    options.provider = &provider;
    options.enable_thread_cache = false;
    options.span_size = 4096;

    ump::memory_pool pool(options);
    const auto allocation = pool.allocate_at_least(24);

    require(allocation.ptr != nullptr, "small span-size allocation should succeed");
    require(provider.reserve_count >= 2,
            "small allocation should reserve metadata and configured span");
    require(provider.saw_reserve_size(options.span_size),
            "small central span should reserve the configured span size");

    const auto stats = pool.stats();
    const std::uint64_t expected_blocks = options.span_size / allocation.slot_size;
    require(stats.span_count == 1, "configured span-size allocation should create one span");
    require(stats.span_total_blocks == expected_blocks,
            "span block count should be derived from configured span size");
    require(stats.span_live_blocks == 1, "allocated block should be live");
    require(stats.span_central_free_blocks == 0,
            "lazy-carved span should not prepopulate the central free list");
    require(stats.span_uninitialized_blocks == expected_blocks - 1,
            "remaining configured span blocks should stay uninitialized until needed");
    require_span_accounting_invariant(stats,
                                      "configured span-size accounting should balance");

    pool.deallocate(allocation.ptr);
    pool.trim();
}

void memory_pool_release_flushes_cached_blocks_through_span_page_map() {
    ump::memory_pool pool;

    void* ptr = pool.allocate(24);
    require(ptr != nullptr, "span page map test allocation should succeed");
    pool.deallocate(ptr);

    pool.release();
    const auto after_release = pool.stats();
    require(after_release.span_thread_cached_blocks == 0,
            "release should flush cached blocks through span page map");
    require(after_release.span_central_free_blocks + after_release.span_uninitialized_blocks ==
                after_release.span_total_blocks,
            "span page map return should make every carved or uninitialized block releasable");
    require_span_accounting_invariant(after_release,
                                      "span page map release accounting should balance");

    pool.trim();
    const auto after_trim = pool.stats();
    require(after_trim.span_count == 0,
            "trim should release spans returned through span page map");
}

void memory_pool_options_min_slot_size_and_cache_alignment_are_honored() {
    ump::pool_options options;
    options.min_slot_size = 128;
    options.cache_aligned = true;

    ump::memory_pool pool(options);
    const auto allocation = pool.allocate_at_least(24);

    require(allocation.ptr != nullptr,
            "min slot/cache aligned options test allocation should succeed");
    require(reinterpret_cast<std::uintptr_t>(allocation.ptr) % 64 == 0,
            "cache_aligned option should raise default allocation alignment");
    require(allocation.slot_size >= 128,
            "min_slot_size should raise internal small-object slot size");

    pool.deallocate(allocation.ptr);
}

void memory_pool_central_cache_limit_releases_empty_spans() {
    counting_page_provider provider;
    ump::pool_options options;
    options.provider = &provider;
    options.enable_thread_cache = false;
    options.central_cache_limit = 0;
    options.purge = ump::purge_policy::lazy;

    ump::memory_pool pool(options);
    void* ptr = pool.allocate(24);
    require(ptr != nullptr, "central cache limit setup allocation should succeed");

    const std::size_t release_before = provider.release_count;
    pool.deallocate(ptr);
    const auto stats = pool.stats();

    require(provider.release_count > release_before,
            "central_cache_limit should release empty central spans over the limit");
    require(stats.span_count == 0,
            "central_cache_limit release should erase empty span accounting");
}

void memory_pool_enable_stats_false_suppresses_optional_counters() {
    ump::pool_options options;
    options.enable_stats = false;
    ump::memory_pool pool(options);

    void* ptr = pool.allocate(24);
    require(ptr != nullptr, "stats-disabled allocation should still succeed");
    pool.deallocate(ptr);

    const auto stats = pool.stats();
    require(stats.allocation_count == 0,
            "enable_stats=false should suppress allocation counters");
    require(stats.deallocation_count == 0,
            "enable_stats=false should suppress deallocation counters");
    require(stats.current_bytes == 0,
            "enable_stats=false should suppress current byte accounting");
    require(stats.thread_cache_misses == 0,
            "enable_stats=false should suppress thread cache counters");
    require(stats.span_count == 0,
            "enable_stats=false should suppress span accounting summaries");
    require(stats.metadata_reserved_bytes == 0,
            "enable_stats=false should suppress metadata footprint stats");
}

void memory_pool_dump_stats_and_json_report_counters() {
    ump::memory_pool pool;
    void* ptr = pool.allocate(24);
    require(ptr != nullptr, "dump stats setup allocation should succeed");

    std::ostringstream human;
    pool.dump_stats(human);
    const std::string text = human.str();
    const std::string json = pool.dump_json();

    require(text.find("stats_enabled=true") != std::string::npos,
            "dump_stats should include stats enabled state");
    require(text.find("allocation_count=1") != std::string::npos,
            "dump_stats should include allocation count");
    require(json.find("\"stats_enabled\":true") != std::string::npos,
            "dump_json should include stats enabled state");
    require(json.find("\"allocation_count\":1") != std::string::npos,
            "dump_json should include allocation count");

    pool.deallocate(ptr);
}

void metadata_allocator_reuses_destroyed_objects_and_releases_chunks() {
    counting_page_provider provider;
    void* first_address = nullptr;
    int destroyed = 0;

    struct metadata_record {
        explicit metadata_record(int* counter) : destroyed_counter(counter) {}
        ~metadata_record() {
            ++*destroyed_counter;
        }

        int* destroyed_counter = nullptr;
    };

    {
        ump::detail::metadata_allocator allocator(provider, 1024);
        auto* first = allocator.create<metadata_record>(&destroyed);
        first_address = first;
        require(provider.reserve_count == 1,
                "metadata allocator should reserve its first chunk through provider");
        require(allocator.reserved_bytes() > 0,
                "metadata allocator should expose reserved metadata bytes");
        require(allocator.allocated_bytes() > 0,
                "metadata allocator should track live metadata bytes");

        allocator.destroy(first);
        require(destroyed == 1, "metadata allocator destroy should run destructors");
        require(allocator.allocated_bytes() == 0,
                "metadata allocator should subtract freed metadata bytes");

        auto* second = allocator.create<metadata_record>(&destroyed);
        require(second == first_address,
                "metadata allocator should reuse the most recently destroyed object");
        allocator.destroy(second);
        require(destroyed == 2, "metadata allocator should destroy reused objects");
        require(provider.release_count == 0,
                "metadata chunks should stay reserved until allocator destruction");
    }

    require(provider.release_count == provider.reserve_count,
            "metadata allocator destructor should release reserved chunks");
    require(provider.released_bytes == provider.reserved_bytes,
            "metadata allocator should release the same bytes it reserved");
}

void metadata_stl_allocator_routes_containers_through_metadata_allocator() {
    counting_page_provider provider;
    {
        ump::detail::metadata_allocator allocator(provider, 1024);
        {
            using map_value = std::pair<const int, int>;
            using map_allocator = ump::detail::metadata_stl_allocator<map_value>;
            std::unordered_map<int,
                               int,
                               std::hash<int>,
                               std::equal_to<int>,
                               map_allocator>
                map(0, std::hash<int>{}, std::equal_to<int>{}, map_allocator(allocator));
            std::deque<int, ump::detail::metadata_stl_allocator<int>> queue{
                ump::detail::metadata_stl_allocator<int>(allocator)};
            std::vector<int, ump::detail::metadata_stl_allocator<int>> values{
                ump::detail::metadata_stl_allocator<int>(allocator)};

            map.emplace(1, 2);
            map.emplace(3, 4);
            queue.push_back(5);
            queue.push_back(6);
            values.reserve(4);
            values.push_back(7);
            values.push_back(8);

            require(provider.reserve_count >= 1,
                    "metadata STL allocator should reserve chunks through provider");
            require(allocator.allocated_bytes() > 0,
                    "metadata STL allocator should account live container storage");
        }

        require(allocator.allocated_bytes() == 0,
                "metadata STL allocator should release container nodes on destruction");
        require(provider.release_count == 0,
                "metadata allocator chunks should remain reserved until allocator destruction");
    }

    require(provider.release_count == provider.reserve_count,
            "metadata STL allocator chunks should release with metadata allocator");
    require(provider.released_bytes == provider.reserved_bytes,
            "metadata STL allocator should release the same bytes it reserved");
}

void memory_pool_large_allocations_use_configured_page_provider() {
    counting_page_provider provider;
    {
        ump::pool_options options;
        options.provider = &provider;

        ump::memory_pool pool(options);
        void* ptr = pool.allocate(96 * 1024);

        require(ptr != nullptr, "large allocation should succeed with custom provider");
        require(provider.reserve_count >= 2,
                "large allocation should reserve user storage and metadata through provider");
        require(provider.saw_reserve_size(96 * 1024),
                "large allocation should request the normalized user size");

        pool.deallocate(ptr);

        require(provider.release_count >= 1,
                "large deallocation should release user storage through provider");
    }

    require(provider.release_count == provider.reserve_count,
            "pool destruction should release large allocation metadata chunks");
    require(provider.released_bytes == provider.reserved_bytes,
            "provider should release the same reserved bytes for large allocation");
}

void memory_pool_page_provider_failure_returns_null_without_stats_pollution() {
    counting_page_provider provider;
    ump::pool_options options;
    options.provider = &provider;
    options.enable_thread_cache = false;

    ump::memory_pool pool(options);
    const std::size_t constructor_reserves = provider.reserve_count;
    provider.set_fail_reserve(true);
    void* small = nullptr;
    try {
        small = pool.allocate(24);
    } catch (const std::bad_alloc&) {
        throw std::runtime_error("small allocation leaked bad_alloc");
    }
    void* large = nullptr;
    try {
        large = pool.allocate(64 * 1024);
    } catch (const std::bad_alloc&) {
        throw std::runtime_error("large allocation leaked bad_alloc");
    }

    require(small == nullptr, "failed provider reserve should make small allocation return null");
    require(large == nullptr, "failed provider reserve should make large allocation return null");
    require(provider.reserve_count == constructor_reserves + 2,
            "small and large paths should both attempt provider reserve");
    require(provider.release_count == 0, "failed reserves should not be released");
    try {
        require(pool.stats().allocation_count == 0,
                "failed reserves should not count allocations");
        require(pool.stats().current_bytes == 0,
                "failed reserves should not increase current bytes");
    } catch (const std::bad_alloc&) {
        throw std::runtime_error("stats leaked bad_alloc");
    }
}

void default_page_provider_reports_page_size() {
    require(ump::default_page_provider().page_size() > 0,
            "default page provider should report a non-zero page size");
}

void default_page_provider_reserves_page_rounded_storage() {
    ump::page_provider& provider = ump::default_page_provider();
    const std::size_t page_size = provider.page_size();

    ump::page_allocation allocation = provider.reserve(123, alignof(std::max_align_t));

    require(allocation.ptr != nullptr, "default provider reserve should return storage");
    require(allocation.size >= 123, "default provider reserve should cover requested size");
    require(allocation.size % page_size == 0,
            "default provider reserve size should be rounded to page size");
    require(reinterpret_cast<std::uintptr_t>(allocation.ptr) % alignof(std::max_align_t) == 0,
            "default provider reserve should honor default alignment");
    require(provider.commit(allocation.ptr, allocation.size),
            "default provider commit should succeed for live allocation");
    require(provider.reset(allocation.ptr, allocation.size),
            "default provider reset should succeed for live allocation");
    require(provider.decommit(allocation.ptr, allocation.size),
            "default provider decommit should succeed for live allocation");

    provider.release(allocation.ptr, allocation.size);
}

void default_page_provider_honors_over_page_alignment() {
    ump::page_provider& provider = ump::default_page_provider();
    const std::size_t alignment = provider.page_size() * 2;

    ump::page_allocation allocation = provider.reserve(1, alignment);

    require(allocation.ptr != nullptr,
            "default provider should handle over-page alignment through fallback");
    require(reinterpret_cast<std::uintptr_t>(allocation.ptr) % alignment == 0,
            "over-page fallback allocation should honor requested alignment");
    require(allocation.size % alignment == 0,
            "over-page fallback allocation size should be rounded to requested alignment");

    provider.release(allocation.ptr, allocation.size);
}

void memory_pool_explicit_alignment_is_honored() {
    ump::memory_pool pool;
    void* ptr = pool.allocate(100, 64);
    require(reinterpret_cast<std::uintptr_t>(ptr) % 64 == 0,
            "explicit alignment should be honored");
    pool.deallocate(ptr);
}

void memory_pool_zero_size_allocation_is_deallocatable() {
    ump::memory_pool pool;
    auto allocation = pool.allocate_at_least(0);
    require(allocation.ptr != nullptr, "zero-size allocation should return deallocatable pointer");
    require(allocation.usable_size >= 1, "zero-size allocation should have minimum usable storage");
    pool.deallocate(allocation.ptr);
}

void memory_pool_usable_size_reports_live_allocations() {
    ump::memory_pool pool;
    void* ptr = pool.allocate(24);
    int not_from_pool = 0;

    require(pool.usable_size(ptr) >= 24, "usable_size should report live allocation capacity");
    require(pool.usable_size(nullptr) == 0, "usable_size should return zero for null");
    require(pool.usable_size(&not_from_pool) == 0,
            "usable_size should return zero for unknown pointer");

    pool.deallocate(ptr);
    require(pool.usable_size(ptr) == 0, "usable_size should return zero after free");
}

void memory_pool_radix_page_map_rejects_interior_free_without_losing_allocation() {
    ump::pool_options options;
    options.debug = ump::debug_mode::light;
    options.enable_thread_cache = false;
    ump::memory_pool pool(options);

    auto* ptr = static_cast<unsigned char*>(pool.allocate(64));
    require(ptr != nullptr, "radix integration allocation should succeed");

    pool.deallocate(ptr + 1);
    require(pool.stats().invalid_free_count == 1,
            "interior pointer free should be counted as invalid");
    require(pool.stats().current_bytes >= 64,
            "interior pointer free should not release the owning allocation");

    pool.deallocate(ptr);
    require(pool.stats().current_bytes == 0,
            "owning allocation should remain releasable after interior pointer rejection");
}

void memory_pool_radix_metadata_lookup_survives_live_registry_growth() {
    ump::pool_options options;
    options.debug = ump::debug_mode::light;
    options.enable_thread_cache = false;
    ump::memory_pool pool(options);

    auto* first = static_cast<unsigned char*>(pool.allocate(48));
    require(first != nullptr, "first allocation should succeed");

    std::vector<void*> pointers;
    pointers.reserve(512);
    for (int index = 0; index < 512; ++index) {
        void* ptr = pool.allocate(24 + static_cast<std::size_t>(index % 7) * 8);
        require(ptr != nullptr, "metadata growth allocation should succeed");
        pointers.push_back(ptr);
    }

    require(pool.usable_size(first) >= 48,
            "radix metadata lookup should survive live registry growth");
    pool.deallocate(first + 1);
    require(pool.stats().invalid_free_count == 1,
            "interior free should still resolve to metadata after live registry growth");

    pool.deallocate(first);
    for (void* ptr : pointers) {
        pool.deallocate(ptr);
    }
    require(pool.stats().current_bytes == 0,
            "all allocations should be releasable after live registry growth");
}

void memory_pool_reallocate_preserves_data_and_old_block_on_failure() {
    ump::memory_pool pool;
    auto* ptr = static_cast<unsigned char*>(pool.allocate(8));
    for (unsigned char index = 0; index < 8; ++index) {
        ptr[index] = static_cast<unsigned char>(index + 1);
    }

    auto* grown = static_cast<unsigned char*>(pool.reallocate(ptr, 32));
    for (unsigned char index = 0; index < 8; ++index) {
        require(grown[index] == static_cast<unsigned char>(index + 1),
                "reallocate should preserve old data prefix when growing");
    }

    try {
        (void)pool.reallocate(grown, 64, 3);
        require(false, "invalid alignment should throw");
    } catch (const std::invalid_argument&) {
    }

    for (unsigned char index = 0; index < 8; ++index) {
        require(grown[index] == static_cast<unsigned char>(index + 1),
                "failed reallocate should leave old block valid");
    }

    auto* zero = static_cast<unsigned char*>(pool.reallocate(grown, 0));
    require(zero != nullptr, "reallocate to zero should return deallocatable allocation");
    pool.deallocate(zero);
}

void memory_pool_span_accounting_tracks_thread_cache_blocks() {
    ump::memory_pool pool;

    void* ptr = pool.allocate(24);
    const auto after_alloc = pool.stats();
    require(after_alloc.span_count >= 1, "small allocation should create tracked span");
    require(after_alloc.span_live_blocks == 1,
            "live span blocks should include checked-out allocation");
    require(after_alloc.span_thread_cached_blocks >= 1,
            "thread cache refill should be reflected in span accounting");
    require_span_accounting_invariant(after_alloc,
                                      "span accounting should balance after allocation");

    pool.deallocate(ptr);
    const auto after_free = pool.stats();
    require(after_free.span_live_blocks == 0,
            "same-thread deallocate should remove live span block");
    require(after_free.span_thread_cached_blocks >= after_alloc.span_thread_cached_blocks,
            "same-thread deallocate should move block into thread cache accounting");
    require_span_accounting_invariant(after_free,
                                      "span accounting should balance after cached free");

    pool.release();
    const auto after_release = pool.stats();
    require(after_release.span_thread_cached_blocks == 0,
            "release should flush thread-cached span blocks");
    require(after_release.span_central_free_blocks + after_release.span_uninitialized_blocks ==
                after_release.span_total_blocks,
            "release should leave all tracked span blocks central-free or uninitialized");
    require_span_accounting_invariant(after_release,
                                      "span accounting should balance after release");
}

void memory_pool_trim_clears_empty_span_accounting() {
    ump::memory_pool pool;

    void* ptr = pool.allocate(24);
    pool.deallocate(ptr);
    pool.release();
    pool.trim();

    const auto stats = pool.stats();
    require(stats.span_count == 0, "trim should remove accounting for released empty spans");
    require(stats.span_total_blocks == 0,
            "trim should clear total block count for released empty spans");
    require_span_accounting_invariant(stats, "span accounting should balance after trim");
}
