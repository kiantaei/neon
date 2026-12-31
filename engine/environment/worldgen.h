// =============================================================================
// NEON Engine - Procedural world generator (neon.worldgen.v1)
// =============================================================================
// Type a seed, pick a kind (village / forest / dungeon / city), and get a
// deterministic layout of prefab placements, paths and spawn points. Every
// placement can be tweaked or locked; locked pieces survive regeneration.
// `to_scene_json()` emits a neon.scene document (one entity per enabled
// placement with `prefab` + `worldgen` extras). Mirrors
// crates/neon-core/src/worldgen.rs (splitmix64 PRNG, identical layout).
// =============================================================================
#pragma once

#include "core/types.h"
#include "serialization/json.h"

#include <string>
#include <vector>

namespace neon {
namespace environment {

struct Placement {
    std::string id;
    std::string prefab;
    f32 position[3] = {0.0f, 0.0f, 0.0f};
    f32 rotation_y = 0.0f; // yaw degrees
    f32 scale = 1.0f;
    bool locked = false;
    bool enabled = true;
    std::string role = "prop"; // building|prop|tree|spawn|path|goal|npc|pickup

    json::Value to_json() const;
    static Placement from_json(const json::Value& value);
};

class WorldGenSpec {
public:
    std::string id = "generated_world";
    std::string kind = "village"; // village|forest|dungeon|city
    u64 seed = 1337;
    f32 size = 60.0f; // square world size in meters, centered on origin
    std::vector<std::string> buildings = {"house_a", "house_b", "tower"};
    std::vector<std::string> props = {"barrel", "crate", "lamp"};
    std::vector<std::string> trees = {"pine", "oak"};
    f32 building_density = 1.0f; // 0..2
    f32 prop_density = 1.0f;     // 0..2
    usize spawns = 1;
    usize npc_spawns = 1;
    bool goal = true;
    std::string path_style = "ring"; // ring|cross|grid
    std::vector<Placement> placements;

    void generate();
    json::Value to_scene_json() const;
    std::vector<std::string> validate() const;
    bool has_errors() const;
    json::Value to_json() const;
    bool from_json(const json::Value& value, std::string* error = nullptr);
    bool save(const std::string& path, std::string* error = nullptr) const;
    bool load(const std::string& path, std::string* error = nullptr);
    static WorldGenSpec make_preset(const std::string& kind);
};

} // namespace environment
} // namespace neon
