#include "universal_memory_pool/c_api.h"

#include <stdint.h>
#include <stdio.h>

int main(void) {
    ump_pool_options options;
    ump_pool_options_init(&options);
    options.thread_cache_limit = 1024 * 1024;

    ump_pool* pool = ump_pool_create(&options);
    if (pool == NULL) {
        return 1;
    }

    void* ptr = ump_alloc(pool, 24);
    unsigned char* zeroed = (unsigned char*)ump_calloc(pool, 4, 8);
    void* aligned = ump_aligned_alloc(pool, 64, 128);
    if (ptr == NULL || zeroed == NULL || aligned == NULL || ((uintptr_t)aligned % 64u) != 0u) {
        ump_free(pool, ptr);
        ump_free(pool, zeroed);
        ump_free(pool, aligned);
        ump_pool_destroy(pool);
        return 2;
    }

    for (size_t index = 0; index < 32; ++index) {
        if (zeroed[index] != 0u) {
            ump_free(pool, ptr);
            ump_free(pool, zeroed);
            ump_free(pool, aligned);
            ump_pool_destroy(pool);
            return 3;
        }
    }

    zeroed[0] = 42u;
    zeroed = (unsigned char*)ump_realloc(pool, zeroed, 64);
    if (zeroed == NULL || zeroed[0] != 42u) {
        ump_free(pool, ptr);
        ump_free(pool, aligned);
        ump_pool_destroy(pool);
        return 4;
    }

    ump_free_sized(pool, ptr, 24);
    ump_free(pool, zeroed);
    ump_free_sized_aligned(pool, aligned, 128, 64);
    ump_pool_release(pool);
    ump_pool_trim(pool);

    ump_pool_stats stats;
    ump_pool_stats_init(&stats);
    if (!ump_pool_get_stats(pool, &stats)) {
        ump_pool_destroy(pool);
        return 5;
    }

    printf("version=%s c_api=ok allocations=%llu deallocations=%llu current=%llu\n",
           ump_version(),
           stats.allocation_count,
           stats.deallocation_count,
           stats.current_bytes);
    ump_pool_destroy(pool);
    return 0;
}
