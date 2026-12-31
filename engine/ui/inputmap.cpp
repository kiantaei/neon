#include "ui/inputmap.h"

#include "core/platform/fs.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <unordered_map>

namespace neon {
namespace ui {

namespace {

std::string trim(const std::string& s) {
    usize a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    usize b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string lower(const std::string& s) {
    std::string out = s;
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

f32 clampf(f32 v, f32 lo, f32 hi) { return v < lo ? lo : (v > hi ? hi : v); }

} // namespace

// ---------------------------------------------------------------- ActionBinding

json::Value ActionBinding::to_json() const {
    json::Value o(json::Type::Object);
    o["action"] = json::Value(action);
    o["keyboard"] = json::Value(keyboard);
    o["gamepad_button"] = json::Value(gamepad_button);
    o["gamepad_axis"] = json::Value(gamepad_axis);
    o["touch_id"] = json::Value(touch_id);
    o["touch_kind"] = json::Value(touch_kind);
    o["touch_label"] = json::Value(touch_label);
    o["touch_position"] = json::Value(touch_position);
    o["sensitivity"] = json::Value(static_cast<double>(sensitivity));
    o["deadzone"] = json::Value(static_cast<double>(deadzone));
    return o;
}

ActionBinding ActionBinding::from_json(const json::Value& v) {
    ActionBinding b;
    if (!v.is_object()) return b;
    b.action = v["action"].as_string();
    b.keyboard = v["keyboard"].as_string();
    b.gamepad_button = v["gamepad_button"].as_string();
    b.gamepad_axis = v["gamepad_axis"].as_string();
    b.touch_id = v["touch_id"].as_string();
    const std::string tk = v["touch_kind"].as_string();
    b.touch_kind = tk.empty() ? "button" : tk;
    b.touch_label = v["touch_label"].as_string();
    b.touch_position = v["touch_position"].as_string();
    b.sensitivity = static_cast<f32>(v["sensitivity"].as_number(1.0));
    b.deadzone = static_cast<f32>(v["deadzone"].as_number(0.15));
    return b;
}

// ---------------------------------------------------------------- InputMap

bool InputMap::resolve(const std::string& device, const std::string& control, f32 axis_value, std::string& action_out) const {
    for (const auto& bind : bindings) {
        bool matched = false;
        if (device == "keyboard") {
            matched = !bind.keyboard.empty() && lower(bind.keyboard) == lower(control);
        } else if (device == "gamepad") {
            matched = (!bind.gamepad_button.empty() && lower(bind.gamepad_button) == lower(control)) ||
                      (!bind.gamepad_axis.empty() && lower(bind.gamepad_axis) == lower(control) &&
                       std::fabs(axis_value) >= std::max(bind.deadzone, 0.0f));
        } else if (device == "touch") {
            matched = !bind.touch_id.empty() && bind.touch_id == control;
        }
        if (matched) {
            action_out = bind.action;
            return true;
        }
    }
    return false;
}

f32 InputMap::axis_strength(const std::string& action, f32 raw) const {
    for (const auto& bind : bindings) {
        if (bind.action == action) {
            const f32 dz = clampf(bind.deadzone, 0.0f, 0.9f);
            const f32 a = std::fabs(raw);
            if (a <= dz) return 0.0f;
            const f32 scaled = (a - dz) / std::max(1.0f - dz, 1e-6f);
            const f32 sgn = (scaled > 0.0f ? 1.0f : -1.0f) * (raw > 0.0f ? 1.0f : (raw < 0.0f ? -1.0f : 0.0f));
            return sgn * scaled * std::max(bind.sensitivity, 0.0f);
        }
    }
    return raw;
}

json::Value InputMap::touch_controls_json() const {
    json::Value arr(json::Type::Array);
    if (!touch_enabled) return arr;
    for (const auto& b : bindings) {
        if (trim(b.touch_id).empty()) continue;
        json::Value o(json::Type::Object);
        o["action"] = json::Value(b.action);
        o["touch_id"] = json::Value(b.touch_id);
        o["touch_kind"] = json::Value(b.touch_kind);
        o["touch_label"] = json::Value(trim(b.touch_label).empty() ? b.action : b.touch_label);
        o["touch_position"] = json::Value(b.touch_position);
        o["size"] = json::Value(static_cast<double>(b.touch_kind == "joystick" ? joystick_radius * 2.0f : touch_button_size));
        o["opacity"] = json::Value(static_cast<double>(touch_opacity));
        arr.push_back(std::move(o));
    }
    return arr;
}

std::vector<std::string> InputMap::validate() const {
    std::vector<std::string> issues;
    std::unordered_map<std::string, std::string> seen_keys;
    for (const auto& bind : bindings) {
        if (trim(bind.action).empty()) {
            issues.push_back("error: binding with empty action");
            continue;
        }
        if (!trim(bind.keyboard).empty()) {
            const std::string key = lower(trim(bind.keyboard));
            const auto it = seen_keys.find(key);
            if (it != seen_keys.end()) {
                issues.push_back("warning: key '" + bind.keyboard + "' bound to both '" + it->second + "' and '" + bind.action + "'");
            } else {
                seen_keys[key] = bind.action;
            }
        }
        if (trim(bind.keyboard).empty() && trim(bind.gamepad_button).empty() && trim(bind.touch_id).empty()) {
            issues.push_back("warning: action '" + bind.action + "' has no inputs bound");
        }
    }
    return issues;
}

bool InputMap::has_errors() const {
    for (const auto& i : validate()) {
        if (i.rfind("error:", 0) == 0) return true;
    }
    return false;
}

json::Value InputMap::to_json() const {
    json::Value o(json::Type::Object);
    o["format"] = json::Value("neon.input.v1");
    o["id"] = json::Value(id);
    o["touch_enabled"] = json::Value(touch_enabled);
    o["joystick_radius"] = json::Value(static_cast<double>(joystick_radius));
    o["touch_button_size"] = json::Value(static_cast<double>(touch_button_size));
    o["touch_opacity"] = json::Value(static_cast<double>(touch_opacity));
    o["gamepad_prompts"] = json::Value(gamepad_prompts);
    json::Value arr(json::Type::Array);
    for (const auto& b : bindings) arr.push_back(b.to_json());
    o["bindings"] = std::move(arr);
    return o;
}

bool InputMap::from_json(const json::Value& v, std::string* error) {
    if (!v.is_object()) {
        if (error) *error = "input map JSON must be an object";
        return false;
    }
    InputMap d;
    id = v["id"].as_string(d.id);
    touch_enabled = v["touch_enabled"].as_bool(true);
    joystick_radius = static_cast<f32>(v["joystick_radius"].as_number(d.joystick_radius));
    touch_button_size = static_cast<f32>(v["touch_button_size"].as_number(d.touch_button_size));
    touch_opacity = static_cast<f32>(v["touch_opacity"].as_number(d.touch_opacity));
    gamepad_prompts = v["gamepad_prompts"].as_bool(true);
    bindings.clear();
    const auto& arr = v["bindings"];
    if (arr.is_array()) {
        for (usize i = 0; i < arr.size(); ++i) bindings.push_back(ActionBinding::from_json(arr[i]));
    }
    return true;
}

bool InputMap::save(const std::string& path, std::string* error) const {
    if (!fs::write_file(path, json::stringify(to_json(), 2) + "\n")) {
        if (error) *error = "could not write input map to '" + path + "'";
        return false;
    }
    return true;
}

bool InputMap::load(const std::string& path, std::string* error) {
    std::string text;
    if (!fs::read_file(path, text)) {
        if (error) *error = "could not read input map from '" + path + "'";
        return false;
    }
    return from_json(json::parse(text), error);
}

InputMap InputMap::make_preset() {
    InputMap m;
    auto mk = [](const char* action, const char* kb, const char* pad, const char* axis,
                 const char* touch, const char* kind, const char* label, const char* pos) {
        ActionBinding b;
        b.action = action; b.keyboard = kb; b.gamepad_button = pad; b.gamepad_axis = axis;
        b.touch_id = touch; b.touch_kind = kind; b.touch_label = label; b.touch_position = pos;
        b.sensitivity = 1.0f; b.deadzone = 0.15f;
        return b;
    };
    m.bindings = {
        mk("move", "W", "", "left_stick_y", "stick_move", "joystick", "Move", "bottom-left"),
        mk("strafe", "A", "", "left_stick_x", "", "joystick", "", "bottom-left"),
        mk("jump", "Space", "south", "", "btn_jump", "button", "Jump", "bottom-right"),
        mk("interact", "E", "east", "", "btn_interact", "button", "Talk", "bottom-right"),
        mk("attack", "Mouse0", "west", "", "btn_attack", "button", "Attack", "bottom-right"),
        mk("sprint", "Shift", "left_stick_click", "", "", "button", "", "bottom-right"),
        mk("pause", "Escape", "start", "", "btn_pause", "button", "II", "top-right"),
    };
    return m;
}

} // namespace ui
} // namespace neon
