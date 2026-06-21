#include "test_utils.hpp"

#include "universal_memory_pool/arena.hpp"

#include <limits>
#include <new>
#include <stdexcept>

namespace {

struct counted_arena_object {
    static inline int constructed = 0;
    static inline int destructed = 0;

    int value = 0;

    explicit counted_arena_object(int input) : value(input) {
        ++constructed;
    }

    ~counted_arena_object() noexcept {
        ++destructed;
    }
};

struct throwing_arena_object {
    explicit throwing_arena_object(bool should_throw) {
        if (should_throw) {
            throw std::runtime_error("arena construction failed");
        }
    }
};

} // namespace

void arena_trivial_types_skip_destructor_records() {
    ump::arena arena;
    int* value = arena.make<int>(42);
    require(*value == 42, "arena should construct trivial object");
    require(arena.destructor_record_count() == 0,
            "trivially destructible objects should not register destructors");
}

void arena_reset_destroys_non_trivial_objects_once() {
    counted_arena_object::constructed = 0;
    counted_arena_object::destructed = 0;

    ump::arena arena;
    counted_arena_object* object = arena.make<counted_arena_object>(7);
    require(object->value == 7, "arena should pass constructor arguments");
    require(arena.destructor_record_count() == 1, "non-trivial object should register destructor");

    arena.reset();
    require(counted_arena_object::constructed == 1, "constructor should run once");
    require(counted_arena_object::destructed == 1, "reset should destroy object once");
    require(arena.destructor_record_count() == 0, "reset should clear destructor records");
}

void arena_mark_rewind_reuses_space_and_destroys_rewound_objects() {
    counted_arena_object::constructed = 0;
    counted_arena_object::destructed = 0;

    ump::arena arena(1024);
    void* before = arena.allocate(32);
    auto marker = arena.mark();
    counted_arena_object* object = arena.make<counted_arena_object>(9);
    (void)object;
    arena.rewind(marker);
    void* after = arena.allocate(32);

    require(counted_arena_object::destructed == 1, "rewind should destroy objects after marker");
    require(after == object, "rewind should make rewound storage reusable");
    require(before != nullptr, "pre-marker allocation should remain valid");
}

void arena_constructor_failure_rolls_back() {
    ump::arena arena(1024);
    auto marker = arena.mark();
    void* before = arena.allocate(32);
    arena.rewind(marker);

    bool threw = false;
    try {
        (void)arena.make<throwing_arena_object>(true);
    } catch (const std::runtime_error&) {
        threw = true;
    }

    void* after = arena.allocate(32);
    require(threw, "constructor exception should propagate");
    require(after == before, "failed construction should roll arena pointer back");
}

void linear_arena_mark_rewind_reuses_space() {
    ump::linear_arena arena(1024);
    void* first = arena.allocate(16);
    auto marker = arena.mark();
    void* second = arena.allocate(16);
    arena.rewind(marker);
    void* third = arena.allocate(16);

    require(first != nullptr, "first allocation should succeed");
    require(second == third, "linear_arena rewind should reuse storage");
}

void linear_arena_rejects_overflowing_size() {
    ump::linear_arena arena(1024);
    // A size near SIZE_MAX must be rejected (bad_alloc) rather than wrapping the
    // bump-pointer bounds check and returning a pointer into a too-small block.
    bool threw = false;
    try {
        (void)arena.allocate(std::numeric_limits<std::size_t>::max() - 32, 64);
    } catch (const std::bad_alloc&) {
        threw = true;
    }
    require(threw, "huge size should throw bad_alloc, not overflow the bounds check");

    // The arena must remain usable after the rejected request.
    void* ptr = arena.allocate(16);
    require(ptr != nullptr, "arena should remain usable after a rejected allocation");
}

