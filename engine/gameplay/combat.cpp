#include "gameplay/combat.h"
#include "core/platform/fs.h"
#include <algorithm>
#include <cmath>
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
json::Value num_arr(const std::vector<std::string>& v) {
    json::Value a(json::Type::Array);
    for (const auto& s : v) a.push_back(json::Value(s));
    return a;
}
std::vector<std::string> str_arr(const json::Value& v) {
    std::vector<std::string> out;
    if (v.is_array()) {
        for (usize i = 0; i < v.size(); ++i) out.push_back(v[i].as_string());
    }
    return out;
}
f32 clampf(f32 v, f32 lo, f32 hi) { return v < lo ? lo : (v > hi ? hi : v); }
} // namespace

// --------------------------------------------------------------------- Weapon
json::Value Weapon::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["name"] = json::Value(name);
    o["kind"] = json::Value(kind);
    o["damage"] = json::Value(static_cast<double>(damage));
    o["cooldown"] = json::Value(static_cast<double>(cooldown));
    o["range"] = json::Value(static_cast<double>(range));
    o["anim_state"] = json::Value(anim_state);
    o["sound"] = json::Value(sound);
    o["projectile"] = json::Value(projectile);
    o["ammo"] = json::Value(ammo);
    return o;
}
Weapon Weapon::from_json(const json::Value& v) {
    Weapon w;
    if (!v.is_object()) return w;
    w.id = v["id"].as_string();
    w.name = v["name"].as_string();
    w.kind = v["kind"].as_string().empty() ? "melee" : v["kind"].as_string();
    w.damage = static_cast<f32>(v["damage"].as_number(10.0));
    w.cooldown = static_cast<f32>(v["cooldown"].as_number(0.5));
    w.range = static_cast<f32>(v["range"].as_number(2.0));
    w.anim_state = v["anim_state"].as_string();
    w.sound = v["sound"].as_string();
    w.projectile = v["projectile"].as_string();
    w.ammo = v["ammo"].as_string();
    return w;
}
// -------------------------------------------------------------------- Ability
json::Value Ability::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["name"] = json::Value(name);
    o["cooldown"] = json::Value(static_cast<double>(cooldown));
    o["damage"] = json::Value(static_cast<double>(damage));
    o["effect"] = json::Value(effect);
    o["duration"] = json::Value(static_cast<double>(duration));
    o["anim_state"] = json::Value(anim_state);
    o["sound"] = json::Value(sound);
    o["sets_flag"] = json::Value(sets_flag);
    return o;
}
Ability Ability::from_json(const json::Value& v) {
    Ability a;
    if (!v.is_object()) return a;
    a.id = v["id"].as_string();
    a.name = v["name"].as_string();
    a.cooldown = static_cast<f32>(v["cooldown"].as_number(5.0));
    a.damage = static_cast<f32>(v["damage"].as_number(0.0));
    a.effect = v["effect"].as_string().empty() ? "damage" : v["effect"].as_string();
    a.duration = static_cast<f32>(v["duration"].as_number(0.0));
    a.anim_state = v["anim_state"].as_string();
    a.sound = v["sound"].as_string();
    a.sets_flag = v["sets_flag"].as_string();
    return a;
}
// ------------------------------------------------------------------ ComboStep
json::Value ComboStep::to_json() const {
    json::Value o(json::Type::Object);
    o["input"] = json::Value(input);
    o["damage"] = json::Value(static_cast<double>(damage));
    o["anim_state"] = json::Value(anim_state);
    o["finisher"] = json::Value(finisher);
    return o;
}
ComboStep ComboStep::from_json(const json::Value& v) {
    ComboStep c;
    if (!v.is_object()) return c;
    c.input = v["input"].as_string();
    c.damage = static_cast<f32>(v["damage"].as_number(10.0));
    c.anim_state = v["anim_state"].as_string();
    c.finisher = v["finisher"].as_bool(false);
    return c;
}
// ------------------------------------------------------------------ BossPhase
json::Value BossPhase::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["name"] = json::Value(name);
    o["hp_below"] = json::Value(static_cast<double>(hp_below));
    o["attack_mult"] = json::Value(static_cast<double>(attack_mult));
    o["speed_mult"] = json::Value(static_cast<double>(speed_mult));
    o["abilities"] = num_arr(abilities);
    o["message"] = json::Value(message);
    o["sets_flag"] = json::Value(sets_flag);
    return o;
}
BossPhase BossPhase::from_json(const json::Value& v) {
    BossPhase p;
    if (!v.is_object()) return p;
    p.id = v["id"].as_string();
    p.name = v["name"].as_string();
    p.hp_below = static_cast<f32>(v["hp_below"].as_number(1.0));
    p.attack_mult = static_cast<f32>(v["attack_mult"].as_number(1.0));
    p.speed_mult = static_cast<f32>(v["speed_mult"].as_number(1.0));
    p.abilities = str_arr(v["abilities"]);
    p.message = v["message"].as_string();
    p.sets_flag = v["sets_flag"].as_string();
    return p;
}
// -------------------------------------------------------------------- Fighter
const BossPhase* Fighter::phase_at(f32 hp_fraction) const {
    const BossPhase* best = nullptr;
    for (const auto& p : phases) {
        if (hp_fraction <= p.hp_below + 1e-6f) {
            if (!best || p.hp_below < best->hp_below) best = &p;
        }
    }
    return best;
}
json::Value Fighter::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["name"] = json::Value(name);
    o["role"] = json::Value(role);
    o["max_health"] = json::Value(static_cast<double>(max_health));
    o["move_speed"] = json::Value(static_cast<double>(move_speed));
    o["attack_range"] = json::Value(static_cast<double>(attack_range));
    o["npc_id"] = json::Value(npc_id);
    o["idle_state"] = json::Value(idle_state);
    o["move_state"] = json::Value(move_state);
    o["hurt_state"] = json::Value(hurt_state);
    o["death_state"] = json::Value(death_state);
    json::Value wa(json::Type::Array);
    for (const auto& w : weapons) wa.push_back(w.to_json());
    o["weapons"] = std::move(wa);
    json::Value aa(json::Type::Array);
    for (const auto& a : abilities) aa.push_back(a.to_json());
    o["abilities"] = std::move(aa);
    json::Value ca(json::Type::Array);
    for (const auto& c : combo) ca.push_back(c.to_json());
    o["combo"] = std::move(ca);
    json::Value pa(json::Type::Array);
    for (const auto& p : phases) pa.push_back(p.to_json());
    o["phases"] = std::move(pa);
    return o;
}
Fighter Fighter::from_json(const json::Value& v) {
    Fighter f;
    if (!v.is_object()) return f;
    f.id = v["id"].as_string();
    f.name = v["name"].as_string();
    f.role = v["role"].as_string().empty() ? "npc" : v["role"].as_string();
    f.max_health = static_cast<f32>(v["max_health"].as_number(100.0));
    f.move_speed = static_cast<f32>(v["move_speed"].as_number(4.0));
    f.attack_range = static_cast<f32>(v["attack_range"].as_number(2.0));
    f.npc_id = v["npc_id"].as_string();
    f.idle_state = v["idle_state"].as_string().empty() ? "idle" : v["idle_state"].as_string();
    f.move_state = v["move_state"].as_string().empty() ? "run" : v["move_state"].as_string();
    f.hurt_state = v["hurt_state"].as_string().empty() ? "hurt" : v["hurt_state"].as_string();
    f.death_state = v["death_state"].as_string().empty() ? "death" : v["death_state"].as_string();
    const auto& wa = v["weapons"];
    if (wa.is_array()) for (usize i = 0; i < wa.size(); ++i) f.weapons.push_back(Weapon::from_json(wa[i]));
    const auto& aa = v["abilities"];
    if (aa.is_array()) for (usize i = 0; i < aa.size(); ++i) f.abilities.push_back(Ability::from_json(aa[i]));
    const auto& ca = v["combo"];
    if (ca.is_array()) for (usize i = 0; i < ca.size(); ++i) f.combo.push_back(ComboStep::from_json(ca[i]));
    const auto& pa = v["phases"];
    if (pa.is_array()) for (usize i = 0; i < pa.size(); ++i) f.phases.push_back(BossPhase::from_json(pa[i]));
    return f;
}
// -------------------------------------------------------------- CombatConfig
const Fighter* CombatConfig::fighter(const std::string& fid) const {
    for (const auto& f : fighters) if (f.id == fid) return &f;
    return nullptr;
}
std::vector<std::string> CombatConfig::validate() const {
    std::vector<std::string> issues;
    std::unordered_set<std::string> seen;
    for (const auto& f : fighters) {
        if (f.id.empty()) issues.push_back("error: fighter without an id");
        else if (!seen.insert(f.id).second) issues.push_back("error: duplicate fighter id '" + f.id + "'");
        if (f.max_health <= 0.0f) issues.push_back("warning: fighter '" + f.id + "' has no health");
        if (f.role == "boss" && f.phases.empty()) issues.push_back("warning: boss '" + f.id + "' has no phases");
        for (const auto& w : f.weapons) {
            if (w.cooldown <= 0.0f) issues.push_back("warning: weapon '" + w.id + "' cooldown must be positive");
        }
        for (const auto& p : f.phases) {
            if (p.hp_below < 0.0f || p.hp_below > 1.0f) issues.push_back("warning: phase '" + p.id + "' hp_below must be 0..1");
        }
    }
    if (crit_chance < 0.0f || crit_chance > 1.0f) issues.push_back("warning: crit_chance must be 0..1");
    return issues;
}
bool CombatConfig::has_errors() const {
    for (const auto& i : validate()) if (i.rfind("error:", 0) == 0) return true;
    return false;
}
json::Value CombatConfig::simulate(const std::string& fighter_id, f32 hp_fraction) const {
    json::Value o(json::Type::Object);
    const Fighter* f = fighter(fighter_id);
    if (!f) {
        o["error"] = json::Value("unknown fighter '" + fighter_id + "'");
        return o;
    }
    const f32 frac = clampf(hp_fraction, 0.0f, 1.0f);
    const BossPhase* phase = f->phase_at(frac);
    const f32 atk = phase ? phase->attack_mult : 1.0f;
    const f32 spd = phase ? phase->speed_mult : 1.0f;
    o["fighter"] = json::Value(f->id);
    o["name"] = json::Value(f->name);
    o["role"] = json::Value(f->role);
    o["health"] = json::Value(static_cast<double>(f->max_health * frac));
    o["max_health"] = json::Value(static_cast<double>(f->max_health));
    o["hp_fraction"] = json::Value(static_cast<double>(frac));
    o["move_speed"] = json::Value(static_cast<double>(f->move_speed * spd));
    o["phase"] = json::Value(phase ? phase->id : "");
    o["phase_name"] = json::Value(phase ? phase->name : "");
    o["phase_message"] = json::Value(phase ? phase->message : "");
    o["attack_mult"] = json::Value(static_cast<double>(atk));
    o["idle_state"] = json::Value(f->idle_state);
    o["move_state"] = json::Value(f->move_state);
    o["hurt_state"] = json::Value(f->hurt_state);
    o["death_state"] = json::Value(f->death_state);
    json::Value wa(json::Type::Array);
    for (const auto& w : f->weapons) {
        json::Value x(json::Type::Object);
        x["id"] = json::Value(w.id);
        x["name"] = json::Value(w.name);
        x["kind"] = json::Value(w.kind);
        x["damage"] = json::Value(static_cast<double>(w.damage * atk));
        x["cooldown"] = json::Value(static_cast<double>(w.cooldown));
        x["range"] = json::Value(static_cast<double>(w.range));
        x["anim_state"] = json::Value(w.anim_state);
        x["sound"] = json::Value(w.sound);
        x["projectile"] = json::Value(w.projectile);
        wa.push_back(std::move(x));
    }
    o["weapons"] = std::move(wa);
    json::Value aa(json::Type::Array);
    for (const auto& a : f->abilities) {
        if (phase && !phase->abilities.empty() &&
            std::find(phase->abilities.begin(), phase->abilities.end(), a.id) == phase->abilities.end()) continue;
        json::Value x(json::Type::Object);
        x["id"] = json::Value(a.id);
        x["name"] = json::Value(a.name);
        x["cooldown"] = json::Value(static_cast<double>(a.cooldown));
        x["damage"] = json::Value(static_cast<double>(a.damage * atk));
        x["effect"] = json::Value(a.effect);
        x["anim_state"] = json::Value(a.anim_state);
        x["sound"] = json::Value(a.sound);
        x["sets_flag"] = json::Value(a.sets_flag);
        aa.push_back(std::move(x));
    }
    o["abilities"] = std::move(aa);
    json::Value ca(json::Type::Array);
    for (const auto& c : f->combo) {
        json::Value x(json::Type::Object);
        x["input"] = json::Value(c.input);
        x["damage"] = json::Value(static_cast<double>(c.damage * atk));
        x["anim_state"] = json::Value(c.anim_state);
        x["finisher"] = json::Value(c.finisher);
        ca.push_back(std::move(x));
    }
    o["combo"] = std::move(ca);
    o["damage_numbers"] = json::Value(damage_numbers);
    o["hit_effect"] = json::Value(hit_effect);
    o["crit_chance"] = json::Value(static_cast<double>(crit_chance));
    o["crit_mult"] = json::Value(static_cast<double>(crit_mult));
    return o;
}
json::Value CombatConfig::to_json() const {
    json::Value o(json::Type::Object);
    o["format"] = json::Value("neon.combat.v1");
    o["id"] = json::Value(id);
    json::Value fa(json::Type::Array);
    for (const auto& f : fighters) fa.push_back(f.to_json());
    o["fighters"] = std::move(fa);
    o["damage_numbers"] = json::Value(damage_numbers);
    o["damage_color"] = json::Value(damage_color);
    o["crit_color"] = json::Value(crit_color);
    o["heal_color"] = json::Value(heal_color);
    o["damage_font_size"] = json::Value(static_cast<double>(damage_font_size));
    o["hit_stop"] = json::Value(static_cast<double>(hit_stop));
    o["screen_shake"] = json::Value(static_cast<double>(screen_shake));
    o["hit_effect"] = json::Value(hit_effect);
    o["crit_chance"] = json::Value(static_cast<double>(crit_chance));
    o["crit_mult"] = json::Value(static_cast<double>(crit_mult));
    return o;
}
bool CombatConfig::from_json(const json::Value& v, std::string* error) {
    if (!v.is_object()) {
        if (error) *error = "combat config must be a JSON object";
        return false;
    }
    *this = CombatConfig();
    const std::string idv = v["id"].as_string();
    if (!idv.empty()) id = idv;
    const auto& fa = v["fighters"];
    if (fa.is_array()) for (usize i = 0; i < fa.size(); ++i) fighters.push_back(Fighter::from_json(fa[i]));
    damage_numbers = v["damage_numbers"].as_bool(true);
    if (!v["damage_color"].as_string().empty()) damage_color = v["damage_color"].as_string();
    if (!v["crit_color"].as_string().empty()) crit_color = v["crit_color"].as_string();
    if (!v["heal_color"].as_string().empty()) heal_color = v["heal_color"].as_string();
    if (!v["hit_effect"].as_string().empty()) hit_effect = v["hit_effect"].as_string();
    damage_font_size = static_cast<f32>(v["damage_font_size"].as_number(20.0));
    hit_stop = static_cast<f32>(v["hit_stop"].as_number(0.05));
    screen_shake = static_cast<f32>(v["screen_shake"].as_number(0.15));
    crit_chance = static_cast<f32>(v["crit_chance"].as_number(0.1));
    crit_mult = static_cast<f32>(v["crit_mult"].as_number(2.0));
    return true;
}
bool CombatConfig::save(const std::string& path) const {
    return fs::write_file(path, json::stringify(to_json(), 2) + "\n");
}
bool CombatConfig::load(const std::string& path, std::string* error) {
    std::string text;
    if (!fs::read_file(path, text)) {
        if (error) *error = "could not read " + path;
        return false;
    }
    return from_json(json::parse(text), error);
}
CombatConfig CombatConfig::make_preset(const std::string& name) {
    CombatConfig c;
    if (name == "boss") {
        Fighter boss;
        boss.id = "cellar_boss";
        boss.name = "Rat King";
        boss.role = "boss";
        boss.max_health = 1200.0f;
        boss.move_speed = 3.2f;
        boss.attack_range = 2.6f;
        boss.npc_id = "rat_king";
        boss.weapons.push_back(Weapon{"claw_swipe", "Claw Swipe", "melee", 24.0f, 0.9f, 2.6f, "attack_claw", "assets/sounds/claw.wav", "", ""});
        boss.abilities.push_back(Ability{"summon_rats", "Summon Rats", 12.0f, 0.0f, "buff", 10.0f, "summon", "assets/sounds/squeak.wav", "boss_rats_summoned"});
        boss.abilities.push_back(Ability{"tail_sweep", "Tail Sweep", 6.0f, 40.0f, "damage", 0.0f, "attack_tail", "assets/sounds/sweep.wav", ""});
        boss.combo.push_back(ComboStep{"attack", 24.0f, "attack_claw", false});
        boss.combo.push_back(ComboStep{"attack", 24.0f, "attack_claw2", false});
        boss.combo.push_back(ComboStep{"attack", 48.0f, "attack_tail", true});
        boss.phases.push_back(BossPhase{"phase_1", "Cautious", 1.0f, 1.0f, 1.0f, {"tail_sweep"}, "The Rat King circles you...", "boss_phase_1"});
        boss.phases.push_back(BossPhase{"phase_2", "Enraged", 0.5f, 1.5f, 1.3f, {"summon_rats", "tail_sweep"}, "The Rat King shrieks and calls its swarm!", "boss_phase_2"});
        boss.phases.push_back(BossPhase{"phase_3", "Desperate", 0.2f, 2.0f, 1.6f, {"summon_rats", "tail_sweep"}, "Cornered, the Rat King fights with everything it has!", "boss_phase_3"});
        c.fighters.push_back(boss);
        Fighter guard;
        guard.id = "guard";
        guard.name = "Town Guard";
        guard.role = "npc";
        guard.max_health = 180.0f;
        guard.move_speed = 4.2f;
        guard.attack_range = 2.0f;
        guard.npc_id = "bram";
        guard.weapons.push_back(Weapon{"sword", "Sword", "melee", 14.0f, 0.7f, 2.0f, "attack_sword", "assets/sounds/swing.wav", "", ""});
        guard.abilities.push_back(Ability{"shield_bash", "Shield Bash", 8.0f, 10.0f, "stun", 1.5f, "shield_bash", "assets/sounds/bash.wav", ""});
        guard.combo.push_back(ComboStep{"attack", 14.0f, "attack_sword", false});
        guard.combo.push_back(ComboStep{"attack", 14.0f, "attack_sword2", false});
        guard.combo.push_back(ComboStep{"attack", 28.0f, "attack_finisher", true});
        c.fighters.push_back(guard);
        return c;
    }
    Fighter hero;
    hero.id = "hero";
    hero.name = "Hero";
    hero.role = "player";
    hero.max_health = 120.0f;
    hero.move_speed = 5.0f;
    hero.attack_range = 2.0f;
    hero.weapons.push_back(Weapon{"sword", "Sword", "melee", 16.0f, 0.45f, 2.0f, "attack_sword", "assets/sounds/swing.wav", "", ""});
    hero.weapons.push_back(Weapon{"bow", "Bow", "ranged", 12.0f, 0.8f, 30.0f, "attack_bow", "assets/sounds/shot.wav", "arrow", "arrow"});
    hero.abilities.push_back(Ability{"dash_strike", "Dash Strike", 5.0f, 22.0f, "dash", 0.0f, "dash_attack", "assets/sounds/dash.wav", ""});
    hero.combo.push_back(ComboStep{"attack", 16.0f, "attack_sword", false});
    hero.combo.push_back(ComboStep{"attack", 16.0f, "attack_sword2", false});
    hero.combo.push_back(ComboStep{"attack", 32.0f, "attack_finisher", true});
    c.fighters.push_back(hero);
    return c;
}

} // namespace gameplay
} // namespace neon
