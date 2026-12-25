// =============================================================================
// NEON Engine - original hero model generators (implementation)
// =============================================================================
#include "render/hero_model.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace neon {
namespace render {
namespace {

struct Builder {
    Mesh mesh;
    Material material;

    void add_quad(const math::Vec3& a, const math::Vec3& b,
                  const math::Vec3& c, const math::Vec3& d) {
        const math::Vec3 n = math::cross(b - a, c - a).normalized();
        const u32 base = static_cast<u32>(mesh.vertices.size());
        const math::Vec2 uvs[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        const math::Vec3 pts[4] = {a, b, c, d};
        for (int i = 0; i < 4; ++i) {
            Vertex v;
            v.position = pts[i];
            v.normal = n;
            v.uv = uvs[i];
            v.color = math::Vec3(1.0f, 1.0f, 1.0f);
            mesh.vertices.push_back(v);
        }
        mesh.indices.push_back(base); mesh.indices.push_back(base + 1); mesh.indices.push_back(base + 2);
        mesh.indices.push_back(base); mesh.indices.push_back(base + 2); mesh.indices.push_back(base + 3);
    }

    void add_box(const math::Vec3& center, const math::Vec3& half) {
        const math::Vec3 p[8] = {
            {center.x - half.x, center.y - half.y, center.z - half.z},
            {center.x + half.x, center.y - half.y, center.z - half.z},
            {center.x + half.x, center.y + half.y, center.z - half.z},
            {center.x - half.x, center.y + half.y, center.z - half.z},
            {center.x - half.x, center.y - half.y, center.z + half.z},
            {center.x + half.x, center.y - half.y, center.z + half.z},
            {center.x + half.x, center.y + half.y, center.z + half.z},
            {center.x - half.x, center.y + half.y, center.z + half.z},
        };
        // CCW winding viewed from outside.
        add_quad(p[4], p[5], p[6], p[7]); // +Z front
        add_quad(p[1], p[0], p[3], p[2]); // -Z back
        add_quad(p[5], p[1], p[2], p[6]); // +X right
        add_quad(p[0], p[4], p[7], p[3]); // -X left
        add_quad(p[7], p[6], p[2], p[3]); // +Y top
        add_quad(p[0], p[1], p[5], p[4]); // -Y bottom
    }

    // Tapered box: bottom rectangle (bx, bz) at y0, top rectangle (tx, tz) at y1.
    void add_frustum(f32 y0, f32 bx, f32 bz, f32 y1, f32 tx, f32 tz, f32 z_center = 0.0f) {
        const math::Vec3 b[4] = {{-bx, y0, z_center - bz}, {bx, y0, z_center - bz},
                                 {bx, y0, z_center + bz}, {-bx, y0, z_center + bz}};
        const math::Vec3 t[4] = {{-tx, y1, z_center - tz}, {tx, y1, z_center - tz},
                                 {tx, y1, z_center + tz}, {-tx, y1, z_center + tz}};
        for (int i = 0; i < 4; ++i) {
            const int j = (i + 1) % 4;
            // Outward-facing winding for b = (-,-z),(+x,-z),(+x,+z),(-x,+z) perimeter.
            add_quad(b[j], b[i], t[i], t[j]);
        }
        add_quad(t[0], t[3], t[2], t[1]);
        add_quad(b[0], b[1], b[2], b[3]);
    }

    // Wheel / cylinder along X axis with `segments` sides and closed caps.
    void add_wheel(const math::Vec3& center, f32 radius, f32 width, int segments) {
        const f32 x0 = center.x - width * 0.5f, x1 = center.x + width * 0.5f;
        for (int i = 0; i < segments; ++i) {
            const f32 a0 = 2.0f * 3.14159265f * i / segments;
            const f32 a1 = 2.0f * 3.14159265f * (i + 1) / segments;
            const f32 y0 = center.y + radius * std::cos(a0), z0 = center.z + radius * std::sin(a0);
            const f32 y1 = center.y + radius * std::cos(a1), z1 = center.z + radius * std::sin(a1);
            add_quad({x1, y0, z0}, {x1, y1, z1}, {x0, y1, z1}, {x0, y0, z0});
            // Sidewall caps.
            const u32 base = static_cast<u32>(mesh.vertices.size());
            const math::Vec3 cap_pts[3] = {{x1, center.y, center.z}, {x1, y0, z0}, {x1, y1, z1}};
            for (int k = 0; k < 3; ++k) {
                Vertex v; v.position = cap_pts[k]; v.normal = math::Vec3(1, 0, 0);
                v.color = math::Vec3(1.0f, 1.0f, 1.0f); mesh.vertices.push_back(v);
            }
            mesh.indices.push_back(base); mesh.indices.push_back(base + 1); mesh.indices.push_back(base + 2);
            const math::Vec3 cap_l[3] = {{x0, center.y, center.z}, {x0, y1, z1}, {x0, y0, z0}};
            const u32 base2 = static_cast<u32>(mesh.vertices.size());
            for (int k = 0; k < 3; ++k) {
                Vertex v; v.position = cap_l[k]; v.normal = math::Vec3(-1, 0, 0);
                v.color = math::Vec3(1.0f, 1.0f, 1.0f); mesh.vertices.push_back(v);
            }
            mesh.indices.push_back(base2); mesh.indices.push_back(base2 + 1); mesh.indices.push_back(base2 + 2);
        }
    }
};

GlbMesh finish(Builder& b, const std::string& name) {
    return GlbMesh{std::move(b.mesh), b.material, name};
}

} // namespace

GlbDocument create_interceptor_car() {
    GlbDocument doc;
    doc.generator = "NEON Engine - Interceptor Generator";

    // 1. Painted body: lower chassis + sculpted hood + rear deck
    {
        Builder b;
        b.material = Material{math::Vec3(0.85f, 0.08f, 0.16f), 0.28f, 0.72f, math::Vec3(0, 0, 0)};
        b.add_box({0, 0.52f, 0}, {0.96f, 0.24f, 2.22f});          // main chassis
        b.add_frustum(0.74f, 0.94f, 2.18f, 0.88f, 0.82f, 1.92f);  // upper body taper
        b.add_box({0, 0.90f, 1.72f}, {0.78f, 0.05f, 0.42f});      // hood bulge
        b.add_box({0, 0.92f, -1.78f}, {0.82f, 0.06f, 0.36f});     // rear deck
        // Front splitter and side skirts
        b.add_box({0, 0.28f, 2.28f}, {1.00f, 0.04f, 0.18f});
        b.add_box({0.96f, 0.29f, 0}, {0.08f, 0.05f, 1.65f});
        b.add_box({-0.96f, 0.29f, 0}, {0.08f, 0.05f, 1.65f});
        doc.meshes.push_back(finish(b, "Interceptor_Paint"));
    }
    // 2. Glass cabin / windshield
    {
        Builder b;
        b.material = Material{math::Vec3(0.06f, 0.10f, 0.16f), 0.08f, 0.35f, math::Vec3(0, 0, 0)};
        b.add_frustum(0.94f, 0.78f, 0.96f, 1.36f, 0.58f, 0.52f, -0.18f);
        doc.meshes.push_back(finish(b, "Interceptor_Glass"));
    }
    // 3. Carbon spoiler + mirror stalks + diffuser
    {
        Builder b;
        b.material = Material{math::Vec3(0.09f, 0.09f, 0.11f), 0.45f, 0.15f, math::Vec3(0, 0, 0)};
        b.add_box({0, 1.16f, -2.06f}, {0.92f, 0.035f, 0.18f});   // wing
        b.add_box({0.62f, 1.02f, -2.04f}, {0.04f, 0.14f, 0.05f});
        b.add_box({-0.62f, 1.02f, -2.04f}, {0.04f, 0.14f, 0.05f});
        b.add_box({0, 0.34f, -2.18f}, {0.82f, 0.10f, 0.08f});    // diffuser
        b.add_box({0.98f, 1.02f, 0.52f}, {0.14f, 0.05f, 0.09f}); // mirrors
        b.add_box({-0.98f, 1.02f, 0.52f}, {0.14f, 0.05f, 0.09f});
        doc.meshes.push_back(finish(b, "Interceptor_Carbon"));
    }
    // 4. Four tires + rims
    {
        Builder b;
        b.material = Material{math::Vec3(0.07f, 0.07f, 0.08f), 0.85f, 0.0f, math::Vec3(0, 0, 0)};
        for (f32 sx : {-1.0f, 1.0f})
            for (f32 sz : {-1.42f, 1.42f})
                b.add_wheel({sx * 0.92f, 0.36f, sz}, 0.36f, 0.26f, 16);
        doc.meshes.push_back(finish(b, "Interceptor_Tires"));
    }
    // 5. Alloy rims (emissive neon accent)
    {
        Builder b;
        b.material = Material{math::Vec3(0.72f, 0.76f, 0.82f), 0.25f, 0.90f, math::Vec3(0, 0, 0)};
        for (f32 sx : {-1.0f, 1.0f})
            for (f32 sz : {-1.42f, 1.42f})
                b.add_wheel({sx * 1.06f, 0.36f, sz}, 0.20f, 0.04f, 12);
        doc.meshes.push_back(finish(b, "Interceptor_Rims"));
    }
    // 6. Headlights (cool white emission)
    {
        Builder b;
        b.material = Material{math::Vec3(0.90f, 0.96f, 1.0f), 0.1f, 0.0f, math::Vec3(2.2f, 2.4f, 2.8f)};
        b.add_box({0.62f, 0.72f, 2.23f}, {0.24f, 0.08f, 0.04f});
        b.add_box({-0.62f, 0.72f, 2.23f}, {0.24f, 0.08f, 0.04f});
        doc.meshes.push_back(finish(b, "Interceptor_Headlights"));
    }
    // 7. Taillights + neon underglow (hot red/crimson emission)
    {
        Builder b;
        b.material = Material{math::Vec3(1.0f, 0.10f, 0.16f), 0.2f, 0.0f, math::Vec3(2.6f, 0.12f, 0.22f)};
        b.add_box({0.60f, 0.74f, -2.23f}, {0.26f, 0.07f, 0.04f});
        b.add_box({-0.60f, 0.74f, -2.23f}, {0.26f, 0.07f, 0.04f});
        b.add_box({0, 0.74f, -2.23f}, {0.30f, 0.02f, 0.04f});
        b.add_box({0.90f, 0.22f, 0}, {0.03f, 0.02f, 1.80f});
        b.add_box({-0.90f, 0.22f, 0}, {0.03f, 0.02f, 1.80f});
        doc.meshes.push_back(finish(b, "Interceptor_Neon"));
    }

    u32 v = 0, t = 0;
    for (const auto& m : doc.meshes) {
        v += static_cast<u32>(m.mesh.vertices.size());
        t += static_cast<u32>(m.mesh.indices.size() / 3);
        const math::Vec3 p = m.mesh.vertices[0].position;
        if (!doc.has_bounds) { doc.bounds_min = doc.bounds_max = p; doc.has_bounds = true; }
        for (const auto& vert : m.mesh.vertices) {
            const math::Vec3 q = vert.position;
            doc.bounds_min = math::Vec3(std::min(doc.bounds_min.x, q.x),
                                        std::min(doc.bounds_min.y, q.y),
                                        std::min(doc.bounds_min.z, q.z));
            doc.bounds_max = math::Vec3(std::max(doc.bounds_max.x, q.x),
                                        std::max(doc.bounds_max.y, q.y),
                                        std::max(doc.bounds_max.z, q.z));
        }
    }
    doc.vertex_count = v;
    doc.triangle_count = t;
    doc.material_count = static_cast<u32>(doc.meshes.size());
    doc.mesh_count = static_cast<u32>(doc.meshes.size());
    return doc;
}

GlbDocument create_runner_character() {
    GlbDocument doc;
    doc.generator = "NEON Engine - Runner Generator";

    {
        Builder b;
        b.material = Material{math::Vec3(0.10f, 0.14f, 0.22f), 0.55f, 0.20f, math::Vec3(0, 0, 0)};
        b.add_box({0, 1.08f, 0}, {0.24f, 0.34f, 0.14f});       // torso
        b.add_box({0.15f, 1.06f, 0}, {0.06f, 0.30f, 0.16f});   // shoulder pads
        b.add_box({-0.15f, 1.06f, 0}, {0.06f, 0.30f, 0.16f});
        b.add_box({0.11f, 0.48f, 0}, {0.09f, 0.28f, 0.10f});   // legs
        b.add_box({-0.11f, 0.48f, 0}, {0.09f, 0.28f, 0.10f});
        b.add_box({0.30f, 1.08f, 0}, {0.07f, 0.24f, 0.08f});   // arms
        b.add_box({-0.30f, 1.08f, 0}, {0.07f, 0.24f, 0.08f});
        doc.meshes.push_back(finish(b, "Runner_Suit"));
    }
    {
        Builder b;
        b.material = Material{math::Vec3(0.78f, 0.56f, 0.42f), 0.65f, 0.0f, math::Vec3(0, 0, 0)};
        b.add_box({0, 1.60f, 0}, {0.13f, 0.14f, 0.13f});       // head
        doc.meshes.push_back(finish(b, "Runner_Head"));
    }
    {
        Builder b;
        b.material = Material{math::Vec3(0.10f, 0.90f, 0.95f), 0.15f, 0.0f, math::Vec3(0.2f, 2.0f, 2.4f)};
        b.add_box({0, 1.60f, 0.13f}, {0.11f, 0.04f, 0.02f});   // visor
        b.add_box({0, 1.22f, 0.15f}, {0.14f, 0.03f, 0.02f});   // chest strip
        doc.meshes.push_back(finish(b, "Runner_Visor"));
    }
    u32 v = 0, t = 0;
    for (const auto& m : doc.meshes) {
        v += static_cast<u32>(m.mesh.vertices.size());
        t += static_cast<u32>(m.mesh.indices.size() / 3);
    }
    doc.vertex_count = v;
    doc.triangle_count = t;
    doc.mesh_count = doc.material_count = static_cast<u32>(doc.meshes.size());
    doc.has_bounds = true;
    doc.bounds_min = math::Vec3(-0.38f, 0.0f, -0.2f);
    doc.bounds_max = math::Vec3(0.38f, 1.75f, 0.2f);
    return doc;
}

} // namespace render
} // namespace neon
