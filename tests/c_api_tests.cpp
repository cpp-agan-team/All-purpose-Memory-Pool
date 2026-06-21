#include "test_utils.hpp"

#include "universal_memory_pool/c_api.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

void c_api_create_alloc_free_with_null_options() {
    ump_pool* pool = ump_pool_create(nullptr);
    require(pool != nullptr, "C ABI should create pool with null options");

    void* ptr = ump_alloc(pool, 32);
    require(ptr != nullptr, "C ABI allocation should succeed");
    std::memset(ptr, 0xAB, 32);
    ump_free(pool, ptr);
    ump_pool_destroy(pool);
}

void c_api_options_struct_size_allows_partial_options() {
    ump_pool_options options{};
    options.struct_size = offsetof(ump_pool_options, thread_cache_limit);
    options.max_small_block_size = 128;

    ump_pool* pool = ump_pool_create(&options);
    require(pool != nullptr, "C ABI should accept partial options by struct_size");
    void* ptr = ump_alloc(pool, 64);
    require(ptr != nullptr, "C ABI partial options allocation should succeed");
    ump_free(pool, ptr);
    ump_pool_destroy(pool);
}

void c_api_options_control_stats_and_cache_alignment() {
    ump_pool_options options;
    ump_pool_options_init(&options);
    options.enable_stats = 0;
    options.cache_aligned = 1;

    ump_pool* pool = ump_pool_create(&options);
    require(pool != nullptr, "C ABI should create pool with new options");
    void* ptr = ump_alloc(pool, 24);
    require(ptr != nullptr, "C ABI cache aligned allocation should succeed");
    require(reinterpret_cast<std::uintptr_t>(ptr) % 64 == 0,
            "C ABI cache_aligned option should raise allocation alignment");

    ump_pool_stats stats;
    ump_pool_stats_init(&stats);
    require(ump_pool_get_stats(pool, &stats) == 1,
            "C ABI stats-disabled query should still succeed");
    require(stats.allocation_count == 0,
            "C ABI enable_stats=0 should suppress allocation counters");
    require(stats.metadata_reserved_bytes == 0,
            "C ABI enable_stats=0 should suppress metadata stats");

    ump_free(pool, ptr);
    ump_pool_destroy(pool);
}

void c_api_aligned_alloc_and_sized_free_work() {
    ump_pool_options options;
    ump_pool_options_init(&options);
    options.debug_mode = UMP_DEBUG_FULL;

    ump_pool* pool = ump_pool_create(&options);
    require(pool != nullptr, "C ABI should create pool with initialized options");

    void* aligned = ump_aligned_alloc(pool, 64, 96);
    require(aligned != nullptr, "C ABI aligned allocation should succeed");
    require(reinterpret_cast<std::uintptr_t>(aligned) % 64 == 0,
            "C ABI aligned allocation should honor alignment");
    ump_free_sized_aligned(pool, aligned, 96, 64);

    void* sized = ump_alloc(pool, 48);
    require(sized != nullptr, "C ABI sized free allocation should succeed");
    ump_free_sized(pool, sized, 48);

    ump_pool_release(pool);
    ump_pool_trim(pool);
    ump_pool_destroy(pool);
}

void c_api_invalid_inputs_are_noops_or_null() {
    require(ump_alloc(nullptr, 16) == nullptr, "C ABI null pool allocation should fail");
    require(ump_aligned_alloc(nullptr, 64, 16) == nullptr,
            "C ABI null pool aligned allocation should fail");
    require(ump_calloc(nullptr, 2, 8) == nullptr, "C ABI null pool calloc should fail");
    require(ump_realloc(nullptr, nullptr, 8) == nullptr,
            "C ABI null pool realloc should fail");
    ump_free(nullptr, nullptr);
    ump_free_sized(nullptr, nullptr, 0);
    ump_pool_release(nullptr);
    ump_pool_trim(nullptr);
    ump_pool_stats stats{};
    stats.struct_size = sizeof(stats);
    require(ump_pool_get_stats(nullptr, &stats) == 0,
            "C ABI null pool stats query should fail");
}

void c_api_calloc_zero_fills_and_checks_overflow() {
    ump_pool* pool = ump_pool_create(nullptr);
    require(pool != nullptr, "C ABI should create pool for calloc");

    auto* values = static_cast<unsigned char*>(ump_calloc(pool, 16, 4));
    require(values != nullptr, "C ABI calloc should succeed");
    for (int index = 0; index < 64; ++index) {
        require(values[index] == 0, "C ABI calloc should zero-fill memory");
    }

    void* overflow = ump_calloc(pool, std::numeric_limits<std::size_t>::max(), 2);
    require(overflow == nullptr, "C ABI calloc should reject multiplication overflow");

    ump_free(pool, values);
    ump_pool_destroy(pool);
}

