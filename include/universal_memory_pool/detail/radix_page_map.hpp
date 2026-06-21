#pragma once

#include "universal_memory_pool/detail/metadata_allocator.hpp"
#include "universal_memory_pool/detail/metadata_stl_allocator.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ump::detail {

class radix_page_map {
public:
    // Not thread-safe: callers must serialize register/unregister/lookup with the
    // same external lock when concurrent access is possible.
    static constexpr std::size_t kPageShift = 12;
    static constexpr std::size_t kPageSize = std::size_t{1} << kPageShift;
    static constexpr std::size_t kLeafBits = 12;
    static constexpr std::size_t kLeafSize = std::size_t{1} << kLeafBits;
    static constexpr std::size_t kLeafMask = kLeafSize - 1;

    explicit radix_page_map(metadata_allocator* allocator = nullptr) noexcept
        : metadata_allocator_(allocator),
          roots_(root_map::allocator_type(allocator)) {}

    void register_range(void* begin, std::size_t size, void* value) {
        if (begin == nullptr || value == nullptr || size == 0) {
            return;
        }

        const range normalized = normalize_range(begin, size);
        const std::uintptr_t first_page = page_index(normalized.begin);
        const std::uintptr_t last_page = page_index(normalized.end - 1);
        std::uintptr_t page = first_page;
        try {
            for (; page <= last_page; ++page) {
                auto& bucket = bucket_for_create(page);
                bucket.push_back(entry{normalized.begin, normalized.end, value});
            }
        } catch (...) {
            rollback_registered_pages(first_page, page, normalized, value);
            throw;
        }
    }

    void unregister_range(void* begin, std::size_t size, void* value) noexcept {
        if (begin == nullptr || value == nullptr || size == 0) {
            return;
        }

        const auto normalized = normalize_range_noexcept(begin, size);
        if (!normalized.valid) {
            return;
        }

        const std::uintptr_t first_page = page_index(normalized.begin);
        const std::uintptr_t last_page = page_index(normalized.end - 1);
        for (std::uintptr_t page = first_page; page <= last_page; ++page) {
            auto* bucket = bucket_for(page);
            if (bucket == nullptr) {
                continue;
            }

            for (auto iter = bucket->begin(); iter != bucket->end();) {
                if (iter->begin == normalized.begin && iter->end == normalized.end &&
                    iter->value == value) {
                    iter = bucket->erase(iter);
                } else {
                    ++iter;
                }
            }
            erase_leaf_if_empty(page);
        }
    }

    [[nodiscard]] void* lookup(void* ptr) const noexcept {
        if (ptr == nullptr) {
            return nullptr;
        }

        const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(ptr);
        const auto* bucket = bucket_for(page_index(address));
        if (bucket == nullptr) {
            return nullptr;
        }

        for (auto iter = bucket->rbegin(); iter != bucket->rend(); ++iter) {
            if (iter->begin <= address && address < iter->end) {
                return iter->value;
            }
        }
        return nullptr;
    }

    [[nodiscard]] std::size_t leaf_count() const noexcept {
        return roots_.size();
    }

    [[nodiscard]] bool empty() const noexcept {
        for (const auto& root : roots_) {
            const leaf& node = *root.second;
            for (const auto& bucket : node.buckets) {
                if (!bucket.empty()) {
                    return false;
                }
            }
        }
        return true;
    }

private:
    struct entry {
        std::uintptr_t begin = 0;
        std::uintptr_t end = 0;
        void* value = nullptr;
    };

    using bucket_allocator = metadata_stl_allocator<entry>;
    using bucket_type = std::vector<entry, bucket_allocator>;

    struct leaf {
        explicit leaf(metadata_allocator* allocator = nullptr) {
            if (allocator == nullptr) {
                return;
            }
            for (auto& bucket : buckets) {
                bucket = bucket_type(bucket_allocator(allocator));
            }
        }

        std::array<bucket_type, kLeafSize> buckets;
    };

    struct leaf_deleter {
        metadata_allocator* allocator = nullptr;

        void operator()(leaf* node) const noexcept {
            if (node == nullptr) {
                return;
            }
            if (allocator != nullptr) {
                allocator->destroy(node);
                return;
            }
            delete node;
        }
    };

