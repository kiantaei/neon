#pragma once
#include "render/renderer.h"

namespace neon::render {
struct VulkanCamera {
    math::Vec4 eye, forward, right, up;
    u32 dimensions[4];
    math::Vec4 sky, horizon, fog;
};
static_assert(sizeof(VulkanCamera) == 128);

void dispatch_vulkan(const std::vector<math::Vec4>& scene, const VulkanCamera& camera,
                     Framebuffer& frame, std::string& device_name);
}
