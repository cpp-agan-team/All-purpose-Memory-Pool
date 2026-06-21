#pragma once

#include <cstddef>
#include <cstdint>

namespace ump {

struct memory_pool_stats {
    std::uint64_t allocation_count = 0;
    std::uint64_t deallocation_count = 0;
    std::uint64_t current_bytes = 0;
    std::uint64_t peak_bytes = 0;
    std::uint64_t requested_bytes = 0;
    std::uint64_t usable_bytes = 0;
    std::uint64_t slot_bytes = 0;
    std::uint64_t page_bytes = 0;
    std::uint64_t dirty_page_bytes = 0;
    std::uint64_t purged_bytes = 0;
    std::uint64_t released_bytes = 0;
    std::uint64_t remote_free_count = 0;
    std::uint64_t remote_free_drained = 0;
    std::uint64_t thread_cache_hits = 0;
    std::uint64_t thread_cache_misses = 0;
    std::uint64_t thread_cache_refill_count = 0;
    std::uint64_t thread_cache_release_count = 0;
    std::uint64_t central_cache_hits = 0;
    std::uint64_t os_allocations = 0;
    std::uint64_t os_deallocations = 0;
    std::uint64_t invalid_free_count = 0;
    std::uint64_t double_free_count = 0;
    std::uint64_t size_mismatch_count = 0;
    std::uint64_t redzone_corruption_count = 0;
    std::uint64_t canary_mismatch_count = 0;
    std::uint64_t use_after_free_count = 0;
    std::uint64_t poisoned_bytes = 0;
    std::uint64_t quarantined_bytes = 0;
    std::uint64_t quarantine_count = 0;
    std::uint64_t live_allocation_count = 0;
    std::uint64_t leak_count = 0;
    std::uint64_t span_count = 0;
    std::uint64_t span_total_blocks = 0;
    std::uint64_t span_live_blocks = 0;
    std::uint64_t span_central_free_blocks = 0;
    std::uint64_t span_thread_cached_blocks = 0;
    std::uint64_t span_remote_pending_blocks = 0;
    std::uint64_t span_quarantine_blocks = 0;
    std::uint64_t span_uninitialized_blocks = 0;
    std::uint64_t metadata_reserved_bytes = 0;
    std::uint64_t metadata_live_bytes = 0;

    std::size_t block_size = 0;
    std::size_t slot_size_value = 0;
    std::size_t capacity_blocks = 0;
    std::size_t in_use_blocks = 0;
    std::size_t free_blocks = 0;
};

struct allocation_result {
    void* ptr = nullptr;
    std::size_t requested_size = 0;
    std::size_t usable_size = 0;
    std::size_t slot_size = 0;
};

} // namespace ump
