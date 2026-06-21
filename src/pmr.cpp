#include "universal_memory_pool/pmr.hpp"

#include <new>

namespace ump {

pool_memory_resource::pool_memory_resource(memory_pool& pool) noexcept : pool_(&pool) {}

void* pool_memory_resource::do_allocate(std::size_t bytes, std::size_t alignment) {
    void* ptr = pool_->allocate(bytes, alignment);
    if (ptr == nullptr) {
        throw std::bad_alloc();
    }
    return ptr;
}

void pool_memory_resource::do_deallocate(void* p, std::size_t bytes, std::size_t alignment) {
    pool_->deallocate_sized(p, bytes, alignment);
}

bool pool_memory_resource::do_is_equal(const std::pmr::memory_resource& other) const noexcept {
    if (this == &other) {
        return true;
    }
    const auto* rhs = dynamic_cast<const pool_memory_resource*>(&other);
    return rhs != nullptr && rhs->pool_ == pool_;
}

} // namespace ump
