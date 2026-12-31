// =============================================================================
// NEON: NIGHT RUN - RAGE-inspired real-time game simulation
// =============================================================================
// Platform-independent fixed-timestep gameplay core: open city, arcade vehicle
// dynamics, traffic, A* police pursuit, pedestrians, mission checkpoints,
// pickups, wanted level, scoring and HUD telemetry. Testable headlessly.
// =============================================================================
#pragma once

#include "ai/navigation.h"
#include "core/math/vec.h"

#include <string>
#include <vector>

namespace neon {
namespace game {

constexpr f32 CELL_SIZE = 44.0f;
constexpr f32 ROAD_HALF = 5.2f;
constexpr f32 WORLD_LIMIT = 168.0f;

struct InputState {
    bool forward = false;
    bool backward = false;
    bool left = false;
    bool right = false;
    bool handbrake_or_jump = false;
    bool boost_or_sprint = false;
    bool interact = false;        // F: enter / exit vehicle
    bool respawn = false;         // R
    bool pause = false;           // Escape
    f32 mouse_dx = 0.0f;
    f32 mouse_dy = 0.0f;
    f32 wheel = 0.0f;
};

struct Building {
    math::Vec3 center{0, 0, 0}; // center.x/z, center.y = base (0)
    math::Vec3 half{10, 10, 10};
    math::Vec3 tint{0.3f, 0.34f, 0.42f};
    u32 style = 0;
    u32 seed = 0;
};

enum class VehicleRole { Player, Traffic, Police };

struct Vehicle {
    math::Vec3 position{0, 0, 0};
    math::Vec3 velocity{0, 0, 0}; // horizontal (x,z)
    f32 yaw = 0.0f;               // radians; forward = (sin(yaw), 0, cos(yaw))
    f32 steer = 0.0f;
    f32 throttle = 0.0f;
    f32 health = 100.0f;
    f32 nitro = 100.0f;
    f32 wheel_spin = 0.0f;
    f32 body_roll = 0.0f;
    f32 body_pitch = 0.0f;
    f32 siren_phase = 0.0f;
    f32 drift = 0.0f;
    bool active = true;
    VehicleRole role = VehicleRole::Traffic;
    int model_kind = 1; // 0 = Interceptor, 1 = MilkTruck, 2 = ToyCar
    math::Vec3 paint{0.8f, 0.82f, 0.86f};
    math::Vec3 ai_target{0, 0, 0};
    std::vector<math::Vec3> ai_path;
    f32 ai_repath_timer = 0.0f;
    f32 hit_cooldown = 0.0f;
};

struct Runner {
    math::Vec3 position{0, 0, 0};
    math::Vec3 velocity{0, 0, 0};
    f32 yaw = 0.0f;
    bool on_ground = true;
    bool active = false;
    f32 health = 100.0f;
};

struct Checkpoint {
    math::Vec3 position{0, 0, 0};
    f32 radius = 5.5f;
    bool reached = false;
};

struct Pickup {
    math::Vec3 position{0, 0, 0};
    int type = 0; // 0 = repair, 1 = nitro
    bool taken = false;
    f32 respawn_timer = 0.0f;
};

enum class GamePhase { Playing, Paused, Won, Lost };

// Open-world streaming for the Night Run city. The generated blocks are
// grouped into square XZ chunks; only chunks near the player are "resident"
// (their buildings are handed to the renderer), the rest stay unloaded
// behind them. The full building list and the A* navigation grid always
// cover the whole city (cheap POD data), so police routing and collisions
// never change - only the rendered/GPU-resident set streams, which is what
// keeps an 8 GB laptop smooth. Same rules as the engine WorldStreamer:
// hysteresis (load at load_radius, unload beyond the larger unload_radius)
// plus a per-update activation budget, nearest chunk first.
struct CityStreamConfig {
    f32 chunk_size = 44.0f;      // one city block per chunk (matches CELL_SIZE)
    f32 load_radius = 88.0f;     // chunk centre within this distance loads
    f32 unload_radius = 132.0f;  // chunk centre beyond this unloads (> load)
    u32 max_loads_per_update = 2; // activation budget per simulation step
    CityStreamConfig clamped() const {
        CityStreamConfig c = *this;
        if (!(c.chunk_size > 0.0f)) c.chunk_size = 44.0f;
        if (c.load_radius < 0.0f) c.load_radius = 0.0f;
        if (!(c.unload_radius > c.load_radius)) c.unload_radius = c.load_radius * 1.5f + 1.0f;
        if (c.max_loads_per_update == 0) c.max_loads_per_update = 1;
        return c;
    }
};

struct CityStreamStats {
    usize total_chunks = 0;
    usize resident_chunks = 0;
    usize pending_chunks = 0;
    usize resident_buildings = 0;
    usize total_buildings = 0;
    u64 loads_total = 0;
    u64 unloads_total = 0;
    u64 revision = 0; // bumped whenever residency changes (renderer rebuilds then)
};

struct HudSnapshot {
    GamePhase phase = GamePhase::Playing;
    f32 speed_kmh = 0.0f;
    f32 health = 100.0f;
    f32 nitro = 100.0f;
    f32 time_remaining = 180.0f;
    i32 score = 0;
    i32 wanted_level = 0;
    i32 checkpoint_index = 0;
    i32 checkpoint_total = 0;
    f32 checkpoint_distance = 0.0f;
    f32 checkpoint_bearing = 0.0f; // radians relative to camera yaw
    bool in_vehicle = true;
    std::string message;
    f32 message_timer = 0.0f;
    i32 active_police = 0;
    i32 frames = 0;
};

class Game {
public:
    Game();

