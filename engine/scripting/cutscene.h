// =============================================================================
// NEON Engine - Cinematic Cutscene timeline (neon.cutscene.v1)
// =============================================================================
// A cutscene is a timeline of clips: camera moves (position + look-at
// keyframes), letterbox bar animations, character close-ups, dialogue lines
// (reusing dialogue sounds), fades and title cards. `sample(t)` evaluates the
// whole timeline at any time so the IDE preview and the runtime agree exactly.
// Mirrors crates/neon-core/src/cutscene.rs.
// =============================================================================
#pragma once

#include "core/types.h"
#include "serialization/json.h"

#include <string>
#include <vector>

namespace neon {
namespace scripting {

struct CameraKey {
    f32 time = 0.0f;
    f32 position[3] = {0.0f, 2.0f, 6.0f};
    f32 look_at[3] = {0.0f, 1.0f, 0.0f};
    f32 fov = 55.0f;

    json::Value to_json() const;
    static CameraKey from_json(const json::Value& value);
};

struct CutsceneClip {
    std::string id;
    std::string kind = "camera"; // camera|letterbox|closeup|dialogue|fade|title
    f32 start = 0.0f;
    f32 duration = 3.0f;
    std::vector<CameraKey> camera_keys;
    std::string actor;           // closeup/dialogue focus actor
    f32 offset[3] = {0.0f, 0.0f, 0.0f};
    std::string text;            // dialogue line
    std::string speaker;         // dialogue speaker
    std::string sound;           // dialogue sound (empty = none)
    std::string subtitle_key;    // language-pack key (empty = none)
    f32 letterbox = 0.12f;       // bar height 0..1
    f32 fade_alpha = 0.0f;       // fade overlay alpha 0..1
    std::string title;           // title-card text

    f32 end() const { return start + (duration > 0.0f ? duration : 0.0f); }
    json::Value to_json() const;
    static CutsceneClip from_json(const json::Value& value);
};

struct CutsceneSample {
    f32 time = 0.0f;
    f32 camera_position[3] = {0.0f, 2.0f, 6.0f};
    f32 camera_look_at[3] = {0.0f, 1.0f, 0.0f};
    f32 fov = 55.0f;
    f32 letterbox = 0.0f;
    f32 fade_alpha = 0.0f;
    std::string active_clip;
    std::string active_kind;
    std::string dialogue_text;
    std::string dialogue_speaker;
    std::string dialogue_sound;
    std::string title;
};

class Cutscene {
public:
    std::string id = "intro";
    std::string title = "Intro";
    f32 duration = 0.0f; // 0 = auto (end of last clip)
    bool skippable = true;
    std::string skip_label = "Skip";
    std::string skip_position = "bottom-right";
    f32 fade_in = 0.5f;
    f32 fade_out = 0.5f;
    std::vector<CutsceneClip> clips;

    f32 total_duration() const;
    std::vector<std::string> validate() const;
    bool has_errors() const;
    CutsceneSample sample(f32 t) const;
    json::Value sample_json(f32 t) const;
    json::Value to_json() const;
    bool from_json(const json::Value& value, std::string* error = nullptr);
    bool save(const std::string& path, std::string* error = nullptr) const;
    bool load(const std::string& path, std::string* error = nullptr);
    static Cutscene make_preset(const std::string& name);
};

} // namespace scripting
} // namespace neon
