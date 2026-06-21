#include "universal_memory_pool/memory_pool.hpp"

#include <cstddef>
#include <cstring>

int main() {
    ump::memory_pool pool;
    void* ptr = pool.allocate(64);
    if (ptr == nullptr) {
        return 1;
    }

    std::memset(ptr, 0x5A, 64);
    if (pool.usable_size(ptr) < 64) {
        pool.deallocate(ptr);
        return 2;
    }

    pool.deallocate(ptr);
    return pool.stats().current_bytes == 0 ? 0 : 3;
}
