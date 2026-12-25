// =============================================================================
// NEON Engine - procedural 3D city & vehicle modeling kit
// =============================================================================
// Hierarchical ModelBuilder (transform stack, boxes, frustums, cylinders,
// spheres, wedges, torus) plus ready-to-use multi-material game models exported
// as GLB 2.0 with embedded PBR textures and named rigid submeshes:
//   - Vehicles: named Wheel_FL/FR/RL/RR submeshes (pivot = bbox centre) and
//     Body_Paint / Lightbar_Red / Lightbar_Blue / Taillights / Headlights so
//     renderers can animate wheels, brake lights, sirens and repaint bodies.
//   - Characters: named Arm_L/Arm_R/Leg_L/Leg_R submeshes whose swing pivot is
//     the top-centre of each limb bounding box (x=centre, y=max_y, z=centre).
//   - Props: palm & park trees, street lamps, traffic lights, neon billboards,
//     stunt ramps, benches, hydrants, dumpsters, bus stops, helipads, boats,
//     containers and a flyable helicopter (Rotor_Main / Rotor_Tail submeshes).
// =============================================================================
#pragma once

#include "render/glb_io.h"

#include <string>
#include <vector>

namespace neon {
namespace render {

enum class VehicleArchetype {
    Sports = 0,
    Super = 1,
    Muscle = 2,
    Police = 3,
    Taxi = 4,
    SUV = 5,
    Van = 6,
    Truck = 7
};

// Flexible multi-part mesh builder with a 4x4 transform stack.
class ModelBuilder {
public:
    Mesh mesh;
    Material material{math::Vec3(0.8f, 0.8f, 0.8f), 0.5f, 0.0f, math::Vec3(0, 0, 0)};
    std::string name{"Part"};
    GlbTexture base_color_texture;
    GlbTexture emissive_texture;
    GlbTexture normal_texture;
    f32 normal_scale = 1.0f;
    bool unlit_hint = false; // stored via high emission so standard viewers also glow

    ModelBuilder();
    void set_transform(const math::Mat4& m);
    const math::Mat4& transform() const { return current_; }
    void push();
    void pop();
    void translate(const math::Vec3& t);
    void rotate_x(f32 rad);
    void rotate_y(f32 rad);
    void rotate_z(f32 rad);
    void scale(const math::Vec3& s);

    void quad(const math::Vec3& a, const math::Vec3& b,
              const math::Vec3& c, const math::Vec3& d,
              const math::Vec3& color = math::Vec3(1, 1, 1),
              const math::Vec2& uv_min = math::Vec2(0, 0),
              const math::Vec2& uv_max = math::Vec2(1, 1));
    void quad_uv(const math::Vec3& a, const math::Vec3& b,
                 const math::Vec3& c, const math::Vec3& d,
                 const math::Vec3& color,
                 const math::Vec2& uva, const math::Vec2& uvb,
                 const math::Vec2& uvc, const math::Vec2& uvd);
    void tri(const math::Vec3& a, const math::Vec3& b, const math::Vec3& c,
             const math::Vec3& color = math::Vec3(1, 1, 1));
    // `uv_per_meter`: when > 0, UVs are computed from face dimensions * uv_per_meter
    // so tiling textures repeat at real-world scale.
    void box(const math::Vec3& center, const math::Vec3& half,
             const math::Vec3& color = math::Vec3(1, 1, 1), f32 uv_per_meter = 0.0f);
    void frustum(const math::Vec3& bottom_center, const math::Vec3& bottom_half,
                 const math::Vec3& top_center, const math::Vec3& top_half,
                 const math::Vec3& color = math::Vec3(1, 1, 1), f32 uv_per_meter = 0.0f);
    void cylinder(const math::Vec3& p0, const math::Vec3& p1, f32 r0, f32 r1,
                  u32 segments = 12, const math::Vec3& color = math::Vec3(1, 1, 1),
                  bool caps = true);
    void sphere(const math::Vec3& center, f32 radius, u32 segments = 16, u32 rings = 10,
                const math::Vec3& color = math::Vec3(1, 1, 1));
    void ellipsoid(const math::Vec3& center, const math::Vec3& radii,
                   u32 segments = 16, u32 rings = 10,
                   const math::Vec3& color = math::Vec3(1, 1, 1));
    // Wedge sloping up from z - half.z (y = 0 base) toward z + half.z (height = 2*half.y).
    void ramp(const math::Vec3& base_center, const math::Vec3& half,
              const math::Vec3& color = math::Vec3(1, 1, 1));
    void torus(const math::Vec3& center, f32 major_r, f32 minor_r,
               u32 major_seg = 24, u32 minor_seg = 8,
               const math::Vec3& color = math::Vec3(1, 1, 1));

    GlbMesh finish() const;

private:
    std::vector<math::Mat4> stack_;
    math::Mat4 current_;
};

// Recompute bounds/vertex/triangle counters on a GlbDocument.
void finalize_glb_document(GlbDocument& doc);

// ---- Vehicles ---------------------------------------------------------------
GlbDocument create_city_vehicle(VehicleArchetype kind,
                                const math::Vec3& paint = math::Vec3(0.85f, 0.08f, 0.12f),
                                bool embed_textures = true);
math::Vec3 default_vehicle_dimensions(VehicleArchetype kind); // length, width, height hint

// ---- Characters -------------------------------------------------------------
GlbDocument create_city_character(const math::Vec3& shirt = math::Vec3(0.16f, 0.42f, 0.78f),
                                  const math::Vec3& pants = math::Vec3(0.12f, 0.14f, 0.22f),
                                  const math::Vec3& skin = math::Vec3(0.80f, 0.60f, 0.46f),
                                  const math::Vec3& hair = math::Vec3(0.12f, 0.08f, 0.06f),
                                  bool police = false);

// ---- Props & landmarks ------------------------------------------------------
GlbDocument create_palm_tree(u32 seed = 1);
GlbDocument create_park_tree(u32 seed = 2);
GlbDocument create_street_lamp();
GlbDocument create_traffic_light();
GlbDocument create_neon_billboard(u32 variant = 0);
GlbDocument create_stunt_ramp();
GlbDocument create_street_bench();
GlbDocument create_hydrant();
GlbDocument create_dumpster();
GlbDocument create_bus_stop();
GlbDocument create_helipad();
GlbDocument create_helicopter(const math::Vec3& body_color = math::Vec3(0.10f, 0.12f, 0.16f),
                              bool police = false);
GlbDocument create_speedboat(const math::Vec3& hull_color = math::Vec3(0.92f, 0.92f, 0.95f));
GlbDocument create_shipping_container(u32 color_index = 0);

// Write the complete library of generated .glb files into `dir` (created if missing).
// Returns list of written file paths (empty on failure and fills *error).
std::vector<std::string> export_city_model_library(const std::string& dir,
                                                    std::string* error = nullptr);

} // namespace render
} // namespace neon
