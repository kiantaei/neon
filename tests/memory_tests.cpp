#include "catch_amalgamated.hpp"

#include "memory/allocator.h"
#include "memory/linear_allocator.h"
#include "memory/pool_allocator.h"
#include "memory/stack_allocator.h"
#include "memory/segregated_pool_allocator.h"
#include "memory/free_list_allocator.h"

#include <thread>
#include <vector>

TEST_CASE("system allocator honors alignment and balances accounting", "[memory]") {
    neon::memory::SystemAllocator allocator;
    const auto before = neon::memory::global_memory_stats().snapshot();

    void* pointer = allocator.allocate(13, 32);
    REQUIRE(pointer != nullptr);
    REQUIRE(reinterpret_cast<neon::usize>(pointer) % 32 == 0);
    REQUIRE(allocator.used_bytes() >= 13);
    REQUIRE(allocator.allocate(8, 3) == nullptr);

    allocator.deallocate(pointer);
    REQUIRE(allocator.used_bytes() == 0);
    const auto after = neon::memory::global_memory_stats().snapshot();
    REQUIRE(after.current_bytes == before.current_bytes);
    REQUIRE(after.live_allocations == before.live_allocations);

    void* zero = allocator.allocate(0);
    REQUIRE(zero != nullptr);
    allocator.deallocate(zero);
}

TEST_CASE("pool allocator rejects invalid requests and double frees", "[memory]") {
    neon::memory::PoolAllocator pool(24, 2);
    REQUIRE(pool.block_size() >= 24);

    void* first = pool.allocate(24);
    void* second = pool.allocate(1);
    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);
    REQUIRE(pool.allocate(1) == nullptr);
    REQUIRE(pool.allocate(25) == nullptr);
    REQUIRE(pool.allocate(1, 32) == nullptr);
    REQUIRE(pool.used_blocks() == 2);

    pool.deallocate(first);
    pool.deallocate(first); // ignored: block is already free
    REQUIRE(pool.used_blocks() == 1);
    void* replacement = pool.allocate(24);
    REQUIRE(replacement == first);
    REQUIRE(pool.used_blocks() == 2);

    pool.reset();
    REQUIRE(pool.used_blocks() == 0);
    REQUIRE(pool.free_blocks() == 2);
    REQUIRE(pool.allocate(24) != nullptr);
}

TEST_CASE("arena allocators honor markers, alignment, and capacity", "[memory]") {
    neon::memory::StackAllocator stack(128);
    const neon::usize marker = stack.mark();
    void* stacked = stack.allocate(13, 32);
    REQUIRE(stacked != nullptr);
    REQUIRE(reinterpret_cast<neon::usize>(stacked) % 32 == 0);
    REQUIRE(stack.used_bytes() > marker);
    REQUIRE(stack.allocate(1000) == nullptr);
    stack.pop(marker);
    REQUIRE(stack.used_bytes() == marker);

    neon::memory::LinearAllocator linear(64);
    void* linear_pointer = linear.allocate(7, 16);
    REQUIRE(linear_pointer != nullptr);
    REQUIRE(linear.used_bytes() >= 7);
    linear.reset();
    REQUIRE(linear.used_bytes() == 0);
    // Upgraded behavior: the linear allocator now grows a fresh chunk
    // instead of failing when the first arena fills (see docs/MEMORY.md).
    // A request far larger than the tuned chunk still succeeds via the
    // system fallback rather than returning nullptr.
    REQUIRE(linear.allocate(65) != nullptr);
    REQUIRE(linear.allocate(1024 * 1024) != nullptr);
}

TEST_CASE("size classes round up to powers of two and bound the cache", "[memory]") {
    using namespace neon::memory;
    REQUIRE(size_class_for(1, 16) == 16);
    REQUIRE(size_class_for(16, 16) == 16);
    REQUIRE(size_class_for(17, 16) == 32);
    REQUIRE(size_class_for(100, 16) == 128);
    REQUIRE(size_class_for(8, 64) == 64);
    REQUIRE(is_cached_size_class(16));
    REQUIRE(is_cached_size_class(256 * 1024));
    REQUIRE(!is_cached_size_class(512 * 1024));
    REQUIRE(!is_cached_size_class(24));
    REQUIRE(size_class_count() == 15);
}

TEST_CASE("system allocator recycles freed blocks and evicts over budget", "[memory]") {
    using namespace neon::memory;
    SystemAllocator allocator("cache-test", 64); // tiny 64-byte cache budget
    const auto before = global_memory_stats().snapshot();

    void* first = allocator.allocate(48);
    REQUIRE(first != nullptr);
    allocator.deallocate(first);
    REQUIRE(allocator.cached_blocks() == 1);
    REQUIRE(allocator.cached_bytes() == 64);

    void* second = allocator.allocate(48); // same size class: cache hit
    REQUIRE(second == first);
    REQUIRE(allocator.cache_hits() >= 1);
    allocator.deallocate(second);

    // A block of a different class cannot fit the remaining budget: evicted.
    void* big = allocator.allocate(128);
    REQUIRE(big != nullptr);
    allocator.deallocate(big); // 128 > budget left (0 after the 64 block) -> OS
    const auto after = global_memory_stats().snapshot();
    REQUIRE(after.cache_evictions > before.cache_evictions);
    REQUIRE(after.cache_hits > before.cache_hits);
    REQUIRE(after.current_bytes == before.current_bytes);
    REQUIRE(after.live_allocations == before.live_allocations);
}

TEST_CASE("system allocator bypasses the cache for strong alignment", "[memory]") {
    using namespace neon::memory;
    SystemAllocator allocator("align-test");
    void* p = allocator.allocate(32, 64);
    REQUIRE(p != nullptr);
    REQUIRE(reinterpret_cast<neon::usize>(p) % 64 == 0);
    allocator.deallocate(p);
    REQUIRE(allocator.cached_blocks() == 0); // returned straight to the OS
}

