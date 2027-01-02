#include "ai/traffic.h"
#include "core/platform/fs.h"
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace neon {
namespace ai {
namespace {
f32 clampf(f32 v, f32 lo, f32 hi) { return v < lo ? lo : (v > hi ? hi : v); }
f32 clamp01(f32 v) { return clampf(v, 0.0f, 1.0f); }
f32 dist_xz(const math::Vec3& a, const math::Vec3& b) {
    const f32 dx = a.x - b.x;
    const f32 dz = a.z - b.z;
    return std::sqrt(dx * dx + dz * dz);
}
f32 polyline_length(const std::vector<math::Vec3>& points) {
    f32 total = 0.0f;
    for (usize i = 1; i < points.size(); ++i) total += dist_xz(points[i - 1], points[i]);
    return total;
}
math::Vec3 polyline_point(const std::vector<math::Vec3>& points, f32 s) {
    if (points.empty()) return math::Vec3{};
    if (points.size() == 1) return points.front();
    const f32 total = polyline_length(points);
    s = clampf(s, 0.0f, total);
    f32 acc = 0.0f;
    for (usize i = 1; i < points.size(); ++i) {
        const f32 seg = dist_xz(points[i - 1], points[i]);
        if (seg <= 1e-9f) continue;
        if (s <= acc + seg) {
            const f32 k = (s - acc) / seg;
            return points[i - 1] + (points[i] - points[i - 1]) * k;
        }
        acc += seg;
    }
    return points.back();
}
void move_toward(math::Vec3& pos, const math::Vec3& target, f32 max_step) {
    const math::Vec3 d = target - pos;
    const f32 len = d.length();
    if (len <= 1e-6f || max_step <= 0.0f) return;
    const f32 step = max_step < len ? max_step : len;
    pos += d * (step / len);
}
f32 wrap24(f32 h) {
    f32 r = std::fmod(h, 24.0f);
    if (r < 0.0f) r += 24.0f;
    return r;
}
json::Value arr3(const math::Vec3& v) {
    json::Value a(json::Type::Array);
    a.push_back(json::Value(static_cast<double>(v.x)));
    a.push_back(json::Value(static_cast<double>(v.y)));
    a.push_back(json::Value(static_cast<double>(v.z)));
    return a;
}
json::Value points_json(const std::vector<math::Vec3>& points) {
    json::Value a(json::Type::Array);
    for (const auto& p : points) a.push_back(arr3(p));
    return a;
}
bool vec3_at(const json::Value& v, math::Vec3& out) {
    if (!v.is_array() || v.size() < 3) return false;
    out = math::Vec3(static_cast<f32>(v[0].as_number()), static_cast<f32>(v[1].as_number()),
                     static_cast<f32>(v[2].as_number()));
    return true;
}
std::vector<math::Vec3> points_from(const json::Value& v) {
    std::vector<math::Vec3> out;
    if (!v.is_array()) return out;
    for (usize i = 0; i < v.size(); ++i) {
        math::Vec3 p{};
        if (vec3_at(v[i], p)) out.push_back(p);
    }
    return out;
}
f32 fnum(const json::Value& v, f32 def) { return static_cast<f32>(v.as_number(static_cast<double>(def))); }
} // namespace

const char* car_state_name(CarState s) {
    switch (s) {
        case CarState::Driving: return "driving";
        case CarState::WaitingLight: return "waiting_light";
        case CarState::Queued: return "queued";
        case CarState::Parked: return "parked";
        case CarState::Sleeping: return "sleeping";
    }
    return "driving";
}
const char* ped_state_name(PedState s) {
    switch (s) {
        case PedState::Walking: return "walking";
        case PedState::WaitingCurb: return "waiting_curb";
        case PedState::Crossing: return "crossing";
        case PedState::Fleeing: return "fleeing";
        case PedState::Sleeping: return "sleeping";
    }
    return "walking";
}
const char* city_event_name(CityEventKind k) {
    switch (k) {
        case CityEventKind::Horn: return "horn";
        case CityEventKind::Arrived: return "arrived";
        case CityEventKind::WaitCurb: return "wait_curb";
        case CityEventKind::CrossStart: return "cross_start";
        case CityEventKind::CrossDone: return "cross_done";
        case CityEventKind::FleeStart: return "flee_start";
        case CityEventKind::FleeEnd: return "flee_end";
    }
    return "horn";
}

// ----------------------------------------------------------------- TrafficLight
f32 TrafficLight::cycle_secs() const {
    return std::max(green_secs + amber_secs + red_secs, 0.1f);
}
const char* TrafficLight::state_at(f32 t) const {
    const f32 cycle = cycle_secs();
    f32 local = std::fmod(t + phase_offset, cycle);
    if (local < 0.0f) local += cycle;
    if (local < green_secs) return "green";
    if (local < green_secs + amber_secs) return "amber";
    return "red";
}
json::Value TrafficLight::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["name"] = json::Value(name);
    o["pos"] = arr3(pos);
    o["green_secs"] = json::Value(static_cast<double>(green_secs));
    o["amber_secs"] = json::Value(static_cast<double>(amber_secs));
    o["red_secs"] = json::Value(static_cast<double>(red_secs));
    o["phase_offset"] = json::Value(static_cast<double>(phase_offset));
    o["group"] = json::Value(group);
    json::Value f(json::Type::Array);
    f.push_back(json::Value(static_cast<double>(facing.x)));
    f.push_back(json::Value(static_cast<double>(facing.y)));
    o["facing"] = std::move(f);
    o["horn_sound"] = json::Value(horn_sound);
    o["click_sound"] = json::Value(click_sound);
    return o;
}
TrafficLight TrafficLight::from_json(const json::Value& v) {
    TrafficLight l;
    if (!v.is_object()) return l;
    l.id = v["id"].as_string();
    l.name = v["name"].as_string();
    vec3_at(v["pos"], l.pos);
    l.green_secs = std::max(fnum(v["green_secs"], 12.0f), 0.5f);
    l.amber_secs = std::max(fnum(v["amber_secs"], 3.0f), 0.0f);
    l.red_secs = std::max(fnum(v["red_secs"], l.green_secs), 0.0f);
    l.phase_offset = fnum(v["phase_offset"], 0.0f);
    l.group = v["group"].as_string();
    const auto& f = v["facing"];
    if (f.is_array() && f.size() >= 2)
        l.facing = math::Vec2(static_cast<f32>(f[0].as_number()), static_cast<f32>(f[1].as_number()));
    l.horn_sound = v["horn_sound"].as_string();
    l.click_sound = v["click_sound"].as_string();
    return l;
}

// ------------------------------------------------------------------------ Lane
f32 Lane::length() const {
    f32 total = polyline_length(points);
    if (loop_lane && points.size() > 2) total += dist_xz(points.back(), points.front());
    return total;
}
math::Vec3 Lane::point_at(f32 s) const {
    if (points.empty()) return math::Vec3{};
    if (points.size() == 1) return points.front();
    const f32 total = length();
    if (total <= 1e-6f) return points.front();
    if (loop_lane) {
        s = std::fmod(s, total);
        if (s < 0.0f) s += total;
        const usize n = points.size();
        f32 acc = 0.0f;
        for (usize i = 0; i < n; ++i) {
            const math::Vec3& a = points[i];
            const math::Vec3& b = points[(i + 1) % n];
            const f32 seg = dist_xz(a, b);
            if (seg <= 1e-9f) continue;
            if (s <= acc + seg) {
                const f32 k = (s - acc) / seg;
                return a + (b - a) * k;
            }
            acc += seg;
        }
        return points.front();
    }
    return polyline_point(points, s);
}
json::Value Lane::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["points"] = points_json(points);
    o["speed_limit"] = json::Value(static_cast<double>(speed_limit));
    o["light_id"] = json::Value(light_id);
    o["loop_lane"] = json::Value(loop_lane);
    o["crosswalk_id"] = json::Value(crosswalk_id);
    return o;
}
Lane Lane::from_json(const json::Value& v) {
    Lane l;
    if (!v.is_object()) return l;
    l.id = v["id"].as_string();
    l.points = points_from(v["points"]);
    l.speed_limit = std::max(fnum(v["speed_limit"], 10.0f), 0.0f);
    l.light_id = v["light_id"].as_string();
    l.loop_lane = v["loop_lane"].as_bool(false);
    l.crosswalk_id = v["crosswalk_id"].as_string();
    return l;
}

