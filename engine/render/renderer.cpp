// =============================================================================
// NEON Engine - CPU ray tracer (see renderer.h).
//
// Pipeline: triangles are transformed to world space once in prepare(), then
// a binned surface-area heuristic BVH accelerates closest-hit and any-hit (shadow) queries.
// Shading is metallic/roughness PBR (GGX specular + Lambert diffuse) with
// ray-traced soft shadows from directional, point and sphere lights, mirror
// style reflection bounces, a procedural sky with a sun disk, exponential fog
// and ACES/Reinhard tonemapping. Rows are distributed over worker threads.
// The Vulkan compute path shares scene preparation and sky data.
// =============================================================================
#include "render/renderer.h"
#include "render/daylight.h"
#include "render/vulkan_backend.h"
#include <bit>
#include <cstring>
#include "render/glb_io.h"

#include "render/png_writer.h"
#include "core/math/transform.h"
#include "render/primitives.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <thread>
#include <unordered_map>
#include <vector>

namespace neon {
namespace render {
namespace {

template<typename T>
void shrink_bounded(std::vector<T>& vec, usize keep_min) {
    const usize max_keep = std::max(vec.size() * 3, keep_min);
    if (vec.capacity() > max_keep) vec.shrink_to_fit();
}

f32 srgb_to_linear_u8(u8 byte) {
    static const std::array<f32, 256> lut = [] {
        std::array<f32, 256> table{};
        for (usize i = 0; i < 256; ++i) {
            const f32 c = static_cast<f32>(i) / 255.0f;
            table[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }
        return table;
    }();
    return lut[byte];
}

u8 linear_to_srgb_u8(f32 value) {
    static const std::array<u8, 4097> lut = [] {
        std::array<u8, 4097> table{};
        for (usize i = 0; i <= 4096; ++i) {
            const f32 x = static_cast<f32>(i) / 4096.0f;
            table[i] = static_cast<u8>(std::lround(std::pow(x, 1.0f / 2.2f) * 255.0f));
        }
        return table;
    }();
    if (!(value > 0.0f)) return 0;
    if (value >= 1.0f) return 255;
    return lut[static_cast<usize>(value * 4096.0f + 0.5f)];
}

using math::Vec3;

constexpr f32 kPi = 3.14159265358979f;
constexpr f32 kEps = 1e-4f;
constexpr f32 kInf = std::numeric_limits<f32>::max();
constexpr u32 kLeafSize = 4;

inline f32 clamp01(f32 v) { return std::clamp(v, 0.0f, 1.0f); }
inline Vec3 vmin(const Vec3& a, const Vec3& b) { return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)}; }
inline Vec3 vmax(const Vec3& a, const Vec3& b) { return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)}; }
inline Vec3 vmul(const Vec3& a, const Vec3& b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
inline Vec3 vlerp(const Vec3& a, const Vec3& b, f32 t) { return a * (1.0f - t) + b * t; }
inline Vec3 reflect_dir(const Vec3& d, const Vec3& n) { return d - n * (2.0f * math::dot(d, n)); }

// Small, fast, deterministic PRNG (xorshift32) so renders are reproducible.
struct Rng {
    u32 state;
    explicit Rng(u32 seed) : state(seed * 2654435761u + 0x9E3779B9u) { if (state == 0) state = 1; }
    u32 next() { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state; }
    f32 uniform() { return static_cast<f32>(next() >> 8) * (1.0f / 16777216.0f); }
};

Vec3 random_in_cone(const Vec3& axis, f32 half_angle_rad, Rng& rng) {
    if (half_angle_rad <= 0.0f) return axis;
    const f32 cos_max = std::cos(half_angle_rad);
    const f32 z = 1.0f - rng.uniform() * (1.0f - cos_max);
    const f32 r = std::sqrt(std::max(0.0f, 1.0f - z * z));
    const f32 phi = 2.0f * kPi * rng.uniform();
    const Vec3 up = std::fabs(axis.y) < 0.99f ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
    const Vec3 t = math::cross(up, axis).normalized();
    const Vec3 b = math::cross(axis, t);
    return (t * (std::cos(phi) * r) + b * (std::sin(phi) * r) + axis * z).normalized();
}

Vec3 random_on_sphere(Rng& rng) {
    for (;;) {
        const Vec3 p{rng.uniform() * 2 - 1, rng.uniform() * 2 - 1, rng.uniform() * 2 - 1};
        const f32 l2 = math::dot(p, p);
        if (l2 > 1e-6f && l2 <= 1.0f) return p * (1.0f / std::sqrt(l2));
    }
}

struct Tri {
    Vec3 p[3];
    Vec3 n[3];
    math::Vec2 uv[3];
    Vec3 tint[3];
    u32 material = 0;
    bool double_sided = false;
};

struct BvhNode {
    Vec3 lo, hi;
    u32 first = 0;   // leaf: first triangle index; inner: left child index
    u32 count = 0;   // leaf: triangle count (0 => inner node)
    u32 right = 0;   // inner: right child index
};

struct Bin {
    Vec3 lo{kInf, kInf, kInf}, hi{-kInf, -kInf, -kInf};
    u32 count = 0;

    void merge(const Bin& other) {
        lo = vmin(lo, other.lo);
        hi = vmax(hi, other.hi);
        count += other.count;
    }

    f32 cost() const {
        if (!count) return 0.0f;
        const Vec3 d = hi - lo;
        return static_cast<f32>(count) * (d.x * d.y + d.y * d.z + d.z * d.x);
    }
};

struct Hit {
    f32 t = kInf;
    u32 tri = 0;
    f32 b1 = 0, b2 = 0;
    Vec3 normal{0, 1, 0};
    Vec3 position{0, 0, 0};
};

// Repeat at UV seams and filter in linear light. Normal maps store linear data.
Vec3 sample_map(const GlbTexture& map, math::Vec2 uv, bool srgb) {
    if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return {1, 1, 1};
    const f32 x = (uv.x - std::floor(uv.x)) * map.width - 0.5f;
    const f32 y = (uv.y - std::floor(uv.y)) * map.height - 0.5f;
    const u32 left = static_cast<u32>(std::floor(x) + map.width) % map.width;
    const u32 top = static_cast<u32>(std::floor(y) + map.height) % map.height;
    const auto pixel = [&](u32 col, u32 row) {
        const usize offset = (static_cast<usize>(row) * map.width + col) * 4;
        Vec3 value;
        for (int i = 0; i < 3; ++i) {
            const u8 byte = map.rgba[offset + i];
            value[i] = srgb ? srgb_to_linear_u8(byte) : (byte / 255.0f);
        }
        return value;
    };
    const u32 right = (left + 1) % map.width, bottom = (top + 1) % map.height;
    const f32 u = x - std::floor(x);
    return vlerp(vlerp(pixel(left, top), pixel(right, top), u),
                 vlerp(pixel(left, bottom), pixel(right, bottom), u), y - std::floor(y));
}

struct Counters {
    std::atomic<usize> primary{0}, shadow{0}, bounce{0}, tri_tests{0};
};

f32 slab_hit(const BvhNode& node, const Vec3& o, const Vec3& inv_d, f32 tmax) {
    const f32 t0x = (node.lo.x - o.x) * inv_d.x, t1x = (node.hi.x - o.x) * inv_d.x;
    const f32 t0y = (node.lo.y - o.y) * inv_d.y, t1y = (node.hi.y - o.y) * inv_d.y;
    const f32 t0z = (node.lo.z - o.z) * inv_d.z, t1z = (node.hi.z - o.z) * inv_d.z;
    const f32 tmin = std::max({std::min(t0x, t1x), std::min(t0y, t1y), std::min(t0z, t1z), 0.0f});
    const f32 tmx = std::min({std::max(t0x, t1x), std::max(t0y, t1y), std::max(t0z, t1z), tmax});
    return tmin <= tmx ? tmin : kInf;
}

// Möller–Trumbore. Returns hit distance or kInf; barycentrics via out params.
f32 intersect_tri(const Tri& tri, const Vec3& o, const Vec3& d, f32& u, f32& v) {
    const Vec3 e1 = tri.p[1] - tri.p[0];
    const Vec3 e2 = tri.p[2] - tri.p[0];
    const Vec3 pv = math::cross(d, e2);
    const f32 det = math::dot(e1, pv);
    if (std::fabs(det) < 1e-12f) return kInf;
    const f32 inv = 1.0f / det;
    const Vec3 tv = o - tri.p[0];
    u = math::dot(tv, pv) * inv;
    if (u < 0.0f || u > 1.0f) return kInf;
    const Vec3 qv = math::cross(tv, e1);
    v = math::dot(d, qv) * inv;
    if (v < 0.0f || u + v > 1.0f) return kInf;
    const f32 t = math::dot(e2, qv) * inv;
    return t > kEps ? t : kInf;
}

} // namespace

