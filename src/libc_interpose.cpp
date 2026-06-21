#include "universal_memory_pool/malloc_shim.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <pthread.h>
#include <sys/mman.h>
#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif
#endif

namespace ump::malloc_shim::detail {
bool inside_malloc_shim() noexcept;
bool default_pool_initializing() noexcept;
} // namespace ump::malloc_shim::detail

namespace {

namespace shim_detail = ump::malloc_shim::detail;

constexpr std::uint64_t kFallbackMagic = 0x554D504D4D41504ull;
thread_local unsigned g_interpose_depth = 0;
std::atomic_bool g_after_fork_child{false};
std::atomic_flag g_fallback_registry_lock = ATOMIC_FLAG_INIT;

struct fallback_header {
    std::uint64_t magic = 0;
    void* mapping = nullptr;
    std::size_t mapping_size = 0;
    std::size_t requested_size = 0;
    std::size_t alignment = 0;
    void* user_ptr = nullptr;
    fallback_header* next = nullptr;
};

fallback_header* g_fallback_head = nullptr;

class interpose_guard {
public:
    interpose_guard() noexcept {
        ++g_interpose_depth;
    }

    ~interpose_guard() {
        --g_interpose_depth;
    }
};

class fallback_registry_guard {
public:
    fallback_registry_guard() noexcept {
        while (g_fallback_registry_lock.test_and_set(std::memory_order_acquire)) {
        }
    }

