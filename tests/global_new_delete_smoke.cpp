#include "universal_memory_pool/malloc_shim.hpp"

#include <cstdint>
#include <cstdio>
#include <new>

namespace {

struct sample {
    int value = 0;
};

struct alignas(64) over_aligned {
    int value = 0;
};

[[nodiscard]] bool is_aligned(void* ptr, std::size_t alignment) noexcept {
    return (reinterpret_cast<std::uintptr_t>(ptr) % alignment) == 0;
}

int fail(int code, const char* message) {
    std::fprintf(stderr, "global_new_delete_smoke failure: %s\n", message);
    return code;
}

} // namespace

int main() {
    const auto before = ump::malloc_shim::stats();

    void* raw = ::operator new(24);
    if (ump::malloc_shim::usable_size(raw) < 24) {
        return fail(1, "plain operator new should be owned by malloc_shim");
    }
    ::operator delete(raw);
    if (ump::malloc_shim::usable_size(raw) != 0) {
        return fail(2, "plain operator delete should release malloc_shim allocation");
    }

    auto* object = new sample{42};
    if (object->value != 42 || ump::malloc_shim::usable_size(object) < sizeof(sample)) {
        return fail(3, "new object should be owned by malloc_shim");
    }
    delete object;

    auto* array = new int[8]{};
    for (int index = 0; index < 8; ++index) {
        array[index] = index;
    }
    delete[] array;

    auto* aligned = new over_aligned{7};
    if (aligned->value != 7 || !is_aligned(aligned, alignof(over_aligned)) ||
        ump::malloc_shim::usable_size(aligned) < sizeof(over_aligned)) {
        return fail(4, "over-aligned new should be aligned and owned by malloc_shim");
    }
    delete aligned;

    void* aligned_raw = ::operator new(96, std::align_val_t{64});
    if (!is_aligned(aligned_raw, 64) || ump::malloc_shim::usable_size(aligned_raw) < 96) {
        return fail(5, "aligned operator new should honor alignment");
    }
    ::operator delete(aligned_raw, std::align_val_t{64});

    auto* nothrow_array = new (std::nothrow) char[32];
    if (nothrow_array == nullptr || ump::malloc_shim::usable_size(nothrow_array) < 32) {
        return fail(6, "nothrow new[] should be owned by malloc_shim");
    }
    delete[] nothrow_array;

    const auto after = ump::malloc_shim::stats();
    if (after.current_bytes != before.current_bytes) {
        return fail(7, "global new/delete smoke should leave no additional live bytes");
    }
    if (after.allocation_count < before.allocation_count + 6 ||
        after.deallocation_count < before.deallocation_count + 6) {
        return fail(8, "global new/delete smoke should update allocation counters");
    }

    std::printf("global_new_delete=ok allocations=%llu deallocations=%llu current=%llu\n",
                static_cast<unsigned long long>(after.allocation_count),
                static_cast<unsigned long long>(after.deallocation_count),
                static_cast<unsigned long long>(after.current_bytes));
    return 0;
}
