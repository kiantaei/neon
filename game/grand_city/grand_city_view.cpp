// =============================================================================
// NEON: GRAND CITY - GPU view implementation
// =============================================================================
#ifdef _WIN32
#include "grand_city_view.h"

#include "core/platform/fs.h"
#include "render/procedural_texture.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numeric>

namespace neon {
namespace gcity {

namespace {

using render::Material;
using render::ModelBuilder;
using render::TexStyle;
using math::Vec2;
using math::Vec3;
using math::Mat4;
using gpu::Color4;
using gpu::DrawItem;

Vec3 forward_of(f32 yaw) { return {std::sin(yaw), 0.0f, std::cos(yaw)}; }
Vec3 right_of(f32 yaw) { return {std::cos(yaw), 0.0f, -std::sin(yaw)}; }

constexpr f32 PI = 3.14159265358979323846f;

Mat4 rot_y(f32 a) { return Mat4::rotation_axis({0, 1, 0}, a); }
Mat4 rot_x(f32 a) { return Mat4::rotation_axis({1, 0, 0}, a); }
Mat4 rot_z(f32 a) { return Mat4::rotation_axis({0, 0, 1}, a); }
Mat4 trans(const Vec3& t) { return Mat4::translation(t); }
Mat4 scale_m(const Vec3& s) { return Mat4::scaling(s); }

Color4 rgba(f32 r, f32 g, f32 b, f32 a = 1.0f) { return Color4{r, g, b, a}; }

Mat4 basis_mat(const Vec3& c0, const Vec3& c1, const Vec3& c2, const Vec3& t) {
    Mat4 m = Mat4::identity();
    m.m[0] = c0.x; m.m[1] = c0.y; m.m[2] = c0.z; m.m[3] = 0.0f;
    m.m[4] = c1.x; m.m[5] = c1.y; m.m[6] = c1.z; m.m[7] = 0.0f;
    m.m[8] = c2.x; m.m[9] = c2.y; m.m[10] = c2.z; m.m[11] = 0.0f;
    m.m[12] = t.x; m.m[13] = t.y; m.m[14] = t.z; m.m[15] = 1.0f;
    return m;
}

// Ground quad with +Y normal: a=(x0,z0), b=(x0,z1), c=(x1,z1), d=(x1,z0).
// u runs along X, v runs along Z.
void tile_quad(ModelBuilder& mb, f32 x0, f32 z0, f32 x1, f32 z1, f32 y,
               f32 u_per_m, f32 v_per_m, const Vec3& col = Vec3(1, 1, 1)) {
    const f32 us = (x1 - x0) * u_per_m;
    const f32 vs = (z1 - z0) * v_per_m;
    mb.quad_uv({x0, y, z0}, {x0, y, z1}, {x1, y, z1}, {x1, y, z0}, col,
               {0.0f, 0.0f}, {0.0f, vs}, {us, vs}, {us, 0.0f});
}

// Road lane quad along Z (avenue): u across X (edge lines at u=0/1), v along Z.
void road_quad_z(ModelBuilder& mb, f32 cx, f32 z0, f32 z1, f32 y, f32 hw,
                 f32 v0, f32 v1, const Vec3& col = Vec3(1, 1, 1)) {
    mb.quad_uv({cx - hw, y, z0}, {cx - hw, y, z1}, {cx + hw, y, z1}, {cx + hw, y, z0}, col,
               {0.0f, v0}, {0.0f, v1}, {1.0f, v1}, {1.0f, v0});
}

// Road lane quad along X (street): u across Z, v along X.
void road_quad_x(ModelBuilder& mb, f32 cz, f32 x0, f32 x1, f32 y, f32 hw,
                 f32 v0, f32 v1, const Vec3& col = Vec3(1, 1, 1)) {
    mb.quad_uv({x0, y, cz + hw}, {x1, y, cz + hw}, {x1, y, cz - hw}, {x0, y, cz - hw}, col,
               {0.0f, v0}, {0.0f, v1}, {1.0f, v1}, {1.0f, v0});
}

// Vertical wall from A->B where cross(B-A, +Y) points outward.
// v=0 is placed at the TOP (yt), v=v_span at the BOTTOM (yb).
void wall_quad(ModelBuilder& mb, f32 ax, f32 az, f32 bx, f32 bz, f32 yb, f32 yt,
               f32 u_span, f32 v_span, const Vec3& col = Vec3(1, 1, 1)) {
    mb.quad_uv({ax, yb, az}, {bx, yb, bz}, {bx, yt, bz}, {ax, yt, az}, col,
               {0.0f, v_span}, {u_span, v_span}, {u_span, 0.0f}, {0.0f, 0.0f});
}

// Perimeter walls with correct horizontal tile count for each side's length.
void perimeter_walls(ModelBuilder& mb, f32 x0, f32 z0, f32 x1, f32 z1, f32 yb, f32 yt,
                     f32 tile_u, f32 tile_v, const Vec3& col = Vec3(1, 1, 1)) {
    const f32 w = x1 - x0, d = z1 - z0, h = yt - yb;
    const f32 us_x = std::max(1.0f, std::round(w / std::max(tile_u, 0.5f)));
    const f32 us_z = std::max(1.0f, std::round(d / std::max(tile_u, 0.5f)));
    const f32 vs = std::max(1.0f, std::round(h / std::max(tile_v, 0.5f)));
    wall_quad(mb, x1, z0, x0, z0, yb, yt, us_x, vs, col); // south (-Z)
    wall_quad(mb, x0, z0, x0, z1, yb, yt, us_z, vs, col); // west  (-X)
    wall_quad(mb, x0, z1, x1, z1, yb, yt, us_x, vs, col); // north (+Z)
    wall_quad(mb, x1, z1, x1, z0, yb, yt, us_z, vs, col); // east  (+X)
}

void four_walls_equal(ModelBuilder& mb, f32 x0, f32 z0, f32 x1, f32 z1, f32 yb, f32 yt,
                      f32 us_x, f32 us_z, f32 vs, const Vec3& col = Vec3(1, 1, 1)) {
    wall_quad(mb, x1, z0, x0, z0, yb, yt, us_x, vs, col);
    wall_quad(mb, x0, z0, x0, z1, yb, yt, us_z, vs, col);
    wall_quad(mb, x0, z1, x1, z1, yb, yt, us_x, vs, col);
    wall_quad(mb, x1, z1, x1, z0, yb, yt, us_z, vs, col);
}

f32 periodic_key(f32 h, const std::vector<std::pair<f32, f32>>& keys) {
    h = std::fmod(h + 24.0f, 24.0f);
    for (size_t i = 0; i + 1 < keys.size(); ++i) {
        f32 h0 = keys[i].first, h1 = keys[i + 1].first;
        if (h >= h0 && h <= h1) {
            f32 t = (h1 > h0) ? (h - h0) / (h1 - h0) : 0.0f;
            t = t * t * (3.0f - 2.0f * t);
            return keys[i].second + (keys[i + 1].second - keys[i].second) * t;
        }
    }
    return keys.back().second;
}

Vec3 periodic_key3(f32 h, const std::vector<std::pair<f32, Vec3>>& keys) {
    h = std::fmod(h + 24.0f, 24.0f);
    for (size_t i = 0; i + 1 < keys.size(); ++i) {
        f32 h0 = keys[i].first, h1 = keys[i + 1].first;
        if (h >= h0 && h <= h1) {
            f32 t = (h1 > h0) ? (h - h0) / (h1 - h0) : 0.0f;
            t = t * t * (3.0f - 2.0f * t);
            return keys[i].second + (keys[i + 1].second - keys[i].second) * t;
        }
    }
    return keys.back().second;
}

} // namespace

// ---- Lifecycle -----------------------------------------------------------------

GameView::~GameView() { shutdown(); }

f32 GameView::clamp01(f32 v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
Vec3 GameView::lerp3(const Vec3& a, const Vec3& b, f32 t) { return a + (b - a) * t; }

f32 GameView::rand01() {
    rng_ = rng_ * 1664525u + 1013904223u;
    return static_cast<f32>((rng_ >> 8) & 0xFFFFFFu) / 16777216.0f;
}

f32 GameView::rand_range(f32 a, f32 b) { return a + (b - a) * rand01(); }

bool GameView::initialize(gpu::Renderer& renderer, const std::string& asset_dir, const Sim& sim,
                          std::string* error) {
    r_ = &renderer;
    gs_ = render::GraphicsSettings::for_preset(render::GraphicsQualityPreset::ExtraHigh);
    if (!apply_graphics(gs_, error)) return false;
    applied_tex_res_ = static_cast<u32>(gs_.texture_resolution);
    asset_dir_ = asset_dir;
    city_dir_ = fs::join(asset_dir, "city");

    auto load_req = [&](const std::string& path, gpu::GpuModel& out, f32 target, int fit,
                        bool ground) -> bool {
        std::string e;
        if (!r_->load_glb_model(path, out, target, fit, ground, &e)) {
            if (error) *error = path + ": " + e;
            return false;
        }
        return true;
    };
    auto city_file = [&](const char* name) { return fs::join(city_dir_, std::string(name) + ".glb"); };

    static const char* car_files[8] = {
        "SportsCar", "SuperCar", "MuscleCar", "PoliceCar", "TaxiCar", "SuvCar", "VanCar", "TruckCar"
    };
    for (int i = 0; i < 8; ++i) {
        if (!load_req(city_file(car_files[i]), cars_[i], 0.0f, 0, true)) return false;
    }
    if (!load_req(city_file("Helicopter"), heli_, 0.0f, 0, true)) return false;
    if (!load_req(city_file("PoliceHelicopter"), police_heli_, 0.0f, 0, true)) return false;
    if (!load_req(city_file("Speedboat"), boat_, 0.0f, 0, true)) return false;
    if (!load_req(city_file("HeroCharacter"), hero_char_, 0.0f, 0, true)) return false;
    if (!load_req(city_file("PoliceOfficer"), cop_char_, 0.0f, 0, true)) return false;
    if (!load_req(city_file("PalmTree"), palm_, 0.0f, 0, true)) return false;
    if (!load_req(city_file("ParkTree"), park_tree_, 0.0f, 0, true)) return false;
    if (!load_req(city_file("StreetLamp"), lamp_, 0.0f, 0, true)) return false;
    if (!load_req(city_file("TrafficLight"), tlight_, 0.0f, 0, true)) return false;
    for (int i = 0; i < 4; ++i) {
        if (!load_req(city_file(("NeonBillboard" + std::to_string(i)).c_str()), billboards_[i], 0.0f, 0, true))
            return false;
    }
    if (!load_req(city_file("StuntRamp"), ramp_, 0.0f, 0, true)) return false;
    if (!load_req(city_file("StreetBench"), bench_, 0.0f, 0, true)) return false;
    if (!load_req(city_file("Hydrant"), hydrant_, 0.0f, 0, true)) return false;
    if (!load_req(city_file("Dumpster"), dumpster_, 0.0f, 0, true)) return false;
    if (!load_req(city_file("BusStop"), busstop_, 0.0f, 0, true)) return false;
    if (!load_req(city_file("Helipad"), helipad_, 0.0f, 0, true)) return false;
    if (!load_req(city_file("ContainerRed"), containers_[0], 0.0f, 0, true)) return false;
    if (!load_req(city_file("ContainerBlue"), containers_[1], 0.0f, 0, true)) return false;
    if (!load_req(city_file("ContainerTeal"), containers_[2], 0.0f, 0, true)) return false;

    // Slot 0 = NeonInterceptor (signature custom hero car; falls back to SportsCar model at draw time if missing).
    custom_models_.emplace_back();
    std::string hero_err;
    if (!r_->load_glb_model(fs::join(asset_dir, "NeonInterceptor.glb"), custom_models_.back(), 0.0f, 0, true, &hero_err)) {
        if (custom_models_.back().loaded) custom_models_.back().destroy();
    }

    // Auto-discover user custom car .glb drops in assets/models/custom/*.glb.
    const std::string custom_dir = fs::join(asset_dir, "custom");
    if (fs::is_dir(custom_dir)) {
        std::vector<std::string> files = fs::list_dir(custom_dir, false);
        std::sort(files.begin(), files.end());
        for (const auto& f : files) {
            std::string p = (f.size() > 2 && f[1] == ':') || f[0] == '/' || f[0] == '\\' ? f : fs::join(custom_dir, f);
            if (fs::ext(p) != ".glb" && fs::ext(p) != ".GLB") continue;
            add_custom_vehicle_glb(p, nullptr);
        }
    }

    build_primitive_meshes();
    build_static_city(sim);
    return true;
}

int GameView::add_custom_vehicle_glb(const std::string& path, std::string* error) {
    gpu::GpuModel m;
    std::string e;
    if (!r_->load_glb_model(path, m, 4.7f, 1, true, &e)) {
        if (error) *error = path + ": " + e;
        return -1;
    }
    custom_models_.push_back(std::move(m));
    return static_cast<int>(custom_models_.size()) - 1;
}

void GameView::shutdown() {
    if (!r_) return;
    for (auto& m : cars_) if (m.loaded) m.destroy();
    if (heli_.loaded) heli_.destroy();
    if (police_heli_.loaded) police_heli_.destroy();
    if (boat_.loaded) boat_.destroy();
    if (hero_char_.loaded) hero_char_.destroy();
    if (cop_char_.loaded) cop_char_.destroy();
    if (palm_.loaded) palm_.destroy();
    if (park_tree_.loaded) park_tree_.destroy();
    if (lamp_.loaded) lamp_.destroy();
    if (tlight_.loaded) tlight_.destroy();
    for (auto& m : billboards_) if (m.loaded) m.destroy();
    if (ramp_.loaded) ramp_.destroy();
    if (bench_.loaded) bench_.destroy();
    if (hydrant_.loaded) hydrant_.destroy();
    if (dumpster_.loaded) dumpster_.destroy();
    if (busstop_.loaded) busstop_.destroy();
    if (helipad_.loaded) helipad_.destroy();
    for (auto& m : containers_) if (m.loaded) m.destroy();
    for (auto& m : custom_models_) if (m.loaded) m.destroy();
    custom_models_.clear();
    for (auto& s : static_meshes_) r_->destroy_mesh(s.mesh);
    static_meshes_.clear();
    r_->destroy_mesh(cone_mesh_);
    r_->destroy_mesh(marker_mesh_);
    r_->destroy_mesh(skid_mesh_);
    r_->destroy_mesh(ring_mesh_);
    r_->destroy_mesh(octa_mesh_);
    r_->destroy_mesh(rain_mesh_);
    r_->destroy_mesh(crate_mesh_);
    r_ = nullptr;
}

// ---- Primitive helper meshes ------------------------------------------------------

void GameView::build_primitive_meshes() {
    {
        ModelBuilder mb;
        mb.material = Material{{1, 1, 1}, 0.5f, 0.0f, {0, 0, 0}};
        mb.cylinder({0, 0, 0}, {0, -1, 0}, 0.03f, 1.0f, 28, {1, 1, 1}, false);
        r_->create_mesh(mb.mesh, mb.material, cone_mesh_, nullptr, nullptr, nullptr);
    }
    {
        ModelBuilder mb;
        mb.material = Material{{1, 1, 1}, 0.5f, 0.0f, {0, 0, 0}};
        mb.cylinder({0, 1, 0}, {0, 0, 0}, 1.0f, 1.0f, 32, {1, 1, 1}, false);
        r_->create_mesh(mb.mesh, mb.material, marker_mesh_, nullptr, nullptr, nullptr);
    }
    {
        ModelBuilder mb;
        mb.material = Material{{0.03f, 0.03f, 0.035f}, 0.95f, 0.0f, {0, 0, 0}};
        mb.quad_uv({-0.14f, 0, -0.5f}, {-0.14f, 0, 0.5f}, {0.14f, 0, 0.5f}, {0.14f, 0, -0.5f},
                   {1, 1, 1}, {0, 0}, {0, 1}, {1, 1}, {1, 0});
        r_->create_mesh(mb.mesh, mb.material, skid_mesh_, nullptr, nullptr, nullptr);
    }
    {
        // Flat annulus in XZ with +Y normals: (a, b, c, d) has a=(r_in,a0), b=(r_in,a1), c=(r_out,a1), d=(r_out,a0).
        ModelBuilder mb;
        mb.material = Material{{1, 1, 1}, 0.4f, 0.0f, {0, 0, 0}};
        const int seg = 40;
        for (int i = 0; i < seg; ++i) {
            const f32 a0 = 2.0f * PI * i / seg, a1 = 2.0f * PI * (i + 1) / seg;
            const f32 c0 = std::cos(a0), s0 = std::sin(a0), c1 = std::cos(a1), s1 = std::sin(a1);
            Vec3 a(c0 * 0.84f, 0, s0 * 0.84f), b(c1 * 0.84f, 0, s1 * 0.84f);
            Vec3 c(c1, 0, s1), d(c0, 0, s0);
            mb.quad_uv(a, b, c, d, {1, 1, 1}, {0, 0}, {1, 0}, {1, 1}, {0, 1});
        }
        r_->create_mesh(mb.mesh, mb.material, ring_mesh_, nullptr, nullptr, nullptr);
    }
    {
        render::Mesh m;
        const Vec3 top(0, 1, 0), bot(0, -1, 0);
        const Vec3 eq[4] = {{1, 0, 0}, {0, 0, 1}, {-1, 0, 0}, {0, 0, -1}};
        auto add_tri = [&](Vec3 p0, Vec3 p1, Vec3 p2) {
            Vec3 n = math::cross(p1 - p0, p2 - p0).normalized();
            u32 base = static_cast<u32>(m.vertices.size());
            for (Vec3 p : {p0, p1, p2}) {
                render::Vertex v; v.position = p; v.normal = n; v.uv = {0.5f, 0.5f}; v.color = {1, 1, 1};
                m.vertices.push_back(v);
            }
            m.indices.insert(m.indices.end(), {base, base + 1, base + 2});
        };
        for (int i = 0; i < 4; ++i) {
            int j = (i + 1) % 4;
            add_tri(top, eq[j], eq[i]);
            add_tri(bot, eq[i], eq[j]);
        }
        Material mat{{1, 1, 1}, 0.18f, 0.35f, {0, 0, 0}};
        r_->create_mesh(m, mat, octa_mesh_, nullptr, nullptr, nullptr);
    }
    {
        ModelBuilder mb;
        mb.material = Material{{0.65f, 0.74f, 0.90f}, 0.5f, 0.0f, {0, 0, 0}};
        mb.quad_uv({-0.016f, -0.65f, 0}, {0.016f, -0.65f, 0}, {0.016f, 0.65f, 0}, {-0.016f, 0.65f, 0},
                   {1, 1, 1}, {0, 1}, {1, 1}, {1, 0}, {0, 0});
        mb.quad_uv({0.016f, -0.65f, 0.002f}, {-0.016f, -0.65f, 0.002f}, {-0.016f, 0.65f, 0.002f}, {0.016f, 0.65f, 0.002f},
                   {1, 1, 1}, {0, 1}, {1, 1}, {1, 0}, {0, 0});
        r_->create_mesh(mb.mesh, mb.material, rain_mesh_, nullptr, nullptr, nullptr);
    }
    {
        ModelBuilder mb;
        mb.material = Material{{0.46f, 0.31f, 0.18f}, 0.8f, 0.0f, {0, 0, 0}};
        mb.box({0, 0.5f, 0}, {0.5f, 0.5f, 0.5f}, {1, 1, 1}, 1.0f);
        mb.box({0, 0.52f, 0}, {0.53f, 0.04f, 0.53f}, {0.3f, 0.25f, 0.2f}, 0.0f);
        r_->create_mesh(mb.mesh, mb.material, crate_mesh_, nullptr, nullptr, nullptr);
    }
}

// ---- Static city baker ------------------------------------------------------------

void GameView::build_static_city(const Sim& sim) {
    for (auto& s : static_meshes_) r_->destroy_mesh(s.mesh);
    static_meshes_.clear();

    struct Bucket {
        ModelBuilder mb;
        StaticLayer layer = StaticLayer::Normal;
        u32 flags = 0;
        render::PbrTextureSet tex;
        bool has_tex = false;
        f32 rough = 0.85f, metal = 0.0f;
    };
    std::vector<Bucket> buckets;
    const u32 base_tex_res = std::max(64u, applied_tex_res_);
    auto new_bucket = [&](StaticLayer layer, TexStyle style, TexStyle em_style, bool with_em,
                          f32 rough, f32 metal, f32 nstr, u32 seed, u32 size, u32 flags,
                          math::Vec3 tint = {1, 1, 1}) -> size_t {
        Bucket b;
        b.layer = layer;
        b.flags = flags;
        b.rough = rough;
        b.metal = metal;
        if (style != TexStyle::LampGlowWhite || with_em) {
            // Scale each bucket's texture resolution with the active texture quality
            // preset (base sizes above correspond to applied_tex_res_ == 512).
            u32 scaled = static_cast<u32>(std::lround(static_cast<double>(size) * base_tex_res / 512.0));
            scaled = std::max(64u, std::min(2048u, scaled));
            // Round up to a power of two for clean mip chains.
            u32 pot = 64u;
            while (pot < scaled) pot <<= 1;
            scaled = std::min(pot, std::min(2048u, base_tex_res));
            b.tex = render::make_pbr_texture_set(style, scaled, nstr, seed, tint, em_style, with_em);
            b.has_tex = true;
        }
        buckets.push_back(std::move(b));
        return buckets.size() - 1;
    };

    const size_t B_GROUND = new_bucket(StaticLayer::Normal, TexStyle::Concrete, TexStyle::LampGlowWhite, false, 0.92f, 0.0f, 2.0f, 11, 256, 0);
    const size_t B_ROAD = new_bucket(StaticLayer::Normal, TexStyle::RoadStraight, TexStyle::LampGlowWhite, false, 0.80f, 0.0f, 2.4f, 7, 512, 0);
    const size_t B_ASPHALT = new_bucket(StaticLayer::Normal, TexStyle::Asphalt, TexStyle::LampGlowWhite, false, 0.82f, 0.0f, 2.4f, 7, 512, 0);
    const size_t B_CROSS = new_bucket(StaticLayer::Normal, TexStyle::RoadCrosswalk, TexStyle::LampGlowWhite, false, 0.80f, 0.0f, 2.0f, 7, 256, 0);
    const size_t B_SIDEWALK = new_bucket(StaticLayer::Normal, TexStyle::Sidewalk, TexStyle::LampGlowWhite, false, 0.86f, 0.0f, 2.5f, 9, 256, 0);
    const size_t B_GRASS = new_bucket(StaticLayer::Normal, TexStyle::Grass, TexStyle::LampGlowWhite, false, 0.92f, 0.0f, 2.8f, 13, 256, 0);
    const size_t B_SAND = new_bucket(StaticLayer::Normal, TexStyle::Sand, TexStyle::LampGlowWhite, false, 0.95f, 0.0f, 2.5f, 21, 256, 0);
    const size_t B_WOOD = new_bucket(StaticLayer::Normal, TexStyle::WoodPlanks, TexStyle::LampGlowWhite, false, 0.78f, 0.0f, 2.8f, 17, 256, 0);
    const size_t B_ROOF = new_bucket(StaticLayer::Normal, TexStyle::Roof, TexStyle::LampGlowWhite, false, 0.88f, 0.0f, 2.5f, 23, 256, 0);
    const size_t B_METAL = new_bucket(StaticLayer::Normal, TexStyle::Concrete, TexStyle::LampGlowWhite, false, 0.42f, 0.55f, 1.5f, 71, 128, 0);

    // Facade buckets with matching lit-window emissive masks (same seed).
    const size_t B_FAC_GLASS_BLUE = new_bucket(StaticLayer::Windows, TexStyle::GlassTowerBlue, TexStyle::GlassTowerLit, true, 0.16f, 0.55f, 2.0f, 31, 512, 0);
    const size_t B_FAC_GLASS_TEAL = new_bucket(StaticLayer::Windows, TexStyle::GlassTowerTeal, TexStyle::GlassTowerLit, true, 0.15f, 0.58f, 2.0f, 37, 512, 0);
    const size_t B_FAC_GLASS_BRONZE = new_bucket(StaticLayer::Windows, TexStyle::GlassTowerBronze, TexStyle::GlassTowerLit, true, 0.18f, 0.52f, 2.0f, 41, 512, 0);
    const size_t B_FAC_RES = new_bucket(StaticLayer::Windows, TexStyle::BuildingWindows, TexStyle::ResidentialLit, true, 0.72f, 0.08f, 2.5f, 43, 512, 0);
    const size_t B_FAC_ART = new_bucket(StaticLayer::Windows, TexStyle::BuildingArtDeco, TexStyle::ArtDecoLit, true, 0.68f, 0.06f, 2.5f, 47, 512, 0);
    const size_t B_WAREHOUSE = new_bucket(StaticLayer::Normal, TexStyle::ContainerBlue, TexStyle::LampGlowWhite, false, 0.65f, 0.35f, 3.0f, 79, 256, 0);

    // Storefront buckets (6 neon accent colors for awnings + sign tube glow).
    static const Vec3 shop_cols[6] = {
        {0.95f, 0.16f, 0.22f}, {0.10f, 0.80f, 0.95f}, {0.95f, 0.22f, 0.75f},
        {1.00f, 0.62f, 0.10f}, {0.16f, 0.85f, 0.45f}, {0.42f, 0.30f, 1.00f}
    };
    std::vector<size_t> shop_idx;
    for (int i = 0; i < 6; ++i) {
        shop_idx.push_back(new_bucket(StaticLayer::ShopFront, TexStyle::ShopFront, TexStyle::ShopFrontEmissive,
                                     true, 0.42f, 0.12f, 2.2f, 61 + i, 256, 0, shop_cols[i]));
    }

    // Pure HDR neon vertex-colored unlit bucket (no texture -> albedo = vColor directly, DF_Unlit).
    const size_t B_NEON = new_bucket(StaticLayer::NeonHdr, TexStyle::LampGlowWhite, TexStyle::LampGlowWhite, false, 0.5f, 0.0f, 1.0f, 1, 64, gpu::DF_Unlit);
    buckets[B_NEON].has_tex = false;

    auto& mb_ground = buckets[B_GROUND].mb;
    auto& mb_road = buckets[B_ROAD].mb;
    auto& mb_asph = buckets[B_ASPHALT].mb;
    auto& mb_cross = buckets[B_CROSS].mb;
    auto& mb_side = buckets[B_SIDEWALK].mb;
    auto& mb_grass = buckets[B_GRASS].mb;
    auto& mb_sand = buckets[B_SAND].mb;
    auto& mb_wood = buckets[B_WOOD].mb;
    auto& mb_roof = buckets[B_ROOF].mb;
    auto& mb_metal = buckets[B_METAL].mb;
    auto& mb_neon = buckets[B_NEON].mb;

    // 1. Island base slab + seawalls (top y = -0.04 so roads at y=0 never z-fight).
    {
        const f32 x0 = -402.0f, x1 = Sim::BEACH_START_X + 0.5f, z0 = -428.0f, z1 = 428.0f;
        tile_quad(mb_ground, x0, z0, x1, z1, -0.04f, 1.0f / 18.0f, 1.0f / 18.0f, {0.78f, 0.78f, 0.80f});
        four_walls_equal(mb_ground, x0, z0, x1, z1, -3.8f, -0.04f, 40.0f, 44.0f, 1.0f, {0.65f, 0.64f, 0.62f});
    }

    // 2. Grid roads with intersection cutouts + crosswalks.
    auto vpos = [](f32 s) { return (s + 400.0f) / 20.0f; };
    const f32 city_min = Sim::GRID_START - Sim::BLOCK_HALF; // -369
    const f32 city_max = Sim::GRID_START + Sim::GRID_STEP * (Sim::GRID_LINES - 1) + Sim::BLOCK_HALF; // +329

    for (int i = 0; i < Sim::GRID_LINES; ++i) {
        const f32 ax = Sim::GRID_START + i * Sim::GRID_STEP;
        f32 seg_z0 = city_min;
        for (int j = 0; j <= Sim::GRID_LINES; ++j) {
            const f32 end_z = (j < Sim::GRID_LINES) ? (Sim::GRID_START + j * Sim::GRID_STEP - Sim::ROAD_HALF) : city_max;
            if (end_z > seg_z0 + 0.5f) {
                road_quad_z(mb_road, ax, seg_z0, end_z, 0.0f, Sim::ROAD_HALF, vpos(seg_z0), vpos(end_z));
            }
            if (j < Sim::GRID_LINES) {
                const f32 iz = Sim::GRID_START + j * Sim::GRID_STEP;
                for (f32 sgn : {-1.0f, 1.0f}) {
                    const f32 c0 = iz + sgn * 11.3f, c1 = iz + sgn * 14.2f;
                    road_quad_z(mb_cross, ax, std::min(c0, c1), std::max(c0, c1), 0.012f, Sim::ROAD_HALF - 1.4f, 0.0f, 1.0f);
                }
                seg_z0 = iz + Sim::ROAD_HALF;
            }
        }
        for (int j = 0; j < Sim::GRID_LINES; ++j) {
            const f32 iz = Sim::GRID_START + j * Sim::GRID_STEP;
            for (f32 sgn : {-1.0f, 1.0f}) {
                const f32 c0 = ax + sgn * 11.3f, c1 = ax + sgn * 14.2f;
                road_quad_x(mb_cross, iz, std::min(c0, c1), std::max(c0, c1), 0.012f, Sim::ROAD_HALF - 1.4f, 0.0f, 1.0f);
            }
        }
    }

    for (int j = 0; j < Sim::GRID_LINES; ++j) {
        const f32 sz = Sim::GRID_START + j * Sim::GRID_STEP;
        f32 seg_x0 = city_min;
        for (int i = 0; i < Sim::GRID_LINES; ++i) {
            const f32 ix = Sim::GRID_START + i * Sim::GRID_STEP;
            const f32 end_x = ix - Sim::ROAD_HALF;
            if (end_x > seg_x0 + 0.5f)
                road_quad_x(mb_road, sz, seg_x0, end_x, 0.0f, Sim::ROAD_HALF, vpos(seg_x0), vpos(end_x));
            seg_x0 = ix + Sim::ROAD_HALF;
        }
        if (327.0f > seg_x0) {
            road_quad_x(mb_asph, sz, seg_x0, 327.0f, 0.0f, Sim::ROAD_HALF, 0.0f, (327.0f - seg_x0) / 18.0f);
        }
    }
    for (int i = 0; i < Sim::GRID_LINES; ++i) {
        const f32 ax = Sim::GRID_START + i * Sim::GRID_STEP;
        for (int j = 0; j < Sim::GRID_LINES; ++j) {
            const f32 sz = Sim::GRID_START + j * Sim::GRID_STEP;
            tile_quad(mb_asph, ax - Sim::ROAD_HALF, sz - Sim::ROAD_HALF, ax + Sim::ROAD_HALF, sz + Sim::ROAD_HALF,
                      0.0f, 1.0f / 16.0f, 1.0f / 16.0f, {1, 1, 1});
        }
    }

    // Ocean Drive coastal boulevard (x in [327, 353], two 2-lane carriageways).
    {
        auto draw_ocean_seg = [&](f32 z0, f32 z1) {
            road_quad_z(mb_road, 333.5f, z0, z1, 0.0f, 6.5f, vpos(z0), vpos(z1));
            road_quad_z(mb_road, 346.5f, z0, z1, 0.0f, 6.5f, vpos(z0), vpos(z1));
        };
        f32 seg_z0 = city_min;
        for (int j = 0; j <= Sim::GRID_LINES; ++j) {
            const f32 end_z = (j < Sim::GRID_LINES) ? (Sim::GRID_START + j * Sim::GRID_STEP - Sim::ROAD_HALF) : city_max;
            if (end_z > seg_z0 + 0.5f) draw_ocean_seg(seg_z0, end_z);
            if (j < Sim::GRID_LINES) {
                const f32 iz = Sim::GRID_START + j * Sim::GRID_STEP;
                tile_quad(mb_asph, 327.0f, iz - Sim::ROAD_HALF, 353.0f, iz + Sim::ROAD_HALF, 0.0f, 1.0f / 16.0f, 1.0f / 16.0f);
                for (f32 sgn : {-1.0f, 1.0f}) {
                    const f32 c0 = iz + sgn * 11.3f, c1 = iz + sgn * 14.2f;
                    road_quad_z(mb_cross, 333.5f, std::min(c0, c1), std::max(c0, c1), 0.012f, 6.0f, 0.0f, 1.0f);
                    road_quad_z(mb_cross, 346.5f, std::min(c0, c1), std::max(c0, c1), 0.012f, 6.0f, 0.0f, 1.0f);
                }
                seg_z0 = iz + Sim::ROAD_HALF;
            }
        }
    }

    // 3. City block parcels: 4m sidewalk rings + inner apron.
    for (int gx = 0; gx < Sim::GRID_LINES - 1; ++gx) {
        for (int gz = 0; gz < Sim::GRID_LINES - 1; ++gz) {
            const f32 bx0 = Sim::GRID_START + gx * Sim::GRID_STEP + Sim::ROAD_HALF;
            const f32 bx1 = Sim::GRID_START + (gx + 1) * Sim::GRID_STEP - Sim::ROAD_HALF;
            const f32 bz0 = Sim::GRID_START + gz * Sim::GRID_STEP + Sim::ROAD_HALF;
            const f32 bz1 = Sim::GRID_START + (gz + 1) * Sim::GRID_STEP - Sim::ROAD_HALF;
            const f32 ix0 = bx0 + 4.0f, ix1 = bx1 - 4.0f, iz0 = bz0 + 4.0f, iz1 = bz1 - 4.0f;
            four_walls_equal(mb_side, bx0, bz0, bx1, bz1, -0.02f, Sim::SIDEWALK_Y, 24.0f, 24.0f, 0.08f, {0.88f, 0.88f, 0.90f});
            const f32 su = 1.0f / 4.0f;
            tile_quad(mb_side, bx0, bz0, bx1, iz0, Sim::SIDEWALK_Y, su, su, {0.95f, 0.95f, 0.96f});
            tile_quad(mb_side, bx0, iz1, bx1, bz1, Sim::SIDEWALK_Y, su, su, {0.95f, 0.95f, 0.96f});
            tile_quad(mb_side, bx0, iz0, ix0, iz1, Sim::SIDEWALK_Y, su, su, {0.95f, 0.95f, 0.96f});
            tile_quad(mb_side, ix1, iz0, bx1, iz1, Sim::SIDEWALK_Y, su, su, {0.95f, 0.95f, 0.96f});
            if (gx == 1 && gz == 3) {
                tile_quad(mb_grass, ix0, iz0, ix1, iz1, Sim::SIDEWALK_Y, 1.0f / 8.0f, 1.0f / 8.0f, {1, 1, 1});
            } else {
                tile_quad(mb_ground, ix0, iz0, ix1, iz1, Sim::SIDEWALK_Y, 1.0f / 14.0f, 1.0f / 14.0f, {0.86f, 0.86f, 0.88f});
            }
        }
    }

    // East promenade curb edge strip along beach (x in [353, 354]) and west promenade sidewalk (x in [323, 327]).
    {
        tile_quad(mb_side, 353.0f, city_min, 354.0f, city_max, Sim::SIDEWALK_Y, 0.25f, 0.25f, {0.92f, 0.92f, 0.94f});
        wall_quad(mb_side, 354.0f, city_min, 353.0f, city_min, 0.0f, Sim::SIDEWALK_Y, 0.5f, 0.08f, {0.88f, 0.88f, 0.88f});
        // Beach-side vertical curb face (x = 354, facing +X toward beach): A=(354, z1), B=(354, z0)? Check cross(d, up):
        // Want +X outward -> cross((0,0,dz),(0,1,0)) = (-dz,0,0) -> dz < 0 -> A=(354, city_max), B=(354, city_min).
        wall_quad(mb_side, 354.0f, city_max, 354.0f, city_min, 0.05f, Sim::SIDEWALK_Y, 180.0f, 0.06f, {0.86f, 0.86f, 0.88f});
        tile_quad(mb_side, 323.0f, city_min, 327.0f, city_max, Sim::SIDEWALK_Y, 0.25f, 0.25f, {0.94f, 0.94f, 0.95f});
        wall_quad(mb_side, 327.0f, city_min, 327.0f, city_max, 0.0f, Sim::SIDEWALK_Y, 180.0f, 0.06f, {0.88f, 0.88f, 0.88f});
        // Sidewalk ring around hotel strip parcels x in [295, 323]: draw concrete pads under hotels (between streets).
        f32 seg_z0 = city_min;
        for (int j = 0; j <= Sim::GRID_LINES; ++j) {
            const f32 end_z = (j < Sim::GRID_LINES) ? (Sim::GRID_START + j * Sim::GRID_STEP - Sim::ROAD_HALF) : city_max;
            if (end_z > seg_z0 + 0.5f)
                tile_quad(mb_side, 295.0f, seg_z0, 323.0f, end_z, Sim::SIDEWALK_Y, 0.25f, 0.25f, {0.92f, 0.92f, 0.93f});
            if (j < Sim::GRID_LINES) seg_z0 = Sim::GRID_START + j * Sim::GRID_STEP + Sim::ROAD_HALF;
        }
    }

    // 4. West port concrete apron + bollards.
    {
        tile_quad(mb_ground, -402.0f, -428.0f, Sim::GRID_START - Sim::ROAD_HALF, 428.0f, 0.12f, 1.0f / 16.0f, 1.0f / 16.0f, {0.78f, 0.78f, 0.80f});
        wall_quad(mb_ground, -402.0f, 428.0f, -402.0f, -428.0f, -3.5f, 0.12f, 60.0f, 1.0f, {0.62f, 0.62f, 0.64f});
        for (f32 z = -410.0f; z <= 410.0f; z += 12.0f) {
            mb_metal.cylinder({-400.6f, 0.12f, z}, {-400.6f, 0.75f, z}, 0.22f, 0.26f, 10, {0.3f, 0.3f, 0.32f}, true);
        }
    }

    // 5. Beach sand slope & west underwater slope.
    {
        const int nx = 24, nz = 64;
        const f32 x_start = Sim::BEACH_START_X, x_end = 445.0f;
        const f32 z_start = -428.0f, z_end = 428.0f;
        for (int ix = 0; ix < nx; ++ix) {
            const f32 x0 = x_start + (x_end - x_start) * ix / nx;
            const f32 x1 = x_start + (x_end - x_start) * (ix + 1) / nx;
            for (int iz = 0; iz < nz; ++iz) {
                const f32 z0 = z_start + (z_end - z_start) * iz / nz;
                const f32 z1 = z_start + (z_end - z_start) * (iz + 1) / nz;
                const f32 y0 = std::max(-3.2f, 0.05f - (x0 - Sim::BEACH_START_X) * 0.018f);
                const f32 y1 = std::max(-3.2f, 0.05f - (x1 - Sim::BEACH_START_X) * 0.018f);
                mb_sand.quad_uv({x0, y0, z0}, {x0, y0, z1}, {x1, y1, z1}, {x1, y1, z0}, {1, 1, 1},
                                {(x0 - x_start) / 10.0f, (z0 - z_start) / 10.0f},
                                {(x0 - x_start) / 10.0f, (z1 - z_start) / 10.0f},
                                {(x1 - x_start) / 10.0f, (z1 - z_start) / 10.0f},
                                {(x1 - x_start) / 10.0f, (z0 - z_start) / 10.0f});
            }
        }
        mb_sand.quad_uv({-402, 0.05f, -428}, {-402, 0.05f, 428}, {-445, -3.2f, 428}, {-445, -3.2f, -428},
                        {0.8f, 0.8f, 0.8f}, {0, 0}, {0, 80}, {1, 80}, {1, 0});
    }

    // 6. Wooden pleasure pier over the ocean.
    {
        const f32 px0 = Sim::BEACH_START_X, px1 = 426.0f, pz0 = -74.0f, pz1 = -56.0f, py = 0.36f;
        mb_wood.quad_uv({px0, py, pz0}, {px0, py, pz1}, {px1, py, pz1}, {px1, py, pz0}, {1, 1, 1},
                        {0.0f, 0.0f}, {9.0f, 0.0f}, {9.0f, (px1 - px0) / 2.0f}, {0.0f, (px1 - px0) / 2.0f});
        mb_wood.box({(px0 + px1) * 0.5f, py - 0.12f, pz0 + 0.15f}, {(px1 - px0) * 0.5f, 0.14f, 0.16f}, {0.7f, 0.6f, 0.5f}, 0.5f);
        mb_wood.box({(px0 + px1) * 0.5f, py - 0.12f, pz1 - 0.15f}, {(px1 - px0) * 0.5f, 0.14f, 0.16f}, {0.7f, 0.6f, 0.5f}, 0.5f);
        static const Vec3 bulbs[3] = {{4.5f, 2.8f, 1.2f}, {0.8f, 3.5f, 4.5f}, {4.2f, 0.8f, 2.6f}};
        for (f32 x = px0 + 1.5f; x <= px1 - 0.5f; x += 5.5f) {
            for (f32 z : {pz0 + 0.8f, (pz0 + pz1) * 0.5f, pz1 - 0.8f}) {
                mb_wood.cylinder({x, -3.8f, z}, {x, py - 0.1f, z}, 0.23f, 0.21f, 10, {0.55f, 0.45f, 0.35f}, false);
            }
            mb_wood.box({x, py + 0.55f, pz0 + 0.35f}, {0.08f, 0.55f, 0.08f}, {0.62f, 0.50f, 0.38f});
            mb_wood.box({x, py + 0.55f, pz1 - 0.35f}, {0.08f, 0.55f, 0.08f}, {0.62f, 0.50f, 0.38f});
            const int bi = static_cast<int>((x - px0) / 5.5f) % 3;
            mb_neon.sphere({x, py + 1.24f, pz0 + 0.35f}, 0.11f, 8, 6, bulbs[bi]);
            mb_neon.sphere({x, py + 1.24f, pz1 - 0.35f}, 0.11f, 8, 6, bulbs[bi]);
        }
        mb_wood.box({(px0 + px1) * 0.5f, py + 1.08f, pz0 + 0.35f}, {(px1 - px0) * 0.5f, 0.05f, 0.06f}, {0.66f, 0.54f, 0.42f}, 0.4f);
        mb_wood.box({(px0 + px1) * 0.5f, py + 1.08f, pz1 - 0.35f}, {(px1 - px0) * 0.5f, 0.05f, 0.06f}, {0.66f, 0.54f, 0.42f}, 0.4f);
        // Pier entrance neon arch.
        for (f32 z : {pz0 - 0.5f, pz1 + 0.5f}) {
            mb_metal.cylinder({px0 + 0.5f, 0.0f, z}, {px0 + 0.5f, 7.2f, z}, 0.20f, 0.16f, 12, {0.35f, 0.36f, 0.4f}, true);
        }
        mb_metal.box({px0 + 0.5f, 7.3f, (pz0 + pz1) * 0.5f}, {0.35f, 0.42f, (pz1 - pz0) * 0.5f + 0.8f}, {0.3f, 0.3f, 0.35f});
        mb_neon.box({px0 + 0.14f, 7.3f, (pz0 + pz1) * 0.5f}, {0.04f, 0.30f, (pz1 - pz0) * 0.5f + 0.65f}, {0.4f, 3.8f, 4.5f});
        mb_neon.box({px0 + 0.5f, 6.8f, pz0 - 0.5f}, {0.24f, 0.06f, 0.24f}, {4.5f, 0.6f, 2.8f});
        mb_neon.box({px0 + 0.5f, 6.8f, pz1 + 0.5f}, {0.24f, 0.06f, 0.24f}, {4.5f, 0.6f, 2.8f});
        mb_neon.box({px1 - 0.2f, py + 1.12f, (pz0 + pz1) * 0.5f}, {0.05f, 0.04f, (pz1 - pz0) * 0.5f}, {4.0f, 2.4f, 0.8f});
    }

    // 7. Buildings.
    int shop_counter = 0;
    for (const Building& b : sim.buildings) {
        const f32 x0 = b.min.x, z0 = b.min.z, x1 = b.max.x, z1 = b.max.z;
        const f32 yt = b.max.y;
        const f32 w = x1 - x0, d = z1 - z0, h = yt - b.min.y;
        const f32 cx = (x0 + x1) * 0.5f, cz = (z0 + z1) * 0.5f;
        const f32 wall_bottom = 0.10f;
        const bool is_warehouse = (b.style == BStyle::Warehouse);

        bool has_shop = b.shop_base && h > 8.5f && b.style != BStyle::Warehouse;
        const f32 body_bottom = has_shop ? 4.7f : wall_bottom;

        if (has_shop) {
            ModelBuilder& sm = buckets[shop_idx[shop_counter % 6]].mb;
            ++shop_counter;
            perimeter_walls(sm, x0, z0, x1, z1, wall_bottom, body_bottom, 8.0f, 4.6f);
        }

        // Choose facade bucket & tint.
        size_t fb = B_FAC_RES;
        Vec3 col = b.tint;
        bool use_tile = true;
        f32 tu = b.tile_u, tv = b.tile_v;
        switch (b.style) {
            case BStyle::GlassBlue:   fb = B_FAC_GLASS_BLUE; col = Vec3(0.9f, 0.95f, 1.0f); break;
            case BStyle::GlassTeal:   fb = B_FAC_GLASS_TEAL; col = Vec3(0.92f, 1.0f, 0.98f); break;
            case BStyle::GlassBronze: fb = B_FAC_GLASS_BRONZE; col = Vec3(1.0f, 0.96f, 0.88f); break;
            case BStyle::Landmark:    fb = B_FAC_GLASS_TEAL; col = Vec3(0.85f, 1.0f, 1.05f); break;
            case BStyle::ArtDeco:     fb = B_FAC_ART; col = lerp3(Vec3(1, 1, 1), b.tint, 0.95f) * 1.12f; break;
            case BStyle::BrickRed:    fb = B_FAC_RES; col = Vec3(1.05f, 0.62f, 0.55f); break;
            case BStyle::BrickBrown:  fb = B_FAC_RES; col = Vec3(1.05f, 0.85f, 0.72f); break;
            case BStyle::Concrete:    fb = B_FAC_RES; col = Vec3(1.12f, 1.14f, 1.18f); break;
            case BStyle::Warehouse:   fb = B_WAREHOUSE; col = Vec3(0.65f, 0.72f, 0.80f); use_tile = false; break;
            case BStyle::ShopLow:
            case BStyle::Residential:
            default:                  fb = B_FAC_RES; col = b.tint; break;
        }
        ModelBuilder& fm = buckets[fb].mb;
        if (use_tile) {
            perimeter_walls(fm, x0, z0, x1, z1, body_bottom, yt, tu, tv, col);
        } else {
            perimeter_walls(fm, x0, z0, x1, z1, body_bottom, yt, 6.0f, 6.0f, col);
        }

        // Roof cap + parapet lip.
        tile_quad(mb_roof, x0, z0, x1, z1, yt, 1.0f / 12.0f, 1.0f / 12.0f, {1, 1, 1});
        if (b.style == BStyle::ArtDeco) {
            // Art-deco stepped crown + pastel cornice bands.
            mb_ground.box({cx, yt + 0.22f, z0 + 0.2f}, {w * 0.5f + 0.1f, 0.22f, 0.22f}, b.tint * 1.2f, 0.4f);
            mb_ground.box({cx, yt + 0.22f, z1 - 0.2f}, {w * 0.5f + 0.1f, 0.22f, 0.22f}, b.tint * 1.2f, 0.4f);
            mb_ground.box({x0 + 0.2f, yt + 0.22f, cz}, {0.22f, 0.22f, d * 0.5f}, b.tint * 1.2f, 0.4f);
            mb_ground.box({x1 - 0.2f, yt + 0.22f, cz}, {0.22f, 0.22f, d * 0.5f}, b.tint * 1.2f, 0.4f);
            // Central stepped deco tower.
            const f32 cw = std::min(w, d) * 0.32f;
            four_walls_equal(mb_side, cx - cw, cz - cw, cx + cw, cz + cw, yt, yt + 2.4f, 3.0f, 3.0f, 1.2f, b.tint * 1.15f);
            tile_quad(mb_roof, cx - cw, cz - cw, cx + cw, cz + cw, yt + 2.4f, 0.2f, 0.2f);
            // Deco neon band under roofline.
            const Vec3 nc = b.neon_color * 3.2f;
            mb_neon.box({cx, yt - 0.25f, z0 - 0.06f}, {w * 0.5f, 0.07f, 0.06f}, nc);
            mb_neon.box({cx, yt - 0.25f, z1 + 0.06f}, {w * 0.5f, 0.07f, 0.06f}, nc);
            mb_neon.box({x0 - 0.06f, yt - 0.25f, cz}, {0.06f, 0.07f, d * 0.5f}, nc);
            mb_neon.box({x1 + 0.06f, yt - 0.25f, cz}, {0.06f, 0.07f, d * 0.5f}, nc);
        } else if (b.style != BStyle::Warehouse) {
            // Parapet rim in concrete.
            mb_ground.box({cx, yt + 0.18f, z0 + 0.15f}, {w * 0.5f, 0.18f, 0.15f}, {0.8f, 0.8f, 0.82f}, 0.4f);
            mb_ground.box({cx, yt + 0.18f, z1 - 0.15f}, {w * 0.5f, 0.18f, 0.15f}, {0.8f, 0.8f, 0.82f}, 0.4f);
            mb_ground.box({x0 + 0.15f, yt + 0.18f, cz}, {0.15f, 0.18f, d * 0.5f}, {0.8f, 0.8f, 0.82f}, 0.4f);
            mb_ground.box({x1 - 0.15f, yt + 0.18f, cz}, {0.15f, 0.18f, d * 0.5f}, {0.8f, 0.8f, 0.82f}, 0.4f);
        }

        // Rooftop HVAC boxes / water tanks / antenna masts for variety.
        if (b.rooftop_props && h > 16.0f) {
            const u32 hseed = static_cast<u32>(std::abs(static_cast<int>(cx * 13 + cz * 7)));
            for (int k = 0; k < 3; ++k) {
                const f32 ox = ((static_cast<f32>((hseed + k * 37u) % 100u) / 100.0f) - 0.5f) * (w * 0.55f);
                const f32 oz = ((static_cast<f32>((hseed + k * 53u) % 100u) / 100.0f) - 0.5f) * (d * 0.55f);
                const f32 bw = 1.2f + static_cast<f32>((hseed + k * 11u) % 14u) * 0.1f;
                mb_metal.box({cx + ox, yt + 0.6f, cz + oz}, {bw, 0.6f, bw * 0.8f}, {0.62f, 0.64f, 0.66f}, 0.5f);
            }
            if (h > 55.0f) {
                mb_metal.box({cx, yt + 1.8f, cz}, {2.2f, 1.8f, 2.0f}, {0.55f, 0.57f, 0.60f}, 0.4f);
                mb_metal.cylinder({cx + 3.0f, yt, cz + 2.5f}, {cx + 3.0f, yt + 11.0f, cz + 2.5f}, 0.12f, 0.05f, 8, {0.7f, 0.7f, 0.72f}, false);
                // Red aircraft warning beacon on tall rooftops.
                mb_neon.sphere({cx + 3.0f, yt + 11.1f, cz + 2.5f}, 0.22f, 8, 6, {5.0f, 0.25f, 0.2f});
            }
        }

        // Neon roof trim & vertical corner neon accents.
        if (b.neon_trim) {
            const Vec3 nc = b.neon_color * 3.8f;
            mb_neon.box({cx, yt + 0.34f, z0 - 0.05f}, {w * 0.5f, 0.10f, 0.08f}, nc);
            mb_neon.box({cx, yt + 0.34f, z1 + 0.05f}, {w * 0.5f, 0.10f, 0.08f}, nc);
            mb_neon.box({x0 - 0.05f, yt + 0.34f, cz}, {0.08f, 0.10f, d * 0.5f}, nc);
            mb_neon.box({x1 + 0.05f, yt + 0.34f, cz}, {0.08f, 0.10f, d * 0.5f}, nc);
            if (h > 35.0f) {
                mb_neon.box({x0 - 0.04f, (yt + 6.0f) * 0.5f, z0 - 0.04f}, {0.09f, (yt - 6.0f) * 0.5f, 0.09f}, nc);
                mb_neon.box({x1 + 0.04f, (yt + 6.0f) * 0.5f, z0 - 0.04f}, {0.09f, (yt - 6.0f) * 0.5f, 0.09f}, nc);
                mb_neon.box({x0 - 0.04f, (yt + 6.0f) * 0.5f, z1 + 0.04f}, {0.09f, (yt - 6.0f) * 0.5f, 0.09f}, nc);
                mb_neon.box({x1 + 0.04f, (yt + 6.0f) * 0.5f, z1 + 0.04f}, {0.09f, (yt - 6.0f) * 0.5f, 0.09f}, nc);
            }
        }

        // Iconic NEON SPIRE stepped crown, glowing rings & 215m illuminated spire mast.
        if (b.style == BStyle::Landmark) {
            const Vec3 cyan = {0.2f, 4.5f, 5.0f};
            const Vec3 gold = {5.0f, 3.2f, 0.9f};
            f32 py0 = yt;
            const f32 shrink[3] = {0.78f, 0.58f, 0.38f};
            const f32 sh_h[3] = {14.0f, 10.0f, 8.0f};
            for (int t = 0; t < 3; ++t) {
                const f32 hw = (w * 0.5f) * shrink[t], hd = (d * 0.5f) * shrink[t];
                perimeter_walls(fm, cx - hw, cz - hd, cx + hw, cz + hd, py0, py0 + sh_h[t], tu, tv, {0.9f, 1.0f, 1.05f});
                tile_quad(mb_roof, cx - hw, cz - hd, cx + hw, cz + hd, py0 + sh_h[t], 0.15f, 0.15f);
                four_walls_equal(mb_ground, cx - hw, cz - hd, cx + hw, cz + hd, py0 + sh_h[t], py0 + sh_h[t] + 0.5f, 4, 4, 0.3f, {0.75f, 0.8f, 0.85f});
                // Glowing neon ring band around each setback.
                mb_neon.box({cx, py0 + sh_h[t] - 0.3f, cz - hd - 0.08f}, {hw, 0.22f, 0.10f}, t == 1 ? gold : cyan);
                mb_neon.box({cx, py0 + sh_h[t] - 0.3f, cz + hd + 0.08f}, {hw, 0.22f, 0.10f}, t == 1 ? gold : cyan);
                mb_neon.box({cx - hw - 0.08f, py0 + sh_h[t] - 0.3f, cz}, {0.10f, 0.22f, hd}, t == 1 ? gold : cyan);
                mb_neon.box({cx + hw + 0.08f, py0 + sh_h[t] - 0.3f, cz}, {0.10f, 0.22f, hd}, t == 1 ? gold : cyan);
                py0 += sh_h[t];
            }
            // Spire mast to ~216m.
            mb_metal.cylinder({cx, py0 - 1.0f, cz}, {cx, py0 + 34.0f, cz}, 1.1f, 0.18f, 12, {0.7f, 0.75f, 0.8f}, false);
            mb_neon.cylinder({cx, py0, cz}, {cx, py0 + 28.0f, cz}, 0.55f, 0.10f, 10, cyan, false);
            mb_neon.sphere({cx, py0 + 34.3f, cz}, 0.55f, 10, 8, {6.0f, 0.3f, 0.25f});
        }
    }

    // Upload every non-empty bucket to GPU.
    for (auto& b : buckets) {
        if (b.mb.mesh.vertices.empty() || b.mb.mesh.indices.empty()) continue;
        b.mb.material = Material{{1, 1, 1}, b.rough, b.metal, {0, 0, 0}};
        gpu::GpuMesh gm;
        gm.uv_scale = {1.0f, 1.0f};
        std::string err;
        const render::GlbTexture* bp = (b.has_tex && b.tex.albedo.valid()) ? &b.tex.albedo : nullptr;
        const render::GlbTexture* np = (b.has_tex && b.tex.normal.valid()) ? &b.tex.normal : nullptr;
        const render::GlbTexture* ep = (b.has_tex && b.tex.emissive.valid()) ? &b.tex.emissive : nullptr;
        if (r_->create_mesh(b.mb.mesh, b.mb.material, gm, bp, np, ep, &err)) {
            StaticEntry se;
            se.mesh = gm;
            se.layer = b.layer;
            se.flags = b.flags;
            static_meshes_.push_back(se);
        }
    }

    // Ocean water plane (large quad at WATER_LEVEL, DF_Water).
    {
        ModelBuilder mb;
        mb.material = Material{{0.05f, 0.25f, 0.35f}, 0.08f, 0.1f, {0, 0, 0}};
        tile_quad(mb, -2400.0f, -2400.0f, 2400.0f, 2400.0f, 0.0f, 1.0f, 1.0f, {1, 1, 1});
        gpu::GpuMesh gm;
        if (r_->create_mesh(mb.mesh, mb.material, gm, nullptr, nullptr, nullptr)) {
            StaticEntry se;
            se.mesh = gm;
            se.layer = StaticLayer::Normal;
            se.flags = gpu::DF_Water | gpu::DF_NoShadow;
            // Water drawn specially in draw_static via dedicated flag; mark with custom high bit?
            // Use DF_Water in flags and detect it in draw_static for water_level placement & alpha.
            static_meshes_.push_back(se);
        }
    }
}

// ---- Environment & camera --------------------------------------------------------

bool GameView::apply_graphics(const render::GraphicsSettings& gs, std::string* error) {
    if (!r_->set_shadow_map_size(gs.shadow_map_size, error)) return false;
    if (r_->requested_msaa_samples() != gs.msaa_samples) r_->set_msaa_samples(gs.msaa_samples);
    if (r_->anisotropy() != gs.anisotropic_filtering) r_->set_anisotropy(gs.anisotropic_filtering);
    r_->set_shadow_pcf_samples(gs.soft_shadows ? gs.shadow_pcf_samples : 1);
    r_->set_shadow_softness(gs.shadow_softness);
    r_->set_mipmaps_enabled(gs.mipmaps);
    r_->set_normal_maps_enabled(gs.normal_maps);
    r_->set_emissive_maps_enabled(gs.emissive_maps);
    r_->set_fxaa_enabled(gs.fxaa_enabled);
    r_->set_bloom_enabled(gs.bloom_enabled);
    r_->set_bloom_threshold(gs.bloom_threshold);
    r_->set_bloom_mips(gs.bloom_mips);
    r_->set_vignette(gs.vignette);
    r_->set_chromatic_aberration(gs.chromatic_aberration);
    r_->set_water_enabled(gs.water_reflections);
    r_->set_volumetric_enabled(gs.volumetric_lighting);
    r_->set_max_lights(gs.max_dynamic_lights);
    r_->set_max_particles(gs.max_particles);
    r_->set_sky_clouds_enabled(gs.sky_clouds);
    return true;
}

void GameView::set_graphics_settings(const render::GraphicsSettings& gs, const Sim& sim) {
    if (!r_ || !apply_graphics(gs, nullptr)) return;
    gs_ = gs;
    const u32 target_res = static_cast<u32>(std::max(64, std::min(2048, gs.texture_resolution)));
    if (target_res != applied_tex_res_) {
        applied_tex_res_ = target_res;
        build_static_city(sim);
    }
}

gpu::Environment GameView::current_environment(const Sim& sim) const {
    return compute_environment(sim);
}

gpu::Environment GameView::compute_environment(const Sim& sim) const {
    const f32 h = std::fmod(sim.time_of_day + 24.0f, 24.0f);
    const f32 rain_dim = 1.0f - sim.rain * 0.55f;

    gpu::Environment env;
    const f32 night = periodic_key(h, {{0.0f, 1.0f}, {4.8f, 1.0f}, {6.5f, 0.45f}, {7.8f, 0.0f},
                                      {17.7f, 0.0f}, {18.55f, 0.35f}, {19.8f, 0.90f}, {20.6f, 1.0f}, {24.0f, 1.0f}});
    env.night_factor = night;

    // Sun moves across the sky from east (+X) to west (-X).
    const f32 az = (h - 6.0f) / 12.0f * PI;
    const f32 raw_el = std::sin(az);
    const f32 el = std::max(0.075f, raw_el);
    env.sun_dir = Vec3(std::cos(az), el, -0.42f).normalized();

    env.sun_color = periodic_key3(h, {
        {0.0f, {0.0f, 0.0f, 0.0f}}, {5.2f, {0.05f, 0.04f, 0.08f}}, {6.4f, {2.1f, 1.05f, 0.62f}},
        {8.0f, {4.2f, 3.6f, 2.9f}}, {12.0f, {5.0f, 4.8f, 4.4f}}, {16.5f, {4.5f, 3.5f, 2.5f}},
        {17.9f, {5.2f, 2.05f, 0.85f}}, {18.5f, {2.4f, 0.78f, 0.36f}}, {19.3f, {0.15f, 0.12f, 0.25f}},
        {20.4f, {0.0f, 0.0f, 0.0f}}, {24.0f, {0.0f, 0.0f, 0.0f}}
    }) * rain_dim;

    env.sky_zenith = periodic_key3(h, {
        {0.0f, {0.012f, 0.018f, 0.045f}}, {5.0f, {0.03f, 0.04f, 0.09f}}, {6.5f, {0.13f, 0.19f, 0.40f}},
        {8.0f, {0.14f, 0.33f, 0.72f}}, {12.0f, {0.10f, 0.28f, 0.70f}}, {17.2f, {0.16f, 0.25f, 0.55f}},
        {18.2f, {0.17f, 0.20f, 0.46f}}, {19.0f, {0.06f, 0.06f, 0.18f}}, {20.2f, {0.015f, 0.022f, 0.06f}},
        {24.0f, {0.012f, 0.018f, 0.045f}}
    });
    env.sky_horizon = periodic_key3(h, {
        {0.0f, {0.07f, 0.04f, 0.12f}}, {5.0f, {0.13f, 0.10f, 0.20f}}, {6.5f, {0.95f, 0.45f, 0.35f}},
        {8.0f, {0.62f, 0.74f, 0.92f}}, {12.0f, {0.55f, 0.72f, 0.95f}}, {17.2f, {0.85f, 0.62f, 0.52f}},
        {18.1f, {1.35f, 0.50f, 0.26f}}, {19.0f, {0.38f, 0.15f, 0.32f}}, {20.2f, {0.12f, 0.05f, 0.17f}},
        {24.0f, {0.07f, 0.04f, 0.12f}}
    });
    if (sim.rain > 0.01f) {
        const Vec3 overcast_day{0.32f, 0.35f, 0.40f};
        env.sky_zenith = lerp3(env.sky_zenith, overcast_day * 0.7f, sim.rain * 0.65f);
        env.sky_horizon = lerp3(env.sky_horizon, overcast_day, sim.rain * 0.65f);
    }

    env.ground_color = lerp3(Vec3{0.13f, 0.12f, 0.14f}, Vec3{0.035f, 0.032f, 0.065f}, night);
    env.fog_color = lerp3(env.sky_horizon * 0.55f, env.sky_zenith, 0.45f);
    env.fog_density = 0.0018f + sim.rain * 0.0038f + night * 0.00045f;
    env.exposure = 1.05f + night * 0.25f;
    env.bloom_strength = gs_.bloom_enabled ? gs_.bloom_strength : 0.0f;
    env.wetness = gs_.wet_road_puddles ? std::max(sim.wetness, gs_.wetness_level) : 0.0f;
    env.time_seconds = sim.sim_time;
    env.water_level = Sim::WATER_LEVEL;
    env.shadow_extent = gs_.shadow_extent;
    return env;
}

gpu::CameraView GameView::compute_camera(const Sim& sim) const {
    gpu::CameraView cv;
    cv.position = sim.cam.pos;
    cv.target = sim.cam.target;
    cv.up = {0, 1, 0};
    cv.fov_deg = sim.cam.fov_deg;
    if (sim.cam.shake > 0.001f) {
        const f32 s = sim.cam.shake * 0.16f;
        const f32 t = sim.sim_time * 47.0f;
        const Vec3 off{std::sin(t * 1.13f) * s, std::cos(t * 0.91f) * s, std::sin(t * 0.77f) * s};
        cv.position = cv.position + off;
        cv.target = cv.target + off;
    }
    return cv;
}

bool GameView::project_to_screen(const Sim& sim, const math::Vec3& world, f32& out_x, f32& out_y) const {
    (void)sim;
    const f32 w = static_cast<f32>(r_ ? r_->width() : 1920);
    const f32 h = static_cast<f32>(r_ ? r_->height() : 1080);
    const f32 aspect = w / std::max(1.0f, h);
    const Mat4 view = Mat4::look_at(last_cam_pos_, last_cam_target_, {0, 1, 0});
    const Mat4 proj = Mat4::perspective(last_cam_fov_ * (PI / 180.0f), aspect, 0.25f, 1500.0f);
    const Vec3 vp_pt = view.transform_point(world);
    // OpenGL camera looks down -Z: points in front have view-space z < 0.
    if (vp_pt.z > -0.25f) return false;
    const math::Vec4 clip = proj * math::Vec4(vp_pt, 1.0f);
    if (clip.w <= 0.001f) return false;
    out_x = (clip.x / clip.w * 0.5f + 0.5f) * w;
    out_y = (0.5f - clip.y / clip.w * 0.5f) * h;
    return true;
}

// ---- Frame entry -----------------------------------------------------------------

void GameView::render(const Sim& sim, const InputState& in, f32 frame_dt) {
    if (!r_) return;
    last_w_ = static_cast<f32>(r_->width());
    last_h_ = static_cast<f32>(r_->height());

    const gpu::Environment env = compute_environment(sim);
    env_night_ = env.night_factor;
    env_fog_ = env.fog_color;
    env_horizon_ = env.sky_horizon;
    env_zenith_ = env.sky_zenith;
    env_sun_ = env.sun_color;
    env_sun_dir_ = env.sun_dir;

    const gpu::CameraView cam = compute_camera(sim);
    last_cam_pos_ = cam.position;
    last_cam_target_ = cam.target;
    last_cam_fov_ = cam.fov_deg;

    consume_sim_fx(sim);
    update_and_submit_particles(std::max(0.0f, std::min(frame_dt, 0.1f)), sim);

    r_->begin_frame();
    draw_static(sim);
    draw_vehicles(sim, env_night_);
    draw_props(sim, env_night_);
    draw_characters(sim, in);
    draw_skids(sim);
    draw_markers_and_pickups(sim);
    if (sim.rain > 0.02f) draw_rain(sim);

    // Submit dynamic point lights decayed by flash timers.
    for (const auto& f : flashes_) {
        const f32 t = clamp01(f.life / std::max(0.001f, f.max_life));
        gpu::PointLight pl;
        pl.pos = f.pos; pl.radius = f.radius; pl.color = f.color;
        pl.intensity = f.intensity * t * t;
        pl.spot_cos = -1.0f;
        r_->add_light(pl);
    }

    r_->render(cam, env);
    if (show_hud) draw_hud(sim, in);
    r_->hud_flush();
}

// ---- Static city -----------------------------------------------------------------

void GameView::draw_static(const Sim& sim) {
    (void)sim;
    const f32 night = env_night_;
    const f32 win_mul = 0.05f + night * 2.45f;
    const f32 shop_mul = 0.22f + night * 1.95f;

    for (const auto& se : static_meshes_) {
        gpu::DrawItem d;
        d.mesh = &se.mesh;
        d.matrix = Mat4::identity();
        if (se.flags & gpu::DF_Water) {
            d.matrix = trans({0, Sim::WATER_LEVEL, 0});
            if (gs_.water_reflections) {
                d.flags = gpu::DF_Water | gpu::DF_NoShadow;
                d.alpha = 0.92f;
            } else {
                d.flags = gpu::DF_NoShadow;
                d.alpha = 1.0f;
            }
            r_->draw(d);
            continue;
        }
        d.flags = se.flags;
        if (se.layer == StaticLayer::Windows) {
            d.emissive = {0, 0, 0};
            d.emissive_mul = win_mul;
        } else if (se.layer == StaticLayer::ShopFront) {
            d.emissive = {0, 0, 0};
            d.emissive_mul = shop_mul;
        } else if (se.layer == StaticLayer::NeonHdr) {
            d.flags = gpu::DF_Unlit;
            d.emissive = {-1, -1, -1};
        }
        r_->draw(d);
    }
}

// ---- Vehicles --------------------------------------------------------------------

void GameView::draw_vehicle_model(const Sim& sim, const Vehicle& v, const gpu::GpuModel& m,
                                  const Mat4& inst, bool is_police, f32 night, bool player_car) {
    (void)player_car;
    const Mat4 base = inst * m.norm_mat;
    const bool wreck = v.destroyed;
    const bool sirens_on = !wreck && (v.siren || (is_police && v.ai == Vehicle::Ai::Police));
    const bool flash_red = sirens_on && (static_cast<int>(std::floor(sim.sim_time * 9.0f)) % 2 == 0);
    const bool flash_blue = sirens_on && !flash_red;

    for (size_t i = 0; i < m.parts.size(); ++i) {
        const std::string& n = m.names[i];
        if (!m.parts[i].vao) continue;

        Mat4 local = Mat4::identity();
        if (n.rfind("Wheel_", 0) == 0) {
            const bool front = (n == "Wheel_FL" || n == "Wheel_FR");
            const Vec3 p = m.part_centers[i];
            local = trans(p) * rot_y(front ? -v.steer : 0.0f) * rot_x(v.wheel_spin) * trans(-p);
        } else if (n == "Rotor_Main") {
            const Vec3 p = m.part_centers[i];
            local = trans(p) * rot_y(v.rotor) * trans(-p);
        } else if (n == "Rotor_Tail") {
            const Vec3 p = m.part_centers[i];
            local = trans(p) * rot_x(v.tail_rotor) * trans(-p);
        }

        gpu::DrawItem d;
        d.mesh = &m.parts[i];
        d.matrix = base * local;

        if (n.find("Paint") != std::string::npos) {
            d.flags |= gpu::DF_TintPaint;
            d.tint = wreck ? Vec3{0.16f, 0.15f, 0.15f} : v.paint;
        }
        if (n.find("Glass") != std::string::npos) {
            d.flags |= gpu::DF_Transparent;
            d.tint = {0.55f, 0.65f, 0.78f};
            d.alpha = wreck ? 0.35f : 0.52f;
        }

        auto pure_emissive = [&](const Vec3& hdr_col) {
            d.flags = gpu::DF_Unlit | gpu::DF_TintPaint | gpu::DF_NoShadow;
            d.tint = {0, 0, 0};
            d.emissive = hdr_col;
            d.emissive_mul = 1.0f;
            d.alpha = 1.0f;
        };

        if (n == "Headlights") {
            pure_emissive((v.lights_on && !wreck) ? Vec3{3.4f, 3.2f, 2.7f} : Vec3{0.10f, 0.10f, 0.10f});
        } else if (n == "Taillights") {
            const f32 mul = v.braking && !wreck ? 5.2f : (v.lights_on && !wreck ? 1.8f : 0.2f);
            pure_emissive(Vec3{1.0f, 0.05f, 0.04f} * mul);
        } else if (n == "Lightbar_Red") {
            pure_emissive(flash_red ? Vec3{6.5f, 0.15f, 0.2f} : Vec3{0.14f, 0.01f, 0.015f});
        } else if (n == "Lightbar_Blue") {
            pure_emissive(flash_blue ? Vec3{0.2f, 0.65f, 7.0f} : Vec3{0.01f, 0.02f, 0.14f});
        } else if (n == "Interceptor_Neon") {
            const f32 pulse = 2.6f + 1.1f * std::sin(sim.sim_time * 4.5f);
            pure_emissive(Vec3{0.25f, 1.6f, 2.2f} * pulse);
        } else if (n == "Underglow") {
            pure_emissive(wreck ? Vec3{0, 0, 0} : Vec3{0.25f, 2.4f, 3.2f});
        } else if (n == "NavLights") {
            pure_emissive({3.0f, 0.4f, 0.3f});
        }
        if (wreck && n.find("Glass") == std::string::npos && n != "Headlights" && n != "Taillights" &&
            n.find("Lightbar") == std::string::npos) {
            d.flags &= ~gpu::DF_TintPaint;
        }
        r_->draw(d);
    }
}

void GameView::draw_vehicles(const Sim& sim, f32 night) {
    const Vec3 cam_target = last_cam_target_;
    const int max_beams = gs_.volumetric_lighting ? 16 : 0;
    int beams_used = 0;
    int light_count = 0;
    const int max_v_lights = gs_.max_dynamic_lights * 2;

    for (const auto& v : sim.vehicles) {
        const float d2_cam = (v.pos - cam_target).length_sq();
        if (d2_cam > 420.0f * 420.0f) continue;

        Mat4 inst = trans(v.pos) * rot_y(v.yaw) * rot_z(v.roll) * rot_x(v.pitch);
        if (v.destroyed) inst = inst * scale_m({1.0f, 0.68f, 1.0f});
        const bool is_police = (v.label.find("VCPD") != std::string::npos) ||
                               (v.ai == Vehicle::Ai::Police) ||
                               (v.arch == render::VehicleArchetype::Police && v.kind == VKind::Car);

        const gpu::GpuModel* model = nullptr;
        if (v.kind == VKind::Heli) {
            model = is_police ? &police_heli_ : &heli_;
        } else if (v.kind == VKind::Boat) {
            model = &boat_;
        } else if (v.custom_model >= 0 && v.custom_model < static_cast<int>(custom_models_.size()) &&
                   custom_models_[v.custom_model].loaded) {
            model = &custom_models_[v.custom_model];
        } else {
            const int idx = static_cast<int>(v.arch);
            model = &cars_[std::max(0, std::min(7, idx))];
        }
        if (model && model->loaded) {
            draw_vehicle_model(sim, v, *model, inst, is_police, night, v.id == sim.in_vehicle_id);
        }

        const Vec3 fwd = forward_of(v.yaw);
        const Vec3 rgt = right_of(v.yaw);
        const Vec3 up(0, 1, 0);

        auto budget_ok = [&]() { return light_count < max_v_lights; };

        // Headlights (real spot lights on the road + volumetric beams at night).
        if (!v.destroyed && v.lights_on && v.kind == VKind::Car && d2_cam < 150.0f * 150.0f) {
            if (night > 0.12f && budget_ok()) {
                for (f32 side : {-0.72f, 0.72f}) {
                    gpu::PointLight pl;
                    pl.pos = v.pos + fwd * (v.dims.x * 0.47f) + Vec3(0, 0.72f, 0) + rgt * side;
                    pl.dir = (fwd * 1.0f - up * 0.18f).normalized();
                    pl.spot_cos = 0.86f;
                    pl.radius = 32.0f + night * 20.0f;
                    pl.color = {1.0f, 0.94f, 0.80f};
                    pl.intensity = 4.0f + night * 15.0f;
                    r_->add_light(pl);
                    ++light_count;
                }
            }
            if (night > 0.25f && beams_used < max_beams && d2_cam < 95.0f * 95.0f) {
                for (f32 side : {-0.72f, 0.72f}) {
                    const Vec3 apex = v.pos + fwd * (v.dims.x * 0.47f) + Vec3(0, 0.75f, 0) + rgt * side;
                    const Vec3 b = apex + fwd * 18.0f - up * 0.65f;
                    emit_beam(apex, b, 3.4f, {0.62f, 0.58f, 0.45f}, 0.26f * night);
                    ++beams_used;
                }
            }
        }

        // Police lightbar bounce lights.
        if (!v.destroyed && (v.siren || (is_police && v.ai == Vehicle::Ai::Police)) && d2_cam < 210.0f * 210.0f) {
            const bool red_on = static_cast<int>(std::floor(sim.sim_time * 9.0f)) % 2 == 0;
            if (budget_ok()) {
                gpu::PointLight pl;
                pl.pos = v.pos + up * 1.85f;
                pl.radius = 34.0f;
                pl.color = red_on ? Vec3{1.0f, 0.08f, 0.12f} : Vec3{0.08f, 0.32f, 1.0f};
                pl.intensity = 20.0f + night * 14.0f;
                pl.spot_cos = -1.0f;
                r_->add_light(pl);
                ++light_count;
            }
        }

        // Nitro boost blue point glow.
        if (v.boosting && !v.destroyed && d2_cam < 130.0f * 130.0f && budget_ok()) {
            gpu::PointLight pl;
            pl.pos = v.pos - fwd * 2.5f + up * 0.5f;
            pl.radius = 13.0f;
            pl.color = {0.25f, 0.58f, 1.0f};
            pl.intensity = 15.0f;
            r_->add_light(pl);
            ++light_count;
        }

        // Helicopter searchlight: real ground-pool spot light + volumetric shaft.
        if (v.kind == VKind::Heli && v.searchlight_on && !v.destroyed) {
            Vec3 target = v.search_target;
            if ((target - Vec3(0, 0, 0)).length_sq() < 1.0f || std::abs(target.y) > 1000.0f) {
                target = v.pos + fwd * 28.0f;
                target.y = sim.surface_height(target.x, target.z);
            }
            const Vec3 apex = v.pos - up * 1.3f;
            const f32 dist = std::max(8.0f, (target - apex).length());
            if (budget_ok()) {
                gpu::PointLight pl;
                pl.pos = apex;
                pl.dir = (target - apex).normalized();
                pl.spot_cos = 0.93f;
                pl.radius = std::min(160.0f, dist * 1.35f);
                pl.color = {1.0f, 0.97f, 0.88f};
                pl.intensity = 55.0f + night * 65.0f;
                r_->add_light(pl);
                ++light_count;
            }
            if (gs_.volumetric_lighting) {
                emit_beam(apex, target, std::min(16.0f, dist * 0.14f), {1.0f, 0.96f, 0.84f}, 0.60f);
            }
            // Ground pool glow at searchlight impact point (helps sell searchlight on asphalt).
            DrawItem d;
            (void)d;
            gpu::PointLight pool;
            pool.pos = target + up * 2.2f;
            pool.radius = 22.0f;
            pool.color = {1.0f, 0.96f, 0.86f};
            pool.intensity = 18.0f + night * 14.0f;
            r_->add_light(pool);
        }
    }
}

// ---- Props -----------------------------------------------------------------------

void GameView::draw_props(const Sim& sim, f32 night) {
    const Vec3 cam_target = last_cam_target_;
    int lamp_lights = 0;
    int lamp_beams = 0;
    const int max_lamp_lights = std::max(4, gs_.max_dynamic_lights / 2);

    auto draw_simple = [&](const gpu::GpuModel& m, const Mat4& inst, f32 em_mul) {
        if (!m.loaded) return;
        for (size_t i = 0; i < m.parts.size(); ++i) {
            if (!m.parts[i].vao) continue;
            gpu::DrawItem d;
            d.mesh = &m.parts[i];
            d.matrix = inst * m.norm_mat;
            const std::string& n = m.names[i];
            if (n == "LampGlow" || n == "PadLights") {
                d.flags = gpu::DF_Unlit | gpu::DF_TintPaint | gpu::DF_NoShadow;
                d.tint = {0, 0, 0};
                d.emissive = Vec3{1.0f, 0.78f, 0.45f} * (0.2f + night * 4.5f) * em_mul;
                d.emissive_mul = 1.0f;
            } else if (n == "RampNeon") {
                d.flags = gpu::DF_Unlit | gpu::DF_TintPaint | gpu::DF_NoShadow;
                d.tint = {0, 0, 0};
                d.emissive = {0.2f, 3.2f, 4.0f};
                d.emissive_mul = 1.0f;
            } else if (n == "BillboardArt" || n == "AdPanel") {
                d.emissive = {-1, -1, -1};
                d.emissive_mul = em_mul * (0.85f + night * 1.4f);
            }
            r_->draw(d);
        }
    };

    for (const auto& p : sim.props) {
        Vec3 pos = p.pos + p.knock_off;
        const float d2 = (pos - cam_target).length_sq();
        if (d2 > 460.0f * 460.0f) continue;
        Mat4 inst = trans(pos) * rot_y(p.yaw);
        if (p.knocked) inst = inst * rot_z(p.knock_rot) * rot_x(p.knock_rot * 0.6f);
        inst = inst * scale_m({p.scale, p.scale, p.scale});

        switch (p.kind) {
            case PKind::Palm: draw_simple(palm_, inst, 1.0f); break;
            case PKind::ParkTree: draw_simple(park_tree_, inst, 1.0f); break;
            case PKind::Bench: draw_simple(bench_, inst, 1.0f); break;
            case PKind::Hydrant: draw_simple(hydrant_, inst, 1.0f); break;
            case PKind::Dumpster: draw_simple(dumpster_, inst, 1.0f); break;
            case PKind::Ramp: draw_simple(ramp_, inst, 1.0f); break;
            case PKind::Helipad: draw_simple(helipad_, inst, 1.0f); break;
            case PKind::BusStop: draw_simple(busstop_, inst, 1.0f); break;
            case PKind::Billboard: {
                const int v = ((p.variant % 4) + 4) % 4;
                draw_simple(billboards_[v], inst, 1.1f);
                break;
            }
            case PKind::Container: {
                const int v = ((p.variant % 3) + 3) % 3;
                draw_simple(containers_[v], inst, 1.0f);
                break;
            }
            case PKind::PierCrate: {
                gpu::DrawItem d;
                d.mesh = &crate_mesh_;
                d.matrix = inst * scale_m({1.4f, 1.4f, 1.4f});
                r_->draw(d);
                break;
            }
            case PKind::Lamp: {
                draw_simple(lamp_, inst, 1.0f);
                const Vec3 bulb_local = rot_y(p.yaw).transform_point(Vec3(0, 6.2f * p.scale, 1.3f * p.scale));
                const Vec3 bulb = pos + bulb_local;
                if (night > 0.12f && d2 < 170.0f * 170.0f && lamp_lights < max_lamp_lights) {
                    gpu::PointLight pl;
                    pl.pos = bulb - Vec3(0, 0.35f, 0);
                    pl.radius = 26.0f;
                    pl.color = {1.0f, 0.78f, 0.42f};
                    pl.intensity = 13.5f * night;
                    r_->add_light(pl);
                    ++lamp_lights;
                }
                if (night > 0.30f && gs_.volumetric_lighting && lamp_beams < 18 && d2 < 95.0f * 95.0f) {
                    emit_beam(bulb - Vec3(0, 0.25f, 0), bulb + rot_y(p.yaw).transform_point(Vec3(0, -6.1f * p.scale, 0.4f)),
                              3.8f * p.scale, {0.95f, 0.76f, 0.45f}, 0.20f * night);
                    ++lamp_beams;
                }
                break;
            }
            case PKind::TrafficLight: {
                const f32 cy = std::cos(p.yaw), sy = std::sin(p.yaw);
                const int axis = (std::abs(cy) >= std::abs(sy)) ? 0 : 1;
                const int st = sim.light_state(axis); // 2 green, 1 yellow, 0 red
                if (!tlight_.loaded) break;
                for (size_t i = 0; i < tlight_.parts.size(); ++i) {
                    gpu::DrawItem d;
                    d.mesh = &tlight_.parts[i];
                    d.matrix = inst * tlight_.norm_mat;
                    const std::string& n = tlight_.names[i];
                    Vec3 hdr{-1, -1, -1};
                    if (n == "Signal_Red") hdr = (st == 0) ? Vec3{4.8f, 0.12f, 0.08f} : Vec3{0.05f, 0.01f, 0.01f};
                    else if (n == "Signal_Yellow") hdr = (st == 1) ? Vec3{4.8f, 2.5f, 0.10f} : Vec3{0.05f, 0.03f, 0.01f};
                    else if (n == "Signal_Green") hdr = (st == 2) ? Vec3{0.15f, 4.2f, 1.1f} : Vec3{0.01f, 0.05f, 0.02f};
                    if (hdr.x >= 0.0f) {
                        d.flags = gpu::DF_Unlit | gpu::DF_TintPaint | gpu::DF_NoShadow;
                        d.tint = {0, 0, 0};
                        d.emissive = hdr;
                        d.emissive_mul = 1.0f;
                    }
                    r_->draw(d);
                }
                break;
            }
        }
    }
}

// ---- Characters ------------------------------------------------------------------

void GameView::draw_ped_model(const gpu::GpuModel& m, const Ped& p, bool is_player, bool tint_outfit,
                              const Vec3& shirt, const Vec3& pants, const Vec3& hair, const Vec3& skin) {
    if (!m.loaded) return;
    const f32 speed_n = std::min(1.0f, std::abs(p.speed) / 5.0f);
    const f32 swing = std::sin(p.anim) * speed_n * 0.62f;

    Mat4 inst;
    if (p.dead) {
        inst = trans(p.pos + Vec3(0, 0.16f, 0)) * rot_y(p.yaw) * rot_x(PI * 0.5f);
    } else {
        inst = trans(p.pos) * rot_y(p.yaw);
    }
    const Mat4 base = inst * m.norm_mat;

    int arm_l_idx = -1, arm_r_idx = -1;
    for (size_t i = 0; i < m.names.size(); ++i) {
        if (m.names[i] == "Arm_L") arm_l_idx = static_cast<int>(i);
        if (m.names[i] == "Arm_R") arm_r_idx = static_cast<int>(i);
    }

    for (size_t i = 0; i < m.parts.size(); ++i) {
        const std::string& n = m.names[i];
        if (!m.parts[i].vao) continue;
        Mat4 local = Mat4::identity();
        if (!p.dead) {
            if (n == "Leg_L" || n == "Leg_R") {
                const Vec3 hip = m.part_tops[i];
                const f32 s = (n == "Leg_L") ? swing : -swing;
                local = trans(hip) * rot_x(-s) * trans(-hip);
            } else if (n == "Arm_L" || n == "Arm_R") {
                const Vec3 S = m.part_tops[i];
                const f32 s = (n == "Arm_L") ? -swing * 0.85f : swing * 0.85f;
                const f32 a = p.aim_pose ? 1.32f : s;
                local = trans(S) * rot_x(-a) * trans(-S);
            } else if (n == "Forearm_L" || n == "Forearm_R") {
                const int ai = (n == "Forearm_L") ? arm_l_idx : arm_r_idx;
                const Vec3 E = m.part_tops[i];
                Vec3 S = (E.y + 0.28f < 1.4f) ? Vec3(E.x, 1.44f, 0) : Vec3(E.x, 1.44f, 0);
                if (ai >= 0 && static_cast<size_t>(ai) < m.part_tops.size()) S = m.part_tops[ai];
                S.y = 1.44f;
                const f32 s = (n == "Forearm_L") ? -swing * 0.85f : swing * 0.85f;
                const f32 upper_a = p.aim_pose ? 1.32f : s;
                const f32 bend = p.aim_pose ? 0.18f : (0.22f + speed_n * 0.35f);
                const Vec3 arm_dir = rot_x(-upper_a).transform_dir(E - S);
                const Vec3 E_moved = S + arm_dir;
                local = trans(E_moved) * rot_x(-bend) * rot_x(-upper_a) * trans(-E);
            }
        }

        gpu::DrawItem d;
        d.mesh = &m.parts[i];
        d.matrix = base * local;
        if (tint_outfit && !is_player) {
            Vec3 c = shirt;
            bool do_tint = true;
            if (n == "Torso" || n == "Arm_L" || n == "Arm_R") c = shirt;
            else if (n == "Forearm_L" || n == "Forearm_R" || n == "Head") c = skin;
            else if (n == "Leg_L" || n == "Leg_R") c = pants;
            else if (n == "Hair") c = hair;
            else do_tint = false;
            if (do_tint) {
                d.flags = gpu::DF_TintPaint | gpu::DF_NoVertexColor;
                d.tint = c;
            }
        }
        r_->draw(d);
    }
}

void GameView::draw_characters(const Sim& sim, const InputState& in) {
    (void)in;
    const Vec3 center = last_cam_target_;
    // NPC pedestrians and police officers.
    int drawn = 0;
    for (const auto& p : sim.peds) {
        if (drawn > 160) break;
        if ((p.pos - center).length_sq() > 240.0f * 240.0f) continue;
        const gpu::GpuModel& m = p.police ? cop_char_ : hero_char_;
        draw_ped_model(m, p, false, !p.police, p.shirt, p.pants, p.hair, p.skin);
        ++drawn;
    }
    // Player body on foot (or dead body on ground).
    if (sim.in_vehicle_id < 0) {
        Ped pb = sim.player_body;
        if (sim.wasted) pb.dead = true;
        pb.shirt = {0.95f, 0.32f, 0.16f};
        pb.pants = {0.13f, 0.17f, 0.28f};
        draw_ped_model(hero_char_, pb, true, false, pb.shirt, pb.pants, pb.hair, pb.skin);
    }
}

// ---- Markers, pickups, projectiles, skids, rain ------------------------------------

void GameView::draw_markers_and_pickups(const Sim& sim) {
    const Vec3 cam_t = last_cam_target_;

    auto draw_pure = [&](const gpu::GpuMesh& gm, const Mat4& m, const Vec3& col, u32 flags, f32 alpha) {
        if (!gm.vao) return;
        gpu::DrawItem d;
        d.mesh = &gm;
        d.matrix = m;
        d.flags = flags | gpu::DF_Unlit | gpu::DF_TintPaint;
        if (!(flags & (gpu::DF_Marker | gpu::DF_Volumetric))) d.flags |= gpu::DF_NoShadow;
        d.tint = (flags & gpu::DF_Marker) ? col : Vec3{0, 0, 0};
        d.emissive = (flags & gpu::DF_Marker) ? Vec3{0.1f, 0.1f, 0.1f} : col;
        d.emissive_mul = 1.0f;
        d.alpha = alpha;
        r_->draw(d);
    };

    // Mission start coronas (5 glowing neon cylinders + ground rings).
    if (!sim.mission.active) {
        static const Vec3 mcols[5] = {
            {1.0f, 0.35f, 0.15f}, {0.2f, 0.85f, 1.0f}, {1.0f, 0.78f, 0.12f},
            {0.85f, 0.25f, 1.0f}, {1.0f, 0.2f, 0.45f}
        };
        for (int i = 0; i < 5; ++i) {
            const Vec3 mp = Sim::mission_marker_pos(i);
            if ((mp - cam_t).length_sq() > 380.0f * 380.0f) continue;
            draw_pure(marker_mesh_, trans(mp + Vec3(0, 0.05f, 0)) * scale_m({3.2f, 8.5f, 3.2f}),
                      mcols[i], gpu::DF_Marker, 0.9f);
            draw_pure(ring_mesh_, trans(Vec3(mp.x, mp.y + 0.10f, mp.z)) * scale_m({3.8f, 1.0f, 3.8f}),
                      mcols[i] * 2.4f, 0, 1.0f);
        }
    }

    // Active mission objective beacon.
    const Vec3 mt = sim.current_mission_target();
    if (mt.y > -1000.0f) {
        const Vec3 gold{1.0f, 0.72f, 0.16f};
        const f32 pulse = 1.0f + 0.12f * std::sin(sim.sim_time * 5.0f);
        draw_pure(marker_mesh_, trans(mt + Vec3(0, 0.05f, 0)) * scale_m({3.8f * pulse, 75.0f, 3.8f * pulse}),
                  gold, gpu::DF_Marker, 1.0f);
        draw_pure(ring_mesh_, trans(Vec3(mt.x, mt.y + 0.12f, mt.z)) * scale_m({4.8f * pulse, 1.0f, 4.8f * pulse}),
                  gold * 2.6f, 0, 1.0f);
    }

    // Additional street race checkpoint rings.
    if (sim.mission.active && !sim.mission.checkpoints.empty()) {
        for (size_t ci = static_cast<size_t>(std::max(0, sim.mission.checkpoint));
             ci < sim.mission.checkpoints.size() && ci < static_cast<size_t>(sim.mission.checkpoint + 3); ++ci) {
            const Vec3 cp = sim.mission.checkpoints[ci];
            if (cp.y < -100.0f) continue;
            draw_pure(ring_mesh_, trans(Vec3(cp.x, sim.surface_height(cp.x, cp.z) + 0.14f, cp.z)) * scale_m({6.5f, 1.0f, 6.5f}),
                      {0.2f, 2.8f, 3.2f}, 0, 1.0f);
        }
    }

    // Pickups: bobbing spinning octahedra + colored ground glow ring.
    for (const auto& pk : sim.pickups) {
        if (!pk.active || pk.respawn_timer > 0.0f) continue;
        if ((pk.pos - cam_t).length_sq() > 200.0f * 200.0f) continue;
        Vec3 col{1, 1, 1};
        switch (pk.kind) {
            case PickupKind::Health: col = {3.0f, 0.22f, 0.35f}; break;
            case PickupKind::Armor: col = {0.25f, 0.85f, 3.4f}; break;
            case PickupKind::Cash: col = {0.3f, 3.2f, 0.7f}; break;
            case PickupKind::Nitro: col = {0.2f, 2.4f, 3.4f}; break;
            case PickupKind::Bribe: col = {3.2f, 2.2f, 0.3f}; break;
        }
        const f32 bob = 0.85f + 0.18f * std::sin(sim.sim_time * 3.2f + pk.pos.x * 0.7f);
        const Vec3 ppos{pk.pos.x, pk.pos.y + bob, pk.pos.z};
        draw_pure(octa_mesh_, trans(ppos) * rot_y(sim.sim_time * 2.4f) * scale_m({0.42f, 0.48f, 0.42f}), col, 0, 1.0f);
        draw_pure(ring_mesh_, trans({pk.pos.x, pk.pos.y + 0.08f, pk.pos.z}) * scale_m({0.85f, 1.0f, 0.85f}), col * 0.7f, 0, 1.0f);
    }

    // Bullet tracers and rockets.
    for (const auto& pr : sim.projectiles) {
        const f32 yaw = std::atan2(pr.vel.x, pr.vel.z);
        const Vec3 mdir = pr.vel.length_sq() > 1e-4f ? pr.vel.normalized() : Vec3(0, 0, 1);
        // Pitch negative when rising (R_x maps +Z to -sin(pitch) in Y).
        const f32 pitch = std::asin(std::max(-1.0f, std::min(1.0f, -mdir.y)));
        const Vec3 col = pr.rocket ? Vec3{4.5f, 1.8f, 0.3f} : Vec3{4.2f, 3.4f, 1.4f};
        const Mat4 m = trans(pr.pos) * rot_y(yaw) * rot_x(pitch) * scale_m(pr.rocket ? Vec3(0.14f, 0.14f, 0.55f) : Vec3(0.055f, 0.055f, 0.65f));
        draw_pure(octa_mesh_, m, col, 0, 1.0f);
        if (pr.rocket) {
            gpu::PointLight pl;
            pl.pos = pr.pos; pl.radius = 12.0f; pl.color = {1.0f, 0.55f, 0.15f}; pl.intensity = 12.0f;
            r_->add_light(pl);
        }
    }
}

void GameView::draw_skids(const Sim& sim) {
    const usize n = std::min(static_cast<usize>(sim.skid_head), sim.skids.size());
    const Vec3 cam_t = last_cam_target_;
    for (usize i = 0; i < n; ++i) {
        const auto& s = sim.skids[i];
        if (s.alpha <= 0.03f || s.len <= 0.02f) continue;
        if ((s.pos - cam_t).length_sq() > 180.0f * 180.0f) continue;
        gpu::DrawItem d;
        d.mesh = &skid_mesh_;
        const f32 y = sim.surface_height(s.pos.x, s.pos.z) + 0.015f;
        d.matrix = trans({s.pos.x, y, s.pos.z}) * rot_y(s.yaw) * scale_m({1.0f, 1.0f, s.len});
        d.flags = gpu::DF_Transparent | gpu::DF_NoShadow;
        d.alpha = std::min(0.8f, s.alpha);
        d.tint = {1, 1, 1};
        r_->draw(d);
    }
}

void GameView::draw_rain(const Sim& sim) {
    const int count = static_cast<int>(sim.rain * 850.0f * std::min(1.0f, gs_.max_particles / 4000.0f));
    const Vec3 c = last_cam_pos_;
    const f32 t = sim.sim_time * 26.0f;
    for (int i = 0; i < count; ++i) {
        const u32 h1 = static_cast<u32>(i) * 2654435761u;
        const f32 rx = static_cast<f32>((h1 & 0xFFFFu)) / 65535.0f - 0.5f;
        const f32 rz = static_cast<f32>(((h1 >> 16) & 0xFFFFu)) / 65535.0f - 0.5f;
        f32 y = 24.0f - std::fmod(t + i * 0.618f, 24.0f);
        if (y < 0.0f) y += 24.0f;
        const Vec3 p(c.x + rx * 90.0f + y * 0.06f, c.y + y - 4.0f, c.z + rz * 90.0f);
        gpu::DrawItem d;
        d.mesh = &rain_mesh_;
        d.matrix = trans(p) * rot_z(0.14f);
        d.flags = gpu::DF_Transparent | gpu::DF_NoShadow | gpu::DF_DoubleSided;
        d.alpha = 0.30f * sim.rain;
        d.tint = {0.75f, 0.84f, 0.98f};
        r_->draw(d);
    }
}

void GameView::emit_beam(const Vec3& apex, const Vec3& base, f32 base_radius,
                         const Vec3& color, f32 alpha) {
    if (!cone_mesh_.vao || alpha <= 0.001f || base_radius <= 0.01f) return;
    Vec3 down = base - apex;
    if (down.length_sq() < 0.04f) return;
    down = down.normalized();
    const Vec3 ref = (std::abs(down.y) < 0.95f) ? Vec3(0, 1, 0) : Vec3(1, 0, 0);
    const Vec3 side1 = math::cross(ref, down).normalized();
    const Vec3 side2 = math::cross(down, side1).normalized();
    const Mat4 m = basis_mat(side1 * base_radius, apex - base, side2 * base_radius, apex);

    gpu::DrawItem d;
    d.mesh = &cone_mesh_;
    d.matrix = m;
    d.tint = color;
    d.emissive = {0.0f, 0.0f, 0.0f};
    d.alpha = alpha;
    d.flags = gpu::DF_Volumetric;
    r_->draw(d);
}

// ---- Particle & flash FX -----------------------------------------------------------


void GameView::add_flash(const Vec3& pos, const Vec3& color, f32 radius, f32 intensity, f32 life) {
    FlashLight f;
    f.pos = pos; f.color = color; f.radius = radius; f.intensity = intensity;
    f.life = life; f.max_life = life;
    flashes_.push_back(f);
    if (flashes_.size() > 48) flashes_.erase(flashes_.begin());
}

void GameView::consume_sim_fx(const Sim& sim) {
    const f32 q = std::max(0.15f, std::min(1.3f, gs_.max_particles / 6000.0f));
    auto budget = [&]() { return static_cast<int>(gs_.max_particles); };
    auto spawn = [&](const Vec3& pos, const Vec3& vel, const Vec3& col, f32 size, f32 growth,
                     f32 life, f32 alpha, f32 drag, f32 grav, bool add, bool ring = false) {
        if (static_cast<int>(particles_.size()) >= budget()) return;
        ViewParticle p;
        p.pos = pos; p.vel = vel; p.color = col;
        p.size = size; p.growth = growth; p.life = life; p.max_life = life;
        p.alpha = alpha; p.drag = drag; p.gravity = grav;
        p.rot = rand_range(0, 6.28f); p.rot_vel = rand_range(-3.0f, 3.0f);
        p.additive = add; p.ring = ring;
        particles_.push_back(p);
    };

    for (const auto& f : sim.fx) {
        const int cnt = std::max(1, std::min(60, f.count));
        switch (f.kind) {
            case FxKind::Spark: {
                const int n = std::min(36, static_cast<int>(cnt * 2 * q) + 3);
                for (int i = 0; i < n; ++i) {
                    Vec3 v = Vec3(rand_range(-1, 1), rand_range(0.2f, 1.4f), rand_range(-1, 1)).normalized() * rand_range(5.0f, 14.0f);
                    spawn(f.pos, v, f.color.x + f.color.y + f.color.z > 0 ? f.color : Vec3(1.0f, 0.7f, 0.25f),
                          rand_range(0.12f, 0.24f), -0.1f, rand_range(0.25f, 0.6f), 0.95f, 1.8f, 15.0f, true);
                }
                break;
            }
            case FxKind::Smoke: {
                const int n = std::min(16, static_cast<int>(cnt * q) + 1);
                for (int i = 0; i < n; ++i) {
                    const f32 s = f.scale * rand_range(0.8f, 1.6f);
                    spawn(f.pos + Vec3(rand_range(-0.3f, 0.3f), 0, rand_range(-0.3f, 0.3f)),
                          f.vel + Vec3(rand_range(-0.8f, 0.8f), rand_range(1.2f, 2.8f), rand_range(-0.8f, 0.8f)),
                          f.color.length_sq() > 0.01f ? f.color : Vec3(0.45f, 0.45f, 0.48f),
                          s, 1.4f, rand_range(1.1f, 2.2f), 0.45f, 1.2f, -0.4f, false);
                }
                break;
            }
            case FxKind::Fire: {
                const int n = std::min(28, static_cast<int>(cnt * 2 * q) + 2);
                for (int i = 0; i < n; ++i) {
                    const f32 s = f.scale * rand_range(0.7f, 1.4f);
                    spawn(f.pos, f.vel + Vec3(rand_range(-1.5f, 1.5f), rand_range(2.0f, 5.0f), rand_range(-1.5f, 1.5f)),
                          f.color.length_sq() > 0.01f ? f.color : Vec3(1.0f, 0.45f, 0.12f),
                          std::max(0.62f, s), 0.5f, rand_range(0.3f, 0.7f), 0.9f, 2.0f, -1.5f, true);
                }
                break;
            }
            case FxKind::Explosion: {
                for (int i = 0; i < static_cast<int>(42 * q); ++i) {
                    Vec3 v = Vec3(rand_range(-1, 1), rand_range(0, 1.5f), rand_range(-1, 1)).normalized() * rand_range(4.0f, 18.0f);
                    spawn(f.pos, v, {1.0f, rand_range(0.35f, 0.7f), 0.15f}, rand_range(1.2f, 2.6f) * f.scale,
                          1.8f, rand_range(0.45f, 1.05f), 1.0f, 2.6f, -2.0f, true);
                }
                for (int i = 0; i < static_cast<int>(26 * q); ++i) {
                    Vec3 v = Vec3(rand_range(-1, 1), rand_range(0.3f, 1.8f), rand_range(-1, 1)).normalized() * rand_range(3.0f, 9.0f);
                    spawn(f.pos + Vec3(0, 0.8f, 0), v, {0.16f, 0.15f, 0.16f}, rand_range(1.6f, 3.0f) * f.scale,
                          2.4f, rand_range(1.6f, 3.2f), 0.65f, 1.4f, -0.8f, false);
                }
                for (int i = 0; i < static_cast<int>(45 * q); ++i) {
                    Vec3 v = Vec3(rand_range(-1, 1), rand_range(0.1f, 1.6f), rand_range(-1, 1)).normalized() * rand_range(14.0f, 34.0f);
                    spawn(f.pos, v, {1.0f, 0.72f, 0.28f}, rand_range(0.18f, 0.32f), 0.0f,
                          rand_range(0.4f, 1.0f), 1.0f, 0.8f, 18.0f, true);
                }
                spawn(f.pos, {0, 0, 0}, {1.0f, 0.6f, 0.25f}, 2.0f, 42.0f, 0.55f, 0.85f, 0, 0, true, true);
                add_flash(f.pos + Vec3(0, 1.5f, 0), {1.0f, 0.58f, 0.22f}, 44.0f, 95.0f, 0.38f);
                break;
            }
            case FxKind::Shockwave: {
                spawn(f.pos, {0, 0, 0}, f.color, 1.5f * f.scale, 20.0f * f.scale, 0.5f, 0.8f, 0, 0, true, true);
                break;
            }
            case FxKind::Muzzle: {
                for (int i = 0; i < 5; ++i) {
                    Vec3 v = f.vel.normalized() * rand_range(4.0f, 12.0f) + Vec3(rand_range(-2, 2), rand_range(-1, 2), rand_range(-2, 2));
                    spawn(f.pos, v, {1.0f, 0.78f, 0.32f}, 0.22f, 0.0f, 0.08f, 1.0f, 4.0f, 0.0f, true);
                }
                spawn(f.pos, {0, 0, 0}, {1.0f, 0.65f, 0.2f}, 0.65f, 1.5f, 0.07f, 0.9f, 0, 0, true);
                add_flash(f.pos, {1.0f, 0.76f, 0.38f}, 12.0f, 16.0f, 0.07f);
                break;
            }
            case FxKind::WaterSplash:
            case FxKind::WaterJet: {
                const int n = std::min(40, static_cast<int>(cnt * 3 * q) + 6);
                for (int i = 0; i < n; ++i) {
                    Vec3 v = f.vel + Vec3(rand_range(-4, 4), rand_range(3, 11) * f.scale, rand_range(-4, 4));
                    spawn(f.pos, v, {0.62f, 0.85f, 0.98f}, rand_range(0.18f, 0.4f) * f.scale, 0.2f,
                          rand_range(0.5f, 1.1f), 0.85f, 0.6f, 14.0f, false);
                }
                break;
            }
            case FxKind::NitroFlame: {
                for (int i = 0; i < 3; ++i) {
                    spawn(f.pos + Vec3(rand_range(-0.1f, 0.1f), 0, rand_range(-0.1f, 0.1f)),
                          f.vel + Vec3(rand_range(-1.0f, 1.0f), rand_range(-0.4f, 0.8f), rand_range(-1.0f, 1.0f)),
                          {0.25f, 0.68f, 1.0f}, rand_range(0.62f, 0.95f) * f.scale, -0.3f,
                          rand_range(0.14f, 0.30f), 0.95f, 3.0f, 0.0f, true);
                }
                break;
            }
            case FxKind::Blood: {
                for (int i = 0; i < 8; ++i) {
                    Vec3 v = Vec3(rand_range(-3, 3), rand_range(1, 4.5f), rand_range(-3, 3));
                    spawn(f.pos, v, {0.48f, 0.03f, 0.05f}, rand_range(0.14f, 0.26f), 0.0f, 0.7f, 0.9f, 1.0f, 12.0f, false);
                }
                break;
            }
            case FxKind::RainSplash: {
                spawn(f.pos, {0, 0, 0}, {0.6f, 0.7f, 0.85f}, 0.10f, 1.4f, 0.22f, 0.45f, 0, 0, false, true);
                break;
            }
        }
    }
}

void GameView::update_and_submit_particles(f32 dt, const Sim& sim) {
    const Vec3 cam_t = last_cam_target_;

    // Continuous vehicle FX: drift smoke, nitro flames, damage smoke, burning wrecks.
    for (const auto& v : sim.vehicles) {
        if ((v.pos - cam_t).length_sq() > 170.0f * 170.0f) continue;
        const Vec3 fwd = forward_of(v.yaw);
        const Vec3 rgt = right_of(v.yaw);
        if (v.drifting && !v.destroyed && std::abs(v.speed) > 8.0f) {
            for (int side = -1; side <= 1; side += 2) {
                const Vec3 wp = v.pos - fwd * (v.dims.y * 1.5f) + rgt * (side * v.dims.z * 0.48f);
                if (rand01() < 0.65f) {
                    ViewParticle p;
                    p.pos = wp + Vec3(0, 0.25f, 0);
                    p.vel = v.vel * 0.12f + Vec3(rand_range(-0.5f, 0.5f), rand_range(0.5f, 1.2f), rand_range(-0.5f, 0.5f));
                    p.color = {0.72f, 0.72f, 0.75f};
                    p.size = 0.75f; p.growth = 2.0f; p.life = p.max_life = rand_range(0.7f, 1.2f);
                    p.alpha = 0.42f; p.drag = 2.0f; p.gravity = -0.2f; p.rot_vel = rand_range(-2, 2);
                    if (static_cast<int>(particles_.size()) < gs_.max_particles) particles_.push_back(p);
                }
            }
        }
        if (v.boosting && !v.destroyed) {
            for (int i = 0; i < 2; ++i) {
                if (static_cast<int>(particles_.size()) >= gs_.max_particles) break;
                ViewParticle p;
                p.pos = v.pos - fwd * (v.dims.y * 1.95f) + rgt * (i == 0 ? -0.32f : 0.32f) + Vec3(0, 0.38f, 0);
                p.vel = -fwd * 11.0f + v.vel * 0.35f;
                p.color = {0.22f, 0.62f, 1.0f};
                p.size = rand_range(0.64f, 0.95f); p.growth = -0.4f;
                p.life = p.max_life = rand_range(0.12f, 0.24f);
                p.alpha = 0.95f; p.drag = 3.0f; p.additive = true;
                particles_.push_back(p);
            }
        }
        if (v.health < 45.0f || v.destroyed) {
            if (rand01() < (v.destroyed ? 0.55f : 0.22f) && static_cast<int>(particles_.size()) < gs_.max_particles) {
                ViewParticle p;
                p.pos = v.pos + Vec3(0, 1.1f, 0) + fwd * (v.dims.y * 0.8f);
                p.vel = Vec3(rand_range(-0.4f, 0.4f), rand_range(1.5f, 3.0f), rand_range(-0.4f, 0.4f));
                p.color = v.destroyed ? Vec3(0.12f, 0.12f, 0.13f) : Vec3(0.32f, 0.32f, 0.34f);
                p.size = 0.9f; p.growth = 1.6f; p.life = p.max_life = rand_range(1.0f, 1.9f);
                p.alpha = 0.5f; p.drag = 0.8f;
                particles_.push_back(p);
            }
            if (v.destroyed && rand01() < 0.35f && static_cast<int>(particles_.size()) < gs_.max_particles) {
                ViewParticle p;
                p.pos = v.pos + Vec3(rand_range(-0.4f, 0.4f), 1.0f, rand_range(-0.4f, 0.4f));
                p.vel = {0, 2.6f, 0};
                p.color = {1.0f, 0.45f, 0.1f};
                p.size = 0.8f; p.growth = 0.4f; p.life = p.max_life = 0.45f;
                p.alpha = 0.85f; p.additive = true;
                particles_.push_back(p);
            }
        }
    }

    std::vector<ViewParticle> alive;
    alive.reserve(particles_.size());
    for (auto& p : particles_) {
        p.life -= dt;
        if (p.life <= 0.0f) continue;
        const f32 damp = std::max(0.0f, 1.0f - p.drag * dt);
        p.vel = p.vel * damp;
        p.vel.y -= p.gravity * dt;
        p.pos = p.pos + p.vel * dt;
        p.size = std::max(0.02f, p.size + p.growth * dt);
        p.rot += p.rot_vel * dt;
        alive.push_back(p);
    }
    particles_.swap(alive);
    const size_t cap = static_cast<size_t>(std::max(64, gs_.max_particles));
    if (particles_.size() > cap) particles_.erase(particles_.begin(), particles_.begin() + (particles_.size() - cap));

    for (const auto& p : particles_) {
        gpu::ParticleDraw pd;
        pd.pos = p.pos;
        pd.size = p.size;
        pd.color = p.color;
        pd.alpha = clamp01(p.life / std::max(0.01f, p.max_life)) * p.alpha;
        pd.rotation = p.rot;
        pd.additive = p.additive;
        pd.ring = p.ring;
        r_->add_particle(pd);
    }

    for (auto it = flashes_.begin(); it != flashes_.end();) {
        it->life -= dt;
        if (it->life <= 0.0f) it = flashes_.erase(it);
        else ++it;
    }
}

// ---- HUD -------------------------------------------------------------------------

namespace {

void draw_wrapped_text(gpu::Renderer* r, f32 x, f32 y, f32 scale, const std::string& text,
                       Color4 col, int max_chars, int max_lines = 2) {
    std::string line;
    int lines = 0;
    size_t i = 0;
    while (i < text.size() && lines < max_lines) {
        while (i < text.size() && text[i] == ' ') ++i;
        size_t end = i;
        while (end < text.size() && text[end] != ' ') ++end;
        std::string word = text.substr(i, end - i);
        if (!line.empty() && static_cast<int>(line.size() + 1 + word.size()) > max_chars) {
            r->hud_text(x, y + lines * scale * 10.5f, scale, line, col);
            ++lines;
            line = word;
            if (lines >= max_lines) break;
        } else {
            if (!line.empty()) line.push_back(' ');
            line += word;
        }
        i = end + 1;
    }
    if (!line.empty() && lines < max_lines) {
        r->hud_text(x, y + lines * scale * 10.5f, scale, line, col);
    }
}

std::string fmt_time_hhmm(f32 h) {
    h = std::fmod(h + 24.0f, 24.0f);
    int hh = static_cast<int>(h);
    int mm = static_cast<int>((h - hh) * 60.0f);
    if (mm >= 60) { mm = 0; hh = (hh + 1) % 24; }
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", hh, mm);
    return buf;
}

} // namespace

void GameView::draw_minimap(const Sim& sim, f32 cx, f32 cy, f32 radius) {
    const Vec3 ppos = (sim.in_vehicle_id >= 0 && sim.find_vehicle(sim.in_vehicle_id))
                          ? sim.find_vehicle(sim.in_vehicle_id)->pos
                          : sim.player_body.pos;
    const f32 yaw = sim.cam.yaw;
    // Camera screen-right in world is (-cos(yaw), 0, sin(yaw)); forward is (sin(yaw), 0, cos(yaw)).
    const f32 rx = -std::cos(yaw), rz = std::sin(yaw);
    const f32 fx = std::sin(yaw), fz = std::cos(yaw);
    const f32 scale = 0.34f; // pixels per meter

    auto to_map = [&](f32 wx, f32 wz, f32& sx, f32& sy) {
        const f32 dx = wx - ppos.x, dz = wz - ppos.z;
        sx = cx + (dx * rx + dz * rz) * scale;
        sy = cy - (dx * fx + dz * fz) * scale;
    };

    r_->hud_circle(cx, cy, radius + 8.0f, {0, 0, 0, 0.45f}, 48);
    r_->hud_circle(cx, cy, radius, {0.05f, 0.08f, 0.12f, 0.92f}, 48);

    auto clip_line = [&](f32 x0, f32 y0, f32 x1, f32 y1, f32 th, Color4 col) {
        // Sample midpoint steps & draw overlapping segments inside circle radius - 2.
        const f32 lim = radius - 3.0f;
        auto inside = [&](f32 x, f32 y) { const f32 dx = x - cx, dy = y - cy; return dx * dx + dy * dy <= lim * lim; };
        const int steps = 24;
        bool prev_ok = false;
        f32 px = 0, py = 0;
        for (int s = 0; s <= steps; ++s) {
            const f32 t = static_cast<f32>(s) / steps;
            const f32 x = x0 + (x1 - x0) * t, y = y0 + (y1 - y0) * t;
            if (inside(x, y)) {
                if (prev_ok) r_->hud_line(px, py, x, y, th, col);
                else {
                    // Draw tiny segment from point to itself-ish for first visible sample.
                    r_->hud_line(x, y, x + 0.01f, y, th, col);
                }
                prev_ok = true; px = x; py = y;
            } else {
                prev_ok = false;
            }
        }
    };

    // Beach sand strip & Ocean Drive & road grid (North-up world coords rotated into map).
    auto draw_world_band = [&](f32 wx0, f32 wz0, f32 wx1, f32 wz1, f32 width_m, Color4 col) {
        f32 ax, ay, bx, by;
        to_map(wx0, wz0, ax, ay);
        to_map(wx1, wz1, bx, by);
        clip_line(ax, ay, bx, by, std::max(2.0f, width_m * scale), col);
    };
    draw_world_band(Sim::BEACH_START_X + 12.0f, -430.0f, Sim::BEACH_START_X + 12.0f, 430.0f, 30.0f, {0.42f, 0.36f, 0.22f, 0.85f});
    for (int i = 0; i < Sim::GRID_LINES; ++i) {
        const f32 c = Sim::GRID_START + i * Sim::GRID_STEP;
        draw_world_band(c, -370.0f, c, 330.0f, 22.0f, {0.20f, 0.23f, 0.29f, 0.95f});
        draw_world_band(-370.0f, c, 330.0f, c, 22.0f, {0.20f, 0.23f, 0.29f, 0.95f});
    }
    draw_world_band(Sim::COAST_ROAD_X, -410.0f, Sim::COAST_ROAD_X, 410.0f, 24.0f, {0.24f, 0.33f, 0.38f, 0.95f});

    // Park block green fill & buildings.
    {
        const Vec3 corners[4] = {{-185, 0, 55}, {-95, 0, 55}, {-95, 0, 145}, {-185, 0, 145}};
        f32 mx[4], my[4]; bool all_in = true;
        for (int k = 0; k < 4; ++k) { to_map(corners[k].x, corners[k].z, mx[k], my[k]); f32 dx = mx[k] - cx, dy = my[k] - cy; if (dx * dx + dy * dy > (radius - 3) * (radius - 3)) all_in = false; }
        if (all_in) {
            Color4 gc{0.13f, 0.32f, 0.20f, 0.9f};
            r_->hud_tri({mx[0], my[0]}, {mx[1], my[1]}, {mx[2], my[2]}, gc);
            r_->hud_tri({mx[0], my[0]}, {mx[2], my[2]}, {mx[3], my[3]}, gc);
        }
    }
    for (const auto& b : sim.buildings) {
        if (std::abs(b.min.x - ppos.x) > 320.0f || std::abs(b.min.z - ppos.z) > 320.0f) continue;
        f32 x0, y0, x1, y1;
        to_map(b.min.x, b.min.z, x0, y0);
        to_map(b.max.x, b.max.z, x1, y1);
        const f32 bx = (x0 + x1) * 0.5f, by = (y0 + y1) * 0.5f;
        const f32 rr = std::hypot(x1 - x0, y1 - y0) * 0.5f;
        if ((bx - cx) * (bx - cx) + (by - cy) * (by - cy) > (radius - 3 - rr * 0.5f) * (radius - 3 - rr * 0.5f)) continue;
        Color4 col = (b.max.y > 45.0f) ? Color4{0.28f, 0.36f, 0.48f, 0.95f} : Color4{0.30f, 0.30f, 0.36f, 0.95f};
        r_->hud_quad(std::min(x0, x1), std::min(y0, y1), std::max(x0, x1), std::max(y0, y1), col);
    }

    // Vehicles & police dots.
    const f32 now = sim.sim_time;
    for (const auto& v : sim.vehicles) {
        if (v.destroyed) continue;
        f32 sx, sy;
        to_map(v.pos.x, v.pos.z, sx, sy);
        const f32 dx = sx - cx, dy = sy - cy;
        if (dx * dx + dy * dy > (radius - 6.0f) * (radius - 6.0f)) continue;
        const bool pol = (v.label.find("VCPD") != std::string::npos) || v.ai == Vehicle::Ai::Police;
        if (pol) {
            const bool red = static_cast<int>(now * 8) % 2 == 0;
            r_->hud_circle(sx, sy, 3.6f, red ? Color4{1, 0.2f, 0.2f, 1} : Color4{0.25f, 0.5f, 1, 1}, 12);
        } else if (v.ai != Vehicle::Ai::Parked) {
            r_->hud_circle(sx, sy, 2.2f, {0.65f, 0.68f, 0.72f, 0.7f}, 8);
        }
    }

    // Mission start icons + active objective marker (clamped to rim).
    for (int i = 0; i < 5; ++i) {
        const Vec3 mp = Sim::mission_marker_pos(i);
        f32 sx, sy;
        to_map(mp.x, mp.z, sx, sy);
        float dx = sx - cx, dy = sy - cy;
        const f32 dl = std::hypot(dx, dy);
        if (dl > radius - 12.0f) { const f32 k = (radius - 12.0f) / std::max(1.0f, dl); sx = cx + dx * k; sy = cy + dy * k; }
        r_->hud_diamond(sx, sy, 6.5f, {1.0f, 0.82f, 0.2f, 0.95f});
    }
    const Vec3 mt = sim.current_mission_target();
    if (mt.y > -1000.0f) {
        f32 sx, sy;
        to_map(mt.x, mt.z, sx, sy);
        float dx = sx - cx, dy = sy - cy;
        const f32 dl = std::hypot(dx, dy);
        if (dl > radius - 10.0f) { const f32 k = (radius - 10.0f) / std::max(1.0f, dl); sx = cx + dx * k; sy = cy + dy * k; }
        r_->hud_diamond(sx, sy, 9.5f, {0.2f, 0.95f, 1.0f, 1.0f});
    }

    // Player arrow at center pointing up (heading = camera forward).
    Color4 pc{1.0f, 1.0f, 1.0f, 1.0f};
    r_->hud_tri({cx, cy - 9.5f}, {cx - 7.0f, cy + 7.5f}, {cx + 7.0f, cy + 7.5f}, pc);
    r_->hud_ring(cx, cy, radius + 2.0f, 3.0f, {0.20f, 0.85f, 0.95f, 0.85f}, 48);
}

void GameView::draw_big_map(const Sim& sim) {
    const f32 w = last_w_, h = last_h_;
    r_->hud_quad(0, 0, w, h, {0.02f, 0.03f, 0.06f, 0.86f});
    const f32 map_cx = w * 0.42f, map_cy = h * 0.52f;
    const f32 scale = std::min(w * 0.72f, h * 0.86f) / 1100.0f;
    auto to_px = [&](f32 wx, f32 wz) -> Vec2 { return {map_cx + wx * scale, map_cy + wz * scale}; };

    // Ocean & island outline.
    r_->hud_quad(0, 0, w, h, {0.03f, 0.10f, 0.18f, 0.35f});
    Vec2 isl0 = to_px(-402, -428), isl1 = to_px(Sim::BEACH_START_X, 428);
    r_->hud_quad(isl0.x, isl0.y, isl1.x, isl1.y, {0.12f, 0.15f, 0.18f, 1.0f});
    Vec2 sea0 = to_px(Sim::BEACH_START_X, -428), sea1 = to_px(Sim::SHORE_X, 428);
    r_->hud_quad(sea0.x, sea0.y, sea1.x, sea1.y, {0.45f, 0.40f, 0.24f, 1.0f});

    // Roads.
    for (int i = 0; i < Sim::GRID_LINES; ++i) {
        const f32 c = Sim::GRID_START + i * Sim::GRID_STEP;
        Vec2 a = to_px(c - 11, -370), b = to_px(c + 11, 330);
        r_->hud_quad(a.x, a.y, b.x, b.y, {0.25f, 0.28f, 0.34f, 1.0f});
        Vec2 c0 = to_px(-370, c - 11), c1 = to_px(330, c + 11);
        r_->hud_quad(c0.x, c0.y, c1.x, c1.y, {0.25f, 0.28f, 0.34f, 1.0f});
    }
    Vec2 od0 = to_px(Sim::COAST_ROAD_X - 13, -415), od1 = to_px(Sim::COAST_ROAD_X + 13, 415);
    r_->hud_quad(od0.x, od0.y, od1.x, od1.y, {0.25f, 0.38f, 0.42f, 1.0f});

    // Buildings & park.
    Vec2 pk0 = to_px(-185, 55), pk1 = to_px(-95, 145);
    r_->hud_quad(pk0.x, pk0.y, pk1.x, pk1.y, {0.16f, 0.38f, 0.22f, 1.0f});
    for (const auto& b : sim.buildings) {
        Vec2 a = to_px(b.min.x, b.min.z), c = to_px(b.max.x, b.max.z);
        r_->hud_quad(a.x, a.y, c.x, c.y, (b.max.y > 50.0f) ? Color4{0.36f, 0.46f, 0.60f, 1} : Color4{0.32f, 0.32f, 0.38f, 1});
    }

    // Mission markers 1..5.
    for (int i = 0; i < 5; ++i) {
        const Vec3 mp = Sim::mission_marker_pos(i);
        Vec2 p = to_px(mp.x, mp.z);
        r_->hud_circle(p.x, p.y, 15.0f, {0.95f, 0.72f, 0.15f, 1.0f}, 24);
        r_->hud_text(p.x - 4.0f * 1.6f, p.y - 5.5f * 1.6f, 1.6f, std::to_string(i + 1), {0.08f, 0.06f, 0.02f, 1.0f}, 0, false);
    }

    // Active mission target & route line.
    const Vec3 ppos = (sim.in_vehicle_id >= 0 && sim.find_vehicle(sim.in_vehicle_id))
                          ? sim.find_vehicle(sim.in_vehicle_id)->pos : sim.player_body.pos;
    const Vec3 mt = sim.current_mission_target();
    if (mt.y > -1000.0f) {
        Vec2 a = to_px(ppos.x, ppos.z), b = to_px(mt.x, mt.z);
        r_->hud_line(a.x, a.y, b.x, b.y, 3.0f, {0.2f, 0.95f, 1.0f, 0.85f});
        r_->hud_ring(b.x, b.y, 18.0f, 4.0f, {0.2f, 0.95f, 1.0f, 1.0f}, 28);
    }
    Vec2 pp = to_px(ppos.x, ppos.z);
    r_->hud_circle(pp.x, pp.y, 9.0f, {1.0f, 0.25f, 0.2f, 1.0f}, 20);
    r_->hud_ring(pp.x, pp.y, 12.0f, 2.5f, {1, 1, 1, 0.9f}, 20);

    r_->hud_text(w * 0.04f, h * 0.04f, 3.0f, "GRAND CITY - TACTICAL MAP", {0.25f, 0.92f, 1.0f, 1.0f});
    const f32 lx = w * 0.75f;
    r_->hud_quad(lx - 24.0f, h * 0.14f, w * 0.97f, h * 0.82f, {0.04f, 0.05f, 0.09f, 0.85f});
    r_->hud_text(lx, h * 0.17f, 1.8f, "MISSIONS", {1.0f, 0.82f, 0.25f, 1.0f});
    static const char* mnames[5] = {"1 HOT WHEELS", "2 STREET RACE", "3 TAXI FARE", "4 STUNT RUN", "5 BANK HEIST"};
    for (int i = 0; i < 5; ++i) {
        r_->hud_text(lx, h * 0.22f + i * 34.0f, 1.6f, mnames[i], {0.92f, 0.94f, 0.98f, 1.0f});
    }
    r_->hud_text(lx, h * 0.44f, 1.5f, "CYAN RING - OBJECTIVE", {0.2f, 0.95f, 1.0f, 1.0f});
    r_->hud_text(lx, h * 0.48f, 1.5f, "RED DOT - YOU", {1.0f, 0.35f, 0.3f, 1.0f});
    draw_wrapped_text(r_, lx, h * 0.56f, 1.4f, "DRIVE INTO GOLDEN CORONA MARKERS OR PRESS M TO START A MISSION", {0.8f, 0.84f, 0.92f, 1}, 26, 4);
    r_->hud_text(lx, h * 0.76f, 1.4f, "TAB CLOSE MAP", {0.25f, 0.9f, 1.0f, 1.0f});
}

void GameView::draw_help_card(const Sim& sim) {
    const f32 w = last_w_, h = last_h_;
    (void)sim;
    if (help_hint_timer <= 0.0f && !show_help) {
        r_->hud_quad(w * 0.5f - 330.0f, h - 34.0f, w * 0.5f + 330.0f, h - 8.0f, {0.02f, 0.03f, 0.06f, 0.55f});
        const std::string hint = std::string("F1 HELP   TAB MAP   M MISSION   F4 GFX: ") + gs_.preset_name();
        r_->hud_text(w * 0.5f - 305.0f, h - 27.0f, 1.35f, hint, {0.78f, 0.92f, 1.0f, 0.95f});
        return;
    }
    const f32 cw = std::min(880.0f, w * 0.66f), ch = 272.0f;
    const f32 x0 = w * 0.5f - cw * 0.5f, y0 = 86.0f;
    r_->hud_quad(x0, y0, x0 + cw, y0 + ch, {0.02f, 0.03f, 0.06f, 0.78f});
    r_->hud_rect(x0, y0, x0 + cw, y0 + ch, {0.22f, 0.88f, 0.98f, 0.65f}, 2.0f);
    r_->hud_text(x0 + 18.0f, y0 + 12.0f, 1.9f, "NEON GRAND CITY - CONTROLS", {1.0f, 0.82f, 0.25f, 1.0f});
    r_->hud_text(x0 + cw - 300.0f, y0 + 14.0f, 1.4f, std::string("GFX: ") + gs_.preset_name(), {0.25f, 0.95f, 1.0f, 1.0f});

    static const char* left[9] = {
        "WASD  MOVE / DRIVE / FLY",
        "SHIFT NITRO / SPRINT    SPACE HANDBRAKE",
        "F     ENTER OR EXIT VEHICLE",
        "LMB SHOOT   RMB AIM   1-4 WEAPONS",
        "F5-F8 SPAWN SUPER / MUSCLE / POLICE / HELI",
        "F10 SPAWN CUSTOM .GLB CAR",
        "B SIREN     Q HORN     P PAUSE",
        "C BULLET TIME          R RADIO",
        "ESC QUIT    F9 PHOTO    F2 HIDE HUD"
    };
    static const char* right[9] = {
        "V CAMERA MODE     ARROWS ORBIT",
        "T TIME OF DAY     U RAIN / WETNESS",
        "Y TIME FLOW       K CLEAR WANTED",
        "G ADD WANTED STARS",
        "M START NEXT MISSION",
        "TAB HOLD / TOGGLE BIG MAP",
        "F4 CYCLE GRAPHICS PRESET",
        "F6-F7 SPAWN CARS  F8 POLICE",
        "F8 HELI IN FRONT OF YOU"
    };
    for (int i = 0; i < 9; ++i) {
        r_->hud_text(x0 + 18.0f, y0 + 44.0f + i * 24.0f, 1.22f, left[i], {0.88f, 0.92f, 0.98f, 1.0f});
        r_->hud_text(x0 + cw * 0.53f, y0 + 44.0f + i * 24.0f, 1.15f, right[i], {0.80f, 0.88f, 0.96f, 1.0f});
    }
}

void GameView::draw_hud(const Sim& sim, const InputState& in) {
    (void)in;
    const f32 w = last_w_, h = last_h_;

    if (show_map) {
        draw_big_map(sim);
        r_->hud_flush();
        return; // caller's hud_flush will be a no-op once buffer cleared
    }

    // ---- Top-right: cash, clock, wanted stars, health/armor bars ----
    char cash_buf[48];
    std::snprintf(cash_buf, sizeof(cash_buf), "$%d", static_cast<int>(sim.cash));
    const f32 rx = w - 30.0f;
        r_->hud_text(rx, 24.0f, 2.6f, cash_buf, {0.35f, 1.0f, 0.48f, 1.0f}, 2);
    r_->hud_text(rx, 58.0f, 1.5f, fmt_time_hhmm(sim.time_of_day) + "  " + sim.district_at((sim.in_vehicle_id >= 0 && sim.find_vehicle(sim.in_vehicle_id)) ? sim.find_vehicle(sim.in_vehicle_id)->pos : sim.player_body.pos),
                 {0.88f, 0.93f, 1.0f, 0.95f}, 2);

    const int stars = sim.wanted_stars();
    for (int i = 0; i < 5; ++i) {
        const f32 sx = w - 42.0f - i * 30.0f;
        Color4 c = {0.22f, 0.24f, 0.30f, 0.65f};
        if (i < stars) {
            const f32 pulse = sim.evade_timer > 0.5f ? (0.55f + 0.45f * std::sin(sim.sim_time * 8.0f)) : 1.0f;
            c = {1.0f, 0.84f * pulse, 0.18f * pulse, 1.0f};
        }
        r_->hud_star(sx, 102.0f, 13.0f, 6.0f, c);
    }

    auto bar = [&](f32 y, f32 frac, Color4 col) {
        const f32 bw = 190.0f, bx = w - 30.0f - bw;
        r_->hud_quad(bx - 3, y - 3, bx + bw + 3, y + 13, {0, 0, 0, 0.6f});
        r_->hud_quad(bx, y, bx + bw * clamp01(frac), y + 10, col);
    };
    bar(122.0f, sim.health / 100.0f, {0.95f, 0.22f, 0.28f, 1.0f});
    bar(139.0f, sim.armor / 100.0f, {0.25f, 0.68f, 1.0f, 1.0f});
    if (sim.bullet_time > 0.0f) {
        r_->hud_text(w - 225.0f, 162.0f, 1.4f, "BULLET TIME", {0.4f, 0.85f, 1.0f, 1.0f});
    }

    // ---- Bottom-left: minimap + district ----
    const f32 mm_x = 168.0f, mm_y = h - 182.0f, mm_r = 124.0f;
    draw_minimap(sim, mm_x, mm_y, mm_r);
    const Vec3 ppos = (sim.in_vehicle_id >= 0 && sim.find_vehicle(sim.in_vehicle_id))
                          ? sim.find_vehicle(sim.in_vehicle_id)->pos : sim.player_body.pos;
    const std::string dist = sim.district_at(ppos);
    r_->hud_quad(mm_x - mm_r, mm_y + mm_r + 10.0f, mm_x + mm_r, mm_y + mm_r + 38.0f, {0.02f, 0.03f, 0.06f, 0.65f});
    r_->hud_text(mm_x - mm_r + 10.0f, mm_y + mm_r + 17.0f, 1.55f, dist, {1.0f, 0.86f, 0.32f, 1.0f});

    // ---- Weapon card next to minimap ----
    static const char* wnames[4] = {"FIST", "PISTOL", "SMG", "ROCKET LAUNCHER"};
    const int wi = std::min(3, static_cast<int>(sim.weapon));
    r_->hud_quad(mm_x + mm_r + 14.0f, mm_y + mm_r - 54.0f, mm_x + mm_r + 210.0f, mm_y + mm_r + 4.0f, {0.02f, 0.03f, 0.06f, 0.62f});
    r_->hud_text(mm_x + mm_r + 24.0f, mm_y + mm_r - 42.0f, 1.6f, wnames[wi], {0.25f, 0.92f, 1.0f, 1.0f});
    if (wi != 0) r_->hud_text(mm_x + mm_r + 24.0f, mm_y + mm_r - 20.0f, 1.3f, "INFINITE AMMO", {0.85f, 0.88f, 0.95f, 0.9f});

    // ---- Speedometer + vehicle info (bottom-right) ----
    if (sim.in_vehicle_id >= 0) {
        if (const Vehicle* v = sim.find_vehicle(sim.in_vehicle_id)) {
            const f32 cx = w - 156.0f, cy = h - 152.0f, r = 104.0f;
            r_->hud_circle(cx, cy, r + 12.0f, {0.01f, 0.02f, 0.04f, 0.72f}, 48);
            r_->hud_arc(cx, cy, r, 11.0f, 150.0f, 390.0f, {0.16f, 0.20f, 0.28f, 0.95f}, 44);
            const f32 kmh = std::abs(v->speed) * 3.6f;
            const f32 max_kmh = v->kind == VKind::Heli ? 260.0f : 260.0f;
            const f32 frac = clamp01(kmh / max_kmh);
            const f32 end_a = 150.0f + 240.0f * frac;
            if (frac > 0.01f) {
                r_->hud_arc(cx, cy, r, 11.0f, 150.0f, std::max(151.0f, end_a),
                            v->boosting ? Color4{0.2f, 0.85f, 1.0f, 1.0f} : Color4{1.0f, 0.48f, 0.16f, 1.0f}, 40);
            }
            char sbuf[24];
            std::snprintf(sbuf, sizeof(sbuf), "%d", static_cast<int>(kmh));
            r_->hud_text(cx, cy - 22.0f, 3.8f, sbuf, {1.0f, 1.0f, 1.0f, 1.0f}, 1);
            r_->hud_text(cx, cy + 28.0f, 1.5f, "KM/H", {0.65f, 0.82f, 0.95f, 1.0f}, 1);
            r_->hud_text(cx, cy - 64.0f, 1.35f, v->label, {1.0f, 0.82f, 0.25f, 1.0f}, 1);
            // Nitro bar.
            r_->hud_quad(cx - 80.0f, cy + r + 14.0f, cx + 80.0f, cy + r + 24.0f, {0.05f, 0.08f, 0.14f, 0.85f});
            r_->hud_quad(cx - 80.0f, cy + r + 14.0f, cx - 80.0f + 160.0f * clamp01(v->nitro / 100.0f), cy + r + 24.0f,
                         v->boosting ? Color4{0.2f, 0.85f, 1.0f, 1.0f} : Color4{0.15f, 0.55f, 0.95f, 0.95f});
            if (v->kind == VKind::Heli) {
                char abuf[32];
                std::snprintf(abuf, sizeof(abuf), "ALT %dM", static_cast<int>(std::max(0.0f, v->pos.y)));
                r_->hud_text(cx, cy + 50.0f, 1.5f, abuf, {0.8f, 0.95f, 1.0f, 1.0f}, 1);
            }
            if (v->stunt_banner_timer > 0.0f && v->last_stunt_bonus > 0.0f) {
                char stbuf[64];
                std::snprintf(stbuf, sizeof(stbuf), "STUNT BONUS +$%d", static_cast<int>(v->last_stunt_bonus));
                r_->hud_quad(w * 0.5f - 220.0f, 380.0f, w * 0.5f + 220.0f, 426.0f, {0, 0, 0, 0.55f});
                r_->hud_text(w * 0.5f - 205.0f, 390.0f, 2.2f, stbuf, {0.3f, 1.0f, 0.75f, 1.0f});
            }
        }
    }

    // ---- On-foot crosshair ----
    if (sim.in_vehicle_id < 0 && !sim.wasted && !sim.busted) {
        const f32 cx = w * 0.5f, cy = h * 0.5f;
        Color4 cc{0.25f, 0.96f, 1.0f, 0.95f};
        r_->hud_line(cx - 16, cy, cx - 5, cy, 2.2f, cc);
        r_->hud_line(cx + 5, cy, cx + 16, cy, 2.2f, cc);
        r_->hud_line(cx, cy - 16, cx, cy - 5, 2.2f, cc);
        r_->hud_line(cx, cy + 5, cx, cy + 16, 2.2f, cc);
        r_->hud_circle(cx, cy, 2.0f, cc, 10);
    }

    // ---- Mission panel (top-left) ----
    if (sim.mission.active) {
        r_->hud_quad(24.0f, 22.0f, 24.0f + 430.0f, 134.0f, {0.02f, 0.03f, 0.06f, 0.70f});
        r_->hud_quad(24.0f, 22.0f, 28.0f, 134.0f, {1.0f, 0.78f, 0.2f, 1.0f});
        r_->hud_text(40.0f, 32.0f, 2.0f, sim.mission.title, {1.0f, 0.82f, 0.25f, 1.0f});
        draw_wrapped_text(r_, 40.0f, 62.0f, 1.45f, sim.mission.objective, {0.92f, 0.95f, 1.0f, 1.0f}, 44, 2);
        if (sim.mission.timer > 0.0f) {
            char tb[32];
            std::snprintf(tb, sizeof(tb), "TIME %d", static_cast<int>(std::ceil(sim.mission.timer)));
            r_->hud_text(40.0f, 108.0f, 1.6f, tb, sim.mission.timer < 15.0f ? Color4{1, 0.3f, 0.25f, 1} : Color4{0.3f, 0.95f, 1, 1});
        }
    } else {
        r_->hud_quad(24.0f, 22.0f, 410.0f, 64.0f, {0.02f, 0.03f, 0.06f, 0.55f});
        r_->hud_text(36.0f, 33.0f, 1.55f, "PRESS M FOR MISSION - DRIVE TO CORONAS", {1.0f, 0.86f, 0.35f, 1.0f});
    }

    // Off-screen / screen-space waypoint arrow toward objective.
    const Vec3 mt = sim.current_mission_target();
    if (mt.y > -1000.0f) {
        f32 sx = 0, sy = 0;
        const bool on_scr = project_to_screen(sim, mt + Vec3(0, 2.0f, 0), sx, sy);
        if (on_scr && sx > 40 && sx < w - 40 && sy > 40 && sy < h - 40) {
            r_->hud_diamond(sx, sy - 12.0f, 9.0f, {1.0f, 0.78f, 0.2f, 0.95f});
        } else {
            // Direction indicator on a ring around screen center.
            const Vec3 dir = (mt - last_cam_pos_).normalized();
            const Mat4 view = Mat4::look_at(last_cam_pos_, last_cam_target_, {0, 1, 0});
            const Vec3 vv = view.transform_dir(dir);
            f32 dx = vv.x, dy = -vv.y;
            if (vv.z > 0) { dx = -dx; dy = -dy; }
            const f32 l = std::max(0.001f, std::hypot(dx, dy));
            dx /= l; dy /= l;
            const f32 ax = w * 0.5f + dx * std::min(w, h) * 0.34f;
            const f32 ay = h * 0.5f + dy * std::min(w, h) * 0.34f;
            r_->hud_circle(ax, ay, 12.0f, {0, 0, 0, 0.55f}, 20);
            r_->hud_diamond(ax, ay, 8.0f, {1.0f, 0.8f, 0.2f, 1.0f});
        }
    }

    // ---- Center banners, arrest bar, WASTED / BUSTED ----
    if (sim.mission.banner_timer > 0.0f && !sim.mission.banner.empty()) {
        const Color4 bc = sim.mission.banner_good ? Color4{1.0f, 0.82f, 0.25f, 1} : Color4{1.0f, 0.25f, 0.25f, 1};
        r_->hud_quad(0, 200.0f, w, 258.0f, {0, 0, 0, 0.55f});
        r_->hud_text(w * 0.5f - r_->hud_text_width(3.0f, sim.mission.banner) * 0.5f, 214.0f, 3.0f, sim.mission.banner, bc, 0);
    }
    if (sim.arrest_progress > 0.05f && !sim.busted) {
        r_->hud_quad(w * 0.5f - 180.0f, h * 0.72f, w * 0.5f + 180.0f, h * 0.72f + 22.0f, {0, 0, 0, 0.65f});
        r_->hud_quad(w * 0.5f - 176.0f, h * 0.72f + 4.0f, w * 0.5f - 176.0f + 352.0f * clamp01(sim.arrest_progress / 2.8f), h * 0.72f + 18.0f, {0.3f, 0.55f, 1.0f, 1});
        r_->hud_text(w * 0.5f - 80.0f, h * 0.72f - 24.0f, 1.6f, "BUSTING!", {0.5f, 0.75f, 1, 1});
    }
    if (sim.wasted || sim.busted) {
        r_->hud_quad(0, 0, w, h, sim.wasted ? Color4{0.45f, 0.0f, 0.04f, 0.35f} : Color4{0.02f, 0.08f, 0.32f, 0.35f});
        const std::string msg = sim.wasted ? "WASTED" : "BUSTED";
        r_->hud_text(w * 0.5f - r_->hud_text_width(9.0f, msg) * 0.5f, h * 0.44f, 9.0f, msg, {1.0f, 0.85f, 0.85f, 1.0f}, 0);
    }

    draw_help_card(sim);
}

} // namespace gcity
} // namespace neon
#endif // _WIN32
