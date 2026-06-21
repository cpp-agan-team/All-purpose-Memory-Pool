#include "test_utils.hpp"

#include "universal_memory_pool/allocator.hpp"
#include "universal_memory_pool/pmr.hpp"

#include <cstdint>
#include <list>
#include <memory_resource>
#include <vector>

void pmr_vector_uses_pool_resource() {
    ump::memory_pool pool;
    ump::pool_memory_resource resource(pool);
    std::pmr::vector<int> values(&resource);

    values.push_back(1);
    values.push_back(2);
    values.push_back(3);

    require(values.size() == 3, "pmr vector should store values");
    require(pool.stats().allocation_count > 0, "pmr vector should allocate from pool");
}

void pool_allocator_works_with_std_list() {
    ump::memory_pool pool;
    std::list<int, ump::pool_allocator<int>> values((ump::pool_allocator<int>(pool)));
    values.push_back(4);
    values.push_back(5);

    require(values.size() == 2, "std::list should work with pool_allocator");
    require(pool.stats().allocation_count >= 2, "list nodes should allocate from pool");
}

void cache_aligned_allocator_returns_cache_aligned_storage() {
    ump::memory_pool pool;
    ump::cache_aligned_allocator<int> allocator(pool);
    int* ptr = allocator.allocate(4);
    require(reinterpret_cast<std::uintptr_t>(ptr) % 64 == 0,
            "cache_aligned_allocator should return cache-line aligned storage");
    allocator.deallocate(ptr, 4);
}

void cache_aligned_allocator_honors_overaligned_type() {
    struct alignas(128) over_aligned {
        unsigned char bytes[128];
    };

    ump::memory_pool pool;
    ump::cache_aligned_allocator<over_aligned> allocator(pool);
    over_aligned* ptr = allocator.allocate(2);
    require(reinterpret_cast<std::uintptr_t>(ptr) % alignof(over_aligned) == 0,
            "cache_aligned_allocator must satisfy alignof(T) when it exceeds the cache line");
    allocator.deallocate(ptr, 2);
}
