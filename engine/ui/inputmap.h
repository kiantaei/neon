// =============================================================================
// NEON Engine - Gamepad & touch control editor model (neon.input.v1)
// =============================================================================
// Remappable actions across keyboard, gamepad (buttons + analog axes with
// deadzone/sensitivity) and on-screen touch controls (buttons, joystick,
// dpad). `resolve()` turns a raw device event into an action name so the IDE
// test pad and the runtime agree exactly. Mirrors
// crates/neon-core/src/inputmap.rs.
// =============================================================================
#pragma once

#include "core/types.h"
#include "serialization/json.h"

#include <string>
#include <vector>

namespace neon {
namespace ui {

struct ActionBinding {
    std::string action;
    std::string keyboard;
    std::string gamepad_button;
    std::string gamepad_axis;
    std::string touch_id;
    std::string touch_kind = "button"; // button|joystick|dpad
    std::string touch_label;
    std::string touch_position; // bottom-left|bottom-right|top-right|...
    f32 sensitivity = 1.0f;
    f32 deadzone = 0.15f;

    json::Value to_json() const;
    static ActionBinding from_json(const json::Value& value);
};

class InputMap {
public:
    std::string id = "controls";
    bool touch_enabled = true;
    f32 joystick_radius = 64.0f;
    f32 touch_button_size = 56.0f;
    f32 touch_opacity = 0.75f;
    bool gamepad_prompts = true;
    std::vector<ActionBinding> bindings;

    bool resolve(const std::string& device, const std::string& control, f32 axis_value, std::string& action_out) const;
    f32 axis_strength(const std::string& action, f32 raw) const;
    json::Value touch_controls_json() const;
    std::vector<std::string> validate() const;
    bool has_errors() const;
    json::Value to_json() const;
    bool from_json(const json::Value& value, std::string* error = nullptr);
    bool save(const std::string& path, std::string* error = nullptr) const;
    bool load(const std::string& path, std::string* error = nullptr);
    static InputMap make_preset();
};

} // namespace ui
} // namespace neon
