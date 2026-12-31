// =============================================================================
// NEON Engine - Destructible Props & Vehicles (neon.destructibles.v1)
// =============================================================================
// Breakable props with health, staged damage, pooled debris and loot drops,
// plus simple driving/physics presets for cars and carts. Debris is pooled
// and instanced so destruction stays cheap on integrated GPUs. Mirrors
// crates/neon-core/src/destructibles.rs.
// =============================================================================
#pragma once
#include "core/types.h"
#include "serialization/json.h"
#include <string>
#include <vector>
namespace neon {
namespace gameplay {

struct DebrisPiece {
    std::string prefab;
    double count = 3.0;
    double spread = 1.5;
    double lifetime = 4.0;
};

struct Destructible {
    std::string id;
    std::string prefab;
    double max_health = 30.0;
    double stages = 1.0;
    std::string broken_prefab;
    std::vector<DebrisPiece> debris;
    double debris_pool = 24.0;
    std::string break_sound;
    std::string hit_sound;
    std::string drops_item;
    double drops_count = 1.0;
    std::string sets_flag;
    bool explosive = false;
    double explosion_radius = 5.0;
    double explosion_damage = 60.0;
    double stage_at(double hp_fraction) const;
    json::Value to_json() const;
    static Destructible from_json(const json::Value& value);
};

struct Vehicle {
    std::string id;
    std::string name;
    std::string prefab;
    std::string kind = "car"; // car|cart|boat|bike
    double max_speed = 18.0;
    double acceleration = 8.0;
    double turn_rate = 1.8;
    double grip = 0.85;
    double mass = 900.0;
    double camera_distance = 8.0;
    std::string engine_sound;
    std::string drive_action = "move";
    std::string brake_action;
    json::Value to_json() const;
    static Vehicle from_json(const json::Value& value);
};

struct DestructiblesConfig {
    std::string id = "destructibles";
    std::vector<Destructible> props;
    std::vector<Vehicle> vehicles;
    double debris_budget = 160.0;
    double debris_gravity = 9.8;

    const Destructible* prop(const std::string& pid) const;
    const Vehicle* vehicle(const std::string& vid) const;
    std::vector<std::string> validate() const;
    bool has_errors() const;
    json::Value simulate_break(const std::string& prop_id, double damage) const;
    json::Value drive_preview(const std::string& vehicle_id, double seconds) const;
    json::Value to_json() const;
    bool from_json(const json::Value& value, std::string* error = nullptr);
    bool save(const std::string& path) const;
    bool load(const std::string& path, std::string* error = nullptr);
    static DestructiblesConfig make_preset(const std::string& name);
};

} // namespace gameplay
} // namespace neon
