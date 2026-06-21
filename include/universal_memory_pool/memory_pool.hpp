#pragma once

#include "universal_memory_pool/arena.hpp"
#include "universal_memory_pool/detail/metadata_allocator.hpp"
#include "universal_memory_pool/detail/metadata_stl_allocator.hpp"
#include "universal_memory_pool/detail/radix_page_map.hpp"
#include "universal_memory_pool/object_pool.hpp"
#include "universal_memory_pool/options.hpp"
#include "universal_memory_pool/size_class.hpp"
#include "universal_memory_pool/stats.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <new>
#include <ostream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ump {

class memory_pool {
public:
    explicit memory_pool(pool_options options = {});
    ~memory_pool();

    memory_pool(const memory_pool&) = delete;
    memory_pool& operator=(const memory_pool&) = delete;
    memory_pool(memory_pool&&) = delete;
    memory_pool& operator=(memory_pool&&) = delete;

    [[nodiscard]] void* allocate(std::size_t size);
    [[nodiscard]] void* allocate(std::size_t size, std::size_t alignment);
    [[nodiscard]] allocation_result allocate_at_least(
        std::size_t size,
        std::size_t alignment = alignof(std::max_align_t));
    [[nodiscard]] std::size_t usable_size(void* ptr) const noexcept;
    [[nodiscard]] void* reallocate(void* ptr,
                                   std::size_t new_size,
                                   std::size_t alignment = alignof(std::max_align_t));

    void deallocate(void* ptr) noexcept;
    void deallocate_sized(void* ptr,
                          std::size_t size,
                          std::size_t alignment = alignof(std::max_align_t)) noexcept;

    template <class T, class... Args>
    [[nodiscard]] T* create(Args&&... args) {
        void* memory = allocate(sizeof(T), alignof(T));
        if (memory == nullptr) {
            throw std::bad_alloc();
        }
        try {
            return ::new (memory) T(std::forward<Args>(args)...);
        } catch (...) {
            deallocate_sized(memory, sizeof(T), alignof(T));
            throw;
        }
    }

    template <class T>
    void destroy(T* ptr) noexcept {
        if (ptr == nullptr) {
            return;
        }
        ptr->~T();
        deallocate_sized(ptr, sizeof(T), alignof(T));
    }

    void release() noexcept;
    void purge() noexcept;
    void trim() noexcept;

    [[nodiscard]] pool_options options() const noexcept;
    [[nodiscard]] memory_pool_stats stats() const noexcept;
    void dump_stats(std::ostream& output) const;
    [[nodiscard]] std::string dump_json() const;
    void dump_leaks(std::ostream& output) const;
    [[nodiscard]] std::string leak_report() const;

private:
    struct thread_cache;

    struct pool_lifetime_token {
        std::atomic<bool> alive{true};
    };

    struct remote_free_node {
        remote_free_node* next = nullptr;
    };

    enum class span_kind : std::uint8_t {
        small,
        allocation,
    };

    struct span_header {
        span_kind kind = span_kind::small;
        void* owner = nullptr;
        void* base = nullptr;
        std::size_t reserved_bytes = 0;
        std::size_t class_id = size_class_map::kLargeObjectClass;
    };

    struct central_span {
        span_header header;
        void* base = nullptr;
        std::size_t reserved_bytes = 0;
        std::size_t class_id = size_class_map::kLargeObjectClass;
        std::size_t usable_size = 0;
        std::size_t slot_size = 0;
        std::size_t block_count = 0;
        std::size_t central_free_count = 0;
        std::size_t uninitialized_count = 0;
        std::size_t next_uninitialized_index = 0;
        remote_free_node* central_free_list = nullptr;
    };

    struct central_span_deleter {
        memory_pool* pool = nullptr;
        void operator()(central_span* span) const noexcept;
    };

    using central_span_ptr = std::unique_ptr<central_span, central_span_deleter>;
    using central_span_vector =
        std::vector<central_span_ptr,
                    detail::metadata_stl_allocator<central_span_ptr>>;

