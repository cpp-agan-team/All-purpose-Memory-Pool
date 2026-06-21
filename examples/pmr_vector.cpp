#include "universal_memory_pool/pmr.hpp"

#include <iostream>
#include <memory_resource>
#include <vector>

int main() {
    ump::memory_pool pool;
    ump::pool_memory_resource resource(pool);
    std::pmr::vector<int> values(&resource);

    for (int value = 0; value < 8; ++value) {
        values.push_back(value);
    }

    std::cout << "size=" << values.size() << " allocations=" << pool.stats().allocation_count
              << '\n';
    return 0;
}
