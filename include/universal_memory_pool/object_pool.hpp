#pragma once

#include "universal_memory_pool/fixed_pool.hpp"
#include "universal_memory_pool/options.hpp"

#include <cstddef>
#include <new>
#include <type_traits>
#include <utility>

namespace ump {

template <class T>
class object_pool {
public:
    explicit object_pool(std::size_t initial_capacity = 0, pool_options = {})
        : pool_(sizeof(T), alignof(T), initial_capacity) {}

    object_pool(const object_pool&) = delete;
    object_pool& operator=(const object_pool&) = delete;
    object_pool(object_pool&&) = delete;
    object_pool& operator=(object_pool&&) = delete;

    template <class... Args>
    [[nodiscard]] T* create(Args&&... args) {
        void* memory = pool_.allocate();
        try {
            return ::new (memory) T(std::forward<Args>(args)...);
        } catch (...) {
            pool_.deallocate(memory);
            throw;
        }
    }

    void destroy(T* object) noexcept {
        if (object == nullptr) {
            return;
        }
        object->~T();
        pool_.deallocate(object);
    }

    void reserve(std::size_t count) {
        pool_.reserve(count);
    }

    void release_empty_spans() noexcept {}

    [[nodiscard]] memory_pool_stats stats() const noexcept {
        return pool_.stats();
    }

private:
    fixed_pool pool_;
};

} // namespace ump
