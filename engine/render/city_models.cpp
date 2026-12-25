// =============================================================================
// NEON Engine - procedural 3D city & vehicle modeling kit (implementation)
// =============================================================================
#include "render/city_models.h"
#include "render/procedural_texture.h"
#include "core/platform/fs.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace neon {
namespace render {
namespace {

constexpr f32 PI = 3.14159265358979323846f;

math::Vec3 lerp3(const math::Vec3& a, const math::Vec3& b, f32 t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}

void add_part(GlbDocument& doc, ModelBuilder& b) {
    GlbMesh m = b.finish();
    if (!m.mesh.vertices.empty() && !m.mesh.indices.empty())
        doc.meshes.push_back(std::move(m));
}

// Build a 4-wheel (or 6-wheel for Truck) set with named hubs so the renderer
// finds every submesh starting with "Wheel_" and rotates around its bbox centre.
void add_wheels(GlbDocument& doc, f32 track_half, f32 front_z, f32 rear_z,
                f32 radius, f32 width, u32 extra_axles = 0, f32 rear_extent = 0.0f) {
    // Tires: one submesh per wheel so all 4 (or 6) spin individually.
    for (const auto& spec : std::vector<std::pair<std::string, math::Vec3>>{
             {"Wheel_FL", {track_half, radius, front_z}},
             {"Wheel_FR", {-track_half, radius, front_z}},
             {"Wheel_RL", {track_half, radius, rear_z}},
             {"Wheel_RR", {-track_half, radius, rear_z}}}) {
        ModelBuilder b;
        b.name = spec.first;
        b.material = Material{math::Vec3(0.85f, 0.85f, 0.88f), 0.85f, 0.0f, math::Vec3(0, 0, 0)};
        if (width > 0.28f) {
            // Thin tread blocks via slightly darker grooves baked into vertex colour.
            b.material.albedo = math::Vec3(0.07f, 0.07f, 0.08f);
        }
        b.cylinder({spec.second.x - width * 0.5f, radius, spec.second.z},
                   {spec.second.x + width * 0.5f, radius, spec.second.z},
                   radius, radius, 20, math::Vec3(0.08f, 0.08f, 0.09f), true);
        // Darken tread colour via vertex colours (use material albedo 1.0 with vColor).
        for (auto& v : b.mesh.vertices) v.color = math::Vec3(0.08f, 0.08f, 0.09f);
        b.material.albedo = math::Vec3(1.0f, 1.0f, 1.0f);
        doc.meshes.push_back(b.finish());
    }
    for (u32 a = 0; a < extra_axles; ++a) {
        const f32 z = rear_z - (a + 1) * (rear_extent > 0 ? rear_extent / (extra_axles + 1) : 1.35f);
        for (const auto& sx : {std::string("L"), std::string("R")}) {
            ModelBuilder b;
            b.name = std::string("Wheel_") + (a == 0 ? "M" : "T") + sx;
            const f32 x = (sx == "L" ? track_half : -track_half);
            b.cylinder({x - width * 0.5f, radius, z}, {x + width * 0.5f, radius, z},
                       radius, radius, 18, math::Vec3(0.08f, 0.08f, 0.09f), true);
            for (auto& v : b.mesh.vertices) v.color = math::Vec3(0.08f, 0.08f, 0.09f);
            b.material.albedo = math::Vec3(1, 1, 1);
            doc.meshes.push_back(b.finish());
        }
    }

    // Rims (attached to wheel motion? Keep rims in a separate non-rotating alloy cap
    // submesh per side is visually static at speed; instead put chrome rims inside
    // each wheel mesh so they spin together!).
    // (Handled by merging chrome into a shared Rims submesh below for crisp look.)
    ModelBuilder rims;
    rims.name = "Rims";
    rims.material = Material{math::Vec3(0.78f, 0.80f, 0.84f), 0.22f, 0.88f, math::Vec3(0, 0, 0)};
    auto rim_at = [&](f32 x, f32 z, f32 w) {
        const f32 side = x >= 0 ? 1.0f : -1.0f;
        const f32 x_out = x + side * (w * 0.5f + 0.005f);
        rims.cylinder({x_out - side * 0.02f, radius, z}, {x_out + side * 0.02f, radius, z},
                      radius * 0.62f, radius * 0.62f, 14, math::Vec3(0.8f, 0.82f, 0.86f), true);
    };
    rim_at(track_half, front_z, width); rim_at(-track_half, front_z, width);
    rim_at(track_half, rear_z, width); rim_at(-track_half, rear_z, width);
    for (u32 a = 0; a < extra_axles; ++a) {
        const f32 z = rear_z - (a + 1) * (rear_extent > 0 ? rear_extent / (extra_axles + 1) : 1.35f);
        rim_at(track_half, z, width); rim_at(-track_half, z, width);
    }
    doc.meshes.push_back(rims.finish());
}

void paint_vertex_mul(ModelBuilder& b, const math::Vec3& factor) {
    for (auto& v : b.mesh.vertices) v.color = v.color * factor;
}

inline f32 cab_cz_police(float cab_front, float cab_rear) { return (cab_front + cab_rear) * 0.5f; }

} // namespace

// ---- ModelBuilder -------------------------------------------------------------

ModelBuilder::ModelBuilder() = default;

void ModelBuilder::set_transform(const math::Mat4& m) { current_ = m; }

void ModelBuilder::push() { stack_.push_back(current_); }

void ModelBuilder::pop() {
    if (!stack_.empty()) { current_ = stack_.back(); stack_.pop_back(); }
}

void ModelBuilder::translate(const math::Vec3& t) { current_ = current_ * math::Mat4::translation(t); }
void ModelBuilder::rotate_x(f32 r) { current_ = current_ * math::Mat4::rotation_axis({1, 0, 0}, r); }
void ModelBuilder::rotate_y(f32 r) { current_ = current_ * math::Mat4::rotation_axis({0, 1, 0}, r); }
void ModelBuilder::rotate_z(f32 r) { current_ = current_ * math::Mat4::rotation_axis({0, 0, 1}, r); }
void ModelBuilder::scale(const math::Vec3& s) { current_ = current_ * math::Mat4::scaling(s); }

void ModelBuilder::quad_uv(const math::Vec3& a, const math::Vec3& b,
                           const math::Vec3& c, const math::Vec3& d,
                           const math::Vec3& color,
                           const math::Vec2& uva, const math::Vec2& uvb,
                           const math::Vec2& uvc, const math::Vec2& uvd) {
    const math::Vec3 wa = current_.transform_point(a);
    const math::Vec3 wb = current_.transform_point(b);
    const math::Vec3 wc = current_.transform_point(c);
    const math::Vec3 wd = current_.transform_point(d);
    const math::Vec3 n = math::cross(wb - wa, wc - wa).normalized();
    if (n.length_sq() < 1e-10f) return;
    const u32 base = static_cast<u32>(mesh.vertices.size());
    const math::Vec3 pts[4] = {wa, wb, wc, wd};
    const math::Vec2 uvs[4] = {uva, uvb, uvc, uvd};
    for (int i = 0; i < 4; ++i) {
        Vertex v;
        v.position = pts[i];
        v.normal = n;
        v.uv = uvs[i];
        v.color = color;
        mesh.vertices.push_back(v);
    }
    mesh.indices.push_back(base); mesh.indices.push_back(base + 1); mesh.indices.push_back(base + 2);
    mesh.indices.push_back(base); mesh.indices.push_back(base + 2); mesh.indices.push_back(base + 3);
}

void ModelBuilder::quad(const math::Vec3& a, const math::Vec3& b,
                        const math::Vec3& c, const math::Vec3& d,
                        const math::Vec3& color,
                        const math::Vec2& uv_min, const math::Vec2& uv_max) {
    quad_uv(a, b, c, d, color, uv_min, {uv_max.x, uv_min.y}, uv_max, {uv_min.x, uv_max.y});
}

void ModelBuilder::tri(const math::Vec3& a, const math::Vec3& b, const math::Vec3& c,
                       const math::Vec3& color) {
    const math::Vec3 wa = current_.transform_point(a);
    const math::Vec3 wb = current_.transform_point(b);
    const math::Vec3 wc = current_.transform_point(c);
    const math::Vec3 n = math::cross(wb - wa, wc - wa).normalized();
    if (n.length_sq() < 1e-10f) return;
    const u32 base = static_cast<u32>(mesh.vertices.size());
    const math::Vec3 pts[3] = {wa, wb, wc};
    const math::Vec2 uvs[3] = {{0, 1}, {1, 1}, {0.5f, 0}};
    for (int i = 0; i < 3; ++i) {
        Vertex v;
        v.position = pts[i]; v.normal = n; v.uv = uvs[i]; v.color = color;
        mesh.vertices.push_back(v);
    }
    mesh.indices.push_back(base); mesh.indices.push_back(base + 1); mesh.indices.push_back(base + 2);
}

void ModelBuilder::box(const math::Vec3& center, const math::Vec3& half,
                       const math::Vec3& color, f32 uv_per_meter) {
    frustum({center.x, center.y - half.y, center.z}, {half.x, 0, half.z},
            {center.x, center.y + half.y, center.z}, {half.x, 0, half.z}, color, uv_per_meter);
}

void ModelBuilder::frustum(const math::Vec3& bottom_center, const math::Vec3& bottom_half,
                           const math::Vec3& top_center, const math::Vec3& top_half,
                           const math::Vec3& color, f32 uv_per_meter) {
    const f32 y0 = bottom_center.y, y1 = top_center.y;
    // Perimeter order: (-x,-z), (+x,-z), (+x,+z), (-x,+z); verified outward with (b[j], b[i], t[i], t[j]).
    const math::Vec3 b[4] = {
        {bottom_center.x - bottom_half.x, y0, bottom_center.z - bottom_half.z},
        {bottom_center.x + bottom_half.x, y0, bottom_center.z - bottom_half.z},
        {bottom_center.x + bottom_half.x, y0, bottom_center.z + bottom_half.z},
        {bottom_center.x - bottom_half.x, y0, bottom_center.z + bottom_half.z}
    };
    const math::Vec3 t[4] = {
        {top_center.x - top_half.x, y1, top_center.z - top_half.z},
        {top_center.x + top_half.x, y1, top_center.z - top_half.z},
        {top_center.x + top_half.x, y1, top_center.z + top_half.z},
        {top_center.x - top_half.x, y1, top_center.z + top_half.z}
    };
    for (int i = 0; i < 4; ++i) {
        const int j = (i + 1) % 4;
        const f32 width = (b[j] - b[i]).length();
        const f32 height = std::max(0.01f, (t[i] - b[i]).length());
        if (uv_per_meter > 0.0f) {
            const f32 u1 = width * uv_per_meter, v1 = height * uv_per_meter;
            quad_uv(b[j], b[i], t[i], t[j], color, {0, v1}, {u1, v1}, {u1, 0}, {0, 0});
        } else {
            quad_uv(b[j], b[i], t[i], t[j], color, {0, 1}, {1, 1}, {1, 0}, {0, 0});
        }
    }
    if (uv_per_meter > 0.0f) {
        const f32 ux = (t[1] - t[0]).length() * uv_per_meter;
        const f32 vz = (t[3] - t[0]).length() * uv_per_meter;
        quad_uv(t[0], t[3], t[2], t[1], color, {0, 0}, {0, vz}, {ux, vz}, {ux, 0});
    } else {
        quad(t[0], t[3], t[2], t[1], color);
    }
    quad(b[0], b[1], b[2], b[3], color * 0.7f);
}

void ModelBuilder::cylinder(const math::Vec3& p0, const math::Vec3& p1, f32 r0, f32 r1,
                            u32 segments, const math::Vec3& color, bool caps) {
    segments = std::max(3u, segments);
    const math::Vec3 dir = (p1 - p0).normalized();
    if (dir.length_sq() < 1e-8f) return;
    math::Vec3 ref = std::fabs(dir.y) < 0.95f ? math::Vec3(0, 1, 0) : math::Vec3(1, 0, 0);
    const math::Vec3 u = math::cross(ref, dir).normalized();
    const math::Vec3 v = math::cross(dir, u).normalized();
    for (u32 i = 0; i < segments; ++i) {
        const f32 a0 = 2.0f * PI * static_cast<f32>(i) / static_cast<f32>(segments);
        const f32 a1 = 2.0f * PI * static_cast<f32>(i + 1) / static_cast<f32>(segments);
        const math::Vec3 d0 = u * std::cos(a0) + v * std::sin(a0);
        const math::Vec3 d1 = u * std::cos(a1) + v * std::sin(a1);
        const math::Vec3 b0 = p0 + d0 * r0, b1 = p0 + d1 * r0;
        const math::Vec3 t0 = p1 + d0 * r1, t1 = p1 + d1 * r1;
        const f32 uv0 = static_cast<f32>(i) / segments, uv1 = static_cast<f32>(i + 1) / segments;
        quad_uv(b0, b1, t1, t0, color, {uv0, 1}, {uv1, 1}, {uv1, 0}, {uv0, 0});
        if (caps) {
            tri(p1, t0, t1, color); // +dir cap: check winding: (t0-p1)=u, (t1-p1)~u+v*da -> u x (u+v*da)=dir (+)
            tri(p0, b1, b0, color); // -dir cap
        }
    }
}

void ModelBuilder::sphere(const math::Vec3& center, f32 radius, u32 segments, u32 rings,
                          const math::Vec3& color) {
    ellipsoid(center, {radius, radius, radius}, segments, rings, color);
}

void ModelBuilder::ellipsoid(const math::Vec3& center, const math::Vec3& radii,
                             u32 segments, u32 rings, const math::Vec3& color) {
    segments = std::max(6u, segments);
    rings = std::max(3u, rings);
    const u32 base = static_cast<u32>(mesh.vertices.size());
    for (u32 r = 0; r <= rings; ++r) {
        const f32 phi = PI * static_cast<f32>(r) / static_cast<f32>(rings);
        const f32 sp = std::sin(phi), cp = std::cos(phi);
        for (u32 s = 0; s <= segments; ++s) {
            const f32 th = 2.0f * PI * static_cast<f32>(s) / static_cast<f32>(segments);
            const f32 nx = sp * std::cos(th), ny = cp, nz = sp * std::sin(th);
            Vertex v;
            const math::Vec3 local(center.x + nx * radii.x, center.y + ny * radii.y, center.z + nz * radii.z);
            v.position = current_.transform_point(local);
            const math::Vec3 local_n(nx / std::max(radii.x, 1e-4f), ny / std::max(radii.y, 1e-4f),
                                     nz / std::max(radii.z, 1e-4f));
            v.normal = current_.transform_dir(local_n).normalized();
            v.uv = {static_cast<f32>(s) / segments, static_cast<f32>(r) / rings};
            v.color = color;
            mesh.vertices.push_back(v);
        }
    }
    for (u32 r = 0; r < rings; ++r) {
        for (u32 s = 0; s < segments; ++s) {
            const u32 i00 = base + r * (segments + 1) + s;
            const u32 i10 = i00 + 1;
            const u32 i01 = i00 + (segments + 1);
            const u32 i11 = i01 + 1;
            // At theta=0, point=(+x,..); increasing theta -> +z, increasing phi -> -y. Z x (-Y) = +X outward.
            mesh.indices.push_back(i00); mesh.indices.push_back(i10); mesh.indices.push_back(i11);
            mesh.indices.push_back(i00); mesh.indices.push_back(i11); mesh.indices.push_back(i01);
        }
    }
}

void ModelBuilder::ramp(const math::Vec3& base_center, const math::Vec3& half,
                        const math::Vec3& color) {
    const f32 y0 = base_center.y, y1 = base_center.y + half.y * 2.0f;
    const f32 x0 = base_center.x - half.x, x1 = base_center.x + half.x;
    const f32 z0 = base_center.z - half.z, z1 = base_center.z + half.z;
    // Sloped top face (rises toward +Z).
    quad_uv({x0, y0, z0}, {x0, y1, z1}, {x1, y1, z1}, {x1, y0, z0}, color,
            {0, 0}, {0, 1}, {1, 1}, {1, 0});
    // Back vertical face (+Z).
    quad({x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}, color * 0.8f);
    // Left / right triangular cheeks.
    tri({x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, color * 0.9f);
    tri({x1, y0, z1}, {x1, y0, z0}, {x1, y1, z1}, color * 0.9f);
    // Bottom.
    quad({x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}, color * 0.5f);
}

void ModelBuilder::torus(const math::Vec3& center, f32 major_r, f32 minor_r,
                         u32 major_seg, u32 minor_seg, const math::Vec3& color) {
    major_seg = std::max(6u, major_seg);
    minor_seg = std::max(4u, minor_seg);
    const u32 base = static_cast<u32>(mesh.vertices.size());
    for (u32 i = 0; i <= major_seg; ++i) {
        const f32 u = 2.0f * PI * static_cast<f32>(i) / major_seg;
        for (u32 j = 0; j <= minor_seg; ++j) {
            const f32 v = 2.0f * PI * static_cast<f32>(j) / minor_seg;
            const f32 cx = std::cos(u), sz = std::sin(u), cv = std::cos(v), sv = std::sin(v);
            const math::Vec3 local(center.x + (major_r + minor_r * cv) * cx,
                                   center.y + minor_r * sv,
                                   center.z + (major_r + minor_r * cv) * sz);
            Vertex vert;
            vert.position = current_.transform_point(local);
            vert.normal = current_.transform_dir({cx * cv, sv, sz * cv}).normalized();
            vert.uv = {static_cast<f32>(i) / major_seg, static_cast<f32>(j) / minor_seg};
            vert.color = color;
            mesh.vertices.push_back(vert);
        }
    }
    for (u32 i = 0; i < major_seg; ++i)
        for (u32 j = 0; j < minor_seg; ++j) {
            const u32 a = base + i * (minor_seg + 1) + j;
            const u32 b = a + 1, c = a + (minor_seg + 1), d = c + 1;
            mesh.indices.push_back(a); mesh.indices.push_back(b); mesh.indices.push_back(d);
            mesh.indices.push_back(a); mesh.indices.push_back(d); mesh.indices.push_back(c);
        }
}

GlbMesh ModelBuilder::finish() const {
    GlbMesh out;
    out.mesh = mesh;
    out.material = material;
    out.name = name;
    out.base_color_texture = base_color_texture;
    out.emissive_texture = emissive_texture;
    out.normal_texture = normal_texture;
    out.normal_scale = normal_scale;
    return out;
}

void finalize_glb_document(GlbDocument& doc) {
    u32 v = 0, t = 0, mats = 0;
    for (const auto& m : doc.meshes) {
        v += static_cast<u32>(m.mesh.vertices.size());
        t += static_cast<u32>(m.mesh.indices.size() / 3);
        mats = std::max(mats, 1u);
        for (const auto& vert : m.mesh.vertices) {
            const math::Vec3 q = vert.position;
            if (!doc.has_bounds) { doc.bounds_min = doc.bounds_max = q; doc.has_bounds = true; }
            doc.bounds_min = {std::min(doc.bounds_min.x, q.x), std::min(doc.bounds_min.y, q.y), std::min(doc.bounds_min.z, q.z)};
            doc.bounds_max = {std::max(doc.bounds_max.x, q.x), std::max(doc.bounds_max.y, q.y), std::max(doc.bounds_max.z, q.z)};
        }
    }
    doc.vertex_count = v;
    doc.triangle_count = t;
    doc.mesh_count = static_cast<u32>(doc.meshes.size());
    doc.material_count = mats;
    doc.node_count = doc.mesh_count;
    doc.scene_count = 1;
}

math::Vec3 default_vehicle_dimensions(VehicleArchetype kind) {
    switch (kind) {
        case VehicleArchetype::Super:  return {4.7f, 2.08f, 1.18f};
        case VehicleArchetype::Muscle: return {4.85f, 2.0f, 1.32f};
        case VehicleArchetype::Police: return {4.85f, 2.02f, 1.48f};
        case VehicleArchetype::Taxi:   return {4.75f, 1.98f, 1.62f};
        case VehicleArchetype::SUV:    return {4.95f, 2.12f, 1.86f};
        case VehicleArchetype::Van:    return {5.2f, 2.10f, 2.20f};
        case VehicleArchetype::Truck:  return {9.2f, 2.50f, 3.45f};
        case VehicleArchetype::Sports:
        default:                       return {4.6f, 1.98f, 1.30f};
    }
}

// ---- Vehicles -------------------------------------------------------------------

GlbDocument create_city_vehicle(VehicleArchetype kind, const math::Vec3& paint, bool embed_textures) {
    GlbDocument doc;
    doc.generator = "NEON Engine - City Vehicle Modeler";
    const math::Vec3 dims = default_vehicle_dimensions(kind);
    const f32 L = dims.x * 0.5f;     // half length
    const f32 W = dims.y * 0.5f;     // half width
    const f32 y_base = 0.32f;        // chassis floor clearance

    struct Spec { f32 belt_y, roof_y, hood_z0, hood_z1, cab_z_rear, cab_z_front, wheel_r, wheel_w, track, fz, rz; };
    Spec s{};
    switch (kind) {
        case VehicleArchetype::Super:  s = {0.74f, 1.12f, 0.85f, 2.05f, -1.35f, 0.65f, 0.36f, 0.32f, W - 0.06f, 1.42f, -1.38f}; break;
        case VehicleArchetype::Muscle: s = {0.88f, 1.30f, 0.80f, 2.15f, -1.25f, 0.75f, 0.38f, 0.30f, W - 0.06f, 1.48f, -1.40f}; break;
        case VehicleArchetype::SUV:    s = {1.02f, 1.84f, 1.00f, 2.10f, -2.00f, 0.85f, 0.44f, 0.33f, W - 0.05f, 1.52f, -1.45f}; break;
        case VehicleArchetype::Van:    s = {1.02f, 2.12f, 1.00f, 2.15f, -2.25f, 1.00f, 0.42f, 0.30f, W - 0.05f, 1.60f, -1.50f}; break;
        case VehicleArchetype::Truck:  s = {1.25f, 2.95f, 1.25f, 3.80f, -0.55f, 1.05f, 0.54f, 0.38f, W - 0.10f, 2.65f, -1.60f}; break;
        default:                       s = {0.82f, 1.34f, 0.85f, 2.05f, -1.25f, 0.70f, 0.36f, 0.28f, W - 0.05f, 1.44f, -1.38f}; break;
    }
    if (kind == VehicleArchetype::Truck) {
        // Semi tractor + long box trailer.
        {
            ModelBuilder b; b.name = "Body_Paint";
            b.material = Material{paint, 0.32f, 0.55f, math::Vec3(0, 0, 0)};
            if (embed_textures) {
                b.base_color_texture = make_texture(TexStyle::CarPaintFlake, 128, 3);
            }
            // Tractor cab + hood
            b.box({0, 0.95f, 2.5f}, {W, 0.55f, 1.35f});
            b.box({0, 2.05f, 2.05f}, {W * 0.96f, 0.95f, 0.85f});
            // Trailer box (white/light silver) separated below.
            doc.meshes.push_back(b.finish());
        }
        {
            ModelBuilder b; b.name = "Trailer_Box";
            b.material = Material{math::Vec3(0.82f, 0.84f, 0.88f), 0.48f, 0.25f, math::Vec3(0, 0, 0)};
            if (embed_textures) {
                b.base_color_texture = make_texture(TexStyle::ContainerTeal, 128, 9);
                b.normal_texture = make_normal_texture(TexStyle::ContainerRed, 128, 1.6f, 9);
            }
            b.box({0, 2.10f, -2.55f}, {W * 1.04f, 1.32f, 3.95f});
            doc.meshes.push_back(b.finish());
        }
        {
            ModelBuilder b; b.name = "Glass";
            b.material = Material{math::Vec3(0.05f, 0.08f, 0.12f), 0.08f, 0.35f, math::Vec3(0, 0, 0)};
            b.box({0, 2.35f, 2.91f}, {W * 0.84f, 0.46f, 0.03f});
            b.box({W * 0.96f, 2.35f, 2.15f}, {0.02f, 0.40f, 0.55f});
            b.box({-W * 0.96f, 2.35f, 2.15f}, {0.02f, 0.40f, 0.55f});
            doc.meshes.push_back(b.finish());
        }
        {
            ModelBuilder b; b.name = "Chrome";
            b.material = Material{math::Vec3(0.82f, 0.84f, 0.88f), 0.18f, 0.92f, math::Vec3(0, 0, 0)};
            b.box({0, 1.10f, 3.86f}, {W * 0.72f, 0.48f, 0.04f}); // grille
            b.box({0, 0.55f, 3.88f}, {W, 0.16f, 0.08f});          // bumper
            b.cylinder({W + 0.04f, 1.2f, 0.9f}, {W + 0.04f, 3.35f, 0.9f}, 0.10f, 0.10f, 10); // exhaust stacks
            b.cylinder({-W - 0.04f, 1.2f, 0.9f}, {-W - 0.04f, 3.35f, 0.9f}, 0.10f, 0.10f, 10);
            b.box({0, 1.02f, -2.55f}, {W * 0.8f, 0.10f, 3.8f}); // chassis frame rail
            doc.meshes.push_back(b.finish());
        }
        add_wheels(doc, s.track, s.fz, s.rz, s.wheel_r, s.wheel_w, 2, 2.6f);
        {
            ModelBuilder b; b.name = "Headlights";
            b.material = Material{math::Vec3(0.9f, 0.96f, 1.0f), 0.1f, 0, math::Vec3(3.4f, 3.6f, 4.0f)};
            b.box({W * 0.82f, 0.85f, 3.88f}, {0.18f, 0.14f, 0.04f});
            b.box({-W * 0.82f, 0.85f, 3.88f}, {0.18f, 0.14f, 0.04f});
            doc.meshes.push_back(b.finish());
        }
        {
            ModelBuilder b; b.name = "Taillights";
            b.material = Material{math::Vec3(1, 0.1f, 0.1f), 0.2f, 0, math::Vec3(2.4f, 0.08f, 0.1f)};
            b.box({W * 0.85f, 0.85f, -6.48f}, {0.22f, 0.12f, 0.04f});
            b.box({-W * 0.85f, 0.85f, -6.48f}, {0.22f, 0.12f, 0.04f});
            doc.meshes.push_back(b.finish());
        }
        finalize_glb_document(doc);
        return doc;
    }

    // ---- Passenger vehicles (Sports, Super, Muscle, Police, Taxi, SUV, Van) ----
    const f32 belt = s.belt_y;
    // 1. Painted sculpted body
    {
        ModelBuilder b; b.name = "Body_Paint";
        b.material = Material{paint, kind == VehicleArchetype::Super ? 0.20f : 0.28f, 0.62f, math::Vec3(0, 0, 0)};
        if (embed_textures) b.base_color_texture = make_texture(TexStyle::CarPaintFlake, 128, 11);
        // Main lower body
        b.frustum({0, y_base, 0}, {W, 0, L - 0.04f}, {0, belt, 0.04f}, {W, 0, L}, math::Vec3(1, 1, 1));
        // Sculpted sloped hood (front wedge)
        const f32 hood_top_y = kind == VehicleArchetype::Super ? belt - 0.10f : belt + 0.03f;
        b.frustum({0, belt - 0.05f, (s.hood_z0 + s.hood_z1) * 0.5f}, {W * 0.94f, 0, (s.hood_z1 - s.hood_z0) * 0.5f},
                  {0, hood_top_y, (s.hood_z0 + s.hood_z1) * 0.5f + 0.15f}, {W * 0.88f, 0, (s.hood_z1 - s.hood_z0) * 0.44f});
        // Rear deck lid
        b.frustum({0, belt - 0.04f, (-L + s.cab_z_rear) * 0.5f}, {W * 0.96f, 0, (-s.cab_z_rear - L) * -0.5f},
                  {0, belt + 0.02f, (s.cab_z_rear - L) * 0.5f}, {W * 0.90f, 0, (L + s.cab_z_rear) * 0.45f});
        // Roof cap (body-coloured pillars connect to Glass below)
        if (kind == VehicleArchetype::SUV || kind == VehicleArchetype::Van) {
            b.frustum({0, belt, -0.58f}, {W * 0.97f, 0, (s.hood_z0 - (-L)) * 0.48f},
                      {0, s.roof_y, -0.58f}, {W * 0.92f, 0, (s.hood_z0 - (-L)) * 0.44f});
        }
        // Fender flares / wide arches (Super & Muscle)
        if (kind == VehicleArchetype::Super || kind == VehicleArchetype::Muscle || kind == VehicleArchetype::SUV) {
            for (f32 sx : {-1.0f, 1.0f}) {
                b.box({sx * (W - 0.02f), s.wheel_r + 0.14f, s.fz}, {0.06f, 0.18f, s.wheel_r + 0.14f});
                b.box({sx * (W - 0.02f), s.wheel_r + 0.14f, s.rz}, {0.06f, 0.18f, s.wheel_r + 0.14f});
            }
        }
        paint_vertex_mul(b, math::Vec3(1, 1, 1));
        doc.meshes.push_back(b.finish());
    }

    // 2. Glass cabin (frustum tapering inward toward roof)
    {
        ModelBuilder b; b.name = "Glass";
        b.material = Material{math::Vec3(0.035f, 0.055f, 0.085f), 0.06f, 0.45f, math::Vec3(0, 0, 0)};
        const f32 cab_cz = kind == VehicleArchetype::SUV || kind == VehicleArchetype::Van ? -0.58f : (s.cab_z_front + s.cab_z_rear) * 0.5f;
        const f32 cab_hz = kind == VehicleArchetype::SUV || kind == VehicleArchetype::Van
            ? (s.hood_z0 - (-L)) * 0.45f : (s.cab_z_front - s.cab_z_rear) * 0.5f;
        b.frustum({0, belt + 0.01f, cab_cz}, {W * 0.90f, 0, cab_hz},
                  {0, s.roof_y - 0.02f, cab_cz - 0.06f}, {W * 0.72f, 0, cab_hz * 0.64f});
        doc.meshes.push_back(b.finish());
    }

    // 3. Carbon / black trim: bumpers, grille, spoilers, skirts, mirrors, pillars, exhaust pipes, roof bars
    {
        ModelBuilder b; b.name = "Trim";
        b.material = Material{math::Vec3(0.06f, 0.065f, 0.075f), 0.45f, 0.25f, math::Vec3(0, 0, 0)};
        if (embed_textures) b.base_color_texture = make_texture(TexStyle::CarbonWeave, 64, 5);
        b.box({0, y_base + 0.10f, L + 0.01f}, {W * 0.98f, 0.11f, 0.06f});   // front bumper
        b.box({0, y_base + 0.12f, -L - 0.01f}, {W * 0.98f, 0.12f, 0.06f});  // rear bumper
        b.box({0, belt - 0.14f, L + 0.055f}, {W * 0.48f, 0.11f, 0.02f});    // front grille
        b.box({0, y_base + 0.02f, L + 0.07f}, {W * 1.02f, 0.035f, 0.12f});  // front splitter
        for (f32 sx : {-1.0f, 1.0f}) {
            b.box({sx * (W + 0.01f), y_base + 0.04f, 0}, {0.03f, 0.05f, L * 0.62f}); // side skirts
            b.box({sx * (W + 0.08f), belt + 0.16f, s.cab_z_front - 0.08f}, {0.09f, 0.045f, 0.07f}); // mirrors
            // C-pillars (connect glass roof back edge to body)
            b.push();
            b.translate({sx * W * 0.80f, (belt + s.roof_y) * 0.5f, (s.cab_z_rear + (s.roof_y - belt) * -0.35f)});
            b.rotate_x(-0.35f);
            b.box({0, 0, 0}, {0.06f, (s.roof_y - belt) * 0.52f, 0.05f});
            b.pop();
        }
        // A-pillars
        for (f32 sx : {-1.0f, 1.0f}) {
            b.push();
            b.translate({sx * W * 0.80f, (belt + s.roof_y) * 0.5f, s.cab_z_front - (s.cab_z_front - (s.cab_z_front - 0.35f)) * 0.3f});
            b.rotate_x(0.38f);
            b.box({0, 0, 0}, {0.035f, (s.roof_y - belt) * 0.52f, 0.035f});
            b.pop();
        }
        // Exhaust tailpipes
        for (f32 sx : kind == VehicleArchetype::Super ? std::vector<f32>{-0.24f, -0.12f, 0.12f, 0.24f}
                                                      : std::vector<f32>{-W * 0.65f, W * 0.65f}) {
            b.cylinder({sx, y_base + 0.08f, -L - 0.02f}, {sx, y_base + 0.08f, -L - 0.16f}, 0.055f, 0.055f, 10);
        }
        // Spoiler
        if (kind == VehicleArchetype::Super || kind == VehicleArchetype::Sports || kind == VehicleArchetype::Muscle) {
            const f32 wy = belt + (kind == VehicleArchetype::Super ? 0.34f : 0.14f);
            b.box({0, wy, -L + 0.10f}, {W * 0.96f, 0.03f, 0.20f});
            for (f32 sx : {-0.58f, 0.58f})
                b.box({sx * W, wy - 0.10f, -L + 0.12f}, {0.025f, 0.10f, 0.06f});
        }
        if (kind == VehicleArchetype::SUV || kind == VehicleArchetype::Van) {
            for (f32 sx : {-1.0f, 1.0f})
                b.box({sx * W * 0.78f, s.roof_y + 0.03f, -0.55f}, {0.03f, 0.025f, (L - 0.5f)});
        }
        if (kind == VehicleArchetype::Muscle) {
            // Hood scoop
            b.box({0, belt + 0.07f, (s.hood_z0 + s.hood_z1) * 0.5f + 0.2f}, {0.30f, 0.045f, 0.42f});
        }
        if (kind == VehicleArchetype::Police) {
            // Push bumper / bull bar
            b.box({0, 0.56f, L + 0.14f}, {W * 0.72f, 0.045f, 0.04f});
            b.box({0, 0.78f, L + 0.14f}, {W * 0.72f, 0.045f, 0.04f});
            for (f32 sx : {-W * 0.55f, W * 0.55f})
                b.box({sx, 0.67f, L + 0.14f}, {0.04f, 0.15f, 0.04f});
            // Roof lightbar bridge
            b.box({0, s.roof_y + 0.02f, cab_cz_police(s.cab_z_front, s.cab_z_rear)}, {0.58f, 0.025f, 0.14f});
            // Spotlights near mirrors
            for (f32 sx : {-1.0f, 1.0f})
                b.sphere({sx * (W + 0.05f), belt + 0.26f, s.cab_z_front + 0.04f}, 0.07f, 10, 6);
        }
        doc.meshes.push_back(b.finish());
    }

    // 4. Wheels
    add_wheels(doc, s.track, s.fz, s.rz, s.wheel_r, s.wheel_w, 0);

    // 5. Headlights, Taillights, Underglow
    {
        ModelBuilder b; b.name = "Headlights";
        b.material = Material{math::Vec3(0.92f, 0.97f, 1.0f), 0.1f, 0, math::Vec3(3.2f, 3.5f, 4.0f)};
        for (f32 sx : {-1.0f, 1.0f}) {
            if (kind == VehicleArchetype::Super) {
                b.push(); b.translate({sx * W * 0.70f, belt - 0.05f, L - 0.10f}); b.rotate_x(0.35f); b.rotate_y(sx * -0.2f);
                b.box({0, 0, 0}, {0.20f, 0.025f, 0.07f}); b.pop();
            } else {
                b.box({sx * W * 0.70f, belt - 0.09f, L + 0.035f}, {0.19f, 0.065f, 0.025f});
            }
        }
        doc.meshes.push_back(b.finish());
    }
    {
        ModelBuilder b; b.name = "Taillights";
        b.material = Material{math::Vec3(1.0f, 0.08f, 0.10f), 0.2f, 0, math::Vec3(2.4f, 0.10f, 0.12f)};
        b.box({0, belt - 0.07f, -L - 0.035f}, {W * 0.84f, 0.045f, 0.025f}); // full-width LED bar
        doc.meshes.push_back(b.finish());
    }
    if (kind == VehicleArchetype::Super || kind == VehicleArchetype::Sports || kind == VehicleArchetype::Police) {
        ModelBuilder b; b.name = "Underglow";
        const math::Vec3 neon = kind == VehicleArchetype::Police ? math::Vec3(0.1f, 0.4f, 1.0f)
                              : kind == VehicleArchetype::Super ? math::Vec3(0.15f, 0.95f, 1.0f)
                                                               : math::Vec3(0.85f, 0.15f, 1.0f);
        b.material = Material{neon, 0.3f, 0, neon * 1.6f};
        for (f32 sx : {-1.0f, 1.0f})
            b.box({sx * (W - 0.04f), y_base - 0.01f, 0}, {0.02f, 0.015f, L * 0.72f});
        doc.meshes.push_back(b.finish());
    }

    // 6. Special livery & role attachments
    if (kind == VehicleArchetype::Police) {
        // Door livery panels with POLICE stencil texture
        ModelBuilder doors; doors.name = "Livery";
        doors.material = Material{math::Vec3(1, 1, 1), 0.28f, 0.4f, math::Vec3(0, 0, 0)};
        if (embed_textures) doors.base_color_texture = make_texture(TexStyle::PoliceLivery, 256, 5);
        for (f32 sx : {-1.0f, 1.0f}) {
            const f32 x = sx * (W + 0.012f);
            // Outward-facing quad on each side (note UV x flip on left so text reads left-to-right)
            if (sx > 0)
                doors.quad_uv({x, 0.36f, -0.85f}, {x, 0.36f, 0.85f}, {x, 0.78f, 0.85f}, {x, 0.78f, -0.85f},
                              {1, 1, 1}, {0, 1}, {1, 1}, {1, 0}, {0, 0});
            else
                doors.quad_uv({x, 0.36f, 0.85f}, {x, 0.36f, -0.85f}, {x, 0.78f, -0.85f}, {x, 0.78f, 0.85f},
                              {1, 1, 1}, {0, 1}, {1, 1}, {1, 0}, {0, 0});
        }
        doc.meshes.push_back(doors.finish());

        ModelBuilder red; red.name = "Lightbar_Red";
        red.material = Material{math::Vec3(1, 0.06f, 0.08f), 0.15f, 0, math::Vec3(4.0f, 0.15f, 0.2f)};
        red.box({0.30f, s.roof_y + 0.09f, cab_cz_police(s.cab_z_front, s.cab_z_rear)}, {0.26f, 0.06f, 0.12f});
        doc.meshes.push_back(red.finish());

        ModelBuilder blue; blue.name = "Lightbar_Blue";
        blue.material = Material{math::Vec3(0.06f, 0.25f, 1.0f), 0.15f, 0, math::Vec3(0.15f, 0.5f, 4.2f)};
        blue.box({-0.30f, s.roof_y + 0.09f, cab_cz_police(s.cab_z_front, s.cab_z_rear)}, {0.26f, 0.06f, 0.12f});
        doc.meshes.push_back(blue.finish());
    } else if (kind == VehicleArchetype::Taxi) {
        ModelBuilder doors; doors.name = "Livery";
        doors.material = Material{math::Vec3(1, 1, 1), 0.3f, 0.3f, math::Vec3(0, 0, 0)};
        if (embed_textures) doors.base_color_texture = make_texture(TexStyle::TaxiLivery, 256, 5);
        for (f32 sx : {-1.0f, 1.0f}) {
            const f32 x = sx * (W + 0.012f);
            if (sx > 0)
                doors.quad_uv({x, 0.36f, -0.85f}, {x, 0.36f, 0.85f}, {x, 0.78f, 0.85f}, {x, 0.78f, -0.85f},
                              {1, 1, 1}, {0, 1}, {1, 1}, {1, 0}, {0, 0});
            else
                doors.quad_uv({x, 0.36f, 0.85f}, {x, 0.36f, -0.85f}, {x, 0.78f, -0.85f}, {x, 0.78f, 0.85f},
                              {1, 1, 1}, {0, 1}, {1, 1}, {1, 0}, {0, 0});
        }
        doc.meshes.push_back(doors.finish());

        ModelBuilder sign; sign.name = "TaxiSign";
        sign.material = Material{math::Vec3(1.0f, 0.85f, 0.2f), 0.2f, 0, math::Vec3(2.2f, 1.7f, 0.35f)};
        sign.box({0, s.roof_y + 0.11f, -0.1f}, {0.34f, 0.10f, 0.14f});
        doc.meshes.push_back(sign.finish());
    } else if (kind == VehicleArchetype::Muscle) {
        // Dual racing stripes on hood & roof
        ModelBuilder stripes; stripes.name = "Stripes";
        stripes.material = Material{math::Vec3(0.06f, 0.06f, 0.07f), 0.35f, 0.3f, math::Vec3(0, 0, 0)};
        for (f32 sx : {-0.16f, 0.16f})
            stripes.box({sx, belt + 0.045f, (s.hood_z0 + s.hood_z1) * 0.5f + 0.15f}, {0.06f, 0.006f, (s.hood_z1 - s.hood_z0) * 0.44f});
        doc.meshes.push_back(stripes.finish());
    }

    finalize_glb_document(doc);
    return doc;
}


// ---- Characters ---------------------------------------------------------------

GlbDocument create_city_character(const math::Vec3& shirt, const math::Vec3& pants,
                                  const math::Vec3& skin, const math::Vec3& hair, bool police) {
    GlbDocument doc;
    doc.generator = "NEON Engine - Character Modeler";
    const math::Vec3 shirt_c = police ? math::Vec3(0.07f, 0.12f, 0.28f) : shirt;
    const math::Vec3 pants_c = police ? math::Vec3(0.06f, 0.07f, 0.12f) : pants;

    // Torso (pivot for whole body is origin at feet; chest from y=0.92 to y=1.48)
    {
        ModelBuilder b; b.name = "Torso";
        b.material = Material{shirt_c, 0.62f, 0.05f, math::Vec3(0, 0, 0)};
        b.frustum({0, 0.90f, 0}, {0.175f, 0, 0.105f}, {0, 1.46f, 0}, {0.235f, 0, 0.125f});
        // Belt + buckle + collar + chest badge
        ModelBuilder trim; trim.name = "ClothDetail";
        trim.material = Material{math::Vec3(0.08f, 0.08f, 0.09f), 0.6f, 0.1f, math::Vec3(0, 0, 0)};
        trim.box({0, 0.93f, 0}, {0.18f, 0.03f, 0.108f});
        if (police) {
            ModelBuilder badge; badge.name = "Badge";
            badge.material = Material{math::Vec3(0.95f, 0.78f, 0.2f), 0.25f, 0.85f, math::Vec3(0.2f, 0.15f, 0.02f)};
            badge.box({0.11f, 1.30f, 0.122f}, {0.025f, 0.03f, 0.01f});
            doc.meshes.push_back(badge.finish());
        }
        doc.meshes.push_back(b.finish());
        doc.meshes.push_back(trim.finish());
    }
    // Head (hair cap, face, nose, sunglasses/eyes)
    {
        ModelBuilder b; b.name = "Head";
        b.material = Material{skin, 0.68f, 0.0f, math::Vec3(0, 0, 0)};
        b.ellipsoid({0, 1.65f, 0}, {0.115f, 0.135f, 0.12f}, 16, 10);
        b.box({0, 1.63f, 0.118f}, {0.018f, 0.028f, 0.018f}); // nose
        b.cylinder({0, 1.44f, 0}, {0, 1.56f, 0}, 0.06f, 0.06f, 10); // neck
        doc.meshes.push_back(b.finish());

        ModelBuilder h; h.name = "Hair";
        h.material = Material{police ? shirt_c : hair, 0.72f, 0.0f, math::Vec3(0, 0, 0)};
        h.push();
        h.translate({0, 1.71f, -0.012f});
        h.scale({1.0f, 0.62f, 1.04f});
        h.sphere({0, 0, 0}, 0.122f, 16, 8);
        h.pop();
        if (police) {
            h.box({0, 1.77f, 0.09f}, {0.11f, 0.015f, 0.08f}); // cap brim
            h.box({0, 1.76f, 0.0f}, {0.115f, 0.05f, 0.11f});   // cap crown
        }
        // Sunglasses / eye band
        h.box({0, 1.665f, 0.108f}, {0.088f, 0.022f, 0.018f});
        doc.meshes.push_back(h.finish());
    }
    // Arms: pivot = top-centre of bbox = (±0.27, 1.44, 0)
    for (f32 sx : {1.0f, -1.0f}) {
        ModelBuilder a; a.name = sx > 0 ? "Arm_L" : "Arm_R";
        a.material = Material{shirt_c, 0.62f, 0.05f, math::Vec3(0, 0, 0)};
        const f32 ax = sx * 0.275f;
        a.cylinder({ax, 1.44f, 0}, {ax, 1.15f, 0}, 0.068f, 0.058f, 12); // sleeve
        // Forearm & hand in separate submesh so material is skin
        ModelBuilder f; f.name = sx > 0 ? "Forearm_L" : "Forearm_R";
        f.material = Material{skin, 0.68f, 0.0f, math::Vec3(0, 0, 0)};
        f.cylinder({ax, 1.15f, 0}, {ax, 0.86f, 0}, 0.052f, 0.042f, 12);
        f.sphere({ax, 0.85f, 0}, 0.048f, 10, 6);
        doc.meshes.push_back(a.finish());
        doc.meshes.push_back(f.finish());
    }
    // Legs: pivot = top-centre of bbox = (±0.10, 0.90, 0)
    for (f32 sx : {1.0f, -1.0f}) {
        ModelBuilder l; l.name = sx > 0 ? "Leg_L" : "Leg_R";
        l.material = Material{pants_c, 0.72f, 0.02f, math::Vec3(0, 0, 0)};
        const f32 lx = sx * 0.10f;
        l.cylinder({lx, 0.90f, 0}, {lx, 0.48f, 0}, 0.082f, 0.068f, 12);
        l.cylinder({lx, 0.48f, 0}, {lx, 0.08f, 0}, 0.068f, 0.055f, 12);
        // Shoe box with toe forward (+Z) - bbox top stays at 0.90 (shoe bottom 0.0)
        l.box({lx, 0.045f, 0.045f}, {0.062f, 0.045f, 0.115f}, math::Vec3(1, 1, 1));
        doc.meshes.push_back(l.finish());
    }
    finalize_glb_document(doc);
    return doc;
}

// ---- Props ------------------------------------------------------------------------

GlbDocument create_palm_tree(u32 seed) {
    GlbDocument doc;
    doc.generator = "NEON Engine - Palm Tree";
    ModelBuilder trunk; trunk.name = "Trunk";
    trunk.material = Material{math::Vec3(0.36f, 0.27f, 0.18f), 0.88f, 0, math::Vec3(0, 0, 0)};
    const f32 lean = 0.16f * (seed % 3 == 0 ? -1.0f : 1.0f);
    const u32 segs = 9;
    const f32 h = 7.5f;
    for (u32 i = 0; i < segs; ++i) {
        const f32 t0 = static_cast<f32>(i) / segs, t1 = static_cast<f32>(i + 1) / segs;
        const f32 y0 = t0 * h, y1 = t1 * h;
        const f32 x0 = lean * y0 * y0 * 0.06f, x1 = lean * y1 * y1 * 0.06f;
        trunk.cylinder({x0, y0 - 0.05f, 0}, {x1, y1, 0}, 0.30f * (1.0f - 0.45f * t0),
                       0.30f * (1.0f - 0.45f * t1), 10, math::Vec3(1 - 0.2f * t1, 1 - 0.2f * t1, 1));
    }
    trunk.base_color_texture = make_texture(TexStyle::WoodPlanks, 64, seed);
    doc.meshes.push_back(trunk.finish());

    ModelBuilder fronds; fronds.name = "Fronds";
    fronds.material = Material{math::Vec3(0.14f, 0.40f, 0.10f), 0.68f, 0, math::Vec3(0, 0, 0)};
    fronds.mesh.double_sided = true;
    const f32 topx = lean * h * h * 0.06f;
    const int nf = 12;
    for (int i = 0; i < nf; ++i) {
        const f32 a = 2.0f * PI * i / nf + (seed % 7) * 0.2f;
        const math::Vec3 dir(std::sin(a), 0, std::cos(a));
        const math::Vec3 side = math::cross(math::Vec3(0, 1, 0), dir).normalized();
        math::Vec3 prev_l, prev_r;
        for (int s = 0; s < 6; ++s) {
            const f32 t0 = static_cast<f32>(s) / 6.0f, t1 = static_cast<f32>(s + 1) / 6.0f;
            auto point = [&](f32 t) {
                const f32 reach = 4.2f * t;
                const f32 rise = 1.3f * std::sin(t * PI * 0.85f) - 2.0f * t * t;
                return math::Vec3(topx + dir.x * reach, h - 0.1f + rise, dir.z * reach);
            };
            const math::Vec3 c0 = point(t0), c1 = point(t1);
            const f32 w0 = 0.55f * std::sin((t0 + 0.08f) * PI), w1 = 0.55f * std::sin((t1 + 0.08f) * PI);
            const math::Vec3 l0 = c0 - side * w0, r0 = c0 + side * w0;
            const math::Vec3 l1 = c1 - side * w1, r1 = c1 + side * w1;
            fronds.quad(l0, l1, c1, c0, {0.85f, 1.0f, 0.8f});
            fronds.quad(c0, c1, r1, r0, {0.92f, 1.0f, 0.88f});
        }
    }
    // Coconuts
    for (int c = 0; c < 4; ++c) {
        const f32 a = c * 1.57f + 0.3f;
        fronds.sphere({topx + std::cos(a) * 0.28f, h - 0.32f, std::sin(a) * 0.28f}, 0.15f, 8, 6, {0.55f, 0.38f, 0.18f});
    }
    doc.meshes.push_back(fronds.finish());
    finalize_glb_document(doc);
    return doc;
}

GlbDocument create_park_tree(u32 seed) {
    GlbDocument doc;
    doc.generator = "NEON Engine - Park Tree";
    ModelBuilder trunk; trunk.name = "Trunk";
    trunk.material = Material{math::Vec3(0.28f, 0.20f, 0.13f), 0.9f, 0, math::Vec3(0, 0, 0)};
    trunk.cylinder({0, -0.05f, 0}, {0, 3.4f, 0}, 0.34f, 0.22f, 10);
    trunk.cylinder({0, 2.4f, 0}, {0.9f, 3.9f, 0.4f}, 0.16f, 0.10f, 8);
    trunk.cylinder({0, 2.4f, 0}, {-0.8f, 3.8f, -0.5f}, 0.16f, 0.10f, 8);
    doc.meshes.push_back(trunk.finish());

    ModelBuilder leaf; leaf.name = "Foliage";
    leaf.material = Material{math::Vec3(0.14f, 0.36f, 0.11f), 0.78f, 0, math::Vec3(0, 0, 0)};
    const math::Vec3 blobs[5] = {{0, 4.9f, 0}, {1.3f, 4.2f, 0.6f}, {-1.2f, 4.3f, -0.5f}, {0.4f, 4.1f, -1.2f}, {-0.3f, 5.6f, 0.3f}};
    const f32 rads[5] = {2.1f, 1.65f, 1.6f, 1.5f, 1.5f};
    for (int i = 0; i < 5; ++i) {
        const f32 g = 0.9f + 0.2f * (((seed + i * 13) % 10) / 10.0f);
        leaf.sphere(blobs[i], rads[i] * (0.9f + 0.04f * (seed % 5)), 14, 10, {0.8f * g, g, 0.85f});
    }
    doc.meshes.push_back(leaf.finish());
    finalize_glb_document(doc);
    return doc;
}

GlbDocument create_street_lamp() {
    GlbDocument doc;
    doc.generator = "NEON Engine - Street Lamp";
    ModelBuilder pole; pole.name = "Pole";
    pole.material = Material{math::Vec3(0.20f, 0.22f, 0.26f), 0.38f, 0.8f, math::Vec3(0, 0, 0)};
    pole.cylinder({0, 0, 0}, {0, 6.4f, 0}, 0.11f, 0.075f, 10);
    pole.box({0, 0.25f, 0}, {0.18f, 0.25f, 0.18f});
    pole.cylinder({0, 6.35f, 0}, {0, 6.8f, 0.0f}, 0.065f, 0.065f, 8);
    pole.box({0, 6.75f, 0.65f}, {0.045f, 0.045f, 0.68f}); // horizontal arm
    pole.box({0, 6.68f, 1.25f}, {0.24f, 0.07f, 0.34f});   // luminaire housing
    doc.meshes.push_back(pole.finish());

    ModelBuilder bulb; bulb.name = "LampGlow";
    bulb.material = Material{math::Vec3(1.0f, 0.84f, 0.58f), 0.2f, 0, math::Vec3(3.2f, 2.6f, 1.6f)};
    bulb.box({0, 6.60f, 1.25f}, {0.20f, 0.02f, 0.28f});
    doc.meshes.push_back(bulb.finish());
    finalize_glb_document(doc);
    return doc;
}

GlbDocument create_traffic_light() {
    GlbDocument doc;
    doc.generator = "NEON Engine - Traffic Light";
    ModelBuilder pole; pole.name = "Pole";
    pole.material = Material{math::Vec3(0.16f, 0.18f, 0.20f), 0.4f, 0.75f, math::Vec3(0, 0, 0)};
    pole.cylinder({0, 0, 0}, {0, 5.6f, 0}, 0.10f, 0.085f, 10);
    pole.box({1.8f, 5.4f, 0}, {1.85f, 0.055f, 0.055f}); // mast arm
    pole.box({3.1f, 4.85f, 0}, {0.22f, 0.58f, 0.20f});  // signal head
    pole.box({3.1f, 4.85f, -0.21f}, {0.26f, 0.62f, 0.03f}); // backplate
    doc.meshes.push_back(pole.finish());

    ModelBuilder red; red.name = "Signal_Red";
    red.material = Material{math::Vec3(1, 0.1f, 0.08f), 0.3f, 0, math::Vec3(3.5f, 0.15f, 0.1f)};
    red.box({3.1f, 5.18f, 0.20f}, {0.13f, 0.12f, 0.02f});
    doc.meshes.push_back(red.finish());
    ModelBuilder amb; amb.name = "Signal_Yellow";
    amb.material = Material{math::Vec3(1, 0.7f, 0.1f), 0.3f, 0, math::Vec3(0.1f, 0.06f, 0.01f)};
    amb.box({3.1f, 4.85f, 0.20f}, {0.13f, 0.12f, 0.02f});
    doc.meshes.push_back(amb.finish());
    ModelBuilder grn; grn.name = "Signal_Green";
    grn.material = Material{math::Vec3(0.1f, 1, 0.35f), 0.3f, 0, math::Vec3(0.05f, 0.05f, 0.05f)};
    grn.box({3.1f, 4.52f, 0.20f}, {0.13f, 0.12f, 0.02f});
    doc.meshes.push_back(grn.finish());
    finalize_glb_document(doc);
    return doc;
}

GlbDocument create_neon_billboard(u32 variant) {
    GlbDocument doc;
    doc.generator = "NEON Engine - Neon Billboard";
    ModelBuilder frame; frame.name = "Frame";
    frame.material = Material{math::Vec3(0.12f, 0.13f, 0.16f), 0.4f, 0.75f, math::Vec3(0, 0, 0)};
    frame.box({-2.4f, 2.2f, 0}, {0.14f, 2.2f, 0.14f});
    frame.box({2.4f, 2.2f, 0}, {0.14f, 2.2f, 0.14f});
    frame.box({0, 5.6f, 0}, {4.4f, 1.75f, 0.16f}); // backing panel
    // Floodlight cans along top rim
    for (f32 x : {-3.0f, 0.0f, 3.0f}) {
        frame.box({x, 7.45f, 0.3f}, {0.18f, 0.12f, 0.22f});
        frame.box({x, 7.3f, 0.12f}, {0.05f, 0.12f, 0.05f});
    }
    doc.meshes.push_back(frame.finish());

    ModelBuilder art; art.name = "BillboardArt";
    art.material = Material{math::Vec3(1, 1, 1), 0.45f, 0.0f, math::Vec3(1.35f, 1.35f, 1.35f)};
    TexStyle ts = variant % 4 == 0 ? TexStyle::NeonBillboardA : variant % 4 == 1 ? TexStyle::NeonBillboardB
                : variant % 4 == 2 ? TexStyle::NeonBillboardC : TexStyle::NeonBillboardD;
    art.base_color_texture = make_texture(ts, 256, 13);
    art.emissive_texture = make_texture(ts, 256, 13);
    // Slightly in front of backing, facing +Z (bottom-left v=1 to match glTF image top at v=0)
    art.quad_uv({-4.25f, 3.9f, 0.17f}, {4.25f, 3.9f, 0.17f}, {4.25f, 7.3f, 0.17f}, {-4.25f, 7.3f, 0.17f},
                {1, 1, 1}, {0, 1}, {1, 1}, {1, 0}, {0, 0});
    doc.meshes.push_back(art.finish());
    finalize_glb_document(doc);
    return doc;
}

GlbDocument create_stunt_ramp() {
    GlbDocument doc;
    doc.generator = "NEON Engine - Stunt Ramp";
    ModelBuilder body; body.name = "RampBody";
    body.material = Material{math::Vec3(1, 1, 1), 0.55f, 0.2f, math::Vec3(0, 0, 0)};
    body.base_color_texture = make_texture(TexStyle::HazardStripes, 128, 3);
    body.ramp({0, 0, 0}, {4.0f, 2.1f, 7.0f}, math::Vec3(1, 1, 1)); // 14m long, 4.2m high
    doc.meshes.push_back(body.finish());

    ModelBuilder rails; rails.name = "RampNeon";
    rails.material = Material{math::Vec3(0.1f, 0.9f, 1.0f), 0.3f, 0, math::Vec3(0.4f, 2.8f, 3.4f)};
    for (f32 sx : {-4.0f, 4.0f}) {
        rails.push();
        rails.translate({sx, 2.15f, 0.0f});
        rails.rotate_x(-std::atan2(4.2f, 14.0f));
        rails.box({0, 0.06f, 0}, {0.08f, 0.06f, 7.2f});
        rails.pop();
    }
    doc.meshes.push_back(rails.finish());
    finalize_glb_document(doc);
    return doc;
}

GlbDocument create_street_bench() {
    GlbDocument doc;
    doc.generator = "NEON Engine - Bench";
    ModelBuilder wood; wood.name = "Wood";
    wood.material = Material{math::Vec3(1, 1, 1), 0.72f, 0, math::Vec3(0, 0, 0)};
    wood.base_color_texture = make_texture(TexStyle::WoodPlanks, 64, 4);
    for (f32 z : {-0.18f, 0.0f, 0.18f}) wood.box({0, 0.46f, z}, {0.95f, 0.025f, 0.08f});
    wood.box({0, 0.74f, -0.27f}, {0.95f, 0.18f, 0.025f});
    doc.meshes.push_back(wood.finish());
    ModelBuilder iron; iron.name = "Iron";
    iron.material = Material{math::Vec3(0.12f, 0.13f, 0.15f), 0.4f, 0.8f, math::Vec3(0, 0, 0)};
    for (f32 x : {-0.82f, 0.82f}) {
        iron.box({x, 0.22f, 0}, {0.03f, 0.22f, 0.24f});
        iron.box({x, 0.62f, -0.25f}, {0.03f, 0.28f, 0.03f});
    }
    doc.meshes.push_back(iron.finish());
    finalize_glb_document(doc);
    return doc;
}

GlbDocument create_hydrant() {
    GlbDocument doc;
    doc.generator = "NEON Engine - Hydrant";
    ModelBuilder h; h.name = "Hydrant";
    h.material = Material{math::Vec3(0.78f, 0.10f, 0.08f), 0.38f, 0.35f, math::Vec3(0, 0, 0)};
    h.cylinder({0, 0, 0}, {0, 0.72f, 0}, 0.13f, 0.12f, 12);
    h.sphere({0, 0.74f, 0}, 0.125f, 12, 6);
    h.cylinder({-0.20f, 0.52f, 0}, {0.20f, 0.52f, 0}, 0.055f, 0.055f, 8);
    h.cylinder({0, 0.50f, 0}, {0, 0.50f, 0.20f}, 0.06f, 0.06f, 8);
    doc.meshes.push_back(h.finish());
    finalize_glb_document(doc);
    return doc;
}

GlbDocument create_dumpster() {
    GlbDocument doc;
    doc.generator = "NEON Engine - Dumpster";
    ModelBuilder body; body.name = "Bin";
    body.material = Material{math::Vec3(0.10f, 0.30f, 0.14f), 0.7f, 0.3f, math::Vec3(0, 0, 0)};
    body.frustum({0, 0.12f, 0}, {0.85f, 0, 0.58f}, {0, 1.20f, 0}, {0.95f, 0, 0.66f});
    doc.meshes.push_back(body.finish());
    ModelBuilder lid; lid.name = "Lid";
    lid.material = Material{math::Vec3(0.07f, 0.08f, 0.09f), 0.6f, 0.2f, math::Vec3(0, 0, 0)};
    lid.push(); lid.translate({0, 1.23f, 0}); lid.rotate_x(0.06f);
    lid.box({0, 0, 0}, {0.98f, 0.05f, 0.68f}); lid.pop();
    doc.meshes.push_back(lid.finish());
    finalize_glb_document(doc);
    return doc;
}

GlbDocument create_bus_stop() {
    GlbDocument doc;
    doc.generator = "NEON Engine - Bus Stop";
    ModelBuilder frame; frame.name = "Frame";
    frame.material = Material{math::Vec3(0.14f, 0.16f, 0.2f), 0.35f, 0.85f, math::Vec3(0, 0, 0)};
    for (f32 x : {-2.2f, 2.2f})
        for (f32 z : {-0.9f, 0.9f}) frame.box({x, 1.3f, z}, {0.05f, 1.3f, 0.05f});
    frame.box({0, 2.65f, 0}, {2.45f, 0.06f, 1.12f});
    doc.meshes.push_back(frame.finish());
    ModelBuilder glass; glass.name = "Glass";
    glass.material = Material{math::Vec3(0.35f, 0.55f, 0.65f), 0.08f, 0.2f, math::Vec3(0, 0, 0)};
    glass.mesh.double_sided = true;
    glass.quad({-2.2f, 0.05f, -0.9f}, {2.2f, 0.05f, -0.9f}, {2.2f, 2.55f, -0.9f}, {-2.2f, 2.55f, -0.9f}, {1, 1, 1});
    glass.quad({-2.2f, 0.05f, -0.9f}, {-2.2f, 0.05f, 0.9f}, {-2.2f, 2.55f, 0.9f}, {-2.2f, 2.55f, -0.9f}, {1, 1, 1});
    glass.quad({2.2f, 0.05f, 0.9f}, {2.2f, 0.05f, -0.9f}, {2.2f, 2.55f, -0.9f}, {2.2f, 2.55f, 0.9f}, {1, 1, 1});
    doc.meshes.push_back(glass.finish());
    ModelBuilder ad; ad.name = "AdPanel";
    ad.material = Material{math::Vec3(1, 1, 1), 0.3f, 0, math::Vec3(0.8f, 0.8f, 0.85f)};
    ad.base_color_texture = make_texture(TexStyle::NeonBillboardB, 128, 4);
    ad.emissive_texture = make_texture(TexStyle::NeonBillboardB, 128, 4);
    ad.quad({1.35f, 0.35f, -0.86f}, {2.05f, 0.35f, -0.86f}, {2.05f, 2.35f, -0.86f}, {1.35f, 2.35f, -0.86f}, {1, 1, 1});
    doc.meshes.push_back(ad.finish());
    finalize_glb_document(doc);
    return doc;
}

GlbDocument create_helipad() {
    GlbDocument doc;
    doc.generator = "NEON Engine - Helipad";
    ModelBuilder pad; pad.name = "Pad";
    pad.material = Material{math::Vec3(1, 1, 1), 0.85f, 0.05f, math::Vec3(0, 0, 0)};
    pad.base_color_texture = make_texture(TexStyle::HelipadMarking, 256, 3);
    // Top quad mapped 0..1 over 20x20m pad
    pad.quad_uv({-10, 0.12f, 10}, {10, 0.12f, 10}, {10, 0.12f, -10}, {-10, 0.12f, -10}, {1, 1, 1},
                {0, 1}, {1, 1}, {1, 0}, {0, 0});
    pad.box({0, 0.05f, 0}, {10.2f, 0.05f, 10.2f});
    doc.meshes.push_back(pad.finish());
    ModelBuilder lights; lights.name = "PadLights";
    lights.material = Material{math::Vec3(0.2f, 1.0f, 0.4f), 0.2f, 0, math::Vec3(0.3f, 2.5f, 0.6f)};
    for (int i = 0; i < 12; ++i) {
        const f32 a = 2.0f * PI * i / 12.0f;
        lights.sphere({std::sin(a) * 9.6f, 0.20f, std::cos(a) * 9.6f}, 0.14f, 8, 5);
    }
    doc.meshes.push_back(lights.finish());
    finalize_glb_document(doc);
    return doc;
}

GlbDocument create_helicopter(const math::Vec3& body_color, bool police) {
    GlbDocument doc;
    doc.generator = "NEON Engine - Helicopter Modeler";
    const math::Vec3 col = police ? math::Vec3(0.10f, 0.16f, 0.32f) : body_color;
    {
        ModelBuilder b; b.name = "Body_Paint";
        b.material = Material{col, 0.28f, 0.55f, math::Vec3(0, 0, 0)};
        b.ellipsoid({0, 1.85f, 0.2f}, {1.12f, 1.05f, 2.25f}, 20, 12); // cabin fuselage
        b.cylinder({0, 1.95f, -1.8f}, {0, 2.35f, -7.2f}, 0.52f, 0.22f, 12); // tapered tail boom
        b.box({0, 3.05f, -7.1f}, {0.10f, 0.85f, 0.42f}); // vertical tail fin
        b.box({0, 2.25f, -5.6f}, {1.25f, 0.05f, 0.30f}); // horizontal stabilizer
        b.box({0, 2.92f, 0.1f}, {0.38f, 0.20f, 0.65f});  // engine cowling
        doc.meshes.push_back(b.finish());
    }
    {
        ModelBuilder b; b.name = "Glass";
        b.material = Material{math::Vec3(0.04f, 0.07f, 0.12f), 0.06f, 0.4f, math::Vec3(0, 0, 0)};
        b.ellipsoid({0, 1.85f, 1.15f}, {1.04f, 0.86f, 1.38f}, 18, 10);
        doc.meshes.push_back(b.finish());
    }
    {
        ModelBuilder b; b.name = "Skids";
        b.material = Material{math::Vec3(0.18f, 0.19f, 0.22f), 0.35f, 0.8f, math::Vec3(0, 0, 0)};
        for (f32 sx : {-1.0f, 1.0f}) {
            b.box({sx * 1.18f, 0.12f, 0.4f}, {0.06f, 0.06f, 2.3f});
            b.box({sx * 0.85f, 0.55f, 1.2f}, {0.04f, 0.42f, 0.04f});
            b.box({sx * 0.85f, 0.55f, -0.5f}, {0.04f, 0.42f, 0.04f});
            b.box({sx * 1.05f, 0.35f, 0.4f}, {0.32f, 0.04f, 0.04f});
        }
        b.cylinder({0, 2.95f, 0.1f}, {0, 3.45f, 0.1f}, 0.14f, 0.12f, 10); // rotor mast
        doc.meshes.push_back(b.finish());
    }
    {
        ModelBuilder r; r.name = "Rotor_Main";
        r.material = Material{math::Vec3(0.08f, 0.09f, 0.10f), 0.4f, 0.4f, math::Vec3(0, 0, 0)};
        r.box({0, 3.48f, 0.1f}, {0.32f, 0.10f, 0.32f});
        for (int i = 0; i < 4; ++i) {
            r.push(); r.translate({0, 3.50f, 0.1f}); r.rotate_y(i * (PI * 0.5f));
            r.box({0, 0, 3.2f}, {0.22f, 0.025f, 3.0f});
            r.pop();
        }
        doc.meshes.push_back(r.finish());
    }
    {
        ModelBuilder r; r.name = "Rotor_Tail";
        r.material = Material{math::Vec3(0.08f, 0.09f, 0.10f), 0.4f, 0.4f, math::Vec3(0, 0, 0)};
        r.box({0.24f, 2.55f, -7.15f}, {0.05f, 0.14f, 0.14f});
        r.box({0.28f, 2.55f, -7.15f}, {0.02f, 0.92f, 0.10f});
        r.box({0.28f, 2.55f, -7.15f}, {0.02f, 0.10f, 0.92f});
        doc.meshes.push_back(r.finish());
    }
    {
        ModelBuilder l; l.name = "Headlights";
        l.material = Material{math::Vec3(0.95f, 0.97f, 1.0f), 0.2f, 0, math::Vec3(3.5f, 3.5f, 3.8f)};
        l.sphere({0, 1.05f, 2.30f}, 0.18f, 10, 6);
        ModelBuilder nav; nav.name = "NavLights";
        nav.material = Material{math::Vec3(1, 0.1f, 0.1f), 0.2f, 0, math::Vec3(3.0f, 0.2f, 0.2f)};
        nav.sphere({1.18f, 2.25f, -5.6f}, 0.10f, 8, 5);
        doc.meshes.push_back(l.finish());
        doc.meshes.push_back(nav.finish());
    }
    finalize_glb_document(doc);
    return doc;
}

GlbDocument create_speedboat(const math::Vec3& hull_color) {
    GlbDocument doc;
    doc.generator = "NEON Engine - Speedboat";
    ModelBuilder h; h.name = "Hull";
    h.material = Material{hull_color, 0.25f, 0.35f, math::Vec3(0, 0, 0)};
    // Tapered V hull from stern (z=-4.2) to pointed bow (z=4.8)
    h.frustum({0, -0.35f, 0}, {1.55f, 0, 4.0f}, {0, 0.75f, 0.35f}, {1.72f, 0, 4.4f});
    // Bow taper wedge (triangle prism nose) - overlap slightly narrower at tip
    doc.meshes.push_back(h.finish());
    ModelBuilder deck; deck.name = "Deck";
    deck.material = Material{math::Vec3(0.14f, 0.11f, 0.09f), 0.8f, 0, math::Vec3(0, 0, 0)};
    deck.box({0, 0.76f, -0.4f}, {1.42f, 0.04f, 3.1f});
    deck.box({0, 1.05f, -4.25f}, {0.35f, 0.42f, 0.30f}); // outboard motor
    doc.meshes.push_back(deck.finish());
    ModelBuilder glass; glass.name = "Glass";
    glass.material = Material{math::Vec3(0.08f, 0.16f, 0.22f), 0.08f, 0.4f, math::Vec3(0, 0, 0)};
    glass.frustum({0, 0.80f, 1.2f}, {1.3f, 0, 0.5f}, {0, 1.45f, 0.85f}, {1.0f, 0, 0.12f});
    doc.meshes.push_back(glass.finish());
    finalize_glb_document(doc);
    return doc;
}

GlbDocument create_shipping_container(u32 color_index) {
    GlbDocument doc;
    doc.generator = "NEON Engine - Container";
    ModelBuilder b; b.name = "Container";
    b.material = Material{math::Vec3(1, 1, 1), 0.62f, 0.45f, math::Vec3(0, 0, 0)};
    TexStyle ts = color_index % 3 == 0 ? TexStyle::ContainerRed
                : color_index % 3 == 1 ? TexStyle::ContainerBlue : TexStyle::ContainerTeal;
    b.base_color_texture = make_texture(ts, 128, 4 + color_index);
    b.normal_texture = make_normal_texture(TexStyle::ContainerRed, 128, 2.0f, 4 + color_index);
    b.box({0, 1.30f, 0}, {1.22f, 1.30f, 3.05f}, math::Vec3(1, 1, 1), 0.28f);
    doc.meshes.push_back(b.finish());
    finalize_glb_document(doc);
    return doc;
}

std::vector<std::string> export_city_model_library(const std::string& dir, std::string* error) {
    std::vector<std::string> written;
    if (!fs::make_dirs(dir)) {
        if (error) *error = "could not create model export directory: " + dir;
        return written;
    }
    struct Item { std::string file; GlbDocument doc; };
    std::vector<Item> items;
    items.push_back({"SportsCar.glb", create_city_vehicle(VehicleArchetype::Sports, {0.88f, 0.06f, 0.12f})});
    items.push_back({"SuperCar.glb", create_city_vehicle(VehicleArchetype::Super, {0.12f, 0.55f, 1.0f})});
    items.push_back({"MuscleCar.glb", create_city_vehicle(VehicleArchetype::Muscle, {0.95f, 0.42f, 0.04f})});
    items.push_back({"PoliceCar.glb", create_city_vehicle(VehicleArchetype::Police, {0.10f, 0.10f, 0.12f})});
    items.push_back({"TaxiCar.glb", create_city_vehicle(VehicleArchetype::Taxi, {0.98f, 0.74f, 0.04f})});
    items.push_back({"SuvCar.glb", create_city_vehicle(VehicleArchetype::SUV, {0.16f, 0.32f, 0.18f})});
    items.push_back({"VanCar.glb", create_city_vehicle(VehicleArchetype::Van, {0.86f, 0.88f, 0.92f})});
    items.push_back({"TruckCar.glb", create_city_vehicle(VehicleArchetype::Truck, {0.75f, 0.08f, 0.12f})});
    items.push_back({"HeroCharacter.glb", create_city_character()});
    items.push_back({"PoliceOfficer.glb", create_city_character({}, {}, {}, {}, true)});
    items.push_back({"PalmTree.glb", create_palm_tree(3)});
    items.push_back({"ParkTree.glb", create_park_tree(5)});
    items.push_back({"StreetLamp.glb", create_street_lamp()});
    items.push_back({"TrafficLight.glb", create_traffic_light()});
    for (u32 v = 0; v < 4; ++v) {
        items.push_back({"NeonBillboard" + std::to_string(v) + ".glb", create_neon_billboard(v)});
    }
    items.push_back({"StuntRamp.glb", create_stunt_ramp()});
    items.push_back({"StreetBench.glb", create_street_bench()});
    items.push_back({"Hydrant.glb", create_hydrant()});
    items.push_back({"Dumpster.glb", create_dumpster()});
    items.push_back({"BusStop.glb", create_bus_stop()});
    items.push_back({"Helipad.glb", create_helipad()});
    items.push_back({"Helicopter.glb", create_helicopter()});
    items.push_back({"PoliceHelicopter.glb", create_helicopter({0.1f, 0.16f, 0.32f}, true)});
    items.push_back({"Speedboat.glb", create_speedboat()});
    items.push_back({"ContainerRed.glb", create_shipping_container(0)});
    items.push_back({"ContainerBlue.glb", create_shipping_container(1)});
    items.push_back({"ContainerTeal.glb", create_shipping_container(2)});

    for (auto& it : items) {
        const std::string path = fs::join(dir, it.file);
        std::string e;
        if (!save_glb_file(it.doc, path, &e)) {
            if (error) *error = path + ": " + e;
            return {};
        }
        written.push_back(path);
    }
    return written;
}

} // namespace render
} // namespace neon