    void reset();
    void step(f32 dt, const InputState& input);

    const std::vector<Building>& buildings() const { return buildings_; }
    // Buildings in resident chunks only - what the renderer should draw.
    const std::vector<Building>& active_buildings() const { return active_buildings_; }
    const CityStreamConfig& stream_config() const { return stream_config_; }
    const CityStreamStats& stream_stats() const { return stream_stats_; }
    void set_stream_config(const CityStreamConfig& config);
    const std::vector<Vehicle>& vehicles() const { return vehicles_; }
    const std::vector<Checkpoint>& checkpoints() const { return checkpoints_; }
    const std::vector<Pickup>& pickups() const { return pickups_; }
    const Runner& runner() const { return runner_; }
    const ai::NavigationGrid& nav_grid() const { return nav_grid_; }
    HudSnapshot hud() const;
    // Places player + traffic + police near the central GLB monument plaza (demo/verification).
    void setup_showcase_scene();

    // Camera state (world-space).
    math::Vec3 camera_position{0, 5, -12};
    math::Vec3 camera_target{0, 1, 0};
    f32 camera_yaw = 0.0f;
    f32 camera_pitch = 0.28f;
    f32 camera_distance = 10.5f;

    // Aggregate telemetry for self-test / verification.
    struct Stats {
        u64 frames = 0;
        u32 checkpoints_reached = 0;
        u32 collisions = 0;
        u32 police_spawns = 0;
        u32 pickups_collected = 0;
        f32 distance_driven = 0.0f;
        f32 max_speed_kmh = 0.0f;
    };
    const Stats& stats() const { return stats_; }

private:
    std::vector<Building> buildings_;
    // Chunked view of buildings_ for streaming: buildings grouped by the
    // chunk containing their centre, plus the resident subset.
    struct CityChunk {
        i32 x = 0, z = 0;
        std::vector<const Building*> members;
        bool resident = false;
    };
    std::vector<CityChunk> city_chunks_;
    std::vector<Building> active_buildings_;
    CityStreamConfig stream_config_;
    CityStreamStats stream_stats_;
    bool stream_dirty_ = true;
    std::vector<Vehicle> vehicles_;
    std::vector<Checkpoint> checkpoints_;
    std::vector<Pickup> pickups_;
    Runner runner_;
    ai::NavigationGrid nav_grid_;
    ai::NavigationGridNavigator navigator_;

    GamePhase phase_ = GamePhase::Playing;
    f32 time_remaining_ = 180.0f;
    f32 elapsed_ = 0.0f;
    i32 score_ = 0;
    i32 wanted_level_ = 0;
    f32 wanted_decay_timer_ = 0.0f;
    i32 checkpoint_index_ = 0;
    std::string message_;
    f32 message_timer_ = 0.0f;
    bool prev_interact_ = false;
    bool prev_respawn_ = false;
    bool prev_pause_ = false;
    Stats stats_;

    void build_city();
    void build_navigation();
    void build_streaming_chunks();
    void update_streaming();
    void rebuild_active_buildings();
    math::Vec3 player_focus() const;
    void spawn_traffic();
    void spawn_police();
    void update_player_vehicle(f32 dt, const InputState& input);
    void update_runner(f32 dt, const InputState& input);
    void update_ai(f32 dt);
    void update_collisions(f32 dt);
    void update_objectives(f32 dt);
    void update_camera(f32 dt, const InputState& input);
    void resolve_building_collision(math::Vec3& pos, math::Vec3& vel, f32 radius,
                                    f32& health, bool apply_damage);
    void set_message(const std::string& text, f32 seconds = 2.5f);
    void add_wanted(i32 delta);
};

} // namespace game
} // namespace neon