struct Renderer::Impl {
    bool prepared = false;
    std::vector<Tri> tris;
    std::vector<u32> order;      // triangle indices referenced by leaves
    std::vector<BvhNode> nodes;
    std::vector<Material> materials;
    std::vector<Light> lights;
    Camera camera;
    RenderSettings settings;
    Daylight daylight;
    usize mesh_count = 0;
    Counters counters;

    struct Emitter {
        u32 triangle;
        double cumulative_area;
    };
    std::vector<Emitter> emitters;

    void build_emitters() {
        emitters.clear();
        if (!settings.indirect_diffuse) return;
        double total = 0;
        for (u32 i = 0; i < tris.size(); ++i) {
            const Tri& tri = tris[i];
            const Vec3 emission = materials[tri.material].emission;
            if (std::max({emission.x, emission.y, emission.z}) <= 0) continue;
            const f32 area = math::cross(tri.p[1] - tri.p[0], tri.p[2] - tri.p[0]).length() * 0.5f;
            if (!(area > 0) || !std::isfinite(area)) continue;
            total += area;
            emitters.push_back({i, total});
        }
    }

    // Sample one point uniformly over the combined area of all luminous meshes.
    Vec3 area_light(Vec3 p, Vec3 n, Rng& rng, usize& shadows, usize& tests) const {
        const double area = emitters.back().cumulative_area;
        const auto choice = std::lower_bound(emitters.begin(), emitters.end(), area * rng.uniform(),
            [](const Emitter& entry, double sample) { return entry.cumulative_area < sample; });
        const Tri& tri = tris[choice->triangle];
        const f32 root = std::sqrt(rng.uniform());
        const f32 a = 1 - root, b = root * rng.uniform(), c = root - b;
        const Vec3 point = tri.p[0] * a + tri.p[1] * b + tri.p[2] * c;
        const Vec3 origin = p + n * (4 * kEps);
        const Vec3 delta = point - origin;
        const f32 distance = delta.length();
        if (distance <= 8 * kEps) return {};
        const Vec3 direction = delta / distance;
        const Vec3 face = math::cross(tri.p[1] - tri.p[0], tri.p[2] - tri.p[0]).normalized();
        const f32 cosine = math::dot(n, direction) * std::fabs(math::dot(face, direction));
        if (math::dot(n, direction) <= 0 || cosine <= 0) return {};
        if (settings.ray_traced_shadows) {
            ++shadows;
            if (occluded(origin, direction, distance - 4 * kEps, tests)) return {};
        }
        const Material& material = materials[tri.material];
        Vec3 emission = material.emission;
        if (material.emission_map) {
            const auto uv = tri.uv[0] * a + tri.uv[1] * b + tri.uv[2] * c;
            emission = vmul(emission, sample_map(*material.emission_map, uv, true));
        }
        return emission * (static_cast<f32>(area) * cosine / (kPi * distance * distance));
    }

    void build_bvh() {
        nodes.clear();
        order.resize(tris.size());
        for (u32 i = 0; i < tris.size(); ++i) order[i] = i;
        if (tris.empty()) return;
        nodes.reserve(tris.size() * 2 / kLeafSize + 2);
        nodes.emplace_back();
        build_node(0, 0, static_cast<u32>(tris.size()));
    }

