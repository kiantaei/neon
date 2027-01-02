// =============================================================================
// NEON Engine - general-purpose free-list arena (coalescing, best fit)
// =============================================================================
// One big arena carved into variable-size blocks. Freed blocks go onto a
// doubly-linked free list keyed by address; allocation is best-fit with
// splitting, and freeing merges with physically adjacent free neighbors, so
// fragmentation stays low even after thousands of mixed-size alloc/free
// cycles — the classic "free buffer" pattern, done right. Ideal for systems
// that allocate irregular sizes (strings, meshes, entity components) and
// cannot use fixed-size pools.
//
// Layout: every block starts with a 16-byte header {payload size, prev block
// size, free flag}. Block sizes are multiples of 16 bytes, so the payload of
// a block always starts 16-byte aligned; stronger alignments are served by
// padding inside the chosen block (the original block start is remembered in
// a hidden prefix so deallocate still finds the header).
//
// When the arena cannot satisfy a request, the allocator grows by a new
// chunk (sized from the hardware tuning) instead of failing; requests
// larger than a whole chunk fall back to the SystemAllocator.
#pragma once

#include "memory/allocator.h"

#include <cstddef>
#include <mutex>
#include <vector>

namespace neon {
namespace memory {

class FreeListAllocator : public Allocator {
public:
    explicit FreeListAllocator(usize initial_capacity = 0, const char* name = "freelist");
    ~FreeListAllocator() override;

    FreeListAllocator(const FreeListAllocator&) = delete;
    FreeListAllocator& operator=(const FreeListAllocator&) = delete;

    void* allocate(usize size, usize align = 16) override;
    void deallocate(void* p, usize size = 0) override;
    void reset() override;

    usize used_bytes() const override;
    usize capacity_bytes() const override;
    const char* name() const override { return name_.c_str(); }

    // Diagnostics.
    usize chunk_count() const { return chunks_.size(); }
    usize free_bytes() const;
    usize largest_free_block() const;

private:
    struct BlockHeader {
        usize payload_size = 0; // usable bytes after this header
        usize prev_payload = 0; // payload size of physically previous block (0 if first)
        bool free = true;
        bool has_prefix = false; // payload was offset for strong alignment
        u8 reserved_[8] = {};    // pad to a full 32 bytes so payloads stay 16-aligned
    };
    static_assert(sizeof(BlockHeader) == 32, "block header must stay 32 bytes");

    struct Chunk {
        u8* base = nullptr;
        usize bytes = 0;
    };

    BlockHeader* header_at(u8* block_start) { return reinterpret_cast<BlockHeader*>(block_start); }
    const BlockHeader* header_at(const u8* block_start) const {
        return reinterpret_cast<const BlockHeader*>(block_start);
    }
    u8* next_block(u8* block_start, const BlockHeader& h) {
        return block_start + sizeof(BlockHeader) + h.payload_size;
    }
    bool add_chunk(usize bytes);
    void* carve(Chunk& chunk, usize size, usize align);
    void insert_free(u8* block_start);
    void unlink_free(u8* block_start);
    void coalesce(u8* block_start);
    const Chunk* chunk_of(const u8* ptr) const;

    std::string name_;
    mutable std::mutex mutex_;
    std::vector<Chunk> chunks_;
    u8* free_head_ = nullptr; // address-ordered free block starts
    usize used_bytes_ = 0;
    usize capacity_ = 0;
    usize chunk_bytes_;
};

} // namespace memory
} // namespace neon