// ------------------------------------------------------------------ Crosswalk
json::Value Crosswalk::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["points"] = points_json(points);
    o["light_id"] = json::Value(light_id);
    o["wait_secs"] = json::Value(static_cast<double>(wait_secs));
    return o;
}
Crosswalk Crosswalk::from_json(const json::Value& v) {
    Crosswalk x;
    if (!v.is_object()) return x;
    x.id = v["id"].as_string();
    x.points = points_from(v["points"]);
    x.light_id = v["light_id"].as_string();
    x.wait_secs = std::max(fnum(v["wait_secs"], 2.0f), 0.0f);
    return x;
}

// ----------------------------------------------------------------- RushWindow
bool RushWindow::contains(f32 hour) const {
    const f32 h = wrap24(hour);
    const f32 s = wrap24(start_hour);
    const f32 e = wrap24(end_hour);
    if (s <= e) return h >= s && h < e;
    return h >= s || h < e;
}
json::Value RushWindow::to_json() const {
    json::Value o(json::Type::Object);
    o["start_hour"] = json::Value(static_cast<double>(start_hour));
    o["end_hour"] = json::Value(static_cast<double>(end_hour));
    o["multiplier"] = json::Value(static_cast<double>(multiplier));
    o["label"] = json::Value(label);
    return o;
}
RushWindow RushWindow::from_json(const json::Value& v) {
    RushWindow r;
    if (!v.is_object()) return r;
    r.start_hour = fnum(v["start_hour"], 8.0f);
    r.end_hour = fnum(v["end_hour"], 10.0f);
    r.multiplier = std::max(fnum(v["multiplier"], 1.5f), 0.0f);
    r.label = v["label"].as_string();
    return r;
}

