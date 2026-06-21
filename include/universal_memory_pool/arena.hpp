#pragma once

#include "universal_memory_pool/detail/alignment.hpp"
#include "universal_memory_pool/options.hpp"
#include "universal_memory_pool/stats.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

namespace ump {

class linear_arena {
public:
    class marker {
    public:
        marker() = default;

    private:
        friend class linear_arena;

        marker(std::size_t block_index, std::size_t used, std::uint64_t current_bytes)
            : block_index_(block_index), used_(used), current_bytes_(current_bytes) {}

        std::size_t block_index_ = 0;
        std::size_t used_ = 0;
        std::uint64_t current_bytes_ = 0;
    };

    explicit linear_arena(std::size_t initial_size = 64 * 1024, pool_options options = {});
    ~linear_arena() = default;

    linear_arena(const linear_arena&) = delete;
    linear_arena& operator=(const linear_arena&) = delete;
    linear_arena(linear_arena&&) = delete;
    linear_arena& operator=(linear_arena&&) = delete;

    [[nodiscard]] void* allocate(std::size_t size,
                                 std::size_t alignment = alignof(std::max_align_t));

    void reset() noexcept;
    void release() noexcept;

    [[nodiscard]] marker mark() const noexcept;
    void rewind(marker point) noexcept;

    [[nodiscard]] memory_pool_stats stats() const noexcept;
    [[nodiscard]] std::size_t block_count() const noexcept;

private:
    struct block_deleter {
        std::size_t alignment = alignof(std::max_align_t);

        void operator()(std::byte* ptr) const noexcept {
            if (ptr != nullptr) {
                ::operator delete(ptr, std::align_val_t(alignment));
            }
        }
    };

    struct block {
        std::unique_ptr<std::byte, block_deleter> memory;
        std::size_t size = 0;
        std::size_t used = 0;
    };

    [[nodiscard]] void* try_allocate_from_current(std::size_t size, std::size_t alignment) noexcept;
    void add_block(std::size_t minimum_size, std::size_t alignment);

    std::size_t initial_size_ = 64 * 1024;
    pool_options options_;
    std::vector<block> blocks_;
    std::size_t current_block_ = 0;
    memory_pool_stats stats_;
};

class arena {
public:
    class marker {
    public:
        marker() = default;

    private:
        friend class arena;

        marker(linear_arena::marker storage_marker, std::size_t destructor_count)
            : storage_marker_(storage_marker), destructor_count_(destructor_count) {}

        linear_arena::marker storage_marker_;
        std::size_t destructor_count_ = 0;
    };

    explicit arena(std::size_t initial_size = 64 * 1024, pool_options options = {});
    ~arena();

    arena(const arena&) = delete;
    arena& operator=(const arena&) = delete;
    arena(arena&&) = delete;
    arena& operator=(arena&&) = delete;

    [[nodiscard]] void* allocate(std::size_t size,
                                 std::size_t alignment = alignof(std::max_align_t));

    template <class T, class... Args>
    [[nodiscard]] T* make(Args&&... args) {
        marker rollback = mark();
        void* memory = allocate(sizeof(T), alignof(T));
        T* object = nullptr;
        try {
            object = ::new (memory) T(std::forward<Args>(args)...);
            if constexpr (!std::is_trivially_destructible_v<T>) {
                destructors_.push_back(destructor_record{
                    .destroy = [](void* ptr) noexcept { static_cast<T*>(ptr)->~T(); },
                    .object = object,
                });
            }
        } catch (...) {
            if (object != nullptr) {
                object->~T();
            }
            rewind(rollback);
            throw;
        }
        return object;
    }

    void reset() noexcept;
    void release() noexcept;

    [[nodiscard]] marker mark() const noexcept;
    void rewind(marker point) noexcept;

    [[nodiscard]] memory_pool_stats stats() const noexcept;
    [[nodiscard]] std::size_t destructor_record_count() const noexcept;

private:
    struct destructor_record {
        void (*destroy)(void*) noexcept = nullptr;
        void* object = nullptr;
    };

    void destroy_from(std::size_t first) noexcept;

    linear_arena storage_;
    std::vector<destructor_record> destructors_;
};

} // namespace ump
