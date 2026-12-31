// =============================================================================
// NEON Engine - Subtitles & language system (neon.lang.v1)
// =============================================================================
// Every dialogue/cutscene line can carry a subtitle key; language packs map
// keys to translated text. Switching language at runtime re-renders all game
// text with zero code changes. Subtitle styling (font size/color/background/
// position) lives here too. Mirrors crates/neon-core/src/language.rs.
// =============================================================================
#pragma once

#include "core/types.h"
#include "serialization/json.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace neon {
namespace ui {

struct SubtitleStyle {
    f32 font_size = 20.0f;
    std::string color = "#ffffff";
    std::string background = "#000000";
    std::string position = "bottom"; // bottom|top|center
    f32 background_alpha = 0.65f;
    bool bold = true;

    json::Value to_json() const;
    static SubtitleStyle from_json(const json::Value* value);
};

struct LanguagePack {
    std::string code;
    std::string name;
    std::string native_name;
    bool rtl = false;
    std::unordered_map<std::string, std::string> strings;

    const std::string* get(const std::string& key) const;
    json::Value to_json() const;
    static LanguagePack from_json(const json::Value& value);
};

class LanguageSystem {
public:
    std::string current = "en";
    std::string fallback = "en";
    bool subtitles_enabled = true;
    SubtitleStyle style;
    std::vector<LanguagePack> packs;

    const LanguagePack* pack(const std::string& code) const;
    LanguagePack* pack(const std::string& code);
    bool set_language(const std::string& code);
    std::string text(const std::string& key) const;
    bool subtitle_for(const std::string& key, const std::string& fallback_text, json::Value& out) const;
    std::vector<std::string> missing_keys(const std::string& code) const;
    std::vector<std::string> validate() const;
    bool has_errors() const;
    json::Value to_json() const;
    bool from_json(const json::Value& value, std::string* error = nullptr);
    bool save(const std::string& path, std::string* error = nullptr) const;
    bool load(const std::string& path, std::string* error = nullptr);
    static LanguageSystem make_preset();
};

} // namespace ui
} // namespace neon
