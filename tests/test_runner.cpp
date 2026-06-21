#include "test_utils.hpp"

void fixed_pool_reserve_and_reuse();
void fixed_pool_alignment();
void fixed_pool_span_snapshot_tracks_chunk_counts();
void fixed_pool_rejects_foreign_and_double_free();
void object_pool_constructs_and_destroys();
void object_pool_reserve_and_reuse();
void object_pool_constructor_failure_rolls_back();
void object_pool_overaligned_type();
void arena_trivial_types_skip_destructor_records();
void arena_reset_destroys_non_trivial_objects_once();
void arena_mark_rewind_reuses_space_and_destroys_rewound_objects();
void arena_constructor_failure_rolls_back();
void linear_arena_mark_rewind_reuses_space();
void linear_arena_rejects_overflowing_size();
void malloc_shim_malloc_free_and_usable_size();
void malloc_shim_calloc_zero_fills_and_checks_overflow();
void malloc_shim_realloc_preserves_data_and_zero_frees();
void malloc_shim_aligned_alloc_and_trim_work();
void memory_pool_small_allocation_reuses_size_class_block();
void memory_pool_unsized_deallocate_uses_radix_metadata();
void memory_pool_large_allocation_uses_page_provider();
void memory_pool_central_bins_use_metadata_provider_on_construction();
void memory_pool_small_spans_use_configured_page_provider();
void memory_pool_small_central_span_uses_configured_span_size();
void memory_pool_release_flushes_cached_blocks_through_span_page_map();
void memory_pool_options_min_slot_size_and_cache_alignment_are_honored();
void memory_pool_central_cache_limit_releases_empty_spans();
void memory_pool_enable_stats_false_suppresses_optional_counters();
void memory_pool_dump_stats_and_json_report_counters();
void metadata_allocator_reuses_destroyed_objects_and_releases_chunks();
void metadata_stl_allocator_routes_containers_through_metadata_allocator();
void memory_pool_large_allocations_use_configured_page_provider();
void memory_pool_page_provider_failure_returns_null_without_stats_pollution();
void default_page_provider_reports_page_size();
void default_page_provider_reserves_page_rounded_storage();
void default_page_provider_honors_over_page_alignment();
void memory_pool_explicit_alignment_is_honored();
void memory_pool_zero_size_allocation_is_deallocatable();
void memory_pool_usable_size_reports_live_allocations();
void memory_pool_radix_page_map_rejects_interior_free_without_losing_allocation();
void memory_pool_radix_metadata_lookup_survives_live_registry_growth();
void memory_pool_reallocate_preserves_data_and_old_block_on_failure();
void memory_pool_span_accounting_tracks_thread_cache_blocks();
void memory_pool_trim_clears_empty_span_accounting();
void pmr_vector_uses_pool_resource();
void pool_allocator_works_with_std_list();
void cache_aligned_allocator_returns_cache_aligned_storage();
void cache_aligned_allocator_honors_overaligned_type();
void radix_page_map_tracks_multiple_ranges_on_one_page();
void radix_page_map_tracks_cross_page_range();
void radix_page_map_uses_metadata_allocator_for_leaves();
void radix_page_map_uses_metadata_allocator_for_bucket_entries();
void c_api_create_alloc_free_with_null_options();
void c_api_options_struct_size_allows_partial_options();
void c_api_options_control_stats_and_cache_alignment();
void c_api_aligned_alloc_and_sized_free_work();
void c_api_invalid_inputs_are_noops_or_null();
void c_api_calloc_zero_fills_and_checks_overflow();
void c_api_realloc_preserves_data_when_resizing();
void c_api_stats_reports_basic_counters_and_respects_struct_size();
void memory_pool_stats_track_current_and_peak_bytes();
void memory_pool_stats_report_metadata_allocator_footprint();
void memory_pool_debug_light_detects_double_free();
void memory_pool_debug_light_detects_invalid_free();
void memory_pool_debug_light_detects_sized_mismatch();
void memory_pool_debug_light_records_poisoned_bytes();
void memory_pool_debug_full_detects_redzone_corruption();
void memory_pool_debug_full_quarantine_delays_reuse();
void memory_pool_debug_full_detects_use_after_free_on_quarantine_drain();
void memory_pool_debug_full_leak_report_lists_live_allocations();
void memory_pool_debug_full_leak_report_survives_live_registry_growth();
void memory_pool_trim_releases_empty_central_pool();
void process_memory_snapshot_reports_rss_when_available();
void memory_pool_trim_rss_observation_smoke();
void memory_pool_eager_purge_releases_empty_central_pool();
void memory_pool_multithread_same_thread_release_is_stable();
void memory_pool_thread_cache_hit_miss_and_refill_are_observable();
void memory_pool_thread_cache_limit_triggers_release_batch();
void memory_pool_release_flushes_current_thread_cache_to_central();
void memory_pool_thread_cache_can_outlive_pool_destruction();
void memory_pool_thread_cache_metadata_storage_survives_pool_destruction();
void memory_pool_remote_free_drains_to_owner_thread_cache();
void memory_pool_abandoned_owner_remote_free_is_drained_to_central();
void memory_pool_span_accounting_tracks_remote_pending_blocks();

