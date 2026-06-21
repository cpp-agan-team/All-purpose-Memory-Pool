#include "universal_memory_pool/memory_pool.hpp"

#include <iostream>
#include <thread>
#include <vector>

int main() {
    ump::memory_pool pool;
    constexpr int kThreads = 4;
    constexpr int kIterations = 2000;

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
    std::cout << "allocations=" << stats.allocation_count
              << " deallocations=" << stats.deallocation_count
              << " hits=" << stats.thread_cache_hits
              << " misses=" << stats.thread_cache_misses
              << " current=" << stats.current_bytes << '\n';
    return 0;
}