    struct central_cache_bin {
        central_cache_bin() = default;
        explicit central_cache_bin(detail::metadata_allocator* allocator)
            : spans(detail::metadata_stl_allocator<central_span_ptr>(allocator)) {}

        std::mutex mutex;
        central_span_vector spans;
    };

    struct central_cache_bin_deleter {
        memory_pool* pool = nullptr;
        void operator()(central_cache_bin* bin) const noexcept;
    };

    using central_cache_bin_ptr =
        std::unique_ptr<central_cache_bin, central_cache_bin_deleter>;
    using central_cache_bin_vector =
        std::vector<central_cache_bin_ptr,
                    detail::metadata_stl_allocator<central_cache_bin_ptr>>;

    struct central_allocation {
        void* ptr = nullptr;
        central_span* span = nullptr;
        bool from_uninitialized = false;
    };

    struct size_class_config {
        std::size_t block_size = 0;
        std::size_t slot_size = 0;
        std::size_t block_count = 0;
        std::size_t refill_count = 0;
        std::size_t max_cached_count = 0;
    };

    struct remote_free_queue {
        std::atomic<remote_free_node*> head{nullptr};
    };

    struct remote_free_queue_deleter {
        memory_pool* pool = nullptr;
        void operator()(remote_free_queue* queue) const noexcept;
    };

    using remote_free_queue_ptr =
        std::unique_ptr<remote_free_queue, remote_free_queue_deleter>;
    using remote_free_queue_vector =
        std::vector<remote_free_queue_ptr,
                    detail::metadata_stl_allocator<remote_free_queue_ptr>>;

    struct debug_header {
        std::uint64_t magic = 0;
        std::uint64_t canary = 0;
        std::uint64_t allocation_id = 0;
        std::size_t requested_size = 0;
        std::size_t usable_size = 0;
    };

    enum class owner_token_state : std::uint8_t {
        active,
        abandoned,
        closed,
    };

    struct owner_token {
        owner_token(memory_pool& pool, std::size_t class_count);

        owner_token(const owner_token&) = delete;
        owner_token& operator=(const owner_token&) = delete;

        std::atomic<owner_token_state> state{owner_token_state::active};
        std::atomic<thread_cache*> cache{nullptr};
        remote_free_queue_vector remote_bins;
    };

    struct owner_token_deleter {
        memory_pool* pool = nullptr;
        void operator()(owner_token* token) const noexcept;
    };

    using owner_token_ptr = std::unique_ptr<owner_token, owner_token_deleter>;
    using owner_token_vector =
        std::vector<owner_token_ptr,
                    detail::metadata_stl_allocator<owner_token_ptr>>;

    [[nodiscard]] static detail::metadata_allocator& thread_cache_metadata_allocator();

    using thread_cache_block_vector =
        std::vector<void*, detail::metadata_stl_allocator<void*>>;

    struct thread_cache_bin {
        thread_cache_bin();

        thread_cache_block_vector blocks;
    };

    using thread_cache_bin_vector =
        std::vector<thread_cache_bin,
                    detail::metadata_stl_allocator<thread_cache_bin>>;

    struct thread_cache {
        thread_cache() = default;
        thread_cache(memory_pool* pool,
                     std::size_t class_count,
                     std::weak_ptr<pool_lifetime_token> lifetime);
        thread_cache(const thread_cache&) = delete;
        thread_cache& operator=(const thread_cache&) = delete;
        ~thread_cache();

        memory_pool* owner = nullptr;
        std::weak_ptr<pool_lifetime_token> lifetime;
        owner_token* token = nullptr;
        thread_cache_bin_vector bins;
        std::size_t cached_bytes = 0;
    };

    struct thread_cache_deleter {
        void operator()(thread_cache* cache) const noexcept;
    };

    using thread_cache_ptr = std::unique_ptr<thread_cache, thread_cache_deleter>;
    using thread_cache_map =
        std::unordered_map<memory_pool*,
                           thread_cache_ptr,
                           std::hash<memory_pool*>,
                           std::equal_to<memory_pool*>,
                           detail::metadata_stl_allocator<
                               std::pair<memory_pool* const, thread_cache_ptr>>>;