    void build_node(u32 node_index, u32 begin, u32 end, u32 depth = 0) {
        Vec3 lo{kInf, kInf, kInf}, hi{-kInf, -kInf, -kInf};
        Vec3 clo{kInf, kInf, kInf}, chi{-kInf, -kInf, -kInf};
        for (u32 i = begin; i < end; ++i) {
            const Tri& t = tris[order[i]];
            for (const Vec3& p : t.p) lo = vmin(lo, p), hi = vmax(hi, p);
            const Vec3 c = (t.p[0] + t.p[1] + t.p[2]) * (1.0f / 3.0f);
            clo = vmin(clo, c), chi = vmax(chi, c);
        }
        nodes[node_index].lo = lo;
        nodes[node_index].hi = hi;
        const u32 n = end - begin;
        if (n <= kLeafSize) {
            nodes[node_index].first = begin;
            nodes[node_index].count = n;
            return;
        }
        const Vec3 ext = chi - clo;
        const int axis = (ext.x >= ext.y && ext.x >= ext.z) ? 0 : (ext.y >= ext.z ? 1 : 2);
        // Bound skewed splits to 28 levels. Median splits then need at most
        // 30 more levels for 32-bit triangle counts and four-triangle leaves.
        constexpr int bins = 12;
        auto bucket = [&](u32 id, int dim) {
            const Tri& t = tris[id];
            const f32 c = (t.p[0][dim] + t.p[1][dim] + t.p[2][dim]) * (1.0f / 3.0f);
            const f32 u = (c - clo[dim]) / ext[dim];
            return static_cast<int>(std::min(static_cast<f32>(bins - 1), std::max(0.0f, u * bins)));
        };
        f32 best = kInf;
        int split = -1, dim = axis;
        if (depth < 28 && n > 8) {
            for (int a = 0; a < 3; ++a) {
                if (!(ext[a] > 1e-8f)) continue;
                Bin groups[bins], suffix[bins];
                for (u32 i = begin; i < end; ++i) {
                    Bin& group = groups[bucket(order[i], a)];
                    for (const Vec3& p : tris[order[i]].p) {
                        group.lo = vmin(group.lo, p);
                        group.hi = vmax(group.hi, p);
                    }
                    ++group.count;
                }
                Bin right;
                for (int j = bins - 1; j > 0; --j) {
                    right.merge(groups[j]);
                    suffix[j] = right;
                }
                Bin left;
                for (int j = 1; j < bins; ++j) {
                    left.merge(groups[j - 1]);
                    if (!left.count || !suffix[j].count) continue;
                    const f32 cost = left.cost() + suffix[j].cost();
                    if (cost < best) {
                        best = cost;
                        dim = a;
                        split = j;
                    }
                }
            }
        }
        u32 mid = begin;
        if (split >= 0) {
            auto pivot = std::partition(order.begin() + begin, order.begin() + end,
                                        [&](u32 id) { return bucket(id, dim) < split; });
            mid = static_cast<u32>(pivot - order.begin());
        }
        if (mid == begin || mid == end) {
            mid = begin + n / 2;
            std::nth_element(order.begin() + begin, order.begin() + mid, order.begin() + end,
                             [&](u32 a, u32 b) {
                                 const Vec3 ca = tris[a].p[0] + tris[a].p[1] + tris[a].p[2];
                                 const Vec3 cb = tris[b].p[0] + tris[b].p[1] + tris[b].p[2];
                                 return ca[axis] < cb[axis];
                             });
        }
        const u32 left = static_cast<u32>(nodes.size());
        nodes.emplace_back();
        nodes.emplace_back();
        nodes[node_index].first = left;
        nodes[node_index].count = 0;
        nodes[node_index].right = left + 1;
        build_node(left, begin, mid, depth + 1);
        build_node(left + 1, mid, end, depth + 1);
    }

    template<bool shadow>
    bool traverse(const Vec3& o, const Vec3& d, Hit& hit, usize& tests) const {
        if (nodes.empty()) return false;
        const Vec3 inv{1.0f / (std::fabs(d.x) > 1e-12f ? d.x : 1e-12f),
                       1.0f / (std::fabs(d.y) > 1e-12f ? d.y : 1e-12f),
                       1.0f / (std::fabs(d.z) > 1e-12f ? d.z : 1e-12f)};
        struct Entry { u32 index; f32 distance; };
        Entry stack[64];
        int sp = 0;
        const f32 root = slab_hit(nodes[0], o, inv, hit.t);
        if (root == kInf) return false;
        stack[sp++] = {0, root};
        bool found = false;
        while (sp > 0) {
            const Entry entry = stack[--sp];
            if (entry.distance > hit.t) continue;
            const BvhNode& node = nodes[entry.index];
            if (node.count > 0) {
                for (u32 i = 0; i < node.count; ++i) {
                    const u32 ti = order[node.first + i];
                    ++tests;
                    f32 u = 0, v = 0;
                    const f32 t = intersect_tri(tris[ti], o, d, u, v);
                    if (t < hit.t || (found && t == hit.t && ti < hit.tri)) {
                        if constexpr (shadow) return true;
                        hit.t = t;
                        hit.tri = ti;
                        hit.b1 = u;
                        hit.b2 = v;
                        found = true;
                    }
                }
            } else {
                // Visit the nearer child first and reuse both box tests.
                Entry a{node.first, slab_hit(nodes[node.first], o, inv, hit.t)};
                Entry b{node.right, slab_hit(nodes[node.right], o, inv, hit.t)};
                if (b.distance < a.distance) std::swap(a, b);
                if (b.distance != kInf) stack[sp++] = b;
                if (a.distance != kInf) stack[sp++] = a;
            }
        }
        return found;
    }

    bool closest_hit(const Vec3& o, const Vec3& d, Hit& hit, usize& tests) const {
        const bool found = traverse<false>(o, d, hit, tests);
        if (found) {
            const Tri& t = tris[hit.tri];
            const f32 w = 1.0f - hit.b1 - hit.b2;
            hit.position = o + d * hit.t;
            hit.normal = (t.n[0] * w + t.n[1] * hit.b1 + t.n[2] * hit.b2).normalized();
        }
        return found;
    }

    bool occluded(const Vec3& o, const Vec3& d, f32 max_t, usize& tests) const {
        Hit hit;
        hit.t = max_t;
        return traverse<true>(o, d, hit, tests);
    }