    using leaf_ptr = std::unique_ptr<leaf, leaf_deleter>;
    using root_map =
        std::unordered_map<std::uintptr_t,
                           leaf_ptr,
                           std::hash<std::uintptr_t>,
                           std::equal_to<std::uintptr_t>,
                           metadata_stl_allocator<std::pair<const std::uintptr_t, leaf_ptr>>>;

    struct range {
        std::uintptr_t begin = 0;
        std::uintptr_t end = 0;
    };

    struct optional_range {
        bool valid = false;
        std::uintptr_t begin = 0;
        std::uintptr_t end = 0;
    };

    [[nodiscard]] static std::uintptr_t page_index(std::uintptr_t address) noexcept {
        return address >> kPageShift;
    }

    [[nodiscard]] static std::uintptr_t root_index(std::uintptr_t page) noexcept {
        return page >> kLeafBits;
    }

    [[nodiscard]] static std::size_t leaf_index(std::uintptr_t page) noexcept {
        return static_cast<std::size_t>(page & kLeafMask);
    }

    [[nodiscard]] static range normalize_range(void* begin, std::size_t size) {
        const std::uintptr_t start = reinterpret_cast<std::uintptr_t>(begin);
        if (size > std::numeric_limits<std::uintptr_t>::max() - start) {
            throw std::bad_alloc();
        }
        return range{.begin = start, .end = start + size};
    }

    [[nodiscard]] static optional_range normalize_range_noexcept(void* begin,
                                                                 std::size_t size) noexcept {
        const std::uintptr_t start = reinterpret_cast<std::uintptr_t>(begin);
        if (size > std::numeric_limits<std::uintptr_t>::max() - start) {
            return {};
        }
        return optional_range{.valid = true, .begin = start, .end = start + size};
    }

    [[nodiscard]] bucket_type& bucket_for_create(std::uintptr_t page) {
        const std::uintptr_t root = root_index(page);
        auto iter = roots_.find(root);
        if (iter == roots_.end()) {
            leaf_ptr leaf_node = create_leaf();
            iter = roots_.emplace(root, std::move(leaf_node)).first;
        }
        return iter->second->buckets[leaf_index(page)];
    }

    [[nodiscard]] leaf_ptr create_leaf() {
        if (metadata_allocator_ != nullptr) {
            return leaf_ptr(metadata_allocator_->create<leaf>(metadata_allocator_),
                            leaf_deleter{metadata_allocator_});
        }
        return leaf_ptr(new leaf(), leaf_deleter{});
    }

    [[nodiscard]] bucket_type* bucket_for(std::uintptr_t page) noexcept {
        const std::uintptr_t root = root_index(page);
        auto iter = roots_.find(root);
        if (iter == roots_.end()) {
            return nullptr;
        }
        return &iter->second->buckets[leaf_index(page)];
    }

    [[nodiscard]] const bucket_type* bucket_for(std::uintptr_t page) const noexcept {
        const std::uintptr_t root = root_index(page);
        auto iter = roots_.find(root);
        if (iter == roots_.end()) {
            return nullptr;
        }
        return &iter->second->buckets[leaf_index(page)];
    }

    [[nodiscard]] static bool leaf_empty(const leaf& node) noexcept {
        for (const auto& bucket : node.buckets) {
            if (!bucket.empty()) {
                return false;
            }
        }
        return true;
    }

    void erase_leaf_if_empty(std::uintptr_t page) noexcept {
        const std::uintptr_t root = root_index(page);
        auto iter = roots_.find(root);
        if (iter != roots_.end() && leaf_empty(*iter->second)) {
            roots_.erase(iter);
        }
    }

    void rollback_registered_pages(std::uintptr_t first_page,
                                   std::uintptr_t one_past_last_page,
                                   const range& normalized,
                                   void* value) noexcept {
        for (std::uintptr_t page = first_page; page < one_past_last_page; ++page) {
            auto* bucket = bucket_for(page);
            if (bucket == nullptr) {
                continue;
            }
            for (auto iter = bucket->end(); iter != bucket->begin();) {
                --iter;
                if (iter->begin == normalized.begin && iter->end == normalized.end &&
                    iter->value == value) {
                    bucket->erase(iter);
                    break;
                }
            }
            erase_leaf_if_empty(page);
        }
    }

    metadata_allocator* metadata_allocator_ = nullptr;
    root_map roots_;
};

} // namespace ump::detail
