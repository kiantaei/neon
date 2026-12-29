// =============================================================================
// NEON Engine - deterministic SplitMix64 world seed generator
// =============================================================================
// Bit-for-bit compatible with Rust `neon_core::game::SeedRng`, ensuring the
// C++ engine and the NEON IDE produce identical seeded worlds, props, and
// procedural placements from the same 64-bit seed.
// =============================================================================
#pragma once

#include "core/types.h"

namespace neon {
namespace core {

class SeedRng {
public:
    explicit constexpr SeedRng(u64 seed) noexcept
        : state_(seed ^ 0x9e3779b97f4a7c15ULL) {}

    constexpr u64 next_u64() noexcept {
        state_ += 0x9e3779b97f4a7c15ULL;
        u64 z = state_;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }

    // Uniform float in [0, 1).
    constexpr f32 next_f32() noexcept {
        return static_cast<f32>(next_u64() >> 40) / static_cast<f32>(1u << 24);
    }

    // Uniform float in [min_val, max_val).
    constexpr f32 range(f32 min_val, f32 max_val) noexcept {
        return min_val + (max_val - min_val) * next_f32();
    }

    // Deterministic index in [0, count).
    constexpr usize next_index(usize count) noexcept {
        return count == 0 ? 0 : static_cast<usize>(next_u64() % count);
    }

private:
    u64 state_;
};

} // namespace core
} // namespace neon