    struct live_allocation_node;

    struct allocation_metadata {
        span_header header;
        live_allocation_node* live_node = nullptr;
        std::size_t requested_size = 0;
        std::size_t usable_size = 0;
        std::size_t slot_size = 0;
        std::size_t alignment = alignof(std::max_align_t);
        std::size_t class_id = size_class_map::kLargeObjectClass;
        central_span* span = nullptr;
        owner_token* owner = nullptr;
        void* user_ptr = nullptr;
        void* span_base = nullptr;
        std::size_t span_block_count = 0;
        std::size_t span_central_free_count = 0;
        std::size_t span_uninitialized_count = 0;
        void* raw_allocation = nullptr;
        std::size_t raw_size = 0;
        debug_header* debug = nullptr;
        bool small = false;
        bool debug_allocation = false;
        bool from_thread_cache = false;
        bool from_uninitialized = false;
    };

    struct allocation_metadata_deleter {
        memory_pool* pool = nullptr;
        void operator()(allocation_metadata* metadata) const noexcept;
    };

    using allocation_metadata_ptr =
        std::unique_ptr<allocation_metadata, allocation_metadata_deleter>;

    struct live_allocation_node {
        explicit live_allocation_node(allocation_metadata_ptr metadata) noexcept
            : metadata(std::move(metadata)) {}

        allocation_metadata_ptr metadata;
        live_allocation_node* previous = nullptr;
        live_allocation_node* next = nullptr;
    };

    enum class small_block_location : std::uint8_t {
        thread_cache,
        remote_pending,
    };

    struct cached_small_block {
        central_span* span = nullptr;
        void* span_base = nullptr;
        std::size_t span_block_count = 0;
        std::size_t class_id = size_class_map::kLargeObjectClass;
        std::size_t slot_size = 0;
        small_block_location location = small_block_location::thread_cache;
    };

    struct small_span_accounting {
        std::size_t class_id = size_class_map::kLargeObjectClass;
        std::size_t block_count = 0;
        std::size_t central_free_count = 0;
        std::size_t live_count = 0;
        std::size_t thread_cached_count = 0;
        std::size_t remote_pending_count = 0;
        std::size_t quarantine_count = 0;
        std::size_t uninitialized_count = 0;
    };

    struct quarantine_entry {
        void* ptr = nullptr;
        allocation_metadata metadata;
    };

    using cached_small_block_map =
        std::unordered_map<void*,
                           cached_small_block,
                           std::hash<void*>,
                           std::equal_to<void*>,
                           detail::metadata_stl_allocator<
                               std::pair<void* const, cached_small_block>>>;
    using small_span_accounting_map =
        std::unordered_map<void*,
                           small_span_accounting,
                           std::hash<void*>,
                           std::equal_to<void*>,
                           detail::metadata_stl_allocator<
                               std::pair<void* const, small_span_accounting>>>;
    using freed_pointer_set =
        std::unordered_set<void*,
                           std::hash<void*>,
                           std::equal_to<void*>,
                           detail::metadata_stl_allocator<void*>>;
    using quarantine_queue =
        std::list<quarantine_entry,
                  detail::metadata_stl_allocator<quarantine_entry>>;

    static thread_cache_map& thread_caches();

