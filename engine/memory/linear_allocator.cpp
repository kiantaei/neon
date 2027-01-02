#include "memory/linear_allocator.h"
#include "memory/aligned.h"

#include <algorithm>
#include <limits>
#include <new>

namespace neon {
namespace memory {
namespace {

bool power_of_two(usize value) {
    return value != 0 && (value & (value - 1)) == 0;
}

usize round_up_16(usize value) {
    return (value + 15) & ~usize{15};
}

} // namespace

LinearAllocator::LinearAllocator(usize capacity, const char* name)
    : name_(name ? name : "linear"),
      fallback_(std::make_unique<SystemAllocator>("linear-fallback")),
      chunk_bytes_(memory_tuning().linear_chunk_bytes) {
    const usize initial = capacity != 0 ? round_up_16(capacity)
                                        : round_up_16(chunk_bytes_);
    if (!add_chunk(initial)) throw std::bad_alloc();
}

LinearAllocator::~LinearAllocator() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const Chunk& chunk : chunks_) {
        global_memory_stats().record_free(chunk.bytes);
        aligned_deallocate(chunk.base);
    }
    chunks_.clear();
    fallback_.reset(); // frees any remaining fallback blocks
}

bool LinearAllocator::add_chunk(usize bytes) {
    bytes = round_up_16(bytes);
    if (bytes == 0) return false;
    u8* base = static_cast<u8*>(aligned_allocate(16, bytes));
    if (!base) return false;
    global_memory_stats().record_alloc(bytes);
    chunks_.push_back(Chunk{base, bytes, 0});
    capacity_ += bytes;
    return true;
}

void* LinearAllocator::bump(Chunk& chunk, usize size, usize align) {
    const usize base = reinterpret_cast<usize>(chunk.base);
    const usize current = base + chunk.offset;
    if (current > std::numeric_limits<usize>::max() - (align - 1)) return nullptr;
    const usize aligned = (current + align - 1) & ~(align - 1);
    const usize new_offset = aligned - base;
    if (new_offset > chunk.bytes || size > chunk.bytes - new_offset) return nullptr;
    chunk.offset = new_offset + size;
    used_bytes_ += size + (new_offset - (chunk.offset - size));
    return chunk.base + new_offset;
}

void* LinearAllocator::allocate(usize size, usize align) {
    if (size == 0 || !power_of_two(align)) return nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    // Bump in the newest chunk first (keeps old chunks sealed and hot).
    if (!chunks_.empty()) {
        if (void* p = bump(chunks_.back(), size, align)) return p;
    }
    // Oversized for a whole tuned chunk: serve from the system allocator.
    if (size > chunk_bytes_) {
        void* p = fallback_->allocate(size, align);
        if (p) {
            fallbacks_.push_back(p);
            global_memory_stats().record_fallback();
        }
        return p;
    }
    // Grow by one tuned chunk and bump again.
    if (add_chunk(chunk_bytes_)) {
        if (void* p = bump(chunks_.back(), size, align)) return p;
    }
    return nullptr;
}

void LinearAllocator::deallocate(void* /*p*/, usize /*size*/) {
    // Linear arenas free everything at once via reset().
}

void LinearAllocator::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (Chunk& chunk : chunks_) chunk.offset = 0;
    used_bytes_ = 0;
    for (void* p : fallbacks_) fallback_->deallocate(p);
    fallbacks_.clear();
}

usize LinearAllocator::used_bytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return used_bytes_;
}

usize LinearAllocator::capacity_bytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return capacity_;
}

} // namespace memory
} // namespace neon
