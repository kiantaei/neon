#include "characters/character_creator.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace neon {
namespace characters {
namespace {

f32 clampf(f32 v, f32 lo, f32 hi) { return v < lo ? lo : (v > hi ? hi : v); }
f32 clamp01(f32 v) { return clampf(v, 0.0f, 1.0f); }

f32 fnum(const json::Value& v, f32 def) {
    return v.is_number() ? static_cast<f32>(v.as_number(def)) : def;
}
f32 f01(const json::Value& v, f32 def) { return clamp01(fnum(v, def)); }

math::Vec3 color_from(const json::Value& v, const math::Vec3& def) {
    if (!v.is_array() || v.size() < 3) return def;
    return math::Vec3(clamp01(static_cast<f32>(v[0].as_number(def.x))),
                      clamp01(static_cast<f32>(v[1].as_number(def.y))),
                      clamp01(static_cast<f32>(v[2].as_number(def.z))));
}
json::Value color_json(const math::Vec3& c) {
    json::Value a(json::Type::Array);
    a.push_back(json::Value(static_cast<double>(clamp01(c.x))));
    a.push_back(json::Value(static_cast<double>(clamp01(c.y))));
    a.push_back(json::Value(static_cast<double>(clamp01(c.z))));
    return a;
}

std::string lower_trim(const std::string& s) {
    std::string out;
    for (char ch : s) {
        if (!std::isspace(static_cast<unsigned char>(ch)))
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

bool read_file(const std::string& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return true;
}

bool write_file(const std::string& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << text;
    return static_cast<bool>(out);
}

} // namespace

// ------------------------------------------------------------ CharacterConfig

std::string CharacterConfig::display_name() const {
    return dialogue_name.empty() ? name : dialogue_name;
}

bool CharacterConfig::is_player_speaker(const std::string& speaker) const {
    const std::string s = lower_trim(speaker);
    if (s.empty()) return false;
    return s == "player" || s == "you" || s == lower_trim(id) ||
           s == lower_trim(name) || s == lower_trim(display_name());
}

void CharacterConfig::clamp_all() {
    voice_pitch = clampf(voice_pitch, 0.5f, 2.0f);
    height = clampf(height, 0.7f, 1.4f);
    build = clamp01(build);
    shoulder_width = clampf(shoulder_width, 0.5f, 1.6f);
    hip_width = clampf(hip_width, 0.5f, 1.6f);
    muscle = clamp01(muscle);
    posture = clamp01(posture);
    head_scale = clampf(head_scale, 0.7f, 1.4f);
    jaw_width = clamp01(jaw_width);
    cheekbones = clamp01(cheekbones);
    brow = clamp01(brow);
    nose_size = clamp01(nose_size);
    eye_size = clamp01(eye_size);
    eye_spacing = clamp01(eye_spacing);
    chin = clamp01(chin);
    ears = clamp01(ears);
    forehead = clamp01(forehead);
    skin_tone = math::Vec3(clamp01(skin_tone.x), clamp01(skin_tone.y), clamp01(skin_tone.z));
    skin_roughness = clamp01(skin_roughness);
    freckles = clamp01(freckles);
    blush = clamp01(blush);
    wrinkles = clamp01(wrinkles);
    dirt = clamp01(dirt);
    tan = clamp01(tan);
    hair_color = math::Vec3(clamp01(hair_color.x), clamp01(hair_color.y), clamp01(hair_color.z));
    hair_length = clamp01(hair_length);
    hair_thickness = clamp01(hair_thickness);
    facial_hair_color = math::Vec3(clamp01(facial_hair_color.x), clamp01(facial_hair_color.y),
                                   clamp01(facial_hair_color.z));
    primary_color = math::Vec3(clamp01(primary_color.x), clamp01(primary_color.y), clamp01(primary_color.z));
    secondary_color = math::Vec3(clamp01(secondary_color.x), clamp01(secondary_color.y), clamp01(secondary_color.z));
    accent_color = math::Vec3(clamp01(accent_color.x), clamp01(accent_color.y), clamp01(accent_color.z));
    tattoo_color = math::Vec3(clamp01(tattoo_color.x), clamp01(tattoo_color.y), clamp01(tattoo_color.z));
    tattoo_opacity = clamp01(tattoo_opacity);
    scar_opacity = clamp01(scar_opacity);
    accessory_color = math::Vec3(clamp01(accessory_color.x), clamp01(accessory_color.y), clamp01(accessory_color.z));
    if (id.empty()) id = "hero";
    if (name.empty()) name = "Hero";
}

json::Value CharacterConfig::appearance_json() const {
    json::Value o(json::Type::Object);
    o["body_type"] = json::Value(body_type);
    o["height"] = json::Value(static_cast<double>(height));
    o["head_scale"] = json::Value(static_cast<double>(head_scale));
    o["shoulder_width"] = json::Value(static_cast<double>(shoulder_width));
    o["primary_color"] = color_json(primary_color);
    o["secondary_color"] = color_json(secondary_color);
    o["accent_color"] = color_json(accent_color);
    o["accessory"] = json::Value(accessory);
    o["weapon"] = json::Value("none");
    return o;
}

json::Value CharacterConfig::morph_params() const {
    json::Value o(json::Type::Object);
    auto put = [&o](const char* k, f32 v) { o[k] = json::Value(static_cast<double>(v)); };
    put("build", build);
    put("hip_width", hip_width);
    put("muscle", muscle);
    put("posture", posture);
    put("jaw_width", jaw_width);
    put("cheekbones", cheekbones);
    put("brow", brow);
    put("nose_size", nose_size);
    put("eye_size", eye_size);
    put("eye_spacing", eye_spacing);
    put("chin", chin);
    put("ears", ears);
    put("forehead", forehead);
    put("skin_roughness", skin_roughness);
    put("freckles", freckles);
    put("blush", blush);
    put("wrinkles", wrinkles);
    put("dirt", dirt);
    put("tan", tan);
    put("hair_length", hair_length);
    put("hair_thickness", hair_thickness);
    put("tattoo_opacity", tattoo_opacity);
    put("scar_opacity", scar_opacity);
    put("voice_pitch", voice_pitch);
    return o;
}

std::string CharacterConfig::describe() const {
    std::string out = body_type + " " + outfit_style + " " + name;
    if (hair_style != "bald" && hair_style != "none") out += ", " + hair_style + " hair";
    if (facial_hair != "none") out += ", " + facial_hair + " facial hair";
    if (tattoo_style != "none") out += ", " + tattoo_style + " tattoo";
    if (scar_style != "none") out += ", scar (" + scar_style + ")";
    if (accessory != "none") out += ", wearing " + accessory;
    return out;
}

std::string CharacterConfig::portrait_prompt() const {
    char buf[512];
    std::snprintf(buf, sizeof(buf),
                  "portrait of %s, %s body, %s face, %s hair, %s outfit, skin tone (%.2f,%.2f,%.2f)",
                  display_name().c_str(), body_type.c_str(), face_shape.c_str(), hair_style.c_str(),
                  outfit_style.c_str(), static_cast<double>(skin_tone.x),
                  static_cast<double>(skin_tone.y), static_cast<double>(skin_tone.z));
    std::string out = buf;
    if (accessory != "none") out += ", wearing " + accessory;
    return out;
}

void CharacterConfig::write_flags(FlagMap& flags) const {
    flags["player_name"] = display_name();
    flags["player_character_" + id] = "true";
    flags["player_body_type"] = body_type;
    flags["player_outfit"] = outfit_style;
    flags["player_hair"] = hair_style;
    flags["player_accessory"] = accessory;
}

json::Value CharacterConfig::to_json() const {
    json::Value o(json::Type::Object);
    auto put = [&o](const char* k, const std::string& v) { o[k] = json::Value(v); };
    auto putf = [&o](const char* k, f32 v) { o[k] = json::Value(static_cast<double>(v)); };
    put("id", id);
    put("name", name);
    put("dialogue_name", dialogue_name);
    put("portrait_asset", portrait_asset);
    putf("voice_pitch", voice_pitch);
    {
        json::Value a(json::Type::Array);
        a.push_back(json::Value(static_cast<double>(closeup_offset.x)));
        a.push_back(json::Value(static_cast<double>(closeup_offset.y)));
        a.push_back(json::Value(static_cast<double>(closeup_offset.z)));
        o["closeup_offset"] = a;
    }
    put("body_type", body_type);
    putf("height", height);
    putf("build", build);
    putf("shoulder_width", shoulder_width);
    putf("hip_width", hip_width);
    putf("muscle", muscle);
    putf("posture", posture);
    put("face_shape", face_shape);
    putf("head_scale", head_scale);
    putf("jaw_width", jaw_width);
    putf("cheekbones", cheekbones);
    putf("brow", brow);
    putf("nose_size", nose_size);
    putf("eye_size", eye_size);
    putf("eye_spacing", eye_spacing);
    putf("chin", chin);
    putf("ears", ears);
    putf("forehead", forehead);
    o["skin_tone"] = color_json(skin_tone);
    putf("skin_roughness", skin_roughness);
    putf("freckles", freckles);
    putf("blush", blush);
    putf("wrinkles", wrinkles);
    putf("dirt", dirt);
    putf("tan", tan);
    put("hair_style", hair_style);
    o["hair_color"] = color_json(hair_color);
    putf("hair_length", hair_length);
    putf("hair_thickness", hair_thickness);
    put("facial_hair", facial_hair);
    o["facial_hair_color"] = color_json(facial_hair_color);
    put("outfit_style", outfit_style);
    o["primary_color"] = color_json(primary_color);
    o["secondary_color"] = color_json(secondary_color);
    o["accent_color"] = color_json(accent_color);
    put("outfit_pattern", outfit_pattern);
    put("tattoo_style", tattoo_style);
    o["tattoo_color"] = color_json(tattoo_color);
    putf("tattoo_opacity", tattoo_opacity);
    put("tattoo_side", tattoo_side);
    put("scar_style", scar_style);
    putf("scar_opacity", scar_opacity);
    put("accessory", accessory);
    o["accessory_color"] = color_json(accessory_color);
    return o;
}

CharacterConfig CharacterConfig::from_json(const json::Value& v) {
    CharacterConfig c;
    if (!v.is_object()) return c;
    auto str = [&v](const char* k, const std::string& def) {
        const std::string s = v[k].as_string();
        return s.empty() && !v.contains(k) ? def : s;
    };
    c.id = str("id", c.id);
    c.name = str("name", c.name);
    c.dialogue_name = v["dialogue_name"].as_string();
    c.portrait_asset = v["portrait_asset"].as_string();
    c.voice_pitch = fnum(v["voice_pitch"], 1.0f);
    {
        const auto& a = v["closeup_offset"];
        if (a.is_array() && a.size() >= 3)
            c.closeup_offset = math::Vec3(static_cast<f32>(a[0].as_number()),
                                          static_cast<f32>(a[1].as_number(0.1)),
                                          static_cast<f32>(a[2].as_number(1.6)));
    }
    c.body_type = str("body_type", c.body_type);
    c.height = fnum(v["height"], 1.0f);
    c.build = f01(v["build"], c.build);
    c.shoulder_width = fnum(v["shoulder_width"], 1.0f);
    c.hip_width = fnum(v["hip_width"], 1.0f);
    c.muscle = f01(v["muscle"], c.muscle);
    c.posture = f01(v["posture"], c.posture);
    c.face_shape = str("face_shape", c.face_shape);
    c.head_scale = fnum(v["head_scale"], 1.0f);
    c.jaw_width = f01(v["jaw_width"], c.jaw_width);
    c.cheekbones = f01(v["cheekbones"], c.cheekbones);
    c.brow = f01(v["brow"], c.brow);
    c.nose_size = f01(v["nose_size"], c.nose_size);
    c.eye_size = f01(v["eye_size"], c.eye_size);
    c.eye_spacing = f01(v["eye_spacing"], c.eye_spacing);
    c.chin = f01(v["chin"], c.chin);
    c.ears = f01(v["ears"], c.ears);
    c.forehead = f01(v["forehead"], c.forehead);
    c.skin_tone = color_from(v["skin_tone"], c.skin_tone);
    c.skin_roughness = f01(v["skin_roughness"], c.skin_roughness);
    c.freckles = f01(v["freckles"], c.freckles);
    c.blush = f01(v["blush"], c.blush);
    c.wrinkles = f01(v["wrinkles"], c.wrinkles);
    c.dirt = f01(v["dirt"], c.dirt);
    c.tan = f01(v["tan"], c.tan);
    c.hair_style = str("hair_style", c.hair_style);
    c.hair_color = color_from(v["hair_color"], c.hair_color);
    c.hair_length = f01(v["hair_length"], c.hair_length);
    c.hair_thickness = f01(v["hair_thickness"], c.hair_thickness);
    c.facial_hair = str("facial_hair", c.facial_hair);
    c.facial_hair_color = color_from(v["facial_hair_color"], c.facial_hair_color);
    c.outfit_style = str("outfit_style", c.outfit_style);
    c.primary_color = color_from(v["primary_color"], c.primary_color);
    c.secondary_color = color_from(v["secondary_color"], c.secondary_color);
    c.accent_color = color_from(v["accent_color"], c.accent_color);
    c.outfit_pattern = str("outfit_pattern", c.outfit_pattern);
    c.tattoo_style = str("tattoo_style", c.tattoo_style);
    c.tattoo_color = color_from(v["tattoo_color"], c.tattoo_color);
    c.tattoo_opacity = f01(v["tattoo_opacity"], c.tattoo_opacity);
    c.tattoo_side = str("tattoo_side", c.tattoo_side);
    c.scar_style = str("scar_style", c.scar_style);
    c.scar_opacity = f01(v["scar_opacity"], c.scar_opacity);
    c.accessory = str("accessory", c.accessory);
    c.accessory_color = color_from(v["accessory_color"], c.accessory_color);
    c.clamp_all();
    return c;
}

CharacterConfig CharacterConfig::make_preset(const std::string& name) {
    CharacterConfig c;
    c.id = name;
    c.name = name;
    return c;
}

CharacterConfig CharacterCollection::preset(const std::string& name) {
    CharacterConfig c = CharacterConfig::make_preset(name);
    if (name == "mage") {
        c.name = "Mage";
        c.body_type = "slender";
        c.face_shape = "heart";
        c.hair_style = "bun";
        c.hair_color = math::Vec3(0.1f, 0.08f, 0.2f);
        c.outfit_style = "robe";
        c.primary_color = math::Vec3(0.35f, 0.2f, 0.6f);
        c.secondary_color = math::Vec3(0.2f, 0.15f, 0.35f);
        c.accent_color = math::Vec3(0.9f, 0.85f, 0.4f);
        c.tattoo_style = "symbol";
        c.tattoo_color = math::Vec3(0.6f, 0.5f, 0.9f);
        c.accessory = "necklace";
        c.skin_tone = math::Vec3(0.92f, 0.75f, 0.62f);
    } else if (name == "rogue") {
        c.name = "Rogue";
        c.hair_style = "mohawk";
        c.hair_color = math::Vec3(0.7f, 0.15f, 0.1f);
        c.outfit_pattern = "camo";
        c.primary_color = math::Vec3(0.15f, 0.18f, 0.12f);
        c.secondary_color = math::Vec3(0.1f, 0.1f, 0.1f);
        c.accent_color = math::Vec3(0.8f, 0.6f, 0.2f);
        c.accessory = "hood";
        c.scar_style = "brow";
        c.tattoo_style = "band";
        c.tattoo_side = "left";
    } else if (name == "captain") {
        c.name = "Captain";
        c.body_type = "robust";
        c.height = 1.08f;
        c.build = 0.75f;
        c.muscle = 0.65f;
        c.face_shape = "square";
        c.hair_style = "buzz";
        c.hair_color = math::Vec3(0.45f, 0.45f, 0.45f);
        c.facial_hair = "beard";
        c.facial_hair_color = math::Vec3(0.4f, 0.4f, 0.4f);
        c.outfit_style = "uniform";
        c.primary_color = math::Vec3(0.15f, 0.25f, 0.5f);
        c.secondary_color = math::Vec3(0.12f, 0.12f, 0.18f);
        c.accent_color = math::Vec3(0.9f, 0.75f, 0.25f);
        c.accessory = "cap";
        c.wrinkles = 0.25f;
    } else if (name == "android") {
        c.name = "Android";
        c.body_type = "athletic";
        c.hair_style = "bald";
        c.skin_tone = math::Vec3(0.75f, 0.78f, 0.82f);
        c.skin_roughness = 0.35f;
        c.outfit_style = "scifi";
        c.primary_color = math::Vec3(0.55f, 0.6f, 0.65f);
        c.secondary_color = math::Vec3(0.2f, 0.22f, 0.28f);
        c.accent_color = math::Vec3(0.3f, 0.9f, 1.0f);
        c.accessory = "visor";
        c.accessory_color = math::Vec3(0.3f, 0.9f, 1.0f);
        c.muscle = 0.55f;
    } else { // knight (default)
        c.id = "knight";
        c.name = "Knight";
        c.body_type = "athletic";
        c.height = 1.05f;
        c.muscle = 0.7f;
        c.build = 0.6f;
        c.face_shape = "square";
        c.jaw_width = 0.65f;
        c.hair_style = "short";
        c.hair_color = math::Vec3(0.35f, 0.2f, 0.1f);
        c.outfit_style = "armor";
        c.primary_color = math::Vec3(0.55f, 0.58f, 0.62f);
        c.secondary_color = math::Vec3(0.3f, 0.32f, 0.38f);
        c.accent_color = math::Vec3(0.85f, 0.7f, 0.3f);
        c.outfit_pattern = "trim";
        c.scar_style = "cheek";
    }
    c.clamp_all();
    return c;
}

std::vector<CharacterConfig> CharacterConfig::presets() {
    return CharacterCollection::presets();
}

std::vector<CharacterConfig> CharacterCollection::presets() {
    return {preset("knight"), preset("mage"), preset("rogue"), preset("captain"), preset("android")};
}

// ---------------------------------------------------------- CharacterCollection

const CharacterConfig* CharacterCollection::character(const std::string& cid) const {
    for (const auto& c : characters)
        if (c.id == cid) return &c;
    return nullptr;
}

const CharacterConfig* CharacterCollection::active() const {
    if (const CharacterConfig* c = character(active_id)) return c;
    return characters.empty() ? nullptr : &characters.front();
}

bool CharacterCollection::set_active(const std::string& cid) {
    if (!character(cid)) return false;
    active_id = cid;
    return true;
}

const CharacterConfig* CharacterCollection::resolve_speaker(const std::string& speaker) const {
    const CharacterConfig* a = active();
    if (a && a->is_player_speaker(speaker)) return a;
    return nullptr;
}

std::vector<std::string> CharacterCollection::validate() const {
    std::vector<std::string> errors;
    for (usize i = 0; i < characters.size(); ++i) {
        const std::string& cid = characters[i].id;
        if (cid.empty()) errors.push_back("character with empty id");
        for (usize j = 0; j < i; ++j)
            if (characters[j].id == cid) errors.push_back("duplicate character id '" + cid + "'");
    }
    if (!active_id.empty() && !character(active_id))
        errors.push_back("active_id '" + active_id + "' is not a saved character");
    return errors;
}

bool CharacterCollection::has_errors() const { return !validate().empty(); }

json::Value CharacterCollection::to_json() const {
    json::Value o(json::Type::Object);
    o["format"] = json::Value("neon.characters.v1");
    o["id"] = json::Value(id);
    o["active_id"] = json::Value(active_id);
    json::Value arr(json::Type::Array);
    for (const auto& c : characters) arr.push_back(c.to_json());
    o["characters"] = arr;
    return o;
}

bool CharacterCollection::from_json(const json::Value& v, std::string* error) {
    if (!v.is_object()) {
        if (error) *error = "characters root must be a JSON object";
        return false;
    }
    id = v["id"].as_string("characters");
    if (id.empty()) id = "characters";
    active_id = v["active_id"].as_string();
    characters.clear();
    const auto& arr = v["characters"];
    if (arr.is_array()) {
        for (usize i = 0; i < arr.size(); ++i) characters.push_back(CharacterConfig::from_json(arr[i]));
    }
    return true;
}

bool CharacterCollection::save(const std::string& path) const {
    return write_file(path, json::stringify(to_json(), 2) + "\n");
}

bool CharacterCollection::load(const std::string& path, std::string* error) {
    std::string text;
    if (!read_file(path, text)) {
        if (error) *error = "cannot read " + path;
        return false;
    }
    std::string parse_error;
    const json::Value v = json::parse(text, &parse_error);
    if (v.is_null()) {
        if (error) *error = parse_error.empty() ? "invalid JSON in " + path : parse_error;
        return false;
    }
    return from_json(v, error);
}

} // namespace characters
} // namespace neon