    ~fallback_registry_guard() {
        g_fallback_registry_lock.clear(std::memory_order_release);
    }
};

[[nodiscard]] bool inside_interpose() noexcept {
    return g_interpose_depth != 0;
}

[[nodiscard]] bool should_use_fallback() noexcept {
    return g_after_fork_child.load(std::memory_order_acquire) ||
           inside_interpose() || shim_detail::inside_malloc_shim() ||
           shim_detail::default_pool_initializing();
}

#if !defined(_WIN32)
void mark_after_fork_child() noexcept {
    g_after_fork_child.store(true, std::memory_order_release);
    g_fallback_head = nullptr;
    g_fallback_registry_lock.clear(std::memory_order_release);
}

__attribute__((constructor)) void install_fork_child_fallback() noexcept {
    (void)pthread_atfork(nullptr, nullptr, mark_after_fork_child);
}
#endif

#if !defined(_WIN32)
using real_free_fn = void (*)(void*) noexcept;
using real_realloc_fn = void* (*)(void*, std::size_t) noexcept;

[[nodiscard]] void* resolve_next_symbol(const char* name) noexcept {
    interpose_guard guard;
    return dlsym(RTLD_NEXT, name);
}

[[nodiscard]] real_free_fn real_free() noexcept {
    static auto* fn = reinterpret_cast<real_free_fn>(resolve_next_symbol("free"));
    return fn;
}

[[nodiscard]] real_realloc_fn real_realloc() noexcept {
    static auto* fn = reinterpret_cast<real_realloc_fn>(resolve_next_symbol("realloc"));
    return fn;
}
#endif

[[nodiscard]] bool is_power_of_two(std::size_t value) noexcept {
    return value != 0 && (value & (value - 1)) == 0;
}

[[nodiscard]] std::size_t normalize_size(std::size_t size) noexcept {
    return size == 0 ? 1 : size;
}

[[nodiscard]] std::size_t normalize_alignment(std::size_t alignment) noexcept {
    return std::max<std::size_t>(alignment, alignof(std::max_align_t));
}

[[nodiscard]] bool checked_add(std::size_t lhs, std::size_t rhs, std::size_t& out) noexcept {
    if (lhs > std::numeric_limits<std::size_t>::max() - rhs) {
        return false;
    }
    out = lhs + rhs;
    return true;
}

[[nodiscard]] std::byte* align_pointer(std::byte* ptr, std::size_t alignment) noexcept {
    const auto raw = reinterpret_cast<std::uintptr_t>(ptr);
    const auto aligned = (raw + alignment - 1) & ~(static_cast<std::uintptr_t>(alignment) - 1);
    return reinterpret_cast<std::byte*>(aligned);
}

[[nodiscard]] void* os_reserve(std::size_t size) noexcept {
#if defined(_WIN32)
    return VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    void* ptr = mmap(nullptr,
                     size,
                     PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS,
                     -1,
                     0);
    return ptr == MAP_FAILED ? nullptr : ptr;
#endif
}

void os_release(void* ptr, std::size_t size) noexcept {
    if (ptr == nullptr || size == 0) {
        return;
    }
#if defined(_WIN32)
    (void)size;
    VirtualFree(ptr, 0, MEM_RELEASE);
#else
    munmap(ptr, size);
#endif
}

void register_fallback_header(fallback_header* header) noexcept {
    fallback_registry_guard guard;
    header->next = g_fallback_head;
    g_fallback_head = header;
}

[[nodiscard]] fallback_header* find_fallback_header_locked(void* ptr) noexcept {
    if (ptr == nullptr) {
        return nullptr;
    }
    for (fallback_header* header = g_fallback_head; header != nullptr; header = header->next) {
        if (header->user_ptr == ptr && header->magic == kFallbackMagic) {
            return header;
        }
    }
    return nullptr;
}

[[nodiscard]] fallback_header* unregister_fallback_header(void* ptr) noexcept {
    fallback_registry_guard guard;
    fallback_header* previous = nullptr;
    fallback_header* current = g_fallback_head;
    while (current != nullptr) {
        if (current->user_ptr == ptr && current->magic == kFallbackMagic) {
            if (previous == nullptr) {
                g_fallback_head = current->next;
            } else {
                previous->next = current->next;
            }
            current->next = nullptr;
            return current;
        }
        previous = current;
        current = current->next;
    }
    return nullptr;
}

[[nodiscard]] std::size_t fallback_usable_size_for_registered(void* ptr) noexcept {
    fallback_registry_guard guard;
    fallback_header* header = find_fallback_header_locked(ptr);
    return header == nullptr ? 0 : header->requested_size;
}

[[nodiscard]] void* fallback_allocate(std::size_t size, std::size_t alignment) noexcept {
    size = normalize_size(size);
    alignment = normalize_alignment(alignment);
    if (!is_power_of_two(alignment)) {
        return nullptr;
    }

    std::size_t header_and_payload = 0;
    if (!checked_add(sizeof(fallback_header), size, header_and_payload)) {
        return nullptr;
    }
    std::size_t mapping_size = 0;
    if (!checked_add(header_and_payload, alignment - 1, mapping_size)) {
        return nullptr;
    }

    void* mapping = os_reserve(mapping_size);
    if (mapping == nullptr) {
        return nullptr;
    }

    auto* begin = static_cast<std::byte*>(mapping);
    std::byte* user = align_pointer(begin + sizeof(fallback_header), alignment);
    auto* header = reinterpret_cast<fallback_header*>(user - sizeof(fallback_header));
    *header = fallback_header{
        .magic = kFallbackMagic,
        .mapping = mapping,
        .mapping_size = mapping_size,
        .requested_size = size,
        .alignment = alignment,
        .user_ptr = user,
        .next = nullptr,
    };
    register_fallback_header(header);
    return user;
}

[[nodiscard]] bool fallback_deallocate(void* ptr) noexcept {
    fallback_header* header = unregister_fallback_header(ptr);
    if (header == nullptr) {
        return false;
    }

    void* mapping = header->mapping;
    const std::size_t mapping_size = header->mapping_size;
    header->magic = 0;
    os_release(mapping, mapping_size);
    return true;
}

[[nodiscard]] std::size_t fallback_usable_size(void* ptr) noexcept {
    return fallback_usable_size_for_registered(ptr);
}

[[nodiscard]] void* shim_allocate(std::size_t size, std::size_t alignment) noexcept {
    if (should_use_fallback()) {
        return fallback_allocate(size, alignment);
    }

    interpose_guard guard;
    if (alignment <= alignof(std::max_align_t)) {
        return ump::malloc_shim::malloc(size);
    }
    return ump::malloc_shim::aligned_alloc(alignment, size);
}

void shim_deallocate(void* ptr) noexcept {
    if (ptr == nullptr) {
        return;
    }
    if (fallback_deallocate(ptr)) {
        return;
    }
    if (should_use_fallback()) {
        return;
    }

    interpose_guard guard;
    if (ump::malloc_shim::usable_size(ptr) != 0) {
        ump::malloc_shim::free(ptr);
        return;
    }
#if !defined(_WIN32)
    if (auto* free_fn = real_free(); free_fn != nullptr) {
        free_fn(ptr);
    }
#endif
}

[[nodiscard]] std::size_t shim_usable_size(void* ptr) noexcept {
    if (ptr == nullptr) {
        return 0;
    }
    if (const std::size_t fallback_size = fallback_usable_size(ptr); fallback_size != 0) {
        return fallback_size;
    }
    if (should_use_fallback()) {
        return 0;
    }

    interpose_guard guard;
    return ump::malloc_shim::usable_size(ptr);
}

[[nodiscard]] void* shim_reallocate_unknown(void* ptr, std::size_t size) noexcept {
    if (should_use_fallback()) {
        return nullptr;
    }
#if !defined(_WIN32)
    if (auto* realloc_fn = real_realloc(); realloc_fn != nullptr) {
        return realloc_fn(ptr, size);
    }
#endif
    return nullptr;
}

} // namespace

