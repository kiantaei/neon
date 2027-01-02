// =============================================================================
// NEON Engine - Traffic & City Life (neon.traffic.v1)
// =============================================================================
// Cars that stop at traffic lights, pedestrians crossing streets, and crowds
// that walk, wait, and flee from danger. You control traffic density,
// schedules, and rush hour. Everything is data and everything is cheap:
// agents think on throttled timers, far agents (outside the active streaming
// chunks) sleep, and the per-city agent budgets keep 8 GB laptops smooth in a
// huge streamed city.
//
// Agents write the same flags HashMap<String,String> as dialogue/quests
// (city_traffic_density, city_rush_hour, city_light_<id>, city_ped_<id>_state,
// ...), so TriggerGraph reacts to city life for free.
//
// Mirrors crates/neon-core/src/traffic.rs (the IDE preview runs the exact
// same rules this header implements in the exported native game).
// =============================================================================
#pragma once
#include "core/types.h"
#include "core/math/vec.h"
#include "serialization/json.h"
#include <string>
#include <unordered_map>
#include <vector>

namespace neon {
namespace ai {

using FlagMap = std::unordered_map<std::string, std::string>;

// One traffic light. Cycle = green + amber + red; phase_offset desyncs
// intersections (two opposing lights: give one an offset of green+amber).
struct TrafficLight {
    std::string id;
    std::string name;
    math::Vec3 pos{};
    f32 green_secs = 12.0f;
    f32 amber_secs = 3.0f;
    f32 red_secs = 12.0f;
    f32 phase_offset = 0.0f;
    std::string group;             // approach group ("ns", "ew", ...)
    math::Vec2 facing{0.0f, 1.0f}; // world XZ direction this light controls
    std::string horn_sound;
    std::string click_sound;

    f32 cycle_secs() const;
    const char* state_at(f32 t) const; // "green" | "amber" | "red"
    bool is_green_at(f32 t) const { return std::string(state_at(t)) == "green"; }
    json::Value to_json() const;
    static TrafficLight from_json(const json::Value& value);
};

// A driveable lane (polyline). The light guards the END of the lane; loop
// lanes wrap back to the start (ring road / roundabout).
struct Lane {
    std::string id;
    std::vector<math::Vec3> points;
    f32 speed_limit = 10.0f;
    std::string light_id;
    bool loop_lane = false;
    std::string crosswalk_id;

    f32 length() const;
    math::Vec3 point_at(f32 s) const;
    json::Value to_json() const;
    static Lane from_json(const json::Value& value);
};

// A pedestrian crossing polyline (curb -> road -> curb).
struct Crosswalk {
    std::string id;
    std::vector<math::Vec3> points;
    std::string light_id; // pedestrians cross only on green man (empty = always)
    f32 wait_secs = 2.0f; // seconds waiting at the curb before crossing

    json::Value to_json() const;
    static Crosswalk from_json(const json::Value& value);
};

// A rush-hour schedule window (may wrap past midnight).
struct RushWindow {
    f32 start_hour = 8.0f;
    f32 end_hour = 10.0f;
    f32 multiplier = 1.5f;
    std::string label;
    bool contains(f32 hour) const;
    json::Value to_json() const;
    static RushWindow from_json(const json::Value& value);
};

struct TrafficConfig {
    std::string id = "city_traffic";
    std::vector<TrafficLight> lights;
    std::vector<Lane> lanes;
    std::vector<Crosswalk> crosswalks;
    f32 density = 0.6f;             // base fraction of cars/peds active 0..1
    usize max_cars = 24;            // hard budgets for weak PCs
    usize max_pedestrians = 40;
    usize max_crowd = 60;
    f32 think_interval = 0.25f;     // seconds between decisions (higher = cheaper)
    f32 chunk_size = 64.0f;         // streaming chunk metres (match world manifest)
    f32 active_radius = 96.0f;      // full sim inside this radius of the player
    f32 sleep_radius = 160.0f;      // beyond this agents sleep (zero cost)
    f32 car_gap = 4.0f;             // car following gap metres
    f32 brake_distance = 12.0f;     // reaction distance to a red light
    f32 ped_speed = 1.4f;           // pedestrian walk speed m/s
    f32 flee_speed_mult = 2.2f;     // crowd flee speed multiplier
    f32 danger_radius = 18.0f;      // threat radius that scatters crowds
    f32 flee_memory_secs = 6.0f;    // seconds of fleeing after the threat passes
    f32 horn_interval = 8.0f;       // seconds between honks while stuck (0 = silent)
    std::vector<RushWindow> rush_windows;
    f32 day_length_hours = 24.0f;   // game-hours per real second (24 = real time)
    f32 start_hour = 8.0f;
    f32 weather_slowdown = 0.7f;    // "rain"/"snow" car speed factor
    std::string horn_sound;
    std::string siren_sound;
    std::string crowd_sound;
    std::string flag_rush_hour;     // default city_rush_hour
    std::string flag_density;       // default city_traffic_density

