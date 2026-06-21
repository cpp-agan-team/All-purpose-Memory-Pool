#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ump_pool ump_pool;

enum ump_purge_policy {
    UMP_PURGE_NEVER = 0,
    UMP_PURGE_LAZY = 1,
    UMP_PURGE_EAGER = 2
};

enum ump_debug_mode {
    UMP_DEBUG_OFF = 0,
    UMP_DEBUG_LIGHT = 1,
    UMP_DEBUG_FULL = 2
};

typedef struct ump_pool_options {
    size_t struct_size;
    size_t max_small_block_size;
    size_t thread_cache_limit;
    size_t central_cache_limit;
    size_t debug_quarantine_limit;
    size_t default_alignment;
    int purge_policy;
    int debug_mode;
    int enable_thread_cache;
    int enable_remote_free;
    size_t min_slot_size;
    int enable_stats;
    int cache_aligned;
} ump_pool_options;

typedef struct ump_pool_stats {
    size_t struct_size;
    unsigned long long allocation_count;
    unsigned long long deallocation_count;
    unsigned long long current_bytes;
    unsigned long long peak_bytes;
    unsigned long long requested_bytes;
    unsigned long long usable_bytes;
    unsigned long long purged_bytes;
    unsigned long long released_bytes;
    unsigned long long invalid_free_count;
    unsigned long long double_free_count;
    unsigned long long live_allocation_count;
    unsigned long long span_count;
    unsigned long long span_total_blocks;
    unsigned long long span_live_blocks;
    unsigned long long span_central_free_blocks;
    unsigned long long span_thread_cached_blocks;
    unsigned long long span_remote_pending_blocks;
    unsigned long long span_quarantine_blocks;
    unsigned long long span_uninitialized_blocks;
    unsigned long long metadata_reserved_bytes;
    unsigned long long metadata_live_bytes;
} ump_pool_stats;

const char* ump_version(void);
void ump_pool_options_init(ump_pool_options* options);
void ump_pool_stats_init(ump_pool_stats* stats);

ump_pool* ump_pool_create(const ump_pool_options* options);
void ump_pool_destroy(ump_pool* pool);

void* ump_alloc(ump_pool* pool, size_t size);
void* ump_calloc(ump_pool* pool, size_t count, size_t size);
void* ump_realloc(ump_pool* pool, void* ptr, size_t size);
void* ump_aligned_alloc(ump_pool* pool, size_t alignment, size_t size);
void ump_free(ump_pool* pool, void* ptr);
void ump_free_sized(ump_pool* pool, void* ptr, size_t size);
void ump_free_sized_aligned(ump_pool* pool, void* ptr, size_t size, size_t alignment);

void ump_pool_release(ump_pool* pool);
void ump_pool_trim(ump_pool* pool);
int ump_pool_get_stats(ump_pool* pool, ump_pool_stats* stats);

#ifdef __cplusplus
}
#endif
