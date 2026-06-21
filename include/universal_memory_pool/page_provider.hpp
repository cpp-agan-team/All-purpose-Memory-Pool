#pragma once

#include <cstddef>

namespace ump {

struct page_allocation {
    void* ptr = nullptr;
    std::size_t size = 0;
    std::size_t alignment = 0;

    [[nodiscard]] explicit operator bool() const noexcept {
        return ptr != nullptr && size != 0;
    }
};

class page_provider {
public:
    virtual ~page_provider() = default;

    [[nodiscard]] virtual page_allocation reserve(std::size_t size,
                                                  std::size_t alignment) noexcept = 0;
    [[nodiscard]] virtual bool commit(void* ptr, std::size_t size) noexcept = 0;
    [[nodiscard]] virtual bool decommit(void* ptr, std::size_t size) noexcept = 0;
    [[nodiscard]] virtual bool reset(void* ptr, std::size_t size) noexcept = 0;
    virtual void release(void* ptr, std::size_t size) noexcept = 0;
    [[nodiscard]] virtual std::size_t page_size() const noexcept = 0;
};

[[nodiscard]] page_provider& default_page_provider() noexcept;

} // namespace ump
