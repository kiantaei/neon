#pragma once

#include "render/render_types.h"

namespace neon::render {

// Linear HDR upper hemisphere shared by CPU and Vulkan. Rows run from horizon
// to zenith. Horizontal addressing wraps at the back of the dome.
struct Daylight {
    static constexpr u32 width = 1536, height = 384;
    std::vector<math::Vec4> sky;

    void prepare(RenderSettings& settings, std::vector<Light>& lights);
    math::Vec3 sample(math::Vec3 direction) const;
};

} // namespace neon::render
