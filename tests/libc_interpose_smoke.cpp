#include "universal_memory_pool/malloc_shim.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

#if !defined(_WIN32)
#include <dlfcn.h>
#include <sys/mman.h>
#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif

extern "C" std::size_t malloc_usable_size(void* ptr) noexcept;
extern "C" void* reallocarray(void* ptr, std::size_t count, std::size_t size) noexcept;
#endif

namespace {

[[nodiscard]] bool is_aligned(void* ptr, std::size_t alignment) noexcept {
    return (reinterpret_cast<std::uintptr_t>(ptr) % alignment) == 0;
}

int fail(int code, const char* message) {
    std::fprintf(stderr, "libc_interpose_smoke failure: %s\n", message);
    return code;
}

} // namespace

int main() {
    const auto before = ump::malloc_shim::stats();

    void* raw = std::malloc(48);
    if (raw == nullptr || ump::malloc_shim::usable_size(raw) < 48) {
        return fail(1, "malloc should be owned by malloc_shim");
    }
#if !defined(_WIN32)
    if (malloc_usable_size(raw) < 48) {
        return fail(14, "malloc_usable_size should report shim allocation size");
    }
#endif
    std::free(raw);
    if (ump::malloc_shim::usable_size(raw) != 0) {
        return fail(2, "free should release malloc_shim allocation");
    }

    auto* zeroed = static_cast<unsigned char*>(std::calloc(8, 4));
    if (zeroed == nullptr || ump::malloc_shim::usable_size(zeroed) < 32) {
        return fail(3, "calloc should be owned by malloc_shim");
    }
    for (std::size_t index = 0; index < 32; ++index) {
        if (zeroed[index] != 0) {
            return fail(4, "calloc should zero-fill allocation");
        }
    }
    std::free(zeroed);

    volatile std::size_t overflowing_count = std::numeric_limits<std::size_t>::max();
    void* overflow = std::calloc(overflowing_count, 2);
    if (overflow != nullptr) {
        return fail(5, "calloc overflow should return null");
    }

    auto* data = static_cast<unsigned char*>(std::malloc(8));
    if (data == nullptr) {
        return fail(6, "realloc source allocation should succeed");
    }
    for (std::size_t index = 0; index < 8; ++index) {
        data[index] = static_cast<unsigned char>(index + 1);
    }

    auto* grown = static_cast<unsigned char*>(std::realloc(data, 64));
    if (grown == nullptr || ump::malloc_shim::usable_size(grown) < 64) {
        return fail(7, "realloc grow should be owned by malloc_shim");
    }
    for (std::size_t index = 0; index < 8; ++index) {
        if (grown[index] != static_cast<unsigned char>(index + 1)) {
            return fail(8, "realloc grow should preserve prefix");
        }
    }

    void* zero = std::realloc(grown, 0);
    if (zero != nullptr) {
        return fail(9, "realloc to zero should free and return null");
    }

#if !defined(_WIN32)
    void* page = mmap(nullptr,
                      4096,
                      PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS,
                      -1,
                      0);
    if (page == MAP_FAILED) {
        return fail(19, "mmap setup should succeed");
    }
    if (malloc_usable_size(page) != 0) {
        munmap(page, 4096);
        return fail(20, "malloc_usable_size should reject unknown mmap pointer safely");
    }
    munmap(page, 4096);

    using real_malloc_fn = void* (*)(std::size_t);
    auto* real_malloc = reinterpret_cast<real_malloc_fn>(dlsym(RTLD_NEXT, "malloc"));
    if (real_malloc != nullptr) {
        auto* foreign = static_cast<unsigned char*>(real_malloc(8));
        if (foreign == nullptr) {
            return fail(21, "real malloc setup should succeed");
        }
        for (std::size_t index = 0; index < 8; ++index) {
            foreign[index] = static_cast<unsigned char>(index + 21);
        }
        auto* foreign_grown = static_cast<unsigned char*>(std::realloc(foreign, 32));
        if (foreign_grown == nullptr) {
            return fail(22, "foreign realloc should be delegated instead of failing");
        }
        for (std::size_t index = 0; index < 8; ++index) {
            if (foreign_grown[index] != static_cast<unsigned char>(index + 21)) {
                std::free(foreign_grown);
                return fail(23, "foreign realloc should preserve prefix");
            }
        }
        std::free(foreign_grown);
    }

    auto* array = static_cast<unsigned char*>(std::malloc(8));
    if (array == nullptr) {
        return fail(15, "reallocarray source allocation should succeed");
    }
    for (std::size_t index = 0; index < 8; ++index) {
        array[index] = static_cast<unsigned char>(index + 11);
    }
    auto* bigger = static_cast<unsigned char*>(reallocarray(array, 16, 4));
    if (bigger == nullptr || ump::malloc_shim::usable_size(bigger) < 64) {
        return fail(16, "reallocarray grow should be owned by malloc_shim");
    }
    for (std::size_t index = 0; index < 8; ++index) {
        if (bigger[index] != static_cast<unsigned char>(index + 11)) {
            return fail(17, "reallocarray grow should preserve prefix");
        }
    }
    volatile std::size_t overflowing_reallocarray_count =
        std::numeric_limits<std::size_t>::max();
    void* reallocarray_overflow = reallocarray(bigger, overflowing_reallocarray_count, 2);
    if (reallocarray_overflow != nullptr) {
        return fail(18, "reallocarray overflow should return null");
    }
    std::free(bigger);
#endif

    void* aligned = std::aligned_alloc(64, 96);
    if (aligned == nullptr || !is_aligned(aligned, 64) ||
        ump::malloc_shim::usable_size(aligned) < 96) {
        return fail(10, "aligned_alloc should honor alignment and use malloc_shim");
    }
    std::free(aligned);

#if !defined(_WIN32)
    void* posix_aligned = nullptr;
    const int rc = posix_memalign(&posix_aligned, 128, 80);
    if (rc != 0 || posix_aligned == nullptr || !is_aligned(posix_aligned, 128) ||
        ump::malloc_shim::usable_size(posix_aligned) < 80) {
        return fail(11, "posix_memalign should honor alignment and use malloc_shim");
    }
    std::free(posix_aligned);
#endif

    const auto after = ump::malloc_shim::stats();
    if (after.current_bytes != before.current_bytes) {
        return fail(12, "libc interpose smoke should leave no additional live bytes");
    }
    if (after.allocation_count < before.allocation_count + 5 ||
        after.deallocation_count < before.deallocation_count + 5) {
        return fail(13, "libc interpose smoke should update allocation counters");
    }

    std::printf("libc_interpose=ok allocations=%llu deallocations=%llu live_delta=%lld\n",
                static_cast<unsigned long long>(after.allocation_count),
                static_cast<unsigned long long>(after.deallocation_count),
                static_cast<long long>(after.current_bytes - before.current_bytes));
    return 0;
}
