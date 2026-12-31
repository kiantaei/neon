#include "ui/tracker.h"

#include "core/platform/fs.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace neon {
namespace ui {

namespace {

std::string trim(const std::string& s) {
    usize a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\n' || s[a] == '\r')) ++a;
    usize b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\n' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

std::string flag_or(const FlagMap& flags, const std::string& key, const std::string& def) {
    const auto it = flags.find(key);
    return it == flags.end() ? def : it->second;
}

bool parse_number(const std::string& s, double& out) {
    const std::string t = trim(s);
    if (t.empty()) return false;
    char* end = nullptr;
    out = std::strtod(t.c_str(), &end);
    return end != nullptr && *end == '\0';
}

// Same numeric-aware `==` comparison as dialogue::eval_compare.
bool eval_eq(const std::string& cur, const std::string& expect) {
    double a = 0.0, b = 0.0;
    if (parse_number(cur, a) && parse_number(expect, b)) return std::fabs(a - b) < 1e-9;
    return cur == expect;
}

json::Value arr3(const f32 v[3]) {
    json::Value a(json::Type::Array);
    for (int i = 0; i < 3; ++i) a.push_back(json::Value(static_cast<double>(v[i])));
    return a;
}

void read3(const json::Value& v, const char* key, f32 out[3]) {
    const auto& a = v[key];
    if (a.is_array()) {
        for (usize i = 0; i < a.size() && i < 3; ++i) out[i] = static_cast<f32>(a[i].as_number(out[i]));
    }
}

} // namespace

// ---------------------------------------------------------------- TrackerStep

json::Value TrackerStep::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["title"] = json::Value(title);
    o["objective"] = json::Value(objective);
    o["flag"] = json::Value(flag);
    return o;
}

TrackerStep TrackerStep::from_json(const json::Value& v) {
    TrackerStep s;
    if (!v.is_object()) return s;
    s.id = v["id"].as_string();
    s.title = v["title"].as_string();
    s.objective = v["objective"].as_string();
    s.flag = v["flag"].as_string();
    return s;
}

// ---------------------------------------------------------------- TrackerQuest

bool TrackerQuest::is_active(const FlagMap& flags) const {
    const std::string cur = flag_or(flags, flag, "");
    return cur == active_value || (active_value == "active" && cur == "true");
}

const TrackerStep* TrackerQuest::current_step(const FlagMap& flags) const {
    const TrackerStep* current = steps.empty() ? nullptr : &steps.front();
    for (const auto& step : steps) {
        if (!trim(step.flag).empty() && flag_or(flags, step.flag, "") == "true") current = &step;
    }
    return current;
}

json::Value TrackerQuest::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["title"] = json::Value(title);
    o["flag"] = json::Value(flag);
    o["active_value"] = json::Value(active_value);
    o["color"] = json::Value(color);
    json::Value arr(json::Type::Array);
    for (const auto& s : steps) arr.push_back(s.to_json());
    o["steps"] = std::move(arr);
    return o;
}

TrackerQuest TrackerQuest::from_json(const json::Value& v) {
    TrackerQuest q;
    if (!v.is_object()) return q;
    q.id = v["id"].as_string();
    q.title = v["title"].as_string();
    q.flag = v["flag"].as_string();
    const std::string av = v["active_value"].as_string();
    q.active_value = av.empty() ? "active" : av;
    q.color = v["color"].as_string();
    const auto& arr = v["steps"];
    if (arr.is_array()) {
        for (usize i = 0; i < arr.size(); ++i) q.steps.push_back(TrackerStep::from_json(arr[i]));
    }
    return q;
}

// ---------------------------------------------------------------- TrackerMarker

bool TrackerMarker::is_visible(const FlagMap& flags) const {
    if (trim(show_when_flag).empty()) return true;
    const std::string cur = flag_or(flags, show_when_flag, "false");
    const std::string expect = trim(show_when_value).empty() ? "true" : show_when_value;
    return eval_eq(cur, expect);
}

json::Value TrackerMarker::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["kind"] = json::Value(kind);
    o["label"] = json::Value(label);
    o["position"] = arr3(position);
    o["show_when_flag"] = json::Value(show_when_flag);
    o["show_when_value"] = json::Value(show_when_value);
    o["color"] = json::Value(color);
    o["glyph"] = json::Value(glyph);
    return o;
}

