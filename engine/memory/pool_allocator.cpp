#include "memory/pool_allocator.h"
#include "memory/aligned.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>

namespace neon {
namespace memory {
namespace {

bool power_of_two(usize value) {
    return value != 0 && (value & (value - 1)) == 0;
}

usize round_block_size(usize requested) {
    const usize minimum = sizeof(void*) < 16 ? 16 : sizeof(void*);
    const usize value = requested < minimum ? minimum : requested;
    if (value > std::numeric_limits<usize>::max() - 15) return 0;
    return (value + 15) & ~usize{15};
}

} // namespace

PoolAllocator::PoolAllocator(usize block_size, usize block_count, const char* name)
    : block_size_(round_block_size(block_size)),
      block_count_(block_count),
      name_(name),
      allocated_(block_count, 0) {
    if (block_size_ == 0 || (block_count_ != 0 &&
                             block_size_ > std::numeric_limits<usize>::max() / block_count_))
        throw std::bad_alloc();
    backing_size_ = block_size_ * block_count_;
    if (backing_size_ == 0) return;

    buffer_ = static_cast<u8*>(aligned_allocate(16, backing_size_));
    if (!buffer_) throw std::bad_alloc();
    global_memory_stats().record_alloc(backing_size_);
    reset();
}

PoolAllocator::~PoolAllocator() {
    if (buffer_) {
        global_memory_stats().record_free(backing_size_);
        aligned_deallocate(buffer_);
    }
}

void* PoolAllocator::allocate(usize size, usize align) {
    if (!buffer_ || size > block_size_ || !power_of_two(align) || align > 16)
        return nullptr;
    if (!free_list_) return nullptr;

    void* block = free_list_;
    const usize offset = static_cast<u8*>(block) - buffer_;
    const usize index = offset / block_size_;
    if (index >= allocated_.size() || allocated_[index] != 0) return nullptr;
    free_list_ = *reinterpret_cast<void**>(block);
    allocated_[index] = 1;
    ++used_blocks_;
    std::memset(block, 0, block_size_);
    return block;
}

void PoolAllocator::deallocate(void* pointer, usize /*size*/) {
    if (!pointer || !buffer_) return;
    const u8* block = static_cast<const u8*>(pointer);
    if (block < buffer_ || block >= buffer_ + backing_size_) return;
    const usize offset = static_cast<usize>(block - buffer_);
    if (offset % block_size_ != 0) return;
    const usize index = offset / block_size_;
    if (index >= allocated_.size() || allocated_[index] == 0) return;

    allocated_[index] = 0;
    --used_blocks_;
    *reinterpret_cast<void**>(const_cast<u8*>(block)) = free_list_;
    free_list_ = const_cast<u8*>(block);
}

void PoolAllocator::reset() {
    free_list_ = nullptr;
    used_blocks_ = 0;
    if (!buffer_) return;
    std::fill(allocated_.begin(), allocated_.end(), 0);
    for (usize i = block_count_; i-- > 0;) {
        u8* block = buffer_ + i * block_size_;
        *reinterpret_cast<void**>(block) = free_list_;
        free_list_ = block;
    }
}

} // namespace memory
} // namespace neon
