#include "universal_memory_pool/malloc_shim.hpp"

#include <cstring>
#include <iostream>

int main() {
    auto* text = static_cast<char*>(ump::malloc_shim::malloc(6));
    if (text == nullptr) {
        return 1;
    }

    std::memcpy(text, "hello", 6);
    auto* grown = static_cast<char*>(ump::malloc_shim::realloc(text, 16));
    if (grown == nullptr) {
        ump::malloc_shim::free(text);
        return 1;
    }
    std::memcpy(grown + 5, " shim", 6);

    void* zeroed = ump::malloc_shim::calloc(4, 8);
    void* aligned = ump::malloc_shim::aligned_alloc(64, 32);
    if (zeroed == nullptr || aligned == nullptr) {
        ump::malloc_shim::free(grown);
        ump::malloc_shim::free(zeroed);
        ump::malloc_shim::free(aligned);
        return 1;
    }

    const auto usable = ump::malloc_shim::usable_size(grown);
    ump::malloc_shim::free(grown);
    ump::malloc_shim::free(zeroed);
    ump::malloc_shim::free(aligned);
    ump::malloc_shim::trim();

    const auto stats = ump::malloc_shim::stats();
    std::cout << "malloc_shim=ok"
              << " usable=" << usable
              << " allocations=" << stats.allocation_count
              << " deallocations=" << stats.deallocation_count
              << " current=" << stats.current_bytes << '\n';
}
