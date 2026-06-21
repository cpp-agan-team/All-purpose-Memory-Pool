#include "test_utils.hpp"

#include "universal_memory_pool/object_pool.hpp"

#include <cstdint>
#include <stdexcept>

namespace {

struct counted {
    static inline int constructed = 0;
    static inline int destructed = 0;

    int value = 0;

    explicit counted(int input) : value(input) {
        ++constructed;
    }

    ~counted() noexcept {
        ++destructed;
    }
};

struct sometimes_throwing {
    static inline int constructed = 0;
    static inline int destructed = 0;

    explicit sometimes_throwing(bool should_throw) {
        if (should_throw) {
            throw std::runtime_error("constructor failed");
        }
        ++constructed;
    }

    ~sometimes_throwing() noexcept {
        ++destructed;
    }
};

struct alignas(64) overaligned {
    int value = 0;
};

} // namespace

void object_pool_constructs_and_destroys() {
    counted::constructed = 0;
    counted::destructed = 0;

    ump::object_pool<counted> pool;
    counted* item = pool.create(42);
    require(item->value == 42, "constructed object should receive arguments");
    require(counted::constructed == 1, "constructor should run once");

    pool.destroy(item);
    require(counted::destructed == 1, "destructor should run once");
}

void object_pool_reserve_and_reuse() {
    ump::object_pool<counted> pool;
    pool.reserve(3);

    require(pool.stats().capacity_blocks == 3, "reserve should set capacity");
    require(pool.stats().free_blocks == 3, "reserve should populate free list");

    counted* first = pool.create(1);
    counted* second = pool.create(2);
    pool.destroy(second);
    pool.destroy(first);

    require(pool.stats().in_use_blocks == 0, "all objects should be returned");
    require(pool.stats().free_blocks == 3, "free blocks should return to reserved capacity");
}

void object_pool_constructor_failure_rolls_back() {
    sometimes_throwing::constructed = 0;
    sometimes_throwing::destructed = 0;

    ump::object_pool<sometimes_throwing> pool;
    pool.reserve(1);
    const auto before = pool.stats();

    bool threw = false;
    try {
        (void)pool.create(true);
    } catch (const std::runtime_error&) {
        threw = true;
    }

    require(threw, "constructor failure should propagate");
    require(pool.stats().in_use_blocks == before.in_use_blocks,
            "failed construction should not leak an in-use block");
    require(pool.stats().free_blocks == before.free_blocks,
            "failed construction should return memory to free list");
}

void object_pool_overaligned_type() {
    ump::object_pool<overaligned> pool;
    overaligned* item = pool.create();
    const auto address = reinterpret_cast<std::uintptr_t>(item);
    require(address % alignof(overaligned) == 0, "object_pool should honor alignof(T)");
    pool.destroy(item);
}
