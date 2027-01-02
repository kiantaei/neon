#include "memory/free_list_allocator.h"
#include "memory/aligned.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <new>

namespace neon {
namespace memory {
namespace {

constexpr usize kHeaderBytes = 32;
constexpr usize kMinBlockPayload = 16;

bool is_power_of_two(usize value) {
    return value != 0 && (value & (value - 1)) == 0;
}

usize round_up_16(usize value) {
    return (value + 15) & ~usize{15};
}

// Free-list links live in the first 16 bytes of a free block's payload.
void*& link_next(u8* payload) { return *reinterpret_cast<void**>(payload); }
void*& link_prev(u8* payload) { return *reinterpret_cast<void**>(payload + sizeof(void*)); }

// Alignment padding needed so a payload starting at `addr` is `align`-aligned.
// When padding is needed at all, it is at least one header so the user block
// can carry its own header right before the user pointer.
// Pad so that (addr + pad) is `align`-aligned AND the pad region can hold
// the user block's own 32-byte header (it lives just before the pointer).
usize alignment_pad(usize addr, usize align) {
    usize pad = (align - (addr % align)) % align;
    while (pad < kHeaderBytes) pad += align;
    return pad;
}

} // namespace

FreeListAllocator::FreeListAllocator(usize initial_capacity, const char* name)
    : name_(name ? name : "freelist"),
      chunk_bytes_(memory_tuning().linear_chunk_bytes) {
    const usize initial = initial_capacity != 0 ? initial_capacity : chunk_bytes_;
    add_chunk(round_up_16(initial) + kHeaderBytes); // failure deferred to allocate()
}

FreeListAllocator::~FreeListAllocator() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const Chunk& chunk : chunks_) {
        global_memory_stats().record_free(chunk.bytes);
        aligned_deallocate(chunk.base);
    }
    chunks_.clear();
}

bool FreeListAllocator::add_chunk(usize bytes) {
    bytes = round_up_16(bytes);
    if (bytes < kHeaderBytes + kMinBlockPayload) bytes = kHeaderBytes + kMinBlockPayload;
    u8* base = static_cast<u8*>(aligned_allocate(16, bytes));
    if (!base) return false;
    global_memory_stats().record_alloc(bytes);
    chunks_.push_back(Chunk{base, bytes});
    capacity_ += bytes;
    BlockHeader* h = header_at(base);
    h->payload_size = bytes - kHeaderBytes;
    h->prev_payload = 0;
    h->free = true;
    h->has_prefix = false;
    link_next(base + kHeaderBytes) = nullptr;
    link_prev(base + kHeaderBytes) = nullptr;
    insert_free(base);
    return true;
}

void FreeListAllocator::insert_free(u8* block_start) {
    u8* payload = block_start + kHeaderBytes;
    u8* prev = nullptr;
    u8* cur = free_head_;
    while (cur && cur < block_start) {
        prev = cur;
        cur = static_cast<u8*>(link_next(cur + kHeaderBytes));
    }
    link_next(payload) = cur;
    link_prev(payload) = prev;
    if (cur) link_prev(cur + kHeaderBytes) = block_start;
    if (prev) link_next(prev + kHeaderBytes) = block_start;
    else free_head_ = block_start;
}

void FreeListAllocator::unlink_free(u8* block_start) {
    u8* payload = block_start + kHeaderBytes;
    u8* next = static_cast<u8*>(link_next(payload));
    u8* prev = static_cast<u8*>(link_prev(payload));
    if (next) link_prev(next + kHeaderBytes) = prev;
    if (prev) link_next(prev + kHeaderBytes) = next;
    else free_head_ = next;
    link_next(payload) = nullptr;
    link_prev(payload) = nullptr;
}

const FreeListAllocator::Chunk* FreeListAllocator::chunk_of(const u8* ptr) const {
    for (const Chunk& chunk : chunks_) {
        if (ptr >= chunk.base && ptr < chunk.base + chunk.bytes) return &chunk;
    }
    return nullptr;
}

