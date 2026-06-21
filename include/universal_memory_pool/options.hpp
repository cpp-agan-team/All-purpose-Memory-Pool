#pragma once

#include <cstddef>

namespace ump {

class page_provider;

enum class purge_policy {
    never,
    lazy,
    eager,
};

enum class debug_mode {
    off,
    light,
    full,
};

struct pool_options {
    std::size_t min_slot_size = alignof(std::max_align_t);
    std::size_t max_small_block_size = 32 * 1024;
    std::size_t page_size = 0;
    std::size_t span_size = 64 * 1024;
    std::size_t default_alignment = alignof(std::max_align_t);
    std::size_t thread_cache_limit = 2 * 1024 * 1024;
    std::size_t central_cache_limit = 64 * 1024 * 1024;
    std::size_t debug_quarantine_limit = 64 * 1024;
    page_provider* provider = nullptr;
    purge_policy purge = purge_policy::lazy;
    debug_mode debug = debug_mode::off;
    bool enable_thread_cache = true;
    bool enable_remote_free = true;
    bool enable_stats = true;
    bool cache_aligned = false;
};

} // namespace ump
