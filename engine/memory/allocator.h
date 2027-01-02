// =============================================================================
// NEON Engine - allocator interfaces, fast global accounting, hardware tuning
// =============================================================================
// Memory upgrade (works great on bad systems AND powerful ones):
//
//  * MemoryStats uses lock-free atomic counters. Recording an allocation is a
//    handful of relaxed atomic adds — no mutex, no contention, safe to call
//    from every allocator on every thread, even in hot game loops.
//  * SystemAllocator caches freed blocks in per-size-class free lists (like
//    the classic slab caches): freed memory is recycled instantly instead of
//    going back to the OS, which kills malloc/free churn, fragmentation, and
//    the page-fault hitches weak laptops suffer from. Cache size adapts to
//    the machine: small on low-RAM systems, large on powerful ones.
//  * SegregatedPoolAllocator keeps one fixed-block pool per size class, so
//    any small/medium request is an O(1) free-list pop with zero splitting.
//  * FreeListAllocator is a general-purpose arena with coalescing free lists
//    (best fit, splitting, neighbor merge) for variable-size allocations.
//  * LinearAllocator grows in chunks and never fails a small allocation just
//    because one fixed arena filled up; oversized requests fall back to the
//    system allocator.
//  * detect_memory_profile() reads total RAM + logical cores once and picks
//    conservative defaults for bad systems (8 GB laptops, iGPUs) or generous
//    defaults for powerful machines. Everything stays fully tunable.
//
// All allocators implement the same Allocator interface. Alignment is honored
// when the allocator can satisfy the request; failure returns nullptr.
// =============================================================================
#pragma once

#include "core/types.h"

#include <atomic>
#include <cstddef>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace neon {
namespace memory {

class Allocator {
public:
    virtual ~Allocator() = default;
    virtual void* allocate(usize size, usize align = 16) = 0;
    // size is optional for arena/pool allocators. SystemAllocator uses its
    // internal allocation record when size is zero.
    virtual void deallocate(void* p, usize size = 0) = 0;
    virtual void reset() = 0;
    virtual usize used_bytes() const = 0;
    virtual usize capacity_bytes() const = 0;
    virtual const char* name() const = 0;
};

struct MemoryStatsSnapshot {
    u64 total_allocated = 0;
    u64 total_deallocated = 0;
    i64 current_bytes = 0;
    i64 peak_bytes = 0;
    u64 allocation_count = 0;
    u64 live_allocations = 0;
    // Upgrade counters: how much work the recycling layer absorbed.
    u64 cache_hits = 0;    // allocations served from a free list
    u64 cache_misses = 0;  // allocations that had to hit the OS
    u64 cache_evictions = 0; // freed blocks returned to the OS over budget
    u64 fallback_allocations = 0; // oversized/aligned requests sent to system
};

// Lock-free counters used by telemetry. Allocators report backing-store
// allocations here; individual arena allocations are reported by used_bytes().
struct MemoryStats {
    std::atomic<u64> total_allocated{0};
    std::atomic<u64> total_deallocated{0};
    std::atomic<i64> current_bytes{0};
    std::atomic<i64> peak_bytes{0};
    std::atomic<u64> allocation_count{0};
    std::atomic<u64> live_allocations{0};
    std::atomic<u64> cache_hits{0};
    std::atomic<u64> cache_misses{0};
    std::atomic<u64> cache_evictions{0};
    std::atomic<u64> fallback_allocations{0};

