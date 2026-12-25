// =============================================================================
// NEON: GRAND CITY - Open-world simulation (platform-independent C++20)
// =============================================================================
// Pure CPU simulation: city map (districts, roads, buildings, props), traffic AI
// with traffic lights & smooth intersection turns, pedestrians & police AI,
// on-foot movement + weapons, arcade car physics (drift, nitro, stunt ramps,
// collisions, damage & explosions), flyable helicopters, speedboats, wanted
// level 1-5 with pursuit & evasion, 5 mission types, pickups, day/night clock
// and third-person camera state. No Win32 or OpenGL dependencies.
// =============================================================================
#pragma once

#include "core/math/mat.h"
#include "core/math/vec.h"
#include "core/types.h"
#include "render/city_models.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace neon {
namespace gcity {

constexpr f32 PI_F = 3.14159265358979323846f;

enum class BStyle : u8 {
    GlassBlue = 0, GlassTeal = 1, GlassBronze = 2, Residential = 3, ArtDeco = 4,
    BrickRed = 5, BrickBrown = 6, Concrete = 7, ShopLow = 8, Landmark = 9, Warehouse = 10
};

struct Building {
    math::Vec3 min{0, 0, 0}, max{0, 0, 0}; // World-space AABB (walls footprint)
    BStyle style = BStyle::GlassBlue;
    math::Vec3 tint{1.0f, 1.0f, 1.0f};
    f32 tile_u = 20.0f, tile_v = 20.0f; // texture tile size in meters
    bool shop_base = true;
    bool neon_trim = false;
    math::Vec3 neon_color{1.0f, 0.2f, 0.8f};
    bool rooftop_props = true;
};

enum class PKind : u8 {
    Palm = 0, ParkTree, Lamp, TrafficLight, Billboard, Ramp, Bench, Hydrant,
    Dumpster, BusStop, Helipad, Container, PierCrate
};

struct Prop {
    PKind kind = PKind::Palm;
    math::Vec3 pos{0, 0, 0};
    f32 yaw = 0.0f;
    f32 scale = 1.0f;
    int variant = 0; // billboard variant or container color
    bool solid = false;      // solid static obstacle
    bool knockable = false;  // can be knocked flying by fast cars
    f32 radius = 0.5f;
    bool knocked = false;
    math::Vec3 knock_off{0, 0, 0};
    math::Vec3 knock_vel{0, 0, 0};
    f32 knock_rot = 0.0f, knock_rot_vel = 0.0f, knock_time = 0.0f;
};

enum class VKind : u8 { Car = 0, Heli = 1, Boat = 2 };

struct Vehicle {
    int id = 0;
    VKind kind = VKind::Car;
    render::VehicleArchetype arch = render::VehicleArchetype::Sports;
    int custom_model = -1; // >=0 -> external/sample GLB model slot (e.g. NeonInterceptor)
    std::string label = "SPORTS CAR";

    math::Vec3 pos{0, 0, 0}, vel{0, 0, 0};
    f32 yaw = 0.0f;          // heading (0 = +Z forward)
    f32 pitch = 0.0f, roll = 0.0f;
    f32 speed = 0.0f;        // signed forward speed (m/s)
    f32 vy = 0.0f;           // vertical velocity (ramps / heli)
    f32 steer = 0.0f;        // current front wheel angle (rad, + = right turn)
    f32 wheel_spin = 0.0f;   // accumulated wheel angle (rad)

    f32 health = 100.0f;
    f32 nitro = 100.0f;
    bool boosting = false, drifting = false, braking = false, lights_on = true;
    bool in_air = false;
    f32 air_time = 0.0f, jump_start_y = 0.0f;
    f32 stunt_banner_timer = 0.0f, last_stunt_bonus = 0.0f;

    bool siren = false;
    bool destroyed = false;
    f32 wreck_timer = 0.0f;
    f32 horn_timer = 0.0f;

    enum class Ai : u8 { Parked = 0, Traffic = 1, Police = 2 } ai = Ai::Parked;
    f32 max_speed = 32.0f;
    f32 accel = 15.0f;

    // Traffic lane graph state.
    int road_axis = 0;       // 0: along Z on avenue x=road_coord; 1: along X on street z=road_coord
    f32 road_coord = 0.0f;
    int dir = 1;
    f32 lane_off = 3.8f;
    bool turning = false;
    f32 turn_t = 0.0f, turn_dur = 1.0f;
    math::Vec3 turn_p0{0, 0, 0}, turn_p1{0, 0, 0}, turn_p2{0, 0, 0};
    f32 next_node_coord = 0.0f;

