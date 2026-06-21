#pragma once

#include "universal_memory_pool/detail/metadata_allocator.hpp"

#include <cstddef>
#include <limits>
#include <new>
#include <type_traits>

namespace ump::detail {

template <class T>
class metadata_stl_allocator {
public:
    using value_type = T;
    using propagate_on_container_copy_assignment = std::true_type;
    using propagate_on_container_move_assignment = std::true_type;
    using propagate_on_container_swap = std::true_type;
    using is_always_equal = std::false_type;

    metadata_stl_allocator() noexcept = default;

    explicit metadata_stl_allocator(metadata_allocator& allocator) noexcept
        : allocator_(&allocator) {}

    explicit metadata_stl_allocator(metadata_allocator* allocator) noexcept
        : allocator_(allocator) {}

    template <class U>
    metadata_stl_allocator(const metadata_stl_allocator<U>& other) noexcept
        : allocator_(other.resource()) {}

    [[nodiscard]] T* allocate(std::size_t count) {
        if (count > std::numeric_limits<std::size_t>::max() / sizeof(T)) {
            throw std::bad_array_new_length();
        }
        const std::size_t bytes = count * sizeof(T);
        if (allocator_ == nullptr) {
            return static_cast<T*>(::operator new(bytes, std::align_val_t{alignof(T)}));
        }
        return static_cast<T*>(allocator_->allocate(bytes, alignof(T)));
    }

    void deallocate(T* ptr, std::size_t count) noexcept {
        if (ptr == nullptr) {
            return;
        }
        const std::size_t bytes = count * sizeof(T);
        if (allocator_ == nullptr) {
            ::operator delete(ptr, std::align_val_t{alignof(T)});
            return;
        }
        allocator_->deallocate(ptr, bytes, alignof(T));
    }

    [[nodiscard]] metadata_allocator* resource() const noexcept {
        return allocator_;
    }

    template <class U>
    [[nodiscard]] bool operator==(const metadata_stl_allocator<U>& other) const noexcept {
        return allocator_ == other.resource();
    }

    template <class U>
    [[nodiscard]] bool operator!=(const metadata_stl_allocator<U>& other) const noexcept {
        return !(*this == other);
    }

private:
    template <class>
    friend class metadata_stl_allocator;

    metadata_allocator* allocator_ = nullptr;
};

} // namespace ump::detail