// --------------------------------------------------------------- TrafficConfig
const TrafficLight* TrafficConfig::light(const std::string& lid) const {
    for (const auto& l : lights) if (l.id == lid) return &l;
    return nullptr;
}
const Lane* TrafficConfig::lane(const std::string& lid) const {
    for (const auto& l : lanes) if (l.id == lid) return &l;
    return nullptr;
}
const Crosswalk* TrafficConfig::crosswalk(const std::string& xid) const {
    for (const auto& x : crosswalks) if (x.id == xid) return &x;
    return nullptr;
}
json::Value TrafficConfig::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    json::Value la(json::Type::Array);
    for (const auto& l : lights) la.push_back(l.to_json());
    o["lights"] = std::move(la);
    json::Value na(json::Type::Array);
    for (const auto& l : lanes) na.push_back(l.to_json());
    o["lanes"] = std::move(na);
    json::Value xa(json::Type::Array);
    for (const auto& x : crosswalks) xa.push_back(x.to_json());
    o["crosswalks"] = std::move(xa);
    o["density"] = json::Value(static_cast<double>(density));
    o["max_cars"] = json::Value(static_cast<double>(max_cars));
    o["max_pedestrians"] = json::Value(static_cast<double>(max_pedestrians));
    o["max_crowd"] = json::Value(static_cast<double>(max_crowd));
    o["think_interval"] = json::Value(static_cast<double>(think_interval));
    o["chunk_size"] = json::Value(static_cast<double>(chunk_size));
    o["active_radius"] = json::Value(static_cast<double>(active_radius));
    o["sleep_radius"] = json::Value(static_cast<double>(sleep_radius));
    o["car_gap"] = json::Value(static_cast<double>(car_gap));
    o["brake_distance"] = json::Value(static_cast<double>(brake_distance));
    o["ped_speed"] = json::Value(static_cast<double>(ped_speed));
    o["flee_speed_mult"] = json::Value(static_cast<double>(flee_speed_mult));
    o["danger_radius"] = json::Value(static_cast<double>(danger_radius));
    o["flee_memory_secs"] = json::Value(static_cast<double>(flee_memory_secs));
    o["horn_interval"] = json::Value(static_cast<double>(horn_interval));
    json::Value ra(json::Type::Array);
    for (const auto& r : rush_windows) ra.push_back(r.to_json());
    o["rush_windows"] = std::move(ra);
    o["day_length_hours"] = json::Value(static_cast<double>(day_length_hours));
    o["start_hour"] = json::Value(static_cast<double>(start_hour));
    o["weather_slowdown"] = json::Value(static_cast<double>(weather_slowdown));
    o["horn_sound"] = json::Value(horn_sound);
    o["siren_sound"] = json::Value(siren_sound);
    o["crowd_sound"] = json::Value(crowd_sound);
    o["flag_rush_hour"] = json::Value(flag_rush_hour);
    o["flag_density"] = json::Value(flag_density);
    return o;
}
TrafficConfig TrafficConfig::from_json(const json::Value& v) {
    TrafficConfig c;
    if (!v.is_object()) return c;
    if (!v["id"].as_string().empty()) c.id = v["id"].as_string();
    const auto& la = v["lights"];
    if (la.is_array()) for (usize i = 0; i < la.size(); ++i) c.lights.push_back(TrafficLight::from_json(la[i]));
    const auto& na = v["lanes"];
    if (na.is_array()) for (usize i = 0; i < na.size(); ++i) c.lanes.push_back(Lane::from_json(na[i]));
    const auto& xa = v["crosswalks"];
    if (xa.is_array()) for (usize i = 0; i < xa.size(); ++i) c.crosswalks.push_back(Crosswalk::from_json(xa[i]));
    c.density = clamp01(fnum(v["density"], c.density));
    c.max_cars = static_cast<usize>(std::max(fnum(v["max_cars"], static_cast<f32>(c.max_cars)), 0.0f));
    c.max_pedestrians = static_cast<usize>(std::max(fnum(v["max_pedestrians"], static_cast<f32>(c.max_pedestrians)), 0.0f));
    c.max_crowd = static_cast<usize>(std::max(fnum(v["max_crowd"], static_cast<f32>(c.max_crowd)), 0.0f));
    c.think_interval = std::max(fnum(v["think_interval"], c.think_interval), 0.01f);
    c.chunk_size = std::max(fnum(v["chunk_size"], c.chunk_size), 4.0f);
    c.active_radius = std::max(fnum(v["active_radius"], c.active_radius), 0.0f);
    c.sleep_radius = std::max(fnum(v["sleep_radius"], c.sleep_radius), c.active_radius);
    c.car_gap = std::max(fnum(v["car_gap"], c.car_gap), 0.0f);
    c.brake_distance = std::max(fnum(v["brake_distance"], c.brake_distance), 0.0f);
    c.ped_speed = std::max(fnum(v["ped_speed"], c.ped_speed), 0.0f);
    c.flee_speed_mult = std::max(fnum(v["flee_speed_mult"], c.flee_speed_mult), 0.0f);
    c.danger_radius = std::max(fnum(v["danger_radius"], c.danger_radius), 0.0f);
    c.flee_memory_secs = std::max(fnum(v["flee_memory_secs"], c.flee_memory_secs), 0.0f);
    c.horn_interval = std::max(fnum(v["horn_interval"], c.horn_interval), 0.0f);
    const auto& ra = v["rush_windows"];
    if (ra.is_array()) for (usize i = 0; i < ra.size(); ++i) c.rush_windows.push_back(RushWindow::from_json(ra[i]));
    c.day_length_hours = std::max(fnum(v["day_length_hours"], c.day_length_hours), 0.01f);
    c.start_hour = fnum(v["start_hour"], c.start_hour);
    c.weather_slowdown = clamp01(fnum(v["weather_slowdown"], c.weather_slowdown));
    c.horn_sound = v["horn_sound"].as_string();
    c.siren_sound = v["siren_sound"].as_string();
    c.crowd_sound = v["crowd_sound"].as_string();
    c.flag_rush_hour = v["flag_rush_hour"].as_string();
    c.flag_density = v["flag_density"].as_string();
    return c;
}

