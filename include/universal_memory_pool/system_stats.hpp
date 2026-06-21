#pragma once

#include <cstdint>

namespace ump {

struct process_memory_snapshot {
    bool available = false;
    std::uint64_t resident_set_bytes = 0;
};

[[nodiscard]] process_memory_snapshot current_process_memory() noexcept;

} // namespace ump
