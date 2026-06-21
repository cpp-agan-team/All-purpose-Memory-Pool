#pragma once

#include "universal_memory_pool/memory_pool.hpp"

#include <memory_resource>

namespace ump {

class pool_memory_resource : public std::pmr::memory_resource {
public:
    explicit pool_memory_resource(memory_pool& pool) noexcept;

private:
    void* do_allocate(std::size_t bytes, std::size_t alignment) override;
    void do_deallocate(void* p, std::size_t bytes, std::size_t alignment) override;
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override;

    memory_pool* pool_ = nullptr;
};

} // namespace ump
