#include "gameplay/destructibles.h"
#include "core/platform/fs.h"
#include <algorithm>
#include <cmath>
#include <unordered_set>
namespace neon {
namespace gameplay {
namespace {
double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }
} // namespace

// --------------------------------------------------------------- Destructible
double Destructible::stage_at(double hp_fraction) const {
    const double frac = clampd(hp_fraction, 0.0, 1.0);
    if (frac <= 0.0) return stages;
    const double st = stages < 1.0 ? 1.0 : stages;
    const double s = std::ceil((1.0 - frac) * st);
    return s > st ? st : s;
}
json::Value Destructible::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["prefab"] = json::Value(prefab);
    o["max_health"] = json::Value(max_health);
    o["stages"] = json::Value(stages);
    o["broken_prefab"] = json::Value(broken_prefab);
    json::Value da(json::Type::Array);
    for (const auto& d : debris) {
        json::Value x(json::Type::Object);
        x["prefab"] = json::Value(d.prefab);
        x["count"] = json::Value(d.count);
        x["spread"] = json::Value(d.spread);
        x["lifetime"] = json::Value(d.lifetime);
        da.push_back(std::move(x));
    }
    o["debris"] = std::move(da);
    o["debris_pool"] = json::Value(debris_pool);
    o["break_sound"] = json::Value(break_sound);
    o["hit_sound"] = json::Value(hit_sound);
    o["drops_item"] = json::Value(drops_item);
    o["drops_count"] = json::Value(drops_count);
    o["sets_flag"] = json::Value(sets_flag);
    o["explosive"] = json::Value(explosive);
    o["explosion_radius"] = json::Value(explosion_radius);
    o["explosion_damage"] = json::Value(explosion_damage);
    return o;
}
Destructible Destructible::from_json(const json::Value& v) {
    Destructible p;
    if (!v.is_object()) return p;
    p.id = v["id"].as_string();
    p.prefab = v["prefab"].as_string();
    p.max_health = v["max_health"].as_number(30.0);
    p.stages = v["stages"].as_number(1.0);
    p.broken_prefab = v["broken_prefab"].as_string();
    const auto& da = v["debris"];
    if (da.is_array()) {
        for (usize i = 0; i < da.size(); ++i) {
            DebrisPiece d;
            d.prefab = da[i]["prefab"].as_string();
            d.count = da[i]["count"].as_number(3.0);
            d.spread = da[i]["spread"].as_number(1.5);
            d.lifetime = da[i]["lifetime"].as_number(4.0);
            p.debris.push_back(d);
        }
    }
    p.debris_pool = v["debris_pool"].as_number(24.0);
    p.break_sound = v["break_sound"].as_string();
    p.hit_sound = v["hit_sound"].as_string();
    p.drops_item = v["drops_item"].as_string();
    p.drops_count = v["drops_count"].as_number(1.0);
    p.sets_flag = v["sets_flag"].as_string();
    p.explosive = v["explosive"].as_bool(false);
    p.explosion_radius = v["explosion_radius"].as_number(5.0);
    p.explosion_damage = v["explosion_damage"].as_number(60.0);
    return p;
}
// ------------------------------------------------------------------- Vehicle
json::Value Vehicle::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["name"] = json::Value(name);
    o["prefab"] = json::Value(prefab);
    o["kind"] = json::Value(kind);
    o["max_speed"] = json::Value(max_speed);
    o["acceleration"] = json::Value(acceleration);
    o["turn_rate"] = json::Value(turn_rate);
    o["grip"] = json::Value(grip);
    o["mass"] = json::Value(mass);
    o["camera_distance"] = json::Value(camera_distance);
    o["engine_sound"] = json::Value(engine_sound);
    o["drive_action"] = json::Value(drive_action);
    o["brake_action"] = json::Value(brake_action);
    return o;
}
Vehicle Vehicle::from_json(const json::Value& v) {
    Vehicle veh;
    if (!v.is_object()) return veh;
    veh.id = v["id"].as_string();
    veh.name = v["name"].as_string();
    veh.prefab = v["prefab"].as_string();
    veh.kind = v["kind"].as_string().empty() ? "car" : v["kind"].as_string();
    veh.max_speed = v["max_speed"].as_number(18.0);
    veh.acceleration = v["acceleration"].as_number(8.0);
    veh.turn_rate = v["turn_rate"].as_number(1.8);
    veh.grip = v["grip"].as_number(0.85);
    veh.mass = v["mass"].as_number(900.0);
    veh.camera_distance = v["camera_distance"].as_number(8.0);
    veh.engine_sound = v["engine_sound"].as_string();
    veh.drive_action = v["drive_action"].as_string().empty() ? "move" : v["drive_action"].as_string();
    veh.brake_action = v["brake_action"].as_string();
    return veh;
}
// ------------------------------------------------------ DestructiblesConfig
const Destructible* DestructiblesConfig::prop(const std::string& pid) const {
    for (const auto& p : props) if (p.id == pid) return &p;
    return nullptr;
}
const Vehicle* DestructiblesConfig::vehicle(const std::string& vid) const {
    for (const auto& v : vehicles) if (v.id == vid) return &v;
    return nullptr;
}
std::vector<std::string> DestructiblesConfig::validate() const {
    std::vector<std::string> issues;
    std::unordered_set<std::string> seen;
    double total_pool = 0.0;
    for (const auto& p : props) {
        if (p.id.empty()) issues.push_back("error: destructible prop without an id");
        else if (!seen.insert(p.id).second) issues.push_back("error: duplicate prop id '" + p.id + "'");
        if (p.max_health <= 0.0) issues.push_back("warning: prop '" + p.id + "' has no health");
        if (p.debris.empty() && p.broken_prefab.empty()) {
            issues.push_back("warning: prop '" + p.id + "' has no debris or broken prefab");
        }
        total_pool += p.debris_pool;
    }
    if (total_pool > debris_budget && debris_budget > 0.0) {
        issues.push_back("warning: debris pools exceed the global budget");
    }
    for (const auto& v : vehicles) {
        if (v.max_speed <= 0.0) issues.push_back("warning: vehicle '" + v.id + "' has no top speed");
    }
    return issues;
}
bool DestructiblesConfig::has_errors() const {
    for (const auto& i : validate()) if (i.rfind("error:", 0) == 0) return true;
    return false;
}
json::Value DestructiblesConfig::simulate_break(const std::string& prop_id, double damage) const {
    json::Value o(json::Type::Object);
    const Destructible* p = prop(prop_id);
    if (!p) {
        o["error"] = json::Value("unknown prop '" + prop_id + "'");
        return o;
    }
    const double health_after = std::max(0.0, p->max_health - damage);
    const double frac = p->max_health > 0.0 ? health_after / p->max_health : 0.0;
    const bool destroyed = health_after <= 0.0;
    json::Value da(json::Type::Array);
    double pooled = 0.0;
    if (destroyed) {
        for (const auto& d : p->debris) {
            const double take = std::min(d.count, std::max(0.0, p->debris_pool - pooled));
            pooled += take;
            json::Value x(json::Type::Object);
            x["prefab"] = json::Value(d.prefab);
            x["count"] = json::Value(take);
            x["spread"] = json::Value(d.spread);
            x["lifetime"] = json::Value(d.lifetime);
            da.push_back(std::move(x));
        }
    }
    o["prop"] = json::Value(p->id);
    o["prefab"] = json::Value(p->prefab);
    o["health_before"] = json::Value(p->max_health);
    o["damage"] = json::Value(damage);
    o["health_after"] = json::Value(health_after);
    o["stage"] = json::Value(p->stage_at(frac));
    o["destroyed"] = json::Value(destroyed);
    o["broken_prefab"] = json::Value(destroyed ? p->broken_prefab : "");
    o["break_sound"] = json::Value(destroyed ? p->break_sound : "");
    o["hit_sound"] = json::Value(destroyed ? std::string("") : p->hit_sound);
    o["debris"] = std::move(da);
    o["debris_pooled"] = json::Value(pooled);
    o["drops_item"] = json::Value(destroyed ? p->drops_item : "");
    o["drops_count"] = json::Value(destroyed ? p->drops_count : 0.0);
    o["sets_flag"] = json::Value(destroyed ? p->sets_flag : "");
    o["explosive"] = json::Value(destroyed && p->explosive);
    o["explosion_radius"] = json::Value(destroyed && p->explosive ? p->explosion_radius : 0.0);
    o["explosion_damage"] = json::Value(destroyed && p->explosive ? p->explosion_damage : 0.0);
    return o;
}
json::Value DestructiblesConfig::drive_preview(const std::string& vehicle_id, double seconds) const {
    json::Value o(json::Type::Object);
    const Vehicle* v = vehicle(vehicle_id);
    if (!v) {
        o["error"] = json::Value("unknown vehicle '" + vehicle_id + "'");
        return o;
    }
    double speed = 0.0;
    double distance = 0.0;
    const double dt = 0.05;
    double t = 0.0;
    const double total = seconds < 0.0 ? 0.0 : seconds;
    while (t < total) {
        speed = std::min(v->max_speed, speed + v->acceleration * dt);
        distance += speed * dt;
        t += dt;
    }
    o["vehicle"] = json::Value(v->id);
    o["name"] = json::Value(v->name);
    o["kind"] = json::Value(v->kind);
    o["seconds"] = json::Value(seconds);
    o["speed"] = json::Value(speed);
    o["speed_kmh"] = json::Value(speed * 3.6);
    o["distance"] = json::Value(distance);
    o["turn_rate"] = json::Value(v->turn_rate);
    o["grip"] = json::Value(v->grip);
    o["mass"] = json::Value(v->mass);
    o["camera_distance"] = json::Value(v->camera_distance);
    return o;
}
json::Value DestructiblesConfig::to_json() const {
    json::Value o(json::Type::Object);
    o["format"] = json::Value("neon.destructibles.v1");
    o["id"] = json::Value(id);
    json::Value pa(json::Type::Array);
    for (const auto& p : props) pa.push_back(p.to_json());
    o["props"] = std::move(pa);
    json::Value va(json::Type::Array);
    for (const auto& v : vehicles) va.push_back(v.to_json());
    o["vehicles"] = std::move(va);
    o["debris_budget"] = json::Value(debris_budget);
    o["debris_gravity"] = json::Value(debris_gravity);
    return o;
}
bool DestructiblesConfig::from_json(const json::Value& v, std::string* error) {
    if (!v.is_object()) {
        if (error) *error = "destructibles config must be a JSON object";
        return false;
    }
    *this = DestructiblesConfig();
    const std::string idv = v["id"].as_string();
    if (!idv.empty()) id = idv;
    const auto& pa = v["props"];
    if (pa.is_array()) for (usize i = 0; i < pa.size(); ++i) props.push_back(Destructible::from_json(pa[i]));
    const auto& va = v["vehicles"];
    if (va.is_array()) for (usize i = 0; i < va.size(); ++i) vehicles.push_back(Vehicle::from_json(va[i]));
    debris_budget = v["debris_budget"].as_number(160.0);
    debris_gravity = v["debris_gravity"].as_number(9.8);
    return true;
}
bool DestructiblesConfig::save(const std::string& path) const {
    return fs::write_file(path, json::stringify(to_json(), 2) + "\n");
}
bool DestructiblesConfig::load(const std::string& path, std::string* error) {
    std::string text;
    if (!fs::read_file(path, text)) {
        if (error) *error = "could not read " + path;
        return false;
    }
    return from_json(json::parse(text), error);
}
DestructiblesConfig DestructiblesConfig::make_preset(const std::string& /*name*/) {
    DestructiblesConfig c;
    Destructible crate;
    crate.id = "wooden_crate";
    crate.prefab = "crate";
    crate.max_health = 25.0;
    crate.stages = 2.0;
    crate.broken_prefab = "crate_broken";
    crate.debris.push_back(DebrisPiece{"plank", 4.0, 1.2, 4.0});
    crate.debris_pool = 24.0;
    crate.break_sound = "assets/sounds/crate_break.wav";
    crate.hit_sound = "assets/sounds/crate_hit.wav";
    crate.drops_item = "health_potion";
    crate.drops_count = 1.0;
    crate.sets_flag = "crate_opened";
    c.props.push_back(crate);
    Destructible wall;
    wall.id = "stone_wall";
    wall.prefab = "wall";
    wall.max_health = 120.0;
    wall.stages = 3.0;
    wall.broken_prefab = "rubble";
    wall.debris.push_back(DebrisPiece{"chunk", 8.0, 2.0, 4.0});
    wall.debris_pool = 40.0;
    wall.break_sound = "assets/sounds/stone_break.wav";
    wall.hit_sound = "assets/sounds/stone_hit.wav";
    wall.sets_flag = "wall_broken";
    c.props.push_back(wall);
    Destructible barrel;
    barrel.id = "powder_barrel";
    barrel.prefab = "barrel";
    barrel.max_health = 15.0;
    barrel.stages = 1.0;
    barrel.debris.push_back(DebrisPiece{"splinter", 5.0, 2.5, 4.0});
    barrel.debris_pool = 24.0;
    barrel.break_sound = "assets/sounds/explosion.wav";
    barrel.hit_sound = "assets/sounds/barrel_hit.wav";
    barrel.sets_flag = "barrel_exploded";
    barrel.explosive = true;
    barrel.explosion_radius = 6.0;
    barrel.explosion_damage = 80.0;
    c.props.push_back(barrel);
    Vehicle pickup;
    pickup.id = "pickup";
    pickup.name = "Pickup Truck";
    pickup.prefab = "pickup";
    pickup.kind = "car";
    pickup.max_speed = 22.0;
    pickup.acceleration = 9.0;
    pickup.turn_rate = 1.7;
    pickup.grip = 0.85;
    pickup.mass = 1100.0;
    pickup.camera_distance = 9.0;
    pickup.engine_sound = "assets/sounds/engine.wav";
    pickup.drive_action = "move";
    pickup.brake_action = "brake";
    c.vehicles.push_back(pickup);
    Vehicle cart;
    cart.id = "mine_cart";
    cart.name = "Mine Cart";
    cart.prefab = "cart";
    cart.kind = "cart";
    cart.max_speed = 10.0;
    cart.acceleration = 6.0;
    cart.turn_rate = 2.4;
    cart.grip = 0.95;
    cart.mass = 320.0;
    cart.camera_distance = 7.0;
    cart.drive_action = "move";
    cart.brake_action = "brake";
    c.vehicles.push_back(cart);
    return c;
}

} // namespace gameplay
} // namespace neon
