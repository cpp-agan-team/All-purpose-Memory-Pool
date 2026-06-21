#include "universal_memory_pool/arena.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace ump {

namespace {

std::size_t normalized_size(std::size_t size) noexcept {
    return size == 0 ? 1 : size;
}

std::size_t allocation_size_for(std::size_t requested, std::size_t alignment) {
    if (requested > std::numeric_limits<std::size_t>::max() - alignment) {
        throw std::bad_alloc();
    }
    return detail::checked_round_up(requested + alignment, alignof(std::max_align_t));
}

} // namespace

linear_arena::linear_arena(std::size_t initial_size, pool_options options)
    : initial_size_(std::max<std::size_t>(initial_size, 1)), options_(options) {
    if (!detail::is_power_of_two(options_.default_alignment)) {
        throw std::invalid_argument("default alignment must be a non-zero power of two");
    }
    add_block(initial_size_, options_.default_alignment);
}

void* linear_arena::allocate(std::size_t size, std::size_t alignment) {
    if (!detail::is_power_of_two(alignment)) {
        throw std::invalid_argument("alignment must be a non-zero power of two");
    }

    const std::size_t actual_size = normalized_size(size);
    if (void* ptr = try_allocate_from_current(actual_size, alignment); ptr != nullptr) {
        return ptr;
    }

    add_block(allocation_size_for(actual_size, alignment), alignment);
    void* ptr = try_allocate_from_current(actual_size, alignment);
    if (ptr == nullptr) {
        throw std::bad_alloc();
    }
    return ptr;
}

void linear_arena::reset() noexcept {
    for (block& item : blocks_) {
        item.used = 0;
    }
    current_block_ = 0;
    stats_.current_bytes = 0;
}

void linear_arena::release() noexcept {
    blocks_.clear();
    current_block_ = 0;
    stats_.current_bytes = 0;
}

linear_arena::marker linear_arena::mark() const noexcept {
    if (blocks_.empty()) {
        return marker(0, 0, stats_.current_bytes);
    }
    return marker(current_block_, blocks_[current_block_].used, stats_.current_bytes);
}

void linear_arena::rewind(marker point) noexcept {
    if (blocks_.empty() || point.block_index_ >= blocks_.size()) {
        reset();
        return;
    }

    for (std::size_t index = point.block_index_ + 1; index < blocks_.size(); ++index) {
        blocks_[index].used = 0;
    }
    current_block_ = point.block_index_;
    blocks_[current_block_].used = std::min(point.used_, blocks_[current_block_].size);
    stats_.current_bytes = point.current_bytes_;
}

memory_pool_stats linear_arena::stats() const noexcept {
    memory_pool_stats result = stats_;
    result.capacity_blocks = blocks_.size();
    return result;
}

std::size_t linear_arena::block_count() const noexcept {
    return blocks_.size();
}

void* linear_arena::try_allocate_from_current(std::size_t size, std::size_t alignment) noexcept {
    if (blocks_.empty()) {
        return nullptr;
    }

    block& current = blocks_[current_block_];
    const auto base = reinterpret_cast<std::uintptr_t>(current.memory.get());
    const auto cursor = base + current.used;
    if (alignment - 1 > std::numeric_limits<std::uintptr_t>::max() - cursor) {
        return nullptr;
    }
    const auto aligned = (cursor + alignment - 1) & ~(static_cast<std::uintptr_t>(alignment) - 1);
    const std::size_t offset = static_cast<std::size_t>(aligned - base);
    // Overflow-safe bounds check: avoid computing offset + size directly.
    if (offset > current.size || size > current.size - offset) {
        return nullptr;
    }
    const std::size_t next_used = offset + size;

    current.used = next_used;
    stats_.allocation_count += 1;
    stats_.current_bytes += size;
    stats_.peak_bytes = std::max(stats_.peak_bytes, stats_.current_bytes);
    stats_.requested_bytes += size;
    stats_.usable_bytes += size;
    stats_.slot_bytes += size;
    return reinterpret_cast<void*>(aligned);
}

void linear_arena::add_block(std::size_t minimum_size, std::size_t alignment) {
    const std::size_t block_alignment = std::max(alignment, alignof(std::max_align_t));
    const std::size_t block_size = std::max(initial_size_, minimum_size);
    auto* raw = static_cast<std::byte*>(::operator new(block_size, std::align_val_t(block_alignment)));

    block item{
        .memory = std::unique_ptr<std::byte, block_deleter>(raw, block_deleter{block_alignment}),
        .size = block_size,
        .used = 0,
    };
    blocks_.push_back(std::move(item));
    current_block_ = blocks_.size() - 1;
    stats_.page_bytes += block_size;
    stats_.os_allocations += 1;
}

arena::arena(std::size_t initial_size, pool_options options) : storage_(initial_size, options) {}

arena::~arena() {
    reset();
}

void* arena::allocate(std::size_t size, std::size_t alignment) {
    return storage_.allocate(size, alignment);
}

void arena::reset() noexcept {
    destroy_from(0);
    destructors_.clear();
    storage_.reset();
}

void arena::release() noexcept {
    reset();
    storage_.release();
}

arena::marker arena::mark() const noexcept {
    return marker(storage_.mark(), destructors_.size());
}

void arena::rewind(marker point) noexcept {
    if (point.destructor_count_ < destructors_.size()) {
        destroy_from(point.destructor_count_);
        destructors_.resize(point.destructor_count_);
    }
    storage_.rewind(point.storage_marker_);
}

memory_pool_stats arena::stats() const noexcept {
    return storage_.stats();
}

std::size_t arena::destructor_record_count() const noexcept {
    return destructors_.size();
}

void arena::destroy_from(std::size_t first) noexcept {
    for (std::size_t index = destructors_.size(); index > first; --index) {
        const destructor_record& record = destructors_[index - 1];
        if (record.destroy != nullptr) {
            record.destroy(record.object);
        }
    }
}

} // namespace ump
