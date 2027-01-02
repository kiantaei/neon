#include "memory/segregated_pool_allocator.h"
#include "memory/aligned.h"

#include <cstring>
#include <limits>
#include <new>

namespace neon {
namespace memory {
namespace {

bool is_power_of_two(usize value) {
    return value != 0 && (value & (value - 1)) == 0;
}

usize size_class_index(usize size_class) {
    usize index = 0;
    usize value = 16;
    while (value < size_class) {
        value <<= 1;
        ++index;
    }
    return index;
}

} // namespace

SegregatedPoolAllocator::SegregatedPoolAllocator(const char* name)
    : name_(name ? name : "segregated-pool"),
      fallback_(std::make_unique<SystemAllocator>("segregated-fallback")),
      growth_blocks_(memory_tuning().pool_growth_blocks) {
    pools_.reserve(size_class_count());
}

SegregatedPoolAllocator::~SegregatedPoolAllocator() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& pool : pools_) {
        if (!pool) continue;
        for (const auto& slab : pool->slabs) {
            global_memory_stats().record_free(slab.second);
            aligned_deallocate(slab.first);
        }
    }
    pools_.clear();
}

SegregatedPoolAllocator::Pool* SegregatedPoolAllocator::pool_for(usize size_class) {
    const usize index = size_class_index(size_class);
    if (index >= pools_.size()) pools_.resize(index + 1);
    if (!pools_[index]) {
        pools_[index] = std::make_unique<Pool>();
        pools_[index]->block_size = size_class;
    }
    return pools_[index].get();
}

bool SegregatedPoolAllocator::grow(Pool& pool) {
    const usize blocks = growth_blocks_ == 0 ? 1 : growth_blocks_;
    if (pool.block_size != 0 && blocks > std::numeric_limits<usize>::max() / pool.block_size)
        return false;
    const usize bytes = blocks * pool.block_size;
    void* slab = aligned_allocate(16, bytes);
    if (!slab) return false;
    global_memory_stats().record_alloc(bytes);
    pool.slabs.emplace_back(slab, bytes);
    pool.capacity_blocks += blocks;
    u8* base = static_cast<u8*>(slab);
    for (usize i = blocks; i-- > 0;) {
        u8* block = base + i * pool.block_size;
        *reinterpret_cast<void**>(block) = pool.free_list;
        pool.free_list = block;
    }
    return true;
}

void* SegregatedPoolAllocator::allocate(usize size, usize align) {
    if (!is_power_of_two(align)) return nullptr;
    const usize cls = size_class_for(size, align);
    if (align > 16 || !is_cached_size_class(cls)) {
        global_memory_stats().record_fallback();
        return fallback_->allocate(size, align);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    Pool* pool = pool_for(cls);
    if (!pool->free_list && !grow(*pool)) return nullptr;
    void* block = pool->free_list;
    pool->free_list = *reinterpret_cast<void**>(block);
    ++pool->used_blocks;
    used_bytes_ += cls;
    std::memset(block, 0, cls);
    return block;
}

void SegregatedPoolAllocator::deallocate(void* pointer, usize size) {
    if (!pointer) return;
    std::lock_guard<std::mutex> lock(mutex_);
    const u8* p = static_cast<const u8*>(pointer);
    auto try_pool = [&](Pool& pool) -> bool {
        for (const auto& slab : pool.slabs) {
            const u8* base = static_cast<const u8*>(slab.first);
            if (p >= base && p < base + slab.second &&
                (static_cast<usize>(p - base) % pool.block_size) == 0) {
                *reinterpret_cast<void**>(pointer) = pool.free_list;
                pool.free_list = pointer;
                if (pool.used_blocks > 0) --pool.used_blocks;
                if (used_bytes_ >= pool.block_size) used_bytes_ -= pool.block_size;
                return true;
            }
        }
        return false;
    };
    if (size != 0) {
        const usize cls = size_class_for(size, 16);
        if (is_cached_size_class(cls)) {
            const usize index = size_class_index(cls);
            if (index < pools_.size() && pools_[index] && try_pool(*pools_[index]))
                return;
        }
    }
    for (auto& entry : pools_) {
        if (entry && try_pool(*entry)) return;
    }
    fallback_->deallocate(pointer, size);
}

void SegregatedPoolAllocator::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    used_bytes_ = 0;
    for (auto& entry : pools_) {
        if (!entry) continue;
        Pool& pool = *entry;
        pool.free_list = nullptr;
        pool.used_blocks = 0;
        for (const auto& slab : pool.slabs) {
            const usize blocks = slab.second / pool.block_size;
            u8* base = static_cast<u8*>(slab.first);
            for (usize i = blocks; i-- > 0;) {
                u8* block = base + i * pool.block_size;
                *reinterpret_cast<void**>(block) = pool.free_list;
                pool.free_list = block;
            }
        }
    }
    fallback_->reset();
}

usize SegregatedPoolAllocator::used_bytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return used_bytes_;
}

usize SegregatedPoolAllocator::capacity_bytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    usize total = 0;
    for (const auto& entry : pools_) {
        if (!entry) continue;
        total += entry->capacity_blocks * entry->block_size;
    }
    return total;
}

} // namespace memory
} // namespace neon
