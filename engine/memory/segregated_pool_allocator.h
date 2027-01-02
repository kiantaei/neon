// =============================================================================
// NEON Engine - segregated fixed-block pools (one pool per size class)
// =============================================================================
// The fastest general-purpose allocator in the engine for the common case:
// many small objects of varying sizes. Each size class (16 B, 32 B, 64 B, ...
// up to 256 KiB) owns a growing fixed-block pool. Allocation is a single
// free-list pop — O(1), no splitting, no searching, no fragmentation. Pools
// grow in blocks of `pool_growth_blocks` (from the hardware tuning, so weak
// machines grow gently and powerful ones grow in big slabs), and freed blocks
// go straight back onto their class list for instant reuse. Requests that
// need stronger alignment than 16 bytes or a size above the largest class
// fall back to the SystemAllocator.
#pragma once

#include "memory/allocator.h"

#include <cstddef>
#include <memory>
#include <mutex>
#include <vector>

namespace neon {
namespace memory {

class SegregatedPoolAllocator : public Allocator {
public:
    explicit SegregatedPoolAllocator(const char* name = "segregated-pool");
    ~SegregatedPoolAllocator() override;

    // Non-copyable (owns backing slabs and a fallback allocator).
    SegregatedPoolAllocator(const SegregatedPoolAllocator&) = delete;
    SegregatedPoolAllocator& operator=(const SegregatedPoolAllocator&) = delete;

    void* allocate(usize size, usize align = 16) override;
    void deallocate(void* p, usize size = 0) override;
    void reset() override;

    usize used_bytes() const override;
    usize capacity_bytes() const override;
    const char* name() const override { return name_.c_str(); }

    // Diagnostics / tuning knobs.
    usize pool_count() const { return pools_.size(); }
    usize growth_blocks() const { return growth_blocks_; }
    void set_growth_blocks(usize blocks) { growth_blocks_ = blocks == 0 ? 1 : blocks; }

private:
    struct Pool {
        usize block_size = 0;
        void* free_list = nullptr;
        usize capacity_blocks = 0;
        usize used_blocks = 0;
        // Backing buffers (16-byte aligned) with their exact byte sizes.
        std::vector<std::pair<void*, usize>> slabs;
    };

    Pool* pool_for(usize size_class);
    bool grow(Pool& pool);

    std::string name_;
    mutable std::mutex mutex_;
    std::vector<std::unique_ptr<Pool>> pools_; // indexed by size class
    std::unique_ptr<SystemAllocator> fallback_;
    usize growth_blocks_;
    usize used_bytes_ = 0;
};

} // namespace memory
} // namespace neon