// ------------------------------------------------------------------ Schedule
f32 rush_multiplier(const TrafficConfig& cfg, f32 hour) {
    f32 m = 1.0f;
    for (const auto& w : cfg.rush_windows) if (w.contains(hour)) m *= w.multiplier;
    return m;
}
f32 effective_density(const TrafficConfig& cfg, f32 hour) {
    return clamp01(cfg.density * rush_multiplier(cfg, hour));
}
bool in_rush_hour(const TrafficConfig& cfg, f32 hour) {
    for (const auto& w : cfg.rush_windows) if (w.contains(hour)) return true;
    return false;
}
void chunk_coord(const math::Vec3& pos, f32 chunk_size, i64& out_x, i64& out_z) {
    const f32 cs = chunk_size > 0.0f ? chunk_size : 64.0f;
    out_x = static_cast<i64>(std::floor(pos.x / cs));
    out_z = static_cast<i64>(std::floor(pos.z / cs));
}
u8 lod_tier(f32 distance, const TrafficConfig& cfg) {
    if (distance <= cfg.active_radius) return 0;
    if (distance <= cfg.sleep_radius) return 1;
    return 2;
}

// ------------------------------------------------------------------- tick_car
std::string tick_car(const TrafficConfig& cfg, CarAgent& car, const Lane& lane,
                     f32 car_ahead_gap, const CityInputs& in, std::vector<CityEvent>& events) {
    const f32 dt = std::max(in.dt, 0.0f);
    car.think_timer -= dt;
    const bool think = car.think_timer <= 0.0f;
    if (think) {
        car.think_timer = cfg.think_interval * (car.lod >= 2 ? 4.0f : (car.lod == 1 ? 2.0f : 1.0f));
    }
    // Sleeping cars (far outside streamed chunks) cost nothing.
    if (car.lod >= 2) {
        car.state = CarState::Sleeping;
        car.speed = 0.0f;
        return std::string();
    }
    const f32 total = lane.length();
    f32 desired = std::max(lane.speed_limit, 0.0f);
    if (in.weather == "rain" || in.weather == "snow") desired *= cfg.weather_slowdown;

    // Stop line: the light guards the END of the lane.
    const f32 to_light = total - car.s;
    const TrafficLight* light = lane.light_id.empty() ? nullptr : cfg.light(lane.light_id);
    const std::string light_state = light ? light->state_at(in.clock) : "";
    const bool must_stop = (light_state == "red" || light_state == "amber") &&
                           to_light <= cfg.brake_distance && to_light > -2.0f;

    if (car_ahead_gap >= 0.0f && car_ahead_gap < cfg.car_gap + 2.0f) {
        desired = std::min(desired, std::max((car_ahead_gap - cfg.car_gap) * 2.0f, 0.0f));
    }

    std::string sound;
    if (must_stop) {
        desired = 0.0f;
        car.state = car_ahead_gap >= 0.0f ? CarState::Queued : CarState::WaitingLight;
        car.horn_timer -= dt;
        if (cfg.horn_interval > 0.0f && car.horn_timer <= 0.0f && think) {
            car.horn_timer = cfg.horn_interval;
            sound = (light && !light->horn_sound.empty()) ? light->horn_sound : cfg.horn_sound;
            if (!sound.empty()) events.push_back(CityEvent{CityEventKind::Horn, car.id});
        }
    } else {
        car.state = CarState::Driving;
        car.horn_timer = cfg.horn_interval;
    }

    const f32 accel = 6.0f;
    if (car.speed < desired) car.speed = std::min(car.speed + accel * dt, desired);
    else car.speed = std::max(car.speed - accel * 2.0f * dt, desired);
    if (must_stop && to_light <= 0.5f) car.speed = 0.0f;

    car.s += car.speed * dt;
    if (lane.loop_lane) {
        if (total > 0.0f) {
            car.s = std::fmod(car.s, total);
            if (car.s < 0.0f) car.s += total;
        }
    } else if (car.s >= total) {
        car.s = total;
        car.state = CarState::Parked;
        car.speed = 0.0f;
        events.push_back(CityEvent{CityEventKind::Arrived, car.id});
    }
    car.pos = lane.point_at(car.s);
    return sound;
}