    [[nodiscard]] bool can_use_small_pool(std::size_t size, std::size_t alignment) const noexcept;
    [[nodiscard]] std::size_t effective_allocation_alignment(
        std::size_t alignment) const noexcept;
    [[nodiscard]] void* allocate_debug(std::size_t size,
                                        std::size_t alignment,
                                        std::size_t requested_alignment);
    [[nodiscard]] void* allocate_small(std::size_t size,
                                        std::size_t alignment,
                                        std::size_t requested_alignment);
    [[nodiscard]] void* allocate_large(std::size_t size,
                                        std::size_t alignment,
                                        std::size_t requested_alignment);
    void deallocate_debug(void* ptr,
                          std::size_t size,
                          std::size_t alignment,
                          bool validate_size) noexcept;
    [[nodiscard]] thread_cache& thread_cache_for();
    [[nodiscard]] thread_cache* current_thread_cache() noexcept;
    [[nodiscard]] central_allocation allocate_from_central(std::size_t class_id,
                                                           std::size_t block_size);
    void allocate_batch_from_central(thread_cache& cache,
                                     std::size_t class_id,
                                     std::size_t count);
    [[nodiscard]] central_cache_bin* create_central_cache_bin();
    void destroy_central_cache_bin(central_cache_bin* bin) noexcept;
    [[nodiscard]] central_span* create_central_span_locked(std::size_t class_id,
                                                           std::size_t block_size);
    void destroy_central_span(central_span* span) noexcept;
    void destroy_allocation_metadata(allocation_metadata* metadata) noexcept;
    [[nodiscard]] live_allocation_node* create_live_allocation_node(
        allocation_metadata_ptr metadata);
    void destroy_live_allocation_node(live_allocation_node* node) noexcept;
    [[nodiscard]] central_span* find_central_span_with_available_locked(
        central_cache_bin& bin) noexcept;
    [[nodiscard]] remote_free_node* allocate_from_span_locked(central_span& span,
                                                              bool& from_uninitialized);
    void register_small_span(central_span& span);
    void unregister_small_span(const central_span& span) noexcept;
    [[nodiscard]] span_header* lookup_span_header(void* ptr) noexcept;
    [[nodiscard]] const span_header* lookup_span_header(void* ptr) const noexcept;
    [[nodiscard]] central_span* lookup_small_span(void* ptr) const noexcept;
    void refill_thread_cache(thread_cache& cache, std::size_t class_id, std::size_t block_size);
    void release_cached_blocks(thread_cache& cache, std::size_t class_id, std::size_t target_count) noexcept;
    void return_batch_to_central(void* const* ptrs,
                                 std::size_t count,
                                 const allocation_metadata& metadata) noexcept;
    void return_to_central(void* ptr, const allocation_metadata& metadata) noexcept;
    void release_small_deallocation(void* ptr, const allocation_metadata& metadata) noexcept;
    void cache_small_deallocation(thread_cache& cache, void* ptr, const allocation_metadata& metadata) noexcept;
    [[nodiscard]] remote_free_queue* create_remote_free_queue();
    void destroy_remote_free_queue(remote_free_queue* queue) noexcept;
    [[nodiscard]] owner_token* create_owner_token(thread_cache& cache);
    void destroy_owner_token(owner_token* token) noexcept;
    void abandon_thread_cache(thread_cache& cache) noexcept;
    void remote_push(owner_token& owner, std::size_t class_id, void* ptr) noexcept;
    void drain_remote_frees(thread_cache& cache) noexcept;
    void drain_abandoned_remote_frees() noexcept;
    void drain_all_remote_frees_to_central() noexcept;
    void drain_owner_token_to_central(owner_token& owner) noexcept;
    void drain_quarantine_to_limit(std::size_t target_bytes) noexcept;
    void release_debug_allocation(const quarantine_entry& entry) noexcept;
    void release_live_debug_allocations() noexcept;
    void release_provider_allocation(void* ptr, std::size_t size) noexcept;
    void account_central_to_thread_cache(const central_allocation& allocation,
                                         std::size_t class_id) noexcept;
    void account_live_to_thread_cache(void* ptr, const allocation_metadata& metadata) noexcept;
    void account_live_to_remote_pending(void* ptr, const allocation_metadata& metadata) noexcept;
    void account_live_to_central(void* ptr, const allocation_metadata& metadata) noexcept;
    void account_thread_cache_to_central(void* ptr) noexcept;
    void account_remote_pending_to_thread_cache(void* ptr) noexcept;
    void account_remote_pending_to_central(void* ptr) noexcept;
    void erase_small_span(void* span_base) noexcept;
    [[nodiscard]] allocation_metadata* lookup_allocation_metadata_locked(void* ptr) noexcept;
    [[nodiscard]] const allocation_metadata* lookup_allocation_metadata_locked(
        void* ptr) const noexcept;
    [[nodiscard]] bool allocation_range_overlaps_locked(
        void* ptr,
        std::size_t size) const noexcept;
    void link_live_allocation_locked(live_allocation_node& node) noexcept;
    void unlink_live_allocation_locked(live_allocation_node& node) noexcept;
    void erase_live_allocation_locked(live_allocation_node& node) noexcept;
    void clear_live_allocation_metadata() noexcept;
    void unregister_allocation_locked(const allocation_metadata& metadata) noexcept;
    void validate_debug_guards(const allocation_metadata& metadata) noexcept;
    void validate_debug_poison(const quarantine_entry& entry) noexcept;
    [[nodiscard]] std::string build_leak_report_locked() const;
    [[nodiscard]] std::uint64_t release_empty_central_pools() noexcept;
    void release_all_central_spans() noexcept;
    [[nodiscard]] const size_class_config& class_config(std::size_t class_id) const noexcept;
    [[nodiscard]] std::size_t slot_size_for_class(std::size_t class_id) const noexcept;
    [[nodiscard]] static std::uint64_t span_cached_bytes(const central_span& span) noexcept;
    [[nodiscard]] bool stats_enabled() const noexcept;
    [[nodiscard]] std::uint64_t enforce_central_cache_limit() noexcept;
    void record_dirty_bytes(std::uint64_t bytes) noexcept;
    void record_dirty_bytes_reused(std::uint64_t bytes) noexcept;
    void record_purged_bytes(std::uint64_t bytes) noexcept;
    void record_released_bytes(std::uint64_t bytes) noexcept;
    void record_thread_cache_hit() noexcept;
    void record_thread_cache_miss() noexcept;
    void record_thread_cache_refill() noexcept;
    void record_thread_cache_release() noexcept;
    void record_central_cache_hit() noexcept;
    void record_remote_free() noexcept;
    void record_remote_free_drained(std::uint64_t count) noexcept;
    void record_allocation(void* ptr, allocation_metadata metadata);
    void record_deallocation(const allocation_metadata& metadata) noexcept;
    void handle_unknown_deallocation(void* ptr) noexcept;
    void validate_sized_deallocation(const allocation_metadata& metadata,
                                     std::size_t size,
                                     std::size_t alignment) noexcept;
    void poison_allocation(void* ptr, const allocation_metadata& metadata) noexcept;
    [[nodiscard]] bool debug_checks_enabled() const noexcept;