    Vec3 sky(const Vec3& d, bool disk_visible) const {
        const RenderSettings& s = settings;
        if (d.y < 0.0f) {
            // Below the horizon: ground colour fading into the horizon haze.
            return vlerp(s.sky_horizon * 0.6f, s.ground_color, clamp01(-d.y * 3.0f));
        }
        if (!daylight.sky.empty()) return daylight.sample(d);
        const Vec3 base = vlerp(s.sky_horizon, s.sky_zenith, std::pow(clamp01(d.y), 0.6f));
        Vec3 result = base;
        if (disk_visible && s.sun_disk_enabled) {
            for (const Light& l : lights) {
                if (l.type != LightType::Directional) continue;
                const f32 cosang = math::dot(d, -l.direction);
                const f32 disk = std::cos(l.sun_angular_radius_deg * kPi / 180.0f);
                if (cosang > disk) result += l.color * (s.sun_disk_intensity * l.intensity);
            }
        }
        return result;
    }

    // Visibility of a light at p (fraction of unoccluded shadow samples) plus
    // the direction towards the light and its incident radiance.
    f32 light_visibility(const Light& light, const Vec3& p, const Vec3& n, Vec3& to_light,
                         f32& distance, Rng& rng, usize& shadow_rays, usize& tests) const {
        const u32 samples = settings.soft_shadows_enabled ? std::max<u32>(1, settings.shadow_rays_per_light) : 1;
        u32 lit = 0;
        Vec3 base_dir;
        f32 max_dist = kInf;
        if (light.type == LightType::Directional) {
            base_dir = (-light.direction).normalized();
            distance = kInf;
            to_light = base_dir;
        } else {
            const Vec3 to = light.position - p;
            distance = to.length();
            base_dir = to * (1.0f / std::max(distance, 1e-6f));
            to_light = base_dir;
            max_dist = distance;
        }
        // Back-facing lights contribute nothing to the direct lighting term.
        if (math::dot(n, base_dir) <= 0.0f) return 0.0f;
        if (!settings.ray_traced_shadows) return 1.0f;
        const Vec3 origin = p + n * kEps * 4.0f;
        for (u32 s = 0; s < samples; ++s) {
            Vec3 dir = base_dir;
            f32 limit = max_dist;
            if (light.type == LightType::Directional) {
                const f32 radius = settings.soft_shadows_enabled ? light.sun_angular_radius_deg : 0.0f;
                dir = random_in_cone(base_dir, radius * kPi / 180.0f, rng);
            } else if (light.type == LightType::Sphere && light.radius > 0.0f && settings.soft_shadows_enabled) {
                const Vec3 target = light.position + random_on_sphere(rng) * light.radius;
                const Vec3 to = target - p;
                limit = to.length();
                dir = to * (1.0f / std::max(limit, 1e-6f));
            }
            ++shadow_rays;
            if (!occluded(origin, dir, limit, tests)) ++lit;
        }
        return static_cast<f32>(lit) / static_cast<f32>(samples);
    }

    struct Lighting {
        Vec3 indirect;
        Vec3 normal;
        Vec3 albedo;
        f32 depth = 0;
    };

    Vec3 trace(const Vec3& o, const Vec3& d, u32 depth, Rng& rng, usize& bounces,
               usize& shadow_rays, usize& tests, bool diffuse = false, Lighting* layer = nullptr, f32 limit = kInf) const {
        Hit hit;
        hit.t = limit;
        if (!closest_hit(o, d, hit, tests)) {
            return sky(d, !diffuse);
        }
        const Tri& tri = tris[hit.tri];
        const Material& mat = materials[std::min<usize>(tri.material, materials.size() - 1)];
        Vec3 n = hit.normal;
        const bool backface = math::dot(n, d) > 0.0f;
        if (backface) {
            if (!tri.double_sided) {
                // Treat the back of a single-sided surface as opaque and shade it from behind.
            }
            n = -n;
        }
        const f32 w = 1.0f - hit.b1 - hit.b2;
        const auto uv = tri.uv[0] * w + tri.uv[1] * hit.b1 + tri.uv[2] * hit.b2;
        Vec3 albedo = vmul(mat.albedo, tri.tint[0] * w + tri.tint[1] * hit.b1 + tri.tint[2] * hit.b2);
        if (mat.base_map) albedo = vmul(albedo, sample_map(*mat.base_map, uv, true));
        if (mat.normal_map) {
            const auto a = tri.uv[1] - tri.uv[0], b = tri.uv[2] - tri.uv[0];
            const f32 det = a.x * b.y - a.y * b.x;
            if (std::fabs(det) > 1e-8f) {
                const Vec3 edge = ((tri.p[1] - tri.p[0]) * b.y - (tri.p[2] - tri.p[0]) * a.y) / det;
                const Vec3 tangent = (edge - n * math::dot(n, edge)).normalized();
                const Vec3 bitangent = math::cross(n, tangent) * ((det < 0) != backface ? -1.0f : 1.0f);
                const Vec3 local = sample_map(*mat.normal_map, uv, false) * 2.0f - Vec3{1,1,1};
                const Vec3 mapped = (tangent * local.x + bitangent * local.y + n * local.z).normalized();
                if (math::dot(mapped, n) > 0 && math::dot(mapped, d) < 0) n = mapped;
            }
        }
        const Vec3 p = hit.position;
        const Vec3 v = -d;
        const f32 rough = std::clamp(mat.roughness, 0.045f, 1.0f);
        const f32 metal = clamp01(mat.metallic);
        const Vec3 f0 = vlerp(Vec3{0.04f, 0.04f, 0.04f}, albedo, metal);
        const Vec3 diffuse_color = albedo * (1.0f - metal);
        const f32 n_dot_v = std::max(math::dot(n, v), 1e-4f);
        const f32 alpha = rough * rough;

        Vec3 color = diffuse ? Vec3{} : mat.emission;
        if (!diffuse && mat.emission_map) color = vmul(color, sample_map(*mat.emission_map, uv, true));

        // Direct emission is sampled separately from the diffuse bounce.
        if (!diffuse && !emitters.empty() && metal < 1.0f)
            color += vmul(diffuse_color, area_light(p, n, rng, shadow_rays, tests));

        // Ambient: hemisphere sky irradiance approximation.
        const Vec3 sky_avg = vlerp(settings.sky_horizon, settings.sky_zenith, 0.5f);
        const Vec3 ambient = vlerp(settings.ground_color, sky_avg, n.y * 0.5f + 0.5f);
        if (settings.indirect_diffuse && depth == 0 && metal < 1.0f) {
            // Adding a uniform sphere direction to the normal samples a cosine hemisphere.
            const Vec3 direction = (n + random_on_sphere(rng)).normalized();
            ++bounces;
            const Vec3 incoming = trace(p + n * (4 * kEps), direction, 1, rng,
                                        bounces, shadow_rays, tests, true);
            const Vec3 bounced = vmul(incoming, diffuse_color);
            if (layer) {
                layer->indirect += bounced;
                layer->depth = hit.t;
                layer->normal = n;
                layer->albedo = albedo;
            } else {
                color += bounced;
            }
        } else if (!settings.indirect_diffuse) {
            color += vmul(ambient, diffuse_color) * 0.35f;
        }

        for (const Light& light : lights) {
            Vec3 l_dir;
            f32 dist = 0.0f;
            const f32 vis = light_visibility(light, p, n, l_dir, dist, rng, shadow_rays, tests);
            if (vis <= 0.0f) continue;
            const f32 n_dot_l = math::dot(n, l_dir);
            f32 attenuation = 1.0f;
            if (light.type != LightType::Directional) {
                attenuation = 1.0f / std::max(dist * dist, 0.04f);
            }
            const Vec3 radiance = light.color * (light.intensity * attenuation * vis);
            // GGX (Trowbridge-Reitz) distribution, Smith visibility, Schlick Fresnel.
            const Vec3 h = (l_dir + v).normalized();
            const f32 n_dot_h = std::max(math::dot(n, h), 0.0f);
            const f32 a2 = alpha * alpha;
            const f32 denom_d = n_dot_h * n_dot_h * (a2 - 1.0f) + 1.0f;
            const f32 D = a2 / (kPi * denom_d * denom_d + 1e-7f);
            const f32 k = alpha * 0.5f;
            const f32 G = (n_dot_l / (n_dot_l * (1 - k) + k)) * (n_dot_v / (n_dot_v * (1 - k) + k));
            const f32 vh = std::max(math::dot(v, h), 0.0f);
            const f32 om_vh = 1.0f - vh;
            const f32 om_vh2 = om_vh * om_vh;
            const Vec3 F = f0 + (Vec3{1, 1, 1} - f0) * (om_vh2 * om_vh2 * om_vh);
            const Vec3 specular = F * (D * G / (4.0f * n_dot_l * n_dot_v + 1e-5f));
            const Vec3 kd = (Vec3{1, 1, 1} - F) * (1.0f - metal);
            color += vmul(kd, albedo) * (1.0f / kPi) * radiance * n_dot_l;
            color += vmul(specular, radiance) * n_dot_l;
        }

        // Mirror-like reflection bounces for glossy or metallic surfaces.
        if (!diffuse && depth < settings.max_bounces && (metal > 0.2f || rough < 0.35f)) {
            const Vec3 rd = reflect_dir(d, n).normalized();
            ++bounces;
            const Vec3 reflected = trace(p + n * kEps * 4.0f, rd, depth + 1, rng,
                                         bounces, shadow_rays, tests);
            const f32 om_nv = 1.0f - n_dot_v;
            const f32 om_nv2 = om_nv * om_nv;
            const Vec3 fresnel = f0 + (Vec3{1, 1, 1} - f0) * (om_nv2 * om_nv2 * om_nv);
            const f32 gloss = (1.0f - rough) * (1.0f - rough);
            color += vmul(reflected, fresnel) * gloss;
        }

        if (!diffuse && settings.fog_density > 0.0f) {
            const f32 fog = std::exp(-settings.fog_density * hit.t);
            color = vlerp(settings.fog_color, color, fog);
        }
        return color;
    }

