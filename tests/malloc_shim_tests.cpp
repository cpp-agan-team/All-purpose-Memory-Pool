#include "test_utils.hpp"

#include "universal_memory_pool/malloc_shim.hpp"

#include <cstring>
#include <cstdint>
#include <limits>

void malloc_shim_malloc_free_and_usable_size() {
    void* ptr = ump::malloc_shim::malloc(24);
    require(ptr != nullptr, "malloc_shim malloc should return storage");
    require(ump::malloc_shim::usable_size(ptr) >= 24,
            "malloc_shim usable_size should report live allocation capacity");

    ump::malloc_shim::free(ptr);
    require(ump::malloc_shim::usable_size(ptr) == 0,
            "malloc_shim usable_size should return zero after free");
}

void malloc_shim_calloc_zero_fills_and_checks_overflow() {
    auto* ptr = static_cast<unsigned char*>(ump::malloc_shim::calloc(8, 4));
    require(ptr != nullptr, "malloc_shim calloc should return storage");
    for (int index = 0; index < 32; ++index) {
        require(ptr[index] == 0, "malloc_shim calloc should zero-fill storage");
    }
    ump::malloc_shim::free(ptr);

    void* overflow = ump::malloc_shim::calloc(std::numeric_limits<std::size_t>::max(), 2);
    require(overflow == nullptr, "malloc_shim calloc overflow should return null");
}

void malloc_shim_realloc_preserves_data_and_zero_frees() {
    auto* ptr = static_cast<unsigned char*>(ump::malloc_shim::malloc(8));
    require(ptr != nullptr, "malloc_shim realloc source allocation should succeed");
    for (unsigned char index = 0; index < 8; ++index) {
        ptr[index] = static_cast<unsigned char>(index + 1);
    }

    auto* grown = static_cast<unsigned char*>(ump::malloc_shim::realloc(ptr, 32));
    require(grown != nullptr, "malloc_shim realloc grow should succeed");
    for (unsigned char index = 0; index < 8; ++index) {
        require(grown[index] == static_cast<unsigned char>(index + 1),
                "malloc_shim realloc grow should preserve prefix");
    }

    auto* shrunk = static_cast<unsigned char*>(ump::malloc_shim::realloc(grown, 4));
    require(shrunk != nullptr, "malloc_shim realloc shrink should succeed");
    for (unsigned char index = 0; index < 4; ++index) {
        require(shrunk[index] == static_cast<unsigned char>(index + 1),
                "malloc_shim realloc shrink should preserve prefix");
    }

    void* zero = ump::malloc_shim::realloc(shrunk, 0);
    require(zero == nullptr, "malloc_shim realloc to zero should free and return null");
}

void malloc_shim_aligned_alloc_and_trim_work() {
    void* ptr = ump::malloc_shim::aligned_alloc(64, 48);
    require(ptr != nullptr, "malloc_shim aligned_alloc should return storage");
    require(reinterpret_cast<std::uintptr_t>(ptr) % 64 == 0,
            "malloc_shim aligned_alloc should honor alignment");

    ump::malloc_shim::free(ptr);
    ump::malloc_shim::trim();
    require(ump::malloc_shim::stats().current_bytes == 0,
            "malloc_shim trim should leave no live bytes after free");
}
