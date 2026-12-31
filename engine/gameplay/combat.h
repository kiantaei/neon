// =============================================================================
// NEON Engine - Combat & Boss Designer (neon.combat.v1)
// =============================================================================
// Fighters with melee combos, ranged weapons, abilities and cooldowns, plus
// boss phases. Everything is data: the runtime picks the fighter by id (for
// example an NPC or a boss), drives the skeletal animation state machine with
// the `anim_state` values listed here, and applies damage numbers / hit
// effects using the style settings. Mirrors crates/neon-core/src/combat.rs.
// =============================================================================
#pragma once
#include "core/types.h"
#include "serialization/json.h"
#include <string>
#include <unordered_map>
#include <vector>
namespace neon {
namespace gameplay {
using FlagMap = std::unordered_map<std::string, std::string>;

struct Weapon {
    std::string id;
    std::string name;
    std::string kind = "melee"; // melee|ranged
    f32 damage = 10.0f;
    f32 cooldown = 0.5f;
    f32 range = 2.0f;
    std::string anim_state;
    std::string sound;
    std::string projectile; // ranged only
    std::string ammo;
    json::Value to_json() const;
    static Weapon from_json(const json::Value& value);
};

struct Ability {
    std::string id;
    std::string name;
    f32 cooldown = 5.0f;
    f32 damage = 0.0f;
    std::string effect = "damage"; // damage|heal|buff|dash|stun
    f32 duration = 0.0f;
    std::string anim_state;
    std::string sound;
    std::string sets_flag;
    json::Value to_json() const;
    static Ability from_json(const json::Value& value);
};

struct ComboStep {
    std::string input;
    f32 damage = 10.0f;
    std::string anim_state;
    bool finisher = false;
    json::Value to_json() const;
    static ComboStep from_json(const json::Value& value);
};

struct BossPhase {
    std::string id;
    std::string name;
    f32 hp_below = 1.0f; // active while HP fraction <= this
    f32 attack_mult = 1.0f;
    f32 speed_mult = 1.0f;
    std::vector<std::string> abilities;
    std::string message;
    std::string sets_flag;
    json::Value to_json() const;
    static BossPhase from_json(const json::Value& value);
};

struct Fighter {
    std::string id;
    std::string name;
    std::string role = "npc"; // player|npc|boss
    f32 max_health = 100.0f;
    f32 move_speed = 4.0f;
    f32 attack_range = 2.0f;
    std::string npc_id;
    std::string idle_state = "idle";
    std::string move_state = "run";
    std::string hurt_state = "hurt";
    std::string death_state = "death";
    std::vector<Weapon> weapons;
    std::vector<Ability> abilities;
    std::vector<ComboStep> combo;
    std::vector<BossPhase> phases;
    const BossPhase* phase_at(f32 hp_fraction) const;
    json::Value to_json() const;
    static Fighter from_json(const json::Value& value);
};

struct CombatConfig {
    std::string id = "combat";
    std::vector<Fighter> fighters;
    bool damage_numbers = true;
    std::string damage_color = "#ffd166";
    std::string crit_color = "#ff5964";
    std::string heal_color = "#7bd88f";
    f32 damage_font_size = 20.0f;
    f32 hit_stop = 0.05f;
    f32 screen_shake = 0.15f;
    std::string hit_effect;
    f32 crit_chance = 0.1f;
    f32 crit_mult = 2.0f;

    const Fighter* fighter(const std::string& fid) const;
    std::vector<std::string> validate() const;
    bool has_errors() const;
    // Full combat sheet for one fighter at an HP fraction (phase applied).
    json::Value simulate(const std::string& fighter_id, f32 hp_fraction) const;
    json::Value to_json() const;
    bool from_json(const json::Value& value, std::string* error = nullptr);
    bool save(const std::string& path) const;
    bool load(const std::string& path, std::string* error = nullptr);
    static CombatConfig make_preset(const std::string& name);
};

} // namespace gameplay
} // namespace neon
