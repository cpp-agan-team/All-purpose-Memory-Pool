#include "universal_memory_pool/memory_pool.hpp"

#include <future>
#include <iostream>
#include <thread>
#include <vector>

int main() {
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
    std::cout << "remote_free=" << stats.remote_free_count
              << " drained=" << stats.remote_free_drained
              << " reused=" << (reused_remote_block ? "yes" : "no")
              << " current=" << stats.current_bytes << '\n';
}
