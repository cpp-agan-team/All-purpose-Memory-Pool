#include "universal_memory_pool/system_stats.hpp"

#include <cstdint>
#include <cstdio>

#if defined(__linux__)
#include <unistd.h>
#endif

namespace ump {

process_memory_snapshot current_process_memory() noexcept {
#if defined(__linux__)
    FILE* file = std::fopen("/proc/self/statm", "r");
    if (file == nullptr) {
        return {};
    }

    unsigned long total_pages = 0;
    unsigned long resident_pages = 0;
    const int matched = std::fscanf(file, "%lu %lu", &total_pages, &resident_pages);
    std::fclose(file);
    if (matched != 2) {
        return {};
    }

    const long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0) {
        return {};
    }

    return process_memory_snapshot{
        .available = true,
        .resident_set_bytes =
            static_cast<std::uint64_t>(resident_pages) * static_cast<std::uint64_t>(page_size),
    };
#else
    return {};
#endif
}

} // namespace ump
