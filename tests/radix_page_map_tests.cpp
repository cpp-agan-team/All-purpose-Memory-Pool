#include "test_utils.hpp"

#include "universal_memory_pool/detail/metadata_allocator.hpp"
#include "universal_memory_pool/detail/radix_page_map.hpp"
#include "universal_memory_pool/page_provider.hpp"

#include <array>
#include <cstddef>
#include <memory>
#include <type_traits>

static_assert(std::allocator_traits<
                  ump::detail::metadata_stl_allocator<int>>::propagate_on_container_copy_assignment::value);
static_assert(std::allocator_traits<
                  ump::detail::metadata_stl_allocator<int>>::propagate_on_container_move_assignment::value);
static_assert(std::allocator_traits<
                  ump::detail::metadata_stl_allocator<int>>::propagate_on_container_swap::value);

namespace {

class counting_page_provider final : public ump::page_provider {
public:
    [[nodiscard]] ump::page_allocation reserve(std::size_t size,
                                               std::size_t alignment) noexcept override {
        ++reserve_count;
        ump::page_allocation allocation =
            ump::default_page_provider().reserve(size, alignment);
        reserved_bytes += allocation.size;
        return allocation;
    }

    [[nodiscard]] bool commit(void* ptr, std::size_t size) noexcept override {
        return ump::default_page_provider().commit(ptr, size);
    }

    [[nodiscard]] bool decommit(void* ptr, std::size_t size) noexcept override {
        return ump::default_page_provider().decommit(ptr, size);
    }

    [[nodiscard]] bool reset(void* ptr, std::size_t size) noexcept override {
        return ump::default_page_provider().reset(ptr, size);
    }

    void release(void* ptr, std::size_t size) noexcept override {
        ++release_count;
        released_bytes += size;
        ump::default_page_provider().release(ptr, size);
    }

    [[nodiscard]] std::size_t page_size() const noexcept override {
        return ump::default_page_provider().page_size();
    }

    std::size_t reserve_count = 0;
    std::size_t release_count = 0;
    std::size_t reserved_bytes = 0;
    std::size_t released_bytes = 0;
};

std::byte* offset(std::byte* base, std::size_t bytes) noexcept {
    return base + bytes;
}

} // namespace

void radix_page_map_tracks_multiple_ranges_on_one_page() {
    ump::detail::radix_page_map map;
    alignas(ump::detail::radix_page_map::kPageSize) std::array<
        std::byte,
        ump::detail::radix_page_map::kPageSize>
        storage{};

    void* first = offset(storage.data(), 64);
    void* second = offset(storage.data(), 160);

    map.register_range(first, 32, first);
    map.register_range(second, 48, second);

    require(map.lookup(offset(static_cast<std::byte*>(first), 7)) == first,
            "radix page map should find first range on shared page");
    require(map.lookup(offset(static_cast<std::byte*>(second), 31)) == second,
            "radix page map should find second range on shared page");
    require(map.leaf_count() >= 1, "radix page map should allocate a leaf on registration");

    map.unregister_range(first, 32, first);
    require(map.lookup(first) == nullptr,
            "radix page map unregister should remove only the selected range");
    require(map.lookup(second) == second,
            "radix page map unregister should keep other shared-page ranges");

    map.unregister_range(second, 48, second);
    require(map.empty(), "radix page map should be empty after unregistering all ranges");
    require(map.leaf_count() == 0,
            "radix page map should release empty leaf after unregistering all ranges");
}

void radix_page_map_tracks_cross_page_range() {
    ump::detail::radix_page_map map;
    alignas(ump::detail::radix_page_map::kPageSize) std::array<
        std::byte,
        ump::detail::radix_page_map::kPageSize * 2>
        storage{};

    void* value = offset(storage.data(), ump::detail::radix_page_map::kPageSize - 16);
    map.register_range(value, 64, value);

    require(map.lookup(value) == value,
            "radix page map should find start of cross-page range");
    require(map.lookup(offset(static_cast<std::byte*>(value), 20)) == value,
            "radix page map should find second page of cross-page range");
    require(map.lookup(offset(static_cast<std::byte*>(value), 63)) == value,
            "radix page map should find end of cross-page range");

    map.unregister_range(value, 64, value);
    require(map.lookup(value) == nullptr,
            "radix page map should remove cross-page range start");
    require(map.lookup(offset(static_cast<std::byte*>(value), 20)) == nullptr,
            "radix page map should remove cross-page range second page");
    require(map.empty(), "radix page map should be empty after cross-page unregister");
    require(map.leaf_count() == 0,
            "radix page map should release empty leaves after cross-page unregister");
}

void radix_page_map_uses_metadata_allocator_for_leaves() {
    counting_page_provider provider;
    {
        ump::detail::metadata_allocator allocator(provider, 1024);
        {
            ump::detail::radix_page_map map(&allocator);
            alignas(ump::detail::radix_page_map::kPageSize) std::array<
                std::byte,
                ump::detail::radix_page_map::kPageSize>
                storage{};

            void* value = offset(storage.data(), 128);
            map.register_range(value, 32, value);

            require(map.lookup(value) == value,
                    "metadata-backed radix page map should find registered range");
            require(map.leaf_count() == 1,
                    "metadata-backed radix page map should allocate one leaf");
            require(allocator.allocated_bytes() > 0,
                    "metadata-backed radix page map should consume metadata bytes");
            require(provider.reserve_count >= 1,
                    "metadata-backed radix page map should reserve metadata storage");
        }

        require(allocator.allocated_bytes() == 0,
                "radix page map should destroy metadata-backed leaves on destruction");
        require(provider.release_count == 0,
                "metadata allocator should retain chunks until allocator destruction");
    }

    require(provider.release_count == provider.reserve_count,
            "metadata allocator should release radix leaf chunks on destruction");
    require(provider.released_bytes == provider.reserved_bytes,
            "metadata allocator should release the same radix leaf bytes it reserved");
}

void radix_page_map_uses_metadata_allocator_for_bucket_entries() {
    counting_page_provider provider;
    {
        ump::detail::metadata_allocator allocator(provider, 1024);
        {
            ump::detail::radix_page_map map(&allocator);
            alignas(ump::detail::radix_page_map::kPageSize) std::array<
                std::byte,
                ump::detail::radix_page_map::kPageSize>
                storage{};

            auto* base = offset(storage.data(), 128);
            map.register_range(base, 1, base);
            const std::size_t bytes_after_first_entry = allocator.allocated_bytes();
            bool bucket_entry_storage_grew = false;

            for (std::size_t index = 1; index < 64; ++index) {
                void* value = offset(base, index);
                map.register_range(value, 1, value);
                require(map.lookup(value) == value,
                        "metadata-backed radix bucket should find each inserted entry");
                if (allocator.allocated_bytes() > bytes_after_first_entry) {
                    bucket_entry_storage_grew = true;
                }
            }

            require(bucket_entry_storage_grew,
                    "radix bucket entry growth should be accounted by metadata allocator");
        }

        require(allocator.allocated_bytes() == 0,
                "radix bucket entry storage should release when map is destroyed");
        require(provider.release_count == 0,
                "metadata allocator should retain bucket chunks until allocator destruction");
    }

    require(provider.release_count == provider.reserve_count,
            "metadata allocator should release radix bucket chunks on destruction");
    require(provider.released_bytes == provider.reserved_bytes,
            "metadata allocator should release the same radix bucket bytes it reserved");
}
