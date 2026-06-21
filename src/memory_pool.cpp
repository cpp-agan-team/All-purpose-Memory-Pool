#include "universal_memory_pool/memory_pool.hpp"

#include "universal_memory_pool/detail/alignment.hpp"
#include "universal_memory_pool/page_provider.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <new>
#include <ostream>
#include <sstream>
#include <stdexcept>

namespace ump {

namespace {

constexpr unsigned char kFreedMemoryPattern = 0xDD;
constexpr unsigned char kAllocatedMemoryPattern = 0xCD;
constexpr unsigned char kRedzonePattern = 0xFD;
constexpr std::size_t kDebugRedzoneSize = 16;
constexpr std::uint64_t kDebugMagic = 0x554D50445542474Full;
constexpr std::uint64_t kDebugCanary = 0xC0DEFACEBADC0DEull;
constexpr std::size_t kCacheLineAlignment = 64;

std::size_t normalized_size(std::size_t size) noexcept {
    return size == 0 ? 1 : size;
}

std::size_t checked_add(std::size_t lhs, std::size_t rhs) {
    if (lhs > std::numeric_limits<std::size_t>::max() - rhs) {
        throw std::bad_alloc();
    }
    return lhs + rhs;
}

std::byte* align_pointer(std::byte* ptr, std::size_t alignment) noexcept {
    const auto raw = reinterpret_cast<std::uintptr_t>(ptr);
    const auto aligned = (raw + alignment - 1) & ~(static_cast<std::uintptr_t>(alignment) - 1);
    return reinterpret_cast<std::byte*>(aligned);
}

} // namespace

memory_pool::memory_pool(pool_options options)
    : options_(options),
      provider_(options.provider == nullptr ? &default_page_provider() : options.provider),
      lifetime_(std::make_shared<pool_lifetime_token>()),
      metadata_allocator_(*provider_),
      central_bins_(central_cache_bin_vector::allocator_type(metadata_allocator_)),
      owner_tokens_(owner_token_vector::allocator_type(metadata_allocator_)),
      radix_page_map_(&metadata_allocator_),
      span_page_map_(&metadata_allocator_),
      cached_small_blocks_(cached_small_block_map::allocator_type(metadata_allocator_)),
      small_spans_(small_span_accounting_map::allocator_type(metadata_allocator_)),
      freed_pointers_(freed_pointer_set::allocator_type(metadata_allocator_)),
      quarantine_(quarantine_queue::allocator_type(metadata_allocator_)) {
    if (!detail::is_power_of_two(options_.default_alignment)) {
        throw std::invalid_argument("default alignment must be a non-zero power of two");
    }
    if (options_.page_size == 0) {
        options_.page_size = provider_->page_size();
    }
    small_slot_alignment_ = std::max(options_.default_alignment, alignof(std::max_align_t));
    if (options_.cache_aligned) {
        small_slot_alignment_ = std::max(small_slot_alignment_, kCacheLineAlignment);
    }
    const std::size_t min_slot_size = options_.min_slot_size == 0 ? 1 : options_.min_slot_size;
    for (std::size_t index = 0; index < size_class_configs_.size(); ++index) {
        const std::size_t block_size = size_map_.block_size(index);
        const std::size_t payload_size =
            std::max({block_size, sizeof(remote_free_node), min_slot_size});
        const std::size_t slot_size =
            detail::checked_round_up(payload_size, small_slot_alignment_);
        const std::size_t desired_span_size = std::max(options_.span_size, slot_size);
        const std::size_t block_count = std::max<std::size_t>(desired_span_size / slot_size, 1);
        const std::size_t raw_refill = block_size == 0 ? 4 : 4096 / block_size;
        const std::size_t refill_count = std::clamp<std::size_t>(raw_refill, 4, 64);
        size_class_configs_[index] = size_class_config{
            .block_size = block_size,
            .slot_size = slot_size,
            .block_count = block_count,
            .refill_count = refill_count,
            .max_cached_count = refill_count * 2,
        };
    }
    central_bins_.reserve(size_map_.size());
    for (std::size_t index = 0; index < size_map_.size(); ++index) {
        central_bins_.push_back(central_cache_bin_ptr(create_central_cache_bin(),
                                                      central_cache_bin_deleter{this}));
    }
}

memory_pool::~memory_pool() {
    lifetime_->alive.store(false, std::memory_order_release);
    release();
    drain_all_remote_frees_to_central();
    if (options_.debug == debug_mode::full) {
        drain_quarantine_to_limit(0);
        release_live_debug_allocations();
    }
    clear_live_allocation_metadata();
    release_all_central_spans();
    {
        std::scoped_lock lock(owner_tokens_mutex_);
        for (const auto& token : owner_tokens_) {
            token->cache.store(nullptr, std::memory_order_release);
            token->state.store(owner_token_state::closed, std::memory_order_release);
        }
    }
    if (thread_cache* cache = current_thread_cache(); cache != nullptr) {
        cache->owner = nullptr;
        cache->token = nullptr;
        cache->lifetime.reset();
    }
}

void memory_pool::release() noexcept {
    if (thread_cache* cache = current_thread_cache(); cache != nullptr) {
        drain_remote_frees(*cache);
        release_cached_blocks(*cache, size_class_map::kLargeObjectClass, 0);
    }
    drain_abandoned_remote_frees();
    const std::uint64_t limit_released = enforce_central_cache_limit();
    record_purged_bytes(limit_released);
    record_released_bytes(limit_released);
    if (options_.purge == purge_policy::eager) {
        const std::uint64_t released = release_empty_central_pools();
        record_purged_bytes(released);
        record_released_bytes(released);
    }
}

void memory_pool::purge() noexcept {
    if (options_.purge == purge_policy::never) {
        return;
    }

    release();
    if (options_.debug == debug_mode::full) {
        drain_quarantine_to_limit(options_.debug_quarantine_limit);
    }
    const std::uint64_t released = release_empty_central_pools();
    record_purged_bytes(released);
    record_released_bytes(released);
}

void memory_pool::trim() noexcept {
    release();
    if (options_.debug == debug_mode::full) {
        drain_quarantine_to_limit(0);
    }
    const std::uint64_t released = release_empty_central_pools();
    record_purged_bytes(released);
    record_released_bytes(released);
}

void* memory_pool::allocate(std::size_t size) {
    return allocate(size, options_.default_alignment);
}

void* memory_pool::allocate(std::size_t size, std::size_t alignment) {
    if (!detail::is_power_of_two(alignment)) {
        throw std::invalid_argument("alignment must be a non-zero power of two");
    }

    const std::size_t requested_alignment = alignment;
    const std::size_t effective_alignment = effective_allocation_alignment(alignment);
    try {
        if (options_.debug == debug_mode::full) {
            return allocate_debug(size, effective_alignment, requested_alignment);
        }
        if (can_use_small_pool(size, effective_alignment)) {
            return allocate_small(size, effective_alignment, requested_alignment);
        }
        return allocate_large(size, effective_alignment, requested_alignment);
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}

allocation_result memory_pool::allocate_at_least(std::size_t size, std::size_t alignment) {
    void* ptr = allocate(size, alignment);
    if (ptr == nullptr) {
        return allocation_result{.ptr = nullptr,
                                 .requested_size = size,
                                 .usable_size = 0,
                                 .slot_size = 0};
    }

    std::scoped_lock lock(metadata_mutex_);
    const allocation_metadata* metadata = lookup_allocation_metadata_locked(ptr);
    if (metadata == nullptr || metadata->user_ptr != ptr) {
        return allocation_result{.ptr = ptr,
                                 .requested_size = size,
                                 .usable_size = size,
                                 .slot_size = size};
    }
    return allocation_result{
        .ptr = ptr,
        .requested_size = metadata->requested_size,
        .usable_size = metadata->usable_size,
        .slot_size = metadata->slot_size,
    };
}

std::size_t memory_pool::usable_size(void* ptr) const noexcept {
    if (ptr == nullptr) {
        return 0;
    }

    std::scoped_lock lock(metadata_mutex_);
    const allocation_metadata* metadata = lookup_allocation_metadata_locked(ptr);
    if (metadata == nullptr || metadata->user_ptr != ptr) {
        return 0;
    }
    return metadata->usable_size;
}

void* memory_pool::reallocate(void* ptr, std::size_t new_size, std::size_t alignment) {
    if (ptr == nullptr) {
        return allocate(new_size, alignment);
    }

    const std::size_t old_usable = usable_size(ptr);
    if (old_usable == 0) {
        throw std::invalid_argument("reallocate pointer is not owned by this pool");
    }

    void* next = allocate(new_size, alignment);
    if (next == nullptr) {
        return nullptr;
    }
    std::memcpy(next, ptr, std::min(old_usable, new_size));
    deallocate(ptr);
    return next;
}

void memory_pool::deallocate(void* ptr) noexcept {
    if (ptr == nullptr) {
        return;
    }
    if (options_.debug == debug_mode::full) {
        deallocate_debug(ptr, 0, alignof(std::max_align_t), false);
        return;
    }

    allocation_metadata metadata;
    {
        std::scoped_lock lock(metadata_mutex_);
        allocation_metadata* stored = lookup_allocation_metadata_locked(ptr);
        if (stored == nullptr || stored->user_ptr != ptr || stored->live_node == nullptr) {
            handle_unknown_deallocation(ptr);
            return;
        }
        live_allocation_node* live_node = stored->live_node;
        metadata = *stored;
        unregister_allocation_locked(*stored);
        erase_live_allocation_locked(*live_node);
        poison_allocation(ptr, metadata);
        record_deallocation(metadata);
    }

    if (metadata.small) {
        release_small_deallocation(ptr, metadata);
    } else {
        release_provider_allocation(metadata.raw_allocation, metadata.raw_size);
    }
}

void memory_pool::deallocate_sized(void* ptr, std::size_t size, std::size_t alignment) noexcept {
    if (ptr == nullptr) {
        return;
    }
    if (options_.debug == debug_mode::full) {
        deallocate_debug(ptr, size, alignment, true);
        return;
    }

    allocation_metadata metadata;
    {
        std::scoped_lock lock(metadata_mutex_);
        allocation_metadata* stored = lookup_allocation_metadata_locked(ptr);
        if (stored == nullptr || stored->user_ptr != ptr || stored->live_node == nullptr) {
            handle_unknown_deallocation(ptr);
            return;
        }
        live_allocation_node* live_node = stored->live_node;
        metadata = *stored;
        validate_sized_deallocation(metadata, size, alignment);
        unregister_allocation_locked(*stored);
        erase_live_allocation_locked(*live_node);
        poison_allocation(ptr, metadata);
        record_deallocation(metadata);
    }

    if (metadata.small) {
        release_small_deallocation(ptr, metadata);
    } else {
        release_provider_allocation(metadata.raw_allocation, metadata.raw_size);
    }
}

pool_options memory_pool::options() const noexcept {
    return options_;
}

memory_pool_stats memory_pool::stats() const noexcept {
    std::scoped_lock lock(metadata_mutex_);
    memory_pool_stats result = stats_;
    if (stats_enabled()) {
        result.remote_free_count = remote_free_count_.load(std::memory_order_relaxed);
        result.remote_free_drained = remote_free_drained_.load(std::memory_order_relaxed);
        result.thread_cache_hits = thread_cache_hits_.load(std::memory_order_relaxed);
        result.thread_cache_misses = thread_cache_misses_.load(std::memory_order_relaxed);
        result.thread_cache_refill_count =
            thread_cache_refill_count_.load(std::memory_order_relaxed);
        result.thread_cache_release_count =
            thread_cache_release_count_.load(std::memory_order_relaxed);
        result.central_cache_hits = central_cache_hits_.load(std::memory_order_relaxed);
        result.quarantine_count = quarantine_.size();
        result.quarantined_bytes = quarantine_bytes_;
        result.span_count = small_spans_.size();
        for (const auto& entry : small_spans_) {
            const small_span_accounting& span = entry.second;
            result.span_total_blocks += span.block_count;
            result.span_live_blocks += span.live_count;
            result.span_central_free_blocks += span.central_free_count;
            result.span_thread_cached_blocks += span.thread_cached_count;
            result.span_remote_pending_blocks += span.remote_pending_count;
            result.span_quarantine_blocks += span.quarantine_count;
            result.span_uninitialized_blocks += span.uninitialized_count;
        }
        result.metadata_reserved_bytes = metadata_allocator_.reserved_bytes();
        result.metadata_live_bytes = metadata_allocator_.allocated_bytes();
    }
    if (debug_checks_enabled()) {
        result.leak_count = stats_.leak_count + live_allocation_count_;
    }
    return result;
}

void memory_pool::dump_stats(std::ostream& output) const {
    const memory_pool_stats snapshot = stats();
    output << "stats_enabled=" << (stats_enabled() ? "true" : "false") << '\n'
           << "allocation_count=" << snapshot.allocation_count << '\n'
           << "deallocation_count=" << snapshot.deallocation_count << '\n'
           << "current_bytes=" << snapshot.current_bytes << '\n'
           << "peak_bytes=" << snapshot.peak_bytes << '\n'
           << "requested_bytes=" << snapshot.requested_bytes << '\n'
           << "usable_bytes=" << snapshot.usable_bytes << '\n'
           << "slot_bytes=" << snapshot.slot_bytes << '\n'
           << "dirty_page_bytes=" << snapshot.dirty_page_bytes << '\n'
           << "purged_bytes=" << snapshot.purged_bytes << '\n'
           << "released_bytes=" << snapshot.released_bytes << '\n'
           << "thread_cache_hits=" << snapshot.thread_cache_hits << '\n'
           << "thread_cache_misses=" << snapshot.thread_cache_misses << '\n'
           << "thread_cache_refill_count=" << snapshot.thread_cache_refill_count << '\n'
           << "thread_cache_release_count=" << snapshot.thread_cache_release_count << '\n'
           << "central_cache_hits=" << snapshot.central_cache_hits << '\n'
           << "remote_free_count=" << snapshot.remote_free_count << '\n'
           << "remote_free_drained=" << snapshot.remote_free_drained << '\n'
           << "span_count=" << snapshot.span_count << '\n'
           << "span_total_blocks=" << snapshot.span_total_blocks << '\n'
           << "span_live_blocks=" << snapshot.span_live_blocks << '\n'
           << "span_central_free_blocks=" << snapshot.span_central_free_blocks << '\n'
           << "span_thread_cached_blocks=" << snapshot.span_thread_cached_blocks << '\n'
           << "span_remote_pending_blocks=" << snapshot.span_remote_pending_blocks << '\n'
           << "span_quarantine_blocks=" << snapshot.span_quarantine_blocks << '\n'
           << "span_uninitialized_blocks=" << snapshot.span_uninitialized_blocks << '\n'
           << "metadata_reserved_bytes=" << snapshot.metadata_reserved_bytes << '\n'
           << "metadata_live_bytes=" << snapshot.metadata_live_bytes << '\n';
}

std::string memory_pool::dump_json() const {
    const memory_pool_stats snapshot = stats();
    std::ostringstream output;
    output << '{'
           << "\"stats_enabled\":" << (stats_enabled() ? "true" : "false")
           << ",\"allocation_count\":" << snapshot.allocation_count
           << ",\"deallocation_count\":" << snapshot.deallocation_count
           << ",\"current_bytes\":" << snapshot.current_bytes
           << ",\"peak_bytes\":" << snapshot.peak_bytes
           << ",\"requested_bytes\":" << snapshot.requested_bytes
           << ",\"usable_bytes\":" << snapshot.usable_bytes
           << ",\"slot_bytes\":" << snapshot.slot_bytes
           << ",\"dirty_page_bytes\":" << snapshot.dirty_page_bytes
           << ",\"purged_bytes\":" << snapshot.purged_bytes
           << ",\"released_bytes\":" << snapshot.released_bytes
           << ",\"thread_cache_hits\":" << snapshot.thread_cache_hits
           << ",\"thread_cache_misses\":" << snapshot.thread_cache_misses
           << ",\"thread_cache_refill_count\":" << snapshot.thread_cache_refill_count
           << ",\"thread_cache_release_count\":" << snapshot.thread_cache_release_count
           << ",\"central_cache_hits\":" << snapshot.central_cache_hits
           << ",\"remote_free_count\":" << snapshot.remote_free_count
           << ",\"remote_free_drained\":" << snapshot.remote_free_drained
           << ",\"span_count\":" << snapshot.span_count
           << ",\"span_total_blocks\":" << snapshot.span_total_blocks
           << ",\"span_live_blocks\":" << snapshot.span_live_blocks
           << ",\"span_central_free_blocks\":" << snapshot.span_central_free_blocks
           << ",\"span_thread_cached_blocks\":" << snapshot.span_thread_cached_blocks
           << ",\"span_remote_pending_blocks\":" << snapshot.span_remote_pending_blocks
           << ",\"span_quarantine_blocks\":" << snapshot.span_quarantine_blocks
           << ",\"span_uninitialized_blocks\":" << snapshot.span_uninitialized_blocks
           << ",\"metadata_reserved_bytes\":" << snapshot.metadata_reserved_bytes
           << ",\"metadata_live_bytes\":" << snapshot.metadata_live_bytes
           << '}';
    return output.str();
}

void memory_pool::dump_leaks(std::ostream& output) const {
    std::scoped_lock lock(metadata_mutex_);
    output << build_leak_report_locked();
}

std::string memory_pool::leak_report() const {
    std::scoped_lock lock(metadata_mutex_);
    return build_leak_report_locked();
}

bool memory_pool::can_use_small_pool(std::size_t size, std::size_t alignment) const noexcept {
    if (alignment > small_slot_alignment_) {
        return false;
    }
    return size_map_.class_for(size, alignment, options_.max_small_block_size) !=
           size_class_map::kLargeObjectClass;
}

std::size_t memory_pool::effective_allocation_alignment(
    std::size_t alignment) const noexcept {
    if (options_.cache_aligned) {
        return std::max(alignment, kCacheLineAlignment);
    }
    return alignment;
}

void* memory_pool::allocate_debug(std::size_t size,
                                  std::size_t alignment,
                                  std::size_t requested_alignment) {
    const std::size_t actual_size = normalized_size(size);
    std::size_t total_size = checked_add(sizeof(debug_header), kDebugRedzoneSize);
    total_size = checked_add(total_size, actual_size);
    total_size = checked_add(total_size, kDebugRedzoneSize);
    total_size = checked_add(total_size, alignment);

    page_allocation allocation = provider_->reserve(total_size, options_.default_alignment);
    if (!allocation) {
        return nullptr;
    }

    auto* raw = static_cast<std::byte*>(allocation.ptr);
    std::byte* user = align_pointer(raw + sizeof(debug_header) + kDebugRedzoneSize, alignment);
    auto* header =
        reinterpret_cast<debug_header*>(user - kDebugRedzoneSize - sizeof(debug_header));
    std::byte* prefix = user - kDebugRedzoneSize;
    std::byte* suffix = user + actual_size;

    header->magic = kDebugMagic;
    header->canary = kDebugCanary;
    header->requested_size = size;
    header->usable_size = actual_size;
    std::memset(prefix, kRedzonePattern, kDebugRedzoneSize);
    std::memset(user, kAllocatedMemoryPattern, actual_size);
    std::memset(suffix, kRedzonePattern, kDebugRedzoneSize);

    try {
        {
            std::scoped_lock lock(metadata_mutex_);
            header->allocation_id = next_allocation_id_++;
        }
        record_allocation(user, allocation_metadata{
                                    .header = {},
                                    .requested_size = size,
                                    .usable_size = actual_size,
                                    .slot_size = total_size,
                                    .alignment = requested_alignment,
                                    .user_ptr = user,
                                    .raw_allocation = raw,
                                    .raw_size = allocation.size,
                                    .debug = header,
                                    .small = false,
                                    .debug_allocation = true,
                                });
    } catch (...) {
        release_provider_allocation(raw, allocation.size);
        throw;
    }

    return user;
}

void* memory_pool::allocate_small(std::size_t size,
                                  std::size_t alignment,
                                  std::size_t requested_alignment) {
    const std::size_t class_id =
        size_map_.class_for(size, alignment, options_.max_small_block_size);
    const size_class_config& config = class_config(class_id);
    const std::size_t block_size = config.block_size;
    const std::size_t slot_size = config.slot_size;

    void* ptr = nullptr;
    owner_token* owner = nullptr;
    central_span* span = nullptr;
    bool from_uninitialized = false;
    bool has_span = false;
    bool from_thread_cache = false;
    if (options_.enable_thread_cache) {
        thread_cache& cache = thread_cache_for();
        owner = cache.token;
        thread_cache_bin& bin = cache.bins[class_id];
        if (!bin.blocks.empty()) {
            ptr = bin.blocks.back();
            bin.blocks.pop_back();
            from_thread_cache = true;
            cache.cached_bytes -= slot_size;
            record_thread_cache_hit();
        } else {
            record_thread_cache_miss();
            drain_remote_frees(cache);
            if (bin.blocks.empty()) {
                drain_abandoned_remote_frees();
                refill_thread_cache(cache, class_id, block_size);
            }
            if (!bin.blocks.empty()) {
                ptr = bin.blocks.back();
                bin.blocks.pop_back();
                from_thread_cache = true;
                cache.cached_bytes -= slot_size;
            }
        }
    }

    if (ptr == nullptr) {
        drain_abandoned_remote_frees();
        central_allocation allocation = allocate_from_central(class_id, block_size);
        ptr = allocation.ptr;
        span = allocation.span;
        from_uninitialized = allocation.from_uninitialized;
        has_span = span != nullptr;
    }
    try {
        record_allocation(ptr, allocation_metadata{
                                   .header = {},
                                   .requested_size = size,
                                   .usable_size = block_size,
                                   .slot_size = has_span ? span->slot_size : slot_size,
                                   .alignment = requested_alignment,
                                   .class_id = class_id,
                                   .span = span,
                                   .owner = owner,
                                   .span_base = has_span ? span->base : nullptr,
                                   .span_block_count = has_span ? span->block_count : 0,
                                   .span_central_free_count =
                                       has_span ? span->central_free_count : 0,
                                   .span_uninitialized_count =
                                       has_span ? span->uninitialized_count : 0,
                                   .small = true,
                                   .from_thread_cache = from_thread_cache,
                                   .from_uninitialized = from_uninitialized,
                               });
    } catch (...) {
        return_to_central(ptr, allocation_metadata{
                                   .header = {},
                                   .usable_size = block_size,
                                   .slot_size = has_span ? span->slot_size : slot_size,
                                   .class_id = class_id,
                                   .span = span,
                                   .owner = owner,
                                   .span_base = has_span ? span->base : nullptr,
                                   .span_block_count = has_span ? span->block_count : 0,
                                   .span_central_free_count =
                                       has_span ? span->central_free_count : 0,
                                   .span_uninitialized_count =
                                       has_span ? span->uninitialized_count : 0,
                                   .small = true,
                                   .from_uninitialized = from_uninitialized,
                               });
        throw;
    }
    return ptr;
}

void* memory_pool::allocate_large(std::size_t size,
                                  std::size_t alignment,
                                  std::size_t requested_alignment) {
    const std::size_t actual_size = normalized_size(size);
    page_allocation allocation = provider_->reserve(actual_size, alignment);
    if (!allocation) {
        return nullptr;
    }

    void* ptr = allocation.ptr;
    try {
        record_allocation(ptr, allocation_metadata{
                                   .header = {},
                                   .requested_size = size,
                                   .usable_size = actual_size,
                                   .slot_size = allocation.size,
                                   .alignment = requested_alignment,
                                   .user_ptr = ptr,
                                   .raw_allocation = ptr,
                                   .raw_size = allocation.size,
                                   .small = false,
                               });
    } catch (...) {
        release_provider_allocation(ptr, allocation.size);
        throw;
    }
    return ptr;
}

void memory_pool::deallocate_debug(void* ptr,
                                   std::size_t size,
                                   std::size_t alignment,
                                   bool validate_size) noexcept {
    allocation_metadata metadata;
    quarantine_entry immediate_release;
    bool release_immediately = false;
    {
        std::scoped_lock lock(metadata_mutex_);
        allocation_metadata* stored = lookup_allocation_metadata_locked(ptr);
        if (stored == nullptr || stored->user_ptr != ptr || stored->live_node == nullptr) {
            handle_unknown_deallocation(ptr);
            return;
        }
        live_allocation_node* live_node = stored->live_node;
        metadata = *stored;
        if (validate_size) {
            validate_sized_deallocation(metadata, size, alignment);
        }
        validate_debug_guards(metadata);
        unregister_allocation_locked(*stored);
        erase_live_allocation_locked(*live_node);
        poison_allocation(ptr, metadata);
        record_deallocation(metadata);

        try {
            quarantine_.push_back(quarantine_entry{.ptr = ptr, .metadata = metadata});
            quarantine_bytes_ += metadata.slot_size;
        } catch (...) {
            immediate_release = quarantine_entry{.ptr = ptr, .metadata = metadata};
            release_immediately = true;
        }
    }

    if (release_immediately) {
        release_debug_allocation(immediate_release);
        return;
    }
    drain_quarantine_to_limit(options_.debug_quarantine_limit);
}

void memory_pool::record_allocation(void* ptr, allocation_metadata metadata) {
    std::scoped_lock lock(metadata_mutex_);
    if (metadata.user_ptr == nullptr) {
        metadata.user_ptr = ptr;
    }
    cached_small_block cached_block;
    bool has_cached_block = false;
    if (metadata.small && metadata.from_thread_cache) {
        const auto cached_iter = cached_small_blocks_.find(ptr);
        if (cached_iter != cached_small_blocks_.end()) {
            cached_block = cached_iter->second;
            has_cached_block = true;
            metadata.span = cached_block.span;
            metadata.span_base = cached_block.span_base;
            metadata.span_block_count = cached_block.span_block_count;
            metadata.slot_size = cached_block.slot_size;
        }
    }
    const std::size_t range_size = std::max<std::size_t>(metadata.usable_size, 1);
    allocation_metadata* stored_metadata = nullptr;
    live_allocation_node* live_node = nullptr;
    bool registered_range = false;
    try {
        if (debug_checks_enabled() && allocation_range_overlaps_locked(ptr, range_size)) {
            throw std::logic_error("overlapping allocation metadata");
        }
        allocation_metadata_ptr owned_metadata(
            metadata_allocator_.create<allocation_metadata>(metadata),
            allocation_metadata_deleter{this});
        live_node = create_live_allocation_node(std::move(owned_metadata));
        stored_metadata = live_node->metadata.get();
        stored_metadata->header.kind = span_kind::allocation;
        stored_metadata->header.owner = stored_metadata;
        stored_metadata->header.base = stored_metadata->user_ptr;
        stored_metadata->header.reserved_bytes = range_size;
        stored_metadata->header.class_id = stored_metadata->class_id;
        radix_page_map_.register_range(stored_metadata->user_ptr,
                                       range_size,
                                       &stored_metadata->header);
        registered_range = true;
        link_live_allocation_locked(*live_node);
    } catch (...) {
        if (registered_range && stored_metadata != nullptr) {
            radix_page_map_.unregister_range(stored_metadata->user_ptr,
                                             range_size,
                                             &stored_metadata->header);
        }
        if (live_node != nullptr) {
            destroy_live_allocation_node(live_node);
        }
        throw;
    }
    if (stats_enabled() && metadata.small && metadata.span_base != nullptr) {
        try {
            if (metadata.from_thread_cache && has_cached_block) {
                auto span_iter = small_spans_.find(metadata.span_base);
                if (span_iter != small_spans_.end()) {
                    small_span_accounting& span = span_iter->second;
                    if (cached_block.location == small_block_location::remote_pending) {
                        if (span.remote_pending_count > 0) {
                            --span.remote_pending_count;
                        }
                    } else if (span.thread_cached_count > 0) {
                        --span.thread_cached_count;
                    }
                    ++span.live_count;
                }
                cached_small_blocks_.erase(ptr);
            } else {
                auto [span_iter, inserted] =
                    small_spans_.emplace(metadata.span_base,
                                         small_span_accounting{
                                             .class_id = metadata.class_id,
                                             .block_count = metadata.span_block_count,
                                             .central_free_count =
                                                 metadata.span_central_free_count,
                                             .uninitialized_count =
                                                 metadata.span_uninitialized_count,
                                         });
                small_span_accounting& span = span_iter->second;
                if (!inserted) {
                    if (metadata.from_uninitialized && span.uninitialized_count > 0) {
                        --span.uninitialized_count;
                    } else if (span.central_free_count > 0) {
                        --span.central_free_count;
                    }
                }
                ++span.live_count;
            }
        } catch (...) {
        }
    }
    if (debug_checks_enabled()) {
        freed_pointers_.erase(ptr);
    }
    if (stats_enabled()) {
        ++stats_.allocation_count;
        ++stats_.live_allocation_count;
        stats_.current_bytes += metadata.usable_size;
        stats_.peak_bytes = std::max(stats_.peak_bytes, stats_.current_bytes);
        stats_.requested_bytes += metadata.requested_size;
        stats_.usable_bytes += metadata.usable_size;
        stats_.slot_bytes += metadata.slot_size;
        if (!metadata.small) {
            ++stats_.os_allocations;
        }
    }
}

void memory_pool::record_deallocation(const allocation_metadata& metadata) noexcept {
    if (!stats_enabled()) {
        return;
    }
    if (stats_.current_bytes >= metadata.usable_size) {
        stats_.current_bytes -= metadata.usable_size;
    } else {
        stats_.current_bytes = 0;
    }
    ++stats_.deallocation_count;
    if (stats_.live_allocation_count > 0) {
        --stats_.live_allocation_count;
    }
    if (!metadata.small) {
        ++stats_.os_deallocations;
    }
}

memory_pool::owner_token::owner_token(memory_pool& pool, std::size_t class_count)
    : remote_bins(remote_free_queue_vector::allocator_type(pool.metadata_allocator_)) {
    remote_bins.reserve(class_count);
    for (std::size_t index = 0; index < class_count; ++index) {
        remote_free_queue_ptr queue(pool.create_remote_free_queue(),
                                    remote_free_queue_deleter{&pool});
        remote_bins.push_back(std::move(queue));
    }
}

detail::metadata_allocator& memory_pool::thread_cache_metadata_allocator() {
    static auto* allocator = new detail::metadata_allocator(default_page_provider());
    return *allocator;
}

memory_pool::thread_cache_bin::thread_cache_bin()
    : blocks(thread_cache_block_vector::allocator_type(
          thread_cache_metadata_allocator())) {}

memory_pool::thread_cache::thread_cache(
    memory_pool* pool,
    std::size_t class_count,
    std::weak_ptr<pool_lifetime_token> lifetime_token)
    : owner(pool),
      lifetime(std::move(lifetime_token)),
      bins(thread_cache_bin_vector::allocator_type(thread_cache_metadata_allocator())) {
    bins.resize(class_count);
}

memory_pool::thread_cache::~thread_cache() {
    const auto live_owner = lifetime.lock();
    if (owner != nullptr && live_owner != nullptr &&
        live_owner->alive.load(std::memory_order_acquire)) {
        owner->drain_remote_frees(*this);
        owner->release_cached_blocks(*this, size_class_map::kLargeObjectClass, 0);
        owner->abandon_thread_cache(*this);
    }
    owner = nullptr;
    token = nullptr;
}

void memory_pool::thread_cache_deleter::operator()(thread_cache* cache) const noexcept {
    thread_cache_metadata_allocator().destroy(cache);
}

memory_pool::thread_cache_map& memory_pool::thread_caches() {
    static thread_local thread_cache_map caches(
        0,
        std::hash<memory_pool*>{},
        std::equal_to<memory_pool*>{},
        thread_cache_map::allocator_type(thread_cache_metadata_allocator()));
    return caches;
}

void memory_pool::central_span_deleter::operator()(central_span* span) const noexcept {
    if (pool != nullptr) {
        pool->destroy_central_span(span);
    }
}

void memory_pool::allocation_metadata_deleter::operator()(
    allocation_metadata* metadata) const noexcept {
    if (pool != nullptr) {
        pool->destroy_allocation_metadata(metadata);
    }
}

void memory_pool::central_cache_bin_deleter::operator()(
    central_cache_bin* bin) const noexcept {
    if (pool != nullptr) {
        pool->destroy_central_cache_bin(bin);
    }
}

void memory_pool::remote_free_queue_deleter::operator()(
    remote_free_queue* queue) const noexcept {
    if (pool != nullptr) {
        pool->destroy_remote_free_queue(queue);
    }
}

void memory_pool::owner_token_deleter::operator()(owner_token* token) const noexcept {
    if (pool != nullptr) {
        pool->destroy_owner_token(token);
    }
}

memory_pool::thread_cache& memory_pool::thread_cache_for() {
    thread_cache_map& caches = thread_caches();
    thread_cache_ptr& slot = caches[this];
    if (slot == nullptr || slot->owner != this || slot->lifetime.expired()) {
        thread_cache_ptr next(thread_cache_metadata_allocator().create<thread_cache>(
            this,
            size_map_.size(),
            lifetime_));
        next->token = create_owner_token(*next);
        slot = std::move(next);
    }
    return *slot;
}

memory_pool::thread_cache* memory_pool::current_thread_cache() noexcept {
    thread_cache_map& caches = thread_caches();
    const auto iter = caches.find(this);
    if (iter == caches.end()) {
        return nullptr;
    }
    if (iter->second == nullptr || iter->second->owner != this ||
        iter->second->lifetime.expired()) {
        return nullptr;
    }
    return iter->second.get();
}

memory_pool::remote_free_queue* memory_pool::create_remote_free_queue() {
    return metadata_allocator_.create<remote_free_queue>();
}

void memory_pool::destroy_remote_free_queue(remote_free_queue* queue) noexcept {
    metadata_allocator_.destroy(queue);
}

memory_pool::owner_token* memory_pool::create_owner_token(thread_cache& cache) {
    owner_token_ptr token(metadata_allocator_.create<owner_token>(*this, size_map_.size()),
                          owner_token_deleter{this});
    token->cache.store(&cache, std::memory_order_release);
    owner_token* raw = token.get();
    std::scoped_lock lock(owner_tokens_mutex_);
    owner_tokens_.push_back(std::move(token));
    return raw;
}

void memory_pool::destroy_owner_token(owner_token* token) noexcept {
    metadata_allocator_.destroy(token);
}

void memory_pool::abandon_thread_cache(thread_cache& cache) noexcept {
    owner_token* token = cache.token;
    if (token == nullptr) {
        return;
    }

    token->cache.store(nullptr, std::memory_order_release);
    token->state.store(owner_token_state::abandoned, std::memory_order_release);
    cache.token = nullptr;
}

void memory_pool::release_small_deallocation(void* ptr,
                                             const allocation_metadata& metadata) noexcept {
    if (options_.enable_thread_cache) {
        if (options_.enable_remote_free && metadata.owner != nullptr) {
            thread_cache* current = current_thread_cache();
            const owner_token_state state = metadata.owner->state.load(std::memory_order_acquire);
            if (current != nullptr && current->token == metadata.owner &&
                state == owner_token_state::active) {
                cache_small_deallocation(*current, ptr, metadata);
                return;
            }

            remote_push(*metadata.owner, metadata.class_id, ptr);
            account_live_to_remote_pending(ptr, metadata);
            if (state != owner_token_state::active) {
                drain_abandoned_remote_frees();
            }
            return;
        }

        try {
            cache_small_deallocation(thread_cache_for(), ptr, metadata);
            return;
        } catch (...) {
        }
    }

    account_live_to_central(ptr, metadata);
    return_to_central(ptr, metadata);
}

void memory_pool::cache_small_deallocation(thread_cache& cache,
                                           void* ptr,
                                           const allocation_metadata& metadata) noexcept {
    try {
        thread_cache_bin& bin = cache.bins[metadata.class_id];
        bin.blocks.push_back(ptr);
        cache.cached_bytes += metadata.slot_size;
        account_live_to_thread_cache(ptr, metadata);
        if (bin.blocks.size() > class_config(metadata.class_id).max_cached_count ||
            cache.cached_bytes > options_.thread_cache_limit) {
            release_cached_blocks(cache, metadata.class_id, bin.blocks.size() / 2);
        }
    } catch (...) {
        return_to_central(ptr, metadata);
    }
}

void memory_pool::remote_push(owner_token& owner, std::size_t class_id, void* ptr) noexcept {
    if (ptr == nullptr || class_id >= owner.remote_bins.size()) {
        return;
    }

    auto* node = static_cast<remote_free_node*>(ptr);
    std::atomic<remote_free_node*>& head = owner.remote_bins[class_id]->head;
    remote_free_node* old = head.load(std::memory_order_relaxed);
    do {
        node->next = old;
    } while (!head.compare_exchange_weak(old,
                                         node,
                                         std::memory_order_release,
                                         std::memory_order_relaxed));
    record_remote_free();
}

void memory_pool::drain_remote_frees(thread_cache& cache) noexcept {
    owner_token* token = cache.token;
    if (token == nullptr) {
        return;
    }

    std::uint64_t drained = 0;
    for (std::size_t class_id = 0; class_id < token->remote_bins.size(); ++class_id) {
        remote_free_node* list =
            token->remote_bins[class_id]->head.exchange(nullptr, std::memory_order_acquire);
        remote_free_node* reversed = nullptr;
        while (list != nullptr) {
            remote_free_node* next = list->next;
            list->next = reversed;
            reversed = list;
            list = next;
        }

        const size_class_config& config = class_config(class_id);
        const std::size_t block_size = config.block_size;
        const std::size_t slot_size = config.slot_size;
        thread_cache_bin& bin = cache.bins[class_id];
        while (reversed != nullptr) {
            remote_free_node* node = reversed;
            reversed = reversed->next;
            try {
                bin.blocks.push_back(node);
                cache.cached_bytes += slot_size;
                account_remote_pending_to_thread_cache(node);
            } catch (...) {
                account_remote_pending_to_central(node);
                return_to_central(node, allocation_metadata{
                                            .header = {},
                                            .usable_size = block_size,
                                            .slot_size = slot_size,
                                            .class_id = class_id,
                                            .small = true,
                                        });
            }
            ++drained;
        }

        if (bin.blocks.size() > config.max_cached_count ||
            cache.cached_bytes > options_.thread_cache_limit) {
            release_cached_blocks(cache, class_id, bin.blocks.size() / 2);
        }
    }

    if (drained > 0) {
        record_remote_free_drained(drained);
    }
}

void memory_pool::drain_abandoned_remote_frees() noexcept {
    std::scoped_lock lock(owner_tokens_mutex_);
    for (const auto& token : owner_tokens_) {
        if (token->state.load(std::memory_order_acquire) != owner_token_state::active) {
            drain_owner_token_to_central(*token);
        }
    }
}

void memory_pool::drain_all_remote_frees_to_central() noexcept {
    std::scoped_lock lock(owner_tokens_mutex_);
    for (const auto& token : owner_tokens_) {
        drain_owner_token_to_central(*token);
    }
}

void memory_pool::drain_owner_token_to_central(owner_token& owner) noexcept {
    std::uint64_t drained = 0;
    for (std::size_t class_id = 0; class_id < owner.remote_bins.size(); ++class_id) {
        remote_free_node* list =
            owner.remote_bins[class_id]->head.exchange(nullptr, std::memory_order_acquire);
        const size_class_config& config = class_config(class_id);
        const std::size_t block_size = config.block_size;
        const std::size_t slot_size = config.slot_size;
        while (list != nullptr) {
            remote_free_node* node = list;
            list = list->next;
            account_remote_pending_to_central(node);
            return_to_central(node, allocation_metadata{
                                        .header = {},
                                        .usable_size = block_size,
                                        .slot_size = slot_size,
                                        .class_id = class_id,
                                        .small = true,
                                    });
            ++drained;
        }
    }

    if (drained > 0) {
        record_remote_free_drained(drained);
    }
}

memory_pool::central_allocation memory_pool::allocate_from_central(std::size_t class_id,
                                                                    std::size_t block_size) {
    central_cache_bin& bin = *central_bins_[class_id];
    std::scoped_lock lock(bin.mutex);

    central_span* span = find_central_span_with_available_locked(bin);
    const bool reused_existing_span = span != nullptr;
    if (span == nullptr) {
        span = create_central_span_locked(class_id, block_size);
    } else {
        record_central_cache_hit();
    }

    bool from_uninitialized = false;
    remote_free_node* node = allocate_from_span_locked(*span, from_uninitialized);
    if (node == nullptr) {
        throw std::bad_alloc();
    }

    if (reused_existing_span && !from_uninitialized) {
        record_dirty_bytes_reused(span->slot_size);
    }
    return central_allocation{.ptr = node,
                              .span = span,
                              .from_uninitialized = from_uninitialized};
}

void memory_pool::allocate_batch_from_central(thread_cache& cache,
                                              std::size_t class_id,
                                              std::size_t count) {
    if (count == 0 || class_id == size_class_map::kLargeObjectClass) {
        return;
    }

    constexpr std::size_t kMaxBatchSize = 64;
    count = std::min(count, kMaxBatchSize);

    const size_class_config& config = class_config(class_id);
    thread_cache_bin& local_bin = cache.bins[class_id];
    local_bin.blocks.reserve(local_bin.blocks.size() + count);

    std::array<central_allocation, kMaxBatchSize> allocations{};
    std::size_t actual_count = 0;
    std::uint64_t central_hits = 0;
    std::uint64_t dirty_reused = 0;

    auto record_batch_stats = [&]() noexcept {
        for (std::size_t index = 0; index < actual_count; ++index) {
            account_central_to_thread_cache(allocations[index], class_id);
        }
        if (central_hits > 0) {
            central_cache_hits_.fetch_add(central_hits, std::memory_order_relaxed);
        }
        record_dirty_bytes_reused(dirty_reused);
    };

    try {
        central_cache_bin& bin = *central_bins_[class_id];
        std::scoped_lock lock(bin.mutex);
        for (std::size_t index = 0; index < count; ++index) {
            central_span* span = find_central_span_with_available_locked(bin);
            const bool reused_existing_span = span != nullptr;
            if (span == nullptr) {
                span = create_central_span_locked(class_id, config.block_size);
            }

            bool from_uninitialized = false;
            remote_free_node* node = allocate_from_span_locked(*span, from_uninitialized);
            if (node == nullptr) {
                throw std::bad_alloc();
            }

            if (reused_existing_span) {
                ++central_hits;
            }
            if (reused_existing_span && !from_uninitialized) {
                dirty_reused += span->slot_size;
            }
            allocations[actual_count] = central_allocation{
                .ptr = node,
                .span = span,
                .from_uninitialized = from_uninitialized,
            };
            local_bin.blocks.push_back(node);
            cache.cached_bytes += config.slot_size;
            ++actual_count;
        }
    } catch (...) {
        record_batch_stats();
        throw;
    }

    record_batch_stats();
}

memory_pool::central_cache_bin* memory_pool::create_central_cache_bin() {
    return metadata_allocator_.create<central_cache_bin>(&metadata_allocator_);
}

void memory_pool::destroy_central_cache_bin(central_cache_bin* bin) noexcept {
    metadata_allocator_.destroy(bin);
}

memory_pool::central_span* memory_pool::create_central_span_locked(std::size_t class_id,
                                                                   std::size_t block_size) {
    const size_class_config& config = class_config(class_id);
    const std::size_t slot_size = config.slot_size;
    const std::size_t block_count = config.block_count;
    if (block_count == 0 || slot_size > std::numeric_limits<std::size_t>::max() / block_count) {
        throw std::bad_alloc();
    }

    const std::size_t reserve_size = slot_size * block_count;
    const std::size_t reserve_alignment = small_slot_alignment_;
    page_allocation allocation = provider_->reserve(reserve_size, reserve_alignment);
    if (!allocation) {
        throw std::bad_alloc();
    }

    central_span_ptr span(nullptr, central_span_deleter{this});
    try {
        span.reset(metadata_allocator_.create<central_span>());
    } catch (...) {
        release_provider_allocation(allocation.ptr, allocation.size);
        throw;
    }

    auto* raw = static_cast<std::byte*>(allocation.ptr);
    span->base = raw;
    span->reserved_bytes = allocation.size;
    span->class_id = class_id;
    span->usable_size = block_size;
    span->slot_size = slot_size;
    span->block_count = block_count;
    span->central_free_count = 0;
    span->uninitialized_count = block_count;
    span->next_uninitialized_index = 0;

    central_span* raw_span = span.get();
    span->header.kind = span_kind::small;
    span->header.owner = raw_span;
    span->header.base = span->base;
    span->header.reserved_bytes = span->reserved_bytes;
    span->header.class_id = span->class_id;
    try {
        register_small_span(*raw_span);
        central_bins_[class_id]->spans.push_back(std::move(span));
    } catch (...) {
        unregister_small_span(*raw_span);
        release_provider_allocation(allocation.ptr, allocation.size);
        throw;
    }
    return raw_span;
}

void memory_pool::destroy_central_span(central_span* span) noexcept {
    metadata_allocator_.destroy(span);
}

void memory_pool::destroy_allocation_metadata(allocation_metadata* metadata) noexcept {
    metadata_allocator_.destroy(metadata);
}

memory_pool::live_allocation_node* memory_pool::create_live_allocation_node(
    allocation_metadata_ptr metadata) {
    return metadata_allocator_.create<live_allocation_node>(std::move(metadata));
}

void memory_pool::destroy_live_allocation_node(live_allocation_node* node) noexcept {
    metadata_allocator_.destroy(node);
}

memory_pool::central_span* memory_pool::find_central_span_with_available_locked(
    central_cache_bin& bin) noexcept {
    for (const auto& span : bin.spans) {
        const bool has_free =
            span->central_free_count > 0 && span->central_free_list != nullptr;
        if (has_free || span->uninitialized_count > 0) {
            return span.get();
        }
    }
    return nullptr;
}

memory_pool::remote_free_node* memory_pool::allocate_from_span_locked(
    central_span& span,
    bool& from_uninitialized) {
    from_uninitialized = false;
    if (span.central_free_count > 0 && span.central_free_list != nullptr) {
        remote_free_node* node = span.central_free_list;
        span.central_free_list = node->next;
        --span.central_free_count;
        node->next = nullptr;
        return node;
    }

    if (span.uninitialized_count == 0 ||
        span.next_uninitialized_index >= span.block_count) {
        return nullptr;
    }

    auto* raw = static_cast<std::byte*>(span.base);
    auto* node = reinterpret_cast<remote_free_node*>(
        raw + span.next_uninitialized_index * span.slot_size);
    ++span.next_uninitialized_index;
    --span.uninitialized_count;
    node->next = nullptr;
    from_uninitialized = true;
    return node;
}

void memory_pool::register_small_span(central_span& span) {
    if (span.base == nullptr || span.slot_size == 0 || span.block_count == 0) {
        return;
    }

    const std::size_t used_bytes = span.slot_size * span.block_count;
    std::scoped_lock lock(metadata_mutex_);
    span_page_map_.register_range(span.base, used_bytes, &span.header);
}

void memory_pool::unregister_small_span(const central_span& span) noexcept {
    if (span.base == nullptr || span.slot_size == 0 || span.block_count == 0) {
        return;
    }

    const std::size_t used_bytes = span.slot_size * span.block_count;
    std::scoped_lock lock(metadata_mutex_);
    span_page_map_.unregister_range(span.base,
                                    used_bytes,
                                    const_cast<span_header*>(&span.header));
}

memory_pool::span_header* memory_pool::lookup_span_header(void* ptr) noexcept {
    if (ptr == nullptr) {
        return nullptr;
    }

    std::scoped_lock lock(metadata_mutex_);
    return static_cast<span_header*>(span_page_map_.lookup(ptr));
}

const memory_pool::span_header* memory_pool::lookup_span_header(void* ptr) const noexcept {
    if (ptr == nullptr) {
        return nullptr;
    }

    std::scoped_lock lock(metadata_mutex_);
    return static_cast<const span_header*>(span_page_map_.lookup(ptr));
}

memory_pool::central_span* memory_pool::lookup_small_span(void* ptr) const noexcept {
    const span_header* header = lookup_span_header(ptr);
    if (header == nullptr || header->kind != span_kind::small || header->owner == nullptr) {
        return nullptr;
    }
    return static_cast<central_span*>(header->owner);
}

void memory_pool::refill_thread_cache(thread_cache& cache,
                                      std::size_t class_id,
                                      std::size_t block_size) {
    (void)block_size;
    allocate_batch_from_central(cache, class_id, class_config(class_id).refill_count);
    record_thread_cache_refill();
}

void memory_pool::release_cached_blocks(thread_cache& cache,
                                        std::size_t class_id,
                                        std::size_t target_count) noexcept {
    if (class_id == size_class_map::kLargeObjectClass) {
        for (std::size_t index = 0; index < cache.bins.size(); ++index) {
            release_cached_blocks(cache, index, 0);
        }
        return;
    }

    thread_cache_bin& local_bin = cache.bins[class_id];
    if (target_count >= local_bin.blocks.size()) {
        return;
    }

    const size_class_config& config = class_config(class_id);
    const std::size_t release_count = local_bin.blocks.size() - target_count;
    const std::size_t first_released = target_count;
    void* const* ptrs = local_bin.blocks.data() + first_released;
    for (std::size_t index = 0; index < release_count; ++index) {
        account_thread_cache_to_central(ptrs[index]);
    }
    return_batch_to_central(ptrs,
                            release_count,
                            allocation_metadata{
                                .header = {},
                                .usable_size = config.block_size,
                                .slot_size = config.slot_size,
                                .class_id = class_id,
                                .small = true,
                            });

    const std::size_t released_bytes = config.slot_size * release_count;
    if (cache.cached_bytes >= released_bytes) {
        cache.cached_bytes -= released_bytes;
    } else {
        cache.cached_bytes = 0;
    }
    local_bin.blocks.resize(target_count);
    record_thread_cache_release();
}

void memory_pool::return_batch_to_central(void* const* ptrs,
                                          std::size_t count,
                                          const allocation_metadata& metadata) noexcept {
    if (ptrs == nullptr || count == 0 ||
        metadata.class_id == size_class_map::kLargeObjectClass) {
        return;
    }

    std::uint64_t dirty_bytes = 0;
    std::uint64_t released = 0;
    central_cache_bin& bin = *central_bins_[metadata.class_id];
    {
        std::scoped_lock lock(bin.mutex);
        for (std::size_t index = 0; index < count; ++index) {
            void* ptr = ptrs[index];
            if (ptr == nullptr) {
                continue;
            }

            central_span* span = count == 1 ? metadata.span : nullptr;
            if (span == nullptr) {
                span = lookup_small_span(metadata.span_base == nullptr ? ptr
                                                                       : metadata.span_base);
            }
            if (span != nullptr && span->class_id != metadata.class_id) {
                span = nullptr;
            }
            if (span == nullptr) {
                continue;
            }

            auto* node = static_cast<remote_free_node*>(ptr);
            node->next = span->central_free_list;
            span->central_free_list = node;
            ++span->central_free_count;
            dirty_bytes += metadata.slot_size == 0 ? span->slot_size : metadata.slot_size;

            if (options_.purge == purge_policy::eager &&
                span->central_free_count + span->uninitialized_count == span->block_count) {
                released += span->reserved_bytes;
                void* span_base = span->base;
                const std::size_t reserved_bytes = span->reserved_bytes;
                unregister_small_span(*span);
                erase_small_span(span->base);
                release_provider_allocation(span_base, reserved_bytes);
                for (auto iter = bin.spans.begin(); iter != bin.spans.end(); ++iter) {
                    if (iter->get() == span) {
                        bin.spans.erase(iter);
                        break;
                    }
                }
            }
        }
    }

    record_dirty_bytes(dirty_bytes);
    if (released > 0) {
        record_dirty_bytes_reused(released);
        record_purged_bytes(released);
        record_released_bytes(released);
    }
    const std::uint64_t limit_released = enforce_central_cache_limit();
    if (limit_released > 0) {
        record_purged_bytes(limit_released);
        record_released_bytes(limit_released);
    }
}

void memory_pool::return_to_central(void* ptr, const allocation_metadata& metadata) noexcept {
    if (ptr == nullptr || metadata.class_id == size_class_map::kLargeObjectClass) {
        return;
    }

    central_cache_bin& bin = *central_bins_[metadata.class_id];
    std::uint64_t dirty_bytes = 0;
    std::uint64_t released = 0;
    {
        std::scoped_lock lock(bin.mutex);
        central_span* span = metadata.span;
        if (span == nullptr) {
            span = lookup_small_span(metadata.span_base == nullptr ? ptr : metadata.span_base);
        }
        if (span != nullptr && span->class_id != metadata.class_id) {
            span = nullptr;
        }
        if (span != nullptr) {
            auto* node = static_cast<remote_free_node*>(ptr);
            node->next = span->central_free_list;
            span->central_free_list = node;
            ++span->central_free_count;
            dirty_bytes = metadata.slot_size == 0 ? span->slot_size : metadata.slot_size;

            if (options_.purge == purge_policy::eager &&
                span->central_free_count + span->uninitialized_count == span->block_count) {
                released = span->reserved_bytes;
                void* span_base = span->base;
                const std::size_t reserved_bytes = span->reserved_bytes;
                unregister_small_span(*span);
                erase_small_span(span->base);
                release_provider_allocation(span_base, reserved_bytes);
                for (auto iter = bin.spans.begin(); iter != bin.spans.end(); ++iter) {
                    if (iter->get() == span) {
                        bin.spans.erase(iter);
                        break;
                    }
                }
            }
        }
    }
    record_dirty_bytes(dirty_bytes);
    if (released > 0) {
        record_dirty_bytes_reused(released);
        record_purged_bytes(released);
        record_released_bytes(released);
    }
    const std::uint64_t limit_released = enforce_central_cache_limit();
    if (limit_released > 0) {
        record_purged_bytes(limit_released);
        record_released_bytes(limit_released);
    }
}

std::uint64_t memory_pool::release_empty_central_pools() noexcept {
    std::uint64_t released = 0;
    for (const auto& central_bin : central_bins_) {
        central_cache_bin& bin = *central_bin;
        std::scoped_lock lock(bin.mutex);
        for (auto iter = bin.spans.begin(); iter != bin.spans.end();) {
            central_span& span = **iter;
            if (span.central_free_count + span.uninitialized_count == span.block_count) {
                const std::uint64_t span_released = span.reserved_bytes;
                void* span_base = span.base;
                const std::size_t reserved_bytes = span.reserved_bytes;
                unregister_small_span(span);
                erase_small_span(span.base);
                release_provider_allocation(span_base, reserved_bytes);
                iter = bin.spans.erase(iter);
                released += span_released;
            } else {
                ++iter;
            }
        }
    }
    if (released > 0) {
        record_dirty_bytes_reused(released);
    }
    return released;
}

std::uint64_t memory_pool::span_cached_bytes(const central_span& span) noexcept {
    const std::size_t cached_blocks = span.central_free_count + span.uninitialized_count;
    if (span.slot_size != 0 &&
        cached_blocks <= std::numeric_limits<std::uint64_t>::max() / span.slot_size) {
        const std::uint64_t cached_bytes =
            static_cast<std::uint64_t>(cached_blocks * span.slot_size);
        if (cached_blocks == span.block_count) {
            return std::max<std::uint64_t>(cached_bytes, span.reserved_bytes);
        }
        return cached_bytes;
    }
    return span.reserved_bytes;
}

std::uint64_t memory_pool::enforce_central_cache_limit() noexcept {
    std::uint64_t cached_bytes = 0;
    for (const auto& central_bin : central_bins_) {
        central_cache_bin& bin = *central_bin;
        std::scoped_lock lock(bin.mutex);
        for (const auto& span_ptr : bin.spans) {
            cached_bytes += span_cached_bytes(*span_ptr);
        }
    }

    if (cached_bytes <= options_.central_cache_limit) {
        return 0;
    }

    std::uint64_t released = 0;
    for (const auto& central_bin : central_bins_) {
        if (cached_bytes <= options_.central_cache_limit) {
            break;
        }

        central_cache_bin& bin = *central_bin;
        std::scoped_lock lock(bin.mutex);
        for (auto iter = bin.spans.begin();
             iter != bin.spans.end() && cached_bytes > options_.central_cache_limit;) {
            central_span& span = **iter;
            if (span.central_free_count + span.uninitialized_count != span.block_count) {
                ++iter;
                continue;
            }

            const std::uint64_t cached = span_cached_bytes(span);
            const std::uint64_t span_released = span.reserved_bytes;
            void* span_base = span.base;
            const std::size_t reserved_bytes = span.reserved_bytes;
            unregister_small_span(span);
            erase_small_span(span.base);
            release_provider_allocation(span_base, reserved_bytes);
            iter = bin.spans.erase(iter);
            cached_bytes = cached_bytes > cached ? cached_bytes - cached : 0;
            released += span_released;
        }
    }

    if (released > 0) {
        record_dirty_bytes_reused(released);
    }
    return released;
}

void memory_pool::release_all_central_spans() noexcept {
    for (const auto& central_bin : central_bins_) {
        central_cache_bin& bin = *central_bin;
        std::scoped_lock lock(bin.mutex);
        for (const auto& span_ptr : bin.spans) {
            central_span& span = *span_ptr;
            if (span.base == nullptr) {
                continue;
            }
            void* span_base = span.base;
            const std::size_t reserved_bytes = span.reserved_bytes;
            unregister_small_span(span);
            erase_small_span(span.base);
            span.base = nullptr;
            span.reserved_bytes = 0;
            span.central_free_list = nullptr;
            span.central_free_count = 0;
            span.uninitialized_count = 0;
            span.next_uninitialized_index = 0;
            release_provider_allocation(span_base, reserved_bytes);
        }
        bin.spans.clear();
    }
}

std::size_t memory_pool::slot_size_for_class(std::size_t class_id) const noexcept {
    if (class_id == size_class_map::kLargeObjectClass) {
        return 0;
    }

    return class_config(class_id).slot_size;
}

const memory_pool::size_class_config& memory_pool::class_config(
    std::size_t class_id) const noexcept {
    return size_class_configs_[class_id];
}

bool memory_pool::stats_enabled() const noexcept {
    return options_.enable_stats;
}

void memory_pool::record_dirty_bytes(std::uint64_t bytes) noexcept {
    if (bytes == 0 || !stats_enabled()) {
        return;
    }
    std::scoped_lock lock(metadata_mutex_);
    stats_.dirty_page_bytes += bytes;
}

void memory_pool::record_dirty_bytes_reused(std::uint64_t bytes) noexcept {
    if (bytes == 0 || !stats_enabled()) {
        return;
    }
    std::scoped_lock lock(metadata_mutex_);
    if (stats_.dirty_page_bytes >= bytes) {
        stats_.dirty_page_bytes -= bytes;
    } else {
        stats_.dirty_page_bytes = 0;
    }
}

void memory_pool::record_purged_bytes(std::uint64_t bytes) noexcept {
    if (bytes == 0 || !stats_enabled()) {
        return;
    }
    std::scoped_lock lock(metadata_mutex_);
    stats_.purged_bytes += bytes;
}

void memory_pool::record_released_bytes(std::uint64_t bytes) noexcept {
    if (bytes == 0 || !stats_enabled()) {
        return;
    }
    std::scoped_lock lock(metadata_mutex_);
    stats_.released_bytes += bytes;
}

void memory_pool::record_thread_cache_hit() noexcept {
    if (!stats_enabled()) {
        return;
    }
    thread_cache_hits_.fetch_add(1, std::memory_order_relaxed);
}

void memory_pool::record_thread_cache_miss() noexcept {
    if (!stats_enabled()) {
        return;
    }
    thread_cache_misses_.fetch_add(1, std::memory_order_relaxed);
}

void memory_pool::record_thread_cache_refill() noexcept {
    if (!stats_enabled()) {
        return;
    }
    thread_cache_refill_count_.fetch_add(1, std::memory_order_relaxed);
}

void memory_pool::record_thread_cache_release() noexcept {
    if (!stats_enabled()) {
        return;
    }
    thread_cache_release_count_.fetch_add(1, std::memory_order_relaxed);
}

void memory_pool::record_central_cache_hit() noexcept {
    if (!stats_enabled()) {
        return;
    }
    central_cache_hits_.fetch_add(1, std::memory_order_relaxed);
}

void memory_pool::record_remote_free() noexcept {
    if (!stats_enabled()) {
        return;
    }
    remote_free_count_.fetch_add(1, std::memory_order_relaxed);
}

void memory_pool::record_remote_free_drained(std::uint64_t count) noexcept {
    if (!stats_enabled()) {
        return;
    }
    remote_free_drained_.fetch_add(count, std::memory_order_relaxed);
}

void memory_pool::handle_unknown_deallocation(void* ptr) noexcept {
    if (!debug_checks_enabled()) {
        return;
    }

    if (freed_pointers_.find(ptr) != freed_pointers_.end()) {
        ++stats_.double_free_count;
        return;
    }
    ++stats_.invalid_free_count;
}

void memory_pool::validate_sized_deallocation(const allocation_metadata& metadata,
                                              std::size_t size,
                                              std::size_t alignment) noexcept {
    if (!debug_checks_enabled()) {
        return;
    }

    if (size != metadata.requested_size || alignment != metadata.alignment) {
        ++stats_.size_mismatch_count;
    }
}

void memory_pool::poison_allocation(void* ptr, const allocation_metadata& metadata) noexcept {
    if (!debug_checks_enabled() || ptr == nullptr) {
        return;
    }

    std::memset(ptr, kFreedMemoryPattern, metadata.usable_size);
    stats_.poisoned_bytes += metadata.usable_size;
    try {
        freed_pointers_.insert(ptr);
    } catch (...) {
    }
}

bool memory_pool::debug_checks_enabled() const noexcept {
    return options_.debug != debug_mode::off;
}

void memory_pool::drain_quarantine_to_limit(std::size_t target_bytes) noexcept {
    while (true) {
        quarantine_entry entry;
        {
            std::scoped_lock lock(metadata_mutex_);
            if (quarantine_.empty() || quarantine_bytes_ <= target_bytes) {
                return;
            }
            entry = quarantine_.front();
            quarantine_.pop_front();
            if (quarantine_bytes_ >= entry.metadata.slot_size) {
                quarantine_bytes_ -= entry.metadata.slot_size;
            } else {
                quarantine_bytes_ = 0;
            }
        }
        release_debug_allocation(entry);
    }
}

void memory_pool::release_debug_allocation(const quarantine_entry& entry) noexcept {
    validate_debug_poison(entry);
    release_provider_allocation(entry.metadata.raw_allocation, entry.metadata.raw_size);
}

void memory_pool::release_live_debug_allocations() noexcept {
    while (true) {
        allocation_metadata metadata;
        {
            std::scoped_lock lock(metadata_mutex_);
            live_allocation_node* node = live_allocations_head_;
            if (node == nullptr) {
                stats_.current_bytes = 0;
                stats_.live_allocation_count = 0;
                return;
            }
            allocation_metadata* stored = node->metadata.get();
            metadata = *stored;
            validate_debug_guards(metadata);
            unregister_allocation_locked(*stored);
            erase_live_allocation_locked(*node);
            ++stats_.leak_count;
        }
        release_provider_allocation(metadata.raw_allocation, metadata.raw_size);
    }
}

void memory_pool::release_provider_allocation(void* ptr, std::size_t size) noexcept {
    if (ptr == nullptr) {
        return;
    }
    provider_->release(ptr, size);
}

void memory_pool::account_central_to_thread_cache(const central_allocation& allocation,
                                                  std::size_t class_id) noexcept {
    if (!stats_enabled() || allocation.ptr == nullptr || allocation.span == nullptr ||
        allocation.span->base == nullptr) {
        return;
    }

    try {
        std::scoped_lock lock(metadata_mutex_);
        auto [span_iter, inserted] =
            small_spans_.emplace(allocation.span->base,
                                 small_span_accounting{
                                     .class_id = class_id,
                                     .block_count = allocation.span->block_count,
                                     .central_free_count = allocation.span->central_free_count,
                                     .uninitialized_count =
                                         allocation.span->uninitialized_count,
                                 });
        small_span_accounting& span = span_iter->second;
        if (!inserted) {
            span.class_id = class_id;
            span.block_count = allocation.span->block_count;
            span.central_free_count = allocation.span->central_free_count;
            span.uninitialized_count = allocation.span->uninitialized_count;
        }
        ++span.thread_cached_count;
        cached_small_blocks_[allocation.ptr] = cached_small_block{
            .span = allocation.span,
            .span_base = allocation.span->base,
            .span_block_count = allocation.span->block_count,
            .class_id = class_id,
            .slot_size = allocation.span->slot_size,
            .location = small_block_location::thread_cache,
        };
    } catch (...) {
    }
}

void memory_pool::account_live_to_thread_cache(void* ptr,
                                               const allocation_metadata& metadata) noexcept {
    if (!stats_enabled() || ptr == nullptr || metadata.span_base == nullptr) {
        return;
    }

    try {
        std::scoped_lock lock(metadata_mutex_);
        auto span_iter = small_spans_.find(metadata.span_base);
        if (span_iter != small_spans_.end()) {
            small_span_accounting& span = span_iter->second;
            if (span.live_count > 0) {
                --span.live_count;
            }
            ++span.thread_cached_count;
        }
        cached_small_blocks_[ptr] = cached_small_block{
            .span = metadata.span,
            .span_base = metadata.span_base,
            .span_block_count = metadata.span_block_count,
            .class_id = metadata.class_id,
            .slot_size = metadata.slot_size,
            .location = small_block_location::thread_cache,
        };
    } catch (...) {
    }
}

void memory_pool::account_live_to_remote_pending(
    void* ptr,
    const allocation_metadata& metadata) noexcept {
    if (!stats_enabled() || ptr == nullptr || metadata.span_base == nullptr) {
        return;
    }

    try {
        std::scoped_lock lock(metadata_mutex_);
        auto span_iter = small_spans_.find(metadata.span_base);
        if (span_iter != small_spans_.end()) {
            small_span_accounting& span = span_iter->second;
            if (span.live_count > 0) {
                --span.live_count;
            }
            ++span.remote_pending_count;
        }
        cached_small_blocks_[ptr] = cached_small_block{
            .span = metadata.span,
            .span_base = metadata.span_base,
            .span_block_count = metadata.span_block_count,
            .class_id = metadata.class_id,
            .slot_size = metadata.slot_size,
            .location = small_block_location::remote_pending,
        };
    } catch (...) {
    }
}

void memory_pool::account_live_to_central(void* ptr,
                                          const allocation_metadata& metadata) noexcept {
    if (!stats_enabled() || ptr == nullptr || metadata.span_base == nullptr) {
        return;
    }

    std::scoped_lock lock(metadata_mutex_);
    auto span_iter = small_spans_.find(metadata.span_base);
    if (span_iter == small_spans_.end()) {
        return;
    }

    small_span_accounting& span = span_iter->second;
    if (span.live_count > 0) {
        --span.live_count;
    }
    ++span.central_free_count;
}

void memory_pool::account_thread_cache_to_central(void* ptr) noexcept {
    if (!stats_enabled() || ptr == nullptr) {
        return;
    }

    cached_small_block_map::node_type removed;
    {
        std::scoped_lock lock(metadata_mutex_);
        auto cached_iter = cached_small_blocks_.find(ptr);
        if (cached_iter == cached_small_blocks_.end()) {
            return;
        }

        const cached_small_block cached = cached_iter->second;
        auto span_iter = small_spans_.find(cached.span_base);
        if (span_iter != small_spans_.end()) {
            small_span_accounting& span = span_iter->second;
            if (cached.location == small_block_location::remote_pending) {
                if (span.remote_pending_count > 0) {
                    --span.remote_pending_count;
                }
            } else if (span.thread_cached_count > 0) {
                --span.thread_cached_count;
            }
            ++span.central_free_count;
        }
        removed = cached_small_blocks_.extract(cached_iter);
    }
}

void memory_pool::account_remote_pending_to_thread_cache(void* ptr) noexcept {
    if (!stats_enabled() || ptr == nullptr) {
        return;
    }

    std::scoped_lock lock(metadata_mutex_);
    auto cached_iter = cached_small_blocks_.find(ptr);
    if (cached_iter == cached_small_blocks_.end()) {
        return;
    }

    cached_small_block& cached = cached_iter->second;
    auto span_iter = small_spans_.find(cached.span_base);
    if (span_iter != small_spans_.end()) {
        small_span_accounting& span = span_iter->second;
        if (span.remote_pending_count > 0) {
            --span.remote_pending_count;
        }
        ++span.thread_cached_count;
    }
    cached.location = small_block_location::thread_cache;
}

void memory_pool::account_remote_pending_to_central(void* ptr) noexcept {
    if (!stats_enabled() || ptr == nullptr) {
        return;
    }

    cached_small_block_map::node_type removed;
    {
        std::scoped_lock lock(metadata_mutex_);
        auto cached_iter = cached_small_blocks_.find(ptr);
        if (cached_iter == cached_small_blocks_.end()) {
            return;
        }

        const cached_small_block cached = cached_iter->second;
        auto span_iter = small_spans_.find(cached.span_base);
        if (span_iter != small_spans_.end()) {
            small_span_accounting& span = span_iter->second;
            if (span.remote_pending_count > 0) {
                --span.remote_pending_count;
            }
            ++span.central_free_count;
        }
        removed = cached_small_blocks_.extract(cached_iter);
    }
}

void memory_pool::erase_small_span(void* span_base) noexcept {
    if (span_base == nullptr) {
        return;
    }

    small_span_accounting_map::node_type removed;
    {
        std::scoped_lock lock(metadata_mutex_);
        auto iter = small_spans_.find(span_base);
        if (iter != small_spans_.end()) {
            removed = small_spans_.extract(iter);
        }
    }
}

memory_pool::allocation_metadata* memory_pool::lookup_allocation_metadata_locked(
    void* ptr) noexcept {
    auto* header = static_cast<span_header*>(radix_page_map_.lookup(ptr));
    if (header == nullptr || header->kind != span_kind::allocation ||
        header->owner == nullptr) {
        return nullptr;
    }
    return static_cast<allocation_metadata*>(header->owner);
}

const memory_pool::allocation_metadata* memory_pool::lookup_allocation_metadata_locked(
    void* ptr) const noexcept {
    auto* header = static_cast<const span_header*>(radix_page_map_.lookup(ptr));
    if (header == nullptr || header->kind != span_kind::allocation ||
        header->owner == nullptr) {
        return nullptr;
    }
    return static_cast<const allocation_metadata*>(header->owner);
}

bool memory_pool::allocation_range_overlaps_locked(void* ptr,
                                                   std::size_t size) const noexcept {
    if (ptr == nullptr || size == 0) {
        return false;
    }

    const auto begin = reinterpret_cast<std::uintptr_t>(ptr);
    if (size > std::numeric_limits<std::uintptr_t>::max() - begin) {
        return true;
    }
    const std::uintptr_t end = begin + size;

    for (const live_allocation_node* node = live_allocations_head_; node != nullptr;
         node = node->next) {
        const allocation_metadata* metadata = node->metadata.get();
        if (metadata == nullptr || metadata->user_ptr == nullptr) {
            continue;
        }

        const auto other_begin = reinterpret_cast<std::uintptr_t>(metadata->user_ptr);
        const std::size_t other_size = std::max<std::size_t>(metadata->usable_size, 1);
        if (other_size > std::numeric_limits<std::uintptr_t>::max() - other_begin) {
            return true;
        }
        const std::uintptr_t other_end = other_begin + other_size;
        if (begin < other_end && other_begin < end) {
            return true;
        }
    }
    return false;
}

void memory_pool::link_live_allocation_locked(live_allocation_node& node) noexcept {
    node.previous = nullptr;
    node.next = live_allocations_head_;
    if (node.next != nullptr) {
        node.next->previous = &node;
    }
    live_allocations_head_ = &node;
    if (node.metadata != nullptr) {
        node.metadata->live_node = &node;
    }
    ++live_allocation_count_;
}

void memory_pool::unlink_live_allocation_locked(live_allocation_node& node) noexcept {
    if (node.previous != nullptr) {
        node.previous->next = node.next;
    } else if (live_allocations_head_ == &node) {
        live_allocations_head_ = node.next;
    }

    if (node.next != nullptr) {
        node.next->previous = node.previous;
    }
    node.previous = nullptr;
    node.next = nullptr;
    if (node.metadata != nullptr) {
        node.metadata->live_node = nullptr;
    }
    if (live_allocation_count_ > 0) {
        --live_allocation_count_;
    }
}

void memory_pool::erase_live_allocation_locked(live_allocation_node& node) noexcept {
    unlink_live_allocation_locked(node);
    destroy_live_allocation_node(&node);
}

void memory_pool::clear_live_allocation_metadata() noexcept {
    while (true) {
        std::scoped_lock lock(metadata_mutex_);
        live_allocation_node* node = live_allocations_head_;
        if (node == nullptr) {
            live_allocation_count_ = 0;
            return;
        }
        if (node->metadata != nullptr) {
            unregister_allocation_locked(*node->metadata);
        }
        erase_live_allocation_locked(*node);
    }
}

void memory_pool::unregister_allocation_locked(const allocation_metadata& metadata) noexcept {
    if (metadata.user_ptr == nullptr) {
        return;
    }
    const std::size_t range_size = std::max<std::size_t>(metadata.usable_size, 1);
    radix_page_map_.unregister_range(
        metadata.user_ptr,
        range_size,
        const_cast<span_header*>(&metadata.header));
}

void memory_pool::validate_debug_guards(const allocation_metadata& metadata) noexcept {
    if (!metadata.debug_allocation || metadata.debug == nullptr || metadata.user_ptr == nullptr) {
        return;
    }

    bool canary_ok = metadata.debug->magic == kDebugMagic &&
                     metadata.debug->canary == kDebugCanary &&
                     metadata.debug->requested_size == metadata.requested_size &&
                     metadata.debug->usable_size == metadata.usable_size;
    bool redzone_ok = true;
    const auto* user = static_cast<const std::byte*>(metadata.user_ptr);
    const auto* prefix = user - kDebugRedzoneSize;
    const auto* suffix = user + metadata.usable_size;
    for (std::size_t index = 0; index < kDebugRedzoneSize; ++index) {
        if (prefix[index] != static_cast<std::byte>(kRedzonePattern) ||
            suffix[index] != static_cast<std::byte>(kRedzonePattern)) {
            redzone_ok = false;
            break;
        }
    }

    if (!canary_ok) {
        ++stats_.canary_mismatch_count;
    }
    if (!redzone_ok) {
        ++stats_.redzone_corruption_count;
    }
}

void memory_pool::validate_debug_poison(const quarantine_entry& entry) noexcept {
    if (!entry.metadata.debug_allocation || entry.ptr == nullptr) {
        return;
    }

    const auto* payload = static_cast<const unsigned char*>(entry.ptr);
    for (std::size_t index = 0; index < entry.metadata.usable_size; ++index) {
        if (payload[index] != kFreedMemoryPattern) {
            std::scoped_lock lock(metadata_mutex_);
            ++stats_.use_after_free_count;
            return;
        }
    }
}

std::string memory_pool::build_leak_report_locked() const {
    std::ostringstream output;
    std::uint64_t live_bytes = 0;
    for (const live_allocation_node* node = live_allocations_head_; node != nullptr;
         node = node->next) {
        if (node->metadata != nullptr) {
            live_bytes += node->metadata->usable_size;
        }
    }
    output << "live_allocations=" << live_allocation_count_
           << " live_bytes=" << live_bytes
           << " quarantine_count=" << quarantine_.size()
           << " quarantined_bytes=" << quarantine_bytes_ << '\n';
    return output.str();
}

} // namespace ump