    Vec3 tonemap(Vec3 c) const {
        c = c * settings.exposure;
        switch (settings.tonemap) {
        case TonemapOperator::Reinhard:
            c = Vec3{c.x / (1 + c.x), c.y / (1 + c.y), c.z / (1 + c.z)};
            break;
        case TonemapOperator::Aces: {
            auto aces = [](f32 x) { return std::clamp((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f), 0.0f, 1.0f); };
            c = Vec3{aces(c.x), aces(c.y), aces(c.z)};
            break;
        }
        case TonemapOperator::None:
            break;
        }
        return c;
    }
};

Renderer::Renderer() : impl_(std::make_unique<Impl>()) {}
Renderer::~Renderer() = default;

void Renderer::prepare(const RenderScene& scene) {
    telemetry_ = {};
    Impl& im = *impl_;
    im.tris.clear();
    im.materials = scene.materials;
    if (im.materials.empty()) im.materials.push_back(Material{});
    im.lights = scene.lights;
    im.camera = scene.camera;
    im.settings = scene.settings;
    im.daylight.prepare(im.settings, im.lights);
    im.mesh_count = scene.meshes.size();
    usize total_tris = 0;
    for (const Mesh& mesh : scene.meshes) total_tris += mesh.indices.size() / 3;
    im.tris.reserve(total_tris);
    std::vector<Vec3> wp, wn;
    for (usize m = 0; m < scene.meshes.size(); ++m) {
        const Mesh& mesh = scene.meshes[m];
        const math::Mat4 normal_matrix = mesh.transform.inverted().transposed();
        wp.resize(mesh.vertices.size());
        wn.resize(mesh.vertices.size());
        for (usize i = 0; i < mesh.vertices.size(); ++i) {
            wp[i] = mesh.transform.transform_point(mesh.vertices[i].position);
            const math::Vec4 nv = normal_matrix * math::Vec4{mesh.vertices[i].normal.x, mesh.vertices[i].normal.y,
                                                             mesh.vertices[i].normal.z, 0.0f};
            wn[i] = Vec3{nv.x, nv.y, nv.z}.normalized();
        }
        for (usize i = 0; i + 2 < mesh.indices.size(); i += 3) {
            const u32 a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
            if (a >= wp.size() || b >= wp.size() || c >= wp.size()) continue;
            Tri t;
            t.p[0] = wp[a]; t.p[1] = wp[b]; t.p[2] = wp[c];
            t.n[0] = wn[a]; t.n[1] = wn[b]; t.n[2] = wn[c];
            const u32 indices[] = {a, b, c};
            for (int j = 0; j < 3; ++j) {
                t.uv[j] = mesh.vertices[indices[j]].uv;
                t.tint[j] = mesh.vertices[indices[j]].color;
            }
            t.material = static_cast<u32>(std::min(m, im.materials.size() - 1));
            t.double_sided = mesh.double_sided;
            im.tris.push_back(t);
        }
    }
    im.build_emitters();
    im.build_bvh();
    shrink_bounded(im.tris, 4096);
    shrink_bounded(im.order, 4096);
    shrink_bounded(im.nodes, 2048);
    shrink_bounded(im.emitters, 1024);
    telemetry_.meshes = im.mesh_count;
    telemetry_.triangles = im.tris.size();
    telemetry_.lights = im.lights.size();
    telemetry_.bvh_nodes = im.nodes.size();
    im.prepared = true;
}