// ------------------------------------------------------------------- tick_ped
void tick_ped(const TrafficConfig& cfg, PedAgent& ped, const Crosswalk* crosswalk,
              const CityInputs& in, std::vector<CityEvent>& events) {
    const f32 dt = std::max(in.dt, 0.0f);
    ped.think_timer -= dt;
    const bool think = ped.think_timer <= 0.0f;
    if (think) {
        ped.think_timer = cfg.think_interval * (ped.lod >= 2 ? 4.0f : (ped.lod == 1 ? 2.0f : 1.0f));
    }
    if (ped.lod >= 2) {
        ped.state = PedState::Sleeping;
        return;
    }

    // Danger check: scatter!
    const f32 danger_dist = in.has_danger ? dist_xz(ped.pos, in.danger) : 1e30f;
    if (danger_dist <= cfg.danger_radius) ped.flee_timer = cfg.flee_memory_secs;
    if (ped.flee_timer > 0.0f) {
        ped.flee_timer -= dt;
        if (ped.state != PedState::Fleeing) {
            ped.state = PedState::Fleeing;
            events.push_back(CityEvent{CityEventKind::FleeStart, ped.id});
        }
        const f32 dx = ped.pos.x - in.danger.x;
        const f32 dz = ped.pos.z - in.danger.z;
        const f32 len = std::max(std::sqrt(dx * dx + dz * dz), 1e-4f);
        const f32 sp = cfg.ped_speed * cfg.flee_speed_mult;
        ped.pos.x += dx / len * sp * dt;
        ped.pos.z += dz / len * sp * dt;
        if (ped.flee_timer <= 0.0f) {
            ped.state = PedState::Walking;
            events.push_back(CityEvent{CityEventKind::FleeEnd, ped.id});
        }
        return;
    }

    switch (ped.state) {
        case PedState::Fleeing:
            ped.state = PedState::Walking;
            break;
        case PedState::WaitingCurb: {
            ped.wait_timer -= dt;
            bool green_ok = true;
            if (crosswalk && !crosswalk->light_id.empty()) {
                const TrafficLight* l = cfg.light(crosswalk->light_id);
                green_ok = l ? l->is_green_at(in.clock) : true;
            }
            if (ped.wait_timer <= 0.0f && green_ok) {
                ped.state = PedState::Crossing;
                events.push_back(CityEvent{CityEventKind::CrossStart, ped.id});
            }
            break;
        }
        case PedState::Crossing: {
            if (crosswalk) {
                ped.s += cfg.ped_speed * dt;
                ped.pos = polyline_point(crosswalk->points, ped.s);
                if (ped.s >= polyline_length(crosswalk->points)) {
                    ped.state = PedState::Walking;
                    ped.s = 0.0f; // ping-pong: cross back later
                    events.push_back(CityEvent{CityEventKind::CrossDone, ped.id});
                }
            } else {
                ped.state = PedState::Walking;
            }
            break;
        }
        case PedState::Walking:
        case PedState::Sleeping: {
            if (crosswalk && !crosswalk->points.empty()) {
                const math::Vec3 start = crosswalk->points.front();
                if (dist_xz(ped.pos, start) > 0.6f) {
                    move_toward(ped.pos, start, cfg.ped_speed * dt);
                } else {
                    ped.state = PedState::WaitingCurb;
                    ped.wait_timer = crosswalk->wait_secs;
                    events.push_back(CityEvent{CityEventKind::WaitCurb, ped.id});
                }
            } else {
                // Crowd wander around the anchor (deterministic jitter).
                if (think && dist_xz(ped.pos, ped.wander_target) < 1.0f) {
                    const f32 a = ped.jitter * 6.2831f + static_cast<f32>(ped.id.size()) * 1.7f;
                    const f32 r = 4.0f + ped.jitter * 10.0f;
                    ped.wander_target = math::Vec3(ped.anchor.x + std::cos(a) * r, ped.pos.y,
                                                   ped.anchor.z + std::sin(a) * r);
                }
                move_toward(ped.pos, ped.wander_target, cfg.ped_speed * 0.6f * dt);
            }
            break;
        }
    }
}

// -------------------------------------------------------------------- CitySim
CitySim::CitySim(TrafficConfig cfg) : cfg_(std::move(cfg)), hour_(cfg_.start_hour) {
    spawn_agents();
}

void CitySim::spawn_agents() {
    const f32 eff = effective_density(cfg_, hour_);
    const usize n_cars = static_cast<usize>(static_cast<f32>(cfg_.max_cars) * eff + 0.5f);
    const usize n_peds = static_cast<usize>(static_cast<f32>(cfg_.max_pedestrians) * eff + 0.5f);
    const usize n_crowd = static_cast<usize>(static_cast<f32>(cfg_.max_crowd) * eff + 0.5f);
    cars_.clear();
    peds_.clear();
    if (!cfg_.lanes.empty()) {
        for (usize i = 0; i < n_cars; ++i) {
            const Lane& lane = cfg_.lanes[i % cfg_.lanes.size()];
            const f32 total = std::max(lane.length(), 1.0f);
            const f32 s = total * (static_cast<f32>(i) / static_cast<f32>(std::max<usize>(n_cars, 1)));
            CarAgent c;
            c.id = "car_" + std::to_string(i + 1);
            c.lane_id = lane.id;
            c.s = s;
            c.speed = lane.speed_limit * 0.7f;
            c.pos = lane.point_at(s);
            c.horn_timer = cfg_.horn_interval * (0.5f + static_cast<f32>(i % 5) * 0.3f);
            cars_.push_back(c);
        }
    }
    if (!cfg_.crosswalks.empty()) {
        for (usize i = 0; i < n_peds; ++i) {
            const Crosswalk& xw = cfg_.crosswalks[i % cfg_.crosswalks.size()];
            const math::Vec3 start = xw.points.empty() ? math::Vec3{} : xw.points.front();
            PedAgent p;
            p.id = "ped_" + std::to_string(i + 1);
            p.crosswalk_id = xw.id;
            p.pos = start;
            p.anchor = start;
            p.wander_target = start;
            p.jitter = static_cast<f32>((i * 37 + 11) % 100) / 100.0f;
            peds_.push_back(p);
        }
    }
    const math::Vec3 anchor = (!cfg_.crosswalks.empty() && !cfg_.crosswalks.front().points.empty())
                                  ? cfg_.crosswalks.front().points.front()
                                  : math::Vec3{};
    for (usize i = 0; i < n_crowd; ++i) {
        const f32 a = static_cast<f32>(i) * 2.39996f; // golden-angle spread
        const f32 r = 3.0f + static_cast<f32>(i % 12);
        const math::Vec3 pos(anchor.x + std::cos(a) * r, 0.0f, anchor.z + std::sin(a) * r);
        PedAgent p;
        p.id = "crowd_" + std::to_string(i + 1);
        p.pos = pos;
        p.anchor = anchor;
        p.wander_target = pos;
        p.jitter = static_cast<f32>((i * 53 + 7) % 100) / 100.0f;
        peds_.push_back(p);
    }
}

