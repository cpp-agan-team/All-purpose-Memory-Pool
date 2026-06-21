#include "universal_memory_pool/malloc_shim.hpp"

#include "universal_memory_pool/memory_pool.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <limits>
#include <new>

namespace ump::malloc_shim {

namespace {

alignas(memory_pool) unsigned char g_default_pool_storage[sizeof(memory_pool)];
std::atomic<memory_pool*> g_default_pool{nullptr};
std::atomic_flag g_default_pool_initializing = ATOMIC_FLAG_INIT;
std::atomic_bool g_default_pool_initializing_visible{false};
thread_local unsigned g_inside_malloc_shim_count = 0;

class shim_guard {
public:
    shim_guard() noexcept {
        ++g_inside_malloc_shim_count;
    }

    ~shim_guard() {
        --g_inside_malloc_shim_count;
    }
};

memory_pool& default_pool() {
    for (;;) {
        if (memory_pool* pool = g_default_pool.load(std::memory_order_acquire);
            pool != nullptr) {
            return *pool;
        }

        if (!g_default_pool_initializing.test_and_set(std::memory_order_acq_rel)) {
            g_default_pool_initializing_visible.store(true, std::memory_order_release);
            memory_pool* pool = nullptr;
            try {
                pool = ::new (static_cast<void*>(g_default_pool_storage)) memory_pool();
            } catch (...) {
                g_default_pool_initializing_visible.store(false, std::memory_order_release);
                g_default_pool_initializing.clear(std::memory_order_release);
                throw;
            }
            g_default_pool.store(pool, std::memory_order_release);
            g_default_pool_initializing_visible.store(false, std::memory_order_release);
            g_default_pool_initializing.clear(std::memory_order_release);
            return *pool;
        }

        while (g_default_pool_initializing_visible.load(std::memory_order_acquire)) {
            if (memory_pool* pool = g_default_pool.load(std::memory_order_acquire);
                pool != nullptr) {
                return *pool;
            }
        }
    }
}

} // namespace

namespace detail {

bool inside_malloc_shim() noexcept {
    return g_inside_malloc_shim_count != 0;
}

bool default_pool_initializing() noexcept {
    return g_default_pool_initializing_visible.load(std::memory_order_acquire);
}

} // namespace detail

void* malloc(std::size_t size) noexcept {
    shim_guard guard;
    try {
        return default_pool().allocate(size);
    } catch (...) {
        return nullptr;
    }
}

void* calloc(std::size_t count, std::size_t size) noexcept {
    shim_guard guard;
    if (count != 0 && size > std::numeric_limits<std::size_t>::max() / count) {
        return nullptr;
    }

    const std::size_t bytes = count * size;
    void* ptr = nullptr;
    try {
        ptr = default_pool().allocate(bytes);
    } catch (...) {
        return nullptr;
    }
    if (ptr == nullptr) {
        return nullptr;
    }
    std::memset(ptr, 0, bytes);
    return ptr;
}

void* realloc(void* ptr, std::size_t size) noexcept {
    shim_guard guard;
    if (ptr == nullptr) {
        try {
            return default_pool().allocate(size);
        } catch (...) {
            return nullptr;
        }
    }
    if (size == 0) {
        default_pool().deallocate(ptr);
        return nullptr;
    }

    try {
        return default_pool().reallocate(ptr, size);
    } catch (...) {
        return nullptr;
    }
}

void* aligned_alloc(std::size_t alignment, std::size_t size) noexcept {
    shim_guard guard;
    try {
        return default_pool().allocate(size, alignment);
    } catch (...) {
        return nullptr;
    }
}

void free(void* ptr) noexcept {
    if (ptr == nullptr) {
        return;
    }
    shim_guard guard;
    default_pool().deallocate(ptr);
}

std::size_t usable_size(void* ptr) noexcept {
    if (ptr == nullptr) {
        return 0;
    }
    shim_guard guard;
    return default_pool().usable_size(ptr);
}

memory_pool_stats stats() noexcept {
    shim_guard guard;
    return default_pool().stats();
}

void trim() noexcept {
    shim_guard guard;
    default_pool().trim();
}

} // namespace ump::malloc_shim
