#include "memory/allocator.h"
#include "memory/aligned.h"
#include "core/platform/process.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>

namespace neon {
namespace memory {
namespace {

constexpr usize kMinSizeClass = 16;
constexpr usize kMaxCachedSizeClass = 256 * 1024; // 256 KiB
constexpr usize kMaxFreeListIndex = 64;
// Bypass (non-cacheable) blocks are tracked with this high bit set so
// deallocate() never recycles a strongly-aligned or oversized block.
constexpr usize kBypassBit = usize{1} << (sizeof(usize) * 8 - 1);

bool is_power_of_two(usize value) {
    return value != 0 && (value & (value - 1)) == 0;
}

bool align_up(usize value, usize alignment, usize& result) {
    if (!is_power_of_two(alignment) || value > std::numeric_limits<usize>::max() - (alignment - 1))
        return false;
    result = (value + alignment - 1) & ~(alignment - 1);
    return true;
}

usize next_power_of_two(usize value) {
    if (value <= 1) return 1;
    usize result = 1;
    while (result < value) result <<= 1;
    return result;
}

// Index into free_lists_: class 0 = 16 bytes, 1 = 32, ... 14 = 256 KiB.
usize size_class_index(usize size_class) {
    usize index = 0;
    usize value = kMinSizeClass;
    while (value < size_class && index < kMaxFreeListIndex - 1) {
        value <<= 1;
        ++index;
    }
    return index;
}

MemoryTuning detect_memory_tuning() {
    MemoryTuning tuning;
    tuning.total_ram_bytes = static_cast<u64>(process::total_physical_memory_bytes());
    tuning.logical_cores = static_cast<u32>(process::hw_concurrency());
    if (tuning.logical_cores == 0) tuning.logical_cores = 1;

    const u64 ram = tuning.total_ram_bytes;
    const u64 gib = 1024ull * 1024ull * 1024ull;
    if (ram != 0 && ram < 6 * gib) {
        // Bad systems (old laptops, 4 GB machines): keep the recycle cache
        // small so freed memory returns to the OS quickly, grow pools in
        // small steps, and use small arena chunks.
        tuning.profile = MemoryProfile::LowRam;
        tuning.system_cache_max_bytes = 2 * 1024 * 1024;   // 2 MiB
        tuning.pool_growth_blocks = 64;
        tuning.linear_chunk_bytes = 16 * 1024;             // 16 KiB
        tuning.freelists_per_class_cap = 16;
    } else if (ram >= 16 * gib || tuning.logical_cores >= 12) {
        // Powerful systems: generous caches, big pool growth, big chunks.
        tuning.profile = MemoryProfile::HighPerformance;
        tuning.system_cache_max_bytes = 64 * 1024 * 1024;  // 64 MiB
        tuning.pool_growth_blocks = 1024;
        tuning.linear_chunk_bytes = 256 * 1024;            // 256 KiB
        tuning.freelists_per_class_cap = 256;
    } else {
        // Balanced default (8 GB laptops etc.): the struct defaults apply,
        // with a slightly larger cache when many cores hammer the allocator.
        tuning.profile = MemoryProfile::Balanced;
        tuning.system_cache_max_bytes = tuning.logical_cores >= 8 ? 16 * 1024 * 1024 : 4 * 1024 * 1024;
        tuning.pool_growth_blocks = 256;
        tuning.linear_chunk_bytes = 64 * 1024;
        tuning.freelists_per_class_cap = 64;
    }
    return tuning;
}

struct TuningHolder {
    std::mutex mutex;
    bool has_override = false;
    MemoryTuning override{};
    bool has_detected = false;
    MemoryTuning detected{};
};

TuningHolder& tuning_holder() {
    static TuningHolder holder;
    return holder;
}

} // namespace

MemoryStats& global_memory_stats() {
    static MemoryStats stats;
    return stats;
}

const MemoryTuning& memory_tuning() {
    TuningHolder& holder = tuning_holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    if (holder.has_override) return holder.override;
    if (!holder.has_detected) {
        holder.detected = detect_memory_tuning();
        holder.has_detected = true;
    }
    return holder.detected;
}

void set_memory_tuning_override(const MemoryTuning& tuning) {
    TuningHolder& holder = tuning_holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    holder.override = tuning;
    holder.has_override = true;
}

void clear_memory_tuning_override() {
    TuningHolder& holder = tuning_holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    holder.has_override = false;
}

usize size_class_for(usize size, usize align) {
    usize need = size == 0 ? 1 : size;
    if (is_power_of_two(align) && align > need) need = align;
    if (need < kMinSizeClass) need = kMinSizeClass;
    return next_power_of_two(need);
}

bool is_cached_size_class(usize size_class) {
    return size_class >= kMinSizeClass && size_class <= kMaxCachedSizeClass &&
           is_power_of_two(size_class);
}

usize size_class_count() {
    usize count = 0;
    for (usize value = kMinSizeClass; value <= kMaxCachedSizeClass; value <<= 1) ++count;
    return count;
}

// ---------------------------------------------------------------- SystemAllocator

SystemAllocator::SystemAllocator(const char* n) : SystemAllocator(n, 0) {}

SystemAllocator::SystemAllocator(const char* n, usize cache_max_bytes)
    : name_(n ? n : "system"),
      cache_max_bytes_(cache_max_bytes != 0 ? cache_max_bytes
                                            : memory_tuning().system_cache_max_bytes) {}

SystemAllocator::~SystemAllocator() {
    reset();
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& list : free_lists_) {
        for (void* block : list) aligned_deallocate(block);
        list.clear();
    }
    cached_bytes_ = 0;
}

void* SystemAllocator::os_allocate(usize size, usize align) {
    return aligned_allocate(align, size);
}

void SystemAllocator::os_deallocate(void* p) {
    aligned_deallocate(p);
}

void* SystemAllocator::allocate(usize size, usize align) {
    if (size == 0) size = 1;
    if (!is_power_of_two(align)) return nullptr;
    const usize alignment = std::max(align, alignof(std::max_align_t));

    const usize cls = size_class_for(size, alignment);
    const bool cacheable = alignment <= 16 && is_cached_size_class(cls);

    if (cacheable) {
        const usize index = size_class_index(cls);
        std::lock_guard<std::mutex> lock(mutex_);
        auto& list = free_lists_[index];
        if (!list.empty()) {
            void* block = list.back();
            list.pop_back();
            cached_bytes_ -= cls;
            allocations_[block] = cls;
            used_ += cls;
            hits_.fetch_add(1, std::memory_order_relaxed);
            global_memory_stats().record_cache_hit();
            global_memory_stats().record_alloc(cls);
            return block;
        }
        misses_.fetch_add(1, std::memory_order_relaxed);
        global_memory_stats().record_cache_miss();
    }

    usize allocation_size = 0;
    if (!align_up(size, alignment, allocation_size)) return nullptr;
    void* pointer = os_allocate(allocation_size, alignment);
    if (!pointer) return nullptr;
    std::memset(pointer, 0, allocation_size);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // Track the size-class size for cached classes so free-list recycling
        // stays exact; bypassed blocks carry kBypassBit plus the real size.
        allocations_[pointer] = cacheable ? cls : (allocation_size | kBypassBit);
        used_ += cacheable ? cls : allocation_size;
    }
    global_memory_stats().record_alloc(cacheable ? cls : allocation_size);
    return pointer;
}