    pool_options options_;
    page_provider* provider_ = nullptr;
    size_class_map size_map_;
    std::size_t small_slot_alignment_ = alignof(std::max_align_t);
    std::shared_ptr<pool_lifetime_token> lifetime_;
    detail::metadata_allocator metadata_allocator_;
    central_cache_bin_vector central_bins_;
    mutable std::mutex owner_tokens_mutex_;
    owner_token_vector owner_tokens_;
    mutable std::mutex metadata_mutex_;
    detail::radix_page_map radix_page_map_;
    detail::radix_page_map span_page_map_;
    live_allocation_node* live_allocations_head_ = nullptr;
    std::size_t live_allocation_count_ = 0;
    cached_small_block_map cached_small_blocks_;
    small_span_accounting_map small_spans_;
    freed_pointer_set freed_pointers_;
    quarantine_queue quarantine_;
    std::size_t quarantine_bytes_ = 0;
    std::uint64_t next_allocation_id_ = 1;
    memory_pool_stats stats_;
    std::array<size_class_config, size_class_map::kClassCount> size_class_configs_{};
    std::atomic<std::uint64_t> thread_cache_hits_{0};
    std::atomic<std::uint64_t> thread_cache_misses_{0};
    std::atomic<std::uint64_t> thread_cache_refill_count_{0};
    std::atomic<std::uint64_t> thread_cache_release_count_{0};
    std::atomic<std::uint64_t> central_cache_hits_{0};
    std::atomic<std::uint64_t> remote_free_count_{0};
    std::atomic<std::uint64_t> remote_free_drained_{0};
};

} // namespace ump

#include "universal_memory_pool/allocator.hpp"
#include "universal_memory_pool/pmr.hpp"
