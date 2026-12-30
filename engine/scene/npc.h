// =============================================================================
// NEON Engine - NPC creator, role presets, GLB import info & procedural GLB
// =============================================================================
// Lets games author rich NPCs by choosing a role preset (guard, merchant,
// quest_giver, villager, enemy_raider, companion), importing an existing .glb
// mesh, or generating a self-contained PBR .glb character model from scratch.
// =============================================================================
#pragma once

#include "core/math/vec.h"
#include "core/types.h"
#include "render/glb_io.h"
#include "serialization/json.h"

#include <string>
#include <vector>

namespace neon {
namespace scene {

enum class NpcRole : u8 {
    Guard = 0,
    Merchant,
    QuestGiver,
    Villager,
    EnemyRaider,
    Companion,
};

enum class NpcBodyType : u8 {
    Humanoid = 0,
    Robust,
    Slender,
    Robot,
    Tiny,
};

enum class NpcAccessory : u8 {
    None = 0,
    Helmet,
    Hat,
    Cloak,
    Wings,
    Halo,
    Backpack,
    Visor,
};

enum class NpcWeapon : u8 {
    None = 0,
    Sword,
    Staff,
    Shield,
    Blaster,
};

struct NpcAppearance {
    NpcBodyType body_type = NpcBodyType::Humanoid;
    f32 height = 1.8f;
    f32 head_scale = 1.0f;
    f32 shoulder_width = 1.0f;
    math::Vec3 primary_color{0.28f, 0.46f, 0.72f};
    math::Vec3 secondary_color{0.20f, 0.24f, 0.30f};
    math::Vec3 accent_color{0.92f, 0.76f, 0.32f};
    NpcAccessory accessory = NpcAccessory::None;
    NpcWeapon weapon = NpcWeapon::None;
};

struct NpcDefinition {
    std::string id;
    std::string name;
    NpcRole role = NpcRole::Villager;
    std::string behavior = "idle"; // patrol, trade, quest, idle, chase_attack, follow
    f32 health = 100.0f;
    f32 speed = 3.0f;
    f32 aggro_range = 0.0f;
    std::string dialogue;
    std::string glb_path;   // imported or procedurally generated .glb
    std::string model_path; // optional .model.json for Studio editing
    std::string trigger_id; // linked trigger target / node id
    math::Vec3 spawn_pos{0.0f, 0.0f, 0.0f};
    std::vector<math::Vec3> waypoints;
    NpcAppearance appearance;
};

struct NpcGlbInfo {
    std::string path;
    u32 mesh_count = 0;
    u32 vertex_count = 0;
    u32 triangle_count = 0;
    u32 skeleton_count = 0;
    u32 animation_count = 0;
    math::Vec3 bounds_min{0, 0, 0};
    math::Vec3 bounds_max{0, 0, 0};
    std::string generator;
};

const char* npc_role_name(NpcRole role);
NpcRole parse_npc_role(const std::string& s, bool* ok = nullptr);
const char* npc_body_type_name(NpcBodyType body);
const char* npc_accessory_name(NpcAccessory acc);
const char* npc_weapon_name(NpcWeapon weapon);

NpcDefinition make_npc_preset(NpcRole role,
                              const std::string& id,
                              const std::string& name);

// Build a clean multi-part PBR GlbDocument (torso, head, limbs, accessory, weapon).
bool build_npc_glb_document(const NpcDefinition& npc,
                            render::GlbDocument& out_doc,
                            std::string* error = nullptr);

// Export a procedurally generated NPC as a spec-compliant GLB 2.0 binary file.
bool export_npc_glb(const NpcDefinition& npc,
                    const std::string& path,
                    std::string* error = nullptr);

// Inspect an existing GLB file for NPC attachment (real mesh/rig/anim counts).
bool inspect_npc_glb(const std::string& path,
                     NpcGlbInfo& out,
                     std::string* error = nullptr);

json::Value npc_to_json(const NpcDefinition& npc);
bool npc_from_json(const json::Value& value,
                   NpcDefinition& out,
                   std::string* error = nullptr);

} // namespace scene
} // namespace neon