    void record_alloc(usize bytes) {
        total_allocated.fetch_add(bytes, std::memory_order_relaxed);
        const i64 now = current_bytes.fetch_add(static_cast<i64>(bytes), std::memory_order_relaxed) +
                        static_cast<i64>(bytes);
        i64 peak = peak_bytes.load(std::memory_order_relaxed);
        while (now > peak && !peak_bytes.compare_exchange_weak(peak, now, std::memory_order_relaxed)) {
        }
        allocation_count.fetch_add(1, std::memory_order_relaxed);
        live_allocations.fetch_add(1, std::memory_order_relaxed);
    }
    void record_free(usize bytes) {
        total_deallocated.fetch_add(bytes, std::memory_order_relaxed);
        const i64 now = current_bytes.fetch_sub(static_cast<i64>(bytes), std::memory_order_relaxed) -
                        static_cast<i64>(bytes);
        if (now < 0) current_bytes.store(0, std::memory_order_relaxed);
        decrement_at_least(live_allocations, 1);
    }
    void record_cache_hit() { cache_hits.fetch_add(1, std::memory_order_relaxed); }
    void record_cache_miss() { cache_misses.fetch_add(1, std::memory_order_relaxed); }
    void record_eviction() { cache_evictions.fetch_add(1, std::memory_order_relaxed); }
    void record_fallback() { fallback_allocations.fetch_add(1, std::memory_order_relaxed); }
    MemoryStatsSnapshot snapshot() const {
        MemoryStatsSnapshot s;
        s.total_allocated = total_allocated.load(std::memory_order_relaxed);
        s.total_deallocated = total_deallocated.load(std::memory_order_relaxed);
        s.current_bytes = current_bytes.load(std::memory_order_relaxed);
        s.peak_bytes = peak_bytes.load(std::memory_order_relaxed);
        s.allocation_count = allocation_count.load(std::memory_order_relaxed);
        s.live_allocations = live_allocations.load(std::memory_order_relaxed);
        s.cache_hits = cache_hits.load(std::memory_order_relaxed);
        s.cache_misses = cache_misses.load(std::memory_order_relaxed);
        s.cache_evictions = cache_evictions.load(std::memory_order_relaxed);
        s.fallback_allocations = fallback_allocations.load(std::memory_order_relaxed);
        return s;
    }

private:
    static void decrement_at_least(std::atomic<u64>& counter, u64 amount) {
        u64 cur = counter.load(std::memory_order_relaxed);
        while (cur >= amount && !counter.compare_exchange_weak(cur, cur - amount, std::memory_order_relaxed)) {
        }
    }
};

MemoryStats& global_memory_stats();

// ------------------------------------------------------------- hardware tuning
// What kind of machine are we on? Drives cache sizes and pool growth so the
// engine is frugal on bad systems and generous on powerful ones.
enum class MemoryProfile { LowRam, Balanced, HighPerformance };

struct MemoryTuning {
    MemoryProfile profile = MemoryProfile::Balanced;
    u64 total_ram_bytes = 0;
    u32 logical_cores = 0;
    usize system_cache_max_bytes = 4 * 1024 * 1024; // freed-block cache budget
    usize pool_growth_blocks = 256;                 // blocks added per pool growth
    usize linear_chunk_bytes = 64 * 1024;           // arena chunk size
    usize freelists_per_class_cap = 64;             // cached blocks per size class
};

// Detects RAM + cores once (cached). Never throws.
const MemoryTuning& memory_tuning();
// Test/override hook: pin an explicit profile (e.g. from settings or tests).
void set_memory_tuning_override(const MemoryTuning& tuning);
void clear_memory_tuning_override();

// Size-class helpers shared by the caching allocators. Classes are powers of
// two from 16 bytes up to 256 KiB; anything larger goes straight to the OS.
usize size_class_for(usize size, usize align);
bool is_cached_size_class(usize size_class);
usize size_class_count();

// System allocator with a recycling free-block cache. Freed blocks are kept
// in per-size-class lists and reused instantly; only blocks beyond the cache
// budget (tuned to total RAM) return to the OS. Strongly aligned or oversized
// requests bypass the cache and use the OS directly.
class SystemAllocator : public Allocator {
public:
    explicit SystemAllocator(const char* n = "system");
    SystemAllocator(const char* n, usize cache_max_bytes);
    ~SystemAllocator() override;

    void* allocate(usize size, usize align = 16) override;
    void deallocate(void* p, usize size = 0) override;
    void reset() override;
    usize used_bytes() const override;
    usize capacity_bytes() const override;
    const char* name() const override { return name_.c_str(); }

    usize cache_max_bytes() const { return cache_max_bytes_; }
    usize cached_bytes() const;
    usize cached_blocks() const;
    u64 cache_hits() const { return hits_.load(std::memory_order_relaxed); }
    u64 cache_misses() const { return misses_.load(std::memory_order_relaxed); }

private:
    void* os_allocate(usize size, usize align);
    void os_deallocate(void* p);
    std::string name_;
    mutable std::mutex mutex_;
    std::unordered_map<void*, usize> allocations_; // live blocks -> requested size
    std::vector<void*> free_lists_[64];            // per size class (indexed)
    usize used_ = 0;
    usize cache_max_bytes_ = 0;
    usize cached_bytes_ = 0;
    std::atomic<u64> hits_{0};
    std::atomic<u64> misses_{0};
};

} // namespace memory
} // namespace neon
