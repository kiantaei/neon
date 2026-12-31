// =============================================================================
// NEON Engine - Quest tracker & minimap builder (neon.tracker.v1)
// =============================================================================
// Builds the on-screen quest list, compass strip and minimap from
// TriggerGraph flags: each tracked quest watches a flag, shows its current
// step title/objective, and drops markers (quest-givers, goals, pickups) on
// the compass and minimap. `hud_state()` evaluates the whole HUD for a flag
// set + player position. Mirrors crates/neon-core/src/tracker.rs.
// =============================================================================
#pragma once

#include "core/types.h"
#include "serialization/json.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace neon {
namespace ui {

using FlagMap = std::unordered_map<std::string, std::string>;

struct TrackerStep {
    std::string id;
    std::string title;
    std::string objective;
    std::string flag; // flag set when this step is current (empty = first step)

    json::Value to_json() const;
    static TrackerStep from_json(const json::Value& value);
};

struct TrackerQuest {
    std::string id;
    std::string title;
    std::string flag;                 // flag that marks this quest active
    std::string active_value = "active"; // `true` also works for bool quests
    std::string color;
    std::vector<TrackerStep> steps;

    bool is_active(const FlagMap& flags) const;
    const TrackerStep* current_step(const FlagMap& flags) const;
    json::Value to_json() const;
    static TrackerQuest from_json(const json::Value& value);
};

struct TrackerMarker {
    std::string id;
    std::string kind = "custom"; // giver|goal|pickup|custom
    std::string label;
    f32 position[3] = {0.0f, 0.0f, 0.0f}; // y ignored by compass/minimap
    std::string show_when_flag;
    std::string show_when_value; // empty = `true`
    std::string color;
    std::string glyph;

    bool is_visible(const FlagMap& flags) const;
    json::Value to_json() const;
    static TrackerMarker from_json(const json::Value& value);
};

class TrackerConfig {
public:
    std::string id = "tracker";
    bool show_quest_list = true;
    bool show_compass = true;
    bool show_minimap = true;
    f32 minimap_range = 80.0f; // meters covered by the minimap widget
    f32 minimap_size = 168.0f; // widget size in px
    usize max_quests = 5;
    std::string quest_list_color = "#ffd166";
    f32 quest_list_font_size = 14.0f;
    f32 compass_width = 420.0f; // px
    std::vector<TrackerQuest> quests;
    std::vector<TrackerMarker> markers;

    json::Value hud_state(const FlagMap& flags, const f32 player[3]) const;
    std::vector<std::string> validate() const;
    bool has_errors() const;
    json::Value to_json() const;
    bool from_json(const json::Value& value, std::string* error = nullptr);
    bool save(const std::string& path, std::string* error = nullptr) const;
    bool load(const std::string& path, std::string* error = nullptr);
    static TrackerConfig make_preset(const std::string& name);
};

} // namespace ui
} // namespace neon