void c_api_realloc_preserves_data_when_resizing() {
    ump_pool* pool = ump_pool_create(nullptr);
    require(pool != nullptr, "C ABI should create pool for realloc");

    auto* ptr = static_cast<unsigned char*>(ump_alloc(pool, 8));
    require(ptr != nullptr, "C ABI realloc setup allocation should succeed");
    for (unsigned char index = 0; index < 8; ++index) {
        ptr[index] = static_cast<unsigned char>(index + 7);
    }

    auto* grown = static_cast<unsigned char*>(ump_realloc(pool, ptr, 32));
    require(grown != nullptr, "C ABI realloc grow should succeed");
    for (unsigned char index = 0; index < 8; ++index) {
        require(grown[index] == static_cast<unsigned char>(index + 7),
                "C ABI realloc grow should preserve data prefix");
    }

    auto* shrunk = static_cast<unsigned char*>(ump_realloc(pool, grown, 4));
    require(shrunk != nullptr, "C ABI realloc shrink should succeed");
    for (unsigned char index = 0; index < 4; ++index) {
        require(shrunk[index] == static_cast<unsigned char>(index + 7),
                "C ABI realloc shrink should preserve kept prefix");
    }

    void* zero = ump_realloc(pool, shrunk, 0);
    require(zero == nullptr, "C ABI realloc to zero should free and return null");
    ump_pool_destroy(pool);
}

void c_api_stats_reports_basic_counters_and_respects_struct_size() {
    ump_pool* pool = ump_pool_create(nullptr);
    require(pool != nullptr, "C ABI should create pool for stats");

    void* ptr = ump_alloc(pool, 24);
    require(ptr != nullptr, "C ABI stats setup allocation should succeed");

    ump_pool_stats stats;
    ump_pool_stats_init(&stats);
    require(ump_pool_get_stats(pool, &stats) == 1, "C ABI stats query should succeed");
    require(stats.allocation_count >= 1, "C ABI stats should report allocations");
    require(stats.live_allocation_count >= 1, "C ABI stats should report live allocations");
    require(stats.current_bytes >= 24, "C ABI stats should report current bytes");
    require(stats.span_count >= 1, "C ABI stats should report tracked small spans");
    require(stats.span_total_blocks >= stats.span_live_blocks,
            "C ABI stats should report total span blocks");
    require(stats.span_live_blocks >= 1,
            "C ABI stats should report live span blocks");
    require(stats.span_total_blocks ==
                stats.span_live_blocks + stats.span_central_free_blocks +
                    stats.span_thread_cached_blocks + stats.span_remote_pending_blocks +
                    stats.span_quarantine_blocks + stats.span_uninitialized_blocks,
            "C ABI span accounting should balance");
    require(stats.metadata_reserved_bytes > 0,
            "C ABI stats should report reserved pool metadata bytes");
    require(stats.metadata_live_bytes > 0,
            "C ABI stats should report live pool metadata bytes");
    require(stats.metadata_reserved_bytes >= stats.metadata_live_bytes,
            "C ABI metadata reserved bytes should cover live metadata bytes");
    require(stats.metadata_reserved_bytes > stats.current_bytes,
            "C ABI metadata reserved bytes should be separate from current user bytes");

    ump_pool_stats partial;
    ump_pool_stats_init(&partial);
    partial.struct_size = offsetof(ump_pool_stats, peak_bytes);
    partial.peak_bytes = 123456;
    require(ump_pool_get_stats(pool, &partial) == 1,
            "C ABI partial stats query should succeed");
    require(partial.current_bytes >= 24, "C ABI partial stats should fill known fields");
    require(partial.peak_bytes == 123456,
            "C ABI partial stats should not write past struct_size");

    ump_pool_stats old_stats;
    ump_pool_stats_init(&old_stats);
    old_stats.struct_size = offsetof(ump_pool_stats, span_count);
    old_stats.span_count = 987654;
    require(ump_pool_get_stats(pool, &old_stats) == 1,
            "C ABI old stats struct should remain accepted");
    require(old_stats.live_allocation_count >= 1,
            "C ABI old stats struct should fill original trailing field");
    require(old_stats.span_count == 987654,
            "C ABI old stats struct should not write span fields past struct_size");

    ump_pool_stats old_metadata_stats;
    ump_pool_stats_init(&old_metadata_stats);
    old_metadata_stats.struct_size = offsetof(ump_pool_stats, metadata_reserved_bytes);
    old_metadata_stats.metadata_reserved_bytes = 424242;
    require(ump_pool_get_stats(pool, &old_metadata_stats) == 1,
            "C ABI span stats struct should remain accepted before metadata fields");
    require(old_metadata_stats.span_count >= 1,
            "C ABI span stats struct should still fill span fields");
    require(old_metadata_stats.metadata_reserved_bytes == 424242,
            "C ABI span stats struct should not write metadata fields past struct_size");

    ump_free(pool, ptr);
    ump_pool_destroy(pool);
}