void SystemAllocator::deallocate(void* pointer, usize size) {
    if (!pointer) return;
    usize allocation_size = 0;
    bool cacheable = false;
    usize cls = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = allocations_.find(pointer);
        if (it == allocations_.end()) return; // not owned by this allocator
        const bool bypassed = (it->second & kBypassBit) != 0;
        allocation_size = it->second & ~kBypassBit;
        allocations_.erase(it);
        used_ -= allocation_size;
        // A block is recyclable when it exactly matches a cached size class
        // and the requested alignment was ordinary (<=16). Aligned bypass
        // blocks are identified by size not being a cached class OR by the
        // caller passing a size whose class differs; when size==0 we rely on
        // the tracked size only, which is exact for cached blocks.
        cls = allocation_size;
        cacheable = !bypassed && is_cached_size_class(cls) && cls >= 16;
        if (size != 0) {
            const usize asked = size_class_for(size, 16);
            cacheable = cacheable && asked == cls;
        }
    }
    global_memory_stats().record_free(allocation_size);

    if (cacheable) {
        const usize index = size_class_index(cls);
        std::lock_guard<std::mutex> lock(mutex_);
        const usize cap = memory_tuning().freelists_per_class_cap;
        if (cached_bytes_ + cls <= cache_max_bytes_ && free_lists_[index].size() < cap) {
            free_lists_[index].push_back(pointer);
            cached_bytes_ += cls;
            return;
        }
        global_memory_stats().record_eviction();
    }
    os_deallocate(pointer);
}

void SystemAllocator::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& item : allocations_) {
        global_memory_stats().record_free(item.second & ~kBypassBit);
        os_deallocate(item.first);
    }
    allocations_.clear();
    used_ = 0;
    for (auto& list : free_lists_) {
        for (void* block : list) os_deallocate(block);
        list.clear();
    }
    cached_bytes_ = 0;
}

usize SystemAllocator::used_bytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return used_;
}

usize SystemAllocator::capacity_bytes() const {
    return used_bytes();
}

usize SystemAllocator::cached_bytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cached_bytes_;
}

usize SystemAllocator::cached_blocks() const {
    std::lock_guard<std::mutex> lock(mutex_);
    usize total = 0;
    for (const auto& list : free_lists_) total += list.size();
    return total;
}

} // namespace memory
} // namespace neon