usize CitySim::active_cars() const {
    usize n = 0;
    for (const auto& c : cars_) if (c.lod < 2) ++n;
    return n;
}
usize CitySim::active_peds() const {
    usize n = 0;
    for (const auto& p : peds_) if (p.lod < 2) ++n;
    return n;
}
usize CitySim::sleeping_agents() const {
    usize n = 0;
    for (const auto& c : cars_) if (c.lod >= 2) ++n;
    for (const auto& p : peds_) if (p.lod >= 2) ++n;
    return n;
}

void CitySim::tick(const CityInputs& in, std::vector<CityEvent>& events, std::vector<std::string>& sounds) {
    clock_ += in.dt;
    elapsed_ += in.dt;
    if (cfg_.day_length_hours > 0.0f) {
        hour_ = wrap24(hour_ + in.dt * 24.0f / cfg_.day_length_hours);
    }
    CityInputs step = in;
    step.clock = clock_;
    step.hour = hour_;

    for (auto& c : cars_) c.lod = lod_tier(dist_xz(c.pos, in.player), cfg_);
    for (auto& p : peds_) p.lod = lod_tier(dist_xz(p.pos, in.player), cfg_);

    // Car-ahead gaps per lane (leader first, snapshot before anyone moves).
    std::unordered_map<std::string, std::vector<usize>> by_lane;
    for (usize i = 0; i < cars_.size(); ++i) by_lane[cars_[i].lane_id].push_back(i);
    std::vector<f32> gaps(cars_.size(), -1.0f);
    for (auto& kv : by_lane) {
        auto& idxs = kv.second;
        std::sort(idxs.begin(), idxs.end(), [&](usize a, usize b) { return cars_[a].s > cars_[b].s; });
        for (usize i = 1; i < idxs.size(); ++i) {
            gaps[idxs[i]] = std::max(cars_[idxs[i - 1]].s - cars_[idxs[i]].s, 0.0f);
        }
    }
    for (usize i = 0; i < cars_.size(); ++i) {
        const Lane* lane = cfg_.lane(cars_[i].lane_id);
        if (!lane) continue;
        const std::string sound = tick_car(cfg_, cars_[i], *lane, gaps[i], step, events);
        if (!sound.empty()) sounds.push_back(sound);
    }
    for (auto& p : peds_) {
        const Crosswalk* xw = p.crosswalk_id.empty() ? nullptr : cfg_.crosswalk(p.crosswalk_id);
        tick_ped(cfg_, p, xw, step, events);
    }
}

void CitySim::write_flags(FlagMap& flags) const {
    const std::string rush_flag = cfg_.flag_rush_hour.empty() ? "city_rush_hour" : cfg_.flag_rush_hour;
    const std::string density_flag = cfg_.flag_density.empty() ? "city_traffic_density" : cfg_.flag_density;
    flags[rush_flag] = in_rush_hour(cfg_, hour_) ? "true" : "false";
    flags[density_flag] = std::to_string(static_cast<i64>(effective_density(cfg_, hour_) * 100.0f));
    for (const auto& l : cfg_.lights) flags["city_light_" + l.id] = l.state_at(clock_);
    for (usize i = 0; i < peds_.size() && i < 8; ++i) {
        flags["city_ped_" + peds_[i].id + "_state"] = ped_state_name(peds_[i].state);
    }
}

