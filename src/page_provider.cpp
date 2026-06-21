#include "universal_memory_pool/page_provider.hpp"

#include "universal_memory_pool/detail/alignment.hpp"

#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <new>
#include <unordered_map>

#if defined(_WIN32)
#include <malloc.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__unix__) || defined(__APPLE__)
#include <cerrno>
#include <sys/mman.h>
#include <unistd.h>
#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif
#endif

namespace ump {

namespace {

enum class allocation_backend {
    fallback_aligned,
    posix_mmap,
    windows_virtual_alloc,
};

struct allocation_record {
    allocation_backend backend = allocation_backend::fallback_aligned;
    std::size_t size = 0;
};

std::size_t fallback_page_size() noexcept {
    return 4096;
}

std::size_t detect_page_size() noexcept {
#if defined(_WIN32)
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    return info.dwPageSize == 0 ? fallback_page_size() : info.dwPageSize;
#elif defined(__unix__) || defined(__APPLE__)
    const long value = sysconf(_SC_PAGESIZE);
    return value <= 0 ? fallback_page_size() : static_cast<std::size_t>(value);
#else
    return fallback_page_size();
#endif
}

void* fallback_aligned_allocate(std::size_t size, std::size_t alignment) noexcept {
#if defined(_WIN32)
    return _aligned_malloc(size, alignment);
#else
    return std::aligned_alloc(alignment, size);
#endif
}

void fallback_aligned_release(void* ptr) noexcept {
#if defined(_WIN32)
    _aligned_free(ptr);
#else
    std::free(ptr);
#endif
}

class platform_page_provider final : public page_provider {
public:
    [[nodiscard]] page_allocation reserve(std::size_t size,
                                          std::size_t alignment) noexcept override {
        try {
            const std::size_t page = page_size();
            const std::size_t normalized_alignment = normalize_alignment(alignment, page);
            const std::size_t normalized_size = size == 0 ? 1 : size;
            const std::size_t reserve_size =
                detail::checked_round_up(normalized_size, std::max(page, normalized_alignment));

            page_allocation allocation =
                reserve_platform(reserve_size, normalized_alignment, page);
            if (!allocation) {
                allocation = reserve_fallback(reserve_size, normalized_alignment);
            }
            return allocation;
        } catch (...) {
            return {};
        }
    }

    [[nodiscard]] bool commit(void* ptr, std::size_t size) noexcept override {
        if (ptr == nullptr) {
            return size == 0;
        }

        const allocation_record record = lookup(ptr);
        if (record.size == 0) {
            return false;
        }

#if defined(_WIN32)
        if (record.backend == allocation_backend::windows_virtual_alloc) {
            return VirtualAlloc(ptr, std::min(size, record.size), MEM_COMMIT, PAGE_READWRITE) !=
                   nullptr;
        }
#endif
        return true;
    }

    [[nodiscard]] bool decommit(void* ptr, std::size_t size) noexcept override {
        if (ptr == nullptr) {
            return size == 0;
        }

        const allocation_record record = lookup(ptr);
        if (record.size == 0) {
            return false;
        }

#if defined(_WIN32)
        if (record.backend == allocation_backend::windows_virtual_alloc) {
            return VirtualFree(ptr, std::min(size, record.size), MEM_DECOMMIT) != 0;
        }
#elif defined(__unix__) || defined(__APPLE__)
        if (record.backend == allocation_backend::posix_mmap) {
            return madvise(ptr, std::min(size, record.size), MADV_DONTNEED) == 0;
        }
#endif
        return true;
    }

    [[nodiscard]] bool reset(void* ptr, std::size_t size) noexcept override {
        if (ptr == nullptr) {
            return size == 0;
        }

        const allocation_record record = lookup(ptr);
        if (record.size == 0) {
            return false;
        }

#if defined(_WIN32)
        if (record.backend == allocation_backend::windows_virtual_alloc) {
            return VirtualAlloc(ptr, std::min(size, record.size), MEM_RESET, PAGE_READWRITE) !=
                   nullptr;
        }
#elif defined(__unix__) || defined(__APPLE__)
        if (record.backend == allocation_backend::posix_mmap) {
#if defined(MADV_FREE)
            if (madvise(ptr, std::min(size, record.size), MADV_FREE) == 0) {
                return true;
            }
            if (errno != EINVAL) {
                return false;
            }
#endif
            return madvise(ptr, std::min(size, record.size), MADV_DONTNEED) == 0;
        }
#endif
        return true;
    }

