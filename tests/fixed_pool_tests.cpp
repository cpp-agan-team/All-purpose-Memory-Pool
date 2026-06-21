#include "test_utils.hpp"

#include "universal_memory_pool/fixed_pool.hpp"

#include <cstdint>

void fixed_pool_reserve_and_reuse() {
    ump::fixed_pool pool(sizeof(std::uint64_t), alignof(std::uint64_t));
    pool.reserve(4);

    require(pool.stats().capacity_blocks == 4, "reserve should create requested capacity");
    require(pool.stats().free_blocks == 4, "all reserved blocks should start free");

    void* first = pool.allocate();
    void* second = pool.allocate();
    require(pool.stats().in_use_blocks == 2, "two blocks should be in use");
    require(pool.stats().free_blocks == 2, "two blocks should remain free");

    pool.deallocate(second);
    pool.deallocate(first);
    require(pool.stats().in_use_blocks == 0, "deallocate should return all blocks");
    require(pool.stats().free_blocks == 4, "free count should return to capacity");

    void* reused = pool.allocate();
    require(reused == first, "free list should reuse the most recently freed block");
    pool.deallocate(reused);
}

void fixed_pool_alignment() {
    constexpr std::size_t kAlignment = 64;
    ump::fixed_pool pool(7, kAlignment, 2);

    void* ptr = pool.allocate();
    const auto address = reinterpret_cast<std::uintptr_t>(ptr);
    require(address % kAlignment == 0, "allocation should satisfy requested alignment");
    require(pool.stats().slot_size_value % kAlignment == 0,
            "slot size should be a multiple of alignment");
    pool.deallocate(ptr);
}

void fixed_pool_span_snapshot_tracks_chunk_counts() {
    ump::fixed_pool pool(sizeof(std::uint64_t), alignof(std::uint64_t));
    pool.reserve(4);

    auto spans = pool.span_snapshot();
    require(spans.size() == 1, "reserve should create one fixed_pool span");
    require(spans[0].block_count == 4, "span should report reserved block count");
    require(spans[0].free_count == 4, "span should start with all blocks free");
    require(spans[0].checked_out_count == 0, "span should start with no checked-out blocks");

    void* first = pool.allocate();
    void* second = pool.allocate();

    const auto* first_span = pool.span_for(first);
    require(first_span != nullptr, "span_for should find allocated block span");
    require(first_span->base == spans[0].base, "span_for should return owning span");

    spans = pool.span_snapshot();
    require(spans[0].free_count == 2, "span free count should decrease after allocations");
    require(spans[0].checked_out_count == 2,
            "span checked-out count should increase after allocations");

    pool.deallocate(second);
    spans = pool.span_snapshot();
    require(spans[0].free_count == 3, "span free count should increase after deallocate");
    require(spans[0].checked_out_count == 1,
            "span checked-out count should decrease after deallocate");

    pool.deallocate(first);
}

void fixed_pool_rejects_foreign_and_double_free() {
    ump::fixed_pool pool(sizeof(std::uint64_t), alignof(std::uint64_t));
    pool.reserve(4);

    void* block = pool.allocate();
    require(pool.stats().in_use_blocks == 1, "one block in use after allocate");

    // Freeing a pointer the pool does not own must be a no-op and must not
    // corrupt the free list or accounting.
    std::uint64_t stack_value = 0;
    pool.deallocate(&stack_value);
    require(pool.stats().in_use_blocks == 1, "foreign free should not change in-use count");
    require(pool.stats().free_blocks == 3, "foreign free should not inflate free count");

    pool.deallocate(block);
    require(pool.stats().in_use_blocks == 0, "valid free returns the block");
    require(pool.stats().free_blocks == 4, "free count returns to capacity");

    // An immediate double free must not create a self-cycle in the free list.
    pool.deallocate(block);
    require(pool.stats().free_blocks == 4, "double free should not inflate free count");

    void* a = pool.allocate();
    void* b = pool.allocate();
    require(a != b, "free list must never hand out the same slot twice");
    pool.deallocate(a);
    pool.deallocate(b);
}
