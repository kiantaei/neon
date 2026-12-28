// =============================================================================
// NEON Engine - rendering core types (camera, materials, meshes, lights,
// render settings, telemetry). Backends: CPU ray tracer (real calculations),
// GPU hardware backends probed and reported honestly when unconfigured.
// =============================================================================
#pragma once

#include "core/math/mat.h"
#include "core/math/vec.h"
#include "core/types.h"
#include "serialization/json.h"

#include <memory>
#include <string>
#include <vector>

namespace neon {
namespace render {

// ---- Camera -----------------------------------------------------------------

struct Camera {
    math::Vec3 position{0.0f, 1.5f, 5.0f};
    math::Vec3 target{0.0f, 1.0f, 0.0f};
    math::Vec3 up{0.0f, 1.0f, 0.0f};
    f32 fov_y_deg = 55.0f;

    // Orthographic size is the vertical half extent in world units.
    f32 orthographic_size = 0;
    f32 near_clip = 0.001f;
    f32 far_clip = 1000000.f;

    // Basis computed from look direction; right-handed view like look_at().
    void compute_basis(math::Vec3& forward, math::Vec3& right, math::Vec3& up_out) const {
        forward = (target - position).normalized();
        right = math::cross(forward, up).normalized();
        up_out = math::cross(right, forward);
    }
};

// ---- Geometry ---------------------------------------------------------------

struct Vertex {
    math::Vec3 position{0.0f, 0.0f, 0.0f};
    math::Vec3 normal{0.0f, 1.0f, 0.0f};
    math::Vec2 uv{0.0f, 0.0f};
    math::Vec3 color{1.0f, 1.0f, 1.0f}; // COLOR_0 / vertex tint
};

// Triangulated mesh with its local transform. Vertices are in mesh space and
// transformed by `transform` at intersection time; normals use the inverse
// transpose of the upper 3x3.
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<u32> indices; // triplets of vertex indices forming triangles
    math::Mat4 transform = math::Mat4::identity();
    bool double_sided = false;
};

// Metallic/roughness PBR material.
struct GlbTexture;
struct Material {
    math::Vec3 albedo{0.8f, 0.8f, 0.8f};
    f32 roughness = 0.5f;
    f32 metallic = 0.0f;
    math::Vec3 emission{0.0f, 0.0f, 0.0f};
    std::shared_ptr<const GlbTexture> base_map, normal_map, emission_map;
};

// ---- Lighting ---------------------------------------------------------------

enum class LightType { Directional, Point, Sphere };

struct Light {
    LightType type = LightType::Point;
    math::Vec3 position{0.0f, 5.0f, 0.0f};   // point/sphere lights
    math::Vec3 direction{-0.4f, -0.8f, -0.3f}; // directional lights (normalized)
    math::Vec3 color{1.0f, 1.0f, 1.0f};
    f32 intensity = 1.0f;
    f32 radius = 0.0f; // sphere-light radius; > 0 enables soft ray-traced shadows

    // Angular half-extent of a soft shadow sample cone for directional lights.
    f32 sun_angular_radius_deg = 1.0f;
};

// ---- Settings ----------------------------------------------------------------

enum class TonemapOperator { None, Reinhard, Aces };

struct RenderSettings {
    u32 width = 1920;
    u32 height = 1080;

    // Quality controls (Extra High defaults). Higher samples/rays = more accurate shadows and GI.
    u32 samples_per_pixel = 16;     // anti-aliasing rays per pixel
    u32 shadow_rays_per_light = 4;  // shadow rays per light per surface sample
    u32 max_bounces = 3;            // reflection/refraction ray budget
    bool ray_traced_shadows = true; // hard off => shadow term is 1
    bool indirect_diffuse = true;   // one extra cosine-weighted GI bounce
    bool soft_shadows_enabled = true;

    // Tone mapping and color.
    TonemapOperator tonemap = TonemapOperator::Aces;
    f32 exposure = 1.0f;

    // Procedural sky.
    math::Vec3 sky_zenith{0.16f, 0.34f, 0.62f};
    math::Vec3 sky_horizon{0.74f, 0.82f, 0.92f};
    math::Vec3 ground_color{0.22f, 0.20f, 0.18f};
    f32 sun_disk_intensity = 4.0f;
    bool sun_disk_enabled = true;
    // Local solar hours. Negative keeps the authored sky and directional lights.
    f32 time_of_day = -1.0f;
    f32 sky_rotation_deg = 0.0f;
    f32 cloud_cover = 0.38f;

    // Fog (exponential distance attenuation).
    f32 fog_density = 0.0f;
    math::Vec3 fog_color{0.65f, 0.72f, 0.80f};

    // Threads (0 = all detected hardware threads).
    u32 worker_threads = 0;

    json::Value to_json() const;
    static RenderSettings from_json(const json::Value& value, std::string* error = nullptr);
};

// ---- Telemetry ----------------------------------------------------------------

struct RenderTelemetry {
    std::string backend = "cpu-raytracer";
    double render_time_ms = 0.0;
    usize primary_rays = 0;
    usize shadow_rays = 0;
    usize bounce_rays = 0;
    usize ray_triangle_tests = 0;
    usize bvh_nodes = 0;
    usize meshes = 0;
    usize triangles = 0;
    usize lights = 0;
    u32 worker_threads = 0;
    u32 gpu_devices_detected = 0;
    std::string gpu_backend_status = "not configured: CPU ray tracing used";
    f32 min_luminance = 0.0f;
    f32 max_luminance = 0.0f;
    f32 average_luminance = 0.0f;

    std::string to_json() const;
};

// Detect GPU display devices (real /sys/class/drm enumeration on Linux; the
// Windows path reports 0 rather than fabricating devices). Returns count.
u32 detect_gpu_devices();

} // namespace render
} // namespace neon