    void release(void* ptr, std::size_t) noexcept override {
        if (ptr == nullptr) {
            return;
        }

        const allocation_record record = take_record(ptr);
        if (record.size == 0) {
            return;
        }

        switch (record.backend) {
        case allocation_backend::fallback_aligned:
            fallback_aligned_release(ptr);
            break;
        case allocation_backend::posix_mmap:
#if defined(__unix__) || defined(__APPLE__)
            munmap(ptr, record.size);
#else
            fallback_aligned_release(ptr);
#endif
            break;
        case allocation_backend::windows_virtual_alloc:
#if defined(_WIN32)
            VirtualFree(ptr, 0, MEM_RELEASE);
#else
            fallback_aligned_release(ptr);
#endif
            break;
        }
    }

    [[nodiscard]] std::size_t page_size() const noexcept override {
        static const std::size_t cached = detect_page_size();
        return cached;
    }

private:
    [[nodiscard]] static std::size_t normalize_alignment(std::size_t alignment,
                                                         std::size_t page) {
        const std::size_t normalized =
            std::max({alignment, sizeof(void*), alignof(std::max_align_t)});
        if (!detail::is_power_of_two(normalized)) {
            throw std::invalid_argument("alignment must be a non-zero power of two");
        }
        return std::max(normalized, page == 0 ? fallback_page_size() : page);
    }

    [[nodiscard]] page_allocation reserve_platform(std::size_t size,
                                                   std::size_t alignment,
                                                   std::size_t page) noexcept {
        if (alignment > page) {
            return {};
        }

#if defined(_WIN32)
        void* ptr = VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (ptr == nullptr) {
            return {};
        }
        remember(ptr, allocation_record{allocation_backend::windows_virtual_alloc, size});
        return page_allocation{.ptr = ptr, .size = size, .alignment = page};
#elif defined(__unix__) || defined(__APPLE__)
        void* ptr = mmap(nullptr,
                         size,
                         PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS,
                         -1,
                         0);
        if (ptr == MAP_FAILED) {
            return {};
        }
        remember(ptr, allocation_record{allocation_backend::posix_mmap, size});
        return page_allocation{.ptr = ptr, .size = size, .alignment = page};
#else
        return {};
#endif
    }

    [[nodiscard]] page_allocation reserve_fallback(std::size_t size,
                                                   std::size_t alignment) noexcept {
        try {
            const std::size_t rounded_size = detail::checked_round_up(size, alignment);
            void* ptr = fallback_aligned_allocate(rounded_size, alignment);
            if (ptr == nullptr) {
                return {};
            }
            remember(ptr, allocation_record{allocation_backend::fallback_aligned, rounded_size});
            return page_allocation{.ptr = ptr, .size = rounded_size, .alignment = alignment};
        } catch (...) {
            return {};
        }
    }

    void remember(void* ptr, allocation_record record) {
        std::scoped_lock lock(mutex_);
        allocations_[ptr] = record;
    }

    [[nodiscard]] allocation_record lookup(void* ptr) const {
        std::scoped_lock lock(mutex_);
        const auto iter = allocations_.find(ptr);
        if (iter == allocations_.end()) {
            return {};
        }
        return iter->second;
    }

    [[nodiscard]] allocation_record take_record(void* ptr) {
        std::scoped_lock lock(mutex_);
        const auto iter = allocations_.find(ptr);
        if (iter == allocations_.end()) {
            return {};
        }
        allocation_record record = iter->second;
        allocations_.erase(iter);
        return record;
    }

    mutable std::mutex mutex_;
    std::unordered_map<void*, allocation_record> allocations_;
};

} // namespace

page_provider& default_page_provider() noexcept {
    static platform_page_provider provider;
    return provider;
}

} // namespace ump
