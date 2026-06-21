#include "universal_memory_pool/c_api.h"

#include "universal_memory_pool/memory_pool.hpp"

#include <cstddef>
#include <cstring>
#include <limits>
#include <new>

struct ump_pool {
    explicit ump_pool(ump::pool_options options) : impl(options) {}

    ump::memory_pool impl;
};

namespace {

bool has_field(const ump_pool_options* options, std::size_t offset, std::size_t size) noexcept {
    return options != nullptr && options->struct_size >= offset + size;
}

bool has_field(const ump_pool_stats* stats, std::size_t offset, std::size_t size) noexcept {
    return stats != nullptr && stats->struct_size >= offset + size;
}

#define UMP_HAS_FIELD(options, field) \
    has_field((options), offsetof(ump_pool_options, field), sizeof((options)->field))

ump::purge_policy to_purge_policy(int value) noexcept {
    switch (value) {
    case UMP_PURGE_NEVER:
        return ump::purge_policy::never;
    case UMP_PURGE_EAGER:
        return ump::purge_policy::eager;
    case UMP_PURGE_LAZY:
    default:
        return ump::purge_policy::lazy;
    }
}

ump::debug_mode to_debug_mode(int value) noexcept {
    switch (value) {
    case UMP_DEBUG_LIGHT:
        return ump::debug_mode::light;
    case UMP_DEBUG_FULL:
        return ump::debug_mode::full;
    case UMP_DEBUG_OFF:
    default:
        return ump::debug_mode::off;
    }
}

ump::pool_options to_cpp_options(const ump_pool_options* options) noexcept {
    ump::pool_options result;
    if (options == nullptr) {
        return result;
    }

    if (UMP_HAS_FIELD(options, max_small_block_size) && options->max_small_block_size != 0) {
        result.max_small_block_size = options->max_small_block_size;
    }
    if (UMP_HAS_FIELD(options, thread_cache_limit) && options->thread_cache_limit != 0) {
        result.thread_cache_limit = options->thread_cache_limit;
    }
    if (UMP_HAS_FIELD(options, central_cache_limit) && options->central_cache_limit != 0) {
        result.central_cache_limit = options->central_cache_limit;
    }
    if (UMP_HAS_FIELD(options, debug_quarantine_limit) && options->debug_quarantine_limit != 0) {
        result.debug_quarantine_limit = options->debug_quarantine_limit;
    }
    if (UMP_HAS_FIELD(options, default_alignment) && options->default_alignment != 0) {
        result.default_alignment = options->default_alignment;
    }
    if (UMP_HAS_FIELD(options, min_slot_size) && options->min_slot_size != 0) {
        result.min_slot_size = options->min_slot_size;
    }
    if (UMP_HAS_FIELD(options, purge_policy)) {
        result.purge = to_purge_policy(options->purge_policy);
    }
    if (UMP_HAS_FIELD(options, debug_mode)) {
        result.debug = to_debug_mode(options->debug_mode);
    }
    if (UMP_HAS_FIELD(options, enable_thread_cache)) {
        result.enable_thread_cache = options->enable_thread_cache != 0;
    }
    if (UMP_HAS_FIELD(options, enable_remote_free)) {
        result.enable_remote_free = options->enable_remote_free != 0;
    }
    if (UMP_HAS_FIELD(options, enable_stats)) {
        result.enable_stats = options->enable_stats != 0;
    }
    if (UMP_HAS_FIELD(options, cache_aligned)) {
        result.cache_aligned = options->cache_aligned != 0;
    }
    return result;
}

#undef UMP_HAS_FIELD

#define UMP_SET_STATS_FIELD(stats, field, value) \
    do { \
        if (has_field((stats), offsetof(ump_pool_stats, field), sizeof((stats)->field))) { \
            (stats)->field = (value); \
        } \
    } while (false)

} // namespace

const char* ump_version(void) {
    return "0.1.0";
}

void ump_pool_options_init(ump_pool_options* options) {
    if (options == nullptr) {
        return;
    }

    options->struct_size = sizeof(ump_pool_options);
    options->max_small_block_size = 0;
    options->thread_cache_limit = 0;
    options->central_cache_limit = 0;
    options->debug_quarantine_limit = 0;
    options->default_alignment = 0;
    options->purge_policy = UMP_PURGE_LAZY;
    options->debug_mode = UMP_DEBUG_OFF;
    options->enable_thread_cache = 1;
    options->enable_remote_free = 1;
    options->min_slot_size = 0;
    options->enable_stats = 1;
    options->cache_aligned = 0;
}

void ump_pool_stats_init(ump_pool_stats* stats) {
    if (stats == nullptr) {
        return;
    }
    std::memset(stats, 0, sizeof(ump_pool_stats));
    stats->struct_size = sizeof(ump_pool_stats);
}

ump_pool* ump_pool_create(const ump_pool_options* options) {
    try {
        return new ump_pool(to_cpp_options(options));
    } catch (...) {
        return nullptr;
    }
}