TEST_CASE("segregated pool serves every size class with O(1) recycling", "[memory]") {
    using namespace neon::memory;
    SegregatedPoolAllocator pool;
    pool.set_growth_blocks(4);

    void* small = pool.allocate(8);
    void* medium = pool.allocate(300);
    void* large = pool.allocate(60000);
    REQUIRE(small != nullptr);
    REQUIRE(medium != nullptr);
    REQUIRE(large != nullptr);
    REQUIRE(pool.allocate(8, 3) == nullptr); // invalid alignment rejected

    void* again = pool.allocate(8);
    REQUIRE(again != nullptr);
    pool.deallocate(small, 8);
    void* recycled = pool.allocate(8);
    REQUIRE(recycled == small); // LIFO reuse of the freed block

    // Oversized / strongly aligned requests fall back to the system allocator.
    void* aligned = pool.allocate(24, 64);
    REQUIRE(aligned != nullptr);
    REQUIRE(reinterpret_cast<neon::usize>(aligned) % 64 == 0);
    pool.deallocate(aligned, 24);

    pool.deallocate(again);
    pool.deallocate(recycled, 8);
    pool.deallocate(medium, 300);
    pool.deallocate(large, 60000);
    REQUIRE(pool.used_bytes() == 0);

    pool.reset();
    REQUIRE(pool.allocate(16) != nullptr);
}

TEST_CASE("free list allocator splits, coalesces, and grows", "[memory]") {
    using namespace neon::memory;
    FreeListAllocator arena(4096);
    REQUIRE(arena.capacity_bytes() >= 4096);

    void* a = arena.allocate(100);
    void* b = arena.allocate(200);
    void* c = arena.allocate(300);
    REQUIRE(a != nullptr);
    REQUIRE(b != nullptr);
    REQUIRE(c != nullptr);
    REQUIRE(reinterpret_cast<neon::usize>(a) % 16 == 0);

    arena.deallocate(b); // hole in the middle
    void* d = arena.allocate(150); // best-fit reuses the hole (with split)
    REQUIRE(d == b);

    arena.deallocate(a);
    arena.deallocate(d);
    arena.deallocate(c);
    // Everything freed + coalesced: one big block again.
    REQUIRE(arena.used_bytes() == 0);
    REQUIRE(arena.largest_free_block() >= 4096 - 64);

    // Growth beyond the initial arena instead of failure.
    void* big = arena.allocate(200000);
    REQUIRE(big != nullptr);
    REQUIRE(arena.chunk_count() >= 2);
    arena.deallocate(big);

    // Strong alignment is honored via the prefix split.
    void* aligned = arena.allocate(48, 64);
    REQUIRE(aligned != nullptr);
    REQUIRE(reinterpret_cast<neon::usize>(aligned) % 64 == 0);
    arena.deallocate(aligned);
    REQUIRE(arena.used_bytes() == 0);

    arena.reset();
    REQUIRE(arena.allocate(64) != nullptr);
}

TEST_CASE("linear allocator grows in chunks and falls back for oversized", "[memory]") {
    using namespace neon::memory;
    LinearAllocator linear(64);
    REQUIRE(linear.chunk_count() == 1);

    void* first = linear.allocate(48);
    REQUIRE(first != nullptr);
    // The old behavior change: a second small allocation grows a new chunk
    // instead of failing (the legacy fixed-arena test expectation was
    // updated deliberately — see docs/MEMORY.md).
    void* second = linear.allocate(48);
    REQUIRE(second != nullptr);
    REQUIRE(linear.chunk_count() >= 2);

    // Oversized vs the tuned chunk: served by the system fallback.
    void* huge = linear.allocate(1024 * 1024);
    REQUIRE(huge != nullptr);
    REQUIRE(linear.fallback_blocks() >= 1);

    linear.reset();
    REQUIRE(linear.used_bytes() == 0);
    REQUIRE(linear.fallback_blocks() == 0);
    REQUIRE(linear.allocate(16) != nullptr);
}

TEST_CASE("hardware tuning override drives cache budgets", "[memory]") {
    using namespace neon::memory;
    MemoryTuning low;
    low.profile = MemoryProfile::LowRam;
    low.system_cache_max_bytes = 1024;
    low.pool_growth_blocks = 8;
    low.linear_chunk_bytes = 4096;
    low.freelists_per_class_cap = 2;
    set_memory_tuning_override(low);
    REQUIRE(memory_tuning().system_cache_max_bytes == 1024);
    REQUIRE(memory_tuning().pool_growth_blocks == 8);

    SystemAllocator allocator; // picks up the overridden budget
    REQUIRE(allocator.cache_max_bytes() == 1024);

    clear_memory_tuning_override();
    REQUIRE(memory_tuning().system_cache_max_bytes != 1024);
}

TEST_CASE("concurrent system allocations stay balanced", "[memory]") {
    using namespace neon::memory;
    SystemAllocator allocator("threads");
    const auto before = global_memory_stats().snapshot();
    constexpr int kThreads = 4;
    constexpr int kPerThread = 250;
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&allocator]() {
            for (int i = 0; i < kPerThread; ++i) {
                void* p = allocator.allocate(64);
                if (p) allocator.deallocate(p);
            }
        });
    }
    for (auto& thread : threads) thread.join();
    const auto after = global_memory_stats().snapshot();
    REQUIRE(after.current_bytes == before.current_bytes);
    REQUIRE(after.live_allocations == before.live_allocations);
    REQUIRE(allocator.used_bytes() == 0);
}
