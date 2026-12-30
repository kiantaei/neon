// =============================================================================
// NEON Engine - portable aligned allocation helpers
// =============================================================================
#pragma once

#include "core/types.h"

#include <cstdlib>

#ifdef _WIN32
#include <malloc.h>
#endif

namespace neon::memory {

// Parameter order intentionally matches std::aligned_alloc: alignment, size.
inline void* aligned_allocate(usize alignment, usize size) {
#ifdef _WIN32
    return _aligned_malloc(size, alignment);
#else
    if (alignment == 0 || (alignment & (alignment - 1)) != 0) return nullptr;
    const usize rem = size % alignment;
    if (rem != 0) {
        const usize pad = alignment - rem;
        if (size > static_cast<usize>(-1) - pad) return nullptr;
        size += pad;
    }
    return std::aligned_alloc(alignment, size);
#endif
}

inline void aligned_deallocate(void* pointer) {
    if (!pointer) return;
#ifdef _WIN32
    _aligned_free(pointer);
#else
    std::free(pointer);
#endif
}

} // namespace neon::memory
