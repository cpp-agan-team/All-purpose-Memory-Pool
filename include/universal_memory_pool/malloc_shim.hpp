#pragma once

#include "universal_memory_pool/stats.hpp"

#include <cstddef>

namespace ump::malloc_shim {

[[nodiscard]] void* malloc(std::size_t size) noexcept;
[[nodiscard]] void* calloc(std::size_t count, std::size_t size) noexcept;
[[nodiscard]] void* realloc(void* ptr, std::size_t size) noexcept;
[[nodiscard]] void* aligned_alloc(std::size_t alignment, std::size_t size) noexcept;
void free(void* ptr) noexcept;

[[nodiscard]] std::size_t usable_size(void* ptr) noexcept;
[[nodiscard]] memory_pool_stats stats() noexcept;
void trim() noexcept;

} // namespace ump::malloc_shim
