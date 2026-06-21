#pragma once

#include <bit>
#include <cstddef>
#include <limits>
#include <stdexcept>

namespace ump::detail {

inline bool is_power_of_two(std::size_t value) noexcept {
    return value != 0 && std::has_single_bit(value);
}

inline std::size_t checked_round_up(std::size_t value, std::size_t alignment) {
    if (!is_power_of_two(alignment)) {
        throw std::invalid_argument("alignment must be a non-zero power of two");
    }

    const std::size_t mask = alignment - 1;
    if (value > std::numeric_limits<std::size_t>::max() - mask) {
        throw std::bad_alloc();
    }
    return (value + mask) & ~mask;
}

} // namespace ump::detail
