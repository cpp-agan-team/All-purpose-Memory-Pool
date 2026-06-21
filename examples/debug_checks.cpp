#include "universal_memory_pool/memory_pool.hpp"

#include <iostream>

int main() {
    ump::pool_options options;
    options.debug = ump::debug_mode::full;
    options.debug_quarantine_limit = 1024 * 1024;
    ump::memory_pool pool(options);

    auto* overflow = static_cast<unsigned char*>(pool.allocate(8));
    overflow[8] = 0xAA;
    pool.deallocate(overflow);

    auto* stale = static_cast<unsigned char*>(pool.allocate(16));
    pool.deallocate(stale);
    stale[0] = 0xEE;
    pool.trim();

    void* leak = pool.allocate(24);
    (void)leak;

    const auto stats = pool.stats();
    std::cout << "redzone=" << stats.redzone_corruption_count
              << " use_after_free=" << stats.use_after_free_count
              << " leaks=" << stats.leak_count << '\n';
    pool.dump_leaks(std::cout);
}