void* FreeListAllocator::carve(Chunk& /*hint*/, usize size, usize align) {
    const usize need = round_up_16(size == 0 ? 1 : size);
    // Best fit over the address-ordered free list.
    u8* best = nullptr;
    usize best_usable = std::numeric_limits<usize>::max();
    usize best_pad = 0;
    for (u8* cur = free_head_; cur;) {
        BlockHeader* h = header_at(cur);
        const usize pad = align > 16
                              ? alignment_pad(reinterpret_cast<usize>(cur + kHeaderBytes), align)
                              : 0;
        const usize usable = h->payload_size >= pad ? h->payload_size - pad : 0;
        if (usable >= need && usable < best_usable) {
            best = cur;
            best_usable = usable;
            best_pad = pad;
            if (usable == need) break; // perfect fit
        }
        cur = static_cast<u8*>(link_next(cur + kHeaderBytes));
    }
    if (!best) return nullptr;

    BlockHeader* h = header_at(best);
    const Chunk* chunk = chunk_of(best);
    if (!chunk) return nullptr;

    if (align > 16) {
        // Prefix split: original header keeps the prefix segment, a second
        // header sits right before the aligned user pointer and remembers
        // the prefix span so deallocate() can find the real block start.
        u8* user = best + kHeaderBytes + best_pad;
        u8* user_header_at = user - kHeaderBytes;
        BlockHeader* uh = header_at(user_header_at);
        // User payload runs to the end of the original block: P - pad bytes.
        // (The user header itself lives inside the pad region.)
        uh->payload_size = h->payload_size - best_pad;
        uh->free = false;
        uh->has_prefix = true;
        // Bytes between the original header and the user header; lets
        // deallocate() walk back to the real block start.
        const usize prefix_payload = static_cast<usize>(user_header_at - (best + kHeaderBytes));
        uh->prev_payload = prefix_payload;
        h->payload_size = prefix_payload;
        h->free = false;
        h->has_prefix = false;
        unlink_free(best);
        used_bytes_ += (h->payload_size + kHeaderBytes) + (uh->payload_size + kHeaderBytes);
        return user;
    }

    // Plain split: remainder becomes a new free block when it can hold a header.
    const usize remainder = h->payload_size - need;
    unlink_free(best);
    // Whatever block follows now points back at this one.
    {
        u8* after = best + kHeaderBytes + h->payload_size;
        if (after < chunk->base + chunk->bytes) header_at(after)->prev_payload = h->payload_size;
    }
    if (remainder >= kHeaderBytes + kMinBlockPayload) {
        u8* rest = best + kHeaderBytes + need;
        BlockHeader* rh = header_at(rest);
        rh->payload_size = remainder - kHeaderBytes;
        rh->prev_payload = need;
        rh->free = true;
        rh->has_prefix = false;
        link_next(rest + kHeaderBytes) = nullptr;
        link_prev(rest + kHeaderBytes) = nullptr;
        h->payload_size = need;
        u8* after = next_block(rest, *rh);
        if (after < chunk->base + chunk->bytes) header_at(after)->prev_payload = rh->payload_size;
        insert_free(rest);
    }
    h->free = false;
    h->has_prefix = false;
    used_bytes_ += h->payload_size + kHeaderBytes;
    return best + kHeaderBytes;
}

void* FreeListAllocator::allocate(usize size, usize align) {
    if (!is_power_of_two(align)) return nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (Chunk& chunk : chunks_) {
            if (void* p = carve(chunk, size, align)) return p;
        }
        // Grow: a fresh chunk sized to the request or the tuned chunk size,
        // whichever is larger (oversized requests get a dedicated chunk).
        const usize need = round_up_16(size == 0 ? 1 : size);
        const usize want = std::max(chunk_bytes_, need + kHeaderBytes + (align > 16 ? align + kHeaderBytes : 0));
        if (add_chunk(want)) {
            Chunk& fresh = chunks_.back();
            if (void* p = carve(fresh, size, align)) return p;
        }
    }
    global_memory_stats().record_fallback();
    return nullptr;
}

