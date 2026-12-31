// =============================================================================
// NEON Engine - Achievements, Profiles & Save Slots (neon.progression.v1)
// =============================================================================
// Player profiles with multiple save slots (thumbnail scene refs),
// achievements unlocked from TriggerGraph flags / quest tracker state, and
// unlock popups. Save data itself lives in the slot files the game writes;
// this is the schema: what a slot contains, which achievements exist, and
// how the runtime decides an unlock. Mirrors crates/neon-core/src/progression.rs.
// =============================================================================
#pragma once
#include "core/types.h"
#include "serialization/json.h"
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
namespace neon {
namespace gameplay {
using FlagMap = std::unordered_map<std::string, std::string>;
using StringSet = std::unordered_set<std::string>;

struct Achievement {
    std::string id;
    std::string title;
    std::string description;
    std::string icon;
    std::string color;
    std::string flag;
    std::string op = "==";
    std::string value;
    std::string quest;
    double reward_xp = 0.0;
    std::string sound;
    bool secret = false;
    bool is_unlocked(const FlagMap& flags, const StringSet& active_quests) const;
    json::Value to_json() const;
    static Achievement from_json(const json::Value& value);
};

struct SaveSlot {
    std::string id;
    std::string label;
    std::string scene;
    std::string thumbnail;
    std::string saved_at;
    double playtime_seconds = 0.0;
    double player_level = 1.0;
    std::string notes;
    bool is_empty() const { return saved_at.empty(); }
    json::Value to_json() const;
    static SaveSlot from_json(const json::Value& value);
};

struct Profile {
    std::string id;
    std::string name;
    std::string active_slot;
    std::vector<SaveSlot> slots;
    json::Value to_json() const;
    static Profile from_json(const json::Value& value);
};

struct ProgressionConfig {
    std::string id = "progression";
    std::vector<Achievement> achievements;
    std::vector<Profile> profiles;
    bool popup_enabled = true;
    std::string popup_color = "#ffd166";
    double popup_seconds = 4.0;
    std::string popup_sound = "assets/sounds/achievement.wav";
    bool show_secret_hints = false;
    double max_slots_per_profile = 6.0;
    std::string save_dir = "saves";

    const Achievement* achievement(const std::string& aid) const;
    const Profile* profile(const std::string& pid) const;
    std::vector<std::string> validate() const;
    bool has_errors() const;
    json::Value evaluate(const FlagMap& flags, const StringSet& active_quests,
                         const StringSet& already) const;
    json::Value slot_browser(const std::string& profile_id) const;
    json::Value to_json() const;
    bool from_json(const json::Value& value, std::string* error = nullptr);
    bool save(const std::string& path) const;
    bool load(const std::string& path, std::string* error = nullptr);
    static ProgressionConfig make_preset(const std::string& name);
};

} // namespace gameplay
} // namespace neon
