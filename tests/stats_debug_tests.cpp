#include "test_utils.hpp"

#include "universal_memory_pool/memory_pool.hpp"
#include "universal_memory_pool/system_stats.hpp"

#include <cstring>
#include <sstream>
#include <string>
#include <vector>

void memory_pool_stats_track_current_and_peak_bytes() {
    ump::memory_pool pool;
    void* first = pool.allocate(24);
    const auto after_first = pool.stats();
    void* second = pool.allocate(40);
    const auto after_second = pool.stats();

    require(after_first.current_bytes > 0, "current bytes should increase after allocation");
    require(after_second.current_bytes > after_first.current_bytes,
            "current bytes should increase after second allocation");
    require(after_second.peak_bytes >= after_second.current_bytes,
            "peak should be at least current bytes");

    pool.deallocate(first);
    pool.deallocate(second);
    const auto after_free = pool.stats();
    require(after_free.current_bytes == 0, "current bytes should return to zero");
    require(after_free.peak_bytes == after_second.peak_bytes, "peak bytes should be retained");
}

void memory_pool_stats_report_metadata_allocator_footprint() {
    ump::pool_options options;
    options.enable_thread_cache = false;
    ump::memory_pool pool(options);

    const auto after_construct = pool.stats();
    require(after_construct.metadata_reserved_bytes > 0,
            "metadata stats should report reserved pool metadata bytes");
    require(after_construct.metadata_live_bytes > 0,
            "metadata stats should report live pool metadata bytes");
    require(after_construct.metadata_reserved_bytes >= after_construct.metadata_live_bytes,
            "metadata reserved bytes should cover live metadata bytes");
    require(after_construct.current_bytes == 0,
            "metadata stats should not be mixed into current user bytes");

    void* ptr = pool.allocate(48);
    require(ptr != nullptr, "metadata stats allocation should succeed");
    const auto after_alloc = pool.stats();
    require(after_alloc.current_bytes >= 48,
            "metadata stats test should still report user bytes separately");
    require(after_alloc.metadata_reserved_bytes >= after_construct.metadata_reserved_bytes,
            "metadata reserved bytes should be stable or grow after allocation");
    require(after_alloc.metadata_live_bytes >= after_construct.metadata_live_bytes,
            "metadata live bytes should be stable or grow after metadata allocation");
    require(after_alloc.metadata_reserved_bytes >= after_alloc.metadata_live_bytes,
            "metadata reserved bytes should cover live metadata bytes after allocation");

    pool.deallocate(ptr);
    const auto after_free = pool.stats();
    require(after_free.current_bytes == 0,
            "metadata stats deallocation should return user bytes to zero");
    require(after_free.metadata_reserved_bytes > 0,
            "metadata chunks should remain observable while the pool is alive");
}

void memory_pool_debug_light_detects_double_free() {
    ump::pool_options options;
    options.debug = ump::debug_mode::light;
    ump::memory_pool pool(options);

    void* ptr = pool.allocate(24);
    pool.deallocate(ptr);
    pool.deallocate(ptr);

    require(pool.stats().double_free_count == 1, "debug light should count double free");
}

void memory_pool_debug_light_detects_invalid_free() {
    ump::pool_options options;
    options.debug = ump::debug_mode::light;
    ump::memory_pool pool(options);

    int not_from_pool = 0;
    pool.deallocate(&not_from_pool);

    require(pool.stats().invalid_free_count == 1, "debug light should count invalid free");
}

void memory_pool_debug_light_detects_sized_mismatch() {
    ump::pool_options options;
    options.debug = ump::debug_mode::light;
    ump::memory_pool pool(options);

    void* ptr = pool.allocate(24);
    pool.deallocate_sized(ptr, 25);

    require(pool.stats().size_mismatch_count == 1,
            "debug light should count sized deallocate mismatch");
}

void memory_pool_debug_light_records_poisoned_bytes() {
    ump::pool_options options;
    options.debug = ump::debug_mode::light;
    ump::memory_pool pool(options);

    void* ptr = pool.allocate(24);
    const auto usable = pool.allocate_at_least(16);
    pool.deallocate(ptr);
    pool.deallocate(usable.ptr);

    require(pool.stats().poisoned_bytes >= 40, "debug light should record poisoned bytes");
}

void memory_pool_debug_full_detects_redzone_corruption() {
    ump::pool_options options;
    options.debug = ump::debug_mode::full;
    ump::memory_pool pool(options);

    auto* ptr = static_cast<unsigned char*>(pool.allocate(8));
    ptr[8] = 0xAA;
    pool.deallocate(ptr);

    require(pool.stats().redzone_corruption_count >= 1,
            "debug full should count redzone corruption");
}

void memory_pool_debug_full_quarantine_delays_reuse() {
    ump::pool_options options;
    options.debug = ump::debug_mode::full;
    options.debug_quarantine_limit = 1024 * 1024;
    ump::memory_pool pool(options);

    void* first = pool.allocate(32);
    pool.deallocate(first);
    void* second = pool.allocate(32);
    pool.deallocate(second);

    require(first != second, "quarantine should delay address reuse");
    require(pool.stats().quarantine_count >= 1, "quarantine count should be observable");
}