Framebuffer Renderer::render_vulkan(const RenderScene& scene) {
    const auto start = std::chrono::steady_clock::now();
    prepare(scene);
    const auto& im = *impl_;
    const auto& s = im.settings;
    if (!s.width || !s.height || s.width > 8192 || s.height > 8192)
        throw std::invalid_argument("Vulkan requires dimensions from 1 to 8192");
    if (im.nodes.empty()) {
        auto sky = render(scene);
        telemetry_.gpu_backend_status = "CPU sky render: scene has no geometry";
        return sky;
    }
    Framebuffer frame{s.width, s.height};
    frame.pixels.resize(static_cast<usize>(s.width)*s.height*4);
    std::vector<math::Vec4> data;
    const auto append = [&](Vec3 v, float w = 0) { data.emplace_back(v.x,v.y,v.z,w); };
    for (const auto& node : im.nodes) {
        append(node.lo, std::bit_cast<float>(node.first));
        append(node.hi, std::bit_cast<float>(node.count));
    }
    // Store each embedded image once, followed by its packed RGBA8 pixels.
    std::unordered_map<const GlbTexture*, u32> packed_textures;
    const auto pack_texture = [&](const auto& map) -> u32 {
        if (!map || !map->valid()) return 0;
        if (const auto found = packed_textures.find(map.get()); found != packed_textures.end())
            return found->second;
        const auto offset = static_cast<u32>(data.size());
        data.emplace_back(static_cast<float>(map->width), static_cast<float>(map->height), 0.f, 0.f);
        const usize first = data.size();
        data.resize(first + (map->rgba.size() + 15) / 16);
        std::memcpy(data.data() + first, map->rgba.data(), map->rgba.size());
        packed_textures.emplace(map.get(), offset);
        return offset;
    };
    struct TextureOffsets { u32 base, normal, emission; };
    std::vector<TextureOffsets> textures;
    for (const auto& material : im.materials) {
        textures.push_back({pack_texture(material.base_map), pack_texture(material.normal_map),
                            pack_texture(material.emission_map)});
    }
    // Two environment records precede the lights. Keep push constants within 128 bytes.
    const auto skyStart = static_cast<u32>(data.size());
    data.insert(data.end(), im.daylight.sky.begin(), im.daylight.sky.end());
    data.emplace_back(std::bit_cast<float>(im.daylight.sky.empty() ? 0u : skyStart),
                      float(Daylight::width), float(Daylight::height), s.indirect_diffuse ? 1.f : 0.f);
    append(s.ground_color, static_cast<float>(std::min(s.max_bounces, 8u)));
    for (const auto& light : im.lights) {
        const bool point = light.type != LightType::Directional;
        append(point ? light.position : -light.direction, point ? 1.f : 0.f);
        const float spread = point ? std::max(0.f, light.radius) :
            std::tan(std::clamp(light.sun_angular_radius_deg, 0.f, 85.f)*kPi/180.f);
        append(light.color * light.intensity, s.soft_shadows_enabled ? spread : 0.f);
    }
    const auto offset = static_cast<u32>(data.size());
    for (const auto id : im.order) {
        const auto& tri = im.tris[id];
        const auto& mat = im.materials[tri.material];
        append(tri.p[0]);
        append(tri.p[1]-tri.p[0]);
        append(tri.p[2]-tri.p[0]);
        for (auto normal : tri.n) append(normal);
        append(vmul(mat.albedo,(tri.tint[0]+tri.tint[1]+tri.tint[2])/3.f), mat.roughness);
        append(mat.emission, mat.metallic);
        data.emplace_back(tri.uv[0].x, tri.uv[0].y, tri.uv[1].x, tri.uv[1].y);
        const auto maps = textures[tri.material];
        data.emplace_back(tri.uv[2].x, tri.uv[2].y, std::bit_cast<float>(maps.base),
                          std::bit_cast<float>(maps.normal));
        data.emplace_back(std::bit_cast<float>(maps.emission), 0.f, 0.f, 0.f);
    }
    Vec3 forward, right, up;
    im.camera.compute_basis(forward, right, up);
    const float scale = im.camera.orthographic_size > 0 ? im.camera.orthographic_size :
                        std::tan(im.camera.fov_y_deg*kPi/360.f);
    const auto vector = [](Vec3 v, float w = 0) { return math::Vec4{v.x,v.y,v.z,w}; };
    VulkanCamera camera{
        vector(im.camera.position, s.ray_traced_shadows ? 1.f : 0.f), vector(forward,s.exposure),
        vector(right*(scale*s.width/s.height), im.camera.near_clip), vector(up*scale, im.camera.far_clip),
        {s.width,s.height,offset,static_cast<u32>(im.lights.size())},
        vector(s.sky_zenith, im.camera.orthographic_size),
        vector(s.sky_horizon, static_cast<float>(std::clamp(s.samples_per_pixel, 1u, 256u))),
        vector(s.fog_color,s.fog_density)};
    try {
        dispatch_vulkan(data, camera, frame, telemetry_.gpu_backend_status);
    } catch (const std::runtime_error& error) {
        auto fallback = render(scene);
        telemetry_.gpu_backend_status = std::string("CPU fallback: ") + error.what();
        return fallback;
    }
    telemetry_.backend = "vulkan-compute";
    telemetry_.primary_rays = static_cast<usize>(s.width)*s.height*std::clamp(s.samples_per_pixel, 1u, 256u);
    telemetry_.render_time_ms = std::chrono::duration<double,std::milli>(
        std::chrono::steady_clock::now()-start).count();
    return frame;
}

