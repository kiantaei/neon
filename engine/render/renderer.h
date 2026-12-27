// =============================================================================
// NEON Engine - CPU ray-traced renderer with a BVH, PBR shading (GGX),
// ray-traced soft shadows, reflection bounces, optional indirect GI bounce,
// procedural sky, exponential fog, ACES/Reinhard tonemapping and multi-core
// execution through the job system. GPU hardware backends are probed and
// reported honestly; the CPU path is the real implementation.
// =============================================================================
#pragma once

#include "jobs/job_system.h"
#include "render/render_types.h"

#include <memory>
#include <string>

namespace neon {
namespace render {

// RGBA8 linear-ordered framebuffer (sRGB applied at write time).
struct Framebuffer {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> pixels; // RGBA, row-major, top scanline first

    bool valid() const { return width > 0 && height > 0 && pixels.size() == width * height * 4; }
};

// A renderable scene: meshes with materials, lights, camera and settings.
struct RenderScene {
    std::vector<Mesh> meshes;
    std::vector<Material> materials; // materials[i] is used by meshes[i]
    std::vector<Light> lights;
    Camera camera;
    RenderSettings settings;
};

class Renderer {
public:
    Renderer();
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // Build the acceleration structure for the scene (BVH over all triangles
    // of all meshes, flattened). Call after scene changes, before render().
    void prepare(const RenderScene& scene);

    // Ray-trace the scene. Returns an RGBA8 framebuffer; telemetry is updated.
    Framebuffer render(const RenderScene& scene);
    Framebuffer render_vulkan(const RenderScene& scene);

    // Encode the framebuffer as a PNG file (self-contained PNG encoder with
    // zlib stored-deflate blocks; verified by the vendored stb_image decoder
    // in tests).
    bool write_png(const Framebuffer& buffer, const std::string& path,
                   std::string* error = nullptr) const;

    const RenderTelemetry& telemetry() const { return telemetry_; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    RenderTelemetry telemetry_;
};

// Convenience: build a demonstration scene (terrain, spheres of varied PBR
// materials, sun + sky) with the given quality settings. Used by the CLI demo
// and tests so the renderer is always exercised with real geometry.
RenderScene build_demo_scene(const RenderSettings& settings);

// Parse a render scene description from JSON. Mesh entries may reference OBJ
// files ("obj": "path.obj") so external models can be imported directly into
// the renderer. Returns false and fills *error on invalid input.
bool load_render_scene(const json::Value& root, RenderScene& scene, std::string* error);

// Convert a neon.scene document into a render scene. Entities that carry a
// "mesh" object (same keys as render meshes: "shape" or "obj", "material", ...)
// become meshes placed by the entity transform. Optional scene-level "settings",
// "camera" and "lights" are honoured; when absent, a sun light is added and the
// camera is framed around the scene bounds.
bool render_scene_from_document(const json::Value& document, RenderScene& scene, std::string* error);

// World-space axis-aligned bounds of all meshes. Returns false when empty.
bool render_scene_bounds(const RenderScene& scene, math::Vec3& lo, math::Vec3& hi);

// Load one OBJ file (positions, normals, triangulated faces) into a Mesh.
bool load_obj_mesh(const std::string& path, Mesh& mesh, std::string* error);

// Write a Mesh as a text OBJ file (v/vn/f records) for created or imported
// models, so generated geometry is a real, reusable asset.
bool save_obj_mesh(const Mesh& mesh, const std::string& path, std::string* error);

} // namespace render
} // namespace neon
