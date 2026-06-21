#pragma once

#include <array>
#include <cstddef>

namespace ump {

struct size_class_info {
    std::size_t class_id = 0;
    std::size_t block_size = 0;
};

class size_class_map {
public:
    static constexpr std::size_t kLargeObjectClass = static_cast<std::size_t>(-1);
    static constexpr std::size_t kClassCount = 36;
    static constexpr std::size_t kMaxSmallAlignment = 64;

    [[nodiscard]] std::size_t size() const noexcept {
        return kClassCount;
    }

    [[nodiscard]] std::size_t class_for(std::size_t size,
                                        std::size_t alignment,
                                        std::size_t max_small_block_size) const noexcept {
        if (alignment > kMaxSmallAlignment) {
            return kLargeObjectClass;
        }

        const std::size_t requested = size == 0 ? 1 : size;
        if (requested > max_small_block_size) {
            return kLargeObjectClass;
        }

        for (std::size_t index = 0; index < kClassSizes.size(); ++index) {
            if (requested <= kClassSizes[index] && kClassSizes[index] <= max_small_block_size) {
                return index;
            }
        }
        return kLargeObjectClass;
    }

    [[nodiscard]] std::size_t block_size(std::size_t class_id) const noexcept {
        return kClassSizes[class_id];
    }

private:
    static constexpr std::array<std::size_t, kClassCount> kClassSizes = {
        8,    16,   24,   32,   40,   48,   56,   64,   80,
        96,   112,  128,  160,  192,  224,  256,  320,  384,
        448,  512,  640,  768,  896,  1024, 1280, 1536, 1792,
        2048, 3072, 4096, 6144, 8192, 12288, 16384, 24576, 32768,
    };
};

} // namespace ump
