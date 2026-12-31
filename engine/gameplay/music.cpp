#include "gameplay/music.h"
#include "core/platform/fs.h"
#include <unordered_set>
namespace neon {
namespace gameplay {
namespace {
std::vector<std::string> str_arr(const json::Value& v) {
    std::vector<std::string> out;
    if (v.is_array()) {
        for (usize i = 0; i < v.size(); ++i) out.push_back(v[i].as_string());
    }
    return out;
}
json::Value str_json(const std::vector<std::string>& v) {
    json::Value a(json::Type::Array);
    for (const auto& s : v) a.push_back(json::Value(s));
    return a;
}
bool in_list(const char* needle, const char* const* list, usize n) {
    for (usize i = 0; i < n; ++i) if (needle == std::string(list[i])) return true;
    return false;
}
} // namespace

// ---------------------------------------------------------------- MusicLayer
json::Value MusicLayer::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["sound"] = json::Value(sound);
    o["volume"] = json::Value(volume);
    o["fade_in"] = json::Value(fade_in);
    o["fade_out"] = json::Value(fade_out);
    o["reverb"] = json::Value(reverb);
    o["tempo"] = json::Value(tempo);
    o["loop"] = json::Value(loop_track);
    return o;
}
MusicLayer MusicLayer::from_json(const json::Value& v) {
    MusicLayer l;
    if (!v.is_object()) return l;
    l.id = v["id"].as_string();
    l.sound = v["sound"].as_string();
    l.volume = v["volume"].as_number(0.8);
    l.fade_in = v["fade_in"].as_number(2.0);
    l.fade_out = v["fade_out"].as_number(2.0);
    l.reverb = v["reverb"].as_number(0.25);
    l.tempo = v["tempo"].as_number(1.0);
    l.loop_track = v["loop"].as_bool(true);
    return l;
}
// ------------------------------------------------------------------ StateMix
json::Value StateMix::to_json() const {
    json::Value o(json::Type::Object);
    o["state"] = json::Value(state);
    o["layers"] = str_json(layers);
    o["crossfade"] = json::Value(crossfade);
    o["scene"] = json::Value(scene);
    return o;
}
StateMix StateMix::from_json(const json::Value& v) {
    StateMix m;
    if (!v.is_object()) return m;
    m.state = v["state"].as_string();
    m.layers = str_arr(v["layers"]);
    m.crossfade = v["crossfade"].as_number(2.0);
    m.scene = v["scene"].as_string();
    return m;
}
// -------------------------------------------------------------- MusicConfig
const MusicLayer* MusicConfig::layer(const std::string& lid) const {
    for (const auto& l : layers) if (l.id == lid) return &l;
    return nullptr;
}
std::vector<std::string> MusicConfig::validate() const {
    std::vector<std::string> issues;
    static const char* states[] = {"exploration", "dialogue", "combat", "boss", "menu", "victory"};
    std::unordered_set<std::string> seen;
    for (const auto& l : layers) {
        if (l.id.empty()) issues.push_back("error: music layer without an id");
        else if (!seen.insert(l.id).second) issues.push_back("error: duplicate music layer id '" + l.id + "'");
        if (l.sound.empty()) issues.push_back("warning: layer '" + l.id + "' has no sound file");
    }
    for (const auto& m : mixes) {
        if (!in_list(m.state.c_str(), states, 6)) issues.push_back("warning: unknown music state '" + m.state + "'");
        for (const auto& id : m.layers) {
            if (!layer(id)) issues.push_back("warning: " + m.state + " mix references unknown layer '" + id + "'");
        }
    }
    if (stream_mode != "stream" && stream_mode != "preload") {
        issues.push_back("warning: unknown stream mode '" + stream_mode + "'");
    }
    return issues;
}
bool MusicConfig::has_errors() const {
    for (const auto& i : validate()) if (i.rfind("error:", 0) == 0) return true;
    return false;
}
json::Value MusicConfig::resolve(const std::string& state, const std::string& scene) const {
    json::Value o(json::Type::Object);
    const StateMix* pick = nullptr;
    for (const auto& m : mixes) {
        if (m.state == state && !scene.empty() && m.scene == scene) { pick = &m; break; }
    }
    if (!pick) {
        for (const auto& m : mixes) if (m.state == state && m.scene.empty()) { pick = &m; break; }
    }
    if (!pick) {
        for (const auto& m : mixes) if (m.state == state) { pick = &m; break; }
    }
    o["state"] = json::Value(state);
    o["scene"] = json::Value(scene);
    o["found"] = json::Value(pick != nullptr);
    o["crossfade"] = json::Value(pick ? pick->crossfade : 0.0);
    o["master_volume"] = json::Value(master_volume);
    o["stream_mode"] = json::Value(stream_mode);
    json::Value la(json::Type::Array);
    if (pick) {
        o["state"] = json::Value(pick->state);
        o["scene"] = json::Value(pick->scene);
        for (const auto& id : pick->layers) {
            const MusicLayer* l = layer(id);
            if (!l) continue;
            json::Value x(json::Type::Object);
            x["id"] = json::Value(l->id);
            x["sound"] = json::Value(l->sound);
            x["volume"] = json::Value(l->volume * master_volume);
            x["fade_in"] = json::Value(l->fade_in);
            x["fade_out"] = json::Value(l->fade_out);
            x["reverb"] = json::Value(l->reverb);
            x["tempo"] = json::Value(l->tempo);
            x["loop"] = json::Value(l->loop_track);
            la.push_back(std::move(x));
        }
    }
    o["layers"] = std::move(la);
    return o;
}
json::Value MusicConfig::to_json() const {
    json::Value o(json::Type::Object);
    o["format"] = json::Value("neon.music.v1");
    o["id"] = json::Value(id);
    json::Value la(json::Type::Array);
    for (const auto& l : layers) la.push_back(l.to_json());
    o["layers"] = std::move(la);
    json::Value ma(json::Type::Array);
    for (const auto& m : mixes) ma.push_back(m.to_json());
    o["mixes"] = std::move(ma);
    o["master_volume"] = json::Value(master_volume);
    o["stream_mode"] = json::Value(stream_mode);
    o["stop_when_idle"] = json::Value(stop_when_idle);
    o["combat_on_damage"] = json::Value(combat_on_damage);
    o["exploration_on_calm_seconds"] = json::Value(exploration_on_calm_seconds);
    return o;
}
bool MusicConfig::from_json(const json::Value& v, std::string* error) {
    if (!v.is_object()) {
        if (error) *error = "music config must be a JSON object";
        return false;
    }
    *this = MusicConfig();
    const std::string idv = v["id"].as_string();
    if (!idv.empty()) id = idv;
    const auto& la = v["layers"];
    if (la.is_array()) for (usize i = 0; i < la.size(); ++i) layers.push_back(MusicLayer::from_json(la[i]));
    const auto& ma = v["mixes"];
    if (ma.is_array()) for (usize i = 0; i < ma.size(); ++i) mixes.push_back(StateMix::from_json(ma[i]));
    master_volume = v["master_volume"].as_number(0.85);
    if (!v["stream_mode"].as_string().empty()) stream_mode = v["stream_mode"].as_string();
    stop_when_idle = v["stop_when_idle"].as_bool(true);
    combat_on_damage = v["combat_on_damage"].as_bool(true);
    exploration_on_calm_seconds = v["exploration_on_calm_seconds"].as_number(8.0);
    return true;
}
bool MusicConfig::save(const std::string& path) const {
    return fs::write_file(path, json::stringify(to_json(), 2) + "\n");
}
bool MusicConfig::load(const std::string& path, std::string* error) {
    std::string text;
    if (!fs::read_file(path, text)) {
        if (error) *error = "could not read " + path;
        return false;
    }
    return from_json(json::parse(text), error);
}
MusicConfig MusicConfig::make_preset(const std::string& /*name*/) {
    MusicConfig c;
    auto layer = [](const char* id, const char* sound, double vol, double rev, double tempo) {
        MusicLayer l;
        l.id = id;
        l.sound = sound;
        l.volume = vol;
        l.reverb = rev;
        l.tempo = tempo;
        return l;
    };
    c.layers.push_back(layer("explore_pad", "assets/sounds/music/explore_pad.wav", 0.7, 0.35, 1.0));
    c.layers.push_back(layer("explore_melody", "assets/sounds/music/explore_melody.wav", 0.55, 0.3, 1.0));
    c.layers.push_back(layer("dialogue_soft", "assets/sounds/music/dialogue.wav", 0.5, 0.4, 0.95));
    c.layers.push_back(layer("combat_drums", "assets/sounds/music/combat_drums.wav", 0.85, 0.15, 1.05));
    c.layers.push_back(layer("combat_strings", "assets/sounds/music/combat_strings.wav", 0.7, 0.2, 1.0));
    c.layers.push_back(layer("boss_theme", "assets/sounds/music/boss.wav", 0.9, 0.25, 1.1));
    auto mix = [](const char* state, std::vector<std::string> layers, double xf) {
        StateMix m;
        m.state = state;
        m.layers = std::move(layers);
        m.crossfade = xf;
        return m;
    };
    c.mixes.push_back(mix("exploration", {"explore_pad", "explore_melody"}, 3.0));
    c.mixes.push_back(mix("dialogue", {"explore_pad", "dialogue_soft"}, 1.5));
    c.mixes.push_back(mix("combat", {"combat_drums", "combat_strings"}, 0.8));
    c.mixes.push_back(mix("boss", {"boss_theme", "combat_drums"}, 1.0));
    c.mixes.push_back(mix("menu", {"explore_pad"}, 2.0));
    c.mixes.push_back(mix("victory", {"explore_melody"}, 2.5));
    return c;
}

} // namespace gameplay
} // namespace neon
