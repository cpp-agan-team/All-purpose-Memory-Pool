#pragma once

#include "universal_memory_pool/detail/alignment.hpp"
#include "universal_memory_pool/page_provider.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <new>
#include <type_traits>
#include <utility>

namespace ump::detail {

class metadata_allocator {
public:
    static constexpr std::size_t kDefaultChunkSize = 64 * 1024;

    metadata_allocator() noexcept : metadata_allocator(default_page_provider()) {}

    explicit metadata_allocator(page_provider& provider,
                                std::size_t chunk_size = kDefaultChunkSize) noexcept
        : provider_(&provider),
          chunk_size_(chunk_size == 0 ? kDefaultChunkSize : chunk_size) {}

    metadata_allocator(const metadata_allocator&) = delete;
    metadata_allocator& operator=(const metadata_allocator&) = delete;
    metadata_allocator(metadata_allocator&&) = delete;
    metadata_allocator& operator=(metadata_allocator&&) = delete;

    ~metadata_allocator() noexcept {
        release_chunks();
    }

    [[nodiscard]] void* allocate(std::size_t size,
                                 std::size_t alignment = alignof(std::max_align_t)) {
        std::scoped_lock lock(mutex_);
        if (size == 0) {
            size = 1;
        }
        if (!is_power_of_two(alignment) || alignment > alignof(std::max_align_t)) {
            throw std::bad_alloc();
        }

        const std::size_t bucket_size = bucket_size_for(size);
        if (bucket_size <= kMaxBucketSize) {
            const std::size_t bucket = bucket_index(bucket_size);
            if (free_node* node = free_lists_[bucket]; node != nullptr) {
                free_lists_[bucket] = node->next;
                allocated_bytes_ += bucket_size;
                return node;
            }
            void* ptr = allocate_from_chunk(bucket_size, alignof(std::max_align_t));
            allocated_bytes_ += bucket_size;
            return ptr;
        }

        void* ptr = allocate_from_chunk(checked_round_up(size, alignof(std::max_align_t)),
                                        alignof(std::max_align_t));
        allocated_bytes_ += size;
        return ptr;
    }

    void deallocate(void* ptr,
                    std::size_t size,
                    std::size_t alignment = alignof(std::max_align_t)) noexcept {
        std::scoped_lock lock(mutex_);
        if (ptr == nullptr || size == 0 || alignment > alignof(std::max_align_t)) {
            return;
        }

        const std::size_t bucket_size = bucket_size_for_noexcept(size);
        if (bucket_size <= kMaxBucketSize) {
            auto* node = ::new (ptr) free_node{};
            const std::size_t bucket = bucket_index(bucket_size);
            node->next = free_lists_[bucket];
            free_lists_[bucket] = node;
            if (allocated_bytes_ >= bucket_size) {
                allocated_bytes_ -= bucket_size;
            } else {
                allocated_bytes_ = 0;
            }
            return;
        }

        if (allocated_bytes_ >= size) {
            allocated_bytes_ -= size;
        } else {
            allocated_bytes_ = 0;
        }
    }

    template <class T, class... Args>
    [[nodiscard]] T* create(Args&&... args) {
        static_assert(!std::is_array_v<T>, "metadata_allocator does not create arrays");
        void* storage = allocate(sizeof(T), alignof(T));
        try {
            return ::new (storage) T(std::forward<Args>(args)...);
        } catch (...) {
            deallocate(storage, sizeof(T), alignof(T));
            throw;
        }
    }

    template <class T>
    void destroy(T* ptr) noexcept {
        if (ptr == nullptr) {
            return;
        }
        ptr->~T();
        deallocate(ptr, sizeof(T), alignof(T));
    }

    [[nodiscard]] std::size_t reserved_bytes() const noexcept {
        std::scoped_lock lock(mutex_);
        return reserved_bytes_;
    }

    [[nodiscard]] std::size_t allocated_bytes() const noexcept {
        std::scoped_lock lock(mutex_);
        return allocated_bytes_;
    }

private:
    struct free_node {
        free_node* next = nullptr;
    };

    struct chunk_header {
        chunk_header* next = nullptr;
        std::size_t size = 0;
        std::size_t used = 0;
    };

