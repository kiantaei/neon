// =============================================================================
// NEON Engine - linear (bump) allocator with chunked growth
// =============================================================================
// The fastest allocator there is: bump a pointer. Upgraded so a single fixed
// arena is no longer a hard wall — when the current chunk fills up the
// allocator chains a fresh chunk (sized from the hardware tuning: small on
// weak machines, large on powerful ones) and keeps going. Requests bigger
// than a whole chunk fall back to the SystemAllocator instead of failing.
// reset() rewinds every chunk at once, which is exactly right for per-frame
// and per-level temporary data.
//
// Note: deallocate() is a no-op for chunk memory (use reset()); fallback
// blocks are remembered and returned to the system allocator on reset().
#pragma once

#include "memory/allocator.h"

#include <cstddef>
#include <memory>
#include <mutex>
#include <vector>

namespace neon {
namespace memory {

class LinearAllocator : public Allocator {
public:
    LinearAllocator(usize capacity, const char* name = "linear");
    ~LinearAllocator() override;

    LinearAllocator(const LinearAllocator&) = delete;
    LinearAllocator& operator=(const LinearAllocator&) = delete;

    void* allocate(usize size, usize align = 16) override;
    void deallocate(void* p, usize size = 0) override; // use reset()
    void reset() override;

    usize used_bytes() const override;
    usize capacity_bytes() const override;
    const char* name() const override { return name_.c_str(); }

    // Diagnostics.
    usize chunk_count() const { return chunks_.size(); }
    usize fallback_blocks() const { return fallbacks_.size(); }

private:
    struct Chunk {
        u8* base = nullptr;
        usize bytes = 0;
        usize offset = 0;
    };

    bool add_chunk(usize bytes);
    void* bump(Chunk& chunk, usize size, usize align);

    std::string name_;
    mutable std::mutex mutex_;
    std::vector<Chunk> chunks_;
    std::vector<void*> fallbacks_;
    std::unique_ptr<SystemAllocator> fallback_;
    usize chunk_bytes_;
    usize used_bytes_ = 0;
    usize capacity_ = 0;
};

} // namespace memory
} // namespace neon