    // Police & helicopter state.
    f32 fire_cd = 0.0f;
    f32 rotor = 0.0f, tail_rotor = 0.0f;
    bool searchlight_on = false;
    math::Vec3 search_target{0, 0, 0};

    bool occupied = true;    // NPC driver present (carjacking target)
    math::Vec3 paint{0.85f, 0.12f, 0.15f};
    math::Vec3 dims{4.6f, 1.3f, 2.0f}; // length, height, width
};

struct Ped {
    math::Vec3 pos{0, 0, 0}, vel{0, 0, 0};
    f32 yaw = 0.0f;
    f32 speed = 0.0f;
    f32 anim = 0.0f;
    f32 hp = 100.0f;
    bool police = false;
    bool dead = false;
    f32 dead_time = 0.0f;
    bool fleeing = false;
    f32 flee_timer = 0.0f;
    f32 shoot_cd = 0.0f;
    int block_idx = 0;
    f32 path_s = 0.0f;       // perimeter distance along block sidewalk
    int path_dir = 1;
    bool aim_pose = false;   // arms raised aiming weapon
    math::Vec3 target{0, 0, 0}; // threat position when fleeing / investigate point
    math::Vec3 shirt{0.2f, 0.5f, 0.9f}, pants{0.12f, 0.14f, 0.2f};
    math::Vec3 skin{0.8f, 0.6f, 0.46f}, hair{0.12f, 0.08f, 0.06f};
};

enum class Weapon : u8 { Fist = 0, Pistol = 1, SMG = 2, Rocket = 3 };
enum class MissionType : u8 { None = 0, CarTheft = 1, StreetRace = 2, TaxiFare = 3, StuntRun = 4, Heist = 5 };
enum class PickupKind : u8 { Health = 0, Armor = 1, Cash = 2, Nitro = 3, Bribe = 4 };

struct Projectile {
    math::Vec3 pos{0, 0, 0}, vel{0, 0, 0};
    f32 life = 1.0f;
    f32 damage = 25.0f;
    bool rocket = false;
    bool from_player = true;
    int ignore_vehicle = -1;
};

struct Pickup {
    math::Vec3 pos{0, 0, 0};
    PickupKind kind = PickupKind::Cash;
    f32 respawn_timer = 0.0f;
    bool active = true;
};

struct SkidMark {
    math::Vec3 pos{0, 0, 0};
    f32 yaw = 0.0f, len = 1.0f, alpha = 0.65f;
};

enum class FxKind : u8 {
    Spark, Smoke, Fire, Explosion, Shockwave, Muzzle, WaterSplash, NitroFlame, Blood, RainSplash, WaterJet
};

struct FxEvent {
    FxKind kind = FxKind::Spark;
    math::Vec3 pos{0, 0, 0}, vel{0, 0, 0};
    f32 scale = 1.0f;
    math::Vec3 color{1.0f, 1.0f, 1.0f};
    int count = 1;
};

// Audio triggers consumed by the procedural audio mixer.
enum class SoundKind : u8 {
    Gunshot, RocketFire, Explosion, Crash, Pickup, MissionPass, MissionFail,
    SirenBlip, Horn, CarDoor, Ricochet, JumpLand, Checkpoint
};

struct SoundEvent {
    SoundKind kind = SoundKind::Crash;
    math::Vec3 pos{0, 0, 0};
    f32 strength = 1.0f;
};

struct InputState {
    f32 move_x = 0.0f;     // -1 left .. +1 right (steer / strafe / turn)
    f32 move_y = 0.0f;     // -1 reverse/back .. +1 forward
    bool sprint = false;   // Shift (nitro / sprint / heli boost)
    bool handbrake = false; // Space in car
    bool jump = false;     // Space on foot / heli ascend
    bool descend = false;  // Ctrl / X in heli
    bool enter_exit = false; // F pressed this step (edge-triggered by caller or sim)
    bool shoot = false;
    bool cam_left = false, cam_right = false, cam_up = false, cam_down = false;
    f32 look_dx = 0.0f, look_dy = 0.0f; // mouse look delta (pixels -> rad scaled)
    bool look_held = false; // RMB or pointer lock active -> camera-relative aim
};

struct Mission {
    bool active = false;
    MissionType type = MissionType::None;
    f32 timer = 0.0f;
    f32 elapsed = 0.0f;
    int stage = 0;
    int checkpoint = 0;
    std::vector<math::Vec3> checkpoints;
    math::Vec3 target_pos{0, 0, 0};
    int target_vehicle = -1; // specific car to steal / deliver
    f32 reward = 0.0f;
    f32 stunt_air_accum = 0.0f;
    f32 stunt_best_air = 0.0f;
    std::string title, objective;
    std::string banner;
    f32 banner_timer = 0.0f;
    bool banner_good = true;
    int completed_count = 0;
    int failed_count = 0;
};

struct CameraState {
    f32 yaw = 0.0f;          // orbit yaw (0 = camera looks toward +Z)
    f32 pitch = 0.26f;       // downward look angle rad (positive = look down)
    f32 dist = 8.5f;
    int mode = 0;            // 0 chase, 1 far chase, 2 bumper/hood, 3 classic top, 4 cinematic
    math::Vec3 pos{0, 6, -10}, target{0, 1.5f, 0};
    f32 shake = 0.0f;
    bool initialized = false;
    f32 fov_deg = 58.0f;
    bool fixed = false; // photo / capture override: hold fixed_pos -> fixed_target
    math::Vec3 fixed_pos{0, 5, -10}, fixed_target{0, 1, 0};
};

struct DistrictInfo {
    std::string name;
};

class Sim {
public:
    // City geometry constants (shared with renderer & HUD minimap).
    static constexpr f32 GRID_START = -320.0f;
    static constexpr f32 GRID_STEP = 120.0f;
    static constexpr int GRID_LINES = 6; // avenues/streets at -320,-200,-80,40,160,280
    static constexpr f32 ROAD_HALF = 11.0f;
    static constexpr f32 BLOCK_HALF = 49.0f;   // parcel half-size (22m road between 98m parcels)
    static constexpr f32 SIDEWALK_INNER = 45.0f;
    static constexpr f32 SIDEWALK_Y = 0.14f;
    static constexpr f32 WATER_LEVEL = -0.55f;
    static constexpr f32 BEACH_START_X = 354.0f;
    static constexpr f32 SHORE_X = 387.5f;
    static constexpr f32 COAST_ROAD_X = 340.0f;

