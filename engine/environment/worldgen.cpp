#include "environment/worldgen.h"

#include "core/platform/fs.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace neon {
namespace environment {

namespace {

struct Rng {
    u64 state;
    explicit Rng(u64 seed) : state(seed + 0x9E3779B97F4A7C15ULL) {}
    u64 next_u64() {
        state += 0x9E3779B97F4A7C15ULL;
        u64 z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    }
    f32 next_f32() { return static_cast<f32>(next_u64() >> 40) / static_cast<f32>(1ULL << 24); }
    f32 range(f32 lo, f32 hi) { return lo + (hi - lo) * next_f32(); }
    const std::string& pick(const std::vector<std::string>& items) {
        static const std::string empty;
        if (items.empty()) return empty;
        return items[next_u64() % items.size()];
    }
};

std::string trim(const std::string& s) {
    usize a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\n' || s[a] == '\r')) ++a;
    usize b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\n' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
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

std::vector<std::string> read_strs(const json::Value& v, const char* key) {
    std::vector<std::string> out;
    const auto& a = v[key];
    if (a.is_array()) {
        for (usize i = 0; i < a.size(); ++i) {
            if (a[i].is_string()) out.push_back(a[i].as_string());
        }
    }
    return out;
}

json::Value str_arr(const std::vector<std::string>& items) {
    json::Value a(json::Type::Array);
    for (const auto& s : items) a.push_back(json::Value(s));
    return a;
}

std::string next_id(const char* prefix, usize& counter) {
    ++counter;
    return std::string(prefix) + "_" + std::to_string(counter);
}

} // namespace

// ---------------------------------------------------------------- Placement

json::Value Placement::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["prefab"] = json::Value(prefab);
    o["position"] = arr3(position);
    o["rotation_y"] = json::Value(static_cast<double>(rotation_y));
    o["scale"] = json::Value(static_cast<double>(scale));
    o["locked"] = json::Value(locked);
    o["enabled"] = json::Value(enabled);
    o["role"] = json::Value(role);
    return o;
}

Placement Placement::from_json(const json::Value& v) {
    Placement p;
    if (!v.is_object()) return p;
    p.id = v["id"].as_string();
    p.prefab = v["prefab"].as_string();
    read3(v, "position", p.position);
    p.rotation_y = static_cast<f32>(v["rotation_y"].as_number(0.0));
    p.scale = static_cast<f32>(v["scale"].as_number(1.0));
    p.locked = v["locked"].as_bool(false);
    p.enabled = v["enabled"].as_bool(true);
    const std::string r = v["role"].as_string();
    p.role = r.empty() ? "prop" : r;
    return p;
}

// ---------------------------------------------------------------- WorldGenSpec

void WorldGenSpec::generate() {
    std::vector<Placement> out;
    for (const auto& p : placements) {
        if (p.locked) out.push_back(p);
    }
    Rng rng(seed);
    usize counter = 0;
    const f32 half = size / 2.0f;
    auto scatter = [&rng, half](usize count, f32 min_r) {
        std::vector<Placement> pts;
        usize guard = 0;
        while (pts.size() < count && guard < count * 40 + 40) {
            ++guard;
            const f32 x = rng.range(-half, half);
            const f32 z = rng.range(-half, half);
            const f32 r = std::sqrt(x * x + z * z);
            if (r < min_r) continue;
            bool ok = true;
            for (const auto& q : pts) {
                const f32 dx = q.position[0] - x;
                const f32 dz = q.position[2] - z;
                if (dx * dx + dz * dz < 9.0f) { ok = false; break; }
            }
            if (!ok) continue;
            Placement p;
            p.position[0] = x; p.position[1] = 0.0f; p.position[2] = z;
            pts.push_back(p);
        }
        return pts;
    };
    usize building_count = 0;
    if (kind == "dungeon") building_count = static_cast<usize>(6.0f * building_density);
    else if (kind == "city") building_count = static_cast<usize>(14.0f * building_density);
    else if (kind != "forest") building_count = static_cast<usize>(8.0f * building_density);
    if (!buildings.empty()) {
        for (auto p : scatter(building_count, 6.0f)) {
            p.id = next_id("building", counter);
            p.prefab = rng.pick(buildings);
            p.rotation_y = std::round(rng.next_f32() * 4.0f) * 90.0f;
            p.scale = rng.range(0.9f, 1.25f);
            p.locked = false; p.enabled = true; p.role = "building";
            out.push_back(p);
        }
    }
    usize tree_count = 0;
    if (kind == "forest") tree_count = static_cast<usize>(36.0f * prop_density);
    else if (kind == "village") tree_count = static_cast<usize>(10.0f * prop_density);
    else tree_count = static_cast<usize>(4.0f * prop_density);
    if (!trees.empty() && tree_count > 0) {
        for (auto p : scatter(tree_count, 4.0f)) {
            p.id = next_id("tree", counter);
            p.prefab = rng.pick(trees);
            p.rotation_y = rng.range(0.0f, 360.0f);
            p.scale = rng.range(0.8f, 1.4f);
            p.locked = false; p.enabled = true; p.role = "tree";
            out.push_back(p);
        }
    }
    const usize prop_count = static_cast<usize>(14.0f * prop_density);
    if (!props.empty()) {
        for (auto p : scatter(prop_count, 3.0f)) {
            p.id = next_id("prop", counter);
            p.prefab = rng.pick(props);
            p.rotation_y = rng.range(0.0f, 360.0f);
            p.scale = rng.range(0.9f, 1.1f);
            p.locked = false; p.enabled = true; p.role = "prop";
            out.push_back(p);
        }
    }
    const std::string path_prefab = props.empty() ? "path_marker" : props[0];
    std::vector<Placement> path_pts;
    if (path_style == "cross") {
        const f32 step = size / 8.0f;
        for (f32 d = -half; d <= half; d += step) {
            Placement a; a.position[0] = d; a.position[2] = 0.0f; path_pts.push_back(a);
            Placement b; b.position[0] = 0.0f; b.position[2] = d; path_pts.push_back(b);
        }
    } else if (path_style == "grid") {
        const f32 step = size / 4.0f;
        for (f32 x = -half + step / 2.0f; x < half; x += step) {
            for (f32 z = -half + step / 2.0f; z < half; z += step) {
                Placement a; a.position[0] = x; a.position[2] = z; path_pts.push_back(a);
            }
        }
    } else {
        const f32 pi = 3.14159265358979323846f;
        const f32 r = half * 0.55f;
        const int n = 16;
        for (int i = 0; i < n; ++i) {
            const f32 a = (static_cast<f32>(i) / static_cast<f32>(n)) * 2.0f * pi;
            Placement p; p.position[0] = r * std::cos(a); p.position[2] = r * std::sin(a);
            path_pts.push_back(p);
        }
    }
    for (auto& p : path_pts) {
        p.id = next_id("path", counter);
        p.prefab = path_prefab;
        p.position[1] = 0.0f;
        p.rotation_y = 0.0f; p.scale = 1.0f; p.locked = false; p.enabled = true; p.role = "path";
        out.push_back(p);
    }
    for (usize i = 0; i < spawns; ++i) {
        Placement p;
        p.id = next_id("spawn", counter);
        p.prefab = "player_spawn";
        p.position[0] = spawns > 1 ? -4.0f + static_cast<f32>(i) * 8.0f : 0.0f;
        p.position[1] = 0.0f;
        p.position[2] = half - 4.0f;
        p.rotation_y = 180.0f; p.scale = 1.0f; p.locked = false; p.enabled = true; p.role = "spawn";
        out.push_back(p);
    }
    for (usize i = 0; i < npc_spawns; ++i) {
        Placement p;
        p.id = next_id("npc", counter);
        p.prefab = "npc_spawn";
        p.position[0] = rng.range(-6.0f, 6.0f); p.position[1] = 0.0f; p.position[2] = rng.range(-6.0f, 6.0f);
        p.rotation_y = rng.range(0.0f, 360.0f);
        p.scale = 1.0f; p.locked = false; p.enabled = true; p.role = "npc";
        out.push_back(p);
    }
    if (goal) {
        Placement p;
        p.id = next_id("goal", counter);
        p.prefab = "quest_goal";
        p.position[0] = rng.range(-half * 0.6f, half * 0.6f);
        p.position[1] = 0.0f;
        p.position[2] = rng.range(-half * 0.8f, -half * 0.3f);
        p.rotation_y = 0.0f; p.scale = 1.0f; p.locked = false; p.enabled = true; p.role = "goal";
        out.push_back(p);
    }
    placements = std::move(out);
}

json::Value WorldGenSpec::to_scene_json() const {
    json::Value root(json::Type::Object);
    root["format"] = json::Value("neon.scene");
    root["version"] = json::Value(1);
    root["name"] = json::Value(id + "_scene");
    json::Value entities(json::Type::Array);
    const f32 pi = 3.14159265358979323846f;
    for (const auto& p : placements) {
        if (!p.enabled) continue;
        const f32 yaw = p.rotation_y * pi / 180.0f;
        json::Value item(json::Type::Object);
        item["handle"] = json::Value("wg_" + p.id);
        item["name"] = json::Value(p.prefab + "_" + p.id);
        json::Value tr(json::Type::Object);
        tr["position"] = arr3(p.position);
        json::Value rot(json::Type::Array);
        rot.push_back(json::Value(0.0));
        rot.push_back(json::Value(static_cast<double>(std::sin(yaw / 2.0f))));
        rot.push_back(json::Value(0.0));
        rot.push_back(json::Value(static_cast<double>(std::cos(yaw / 2.0f))));
        tr["rotation"] = rot;
        const f32 sc[3] = {p.scale, p.scale, p.scale};
        tr["scale"] = arr3(sc);
        item["transform"] = tr;
        item["prefab"] = json::Value(p.prefab);
        json::Value wg(json::Type::Object);
        wg["id"] = json::Value(p.id);
        wg["role"] = json::Value(p.role);
        wg["locked"] = json::Value(p.locked);
        item["worldgen"] = wg;
        entities.push_back(std::move(item));
    }
    root["entities"] = std::move(entities);
    root["worldgen"] = to_json();
    return root;
}

std::vector<std::string> WorldGenSpec::validate() const {
    std::vector<std::string> issues;
    if (kind != "village" && kind != "forest" && kind != "dungeon" && kind != "city") {
        issues.push_back("warning: unknown world kind '" + kind + "'");
    }
    if (size <= 0.0f) issues.push_back("error: world size must be positive");
    if (buildings.empty() && kind != "forest") issues.push_back("warning: no building prefabs in the pool");
    std::unordered_set<std::string> seen;
    for (const auto& p : placements) {
        if (!seen.insert(p.id).second) issues.push_back("error: duplicate placement id '" + p.id + "'");
    }
    return issues;
}

bool WorldGenSpec::has_errors() const {
    for (const auto& i : validate()) {
        if (i.rfind("error:", 0) == 0) return true;
    }
    return false;
}

json::Value WorldGenSpec::to_json() const {
    json::Value o(json::Type::Object);
    o["format"] = json::Value("neon.worldgen.v1");
    o["id"] = json::Value(id);
    o["kind"] = json::Value(kind);
    o["seed"] = json::Value(static_cast<double>(seed));
    o["size"] = json::Value(static_cast<double>(size));
    o["buildings"] = str_arr(buildings);
    o["props"] = str_arr(props);
    o["trees"] = str_arr(trees);
    o["building_density"] = json::Value(static_cast<double>(building_density));
    o["prop_density"] = json::Value(static_cast<double>(prop_density));
    o["spawns"] = json::Value(static_cast<double>(spawns));
    o["npc_spawns"] = json::Value(static_cast<double>(npc_spawns));
    o["goal"] = json::Value(goal);
    o["path_style"] = json::Value(path_style);
    json::Value arr(json::Type::Array);
    for (const auto& p : placements) arr.push_back(p.to_json());
    o["placements"] = std::move(arr);
    return o;
}

bool WorldGenSpec::from_json(const json::Value& v, std::string* error) {
    if (!v.is_object()) {
        if (error) *error = "worldgen JSON must be an object";
        return false;
    }
    WorldGenSpec d;
    const std::string idv = v["id"].as_string();
    id = idv.empty() ? d.id : idv;
    const std::string kindv = v["kind"].as_string();
    kind = kindv.empty() ? d.kind : kindv;
    const int64_t seedv = v["seed"].as_int64(1337);
    seed = seedv < 0 ? 0 : static_cast<u64>(seedv);
    size = static_cast<f32>(v["size"].as_number(d.size));
    const auto b = read_strs(v, "buildings");
    if (!b.empty()) buildings = b;
    const auto pr = read_strs(v, "props");
    if (!pr.empty()) props = pr;
    const auto t = read_strs(v, "trees");
    if (!t.empty()) trees = t;
    building_density = static_cast<f32>(v["building_density"].as_number(1.0));
    prop_density = static_cast<f32>(v["prop_density"].as_number(1.0));
    spawns = static_cast<usize>(std::max(0, v["spawns"].as_int(1)));
    npc_spawns = static_cast<usize>(std::max(0, v["npc_spawns"].as_int(1)));
    goal = v["goal"].as_bool(true);
    const std::string ps = v["path_style"].as_string();
    path_style = ps.empty() ? d.path_style : ps;
    placements.clear();
    const auto& arr = v["placements"];
    if (arr.is_array()) {
        for (usize i = 0; i < arr.size(); ++i) placements.push_back(Placement::from_json(arr[i]));
    }
    return true;
}

bool WorldGenSpec::save(const std::string& path, std::string* error) const {
    if (!fs::write_file(path, json::stringify(to_json(), 2) + "\n")) {
        if (error) *error = "could not write worldgen spec to '" + path + "'";
        return false;
    }
    return true;
}

bool WorldGenSpec::load(const std::string& path, std::string* error) {
    std::string text;
    if (!fs::read_file(path, text)) {
        if (error) *error = "could not read worldgen spec from '" + path + "'";
        return false;
    }
    return from_json(json::parse(text), error);
}

WorldGenSpec WorldGenSpec::make_preset(const std::string& kind_name) {
    WorldGenSpec w;
    if (kind_name == "forest") {
        w.kind = "forest"; w.id = "generated_forest";
        w.building_density = 0.0f; w.prop_density = 1.4f; w.path_style = "cross";
    } else if (kind_name == "dungeon") {
        w.kind = "dungeon"; w.id = "generated_dungeon"; w.size = 40.0f; w.path_style = "grid";
    } else if (kind_name == "city") {
        w.kind = "city"; w.id = "generated_city"; w.size = 80.0f; w.path_style = "grid";
    }
    return w;
}

} // namespace environment
} // namespace neon