json::Value CitySim::summary_json() const {
    json::Value o(json::Type::Object);
    o["format"] = json::Value("neon.traffic.simulate.v1");
    o["traffic_id"] = json::Value(cfg_.id);
    o["hour"] = json::Value(static_cast<double>(hour_));
    o["clock_secs"] = json::Value(static_cast<double>(clock_));
    o["elapsed_secs"] = json::Value(static_cast<double>(elapsed_));
    o["rush_hour"] = json::Value(in_rush_hour(cfg_, hour_));
    o["rush_multiplier"] = json::Value(static_cast<double>(rush_multiplier(cfg_, hour_)));
    o["effective_density"] = json::Value(static_cast<double>(effective_density(cfg_, hour_)));
    o["cars_total"] = json::Value(static_cast<double>(cars_.size()));
    o["cars_active"] = json::Value(static_cast<double>(active_cars()));
    o["peds_total"] = json::Value(static_cast<double>(peds_.size()));
    o["peds_active"] = json::Value(static_cast<double>(active_peds()));
    o["sleeping_agents"] = json::Value(static_cast<double>(sleeping_agents()));
    json::Value la(json::Type::Array);
    for (const auto& l : cfg_.lights) {
        json::Value e(json::Type::Object);
        e["id"] = json::Value(l.id);
        e["state"] = json::Value(l.state_at(clock_));
        la.push_back(std::move(e));
    }
    o["lights"] = std::move(la);
    json::Value ca(json::Type::Array);
    for (usize i = 0; i < cars_.size() && i < 24; ++i) {
        const auto& c = cars_[i];
        json::Value e(json::Type::Object);
        e["id"] = json::Value(c.id);
        e["lane"] = json::Value(c.lane_id);
        e["state"] = json::Value(car_state_name(c.state));
        e["speed"] = json::Value(static_cast<double>(c.speed));
        e["pos"] = arr3(c.pos);
        e["lod"] = json::Value(static_cast<double>(c.lod));
        ca.push_back(std::move(e));
    }
    o["cars"] = std::move(ca);
    json::Value pa(json::Type::Array);
    for (usize i = 0; i < peds_.size() && i < 24; ++i) {
        const auto& p = peds_[i];
        json::Value e(json::Type::Object);
        e["id"] = json::Value(p.id);
        e["state"] = json::Value(ped_state_name(p.state));
        e["pos"] = arr3(p.pos);
        e["lod"] = json::Value(static_cast<double>(p.lod));
        pa.push_back(std::move(e));
    }
    o["pedestrians"] = std::move(pa);
    // Per-chunk agent counts (streaming budget view).
    std::unordered_map<i64, std::pair<usize, usize>> counts; // key = x * 1e6 + (z offset) simplified below
    std::vector<std::pair<std::pair<i64, i64>, std::pair<usize, usize>>> rows;
    auto bump = [&](const math::Vec3& pos, bool is_car) {
        i64 cx = 0, cz = 0;
        chunk_coord(pos, cfg_.chunk_size, cx, cz);
        const i64 key = cx * 1000003LL + (cz + 500000LL);
        auto it = counts.find(key);
        if (it == counts.end()) {
            counts[key] = {0, 0};
            rows.push_back({{cx, cz}, {0, 0}});
            it = counts.find(key);
        }
        if (is_car) it->second.first++; else it->second.second++;
        for (auto& r : rows) if (r.first.first == cx && r.first.second == cz) { r.second = it->second; break; }
    };
    for (const auto& c : cars_) bump(c.pos, true);
    for (const auto& p : peds_) bump(p.pos, false);
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    json::Value cha(json::Type::Array);
    for (const auto& r : rows) {
        json::Value e(json::Type::Object);
        e["chunk_x"] = json::Value(static_cast<double>(r.first.first));
        e["chunk_z"] = json::Value(static_cast<double>(r.first.second));
        e["cars"] = json::Value(static_cast<double>(r.second.first));
        e["pedestrians"] = json::Value(static_cast<double>(r.second.second));
        cha.push_back(std::move(e));
    }
    o["chunk_agents"] = std::move(cha);
    FlagMap flags;
    write_flags(flags);
    std::vector<std::string> names;
    for (const auto& kv : flags) names.push_back(kv.first);
    std::sort(names.begin(), names.end());
    json::Value fa(json::Type::Array);
    for (const auto& n : names) {
        json::Value e(json::Type::Object);
        e["name"] = json::Value(n);
        e["value"] = json::Value(flags[n]);
        fa.push_back(std::move(e));
    }
    o["flags"] = std::move(fa);
    return o;
}

// ------------------------------------------------------------ TrafficCollection
const TrafficConfig* TrafficCollection::config(const std::string& cid) const {
    for (const auto& c : configs) if (c.id == cid) return &c;
    return nullptr;
}
std::vector<std::string> TrafficCollection::validate() const {
    std::vector<std::string> issues;
    std::unordered_set<std::string> seen;
    for (const auto& c : configs) {
        if (c.id.empty()) issues.push_back("error: traffic config without an id");
        else if (!seen.insert(c.id).second) issues.push_back("error: duplicate traffic config id '" + c.id + "'");
        std::unordered_set<std::string> light_ids;
        for (const auto& l : c.lights) light_ids.insert(l.id);
        for (const auto& l : c.lights) {
            if (l.id.empty()) issues.push_back("error: traffic '" + c.id + "' has a light without an id");
            if (l.green_secs <= 0.0f) issues.push_back("warning: light '" + l.id + "' green_secs must be positive");
        }
        for (const auto& lane : c.lanes) {
            if (lane.id.empty()) issues.push_back("error: traffic '" + c.id + "' has a lane without an id");
            if (lane.points.size() < 2) issues.push_back("warning: lane '" + lane.id + "' needs at least 2 points");
            if (!lane.light_id.empty() && !light_ids.count(lane.light_id))
                issues.push_back("warning: lane '" + lane.id + "' references unknown light '" + lane.light_id + "'");
        }
        for (const auto& x : c.crosswalks) {
            if (!x.light_id.empty() && !light_ids.count(x.light_id))
                issues.push_back("warning: crosswalk '" + x.id + "' references unknown light '" + x.light_id + "'");
            if (x.points.size() < 2) issues.push_back("warning: crosswalk '" + x.id + "' needs at least 2 points");
        }
        if (c.density < 0.0f || c.density > 1.0f)
            issues.push_back("warning: traffic '" + c.id + "' density must be 0..1");
    }
    return issues;
}
bool TrafficCollection::has_errors() const {
    for (const auto& i : validate()) if (i.rfind("error:", 0) == 0) return true;
    return false;
}
json::Value TrafficCollection::to_json() const {
    json::Value o(json::Type::Object);
    o["format"] = json::Value("neon.traffic.v1");
    o["id"] = json::Value(id);
    json::Value ta(json::Type::Array);
    for (const auto& c : configs) ta.push_back(c.to_json());
    o["traffic"] = std::move(ta);
    return o;
}
bool TrafficCollection::from_json(const json::Value& v, std::string* error) {
    if (!v.is_object()) {
        if (error) *error = "traffic config must be a JSON object";
        return false;
    }
    *this = TrafficCollection();
    if (!v["id"].as_string().empty()) id = v["id"].as_string();
    // Accept both the collection shape {"traffic":[...]} and a bare config.
    const auto& ta = v["traffic"];
    if (ta.is_array()) {
        for (usize i = 0; i < ta.size(); ++i) configs.push_back(TrafficConfig::from_json(ta[i]));
    } else if (v["lanes"].is_array() || v["lights"].is_array()) {
        configs.push_back(TrafficConfig::from_json(v));
    }
    return true;
}
bool TrafficCollection::save(const std::string& path) const {
    return fs::write_file(path, json::stringify(to_json(), 2) + "\n");
}
bool TrafficCollection::load(const std::string& path, std::string* error) {
    std::string text;
    if (!fs::read_file(path, text)) {
        if (error) *error = "could not read " + path;
        return false;
    }
    return from_json(json::parse(text), error);
}

