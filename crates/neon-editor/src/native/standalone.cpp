// =============================================================================
// NEON Standalone Native Game Executable (Win32 + 3D Software PBR Renderer)
// =============================================================================
// Runs on ANY Windows PC and ANY GPU (or pure CPU) with zero external DLLs
// required beyond standard system libraries. Reads game.neon.json and
// level.neon.json beside the .exe and executes the project's own C/C++
// neon_tick() / pickup_value() logic compiled directly into this binary.
//
// In the real exported game, F3 ONLY toggles the FPS counter.
// =============================================================================
#include "neon_game.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace {

constexpr int kW = 640;
constexpr int kH = 360;
constexpr float kPi = 3.14159265359f;

struct V3 {
    float x = 0, y = 0, z = 0;
    V3 operator+(const V3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    V3 operator-(const V3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    V3 operator*(float s) const { return {x * s, y * s, z * s}; }
};

float dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(const V3& a, const V3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
float len(const V3& v) { return std::sqrt(dot(v, v)); }
V3 norm(const V3& v) { float l = len(v); return l > 1e-6f ? v * (1.0f / l) : V3{0, 1, 0}; }

// Minimal JSON helpers tailored to game.neon.json and level.neon.json.
std::string read_file(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

size_t skip_ws(const std::string& s, size_t i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
    return i;
}

bool json_find_key(const std::string& s, const std::string& key, size_t start, size_t end, size_t& val_pos) {
    std::string needle = "\"" + key + "\"";
    size_t pos = s.find(needle, start);
    while (pos != std::string::npos && pos < end) {
        size_t colon = skip_ws(s, pos + needle.size());
        if (colon < end && s[colon] == ':') {
            val_pos = skip_ws(s, colon + 1);
            return true;
        }
        pos = s.find(needle, pos + 1);
    }
    return false;
}

bool json_number(const std::string& s, size_t pos, float& out) {
    char* endptr = nullptr;
    double v = std::strtod(s.c_str() + pos, &endptr);
    if (endptr == s.c_str() + pos) return false;
    out = static_cast<float>(v);
    return std::isfinite(out);
}

bool json_string(const std::string& s, size_t pos, std::string& out) {
    if (pos >= s.size() || s[pos] != '"') return false;
    size_t end = s.find('"', pos + 1);
    if (end == std::string::npos) return false;
    out = s.substr(pos + 1, end - pos - 1);
    return true;
}

bool json_vec3(const std::string& s, size_t pos, V3& out) {
    if (pos >= s.size() || s[pos] != '[') return false;
    size_t i = pos + 1;
    float vals[3]{};
    for (int k = 0; k < 3; ++k) {
        i = skip_ws(s, i);
        char* endptr = nullptr;
        vals[k] = static_cast<float>(std::strtod(s.c_str() + i, &endptr));
        if (endptr == s.c_str() + i) return false;
        i = static_cast<size_t>(endptr - s.c_str());
        i = skip_ws(s, i);
        if (k < 2) { if (i >= s.size() || s[i] != ',') return false; ++i; }
    }
    out = {vals[0], vals[1], vals[2]};
    return true;
}

size_t find_matching(const std::string& s, size_t open, char oc, char cc) {
    int depth = 0;
    for (size_t i = open; i < s.size(); ++i) {
        if (s[i] == oc) ++depth;
        else if (s[i] == cc && --depth == 0) return i;
    }
    return std::string::npos;
}

enum class BlockKind { Solid, Moving, Bounce, Hazard, Checkpoint };

struct Block {
    V3 center{}, base{}, half{1, 0.5f, 1};
    BlockKind kind = BlockKind::Solid;
    int move_axis = 0;
    float move_amp = 0.0f;
    float move_speed = 1.5f;
    float bounce_force = 14.5f;

    bool overlaps(const V3& c, const V3& h) const {
        return std::fabs(center.x - c.x) < half.x + h.x &&
               std::fabs(center.y - c.y) < half.y + h.y &&
               std::fabs(center.z - c.z) < half.z + h.z;
    }
};

struct Pickup { V3 pos; bool taken = false; };
struct Prop { V3 center; V3 size; bool beacon = false; };

struct GameState {
    std::string title = "NEON Game";
    float gravity = 22.0f, speed = 6.0f, jump = 8.2f, friction = 12.0f;
    float pickup_radius = 0.8f, time_limit = 90.0f, sprint_mult = 1.55f;
    uint64_t seed = 421337;
    int lives_max = 3, max_jumps = 2;

    V3 spawn{0, 0.9f, 6.0f};
    V3 checkpoint{0, 0.9f, 6.0f};
    bool has_goal = false;
    V3 goal{0, 1.5f, -10.0f};
    std::vector<Block> blocks;
    std::vector<Pickup> pickups;
    std::vector<Prop> props;

    V3 pos{0, 0.9f, 6.0f};
    V3 vel{0, 0, 0};
    bool grounded = true;
    int lives = 3, jumps_left = 2, score = 0, combo = 1, ticks = 0;
    float elapsed = 0, grace = 0, jump_buf = 0, combo_timer = 0, invuln = 0;
    int status = 0; // 0=running, 1=won, 2=timeout, 3=lost

    void build_props() {
        props.clear();
        uint64_t st = seed ^ 0x9e3779b97f4a7c15ULL;
        auto next_u = [&]() {
            st += 0x9e3779b97f4a7c15ULL;
            uint64_t z = st;
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
            return z ^ (z >> 31);
        };
        auto next_f = [&]() { return float(next_u() >> 40) / float(1u << 24); };
        for (int i = 0; i < 16; ++i) {
            float a = (float(i) / 16.0f) * 2.0f * kPi + (next_f() - 0.5f) * 0.35f;
            float r = 15.0f + next_f() * 14.0f;
            float h = 2.0f + next_f() * 9.5f;
            float w = 0.8f + next_f() * 1.4f;
            props.push_back({{std::cos(a) * r, h * 0.5f, std::sin(a) * r}, {w, h, w}, next_f() > 0.65f});
        }
    }

    void load_starter() {
        blocks = {
            {{0, 0.5f, 2.2f}, {0, 0.5f, 2.2f}, {1.6f, 0.5f, 1.1f}, BlockKind::Solid},
            {{0, 0.6f, -1.6f}, {0, 0.6f, -1.6f}, {1.4f, 0.4f, 1.0f}, BlockKind::Moving, 0, 3.0f, 1.6f, 14.5f},
            {{0, 0.4f, -5.2f}, {0, 0.4f, -5.2f}, {1.2f, 0.3f, 1.1f}, BlockKind::Checkpoint},
            {{-3.6f, 0.3f, -5.2f}, {-3.6f, 0.3f, -5.2f}, {1.0f, 0.2f, 1.0f}, BlockKind::Bounce, 0, 0, 1.5f, 15.0f},
            {{3.8f, 0.25f, -3.5f}, {3.8f, 0.25f, -3.5f}, {1.2f, 0.15f, 1.2f}, BlockKind::Hazard},
            {{0, 2.6f, -10.5f}, {0, 2.6f, -10.5f}, {2.1f, 0.6f, 1.9f}, BlockKind::Solid},
        };
        pickups = {
            {{0, 1.6f, 2.2f}}, {{0, 1.7f, -1.6f}}, {{-3.6f, 3.2f, -5.2f}}, {{0, 3.9f, -9.8f}}
        };
        has_goal = true;
        goal = {0, 3.8f, -11.5f};
        spawn = {0, 0.9f, 7.0f};
        build_props();
        restart();
    }

    void load_from_dir(const std::filesystem::path& dir) {
        load_starter();
        std::string cfg = read_file(dir / "game.neon.json");
        if (!cfg.empty()) {
            size_t p = 0; float f = 0; std::string st;
            if (json_find_key(cfg, "name", 0, cfg.size(), p) && json_string(cfg, p, st)) title = st;
            if (json_find_key(cfg, "gravity", 0, cfg.size(), p) && json_number(cfg, p, f)) gravity = std::max(0.0f, f);
            if (json_find_key(cfg, "speed", 0, cfg.size(), p) && json_number(cfg, p, f)) speed = std::max(0.5f, f);
            if (json_find_key(cfg, "jump", 0, cfg.size(), p) && json_number(cfg, p, f)) jump = std::max(1.0f, f);
            if (json_find_key(cfg, "friction", 0, cfg.size(), p) && json_number(cfg, p, f)) friction = std::max(0.0f, f);
            if (json_find_key(cfg, "pickup_radius", 0, cfg.size(), p) && json_number(cfg, p, f)) pickup_radius = std::clamp(f, 0.1f, 5.0f);
            if (json_find_key(cfg, "time_limit", 0, cfg.size(), p) && json_number(cfg, p, f)) time_limit = std::clamp(f, 5.0f, 3600.0f);
            if (json_find_key(cfg, "seed", 0, cfg.size(), p) && json_number(cfg, p, f)) seed = static_cast<uint64_t>(std::max(0.0f, f));
            if (json_find_key(cfg, "lives", 0, cfg.size(), p) && json_number(cfg, p, f)) lives_max = std::clamp(int(f), 1, 20);
            if (json_find_key(cfg, "sprint_mult", 0, cfg.size(), p) && json_number(cfg, p, f)) sprint_mult = std::clamp(f, 1.0f, 3.0f);
            if (json_find_key(cfg, "max_jumps", 0, cfg.size(), p) && json_number(cfg, p, f)) max_jumps = std::clamp(int(f), 1, 5);
        }
        std::string lvl = read_file(dir / "level.neon.json");
        if (!lvl.empty()) {
            size_t p = 0; float f = 0; V3 v{};
            if (json_find_key(lvl, "seed", 0, lvl.size(), p) && json_number(lvl, p, f)) seed = static_cast<uint64_t>(std::max(0.0f, f));
            if (json_find_key(lvl, "spawn", 0, lvl.size(), p) && json_vec3(lvl, p, v)) spawn = v;
            if (json_find_key(lvl, "goal", 0, lvl.size(), p) && json_vec3(lvl, p, v)) { has_goal = true; goal = v; }
            else { has_goal = false; }
            if (json_find_key(lvl, "blocks", 0, lvl.size(), p) && lvl[p] == '[') {
                size_t end = find_matching(lvl, p, '[', ']');
                if (end != std::string::npos) {
                    blocks.clear();
                    size_t i = p + 1;
                    while ((i = lvl.find('{', i)) != std::string::npos && i < end) {
                        size_t obj_end = find_matching(lvl, i, '{', '}');
                        if (obj_end == std::string::npos) break;
                        Block b{}; V3 c{}, sz{2, 1, 2}; size_t vp = 0; std::string ks;
                        if (json_find_key(lvl, "center", i, obj_end, vp)) json_vec3(lvl, vp, c);
                        if (json_find_key(lvl, "size", i, obj_end, vp)) json_vec3(lvl, vp, sz);
                        b.center = b.base = c;
                        b.half = {std::max(0.1f, sz.x * 0.5f), std::max(0.1f, sz.y * 0.5f), std::max(0.1f, sz.z * 0.5f)};
                        if (json_find_key(lvl, "kind", i, obj_end, vp) && json_string(lvl, vp, ks)) {
                            if (ks == "moving") b.kind = BlockKind::Moving;
                            else if (ks == "bounce") b.kind = BlockKind::Bounce;
                            else if (ks == "hazard") b.kind = BlockKind::Hazard;
                            else if (ks == "checkpoint") b.kind = BlockKind::Checkpoint;
                        }
                        if (json_find_key(lvl, "move_axis", i, obj_end, vp) && json_number(lvl, vp, f)) b.move_axis = std::clamp(int(f), 0, 2);
                        if (json_find_key(lvl, "move_amp", i, obj_end, vp) && json_number(lvl, vp, f)) b.move_amp = f;
                        if (json_find_key(lvl, "move_speed", i, obj_end, vp) && json_number(lvl, vp, f)) b.move_speed = f;
                        if (json_find_key(lvl, "bounce_force", i, obj_end, vp) && json_number(lvl, vp, f)) b.bounce_force = f;
                        blocks.push_back(b);
                        i = obj_end + 1;
                    }
                }
            }
            if (json_find_key(lvl, "pickups", 0, lvl.size(), p) && lvl[p] == '[') {
                size_t end = find_matching(lvl, p, '[', ']');
                if (end != std::string::npos) {
                    pickups.clear();
                    size_t i = p + 1;
                    while ((i = lvl.find('[', i)) != std::string::npos && i < end) {
                        size_t arr_end = find_matching(lvl, i, '[', ']');
                        if (arr_end == std::string::npos) break;
                        if (json_vec3(lvl, i, v)) pickups.push_back({v, false});
                        i = arr_end + 1;
                    }
                }
            }
        }
        build_props();
        restart();
    }

    void restart() {
        pos = checkpoint = spawn;
        vel = {};
        grounded = (pos.y <= 0.91f);
        lives = lives_max;
        jumps_left = max_jumps;
        score = 0; combo = 1; ticks = 0;
        elapsed = grace = jump_buf = combo_timer = invuln = 0;
        status = 0;
        for (auto& b : blocks) b.center = b.base;
        for (auto& p : pickups) p.taken = false;
    }

    void move_axis(int axis, float delta) {
        if (std::fabs(delta) < 1e-6f) return;
        V3 next = pos;
        if (axis == 0) next.x += delta;
        else if (axis == 1) next.y += delta;
        else next.z += delta;
        const V3 half{0.4f, 0.9f, 0.4f};
        for (const auto& b : blocks) {
            if (!b.overlaps(next, half)) continue;
            float top = b.center.y + b.half.y;
            if (axis == 1 && vel.y <= 0 && pos.y - 0.9f >= top - 0.16f) {
                next.y = top + 0.9f;
                vel.y = 0;
                grounded = true;
                jumps_left = max_jumps;
                continue;
            }
            if (axis == 0) { next.x = pos.x; vel.x = 0; }
            else if (axis == 1) { next.y = pos.y; vel.y = 0; }
            else { next.z = pos.z; vel.z = 0; }
        }
        pos = next;
    }

    void update(float dt, float fwd, float str, bool jump_edge, bool sprint) {
        if (status != 0) return;
        dt = std::clamp(dt, 0.0f, 0.05f);
        int taken_count = 0;
        for (const auto& p : pickups) if (p.taken) ++taken_count;
        NeonFrame nf{pos.x, pos.y, pos.z, elapsed, fwd, str, grounded ? 1 : 0, jump_edge ? 1 : 0,
                     taken_count, speed, jump, gravity, pickup_radius, 10};
        neon_tick(&nf);
        float eff_speed = std::clamp(nf.speed, 0.5f, 35.0f);
        float eff_jump = std::clamp(nf.jump, 1.0f, 30.0f);
        float eff_grav = std::clamp(nf.gravity, 0.0f, 100.0f);
        float eff_rad = std::clamp(nf.pickup_radius, 0.1f, 5.0f);
        int pts = std::clamp(nf.points_per_pickup, 1, 10000);

        invuln = std::max(0.0f, invuln - dt);
        if (combo_timer > 0) { combo_timer = std::max(0.0f, combo_timer - dt); if (combo_timer == 0) combo = 1; }
        if (jump_edge) jump_buf = 0.12f;

        for (auto& b : blocks) {
            if (b.kind != BlockKind::Moving) continue;
            V3 prev = b.center;
            V3 next = b.base;
            float off = std::sin((elapsed + dt) * b.move_speed) * b.move_amp;
            if (b.move_axis == 0) next.x += off;
            else if (b.move_axis == 1) next.y += off;
            else next.z += off;
            V3 d = next - prev;
            b.center = next;
            if (pos.y - 0.9f >= prev.y + b.half.y - 0.16f && pos.y - 0.9f <= prev.y + b.half.y + 0.18f &&
                std::fabs(pos.x - prev.x) < b.half.x + 0.4f && std::fabs(pos.z - prev.z) < b.half.z + 0.4f) {
                pos = pos + d;
            }
        }

        float mlen = std::hypot(fwd, str);
        if (mlen < 0.01f) {
            float damp = std::clamp(1.0f - friction * dt, 0.0f, 1.0f);
            vel.x *= damp; vel.z *= damp;
        } else {
            float mult = sprint ? sprint_mult : 1.0f;
            float s = (eff_speed * mult) / std::max(1.0f, mlen);
            vel.x = str * s;
            vel.z = -fwd * s;
        }
        if (grounded) { grace = 0.09f; jumps_left = max_jumps; }
        if (jump_buf > 0 && (grace > 0 || jumps_left > 0)) {
            vel.y = eff_jump * (grace > 0 ? 1.0f : 0.94f);
            jump_buf = grace = 0;
            grounded = false;
            jumps_left = std::max(0, jumps_left - 1);
        }
        grace = std::max(0.0f, grace - dt);
        jump_buf = std::max(0.0f, jump_buf - dt);
        vel.y -= eff_grav * dt;

        move_axis(0, vel.x * dt);
        move_axis(2, vel.z * dt);
        grounded = false;
        move_axis(1, vel.y * dt);
        if (pos.y - 0.9f <= 0) {
            pos.y = 0.9f; if (vel.y < 0) vel.y = 0;
            grounded = true; jumps_left = max_jumps;
        }

        const V3 feet{pos.x, pos.y - 0.08f, pos.z};
        for (const auto& b : blocks) {
            if (!b.overlaps(feet, {0.42f, 0.98f, 0.42f})) continue;
            if (b.kind == BlockKind::Bounce) { vel.y = b.bounce_force; grounded = false; }
            else if (b.kind == BlockKind::Checkpoint) checkpoint = {b.center.x, b.center.y + b.half.y + 0.95f, b.center.z};
            else if (b.kind == BlockKind::Hazard && invuln <= 0) {
                --lives; combo = 1; combo_timer = 0;
                if (lives <= 0) status = 3;
                else { pos = checkpoint; vel = {}; invuln = 1.2f; }
                break;
            }
        }
        bool all = true;
        for (auto& pk : pickups) {
            if (pk.taken) continue;
            float dx = pk.pos.x - pos.x, dz = pk.pos.z - pos.z, dy = pk.pos.y - pos.y;
            if (dx * dx + dz * dz <= eff_rad * eff_rad && std::fabs(dy) <= 1.6f) {
                pk.taken = true;
                score += pts * combo;
                combo = std::min(4, combo + 1);
                combo_timer = 3.5f;
            } else all = false;
        }
        if (has_goal) {
            float dx = goal.x - pos.x, dz = goal.z - pos.z, dy = goal.y - pos.y;
            if (dx * dx + dz * dz <= 3.24f && std::fabs(dy) <= 2.4f) status = 1;
        } else if (all && !pickups.empty()) {
            status = 1;
        }
        elapsed += dt; ++ticks;
        if (status == 0 && elapsed >= time_limit) status = 2;
    }
};

// Simple crisp 5x7 uppercase bitmap font for minimal HUD & FPS counter.
const uint8_t* glyph5x7(char c) {
    static const uint8_t blank[7] = {0,0,0,0,0,0,0};
    struct Entry { char ch; uint8_t rows[7]; };
    static const Entry table[] = {
        {'0',{14,17,19,21,25,17,14}},{'1',{4,12,4,4,4,4,14}},{'2',{14,17,1,6,8,16,31}},
        {'3',{30,1,1,14,1,1,30}},{'4',{2,6,10,18,31,2,2}},{'5',{31,16,30,1,1,17,14}},
        {'6',{6,8,16,30,17,17,14}},{'7',{31,1,2,4,8,8,8}},{'8',{14,17,17,14,17,17,14}},
        {'9',{14,17,17,15,1,2,12}},{':',{0,4,4,0,4,4,0}},{'/',{1,2,2,4,8,8,16}},
        {'.',{0,0,0,0,0,12,12}},{'-',{0,0,0,31,0,0,0}},{'X',{17,17,10,4,10,17,17}},
        {'A',{14,17,17,31,17,17,17}},{'B',{30,17,17,30,17,17,30}},{'C',{14,17,16,16,16,17,14}},
        {'D',{28,18,17,17,17,18,28}},{'E',{31,16,16,30,16,16,31}},{'F',{31,16,16,30,16,16,16}},
        {'G',{14,17,16,23,17,17,14}},{'H',{17,17,17,31,17,17,17}},{'I',{14,4,4,4,4,4,14}},
        {'K',{17,18,20,24,20,18,17}},{'L',{16,16,16,16,16,16,31}},{'M',{17,27,21,21,17,17,17}},
        {'N',{17,25,21,19,17,17,17}},{'O',{14,17,17,17,17,17,14}},{'P',{30,17,17,30,16,16,16}},
        {'R',{30,17,17,30,20,18,17}},{'S',{15,16,16,14,1,1,30}},{'T',{31,4,4,4,4,4,4}},
        {'U',{17,17,17,17,17,17,14}},{'V',{17,17,17,17,17,10,4}},{'W',{17,17,17,21,21,27,17}},
        {'Y',{17,17,10,4,4,4,4}},{'!',{4,4,4,4,4,0,4}},
    };
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    for (const auto& e : table) if (e.ch == c) return e.rows;
    return blank;
}

uint32_t pack_bgra(float r, float g, float b) {
    auto srgb = [](float x) -> uint32_t {
        x = std::clamp((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f), 0.0f, 1.0f);
        x = std::pow(x, 1.0f / 2.2f);
        return static_cast<uint32_t>(std::lround(x * 255.0f));
    };
    return (srgb(r) << 16) | (srgb(g) << 8) | srgb(b) | 0xFF000000u;
}

struct Renderer3D {
    std::vector<uint32_t> fb = std::vector<uint32_t>(kW * kH, 0);
    std::vector<float> zbuf = std::vector<float>(kW * kH, 1e9f);
    V3 eye{}, right{}, up{}, fwd{};
    float focal = 0.52f;
    V3 sun = norm({-0.56f, 0.42f, 0.71f});

    void draw_text(int x, int y, const std::string& text, uint32_t color, int scale = 2) {
        int bg_w = int(text.size()) * 6 * scale + 8;
        int bg_h = 7 * scale + 8;
        for (int ry = std::max(0, y - 4); ry < std::min(kH, y - 4 + bg_h); ++ry) {
            for (int rx = std::max(0, x - 4); rx < std::min(kW, x - 4 + bg_w); ++rx) {
                uint32_t p = fb[ry * kW + rx];
                uint32_t r = ((p >> 16) & 255) / 3, g = ((p >> 8) & 255) / 3, b = (p & 255) / 3;
                fb[ry * kW + rx] = 0xFF000000u | (r << 16) | (g << 8) | b;
            }
        }
        int cx = x;
        for (char ch : text) {
            const uint8_t* rows = glyph5x7(ch);
            for (int r = 0; r < 7; ++r)
                for (int c = 0; c < 5; ++c)
                    if (rows[r] & (1 << (4 - c)))
                        for (int sy = 0; sy < scale; ++sy)
                            for (int sx = 0; sx < scale; ++sx) {
                                int px = cx + c * scale + sx, py = y + r * scale + sy;
                                if (px >= 0 && py >= 0 && px < kW && py < kH) fb[py * kW + px] = color;
                            }
            cx += 6 * scale;
        }
    }

    void draw_sky(float t) {
        float aspect = float(kW) / float(kH);
        for (int y = 0; y < kH; ++y) {
            float ny = (1.0f - 2.0f * (y + 0.5f) / kH) * focal;
            for (int x = 0; x < kW; ++x) {
                float nx = (2.0f * (x + 0.5f) / kW - 1.0f) * focal * aspect;
                V3 d = norm(fwd + right * nx + up * ny);
                float r, g, b;
                if (d.y < 0.0f) {
                    // Procedural checkered slate horizon ground.
                    float dist = -eye.y / std::min(-0.0005f, d.y);
                    float wx = eye.x + d.x * dist, wz = eye.z + d.z * dist;
                    bool even = ((int(std::floor(wx * 0.5f)) + int(std::floor(wz * 0.5f))) & 1) == 0;
                    float fog = std::clamp(1.0f - std::exp(-0.0009f * dist * dist), 0.0f, 1.0f);
                    float base_r = even ? 0.075f : 0.115f, base_g = even ? 0.092f : 0.138f, base_b = even ? 0.13f : 0.19f;
                    r = base_r * (1 - fog) + 0.54f * fog;
                    g = base_g * (1 - fog) + 0.34f * fog;
                    b = base_b * (1 - fog) + 0.24f * fog;
                    zbuf[y * kW + x] = dist < 400.0f ? dist : 400.0f;
                } else {
                    float elev = std::pow(std::clamp(d.y, 0.0f, 1.0f), 0.55f);
                    float sd = std::max(0.0f, dot(d, sun));
                    float mie = std::pow(sd, 12.0f) * 0.4f + std::pow(sd, 64.0f) * 1.1f;
                    float disk = std::pow(std::clamp((sd - 0.998f) / 0.0019f, 0.0f, 1.0f), 2.0f) * 4.0f;
                    float cloud = 0.0f;
                    if (d.y > 0.04f) {
                        float u = d.x / (d.y + 0.15f) * 1.2f + t * 0.04f;
                        float v = d.z / (d.y + 0.15f) * 1.2f;
                        float w = 0.5f + 0.5f * std::sin(u * 2.1f + std::sin(v * 1.9f)) * std::cos(v * 2.3f);
                        cloud = std::clamp((w - 0.58f) * 2.2f, 0.0f, 0.55f) * std::clamp((d.y - 0.04f) * 4.0f, 0.0f, 1.0f);
                    }
                    r = 0.68f * (1 - elev) + 0.03f * elev + (mie + disk) * 1.0f + cloud * 0.72f;
                    g = 0.38f * (1 - elev) + 0.09f * elev + (mie + disk) * 0.74f + cloud * 0.58f;
                    b = 0.22f * (1 - elev) + 0.28f * elev + (mie + disk) * 0.45f + cloud * 0.46f;
                    zbuf[y * kW + x] = 1e9f;
                }
                fb[y * kW + x] = pack_bgra(r * 0.85f, g * 0.85f, b * 0.85f);
            }
        }
    }

    bool project(const V3& p, float& sx, float& sy, float& sz) const {
        V3 rel = p - eye;
        float z = dot(rel, fwd);
        if (z < 0.2f) return false;
        float aspect = float(kW) / float(kH);
        float px = dot(rel, right) / (z * focal * aspect);
        float py = dot(rel, up) / (z * focal);
        sx = (px * 0.5f + 0.5f) * kW;
        sy = (0.5f - py * 0.5f) * kH;
        sz = z;
        return true;
    }

    void draw_tri(const V3& a, const V3& b, const V3& c, const V3& n, float cr, float cg, float cb, float emissive) {
        float ax, ay, az, bx, by, bz, cx, cy, cz;
        if (!project(a, ax, ay, az) || !project(b, bx, by, bz) || !project(c, cx, cy, cz)) return;
        float area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
        if (std::fabs(area) < 0.5f) return;
        V3 mid = (a + b + c) * (1.0f / 3.0f);
        V3 vd = norm(eye - mid);
        float nl = std::max(0.0f, dot(n, sun));
        V3 hv = norm(sun + vd);
        float spec = std::pow(std::max(0.0f, dot(n, hv)), 26.0f) * 0.45f;
        float hemi = 0.5f * n.y + 0.5f;
        float dist = len(eye - mid);
        float fog = std::clamp(1.0f - std::exp(-0.00055f * dist * dist), 0.0f, 1.0f);
        float lr = cr * (0.14f + 0.22f * hemi + 2.3f * nl) + spec * 1.0f + cr * emissive * 1.9f;
        float lg = cg * (0.16f + 0.24f * hemi + 1.8f * nl) + spec * 0.78f + cg * emissive * 1.9f;
        float lb = cb * (0.24f + 0.30f * hemi + 1.2f * nl) + spec * 0.50f + cb * emissive * 1.9f;
        uint32_t col = pack_bgra((lr * (1 - fog) + 0.54f * fog) * 0.85f,
                                 (lg * (1 - fog) + 0.34f * fog) * 0.85f,
                                 (lb * (1 - fog) + 0.24f * fog) * 0.85f);
        int x0 = std::max(0, int(std::floor(std::min({ax, bx, cx}))));
        int x1 = std::min(kW - 1, int(std::ceil(std::max({ax, bx, cx}))));
        int y0 = std::max(0, int(std::floor(std::min({ay, by, cy}))));
        int y1 = std::min(kH - 1, int(std::ceil(std::max({ay, by, cy}))));
        float inv = 1.0f / area;
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                float px = x + 0.5f, py = y + 0.5f;
                float w0 = ((bx - px) * (cy - py) - (by - py) * (cx - px)) * inv;
                float w1 = ((cx - px) * (ay - py) - (cy - py) * (ax - px)) * inv;
                float w2 = 1.0f - w0 - w1;
                if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                float z = 1.0f / (w0 / az + w1 / bz + w2 / cz);
                int idx = y * kW + x;
                if (z < zbuf[idx]) { zbuf[idx] = z; fb[idx] = col; }
            }
        }
    }

    void draw_box(const V3& c, const V3& h, float r, float g, float b, float em = 0.0f) {
        V3 v[8] = {
            {c.x - h.x, c.y - h.y, c.z - h.z}, {c.x + h.x, c.y - h.y, c.z - h.z},
            {c.x + h.x, c.y + h.y, c.z - h.z}, {c.x - h.x, c.y + h.y, c.z - h.z},
            {c.x - h.x, c.y - h.y, c.z + h.z}, {c.x + h.x, c.y - h.y, c.z + h.z},
            {c.x + h.x, c.y + h.y, c.z + h.z}, {c.x - h.x, c.y + h.y, c.z + h.z},
        };
        struct Face { int a, b, c, d; V3 n; };
        static const Face faces[6] = {
            {4,5,6,7,{0,0,1}}, {1,0,3,2,{0,0,-1}},
            {5,1,2,6,{1,0,0}}, {0,4,7,3,{-1,0,0}},
            {7,6,2,3,{0,1,0}}, {0,1,5,4,{0,-1,0}},
        };
        for (const auto& f : faces) {
            draw_tri(v[f.a], v[f.b], v[f.c], f.n, r, g, b, em);
            draw_tri(v[f.a], v[f.c], v[f.d], f.n, r, g, b, em);
        }
    }

    void render(const GameState& g, bool show_fps, int fps) {
        V3 target{g.pos.x, g.pos.y + 0.6f, g.pos.z};
        eye = {target.x, target.y + 3.4f, target.z + 7.8f};
        fwd = norm(target - eye);
        right = norm(cross(fwd, {0, 1, 0}));
        up = cross(right, fwd);
        draw_sky(g.elapsed);

        for (const auto& pr : g.props) {
            draw_box(pr.center, {pr.size.x * 0.5f, pr.size.y * 0.5f, pr.size.z * 0.5f},
                     pr.beacon ? 0.16f : 0.10f, pr.beacon ? 0.24f : 0.12f, pr.beacon ? 0.34f : 0.17f, 0.0f);
            if (pr.beacon) draw_box({pr.center.x, pr.size.y + 0.35f, pr.center.z}, {0.25f, 0.25f, 0.25f}, 0.2f, 0.88f, 1.0f, 1.0f);
        }
        for (const auto& b : g.blocks) {
            if (b.kind == BlockKind::Moving) draw_box(b.center, b.half, 0.18f, 0.44f, 0.76f, 0.12f);
            else if (b.kind == BlockKind::Bounce) draw_box(b.center, b.half, 0.14f, 0.94f, 0.50f, 0.55f);
            else if (b.kind == BlockKind::Hazard) draw_box(b.center, b.half, 0.96f, 0.16f, 0.22f, 0.75f);
            else if (b.kind == BlockKind::Checkpoint) draw_box(b.center, b.half, 0.98f, 0.76f, 0.18f, 0.45f);
            else draw_box(b.center, b.half, 0.16f, 0.20f, 0.28f, 0.0f);
        }
        if (g.has_goal) draw_box({g.goal.x, g.goal.y + 0.5f, g.goal.z}, {1.1f, 1.5f, 0.2f}, 0.15f, 0.96f, 0.78f, 0.85f);
        for (size_t i = 0; i < g.pickups.size(); ++i) {
            if (g.pickups[i].taken) continue;
            float bob = std::sin(g.elapsed * 3.0f + float(i) * 0.9f) * 0.14f;
            draw_box({g.pickups[i].pos.x, g.pickups[i].pos.y + bob, g.pickups[i].pos.z}, {0.26f, 0.26f, 0.26f}, 0.15f, 0.95f, 0.88f, 0.95f);
        }
        // Player shadow + glowing hero character
        draw_box({g.pos.x, 0.02f, g.pos.z}, {0.42f, 0.01f, 0.42f}, 0.01f, 0.01f, 0.02f, 0.0f);
        bool blink = (g.invuln > 0.0f) && (int(g.invuln * 16.0f) & 1);
        if (!blink) {
            draw_box(g.pos, {0.38f, 0.82f, 0.38f}, 0.95f, 0.58f, 0.20f, 0.25f);
            draw_box({g.pos.x, g.pos.y + 0.62f, g.pos.z}, {0.46f, 0.12f, 0.46f}, 0.26f, 0.86f, 1.0f, 0.45f);
        }

        // Real-game minimal HUD.
        int taken = 0;
        for (const auto& pk : g.pickups) if (pk.taken) ++taken;
        std::string hud = "SCORE " + std::to_string(g.score) +
                          "  LIVES " + std::to_string(g.lives) +
                          "  " + std::to_string(taken) + "/" + std::to_string(g.pickups.size()) +
                          "  TIME " + std::to_string(std::max(0, int(g.time_limit - g.elapsed)));
        draw_text(14, kH - 28, hud, 0xFFE8F1FAu, 2);

        // In the real exported game, F3 ONLY shows FPS!
        if (show_fps) {
            draw_text(14, 14, "FPS: " + std::to_string(fps), 0xFF38F2A2u, 2);
        }
        if (g.status == 1) draw_text(kW / 2 - 110, kH / 2 - 12, "YOU WIN! R TO RESTART", 0xFF38F2A2u, 2);
        else if (g.status == 2) draw_text(kW / 2 - 120, kH / 2 - 12, "TIME OUT! R TO RESTART", 0xFFF59E0Bu, 2);
        else if (g.status == 3) draw_text(kW / 2 - 120, kH / 2 - 12, "GAME OVER! R TO RESTART", 0xFFFB7185u, 2);
    }
};

#ifdef _WIN32
Renderer3D* g_ren = nullptr;
bool g_show_fps = false;
bool g_jump_queued = false;
bool g_restart_queued = false;
bool g_quit = false;

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_DESTROY || msg == WM_CLOSE) { g_quit = true; PostQuitMessage(0); return 0; }
    if (msg == WM_KEYDOWN) {
        if (wp == VK_F3 && !(lp & (1 << 30))) g_show_fps = !g_show_fps;
        if (wp == VK_SPACE && !(lp & (1 << 30))) g_jump_queued = true;
        if (wp == 'R' && !(lp & (1 << 30))) g_restart_queued = true;
        if (wp == VK_ESCAPE) { g_quit = true; PostQuitMessage(0); }
        return 0;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        if (g_ren) {
            RECT rc{}; GetClientRect(hwnd, &rc);
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = kW;
            bmi.bmiHeader.biHeight = -kH;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            StretchDIBits(hdc, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                          0, 0, kW, kH, g_ren->fb.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
#endif

} // namespace

int main(int argc, char** argv) {
    std::filesystem::path exe_dir = std::filesystem::current_path();
    if (argc > 0 && argv[0]) {
        auto parent = std::filesystem::path(argv[0]).parent_path();
        if (!parent.empty()) exe_dir = parent;
    }
    GameState game;
    game.load_from_dir(exe_dir);
    Renderer3D renderer;

    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--selftest") {
            for (int t = 0; t < 60; ++t) game.update(1.0f / 60.0f, 1.0f, 0.0f, t == 10, false);
            renderer.render(game, true, 60);
            int varied = 0;
            uint32_t first = renderer.fb[0];
            for (size_t k = 0; k < renderer.fb.size(); k += 97) if (renderer.fb[k] != first) ++varied;
            bool ok = varied > 20 && game.ticks >= 1;
            std::cout << "{\"passed\": " << (ok ? "true" : "false")
                      << ", \"title\": \"" << game.title
                      << "\", \"seed\": " << game.seed
                      << ", \"ticks\": " << game.ticks
                      << ", \"status\": " << game.status
                      << ", \"score\": " << game.score
                      << ", \"varied_pixels\": " << varied << "}\n";
            return ok ? 0 : 1;
        }
    }

#ifdef _WIN32
    g_ren = &renderer;
    WNDCLASSW wc{};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"NeonStandaloneGame";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    std::wstring wtitle(game.title.begin(), game.title.end());
    HWND hwnd = CreateWindowW(wc.lpszClassName, wtitle.c_str(), WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                              CW_USEDEFAULT, CW_USEDEFAULT, 1280, 720, nullptr, nullptr, wc.hInstance, nullptr);
    auto last = std::chrono::steady_clock::now();
    float fps_accum = 0.0f; int fps_frames = 0, fps_display = 60;
    while (!g_quit && hwnd) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        auto now = std::chrono::steady_clock::now();
        float dt = std::chrono::duration<float>(now - last).count();
        last = now;
        fps_accum += dt; ++fps_frames;
        if (fps_accum >= 0.4f) {
            fps_display = std::max(1, int(std::round(fps_frames / fps_accum)));
            fps_accum = 0.0f; fps_frames = 0;
        }
        if (g_restart_queued) { game.restart(); g_restart_queued = false; }
        float fwd = ((GetAsyncKeyState('W') & 0x8000) || (GetAsyncKeyState(VK_UP) & 0x8000) ? 1.0f : 0.0f) -
                    ((GetAsyncKeyState('S') & 0x8000) || (GetAsyncKeyState(VK_DOWN) & 0x8000) ? 1.0f : 0.0f);
        float str = ((GetAsyncKeyState('D') & 0x8000) || (GetAsyncKeyState(VK_RIGHT) & 0x8000) ? 1.0f : 0.0f) -
                    ((GetAsyncKeyState('A') & 0x8000) || (GetAsyncKeyState(VK_LEFT) & 0x8000) ? 1.0f : 0.0f);
        bool sprint = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        bool j = g_jump_queued; g_jump_queued = false;
        game.update(dt, fwd, str, j, sprint);
        renderer.render(game, g_show_fps, fps_display);
        InvalidateRect(hwnd, nullptr, FALSE);
        UpdateWindow(hwnd);
        Sleep(16);
    }
    return 0;
#else
    return 0;
#endif
}
