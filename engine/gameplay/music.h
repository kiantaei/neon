// =============================================================================
// NEON Engine - Adaptive Music Composer (neon.music.v1)
// =============================================================================
// Layered music that crossfades between exploration, dialogue and combat
// states, per scene. Layers are project audio files streamed by the engine
// audio backend (cheap on 8 GB systems) with per-layer volume, fade times,
// reverb send and tempo. `resolve()` returns the mix for a game state.
// Mirrors crates/neon-core/src/music.rs.
// =============================================================================
#pragma once
#include "core/types.h"
#include "serialization/json.h"
#include <string>
#include <vector>
namespace neon {
namespace gameplay {

struct MusicLayer {
    std::string id;
    std::string sound;
    double volume = 0.8;
    double fade_in = 2.0;
    double fade_out = 2.0;
    double reverb = 0.25;
    double tempo = 1.0;
    bool loop_track = true;
    json::Value to_json() const;
    static MusicLayer from_json(const json::Value& value);
};

struct StateMix {
    std::string state; // exploration|dialogue|combat|boss|menu|victory
    std::vector<std::string> layers;
    double crossfade = 2.0;
    std::string scene; // empty = all scenes
    json::Value to_json() const;
    static StateMix from_json(const json::Value& value);
};

struct MusicConfig {
    std::string id = "music";
    std::vector<MusicLayer> layers;
    std::vector<StateMix> mixes;
    double master_volume = 0.85;
    std::string stream_mode = "stream"; // stream|preload
    bool stop_when_idle = true;
    bool combat_on_damage = true;
    double exploration_on_calm_seconds = 8.0;

    const MusicLayer* layer(const std::string& lid) const;
    std::vector<std::string> validate() const;
    bool has_errors() const;
    json::Value resolve(const std::string& state, const std::string& scene) const;
    json::Value to_json() const;
    bool from_json(const json::Value& value, std::string* error = nullptr);
    bool save(const std::string& path) const;
    bool load(const std::string& path, std::string* error = nullptr);
    static MusicConfig make_preset(const std::string& name);
};

} // namespace gameplay
} // namespace neon
