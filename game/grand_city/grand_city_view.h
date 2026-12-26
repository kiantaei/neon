// =============================================================================
// NEON: GRAND CITY - GPU view (HDR PBR world + dynamic lights + particles + HUD)
// =============================================================================
#ifdef _WIN32
#pragma once

#include "renderer.h"
#include "grand_city_sim.h"
#include "render/graphics_settings.h"

#include <string>
#include <vector>

namespace neon {
namespace gcity {

class GameView {
public:
    ~GameView();

    bool initialize(gpu::Renderer& renderer, const std::string& asset_dir, const Sim& sim,
                    std::string* error = nullptr);
    void shutdown();

    // Add an external .glb as a drivable custom car slot (returns slot index, >=1).
    int add_custom_vehicle_glb(const std::string& path, std::string* error = nullptr);
    int custom_slot_count() const { return static_cast<int>(custom_models_.size()); }

    void render(const Sim& sim, const InputState& in, f32 frame_dt);

    // Apply preset / custom graphics settings to view-side quality (re-bakes static
    // procedural textures when texture_resolution changes). Renderer knobs are set
    // by apply_graphics_settings in the app layer.
    void set_graphics_settings(const render::GraphicsSettings& gs, const Sim& sim);
    const render::GraphicsSettings& graphics_settings() const { return gs_; }
    u32 applied_texture_resolution() const { return applied_tex_res_; }
    gpu::Environment current_environment(const Sim& sim) const;
    bool project_to_screen(const Sim& sim, const math::Vec3& world, f32& out_x, f32& out_y) const;

    bool show_hud = true;
    bool show_help = true;
    bool show_map = false;
    f32 help_hint_timer = 24.0f;

private:
    enum class StaticLayer : u8 { Normal, Windows, ShopFront, NeonHdr };

    struct StaticEntry {
        gpu::GpuMesh mesh;
        StaticLayer layer = StaticLayer::Normal;
        u32 flags = 0;
    };

    struct ViewParticle {
        math::Vec3 pos{0, 0, 0}, vel{0, 0, 0}, color{1, 1, 1};
        f32 size = 1.0f, growth = 0.0f, life = 1.0f, max_life = 1.0f;
        f32 alpha = 1.0f, drag = 0.0f, gravity = 0.0f, rot = 0.0f, rot_vel = 0.0f;
        bool additive = false, ring = false;
    };

    struct FlashLight {
        math::Vec3 pos{0, 0, 0}, color{1, 1, 1};
        f32 radius = 20.0f, intensity = 30.0f, life = 0.5f, max_life = 0.5f;
    };

    gpu::Renderer* r_ = nullptr;
    std::string asset_dir_, city_dir_;

    // GLB model library.
    gpu::GpuModel cars_[8];
    gpu::GpuModel heli_, police_heli_, boat_;
    gpu::GpuModel hero_char_, cop_char_;
    gpu::GpuModel palm_, park_tree_, lamp_, tlight_;
    gpu::GpuModel billboards_[4], ramp_, bench_, hydrant_, dumpster_, busstop_, helipad_;
    gpu::GpuModel containers_[3];
    std::vector<gpu::GpuModel> custom_models_; // slot 0 = NeonInterceptor, 1.. = user .glb

    // Baked static city geometry (bucketed by material for GPU instancing).
    std::vector<StaticEntry> static_meshes_;

    // Helper / dynamic primitive meshes.
    gpu::GpuMesh cone_mesh_, marker_mesh_, skid_mesh_, ring_mesh_, octa_mesh_, rain_mesh_, crate_mesh_;
    render::GraphicsSettings gs_;
    u32 applied_tex_res_ = 512;
    math::Vec3 last_cam_pos_{0, 5, -10};
    math::Vec3 last_cam_target_{0, 1, 0};
    f32 last_cam_fov_ = 58.0f;
    f32 last_w_ = 1920.0f, last_h_ = 1080.0f;

    // Runtime FX pools.
    std::vector<ViewParticle> particles_;
    std::vector<FlashLight> flashes_;
    u32 rng_ = 987654321u;

    f32 env_night_ = 0.3f;
    math::Vec3 env_fog_{0.5f, 0.4f, 0.4f};
    math::Vec3 env_horizon_{1.0f, 0.5f, 0.3f}, env_zenith_{0.1f, 0.2f, 0.5f};
    math::Vec3 env_sun_{3.0f, 2.0f, 1.2f}, env_sun_dir_{-0.5f, 0.3f, -0.8f};

    // Internal helpers.
    bool apply_graphics(const render::GraphicsSettings& gs, std::string* error);
    void build_static_city(const Sim& sim);
    void build_primitive_meshes();

    void draw_static(const Sim& sim);
    void draw_vehicles(const Sim& sim, f32 night);
    void draw_vehicle_model(const Sim& sim, const Vehicle& v, const gpu::GpuModel& m,
                            const math::Mat4& inst, bool is_police, f32 night, bool player_car);
    void draw_props(const Sim& sim, f32 night);
    void draw_characters(const Sim& sim, const InputState& in);
    void draw_ped_model(const gpu::GpuModel& m, const Ped& p, bool is_player, bool tint_outfit,
                        const math::Vec3& shirt, const math::Vec3& pants, const math::Vec3& hair,
                        const math::Vec3& skin);
    void draw_markers_and_pickups(const Sim& sim);
    void draw_skids(const Sim& sim);
    void draw_rain(const Sim& sim);
    void emit_beam(const math::Vec3& apex, const math::Vec3& base, f32 base_radius,
                   const math::Vec3& color, f32 alpha);

    void consume_sim_fx(const Sim& sim);
    void update_and_submit_particles(f32 dt, const Sim& sim);
    void add_flash(const math::Vec3& pos, const math::Vec3& color, f32 radius, f32 intensity, f32 life);
    f32 rand01();
    f32 rand_range(f32 a, f32 b);

    gpu::Environment compute_environment(const Sim& sim) const;
    gpu::CameraView compute_camera(const Sim& sim) const;

    void draw_hud(const Sim& sim, const InputState& in);
    void draw_minimap(const Sim& sim, f32 cx, f32 cy, f32 radius);
    void draw_big_map(const Sim& sim);
    void draw_help_card(const Sim& sim);

    static f32 clamp01(f32 v);
    static math::Vec3 lerp3(const math::Vec3& a, const math::Vec3& b, f32 t);
};

} // namespace gcity
} // namespace neon

#endif // _WIN32