TrackerMarker TrackerMarker::from_json(const json::Value& v) {
    TrackerMarker m;
    if (!v.is_object()) return m;
    m.id = v["id"].as_string();
    const std::string k = v["kind"].as_string();
    m.kind = k.empty() ? "custom" : k;
    m.label = v["label"].as_string();
    read3(v, "position", m.position);
    m.show_when_flag = v["show_when_flag"].as_string();
    m.show_when_value = v["show_when_value"].as_string();
    m.color = v["color"].as_string();
    m.glyph = v["glyph"].as_string();
    return m;
}

// ---------------------------------------------------------------- TrackerConfig

json::Value TrackerConfig::hud_state(const FlagMap& flags, const f32 player[3]) const {
    json::Value active(json::Type::Array);
    const usize limit = std::max<usize>(max_quests, 1);
    usize taken = 0;
    for (const auto& q : quests) {
        if (taken >= limit) break;
        if (!q.is_active(flags)) continue;
        ++taken;
        const TrackerStep* step = q.current_step(flags);
        json::Value item(json::Type::Object);
        item["id"] = json::Value(q.id);
        item["title"] = json::Value(q.title);
        item["color"] = json::Value(q.color);
        item["step_title"] = json::Value(step ? step->title : std::string());
        item["objective"] = json::Value(step ? step->objective : std::string());
        item["step_id"] = json::Value(step ? step->id : std::string());
        active.push_back(std::move(item));
    }
    const f32 half = std::max(minimap_range / 2.0f, 1.0f);
    json::Value markers(json::Type::Array);
    const f32 pi = 3.14159265358979323846f;
    for (const auto& m : this->markers) {
        if (!m.is_visible(flags)) continue;
        const f32 nx = std::min(1.0f, std::max(0.0f, (m.position[0] - player[0]) / (2.0f * half) + 0.5f));
        const f32 nz = std::min(1.0f, std::max(0.0f, (m.position[2] - player[2]) / (2.0f * half) + 0.5f));
        const f32 dx = m.position[0] - player[0];
        const f32 dz = m.position[2] - player[2];
        json::Value item(json::Type::Object);
        item["id"] = json::Value(m.id);
        item["kind"] = json::Value(m.kind);
        item["label"] = json::Value(m.label);
        item["glyph"] = json::Value(m.glyph);
        item["color"] = json::Value(m.color);
        item["map_x"] = json::Value(static_cast<double>(nx));
        item["map_y"] = json::Value(static_cast<double>(nz));
        item["bearing_deg"] = json::Value(static_cast<double>(std::atan2(dz, dx) * 180.0f / pi));
        item["distance"] = json::Value(static_cast<double>(std::sqrt(dx * dx + dz * dz)));
        markers.push_back(std::move(item));
    }
    json::Value o(json::Type::Object);
    o["show_quest_list"] = json::Value(show_quest_list);
    o["show_compass"] = json::Value(show_compass);
    o["show_minimap"] = json::Value(show_minimap);
    o["minimap_size"] = json::Value(static_cast<double>(minimap_size));
    o["quest_list_color"] = json::Value(quest_list_color);
    o["quest_list_font_size"] = json::Value(static_cast<double>(quest_list_font_size));
    o["compass_width"] = json::Value(static_cast<double>(compass_width));
    o["active_quests"] = std::move(active);
    o["markers"] = std::move(markers);
    return o;
}

std::vector<std::string> TrackerConfig::validate() const {
    std::vector<std::string> issues;
    for (const auto& q : quests) {
        if (trim(q.flag).empty()) {
            issues.push_back("warning: quest '" + q.id + "' watches no flag - it will never show");
        }
        if (q.steps.empty()) issues.push_back("warning: quest '" + q.id + "' has no steps");
    }
    return issues;
}

bool TrackerConfig::has_errors() const {
    for (const auto& i : validate()) {
        if (i.rfind("error:", 0) == 0) return true;
    }
    return false;
}

json::Value TrackerConfig::to_json() const {
    json::Value o(json::Type::Object);
    o["format"] = json::Value("neon.tracker.v1");
    o["id"] = json::Value(id);
    o["show_quest_list"] = json::Value(show_quest_list);
    o["show_compass"] = json::Value(show_compass);
    o["show_minimap"] = json::Value(show_minimap);
    o["minimap_range"] = json::Value(static_cast<double>(minimap_range));
    o["minimap_size"] = json::Value(static_cast<double>(minimap_size));
    o["max_quests"] = json::Value(static_cast<double>(max_quests));
    o["quest_list_color"] = json::Value(quest_list_color);
    o["quest_list_font_size"] = json::Value(static_cast<double>(quest_list_font_size));
    o["compass_width"] = json::Value(static_cast<double>(compass_width));
    json::Value qa(json::Type::Array);
    for (const auto& q : quests) qa.push_back(q.to_json());
    o["quests"] = std::move(qa);
    json::Value ma(json::Type::Array);
    for (const auto& m : markers) ma.push_back(m.to_json());
    o["markers"] = std::move(ma);
    return o;
}

