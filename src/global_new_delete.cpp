#include "universal_memory_pool/malloc_shim.hpp"

#include <cstddef>
#include <cstdlib>
#include <new>

#if defined(_WIN32)
#include <malloc.h>
#endif

namespace ump::malloc_shim::detail {
bool inside_malloc_shim() noexcept;
bool default_pool_initializing() noexcept;
} // namespace ump::malloc_shim::detail

namespace {

namespace shim_detail = ump::malloc_shim::detail;

thread_local bool g_inside_global_allocation = false;

class recursion_guard {
public:
    recursion_guard() noexcept : was_inside_(g_inside_global_allocation) {
        g_inside_global_allocation = true;
    }

    ~recursion_guard() {
        g_inside_global_allocation = was_inside_;
    }

    [[nodiscard]] bool was_inside() const noexcept {
        return was_inside_;
    }

private:
    bool was_inside_ = false;
};

[[nodiscard]] std::size_t normalized_size(std::size_t size) noexcept {
    return size == 0 ? 1 : size;
}

[[nodiscard]] std::size_t normalized_alignment(std::size_t alignment) noexcept {
    return alignment < alignof(void*) ? alignof(void*) : alignment;
}

[[nodiscard]] void* system_allocate(std::size_t size, std::size_t alignment) noexcept {
    size = normalized_size(size);
    alignment = normalized_alignment(alignment);

    if (alignment <= alignof(std::max_align_t)) {
        return std::malloc(size);
    }

#if defined(_WIN32)
    return _aligned_malloc(size, alignment);
#else
    void* ptr = nullptr;
    if (posix_memalign(&ptr, alignment, size) != 0) {
        return nullptr;
    }
    return ptr;
#endif
}

void system_deallocate(void* ptr, std::size_t alignment) noexcept {
    if (ptr == nullptr) {
        return;
    }

#if defined(_WIN32)
    if (alignment > alignof(std::max_align_t)) {
        _aligned_free(ptr);
        return;
    }
#else
    (void)alignment;
#endif
    std::free(ptr);
}

[[nodiscard]] void* pool_allocate(std::size_t size, std::size_t alignment) noexcept {
    if (alignment <= alignof(std::max_align_t)) {
        return ump::malloc_shim::malloc(size);
    }
    return ump::malloc_shim::aligned_alloc(alignment, size);
}

[[nodiscard]] void* allocate_impl(std::size_t size,
                                  std::size_t alignment,
                                  bool throw_on_failure) {
    if (g_inside_global_allocation || shim_detail::inside_malloc_shim() ||
        shim_detail::default_pool_initializing()) {
        void* ptr = system_allocate(size, alignment);
        if (ptr == nullptr && throw_on_failure) {
            throw std::bad_alloc();
        }
        return ptr;
    }

    recursion_guard guard;
    void* ptr = pool_allocate(size, alignment);
    if (ptr == nullptr && throw_on_failure) {
        throw std::bad_alloc();
    }
    return ptr;
}

void deallocate_impl(void* ptr, std::size_t alignment) noexcept {
    if (ptr == nullptr) {
        return;
    }

    if (g_inside_global_allocation) {
        system_deallocate(ptr, alignment);
        return;
    }

    recursion_guard guard;
    if (ump::malloc_shim::usable_size(ptr) != 0) {
        ump::malloc_shim::free(ptr);
        return;
    }

    system_deallocate(ptr, alignment);
}

} // namespace

void* operator new(std::size_t size) {
    return allocate_impl(size, alignof(std::max_align_t), true);
}

void* operator new[](std::size_t size) {
    return allocate_impl(size, alignof(std::max_align_t), true);
}

void* operator new(std::size_t size, std::align_val_t alignment) {
    return allocate_impl(size, static_cast<std::size_t>(alignment), true);
}

void* operator new[](std::size_t size, std::align_val_t alignment) {
    return allocate_impl(size, static_cast<std::size_t>(alignment), true);
}

void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    try {
        return allocate_impl(size, alignof(std::max_align_t), false);
    } catch (...) {
        return nullptr;
    }
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
    try {
        return allocate_impl(size, alignof(std::max_align_t), false);
    } catch (...) {
        return nullptr;
    }
}

void* operator new(std::size_t size,
                   std::align_val_t alignment,
                   const std::nothrow_t&) noexcept {
    try {
        return allocate_impl(size, static_cast<std::size_t>(alignment), false);
    } catch (...) {
        return nullptr;
    }
}

void* operator new[](std::size_t size,
                     std::align_val_t alignment,
                     const std::nothrow_t&) noexcept {
    try {
        return allocate_impl(size, static_cast<std::size_t>(alignment), false);
    } catch (...) {
        return nullptr;
    }
}

void operator delete(void* ptr) noexcept {
    deallocate_impl(ptr, alignof(std::max_align_t));
}

void operator delete[](void* ptr) noexcept {
    deallocate_impl(ptr, alignof(std::max_align_t));
}

void operator delete(void* ptr, std::size_t) noexcept {
    deallocate_impl(ptr, alignof(std::max_align_t));
}

void operator delete[](void* ptr, std::size_t) noexcept {
    deallocate_impl(ptr, alignof(std::max_align_t));
}

void operator delete(void* ptr, std::align_val_t alignment) noexcept {
    deallocate_impl(ptr, static_cast<std::size_t>(alignment));
}

void operator delete[](void* ptr, std::align_val_t alignment) noexcept {
    deallocate_impl(ptr, static_cast<std::size_t>(alignment));
}

void operator delete(void* ptr, std::size_t, std::align_val_t alignment) noexcept {
    deallocate_impl(ptr, static_cast<std::size_t>(alignment));
}

void operator delete[](void* ptr, std::size_t, std::align_val_t alignment) noexcept {
    deallocate_impl(ptr, static_cast<std::size_t>(alignment));
}

void operator delete(void* ptr, const std::nothrow_t&) noexcept {
    deallocate_impl(ptr, alignof(std::max_align_t));
}

void operator delete[](void* ptr, const std::nothrow_t&) noexcept {
    deallocate_impl(ptr, alignof(std::max_align_t));
}

void operator delete(void* ptr,
                     std::align_val_t alignment,
                     const std::nothrow_t&) noexcept {
    deallocate_impl(ptr, static_cast<std::size_t>(alignment));
}

void operator delete[](void* ptr,
                       std::align_val_t alignment,
                       const std::nothrow_t&) noexcept {
    deallocate_impl(ptr, static_cast<std::size_t>(alignment));
}