    const TrafficLight* light(const std::string& lid) const;
    const Lane* lane(const std::string& lid) const;
    const Crosswalk* crosswalk(const std::string& xid) const;
    json::Value to_json() const;
    static TrafficConfig from_json(const json::Value& value);
};

enum class CarState { Driving, WaitingLight, Queued, Parked, Sleeping };
enum class PedState { Walking, WaitingCurb, Crossing, Fleeing, Sleeping };
enum class CityEventKind { Horn, Arrived, WaitCurb, CrossStart, CrossDone, FleeStart, FleeEnd };

struct CityEvent {
    CityEventKind kind = CityEventKind::Horn;
    std::string detail; // agent id (or sound path for horns)
};

struct CityInputs {
    math::Vec3 player{};       // streaming/LOD anchor
    math::Vec3 danger{};       // explosion/fight/siren that scatters crowds
    bool has_danger = false;
    std::string weather;       // "rain"/"snow" slow cars
    f32 dt = 0.0f;
    f32 clock = 0.0f;          // cycle clock seconds (light phase time)
    f32 hour = 8.0f;           // game hour 0..24
};

struct CarAgent {
    std::string id;
    std::string lane_id;
    f32 s = 0.0f; // arc-length along the lane
    f32 speed = 0.0f;
    CarState state = CarState::Driving;
    math::Vec3 pos{};
    f32 horn_timer = 0.0f;
    f32 think_timer = 0.0f;
    u8 lod = 0; // 0 full, 1 cheap, 2 sleeping (outside streamed chunks)
};

struct PedAgent {
    std::string id;
    std::string crosswalk_id; // empty = crowd member
    f32 s = 0.0f;             // arc-length along the crosswalk
    PedState state = PedState::Walking;
    math::Vec3 pos{};
    f32 wait_timer = 0.0f;
    f32 flee_timer = 0.0f;
    f32 think_timer = 0.0f;
    u8 lod = 0;
    math::Vec3 anchor{};        // crowd wander centre
    math::Vec3 wander_target{}; // current crowd wander target
    f32 jitter = 0.0f;          // deterministic per-agent 0..1 (no RNG hot path)
};

// Advance one car. car_ahead_gap = arc-distance to the car ahead in the same
// lane (<0 = clear road). Returns the sound to play this tick (may be empty).
std::string tick_car(const TrafficConfig& cfg, CarAgent& car, const Lane& lane,
                     f32 car_ahead_gap, const CityInputs& in,
                     std::vector<CityEvent>& events);
// Advance one pedestrian/crowd member (crosswalk may be null for crowd).
void tick_ped(const TrafficConfig& cfg, PedAgent& ped, const Crosswalk* crosswalk,
              const CityInputs& in, std::vector<CityEvent>& events);

// Schedule model.
f32 rush_multiplier(const TrafficConfig& cfg, f32 hour);
f32 effective_density(const TrafficConfig& cfg, f32 hour);
bool in_rush_hour(const TrafficConfig& cfg, f32 hour);
// Streaming helpers (same math as the world streamer).
void chunk_coord(const math::Vec3& pos, f32 chunk_size, i64& out_x, i64& out_z);
u8 lod_tier(f32 distance, const TrafficConfig& cfg);

// Deterministic city simulation (also what the IDE preview runs via Rust).
class CitySim {
public:
    explicit CitySim(TrafficConfig cfg);
    void spawn_agents(); // deterministic spawn from effective density at hour
    // One step. Returns (events, sounds) for this tick.
    void tick(const CityInputs& in, std::vector<CityEvent>& events, std::vector<std::string>& sounds);
    void write_flags(FlagMap& flags) const;
    json::Value summary_json() const;

    const TrafficConfig& config() const { return cfg_; }
    const std::vector<CarAgent>& cars() const { return cars_; }
    const std::vector<PedAgent>& peds() const { return peds_; }
    f32 clock() const { return clock_; }
    f32 hour() const { return hour_; }
    f32 elapsed() const { return elapsed_; }
    usize active_cars() const;
    usize active_peds() const;
    usize sleeping_agents() const;

private:
    TrafficConfig cfg_;
    std::vector<CarAgent> cars_;
    std::vector<PedAgent> peds_;
    f32 clock_ = 0.0f;
    f32 hour_ = 8.0f;
    f32 elapsed_ = 0.0f;
};

struct TrafficCollection {
    std::string id = "traffic";
    std::vector<TrafficConfig> configs;
    const TrafficConfig* config(const std::string& cid) const;
    std::vector<std::string> validate() const;
    bool has_errors() const;
    json::Value to_json() const;
    bool from_json(const json::Value& value, std::string* error = nullptr);
    bool save(const std::string& path) const;
    bool load(const std::string& path, std::string* error = nullptr);
    static TrafficConfig make_preset(const std::string& name);
    static std::vector<TrafficConfig> presets();
};

const char* car_state_name(CarState s);
const char* ped_state_name(PedState s);
const char* city_event_name(CityEventKind k);

} // namespace ai
} // namespace neon