bool TrackerConfig::from_json(const json::Value& v, std::string* error) {
    if (!v.is_object()) {
        if (error) *error = "tracker JSON must be an object";
        return false;
    }
    TrackerConfig d;
    id = v["id"].as_string(d.id);
    show_quest_list = v["show_quest_list"].as_bool(true);
    show_compass = v["show_compass"].as_bool(true);
    show_minimap = v["show_minimap"].as_bool(true);
    minimap_range = static_cast<f32>(v["minimap_range"].as_number(d.minimap_range));
    minimap_size = static_cast<f32>(v["minimap_size"].as_number(d.minimap_size));
    max_quests = static_cast<usize>(std::max(0, v["max_quests"].as_int(5)));
    quest_list_color = v["quest_list_color"].as_string(d.quest_list_color);
    quest_list_font_size = static_cast<f32>(v["quest_list_font_size"].as_number(d.quest_list_font_size));
    compass_width = static_cast<f32>(v["compass_width"].as_number(d.compass_width));
    quests.clear();
    const auto& qa = v["quests"];
    if (qa.is_array()) {
        for (usize i = 0; i < qa.size(); ++i) quests.push_back(TrackerQuest::from_json(qa[i]));
    }
    markers.clear();
    const auto& ma = v["markers"];
    if (ma.is_array()) {
        for (usize i = 0; i < ma.size(); ++i) markers.push_back(TrackerMarker::from_json(ma[i]));
    }
    return true;
}

bool TrackerConfig::save(const std::string& path, std::string* error) const {
    if (!fs::write_file(path, json::stringify(to_json(), 2) + "\n")) {
        if (error) *error = "could not write tracker config to '" + path + "'";
        return false;
    }
    return true;
}

bool TrackerConfig::load(const std::string& path, std::string* error) {
    std::string text;
    if (!fs::read_file(path, text)) {
        if (error) *error = "could not read tracker config from '" + path + "'";
        return false;
    }
    return from_json(json::parse(text), error);
}

TrackerConfig TrackerConfig::make_preset(const std::string& name) {
    TrackerConfig t;
    if (name == "minimal") {
        t.show_compass = false;
        t.show_minimap = false;
        t.max_quests = 3;
    }
    TrackerQuest q;
    q.id = "rat_cellar";
    q.title = "Rat Cellar";
    q.flag = "quest_rat_cellar";
    q.active_value = "active";
    q.color = "#ffd166";
    TrackerStep s1; s1.id = "accepted"; s1.title = "Clear the cellar";
    s1.objective = "Defeat the cellar rats and take a rat tail";
    TrackerStep s2; s2.id = "complete"; s2.title = "Return to Bram";
    s2.objective = "Give Bram the rat tail"; s2.flag = "quest_rat_cellar_done";
    q.steps = {s1, s2};
    t.quests = {q};
    TrackerMarker bram;
    bram.id = "bram"; bram.kind = "giver"; bram.label = "Merchant Bram";
    bram.position[0] = 2.0f; bram.position[2] = -4.0f;
    bram.color = "#ffd166"; bram.glyph = "!";
    TrackerMarker cellar;
    cellar.id = "cellar"; cellar.kind = "goal"; cellar.label = "Cellar trapdoor";
    cellar.position[0] = -14.0f; cellar.position[2] = -22.0f;
    cellar.show_when_flag = "quest_rat_cellar"; cellar.show_when_value = "active";
    cellar.color = "#7dd3fc"; cellar.glyph = "\xE2\x98\x85"; // ★
    TrackerMarker potion;
    potion.id = "potion"; potion.kind = "pickup"; potion.label = "Health potion";
    potion.position[0] = 6.0f; potion.position[2] = 8.0f;
    potion.show_when_flag = "has_potion"; potion.show_when_value = "false";
    potion.color = "#f472b6"; potion.glyph = "\xE2\x97\x86"; // ◆
    t.markers = {bram, cellar, potion};
    return t;
}

} // namespace ui
} // namespace neon
