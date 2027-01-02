// =============================================================================
// NEON Engine - Player Character Creator (neon.characters.v1)
// =============================================================================
// Sliders for body, face, hair, skin, outfit, tattoos, scars, and
// accessories. Characters save as presets in logic/characters.json, you
// switch the active player instantly, and the SAME character is used
// everywhere: gameplay appearance (appearance_json() matches the shared NPC
// appearance shape), dialogue speaker/portrait (resolve_speaker()), and
// cutscene close-ups (portrait_prompt() + closeup_offset).
//
// The Creator itself is pure data — no per-frame work, so it costs nothing
// on weak PCs. It writes the same flags dialogue/quests use (player_name,
// player_character_<id>, player_body_type, ...), so TriggerGraph reacts to
// the player character for free. Mirrors crates/neon-core/src/characters.rs.
// =============================================================================
#pragma once
#include "core/types.h"
#include "core/math/vec.h"
#include "serialization/json.h"
#include <string>
#include <unordered_map>
#include <vector>

namespace neon {
namespace characters {

using FlagMap = std::unordered_map<std::string, std::string>;

struct CharacterConfig {
    std::string id = "hero";
    std::string name = "Hero";
    std::string dialogue_name;    // empty = name
    std::string portrait_asset;   // optional dialogue/cutscene portrait path
    f32 voice_pitch = 1.0f;       // 0.5..2.0
    math::Vec3 closeup_offset{0.0f, 0.1f, 1.6f}; // cutscene close-up framing
    // Body
    std::string body_type = "average"; // slender|average|athletic|robust|tiny
    f32 height = 1.0f;                 // 0.7..1.4
    f32 build = 0.5f;                  // 0..1 slim..heavy
    f32 shoulder_width = 1.0f;         // 0.5..1.6
    f32 hip_width = 1.0f;              // 0.5..1.6
    f32 muscle = 0.4f;                 // 0..1
    f32 posture = 0.7f;                // 0..1 slouched..upright
    // Face
    std::string face_shape = "oval";   // oval|square|round|heart|long
    f32 head_scale = 1.0f;             // 0.7..1.4
    f32 jaw_width = 0.5f;
    f32 cheekbones = 0.5f;
    f32 brow = 0.5f;
    f32 nose_size = 0.5f;
    f32 eye_size = 0.5f;
    f32 eye_spacing = 0.5f;
    f32 chin = 0.5f;
    f32 ears = 0.5f;
    f32 forehead = 0.5f;
    // Skin
    math::Vec3 skin_tone{0.85f, 0.65f, 0.5f};
    f32 skin_roughness = 0.6f;
    f32 freckles = 0.0f;
    f32 blush = 0.1f;
    f32 wrinkles = 0.0f;
    f32 dirt = 0.0f;
    f32 tan = 0.0f;
    // Hair
    std::string hair_style = "short"; // bald|short|buzz|long|ponytail|bun|mohawk|bob|spiky|curly|braids
    math::Vec3 hair_color{0.25f, 0.15f, 0.08f};
    f32 hair_length = 0.4f;
    f32 hair_thickness = 0.6f;
    std::string facial_hair = "none"; // none|stubble|beard|mustache|goatee
    math::Vec3 facial_hair_color{0.25f, 0.15f, 0.08f};
    // Outfit
    std::string outfit_style = "casual"; // casual|armor|robe|uniform|suit|sporty|fantasy|scifi|custom
    math::Vec3 primary_color{0.3f, 0.45f, 0.8f};
    math::Vec3 secondary_color{0.2f, 0.2f, 0.25f};
    math::Vec3 accent_color{0.9f, 0.8f, 0.3f};
    std::string outfit_pattern = "solid"; // solid|striped|checked|camo|trim
    // Tattoos
    std::string tattoo_style = "none"; // none|tribal|flame|dragon|symbol|band
    math::Vec3 tattoo_color{0.1f, 0.1f, 0.1f};
    f32 tattoo_opacity = 0.8f;
    std::string tattoo_side = "both"; // left|right|both
    // Scars
    std::string scar_style = "none"; // none|cheek|brow|chin|multiple
    f32 scar_opacity = 0.7f;
    // Accessories
    std::string accessory = "none"; // none|glasses|hat|cap|helmet|earrings|necklace|scarf|hood|backpack|visor|halo|crown
    math::Vec3 accessory_color{0.6f, 0.5f, 0.3f};

    std::string display_name() const;
    bool is_player_speaker(const std::string& speaker) const;
    json::Value appearance_json() const; // shared NPC appearance shape
    json::Value morph_params() const;    // named 0..1 sliders for the renderer
    std::string describe() const;
    std::string portrait_prompt() const;
    void write_flags(FlagMap& flags) const;
    void clamp_all();

    json::Value to_json() const;
    static CharacterConfig from_json(const json::Value& value);
    static CharacterConfig make_preset(const std::string& name);
    static std::vector<CharacterConfig> presets();
};

struct CharacterCollection {
    std::string id = "characters";
    std::string active_id;
    std::vector<CharacterConfig> characters;

    const CharacterConfig* character(const std::string& cid) const;
    const CharacterConfig* active() const;
    bool set_active(const std::string& cid); // instant switch
    // Player character for a dialogue/cutscene speaker name, or nullptr
    // when the speaker is an NPC (keep the original name).
    const CharacterConfig* resolve_speaker(const std::string& speaker) const;
    std::vector<std::string> validate() const;
    bool has_errors() const;

    json::Value to_json() const;
    bool from_json(const json::Value& value, std::string* error = nullptr);
    bool save(const std::string& path) const;
    bool load(const std::string& path, std::string* error = nullptr);
    static std::vector<CharacterConfig> presets();
    static CharacterConfig preset(const std::string& name);
};

} // namespace characters
} // namespace neon