void ump_pool_destroy(ump_pool* pool) {
    delete pool;
}

void* ump_alloc(ump_pool* pool, size_t size) {
    if (pool == nullptr) {
        return nullptr;
    }
    try {
        return pool->impl.allocate(size);
    } catch (...) {
        return nullptr;
    }
}

void* ump_calloc(ump_pool* pool, size_t count, size_t size) {
    if (pool == nullptr) {
        return nullptr;
    }
    if (count != 0 && size > std::numeric_limits<std::size_t>::max() / count) {
        return nullptr;
    }

    const std::size_t bytes = count * size;
    try {
        void* ptr = pool->impl.allocate(bytes);
        if (ptr == nullptr) {
            return nullptr;
        }
        std::memset(ptr, 0, bytes);
        return ptr;
    } catch (...) {
        return nullptr;
    }
}

void* ump_realloc(ump_pool* pool, void* ptr, size_t size) {
    if (pool == nullptr) {
        return nullptr;
    }
    if (ptr != nullptr && size == 0) {
        pool->impl.deallocate(ptr);
        return nullptr;
    }
    try {
        return pool->impl.reallocate(ptr, size);
    } catch (...) {
        return nullptr;
    }
}

void* ump_aligned_alloc(ump_pool* pool, size_t alignment, size_t size) {
    if (pool == nullptr) {
        return nullptr;
    }
    try {
        return pool->impl.allocate(size, alignment);
    } catch (...) {
        return nullptr;
    }
}

void ump_free(ump_pool* pool, void* ptr) {
    if (pool == nullptr) {
        return;
    }
    pool->impl.deallocate(ptr);
}

void ump_free_sized(ump_pool* pool, void* ptr, size_t size) {
    if (pool == nullptr) {
        return;
    }
    pool->impl.deallocate_sized(ptr, size);
}

void ump_free_sized_aligned(ump_pool* pool, void* ptr, size_t size, size_t alignment) {
    if (pool == nullptr) {
        return;
    }
    pool->impl.deallocate_sized(ptr, size, alignment);
}

void ump_pool_release(ump_pool* pool) {
    if (pool == nullptr) {
        return;
    }
    pool->impl.release();
}

void ump_pool_trim(ump_pool* pool) {
    if (pool == nullptr) {
        return;
    }
    pool->impl.trim();
}

int ump_pool_get_stats(ump_pool* pool, ump_pool_stats* stats) {
    if (pool == nullptr || stats == nullptr || stats->struct_size < sizeof(size_t)) {
        return 0;
    }

    try {
        const ump::memory_pool_stats cpp = pool->impl.stats();
        UMP_SET_STATS_FIELD(stats, allocation_count, cpp.allocation_count);
        UMP_SET_STATS_FIELD(stats, deallocation_count, cpp.deallocation_count);
        UMP_SET_STATS_FIELD(stats, current_bytes, cpp.current_bytes);
        UMP_SET_STATS_FIELD(stats, peak_bytes, cpp.peak_bytes);
        UMP_SET_STATS_FIELD(stats, requested_bytes, cpp.requested_bytes);
        UMP_SET_STATS_FIELD(stats, usable_bytes, cpp.usable_bytes);
        UMP_SET_STATS_FIELD(stats, purged_bytes, cpp.purged_bytes);
        UMP_SET_STATS_FIELD(stats, released_bytes, cpp.released_bytes);
        UMP_SET_STATS_FIELD(stats, invalid_free_count, cpp.invalid_free_count);
        UMP_SET_STATS_FIELD(stats, double_free_count, cpp.double_free_count);
        UMP_SET_STATS_FIELD(stats, live_allocation_count, cpp.live_allocation_count);
        UMP_SET_STATS_FIELD(stats, span_count, cpp.span_count);
        UMP_SET_STATS_FIELD(stats, span_total_blocks, cpp.span_total_blocks);
        UMP_SET_STATS_FIELD(stats, span_live_blocks, cpp.span_live_blocks);
        UMP_SET_STATS_FIELD(stats, span_central_free_blocks, cpp.span_central_free_blocks);
        UMP_SET_STATS_FIELD(stats, span_thread_cached_blocks, cpp.span_thread_cached_blocks);
        UMP_SET_STATS_FIELD(stats, span_remote_pending_blocks, cpp.span_remote_pending_blocks);
        UMP_SET_STATS_FIELD(stats, span_quarantine_blocks, cpp.span_quarantine_blocks);
        UMP_SET_STATS_FIELD(stats, span_uninitialized_blocks, cpp.span_uninitialized_blocks);
        UMP_SET_STATS_FIELD(stats, metadata_reserved_bytes, cpp.metadata_reserved_bytes);
        UMP_SET_STATS_FIELD(stats, metadata_live_bytes, cpp.metadata_live_bytes);
        return 1;
    } catch (...) {
        return 0;
    }
}

#undef UMP_SET_STATS_FIELD