Framebuffer Renderer::render(const RenderScene& scene) {
    if (!impl_->prepared) prepare(scene);
    Impl& im = *impl_;
    const RenderSettings& s = im.settings;
    Framebuffer fb;
    fb.width = std::max<u32>(1, s.width);
    fb.height = std::max<u32>(1, s.height);
    const usize pixel_count = static_cast<usize>(fb.width) * fb.height;
    fb.pixels.resize(pixel_count * 4);

    im.counters.primary = 0;
    im.counters.shadow = 0;
    im.counters.bounce = 0;
    im.counters.tri_tests = 0;

    Vec3 forward, right, up;
    im.camera.compute_basis(forward, right, up);
    const bool ortho = im.camera.orthographic_size > 0;
    const f32 tan_half = ortho ? im.camera.orthographic_size : std::tan(im.camera.fov_y_deg * 0.5f * kPi / 180.0f);
    const f32 aspect = static_cast<f32>(fb.width) / static_cast<f32>(fb.height);
    const u32 spp = std::max<u32>(1, s.samples_per_pixel);

    const bool filter = s.indirect_diffuse && spp > 1;
    unsigned hw = std::thread::hardware_concurrency();
    u32 workers = s.worker_threads > 0 ? s.worker_threads : std::max(1u, hw);
    workers = std::min<u32>(workers, fb.height);

    struct LumStats {
        bool any = false;
        f32 min_v = kInf;
        f32 max_v = -kInf;
        double sum = 0.0;
        void add(f32 v) {
            if (!any) {
                any = true;
                min_v = max_v = v;
            } else {
                min_v = std::min(min_v, v);
                max_v = std::max(max_v, v);
            }
            sum += v;
        }
        void merge(const LumStats& other) {
            if (!other.any) return;
            if (!any) {
                *this = other;
            } else {
                min_v = std::min(min_v, other.min_v);
                max_v = std::max(max_v, other.max_v);
                sum += other.sum;
            }
        }
    };

    const auto t0 = std::chrono::steady_clock::now();
    auto write_pixel = [&](usize idx, Vec3 c, LumStats& stats) {
        const Vec3 mapped = im.tonemap(c);
        fb.pixels[idx * 4 + 0] = linear_to_srgb_u8(mapped.x);
        fb.pixels[idx * 4 + 1] = linear_to_srgb_u8(mapped.y);
        fb.pixels[idx * 4 + 2] = linear_to_srgb_u8(mapped.z);
        fb.pixels[idx * 4 + 3] = 255;
        stats.add(0.2126f * mapped.x + 0.7152f * mapped.y + 0.0722f * mapped.z);
    };

    LumStats total_lum;
    auto trace_row_range = [&](u32 row_begin, u32 row_end, u32 halo_start,
                               std::vector<Impl::Lighting>& layers, std::vector<Vec3>& direct) {
        if (row_begin >= row_end) return;
        std::atomic<u32> next_row{row_begin};
        const u32 band_workers = std::min<u32>(workers, row_end - row_begin);
        std::vector<LumStats> worker_lum(band_workers);
        auto worker = [&](u32 wid) {
            usize primary = 0, shadows = 0, bounces = 0, tests = 0;
            LumStats local_lum;
            for (;;) {
                const u32 y = next_row.fetch_add(1, std::memory_order_relaxed);
                if (y >= row_end) break;
                const usize local_row = static_cast<usize>(y - halo_start) * fb.width;
                for (u32 x = 0; x < fb.width; ++x) {
                    Rng rng(y * fb.width + x + 1);
                    Vec3 accum{0, 0, 0};
                    const usize local_idx = local_row + x;
                    if (filter) layers[local_idx] = Impl::Lighting{};
                    for (u32 sIdx = 0; sIdx < spp; ++sIdx) {
                        const f32 jx = (rng.uniform() - 0.5f) * (spp > 1 ? 1.0f : 0.0f);
                        const f32 jy = (rng.uniform() - 0.5f) * (spp > 1 ? 1.0f : 0.0f);
                        const f32 px = (static_cast<f32>(x) + 0.5f + jx) / static_cast<f32>(fb.width);
                        const f32 py = (static_cast<f32>(y) + 0.5f + jy) / static_cast<f32>(fb.height);
                        const f32 u = (2.0f * px - 1.0f) * aspect * tan_half;
                        const f32 v = (1.0f - 2.0f * py) * tan_half;
                        const Vec3 offset = right * u + up * v;
                        const Vec3 dir = ortho ? forward : (forward + offset).normalized();
                        const f32 cosine = std::max(0.001f, math::dot(dir, forward));
                        const Vec3 origin = im.camera.position + (ortho ? offset : Vec3{}) +
                                            dir * (im.camera.near_clip / cosine);
                        const f32 limit = (im.camera.far_clip - im.camera.near_clip) / cosine;
                        ++primary;
                        accum += im.trace(origin, dir, 0, rng, bounces, shadows, tests, false,
                                          filter ? &layers[local_idx] : nullptr, limit);
                    }
                    Vec3 c = accum * (1.0f / static_cast<f32>(spp));
                    if (filter) {
                        direct[local_idx] = c;
                        layers[local_idx].indirect *= 1.0f / static_cast<f32>(spp);
                        continue;
                    }
                    write_pixel(static_cast<usize>(y) * fb.width + x, c, local_lum);
                }
            }
            worker_lum[wid] = local_lum;
            im.counters.primary += primary;
            im.counters.shadow += shadows;
            im.counters.bounce += bounces;
            im.counters.tri_tests += tests;
        };

        std::vector<std::thread> pool;
        pool.reserve(band_workers > 1 ? band_workers - 1 : 0);
        for (u32 i = 1; i < band_workers; ++i) pool.emplace_back(worker, i);
        worker(0);
        for (auto& t : pool) t.join();
        if (!filter) {
            for (const auto& st : worker_lum) total_lum.merge(st);
        }
    };

    if (filter) {
        // Process the bilateral GI filter in 64-row bands (+2 halo rows top/bottom)
        // so 4K renders use ~14 MB instead of >400 MB for full-frame GI buffers.
        constexpr u32 kFilterBand = 64;
        const u32 buf_rows = std::min<u32>(fb.height, kFilterBand + 4);
        std::vector<Impl::Lighting> layers(static_cast<usize>(buf_rows) * fb.width);
        std::vector<Vec3> direct(static_cast<usize>(buf_rows) * fb.width);
        u32 prev_halo_start = 0;
        u32 prev_halo_end = 0;
        for (u32 band_start = 0; band_start < fb.height; band_start += kFilterBand) {
            const u32 band_end = std::min<u32>(fb.height, band_start + kFilterBand);
            const u32 halo_start = band_start >= 2 ? band_start - 2 : 0;
            const u32 halo_end = std::min<u32>(fb.height, band_end + 2);
            if (band_start > 0 && prev_halo_end > halo_start) {
                const u32 keep_rows = prev_halo_end - halo_start;
                const usize src_off = static_cast<usize>(halo_start - prev_halo_start) * fb.width;
                const usize count = static_cast<usize>(keep_rows) * fb.width;
                std::copy_n(layers.data() + src_off, count, layers.data());
                std::copy_n(direct.data() + src_off, count, direct.data());
            }
            const u32 trace_start = std::max(halo_start, prev_halo_end);
            trace_row_range(trace_start, halo_end, halo_start, layers, direct);
            // Filter only bounced light. Reject neighbours across silhouettes and material edges.
            for (u32 y = band_start; y < band_end; ++y) {
                const usize local_row = static_cast<usize>(y - halo_start) * fb.width;
                for (u32 x = 0; x < fb.width; ++x) {
                    const usize local_idx = local_row + x;
                    const auto& center = layers[local_idx];
                    Vec3 sum = center.indirect;
                    f32 weight = 1.0f;
                    if (center.depth > 0) {
                        for (int dy = -2; dy <= 2; ++dy) {
                            for (int dx = -2; dx <= 2; ++dx) {
                                if (!dx && !dy) continue;
                                const i64 row = static_cast<i64>(y) + dy;
                                const i64 col = static_cast<i64>(x) + dx;
                                if (row < 0 || row >= static_cast<i64>(fb.height) ||
                                    col < 0 || col >= static_cast<i64>(fb.width)) continue;
                                const auto& other = layers[static_cast<usize>(static_cast<u32>(row) - halo_start) * fb.width + static_cast<u32>(col)];
                                if (std::fabs(other.depth - center.depth) > center.depth * 0.025f ||
                                    math::dot(other.normal, center.normal) < 0.94f ||
                                    (other.albedo - center.albedo).length() > 0.12f) continue;
                                const f32 factor = 1.0f / (1.0f + dx * dx + dy * dy);
                                sum += other.indirect * factor;
                                weight += factor;
                            }
                        }
                    }
                    const f32 fog = std::exp(-s.fog_density * center.depth);
                    write_pixel(static_cast<usize>(y) * fb.width + x, direct[local_idx] + sum * (fog / weight), total_lum);
                }
            }
            prev_halo_start = halo_start;
            prev_halo_end = halo_end;
        }
    } else {
        std::vector<Impl::Lighting> no_layers;
        std::vector<Vec3> no_direct;
        trace_row_range(0, fb.height, 0, no_layers, no_direct);
    }
    const auto t1 = std::chrono::steady_clock::now();

    telemetry_.backend = "cpu-raytracer";
    telemetry_.render_time_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    telemetry_.primary_rays = im.counters.primary;
    telemetry_.shadow_rays = im.counters.shadow;
    telemetry_.bounce_rays = im.counters.bounce;
    telemetry_.ray_triangle_tests = im.counters.tri_tests;
    telemetry_.worker_threads = workers;
    telemetry_.gpu_devices_detected = detect_gpu_devices();
    telemetry_.gpu_backend_status = "not configured: CPU ray tracing used";
    if (total_lum.any) {
        telemetry_.min_luminance = total_lum.min_v;
        telemetry_.max_luminance = total_lum.max_v;
        telemetry_.average_luminance = static_cast<f32>(total_lum.sum / static_cast<double>(pixel_count));
    }
    return fb;
}