void memory_pool_debug_full_detects_use_after_free_on_quarantine_drain() {
    ump::pool_options options;
    options.debug = ump::debug_mode::full;
    options.debug_quarantine_limit = 1024 * 1024;
    ump::memory_pool pool(options);

    auto* ptr = static_cast<unsigned char*>(pool.allocate(16));
    pool.deallocate(ptr);
    ptr[0] = 0xEE;
    pool.trim();

    require(pool.stats().use_after_free_count >= 1,
            "debug full should detect poison changes while draining quarantine");
}

void memory_pool_debug_full_leak_report_lists_live_allocations() {
    ump::pool_options options;
    options.debug = ump::debug_mode::full;
    ump::memory_pool pool(options);

    void* ptr = pool.allocate(24);
    std::ostringstream output;
    pool.dump_leaks(output);

    require(output.str().find("live_allocations=1") != std::string::npos,
            "leak report should include live allocation count");
    require(pool.stats().leak_count == 1, "stats should expose live leak count");
    pool.deallocate(ptr);
}

void memory_pool_debug_full_leak_report_survives_live_registry_growth() {
    ump::pool_options options;
    options.debug = ump::debug_mode::full;
    ump::memory_pool pool(options);

    std::vector<void*> pointers;
    pointers.reserve(160);
    for (int index = 0; index < 160; ++index) {
        void* ptr = pool.allocate(16 + static_cast<std::size_t>(index % 5));
        require(ptr != nullptr, "debug leak registry growth allocation should succeed");
        pointers.push_back(ptr);
    }

    std::ostringstream output;
    pool.dump_leaks(output);

    require(output.str().find("live_allocations=160") != std::string::npos,
            "leak report should enumerate live registry after allocation growth");
    require(pool.stats().leak_count == 160,
            "stats should count live registry allocations after allocation growth");

    for (void* ptr : pointers) {
        pool.deallocate(ptr);
    }
    require(pool.stats().leak_count == 0,
            "live registry leak count should clear after every allocation is freed");
}

void memory_pool_trim_releases_empty_central_pool() {
    ump::pool_options options;
    options.enable_thread_cache = false;
    ump::memory_pool pool(options);

    void* ptr = pool.allocate(48);
    pool.deallocate(ptr);
    const auto before = pool.stats();
    pool.trim();
    const auto after = pool.stats();

    require(before.dirty_page_bytes > 0, "central free block should count as dirty");
    require(after.purged_bytes > before.purged_bytes, "trim should increase purged bytes");
    require(after.released_bytes > before.released_bytes, "trim should increase released bytes");
    require(after.dirty_page_bytes == 0, "trim should clear dirty bytes for empty pools");
}

void process_memory_snapshot_reports_rss_when_available() {
    const auto snapshot = ump::current_process_memory();
    if (snapshot.available) {
        require(snapshot.resident_set_bytes > 0,
                "available process RSS snapshot should report non-zero bytes");
    }
}

void memory_pool_trim_rss_observation_smoke() {
    ump::pool_options options;
    options.enable_thread_cache = false;
    ump::memory_pool pool(options);

    const auto rss_before = ump::current_process_memory();
    std::vector<void*> blocks;
    blocks.reserve(512);
    for (int index = 0; index < 512; ++index) {
        void* block = pool.allocate(48);
        require(block != nullptr, "rss smoke allocation should succeed");
        std::memset(block, 0x5A, 48);
        blocks.push_back(block);
    }

    const auto rss_after_alloc = ump::current_process_memory();
    for (void* block : blocks) {
        pool.deallocate(block);
    }

    const auto before_trim = pool.stats();
    const auto rss_after_free = ump::current_process_memory();
    pool.trim();
    const auto after_trim = pool.stats();
    const auto rss_after_trim = ump::current_process_memory();

    require(before_trim.dirty_page_bytes > 0,
            "rss smoke should observe dirty bytes before trim");
    require(after_trim.purged_bytes > before_trim.purged_bytes,
            "rss smoke trim should increase purged bytes");
    require(after_trim.released_bytes > before_trim.released_bytes,
            "rss smoke trim should increase released bytes");
    require(after_trim.dirty_page_bytes == 0,
            "rss smoke trim should clear dirty bytes for empty pools");

    if (rss_before.available || rss_after_alloc.available || rss_after_free.available ||
        rss_after_trim.available) {
        require(rss_before.available && rss_after_alloc.available && rss_after_free.available &&
                    rss_after_trim.available,
                "rss smoke snapshots should have consistent availability");
    }
}

void memory_pool_eager_purge_releases_empty_central_pool() {
    ump::pool_options options;
    options.enable_thread_cache = false;
    options.purge = ump::purge_policy::eager;
    ump::memory_pool pool(options);

    void* ptr = pool.allocate(48);
    pool.deallocate(ptr);

    const auto stats = pool.stats();
    require(stats.purged_bytes > 0, "eager purge should record purged bytes");
    require(stats.released_bytes > 0, "eager purge should record released bytes");
}
