#pragma once

#include "universal_memory_pool/detail/alignment.hpp"
#include "universal_memory_pool/page_provider.hpp"
#include "universal_memory_pool/stats.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <vector>

namespace ump {

class fixed_pool {
public:
    struct span_info {
        void* base = nullptr;
        std::size_t reserved_bytes = 0;
        std::size_t slot_size = 0;
        std::size_t block_count = 0;
        std::size_t free_count = 0;
        std::size_t checked_out_count = 0;
    };

    explicit fixed_pool(std::size_t block_size,
                        std::size_t alignment = alignof(std::max_align_t),
                        std::size_t initial_capacity = 0,
                        page_provider* provider = nullptr)
        : block_size_(block_size == 0 ? 1 : block_size),
          alignment_(normalize_alignment(alignment)),
          slot_size_(detail::checked_round_up(std::max(block_size_, sizeof(free_node)),
                                              alignment_)),
          provider_(provider == nullptr ? &default_page_provider() : provider) {
        if (initial_capacity > 0) {
            reserve(initial_capacity);
        }
    }

    fixed_pool(const fixed_pool&) = delete;
    fixed_pool& operator=(const fixed_pool&) = delete;
    fixed_pool(fixed_pool&&) = delete;
    fixed_pool& operator=(fixed_pool&&) = delete;

    ~fixed_pool() = default;

    [[nodiscard]] void* allocate() {
        if (free_list_ == nullptr) {
            if (!growable_) {
                throw std::bad_alloc();
            }
            add_chunk(next_chunk_block_count());
        }

        free_node* node = free_list_;
        free_list_ = free_list_->next;
        if (span_info* span = mutable_span_for(node); span != nullptr) {
            ++span->checked_out_count;
            if (span->free_count > 0) {
                --span->free_count;
            }
        }
        ++in_use_blocks_;
        --free_blocks_;
        ++stats_.allocation_count;
        stats_.current_bytes = in_use_blocks_ * block_size_;
        stats_.peak_bytes = std::max(stats_.peak_bytes, stats_.current_bytes);
        stats_.requested_bytes += block_size_;
        stats_.usable_bytes += block_size_;
        stats_.slot_bytes += slot_size_;
        return node;
    }

    void deallocate(void* ptr) noexcept {
        if (ptr == nullptr) {
            return;
        }

        // Verify ownership before linking into the free list. Linking a foreign
        // pointer would inject an alien slot into the free list and hand out
        // memory the pool does not own.
        span_info* span = mutable_span_for(ptr);
        if (span == nullptr) {
            return;
        }

        auto* node = static_cast<free_node*>(ptr);
        // Cheap immediate-double-free guard: refuse a pointer that is already at
        // the head of the free list, which would otherwise create a self-cycle
        // and hand the same slot to two owners.
        if (node == free_list_) {
            return;
        }
        node->next = free_list_;
        free_list_ = node;
        if (span->checked_out_count > 0) {
            --span->checked_out_count;
        }
        ++span->free_count;

        if (in_use_blocks_ > 0) {
            --in_use_blocks_;
        }
        ++free_blocks_;
        ++stats_.deallocation_count;
        stats_.current_bytes = in_use_blocks_ * block_size_;
    }

    void reserve(std::size_t capacity) {
        if (capacity <= capacity_blocks_) {
            return;
        }
        add_chunk(capacity - capacity_blocks_);
    }

    [[nodiscard]] std::size_t release_free_memory() noexcept {
        if (in_use_blocks_ != 0 || capacity_blocks_ == 0) {
            return 0;
        }

        const std::size_t released_bytes = reserved_bytes_;
        const std::size_t released_chunks = chunks_.size();
        chunks_.clear();
        free_list_ = nullptr;
        capacity_blocks_ = 0;
        free_blocks_ = 0;
        next_chunk_blocks_ = 32;
        reserved_bytes_ = 0;
        stats_.purged_bytes += released_bytes;
        stats_.released_bytes += released_bytes;
        stats_.os_deallocations += released_chunks;
        stats_.current_bytes = 0;
        return released_bytes;
    }

    [[nodiscard]] std::size_t block_size() const noexcept {
        return block_size_;
    }

    [[nodiscard]] std::size_t slot_size() const noexcept {
        return slot_size_;
    }

    [[nodiscard]] std::size_t alignment() const noexcept {
        return alignment_;
    }

    [[nodiscard]] std::size_t capacity() const noexcept {
        return capacity_blocks_;
    }

    [[nodiscard]] std::size_t in_use_count() const noexcept {
        return in_use_blocks_;
    }

    [[nodiscard]] std::size_t free_count() const noexcept {
        return free_blocks_;
    }