bool Renderer::write_png(const Framebuffer& buffer, const std::string& path, std::string* error) const {
    if (!buffer.valid()) {
        if (error) *error = "framebuffer is empty";
        return false;
    }
    return write_png_file(path, buffer.width, buffer.height, buffer.pixels, error);
}

RenderScene build_demo_scene(const RenderSettings& settings) {
    RenderScene scene;
    scene.settings = settings;

    PrimitiveParams terrain_params;
    terrain_params.grid_x = 48;
    terrain_params.grid_z = 48;
    terrain_params.size = 12.0f;
    terrain_params.terrain_amplitude = 0.8f;
    terrain_params.seed = 7;
    Mesh ground = create_terrain(terrain_params);
    scene.meshes.push_back(ground);
    Material grass;
    grass.albedo = {0.25f, 0.42f, 0.18f};
    grass.roughness = 0.9f;
    scene.materials.push_back(grass);

    const struct { Vec3 at; Vec3 albedo; f32 rough; f32 metal; } spheres[] = {
        {{-2.2f, 1.0f, 0.0f}, {0.95f, 0.78f, 0.35f}, 0.12f, 1.0f},  // gold
        {{0.0f, 1.0f, -0.6f}, {0.8f, 0.82f, 0.9f}, 0.35f, 0.0f},    // satin plastic
        {{2.2f, 1.0f, 0.2f}, {0.12f, 0.35f, 0.75f}, 0.05f, 0.9f},   // blue mirror
    };
    for (const auto& s : spheres) {
        PrimitiveParams sp;
        sp.size = 1.0f;
        sp.segments = 48;
        sp.rings = 32;
        Mesh sphere = create_sphere(sp);
        sphere.transform = math::Transform(s.at).to_matrix();
        scene.meshes.push_back(sphere);
        Material m;
        m.albedo = s.albedo;
        m.roughness = s.rough;
        m.metallic = s.metal;
        scene.materials.push_back(m);
    }

    Light sun;
    sun.type = LightType::Directional;
    sun.direction = Vec3{-0.45f, -0.75f, -0.35f}.normalized();
    sun.color = {1.0f, 0.95f, 0.88f};
    sun.intensity = 2.6f;
    sun.sun_angular_radius_deg = 0.8f;
    scene.lights.push_back(sun);

    scene.camera.position = {0.0f, 3.2f, 8.0f};
    scene.camera.target = {0.0f, 0.8f, 0.0f};
    scene.camera.fov_y_deg = 45.0f;
    return scene;
}

} // namespace render
} // namespace neon
