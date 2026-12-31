#include "gameplay/progression.h"
#include "core/platform/fs.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <unordered_set>
namespace neon {
namespace gameplay {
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
bool eval_compare(const std::string& cur, const std::string& op, const std::string& expect) {
    double a = 0.0, b = 0.0;
    if (parse_number(cur, a) && parse_number(expect, b)) {
        if (op == "!=") return std::fabs(a - b) > 1e-9;
        if (op == "<") return a < b;
        if (op == "<=") return a <= b;
        if (op == ">") return a > b;
        if (op == ">=") return a >= b;
        return std::fabs(a - b) < 1e-9;
    }
    if (op == "!=") return cur != expect;
    if (op == "<") return cur < expect;
    if (op == "<=") return cur <= expect;
    if (op == ">") return cur > expect;
    if (op == ">=") return cur >= expect;
    return cur == expect;
}
} // namespace

// -------------------------------------------------------------- Achievement
bool Achievement::is_unlocked(const FlagMap& flags, const StringSet& active_quests) const {
    if (!quest.empty() && active_quests.find(quest) == active_quests.end()) return false;
    if (flag.empty()) return !quest.empty();
    return eval_compare(flag_or(flags, flag, ""), op, value);
}
json::Value Achievement::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["title"] = json::Value(title);
    o["description"] = json::Value(description);
    o["icon"] = json::Value(icon);
    o["color"] = json::Value(color);
    o["flag"] = json::Value(flag);
    o["op"] = json::Value(op);
    o["value"] = json::Value(value);
    o["quest"] = json::Value(quest);
    o["reward_xp"] = json::Value(reward_xp);
    o["sound"] = json::Value(sound);
    o["secret"] = json::Value(secret);
    return o;
}
Achievement Achievement::from_json(const json::Value& v) {
    Achievement a;
    if (!v.is_object()) return a;
    a.id = v["id"].as_string();
    a.title = v["title"].as_string();
    a.description = v["description"].as_string();
    a.icon = v["icon"].as_string();
    a.color = v["color"].as_string();
    a.flag = v["flag"].as_string();
    a.op = v["op"].as_string().empty() ? "==" : v["op"].as_string();
    a.value = v["value"].as_string();
    a.quest = v["quest"].as_string();
    a.reward_xp = v["reward_xp"].as_number(0.0);
    a.sound = v["sound"].as_string();
    a.secret = v["secret"].as_bool(false);
    return a;
}
// ------------------------------------------------------------------ SaveSlot
json::Value SaveSlot::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["label"] = json::Value(label);
    o["scene"] = json::Value(scene);
    o["thumbnail"] = json::Value(thumbnail);
    o["saved_at"] = json::Value(saved_at);
    o["playtime_seconds"] = json::Value(playtime_seconds);
    o["player_level"] = json::Value(player_level);
    o["notes"] = json::Value(notes);
    return o;
}
SaveSlot SaveSlot::from_json(const json::Value& v) {
    SaveSlot sl;
    if (!v.is_object()) return sl;
    sl.id = v["id"].as_string();
    sl.label = v["label"].as_string();
    sl.scene = v["scene"].as_string();
    sl.thumbnail = v["thumbnail"].as_string();
    sl.saved_at = v["saved_at"].as_string();
    sl.playtime_seconds = v["playtime_seconds"].as_number(0.0);
    sl.player_level = v["player_level"].as_number(1.0);
    sl.notes = v["notes"].as_string();
    return sl;
}
// -------------------------------------------------------------------- Profile
json::Value Profile::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["name"] = json::Value(name);
    o["active_slot"] = json::Value(active_slot);
    json::Value sa(json::Type::Array);
    for (const auto& s : slots) sa.push_back(s.to_json());
    o["slots"] = std::move(sa);
    return o;
}
Profile Profile::from_json(const json::Value& v) {
    Profile p;
    if (!v.is_object()) return p;
    p.id = v["id"].as_string();
    p.name = v["name"].as_string();
    p.active_slot = v["active_slot"].as_string();
    const auto& sa = v["slots"];
    if (sa.is_array()) for (usize i = 0; i < sa.size(); ++i) p.slots.push_back(SaveSlot::from_json(sa[i]));
    return p;
}
// ------------------------------------------------------- ProgressionConfig
const Achievement* ProgressionConfig::achievement(const std::string& aid) const {
    for (const auto& a : achievements) if (a.id == aid) return &a;
    return nullptr;
}
const Profile* ProgressionConfig::profile(const std::string& pid) const {
    for (const auto& p : profiles) if (p.id == pid) return &p;
    return nullptr;
}
std::vector<std::string> ProgressionConfig::validate() const {
    std::vector<std::string> issues;
    std::unordered_set<std::string> seen;
    for (const auto& a : achievements) {
        if (a.id.empty()) issues.push_back("error: achievement without an id");
        else if (!seen.insert(a.id).second) issues.push_back("error: duplicate achievement id '" + a.id + "'");
        if (a.flag.empty() && a.quest.empty()) issues.push_back("warning: achievement '" + a.id + "' watches nothing");
    }
    for (const auto& p : profiles) {
        if (static_cast<double>(p.slots.size()) > max_slots_per_profile && max_slots_per_profile > 0.0) {
            issues.push_back("warning: profile '" + p.id + "' has more slots than the limit");
        }
    }
    return issues;
}
bool ProgressionConfig::has_errors() const {
    for (const auto& i : validate()) if (i.rfind("error:", 0) == 0) return true;
    return false;
}
json::Value ProgressionConfig::evaluate(const FlagMap& flags, const StringSet& active_quests,
                                        const StringSet& already) const {
    json::Value o(json::Type::Object);
    json::Value ua(json::Type::Array);
    json::Value na(json::Type::Array);
    double total_xp = 0.0;
    for (const auto& a : achievements) {
        if (!a.is_unlocked(flags, active_quests)) continue;
        total_xp += a.reward_xp;
        json::Value u(json::Type::Object);
        u["id"] = json::Value(a.id);
        u["title"] = json::Value(a.title);
        u["icon"] = json::Value(a.icon);
        u["color"] = json::Value(a.color);
        u["reward_xp"] = json::Value(a.reward_xp);
        ua.push_back(u);
        if (already.find(a.id) == already.end()) {
            json::Value x(json::Type::Object);
            x["id"] = json::Value(a.id);
            x["title"] = json::Value(a.title);
            x["description"] = json::Value(a.description);
            x["icon"] = json::Value(a.icon);
            x["color"] = json::Value(a.color.empty() ? popup_color : a.color);
            x["reward_xp"] = json::Value(a.reward_xp);
            x["sound"] = json::Value(a.sound);
            x["popup_seconds"] = json::Value(popup_seconds);
            x["popup_sound"] = json::Value(popup_sound);
            na.push_back(std::move(x));
        }
    }
    const double unlocked_count = static_cast<double>(ua.size());
    o["unlocked"] = std::move(ua);
    o["unlocked_count"] = json::Value(unlocked_count);
    o["total"] = json::Value(static_cast<double>(achievements.size()));
    o["total_xp"] = json::Value(total_xp);
    o["newly_unlocked"] = std::move(na);
    o["popup_enabled"] = json::Value(popup_enabled);
    return o;
}
json::Value ProgressionConfig::slot_browser(const std::string& profile_id) const {
    json::Value o(json::Type::Object);
    const Profile* p = profile(profile_id);
    if (!p) {
        o["error"] = json::Value("unknown profile '" + profile_id + "'");
        return o;
    }
    o["profile"] = json::Value(p->id);
    o["name"] = json::Value(p->name);
    o["active_slot"] = json::Value(p->active_slot);
    o["max_slots"] = json::Value(max_slots_per_profile);
    o["save_dir"] = json::Value(save_dir);
    json::Value sa(json::Type::Array);
    for (const auto& sl : p->slots) {
        json::Value x(json::Type::Object);
        x["id"] = json::Value(sl.id);
        x["label"] = json::Value(sl.label);
        x["scene"] = json::Value(sl.scene);
        x["thumbnail"] = json::Value(sl.thumbnail);
        x["saved_at"] = json::Value(sl.saved_at);
        x["empty"] = json::Value(sl.is_empty());
        x["playtime_seconds"] = json::Value(sl.playtime_seconds);
        x["player_level"] = json::Value(sl.player_level);
        x["notes"] = json::Value(sl.notes);
        x["active"] = json::Value(sl.id == p->active_slot);
        sa.push_back(std::move(x));
    }
    o["slots"] = std::move(sa);
    return o;
}
json::Value ProgressionConfig::to_json() const {
    json::Value o(json::Type::Object);
    o["format"] = json::Value("neon.progression.v1");
    o["id"] = json::Value(id);
    json::Value aa(json::Type::Array);
    for (const auto& a : achievements) aa.push_back(a.to_json());
    o["achievements"] = std::move(aa);
    json::Value pa(json::Type::Array);
    for (const auto& p : profiles) pa.push_back(p.to_json());
    o["profiles"] = std::move(pa);
    o["popup_enabled"] = json::Value(popup_enabled);
    o["popup_color"] = json::Value(popup_color);
    o["popup_seconds"] = json::Value(popup_seconds);
    o["popup_sound"] = json::Value(popup_sound);
    o["show_secret_hints"] = json::Value(show_secret_hints);
    o["max_slots_per_profile"] = json::Value(max_slots_per_profile);
    o["save_dir"] = json::Value(save_dir);
    return o;
}
bool ProgressionConfig::from_json(const json::Value& v, std::string* error) {
    if (!v.is_object()) {
        if (error) *error = "progression config must be a JSON object";
        return false;
    }
    *this = ProgressionConfig();
    const std::string idv = v["id"].as_string();
    if (!idv.empty()) id = idv;
    const auto& aa = v["achievements"];
    if (aa.is_array()) for (usize i = 0; i < aa.size(); ++i) achievements.push_back(Achievement::from_json(aa[i]));
    const auto& pa = v["profiles"];
    if (pa.is_array()) for (usize i = 0; i < pa.size(); ++i) profiles.push_back(Profile::from_json(pa[i]));
    popup_enabled = v["popup_enabled"].as_bool(true);
    if (!v["popup_color"].as_string().empty()) popup_color = v["popup_color"].as_string();
    popup_seconds = v["popup_seconds"].as_number(4.0);
    if (!v["popup_sound"].as_string().empty()) popup_sound = v["popup_sound"].as_string();
    show_secret_hints = v["show_secret_hints"].as_bool(false);
    max_slots_per_profile = v["max_slots_per_profile"].as_number(6.0);
    if (!v["save_dir"].as_string().empty()) save_dir = v["save_dir"].as_string();
    return true;
}
bool ProgressionConfig::save(const std::string& path) const {
    return fs::write_file(path, json::stringify(to_json(), 2) + "\n");
}
bool ProgressionConfig::load(const std::string& path, std::string* error) {
    std::string text;
    if (!fs::read_file(path, text)) {
        if (error) *error = "could not read " + path;
        return false;
    }
    return from_json(json::parse(text), error);
}
ProgressionConfig ProgressionConfig::make_preset(const std::string& /*name*/) {
    ProgressionConfig c;
    auto ach = [](const char* id, const char* title, const char* desc, const char* icon,
                  const char* flag, const char* op, const char* val, double xp, bool secret) {
        Achievement a;
        a.id = id;
        a.title = title;
        a.description = desc;
        a.icon = icon;
        a.flag = flag;
        a.op = op;
        a.value = val;
        a.reward_xp = xp;
        a.secret = secret;
        return a;
    };
    c.achievements.push_back(ach("first_steps", "First Steps", "Accept your first quest.", "\xF0\x9F\x91\xA3", "quest_rat_cellar", ">=", "active", 50.0, false));
    c.achievements.push_back(ach("rat_slayer", "Rat Slayer", "Clear the Rat Cellar.", "\xF0\x9F\x90\x80", "quest_rat_cellar", "==", "complete", 150.0, false));
    c.achievements.push_back(ach("rich", "Getting Rich", "Hold 500 gold.", "\xF0\x9F\x92\xB0", "gold", ">=", "500", 100.0, false));
    c.achievements.push_back(ach("boss_down", "Boss Down", "Defeat the Rat King.", "\xF0\x9F\x91\x91", "boss_phase_3", "==", "true", 300.0, false));
    c.achievements.push_back(ach("breaker", "Smash!", "Break 10 props.", "\xF0\x9F\x92\xA5", "props_broken", ">=", "10", 75.0, false));
    c.achievements.push_back(ach("secret_hero", "???", "A hidden achievement.", "\xE2\x9D\x93", "used_health_potion", "==", "true", 250.0, true));
    Profile p;
    p.id = "hero";
    p.name = "Hero";
    p.active_slot = "slot_1";
    SaveSlot s1;
    s1.id = "slot_1";
    s1.label = "New Game";
    s1.scene = "assets/level.scene.json";
    s1.saved_at = "2026-01-01 12:00";
    s1.player_level = 1.0;
    s1.notes = "The beginning.";
    p.slots.push_back(s1);
    SaveSlot s2;
    s2.id = "slot_2";
    s2.label = "\xE2\x80\x94 Empty Slot \xE2\x80\x94";
    s2.scene = "assets/level.scene.json";
    p.slots.push_back(s2);
    SaveSlot s3;
    s3.id = "slot_3";
    s3.label = "\xE2\x80\x94 Empty Slot \xE2\x80\x94";
    s3.scene = "assets/level.scene.json";
    p.slots.push_back(s3);
    c.profiles.push_back(p);
    return c;
}

} // namespace gameplay
} // namespace neon
