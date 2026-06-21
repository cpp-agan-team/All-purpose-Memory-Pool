#include "universal_memory_pool/memory_pool.hpp"
#include "universal_memory_pool/system_stats.hpp"

#include <cstring>
#include <iostream>
#include <vector>

namespace {

std::uint64_t rss_or_zero(const ump::process_memory_snapshot& snapshot) noexcept {
    return snapshot.available ? snapshot.resident_set_bytes : 0;
}

} // namespace

int main() {
    ump::pool_options options;
    options.enable_thread_cache = false;
    ump::memory_pool pool(options);

    const auto rss_before = ump::current_process_memory();

    std::vector<void*> blocks;
    blocks.reserve(4096);
    for (int index = 0; index < 4096; ++index) {
        void* block = pool.allocate(48);
        if (block == nullptr) {
            return 1;
        }
        std::memset(block, 0xA5, 48);
        blocks.push_back(block);
    }

    const auto rss_after_alloc = ump::current_process_memory();

    for (void* block : blocks) {
        pool.deallocate(block);
    }

    const auto stats_before_trim = pool.stats();
    const auto rss_after_free = ump::current_process_memory();

    pool.trim();

    const auto stats_after_trim = pool.stats();
    const auto rss_after_trim = ump::current_process_memory();

    std::cout << "rss_available=" << (rss_before.available ? 1 : 0)
              << " rss_before=" << rss_or_zero(rss_before)
              << " rss_after_alloc=" << rss_or_zero(rss_after_alloc)
              << " rss_after_free=" << rss_or_zero(rss_after_free)
              << " rss_after_trim=" << rss_or_zero(rss_after_trim)
              << " dirty_before=" << stats_before_trim.dirty_page_bytes
              << " dirty_after=" << stats_after_trim.dirty_page_bytes
              << " purged=" << stats_after_trim.purged_bytes
              << " released=" << stats_after_trim.released_bytes << '\n';
}
