#include "universal_memory_pool/memory_pool.hpp"

#include <iostream>

int main() {
    ump::pool_options options;
    options.debug = ump::debug_mode::light;

    ump::memory_pool pool(options);
    void* small = pool.allocate(24);
    void* large = pool.allocate(64 * 1024);
    pool.deallocate(small);
    pool.deallocate(large);

    int not_from_pool = 0;
    pool.deallocate(&not_from_pool);

    const auto stats = pool.stats();
    std::cout << "allocations=" << stats.allocation_count
              << " deallocations=" << stats.deallocation_count
              << " current=" << stats.current_bytes
              << " peak=" << stats.peak_bytes
              << " invalid_free=" << stats.invalid_free_count
              << " poisoned=" << stats.poisoned_bytes << '\n';
    return 0;
}
