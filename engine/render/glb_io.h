// =============================================================================
// NEON Engine - glTF 2.0 Binary (.glb) importer and exporter
// =============================================================================
// Real geometry decoding: JSON + BIN chunks, buffers (embedded BIN, data URIs,
// external .bin files), bufferViews, accessors (component types, normalized
// integers, interleaved byteStride, sparse overrides), primitive modes,
// PBR material factors, and the full scene-node transform hierarchy.
// Exporter writes spec-compliant GLB 2.0 files that round-trip through this
// loader and any standard glTF viewer.
// =============================================================================
#pragma once

#include "ecs/skeletal_animation.h"
#include "render/render_types.h"

#include <string>
#include <vector>

namespace neon {
namespace render {

// Decoded RGBA8 base-color texture embedded in (or referenced by) a glTF asset.
struct GlbTexture {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> rgba;
    bool valid() const {
        return width > 0 && height > 0 && rgba.size() == static_cast<usize>(width) * height * 4;
    }
};

struct GlbMesh {
    Mesh mesh;              // geometry in world space (node transforms baked)
    Material material;      // PBR factors from the glTF material
    std::string name;
    GlbTexture base_color_texture; // embedded baseColor image (if present)
    GlbTexture emissive_texture;   // embedded emissive image (if present)
    GlbTexture normal_texture;     // embedded tangent-space normal image (if present)
    f32 normal_scale = 1.0f;
};

struct GlbDocument {
    std::vector<GlbMesh> meshes;
    std::vector<ecs::Skeleton> skeletons;
    std::vector<ecs::AnimationClip> animations;
    u32 vertex_count = 0;
    u32 triangle_count = 0;
    u32 mesh_count = 0;
    u32 node_count = 0;
    u32 scene_count = 0;
    u32 image_count = 0;
    u32 animation_count = 0;
    u32 material_count = 0;
    u32 buffer_count = 0;
    math::Vec3 bounds_min{0, 0, 0};
    math::Vec3 bounds_max{0, 0, 0};
    bool has_bounds = false;
    std::string generator;
};

// Decode a GLB 2.0 byte buffer. base_dir is used to resolve external .bin
// buffer URIs. Returns false and fills *error on invalid/malformed input.
bool decode_glb(const std::vector<u8>& bytes, GlbDocument& out,
                std::string* error = nullptr, const std::string& base_dir = "");

// Load and decode a .glb file from disk.
bool load_glb_file(const std::string& path, GlbDocument& out,
                   std::string* error = nullptr);

// Convenience: merge every primitive of a GLB into one Mesh (with optional
// first material) for the CPU ray tracer and other mesh-based subsystems.
bool load_glb_mesh(const std::string& path, Mesh& mesh, Material* material = nullptr,
                   std::string* error = nullptr);

// Encode a GlbDocument into a GLB 2.0 byte buffer.
bool encode_glb(const GlbDocument& doc, std::vector<u8>& out,
                std::string* error = nullptr);

// Encode and write a .glb file.
bool save_glb_file(const GlbDocument& doc, const std::string& path,
                   std::string* error = nullptr);

} // namespace render
} // namespace neon
