#include "universal_memory_pool/memory_pool.hpp"

#include <iostream>

int main() {
    ump::memory_pool pool;
    auto allocation = pool.allocate_at_least(64);
    pool.deallocate_sized(allocation.ptr, allocation.usable_size);

    const auto stats = pool.stats();
    std::cout << "allocations=" << stats.allocation_count
              << " deallocations=" << stats.deallocation_count << '\n';
    return 0;
}