    [[nodiscard]] memory_pool_stats stats() const noexcept {
        memory_pool_stats result = stats_;
        result.block_size = block_size_;
        result.slot_size_value = slot_size_;
        result.capacity_blocks = capacity_blocks_;
        result.in_use_blocks = in_use_blocks_;
        result.free_blocks = free_blocks_;
        return result;
    }

    [[nodiscard]] std::vector<span_info> span_snapshot() const {
        std::vector<span_info> spans;
        spans.reserve(chunks_.size());
        for (const auto& chunk : chunks_) {
            spans.push_back(chunk.span);
        }
        return spans;
    }

    [[nodiscard]] const span_info* span_for(void* ptr) const noexcept {
        if (ptr == nullptr) {
            return nullptr;
        }
        for (const auto& chunk : chunks_) {
            if (span_contains(chunk.span, ptr)) {
                return &chunk.span;
            }
        }
        return nullptr;
    }

private:
    struct free_node {
        free_node* next = nullptr;
    };

    struct chunk_deleter {
        page_provider* provider = nullptr;
        std::size_t size = 0;

        void operator()(std::byte* ptr) const noexcept {
            if (ptr == nullptr) {
                return;
            }
            page_provider* target = provider == nullptr ? &default_page_provider() : provider;
            target->release(ptr, size);
        }
    };

    using chunk_ptr = std::unique_ptr<std::byte, chunk_deleter>;

    struct chunk_record {
        chunk_ptr memory;
        span_info span;
    };

    static std::size_t normalize_alignment(std::size_t alignment) {
        alignment = std::max({alignment, alignof(free_node), alignof(std::max_align_t)});
        if (!detail::is_power_of_two(alignment)) {
            throw std::invalid_argument("alignment must be a non-zero power of two");
        }
        return alignment;
    }

    [[nodiscard]] std::size_t next_chunk_block_count() noexcept {
        const std::size_t count = next_chunk_blocks_;
        if (next_chunk_blocks_ < 4096) {
            next_chunk_blocks_ *= 2;
        }
        return count;
    }

    [[nodiscard]] static bool span_contains(const span_info& span, void* ptr) noexcept {
        const auto start = reinterpret_cast<std::uintptr_t>(span.base);
        const auto address = reinterpret_cast<std::uintptr_t>(ptr);
        const std::size_t used_bytes = span.slot_size * span.block_count;
        return start <= address && address < start + used_bytes;
    }

    [[nodiscard]] span_info* mutable_span_for(void* ptr) noexcept {
        if (ptr == nullptr) {
            return nullptr;
        }
        for (auto& chunk : chunks_) {
            if (span_contains(chunk.span, ptr)) {
                return &chunk.span;
            }
        }
        return nullptr;
    }

    void add_chunk(std::size_t block_count) {
        if (block_count == 0) {
            return;
        }
        if (slot_size_ > std::numeric_limits<std::size_t>::max() / block_count) {
            throw std::bad_alloc();
        }

        const std::size_t bytes = slot_size_ * block_count;
        page_allocation allocation = provider_->reserve(bytes, alignment_);
        if (!allocation) {
            throw std::bad_alloc();
        }

        auto* raw = static_cast<std::byte*>(allocation.ptr);
        chunk_record chunk{chunk_ptr(raw, chunk_deleter{provider_, allocation.size}),
                           span_info{.base = raw,
                                     .reserved_bytes = allocation.size,
                                     .slot_size = slot_size_,
                                     .block_count = block_count,
                                     .free_count = block_count,
                                     .checked_out_count = 0}};
        chunks_.push_back(std::move(chunk));

        for (std::size_t index = 0; index < block_count; ++index) {
            auto* node = reinterpret_cast<free_node*>(raw + index * slot_size_);
            node->next = free_list_;
            free_list_ = node;
        }
        capacity_blocks_ += block_count;
        free_blocks_ += block_count;
        reserved_bytes_ += allocation.size;
        stats_.page_bytes += allocation.size;
        stats_.os_allocations += 1;
    }

    std::size_t block_size_ = 1;
    std::size_t alignment_ = alignof(std::max_align_t);
    std::size_t slot_size_ = alignof(std::max_align_t);
    page_provider* provider_ = nullptr;
    bool growable_ = true;
    std::size_t next_chunk_blocks_ = 32;
    std::size_t capacity_blocks_ = 0;
    std::size_t in_use_blocks_ = 0;
    std::size_t free_blocks_ = 0;
    std::size_t reserved_bytes_ = 0;
    free_node* free_list_ = nullptr;
    std::vector<chunk_record> chunks_;
    memory_pool_stats stats_;
};

} // namespace ump