extern "C" {

void* malloc(std::size_t size) noexcept {
    return shim_allocate(size, alignof(std::max_align_t));
}

void free(void* ptr) noexcept {
    shim_deallocate(ptr);
}

void* calloc(std::size_t count, std::size_t size) noexcept {
    if (count != 0 && size > std::numeric_limits<std::size_t>::max() / count) {
        return nullptr;
    }

    const std::size_t bytes = count * size;
    void* ptr = malloc(bytes);
    if (ptr == nullptr) {
        return nullptr;
    }
    std::memset(ptr, 0, bytes);
    return ptr;
}

void* realloc(void* ptr, std::size_t size) noexcept {
    if (ptr == nullptr) {
        return malloc(size);
    }
    if (size == 0) {
        free(ptr);
        return nullptr;
    }

    const std::size_t old_size = shim_usable_size(ptr);
    if (old_size == 0) {
        return shim_reallocate_unknown(ptr, size);
    }

    void* next = malloc(size);
    if (next == nullptr) {
        return nullptr;
    }
    std::memcpy(next, ptr, std::min(old_size, size));
    free(ptr);
    return next;
}

void* reallocarray(void* ptr, std::size_t count, std::size_t size) noexcept {
    if (count != 0 && size > std::numeric_limits<std::size_t>::max() / count) {
        return nullptr;
    }
    return realloc(ptr, count * size);
}

std::size_t malloc_usable_size(void* ptr) noexcept {
    return shim_usable_size(ptr);
}

void* aligned_alloc(std::size_t alignment, std::size_t size) noexcept {
    if (!is_power_of_two(alignment)) {
        return nullptr;
    }
    return shim_allocate(size, alignment);
}

#if !defined(_WIN32)
int posix_memalign(void** memptr, std::size_t alignment, std::size_t size) noexcept {
    if (!is_power_of_two(alignment) || alignment < sizeof(void*)) {
        return EINVAL;
    }

    void* ptr = shim_allocate(size, alignment);
    if (ptr == nullptr) {
        *memptr = nullptr;
        return ENOMEM;
    }
    *memptr = ptr;
    return 0;
}
#endif

} // extern "C"