TrafficConfig TrafficCollection::make_preset(const std::string& name) {
    for (const auto& c : presets()) if (c.id == name) return c;
    return presets().front();
}
std::vector<TrafficConfig> TrafficCollection::presets() {
    std::vector<TrafficConfig> out;
    TrafficConfig downtown;
    downtown.id = "downtown";
    {
        TrafficLight ns;
        ns.id = "light_ns"; ns.name = "Main x 5th (N-S)";
        ns.pos = math::Vec3(0, 0, -14);
        ns.green_secs = 14.0f; ns.amber_secs = 3.0f; ns.red_secs = 14.0f; ns.phase_offset = 0.0f;
        ns.group = "ns"; ns.facing = math::Vec2(0, 1);
        ns.horn_sound = "assets/sounds/city_horn.wav";
        downtown.lights.push_back(ns);
        TrafficLight ew;
        ew.id = "light_ew"; ew.name = "Main x 5th (E-W)";
        ew.pos = math::Vec3(-14, 0, 0);
        ew.green_secs = 14.0f; ew.amber_secs = 3.0f; ew.red_secs = 14.0f; ew.phase_offset = 17.0f;
        ew.group = "ew"; ew.facing = math::Vec2(1, 0);
        ew.horn_sound = "assets/sounds/city_horn.wav";
        downtown.lights.push_back(ew);
    }
    {
        Lane main_ns;
        main_ns.id = "main_ns";
        main_ns.points = {math::Vec3(3, 0, -80), math::Vec3(3, 0, -14), math::Vec3(3, 0, 80)};
        main_ns.speed_limit = 11.0f; main_ns.light_id = "light_ns"; main_ns.crosswalk_id = "cross_main";
        downtown.lanes.push_back(main_ns);
        Lane fifth_ew;
        fifth_ew.id = "fifth_ew";
        fifth_ew.points = {math::Vec3(-80, 0, 3), math::Vec3(-14, 0, 3), math::Vec3(80, 0, 3)};
        fifth_ew.speed_limit = 11.0f; fifth_ew.light_id = "light_ew"; fifth_ew.crosswalk_id = "cross_fifth";
        downtown.lanes.push_back(fifth_ew);
        Lane ring;
        ring.id = "ring_road";
        ring.points = {math::Vec3(40, 0, -40), math::Vec3(40, 0, 40), math::Vec3(-40, 0, 40), math::Vec3(-40, 0, -40)};
        ring.speed_limit = 8.0f; ring.loop_lane = true;
        downtown.lanes.push_back(ring);
    }
    {
        Crosswalk cm;
        cm.id = "cross_main";
        cm.points = {math::Vec3(-2, 0, -9), math::Vec3(8, 0, -9)};
        cm.light_id = "light_ew"; cm.wait_secs = 2.0f;
        downtown.crosswalks.push_back(cm);
        Crosswalk cf;
        cf.id = "cross_fifth";
        cf.points = {math::Vec3(-9, 0, -2), math::Vec3(-9, 0, 8)};
        cf.light_id = "light_ns"; cf.wait_secs = 2.0f;
        downtown.crosswalks.push_back(cf);
    }
    downtown.rush_windows = {
        RushWindow{7.5f, 9.5f, 1.6f, "morning rush"},
        RushWindow{16.5f, 18.5f, 1.8f, "evening rush"},
    };
    downtown.horn_sound = "assets/sounds/city_horn.wav";
    downtown.siren_sound = "assets/sounds/city_siren.wav";
    downtown.crowd_sound = "assets/sounds/city_crowd.wav";
    out.push_back(downtown);
    {
        TrafficConfig rush = downtown;
        rush.id = "rush_hour";
        rush.density = 0.95f; rush.max_cars = 40; rush.max_pedestrians = 70; rush.max_crowd = 100;
        rush.start_hour = 17.0f;
        out.push_back(rush);
    }
    {
        TrafficConfig night = downtown;
        night.id = "night_quiet";
        night.density = 0.15f; night.max_cars = 8; night.max_pedestrians = 10; night.max_crowd = 16;
        night.start_hour = 23.0f;
        night.rush_windows = {RushWindow{8.0f, 9.0f, 1.3f, "morning"}};
        out.push_back(night);
    }
    return out;
}

} // namespace ai
} // namespace neon
