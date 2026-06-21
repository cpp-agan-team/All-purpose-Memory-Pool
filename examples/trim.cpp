#include "universal_memory_pool/memory_pool.hpp"

#include <iostream>
#include <vector>

int main() {
    ump::pool_options options;
    options.enable_thread_cache = false;
    ump::memory_pool pool(options);

    std::vector<void*> blocks;
    blocks.reserve(128);
    for (int index = 0; index < 128; ++index) {
        blocks.push_back(pool.allocate(48));
    }
    for (void* block : blocks) {
        pool.deallocate(block);
    }

    const auto before = pool.stats();
    pool.trim();
    const auto after = pool.stats();

    std::cout << "dirty_before=" << before.dirty_page_bytes
              << " dirty_after=" << after.dirty_page_bytes
              << " purged=" << after.purged_bytes
              << " released=" << after.released_bytes << '\n';
}