    void init(u32 seed = 2026);
    void reset_player(math::Vec3 pos, bool in_car = false);

    // Main simulation tick (fixed dt recommended, e.g. 1/60).
    void step(f32 dt, const InputState& in);

    // Queries & helpers used by view, tests, and selftest.
    math::Vec3 forward_of(f32 yaw) const { return math::Vec3(std::sin(yaw), 0.0f, std::cos(yaw)); }
    math::Vec3 right_of(f32 yaw) const { return math::Vec3(-std::cos(yaw), 0.0f, std::sin(yaw)); }
    static f32 wrap_angle(f32 a);
    static f32 lerp_angle(f32 a, f32 b, f32 t);

    f32 ground_height(f32 x, f32 z) const;         // terrain + building ramps (not roofs)
    f32 surface_height(f32 x, f32 z) const;        // walkable/drivable height including sidewalk
    bool point_in_building(const math::Vec3& p, f32 margin = 0.0f) const;
    bool resolve_circle_buildings(math::Vec3& pos, f32 radius) const;
    math::Vec3 resolve_camera_boom(const math::Vec3& from, const math::Vec3& to) const;
    std::string district_at(const math::Vec3& p) const;
    math::Vec3 current_mission_target() const;     // returns zero vector if no active target

    Vehicle* find_vehicle(int id);
    const Vehicle* find_vehicle(int id) const;
    int vehicle_near(const math::Vec3& p, f32 radius) const;
    Vehicle* spawn_vehicle(render::VehicleArchetype arch, math::Vec3 pos, f32 yaw,
                           math::Vec3 paint, Vehicle::Ai ai = Vehicle::Ai::Parked);
    Vehicle* spawn_helicopter(math::Vec3 pos, f32 yaw, bool police, bool parked);
    Vehicle* spawn_speedboat(math::Vec3 pos, f32 yaw);

    // Player actions (also usable from tests / selftest).
    bool try_enter_or_exit_vehicle();
    void start_mission(MissionType type);
    void start_next_mission();
    void fail_mission(const std::string& reason);
    void clear_wanted();
    void add_crime(f32 points, math::Vec3 at);
    void spawn_wreck_explosion(Vehicle& v);
    void apply_damage_to_vehicle(Vehicle& v, f32 amount, bool from_player);
    void apply_damage_to_player(f32 amount);

    // Traffic light phase: 2 = green, 1 = yellow, 0 = red. axis 0 = Z (avenues), 1 = X (streets).
    int light_state(int axis) const;
    int wanted_stars() const;
    f32 traffic_clock = 0.0f;