    static constexpr std::size_t kMinBucketSize = 16;
    static constexpr std::size_t kMaxBucketSize = 4096;
    static constexpr std::size_t kBucketCount = 9;

    [[nodiscard]] static std::size_t bucket_size_for(std::size_t size) {
        std::size_t bucket = kMinBucketSize;
        const std::size_t requested = size < sizeof(free_node) ? sizeof(free_node) : size;
        while (bucket < requested && bucket < kMaxBucketSize) {
            bucket *= 2;
        }
        return bucket < requested ? checked_round_up(requested, alignof(std::max_align_t))
                                  : bucket;
    }

    [[nodiscard]] static std::size_t bucket_size_for_noexcept(std::size_t size) noexcept {
        std::size_t bucket = kMinBucketSize;
        const std::size_t requested = size < sizeof(free_node) ? sizeof(free_node) : size;
        while (bucket < requested && bucket < kMaxBucketSize) {
            bucket *= 2;
        }
        return bucket < requested ? requested : bucket;
    }

    [[nodiscard]] static std::size_t bucket_index(std::size_t bucket_size) noexcept {
        std::size_t bucket = kMinBucketSize;
        std::size_t index = 0;
        while (bucket < bucket_size && index + 1 < kBucketCount) {
            bucket *= 2;
            ++index;
        }
        return index;
    }

    [[nodiscard]] static std::byte* chunk_payload(chunk_header& chunk) noexcept {
        return reinterpret_cast<std::byte*>(&chunk);
    }

    [[nodiscard]] static std::size_t align_offset(std::size_t offset,
                                                  std::size_t alignment) {
        return checked_round_up(offset, alignment);
    }

    [[nodiscard]] void* allocate_from_chunk(std::size_t size, std::size_t alignment) {
        if (chunks_ == nullptr || !chunk_has_space(*chunks_, size, alignment)) {
            reserve_chunk(size, alignment);
        }

        const std::size_t offset = align_offset(chunks_->used, alignment);
        chunks_->used = offset + size;
        return chunk_payload(*chunks_) + offset;
    }

    [[nodiscard]] static bool chunk_has_space(const chunk_header& chunk,
                                              std::size_t size,
                                              std::size_t alignment) {
        const std::size_t offset = align_offset(chunk.used, alignment);
        return offset <= chunk.size && size <= chunk.size - offset;
    }

    void reserve_chunk(std::size_t size, std::size_t alignment) {
        const std::size_t header_size =
            checked_round_up(sizeof(chunk_header), alignof(std::max_align_t));
        const std::size_t needed = checked_round_up(header_size + size + alignment,
                                                   alignof(std::max_align_t));
        const std::size_t reserve_size = needed > chunk_size_ ? needed : chunk_size_;
        page_allocation allocation =
            provider_->reserve(reserve_size, alignof(std::max_align_t));
        if (!allocation) {
            throw std::bad_alloc();
        }

        auto* chunk = ::new (allocation.ptr) chunk_header{};
        chunk->next = chunks_;
        chunk->size = allocation.size;
        chunk->used = header_size;
        chunks_ = chunk;
        reserved_bytes_ += allocation.size;
    }

    void release_chunks() noexcept {
        while (chunks_ != nullptr) {
            chunk_header* chunk = chunks_;
            chunks_ = chunk->next;
            const std::size_t size = chunk->size;
            if (reserved_bytes_ >= size) {
                reserved_bytes_ -= size;
            } else {
                reserved_bytes_ = 0;
            }
            chunk->~chunk_header();
            provider_->release(chunk, size);
        }
        allocated_bytes_ = 0;
        for (free_node*& node : free_lists_) {
            node = nullptr;
        }
    }

    page_provider* provider_ = nullptr;
    std::size_t chunk_size_ = kDefaultChunkSize;
    chunk_header* chunks_ = nullptr;
    std::array<free_node*, kBucketCount> free_lists_{};
    std::size_t reserved_bytes_ = 0;
    std::size_t allocated_bytes_ = 0;
    mutable std::mutex mutex_;
};

} // namespace ump::detail