void FreeListAllocator::coalesce(u8* block_start) {
    BlockHeader* h = header_at(block_start);
    if (!h->free) return;
    const Chunk* chunk = chunk_of(block_start);
    if (!chunk) return;
    const u8* chunk_end = chunk->base + chunk->bytes;

    // Merge with the physically next block when it is free and on the list.
    u8* next = next_block(block_start, *h);
    if (next < chunk_end) {
        BlockHeader* nh = header_at(next);
        if (nh->free && !nh->has_prefix) {
            unlink_free(next);
            h->payload_size += kHeaderBytes + nh->payload_size;
            u8* after = next_block(block_start, *h);
            if (after < chunk_end) header_at(after)->prev_payload = h->payload_size;
        }
    }
    // Merge into the physically previous block when it is free. The previous
    // header is located via prev_payload and verified by its span; the
    // merged block stays linked through the previous block's list entry, so
    // the current block must be unlinked first.
    if (block_start > chunk->base) {
        u8* prev = block_start - kHeaderBytes - h->prev_payload;
        if (prev >= chunk->base && prev + kHeaderBytes + header_at(prev)->payload_size == block_start) {
            BlockHeader* ph = header_at(prev);
            if (ph->free && !ph->has_prefix) {
                unlink_free(block_start);
                ph->payload_size += kHeaderBytes + h->payload_size;
                u8* after = next_block(prev, *ph);
                if (after < chunk_end) header_at(after)->prev_payload = ph->payload_size;
            }
        }
    }
}
void FreeListAllocator::deallocate(void* pointer, usize /*size*/) {
    if (!pointer) return;
    std::lock_guard<std::mutex> lock(mutex_);
    u8* user = static_cast<u8*>(pointer);
    if (!chunk_of(user)) return; // not ours
    BlockHeader* uh = header_at(user - kHeaderBytes);
    if (uh->has_prefix) {
        // Real block start = user header start - its header - prefix payload.
        u8* start = (user - kHeaderBytes) - kHeaderBytes - uh->prev_payload;
        BlockHeader* h = header_at(start);
        used_bytes_ -= (uh->payload_size + kHeaderBytes) + (h->payload_size + kHeaderBytes);
        h->free = true;
        h->has_prefix = false;
        h->payload_size += kHeaderBytes + uh->payload_size;
        insert_free(start);
        coalesce(start);
        return;
    }
    if (uh->free) return; // double free: ignore
    uh->free = true;
    used_bytes_ -= uh->payload_size + kHeaderBytes;
    insert_free(user - kHeaderBytes);
    coalesce(user - kHeaderBytes);
}

void FreeListAllocator::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    free_head_ = nullptr;
    used_bytes_ = 0;
    for (Chunk& chunk : chunks_) {
        BlockHeader* h = header_at(chunk.base);
        h->payload_size = chunk.bytes - kHeaderBytes;
        h->prev_payload = 0;
        h->free = true;
        h->has_prefix = false;
        insert_free(chunk.base);
    }
}

usize FreeListAllocator::used_bytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return used_bytes_;
}

usize FreeListAllocator::capacity_bytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return capacity_;
}

usize FreeListAllocator::free_bytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    usize total = 0;
    for (u8* cur = free_head_; cur;) {
        total += header_at(cur)->payload_size;
        cur = static_cast<u8*>(link_next(cur + kHeaderBytes));
    }
    return total;
}

usize FreeListAllocator::largest_free_block() const {
    std::lock_guard<std::mutex> lock(mutex_);
    usize best = 0;
    for (u8* cur = free_head_; cur;) {
        best = std::max(best, header_at(cur)->payload_size);
        cur = static_cast<u8*>(link_next(cur + kHeaderBytes));
    }
    return best;
}

} // namespace memory
} // namespace neon