int main() {
    int failures = 0;
    failures += run_test(fixed_pool_reserve_and_reuse, "fixed_pool reserve and reuse");
    failures += run_test(fixed_pool_alignment, "fixed_pool alignment");
    failures += run_test(fixed_pool_span_snapshot_tracks_chunk_counts,
                         "fixed_pool span snapshot tracks chunk counts");
    failures += run_test(fixed_pool_rejects_foreign_and_double_free,
                         "fixed_pool rejects foreign and double free");
    failures += run_test(object_pool_constructs_and_destroys, "object_pool construct/destroy");
    failures += run_test(object_pool_reserve_and_reuse, "object_pool reserve and reuse");
    failures += run_test(object_pool_constructor_failure_rolls_back,
                         "object_pool constructor failure rolls back");
    failures += run_test(object_pool_overaligned_type, "object_pool overaligned type");
    failures += run_test(arena_trivial_types_skip_destructor_records,
                         "arena trivial types skip destructor records");
    failures += run_test(arena_reset_destroys_non_trivial_objects_once,
                         "arena reset destroys non-trivial objects once");
    failures += run_test(arena_mark_rewind_reuses_space_and_destroys_rewound_objects,
                         "arena mark/rewind destroys and reuses");
    failures += run_test(arena_constructor_failure_rolls_back,
                         "arena constructor failure rolls back");
    failures += run_test(linear_arena_mark_rewind_reuses_space,
                         "linear_arena mark/rewind reuses space");
    failures += run_test(linear_arena_rejects_overflowing_size,
                         "linear_arena rejects overflowing size");
    failures += run_test(malloc_shim_malloc_free_and_usable_size,
                         "malloc_shim malloc/free and usable_size");
    failures += run_test(malloc_shim_calloc_zero_fills_and_checks_overflow,
                         "malloc_shim calloc zero fill and overflow");
    failures += run_test(malloc_shim_realloc_preserves_data_and_zero_frees,
                         "malloc_shim realloc preserves and zero frees");
    failures += run_test(malloc_shim_aligned_alloc_and_trim_work,
                         "malloc_shim aligned_alloc and trim");
    failures += run_test(memory_pool_small_allocation_reuses_size_class_block,
                         "memory_pool small allocation reuses size class block");
    failures += run_test(memory_pool_unsized_deallocate_uses_radix_metadata,
                         "memory_pool unsized deallocate uses radix metadata");
    failures += run_test(memory_pool_large_allocation_uses_page_provider,
                         "memory_pool large allocation uses page provider");
    failures += run_test(memory_pool_central_bins_use_metadata_provider_on_construction,
                         "memory_pool central bins use metadata provider");
    failures += run_test(memory_pool_small_spans_use_configured_page_provider,
                         "memory_pool small spans use configured page provider");
    failures += run_test(memory_pool_small_central_span_uses_configured_span_size,
                         "memory_pool small central span uses configured span size");
    failures += run_test(memory_pool_release_flushes_cached_blocks_through_span_page_map,
                         "memory_pool release flushes cached blocks through span page map");
    failures += run_test(memory_pool_options_min_slot_size_and_cache_alignment_are_honored,
                         "memory_pool options min slot and cache alignment");
    failures += run_test(memory_pool_central_cache_limit_releases_empty_spans,
                         "memory_pool central cache limit releases empty spans");
    failures += run_test(memory_pool_enable_stats_false_suppresses_optional_counters,
                         "memory_pool enable_stats false suppresses counters");
    failures += run_test(memory_pool_dump_stats_and_json_report_counters,
                         "memory_pool dump stats and json");
    failures += run_test(metadata_allocator_reuses_destroyed_objects_and_releases_chunks,
                         "metadata_allocator reuses objects and releases chunks");
    failures += run_test(metadata_stl_allocator_routes_containers_through_metadata_allocator,
                         "metadata_stl_allocator routes container storage");
    failures += run_test(memory_pool_large_allocations_use_configured_page_provider,
                         "memory_pool large allocations use configured page provider");
    failures += run_test(memory_pool_page_provider_failure_returns_null_without_stats_pollution,
                         "memory_pool page provider failure returns null");
    failures += run_test(default_page_provider_reports_page_size,
                         "default page provider reports page size");
    failures += run_test(default_page_provider_reserves_page_rounded_storage,
                         "default page provider reserves page-rounded storage");
    failures += run_test(default_page_provider_honors_over_page_alignment,
                         "default page provider honors over-page alignment");
    failures += run_test(memory_pool_explicit_alignment_is_honored,
                         "memory_pool explicit alignment");
    failures += run_test(memory_pool_zero_size_allocation_is_deallocatable,
                         "memory_pool zero-size allocation");
    failures += run_test(memory_pool_usable_size_reports_live_allocations,
                         "memory_pool usable_size reports live allocations");
    failures += run_test(memory_pool_radix_page_map_rejects_interior_free_without_losing_allocation,
                         "memory_pool radix page map rejects interior free");
    failures += run_test(memory_pool_radix_metadata_lookup_survives_live_registry_growth,
                         "memory_pool radix metadata lookup survives live registry growth");
    failures += run_test(memory_pool_reallocate_preserves_data_and_old_block_on_failure,
                         "memory_pool reallocate preserves data");
    failures += run_test(memory_pool_span_accounting_tracks_thread_cache_blocks,
                         "memory_pool span accounting tracks thread cache blocks");
    failures += run_test(memory_pool_trim_clears_empty_span_accounting,
                         "memory_pool trim clears empty span accounting");
    failures += run_test(pmr_vector_uses_pool_resource, "pmr vector uses pool resource");
    failures += run_test(pool_allocator_works_with_std_list, "pool_allocator with std::list");
    failures += run_test(cache_aligned_allocator_returns_cache_aligned_storage,
                         "cache_aligned_allocator alignment");
    failures += run_test(cache_aligned_allocator_honors_overaligned_type,
                         "cache_aligned_allocator honors over-aligned type");
    failures += run_test(radix_page_map_tracks_multiple_ranges_on_one_page,
                         "radix_page_map multiple ranges on one page");
    failures += run_test(radix_page_map_tracks_cross_page_range,
                         "radix_page_map cross-page range");
    failures += run_test(radix_page_map_uses_metadata_allocator_for_leaves,
                         "radix_page_map metadata allocator leaves");
    failures += run_test(radix_page_map_uses_metadata_allocator_for_bucket_entries,
                         "radix_page_map metadata allocator bucket entries");
    failures += run_test(c_api_create_alloc_free_with_null_options,
                         "C ABI create/alloc/free with null options");
    failures += run_test(c_api_options_struct_size_allows_partial_options,
                         "C ABI options struct_size partial options");
    failures += run_test(c_api_options_control_stats_and_cache_alignment,
                         "C ABI options stats and cache alignment");
    failures += run_test(c_api_aligned_alloc_and_sized_free_work,
                         "C ABI aligned alloc and sized free");
    failures += run_test(c_api_invalid_inputs_are_noops_or_null,
                         "C ABI invalid inputs are null/no-op");
    failures += run_test(c_api_calloc_zero_fills_and_checks_overflow,
                         "C ABI calloc zero fills and checks overflow");
    failures += run_test(c_api_realloc_preserves_data_when_resizing,
                         "C ABI realloc preserves data");
    failures += run_test(c_api_stats_reports_basic_counters_and_respects_struct_size,
                         "C ABI stats basic counters and struct_size");
    failures += run_test(memory_pool_stats_track_current_and_peak_bytes,
                         "memory_pool stats current and peak bytes");
    failures += run_test(memory_pool_stats_report_metadata_allocator_footprint,
                         "memory_pool stats metadata allocator footprint");
    failures += run_test(memory_pool_debug_light_detects_double_free,
                         "memory_pool debug light detects double free");
    failures += run_test(memory_pool_debug_light_detects_invalid_free,
                         "memory_pool debug light detects invalid free");
    failures += run_test(memory_pool_debug_light_detects_sized_mismatch,
                         "memory_pool debug light detects sized mismatch");
    failures += run_test(memory_pool_debug_light_records_poisoned_bytes,
                         "memory_pool debug light records poisoned bytes");
    failures += run_test(memory_pool_debug_full_detects_redzone_corruption,
                         "memory_pool debug full detects redzone corruption");
    failures += run_test(memory_pool_debug_full_quarantine_delays_reuse,
                         "memory_pool debug full quarantine delays reuse");
    failures += run_test(memory_pool_debug_full_detects_use_after_free_on_quarantine_drain,
                         "memory_pool debug full detects use-after-free");
    failures += run_test(memory_pool_debug_full_leak_report_lists_live_allocations,
                         "memory_pool debug full leak report");
    failures += run_test(memory_pool_debug_full_leak_report_survives_live_registry_growth,
                         "memory_pool debug full leak report after live registry growth");
    failures += run_test(memory_pool_trim_releases_empty_central_pool,
                         "memory_pool trim releases empty central pool");
    failures += run_test(process_memory_snapshot_reports_rss_when_available,
                         "process memory snapshot reports RSS when available");
    failures += run_test(memory_pool_trim_rss_observation_smoke,
                         "memory_pool trim RSS observation smoke");
    failures += run_test(memory_pool_eager_purge_releases_empty_central_pool,
                         "memory_pool eager purge releases empty central pool");
    failures += run_test(memory_pool_multithread_same_thread_release_is_stable,
                         "memory_pool multithread same-thread release");
    failures += run_test(memory_pool_thread_cache_hit_miss_and_refill_are_observable,
                         "memory_pool thread cache hit/miss/refill stats");
    failures += run_test(memory_pool_thread_cache_limit_triggers_release_batch,
                         "memory_pool thread cache release batch");
    failures += run_test(memory_pool_release_flushes_current_thread_cache_to_central,
                         "memory_pool release flushes cache to central");
    failures += run_test(memory_pool_thread_cache_can_outlive_pool_destruction,
                         "memory_pool thread cache can outlive pool destruction");
    failures += run_test(memory_pool_thread_cache_metadata_storage_survives_pool_destruction,
                         "memory_pool thread cache metadata storage survives pool destruction");
    failures += run_test(memory_pool_remote_free_drains_to_owner_thread_cache,
                         "memory_pool remote free drains to owner cache");
    failures += run_test(memory_pool_abandoned_owner_remote_free_is_drained_to_central,
                         "memory_pool abandoned owner remote free drains to central");
    failures += run_test(memory_pool_span_accounting_tracks_remote_pending_blocks,
                         "memory_pool span accounting tracks remote pending blocks");
    return failures == 0 ? 0 : 1;
}