    // Scenario preset for deterministic high-quality GPU screenshots & tests.
    void setup_scenario(const std::string& name);
    void clear_events() { fx.clear(); sounds.clear(); }
    static math::Vec3 mission_marker_pos(int idx); // idx 0..4
    static const char* mission_type_name(MissionType t);

    // ---- World state ----
    std::vector<Building> buildings;
    std::vector<Prop> props;
    std::vector<Vehicle> vehicles;
    std::vector<Ped> peds;
    std::vector<Projectile> projectiles;
    std::vector<Pickup> pickups;
    std::vector<SkidMark> skids;
    usize skid_head = 0;

    // Transient per-step outputs consumed by view & audio.
    std::vector<FxEvent> fx;
    std::vector<SoundEvent> sounds;

    // Player state.
    Ped player_body;             // body used on foot (and position anchor always)
    int in_vehicle_id = -1;      // >=0 -> driving a vehicle
    f32 health = 100.0f, armor = 50.0f;
    f32 cash = 2500.0f;
    Weapon weapon = Weapon::Pistol;
    f32 fire_cd = 0.0f, melee_cd = 0.0f;
    bool parachuting = false;
    bool wasted = false, busted = false;
    f32 wasted_timer = 0.0f, busted_timer = 0.0f;
    f32 arrest_progress = 0.0f;

    // Wanted level (stars 0..5).
    f32 heat = 0.0f;             // wanted points
    f32 evade_timer = 0.0f;      // seconds out of police sight
    bool police_sees_player = false;
    f32 police_busted_cd = 0.0f;

    // Camera & environment.
    CameraState cam;
    f32 time_of_day = 18.35f;    // hours [0, 24)
    bool time_flow = true;
    f32 wetness = 0.32f, rain = 0.0f; // rain 0..1 (wet weather active)
    bool radio_on = true;
    bool paused = false;
    f32 bullet_time = 0.0f;      // remaining slow-mo seconds
    f32 sim_time = 0.0f;
    f32 banner_hint_timer = 12.0f;
    Mission mission;

    // Statistics for HUD & selftest.
    u32 cars_passed_checks = 0;
    u32 ramps_hit = 0;
    f32 max_altitude_reached = 0.0f;
    f32 last_ramp_air = 0.0f;
    u32 shots_fired = 0, explosions_count = 0, carjacks_count = 0;

private:
    u32 rng_state_ = 12345u;
    int next_vehicle_id_ = 1;
    std::unordered_map<int, f32> police_stuck_;
    f32 police_spawn_cd_ = 0.0f;
    f32 mission_cd_ = 0.0f;
    f32 foot_cop_spawn_cd_ = 0.0f;
    int explosion_depth_ = 0;
    bool in_mission_marker_ = false;
    int next_mission_cycle_ = 0;

    f32 rand01();
    int rand_int(int lo, int hi);
    f32 rand_range(f32 a, f32 b);
    math::Vec3 random_car_color();

    void build_city();
    void populate_props_and_pickups();
    void populate_traffic_and_peds();
    void spawn_initial_parked_cars();

    void step_player(f32 dt, const InputState& in);
    void step_car_physics(Vehicle& v, f32 dt, const InputState& in, bool player_controlled);
    void step_heli_physics(Vehicle& v, f32 dt, const InputState& in, bool player_controlled);
    void step_boat_physics(Vehicle& v, f32 dt, const InputState& in, bool player_controlled);
    void step_traffic(f32 dt);
    void step_police(f32 dt);
    void step_peds(f32 dt);
    void step_weapons(f32 dt, const InputState& in);
    void step_projectiles(f32 dt);
    void step_missions(f32 dt);
    void step_pickups(f32 dt);
    void step_camera(f32 dt, const InputState& in);
    void step_props(f32 dt);

    // Helpers.
    bool car_on_ramp_surface(const Vehicle& v, f32& out_y) const;
    void emit_skid(math::Vec3 pos, f32 yaw, f32 len);
    void fire_bullet(math::Vec3 origin, math::Vec3 dir, bool from_player, bool rocket, f32 damage);
    void explode_at(math::Vec3 pos, f32 radius, f32 damage, bool from_player);
    void knock_ped(Ped& p, math::Vec3 impulse, bool from_player);
    void plan_traffic_turn(Vehicle& v);
    void maintain_population();
    void update_wanted(f32 dt);
    bool has_clear_line(const math::Vec3& a, const math::Vec3& b) const;
};

} // namespace gcity
} // namespace neon
