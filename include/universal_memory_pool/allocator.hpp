#pragma once

#include "universal_memory_pool/memory_pool.hpp"

#include <cstddef>
#include <limits>
#include <new>
#include <type_traits>

namespace ump {

template <class T>
class pool_allocator {
public:
    using value_type = T;

    explicit pool_allocator(memory_pool& pool) noexcept : pool_(&pool) {}

    template <class U>
    pool_allocator(const pool_allocator<U>& other) noexcept : pool_(other.pool_) {}

    [[nodiscard]] T* allocate(std::size_t n) {
        if (pool_ == nullptr || n > std::numeric_limits<std::size_t>::max() / sizeof(T)) {
            throw std::bad_array_new_length();
        }
        void* ptr = pool_->allocate(n * sizeof(T), alignof(T));
        if (ptr == nullptr) {
            throw std::bad_alloc();
        }
        return static_cast<T*>(ptr);
    }

    void deallocate(T* ptr, std::size_t n) noexcept {
        if (pool_ == nullptr) {
            return;
        }
        pool_->deallocate_sized(ptr, n * sizeof(T), alignof(T));
    }

    template <class U>
    [[nodiscard]] bool operator==(const pool_allocator<U>& other) const noexcept {
        return pool_ == other.pool_;
    }

    template <class U>
    [[nodiscard]] bool operator!=(const pool_allocator<U>& other) const noexcept {
        return !(*this == other);
    }

private:
    template <class>
    friend class pool_allocator;

    memory_pool* pool_ = nullptr;
};

template <class T>
class cache_aligned_allocator {
public:
    using value_type = T;

    explicit cache_aligned_allocator(memory_pool& pool) noexcept : pool_(&pool) {}

    template <class U>
    cache_aligned_allocator(const cache_aligned_allocator<U>& other) noexcept : pool_(other.pool_) {}

    [[nodiscard]] T* allocate(std::size_t n) {
        if (pool_ == nullptr || n > std::numeric_limits<std::size_t>::max() / sizeof(T)) {
            throw std::bad_array_new_length();
        }
        void* ptr = pool_->allocate(n * sizeof(T), alignment_for_type());
        if (ptr == nullptr) {
            throw std::bad_alloc();
        }
        return static_cast<T*>(ptr);
    }

    void deallocate(T* ptr, std::size_t n) noexcept {
        if (pool_ == nullptr) {
            return;
        }
        pool_->deallocate_sized(ptr, n * sizeof(T), alignment_for_type());
    }

    template <class U>
    [[nodiscard]] bool operator==(const cache_aligned_allocator<U>& other) const noexcept {
        return pool_ == other.pool_;
    }

    template <class U>
    [[nodiscard]] bool operator!=(const cache_aligned_allocator<U>& other) const noexcept {
        return !(*this == other);
    }

private:
    template <class>
    friend class cache_aligned_allocator;

    static constexpr std::size_t kCacheLineAlignment = 64;
    static constexpr std::size_t alignment_for_type() noexcept {
        return alignof(T) > kCacheLineAlignment ? alignof(T) : kCacheLineAlignment;
    }
    memory_pool* pool_ = nullptr;
};

} // namespace ump
