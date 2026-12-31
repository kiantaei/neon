// =============================================================================
// NEON Standalone Native Game Executable (Win32 + Shared neon_render.dll PBR)
// =============================================================================
// Loads `neon_render.dll` beside the executable so exported games render with
// the EXACT SAME PBR / BVH / ray-traced glossy reflection / soft shadow /
// smooth sphere / .model.json hero / HDR bloom / fBM cloud / FXAA pipeline as
// the NEON IDE Studio viewport.
//
// Also includes zero-dependency procedural Win32 audio FX, camera orbit (Q/E),
// live quality switching (1-5), atmosphere cycling (T), HDR particle bursts,
// and an honest built-in software fallback if `neon_render.dll` is removed.
//
// In the real exported game, F3 ONLY toggles the FPS counter.
// =============================================================================
#include "neon_game.h"
#include "neon_plugin.h"
#include "plugins/plugin.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>
#include <d2d1.h>
#endif

namespace {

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

// ---- Dynamic C ABI bindings for neon_render.dll -----------------------------
struct NeonBlockState { float x, y, z; };
struct NeonParticleState { float x, y, z, r, g, b, size, fade; };
struct NeonGameFrameParams {
    float player_x, player_y, player_z;
    float cam_yaw, cam_pitch, cam_distance;
    float elapsed, invuln;
    uint32_t atmosphere, quality;
    uint32_t width, height;
    uint32_t block_count, pickup_count, particle_count;
    const NeonBlockState* blocks;
    const uint8_t* pickups_taken;
    const NeonParticleState* particles;
};

using CreateFn = void* (*)(const char*);
using RenderFn = int (*)(void*, const NeonGameFrameParams*, uint8_t*);
using DestroyFn = void (*)(void*);

struct SharedRenderer {
#ifdef _WIN32
    HMODULE dll = nullptr;
#endif
    void* ctx = nullptr;
    CreateFn create = nullptr;
    RenderFn render = nullptr;
    DestroyFn destroy = nullptr;

    bool load(const std::filesystem::path& exe_dir) {
#ifdef _WIN32
        auto path = exe_dir / "neon_render.dll";
        if (!std::filesystem::is_regular_file(path)) return false;
        dll = LoadLibraryW(path.wstring().c_str());
        if (!dll) return false;
        create = reinterpret_cast<CreateFn>(GetProcAddress(dll, "neon_game_renderer_create"));
        render = reinterpret_cast<RenderFn>(GetProcAddress(dll, "neon_game_renderer_render"));
        destroy = reinterpret_cast<DestroyFn>(GetProcAddress(dll, "neon_game_renderer_destroy"));
        if (!create || !render || !destroy) { FreeLibrary(dll); dll = nullptr; return false; }
        auto u8 = exe_dir.u8string();
        std::string dir_utf8(reinterpret_cast<const char*>(u8.data()), u8.size());
        ctx = create(dir_utf8.c_str());
        if (!ctx) { FreeLibrary(dll); dll = nullptr; return false; }
        return true;
#else
        (void)exe_dir;
        return false;
#endif
    }

    bool active() const { return ctx != nullptr && render != nullptr; }

    ~SharedRenderer() {
        if (ctx && destroy) destroy(ctx);
#ifdef _WIN32
        if (dll) FreeLibrary(dll);
#endif
    }
};

// ---- Bounded RAII Procedural Audio Worker (zero leaked threads/handles) ----
struct AudioFx {
#ifdef _WIN32
    struct Tone { float f0, f1, sec, vol; };
    std::mutex mu;
    std::condition_variable cv;
    std::deque<Tone> queue;
    bool stopping = false;
    std::thread worker;
    bool started = false;

    void ensure_started() {
        if (started) return;
        started = true;
        worker = std::thread([this]() {
            std::vector<int16_t> pcm;
            for (;;) {
                Tone tone{};
                {
                    std::unique_lock<std::mutex> lock(mu);
                    cv.wait(lock, [this]() { return stopping || !queue.empty(); });
                    if (stopping && queue.empty()) return;
                    tone = queue.front();
                    queue.pop_front();
                }
                const int rate = 22050;
                const int samples = std::max(64, int(rate * tone.sec));
                pcm.resize(size_t(samples));
                float phase = 0.0f;
                for (int i = 0; i < samples; ++i) {
                    float t = float(i) / float(samples);
                    float f = tone.f0 + (tone.f1 - tone.f0) * t;
                    phase += 2.0f * kPi * f / float(rate);
                    float env = (1.0f - t) * std::min(1.0f, t * 22.0f);
                    float wave = std::sin(phase) * 0.7f + std::sin(phase * 2.0f) * 0.2f;
                    pcm[size_t(i)] = static_cast<int16_t>(std::clamp(wave * env * tone.vol, -1.0f, 1.0f) * 30000.0f);
                }
                WAVEFORMATEX fmt{};
                fmt.wFormatTag = WAVE_FORMAT_PCM;
                fmt.nChannels = 1;
                fmt.nSamplesPerSec = rate;
                fmt.wBitsPerSample = 16;
                fmt.nBlockAlign = 2;
                fmt.nAvgBytesPerSec = rate * 2;
                HWAVEOUT hwo = nullptr;
                if (waveOutOpen(&hwo, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR) {
                    WAVEHDR hdr{};
                    hdr.lpData = reinterpret_cast<LPSTR>(pcm.data());
                    hdr.dwBufferLength = DWORD(pcm.size() * sizeof(int16_t));
                    if (waveOutPrepareHeader(hwo, &hdr, sizeof(hdr)) == MMSYSERR_NOERROR) {
                        if (waveOutWrite(hwo, &hdr, sizeof(hdr)) == MMSYSERR_NOERROR) {
                            const int wait_ms = int(tone.sec * 1000.0f) + 35;
                            std::unique_lock<std::mutex> lock(mu);
                            cv.wait_for(lock, std::chrono::milliseconds(wait_ms), [this]() { return stopping; });
                            if (stopping) waveOutReset(hwo);
                        }
                        waveOutUnprepareHeader(hwo, &hdr, sizeof(hdr));
                    }
                    waveOutClose(hwo);
                }
            }
        });
    }

    void play(float f0, float f1, float sec, float vol, bool enabled) {
        if (!enabled) return;
        std::lock_guard<std::mutex> lock(mu);
        if (stopping) return;
        ensure_started();
        if (queue.size() >= 6) queue.pop_front();
        queue.push_back({f0, f1, sec, vol});
        cv.notify_one();
    }

    void shutdown() {
        std::thread to_join;
        {
            std::lock_guard<std::mutex> lock(mu);
            if (!started) return;
            stopping = true;
            queue.clear();
            cv.notify_all();
            to_join = std::move(worker);
            started = false;
        }
        if (to_join.joinable()) to_join.join();
    }

    ~AudioFx() { shutdown(); }
#else
    void play(float, float, float, float, bool) {}
    void shutdown() {}
#endif
};

AudioFx& audio_fx() {
    static AudioFx fx;
    return fx;
}

void play_tone(float freq_start, float freq_end, float seconds, float volume, bool enabled) {
    audio_fx().play(freq_start, freq_end, seconds, volume, enabled);
}

// ---- Minimal JSON helpers ---------------------------------------------------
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
struct Particle { V3 pos, vel; float r, g, b, life, max_life, size; };

struct GameState {
    std::string title = "NEON Game";
    float gravity = 22.0f, speed = 6.0f, jump = 8.2f, friction = 12.0f;
    float pickup_radius = 0.8f, time_limit = 90.0f, sprint_mult = 1.55f, goal_radius = 1.8f;
    uint64_t seed = 421337;
    int lives_max = 3, max_jumps = 2, pickup_value = 10;

    V3 spawn{0, 0.9f, 6.0f};
    V3 checkpoint{0, 0.9f, 6.0f};
    bool has_goal = false;
    V3 goal{0, 1.5f, -10.0f};
    std::vector<Block> blocks;
    std::vector<Pickup> pickups;
    std::vector<Particle> particles;

    V3 pos{0, 0.9f, 6.0f};
    V3 vel{0, 0, 0};
    bool grounded = true;
    bool sound_enabled = true;
    int lives = 3, jumps_left = 2, score = 0, combo = 1, ticks = 0;
    float elapsed = 0, grace = 0, jump_buf = 0, combo_timer = 0, invuln = 0;
    int status = 0; // 0=running, 1=won, 2=timeout, 3=lost
    // Native plugin DLLs loaded from plugins/ beside the exe.
    neon::plugins::PluginManager plugins;
    neon::plugins::PluginLoadReport plugin_report;

    void emit_burst(const V3& o, float r, float g, float b, int count, float spd) {
        uint64_t st = seed ^ (uint64_t(ticks) * 997ULL + particles.size());
        auto next_f = [&]() {
            st += 0x9e3779b97f4a7c15ULL;
            uint64_t z = st;
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
            return float((z ^ (z >> 31)) >> 40) / float(1u << 24);
        };
        for (int i = 0; i < count && particles.size() < 96; ++i) {
            float a = next_f() * 2.0f * kPi;
            float el = 0.25f + next_f() * 0.9f;
            float sp = spd * (0.55f + next_f() * 0.75f);
            particles.push_back({o, {std::cos(a) * sp, el * sp, std::sin(a) * sp}, r, g, b,
                                 0.55f + next_f() * 0.35f, 0.85f, 0.08f + next_f() * 0.07f});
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
            if (json_find_key(cfg, "pickup_value", 0, cfg.size(), p) && json_number(cfg, p, f)) pickup_value = std::clamp(int(f), 1, 1000);
            if (json_find_key(cfg, "goal_radius", 0, cfg.size(), p) && json_number(cfg, p, f)) goal_radius = std::clamp(f, 0.5f, 10.0f);
            if (json_find_key(cfg, "sound_enabled", 0, cfg.size(), p) && cfg.compare(p, 5, "false") == 0) sound_enabled = false;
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
        restart();
    }

    void restart() {
        pos = checkpoint = spawn;
        vel = {};
        particles.clear();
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
                next.y = top + 0.9f; vel.y = 0; grounded = true; jumps_left = max_jumps; continue;
            }
            if (axis == 0) { next.x = pos.x; vel.x = 0; }
            else if (axis == 1) { next.y = pos.y; vel.y = 0; }
            else { next.z = pos.z; vel.z = 0; }
        }
        pos = next;
    }

    void update(float dt, float fwd, float str, bool jump_edge, bool sprint, float cam_yaw) {
        if (status != 0) return;
        dt = std::clamp(dt, 0.0f, 0.05f);
        for (auto& pt : particles) {
            pt.life -= dt; pt.vel.y -= 14.0f * dt; pt.pos = pt.pos + pt.vel * dt;
        }
        particles.erase(std::remove_if(particles.begin(), particles.end(),
                        [](const Particle& pt) { return pt.life <= 0.0f; }), particles.end());

        int taken_count = 0;
        for (const auto& p : pickups) if (p.taken) ++taken_count;
        NeonFrame nf{pos.x, pos.y, pos.z, elapsed, fwd, str, grounded ? 1 : 0, jump_edge ? 1 : 0,
                     taken_count, speed, jump, gravity, pickup_radius, pickup_value};
        neon_tick(&nf);
        // Native C++ plugin DLLs (plugins/ folder, enabled in
        // logic/plugins.json) adjust the outputs after your game code.
        // The loader clamps after every plugin tick.
        {
            NeonPluginFrame pf{};
            pf.x = nf.x; pf.y = nf.y; pf.z = nf.z;
            pf.elapsed = nf.elapsed; pf.dt = dt;
            pf.forward = nf.forward; pf.strafe = nf.strafe;
            pf.grounded = nf.grounded; pf.jump_pressed = nf.jump_pressed;
            pf.sprint = sprint ? 1 : 0; pf.pickups = nf.pickups;
            pf.speed = nf.speed; pf.jump = nf.jump; pf.gravity = nf.gravity;
            pf.pickup_radius = nf.pickup_radius; pf.points_per_pickup = nf.points_per_pickup;
            plugins.tick(pf);
            nf.speed = pf.speed; nf.jump = pf.jump; nf.gravity = pf.gravity;
            nf.pickup_radius = pf.pickup_radius; nf.points_per_pickup = pf.points_per_pickup;
        }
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
            V3 prev = b.center, next = b.base;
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
            float cy = std::cos(cam_yaw), sy = std::sin(cam_yaw);
            vel.x = (str * cy - fwd * sy) * s;
            vel.z = (-fwd * cy - str * sy) * s;
        }
        if (grounded) { grace = 0.09f; jumps_left = max_jumps; }
        if (jump_buf > 0 && (grace > 0 || jumps_left > 0)) {
            vel.y = eff_jump * (grace > 0 ? 1.0f : 0.94f);
            jump_buf = grace = 0; grounded = false;
            jumps_left = std::max(0, jumps_left - 1);
            play_tone(240.0f, 520.0f, 0.09f, 0.25f, sound_enabled);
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
            if (b.kind == BlockKind::Bounce) {
                vel.y = b.bounce_force; grounded = false;
                emit_burst(pos, 0.16f, 0.98f, 0.52f, 14, 5.2f);
                play_tone(220.0f, 820.0f, 0.14f, 0.30f, sound_enabled);
            } else if (b.kind == BlockKind::Checkpoint) {
                V3 next{b.center.x, b.center.y + b.half.y + 0.95f, b.center.z};
                if (len(next - checkpoint) > 0.2f) {
                    checkpoint = next;
                    emit_burst(next, 1.0f, 0.78f, 0.20f, 16, 4.4f);
                    play_tone(523.0f, 784.0f, 0.18f, 0.28f, sound_enabled);
                }
            } else if (b.kind == BlockKind::Hazard && invuln <= 0) {
                emit_burst(pos, 1.0f, 0.18f, 0.25f, 18, 6.0f);
                play_tone(190.0f, 75.0f, 0.20f, 0.38f, sound_enabled);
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
                emit_burst(pk.pos, 0.18f, 0.96f, 0.92f, 14, 4.8f);
                play_tone(520.0f + combo * 110.0f, 760.0f + combo * 140.0f, 0.12f, 0.28f, sound_enabled);
                score += pts * combo;
                combo = std::min(4, combo + 1);
                combo_timer = 3.5f;
            } else all = false;
        }
        if (has_goal) {
            float dx = goal.x - pos.x, dz = goal.z - pos.z, dy = goal.y - pos.y;
            if (dx * dx + dz * dz <= goal_radius * goal_radius && std::fabs(dy) <= 2.4f) {
                status = 1;
                emit_burst(pos, 0.2f, 0.98f, 0.85f, 28, 6.5f);
                play_tone(523.0f, 1046.0f, 0.30f, 0.35f, sound_enabled);
            }
        } else if (all && !pickups.empty()) {
            status = 1;
            emit_burst(pos, 0.2f, 0.98f, 0.85f, 28, 6.5f);
            play_tone(523.0f, 1046.0f, 0.30f, 0.35f, sound_enabled);
        }
        elapsed += dt; ++ticks;
        if (status == 0 && elapsed >= time_limit) status = 2;
    }
};

// Crisp 5x7 bitmap font for minimal HUD & FPS counter.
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
        {'Q',{14,17,17,17,21,18,13}},{'R',{30,17,17,30,20,18,17}},{'S',{15,16,16,14,1,1,30}},
        {'T',{31,4,4,4,4,4,4}},{'U',{17,17,17,17,17,17,14}},{'V',{17,17,17,17,17,10,4}},
        {'W',{17,17,17,21,21,27,17}},{'Y',{17,17,10,4,4,4,4}},{'!',{4,4,4,4,4,0,4}},
    };
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    for (const auto& e : table) if (e.ch == c) return e.rows;
    return blank;
}

void draw_text_bgra(std::vector<uint32_t>& fb, int w, int h, int x, int y, const std::string& text, uint32_t color, int scale = 2) {
    int bg_w = int(text.size()) * 6 * scale + 12;
    int bg_h = 7 * scale + 10;
    for (int ry = std::max(0, y - 5); ry < std::min(h, y - 5 + bg_h); ++ry) {
        for (int rx = std::max(0, x - 6); rx < std::min(w, x - 6 + bg_w); ++rx) {
            uint32_t p = fb[ry * w + rx];
            uint32_t r = ((p >> 16) & 255) / 4, g = ((p >> 8) & 255) / 4, b = (p & 255) / 4;
            fb[ry * w + rx] = 0xFF000000u | (r << 16) | (g << 8) | b;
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
                            if (px >= 0 && py >= 0 && px < w && py < h) fb[py * w + px] = color;
                        }
        cx += 6 * scale;
    }
}

struct FrameHost {
    int width = 640;
    int height = 360;
    std::vector<uint32_t> fb;
    std::vector<NeonBlockState> bstates;
    std::vector<uint8_t> ptaken;
    std::vector<NeonParticleState> sparks;
    SharedRenderer shared;
    uint32_t quality = 2;    // High
    uint32_t atmosphere = 0; // Golden Hour
    float cam_yaw = 0.0f;

    FrameHost() : fb(width * height, 0) {}

    void fallback_render(const GameState& g) {
        // Honest fallback only if neon_render.dll is missing beside the .exe.
        for (int y = 0; y < height; ++y) {
            float t = float(y) / float(height);
            uint32_t r = uint32_t(120 * (1 - t) + 28 * t);
            uint32_t gg = uint32_t(102 * (1 - t) + 34 * t);
            uint32_t b = uint32_t(128 * (1 - t) + 52 * t);
            for (int x = 0; x < width; ++x) fb[y * width + x] = 0xFF000000u | (r << 16) | (gg << 8) | b;
        }
        draw_text_bgra(fb, width, height, 20, height / 2 - 12, "NEON_RENDER.DLL MISSING - FALLBACK VIEW", 0xFFF59E0Bu, 2);
        (void)g;
    }

    void render(const GameState& g, bool show_fps, int fps) {
        if (shared.active()) {
            bstates.clear();
            bstates.reserve(g.blocks.size());
            for (const auto& b : g.blocks) bstates.push_back({b.center.x, b.center.y, b.center.z});
            ptaken.clear();
            ptaken.reserve(g.pickups.size());
            for (const auto& p : g.pickups) ptaken.push_back(p.taken ? 1 : 0);
            sparks.clear();
            sparks.reserve(g.particles.size());
            for (const auto& pt : g.particles) {
                float fade = std::clamp(pt.life / std::max(0.01f, pt.max_life), 0.0f, 1.0f);
                sparks.push_back({pt.pos.x, pt.pos.y, pt.pos.z, pt.r, pt.g, pt.b, pt.size, fade});
            }
            NeonGameFrameParams params{
                g.pos.x, g.pos.y, g.pos.z,
                cam_yaw, 0.38f, 6.8f,
                g.elapsed, g.invuln,
                atmosphere, quality,
                uint32_t(width), uint32_t(height),
                uint32_t(bstates.size()), uint32_t(ptaken.size()), uint32_t(sparks.size()),
                bstates.empty() ? nullptr : bstates.data(),
                ptaken.empty() ? nullptr : ptaken.data(),
                sparks.empty() ? nullptr : sparks.data()
            };
            shared.render(shared.ctx, &params, reinterpret_cast<uint8_t*>(fb.data()));
        } else {
            fallback_render(g);
        }

        int taken = 0;
        for (const auto& pk : g.pickups) if (pk.taken) ++taken;
        std::string hud = "SCORE " + std::to_string(g.score) +
                          " X" + std::to_string(g.combo) +
                          "  LIVES " + std::to_string(g.lives) +
                          "  " + std::to_string(taken) + "/" + std::to_string(g.pickups.size()) +
                          "  TIME " + std::to_string(std::max(0, int(g.time_limit - g.elapsed)));
        draw_text_bgra(fb, width, height, 14, height - 30, hud, 0xFFEBF3FCu, 2);

        // In the real exported game, F3 ONLY shows FPS!
        if (show_fps) {
            draw_text_bgra(fb, width, height, 14, 14, "FPS: " + std::to_string(fps), 0xFF34D399u, 2);
        }
        if (g.status == 1) draw_text_bgra(fb, width, height, width / 2 - 140, height / 2 - 12, "YOU WIN! R TO RESTART", 0xFF34D399u, 2);
        else if (g.status == 2) draw_text_bgra(fb, width, height, width / 2 - 150, height / 2 - 12, "TIME OUT! R TO RESTART", 0xFFF59E0Bu, 2);
        else if (g.status == 3) draw_text_bgra(fb, width, height, width / 2 - 155, height / 2 - 12, "GAME OVER! R TO RESTART", 0xFFFB7185u, 2);
    }
};

#ifdef _WIN32
// Hardware-accelerated Direct2D presenter (uses the GPU for bitmap upload,
// bilinear scaling, and VSync presentation; falls back cleanly to GDI).
struct GpuPresenter {
    ID2D1Factory* factory = nullptr;
    ID2D1HwndRenderTarget* target = nullptr;
    ID2D1Bitmap* bitmap = nullptr;
    UINT32 bmp_w = 0;
    UINT32 bmp_h = 0;

    void init() {
        if (!factory) {
            D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &factory);
        }
    }

    void discard_target() {
        if (bitmap) { bitmap->Release(); bitmap = nullptr; }
        if (target) { target->Release(); target = nullptr; }
        bmp_w = bmp_h = 0;
    }

    void shutdown() {
        discard_target();
        if (factory) { factory->Release(); factory = nullptr; }
    }

    bool ensure_target(HWND hwnd, UINT32 w, UINT32 h) {
        if (!factory) init();
        if (!factory) return false;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        UINT32 cw = std::max<UINT32>(1, UINT32(rc.right - rc.left));
        UINT32 ch = std::max<UINT32>(1, UINT32(rc.bottom - rc.top));
        if (!target) {
            D2D1_RENDER_TARGET_PROPERTIES rt_props = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
            D2D1_HWND_RENDER_TARGET_PROPERTIES hwnd_props = D2D1::HwndRenderTargetProperties(
                hwnd, D2D1::SizeU(cw, ch), D2D1_PRESENT_OPTIONS_NONE);
            if (FAILED(factory->CreateHwndRenderTarget(rt_props, hwnd_props, &target))) {
                target = nullptr;
                return false;
            }
        }
        if (!bitmap || bmp_w != w || bmp_h != h) {
            if (bitmap) { bitmap->Release(); bitmap = nullptr; }
            D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
            if (FAILED(target->CreateBitmap(D2D1::SizeU(w, h), props, &bitmap))) {
                bitmap = nullptr;
                return false;
            }
            bmp_w = w; bmp_h = h;
        }
        return true;
    }

    void resize(HWND hwnd) {
        if (!target) return;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        UINT32 cw = std::max<UINT32>(1, UINT32(rc.right - rc.left));
        UINT32 ch = std::max<UINT32>(1, UINT32(rc.bottom - rc.top));
        if (target->Resize(D2D1::SizeU(cw, ch)) == D2DERR_RECREATE_TARGET) {
            discard_target();
        }
    }

    bool present(HWND hwnd, const uint32_t* bgra, int w, int h) {
        if (!ensure_target(hwnd, UINT32(w), UINT32(h))) return false;
        D2D1_RECT_U dst_rect = D2D1::RectU(0, 0, UINT32(w), UINT32(h));
        HRESULT hr = bitmap->CopyFromMemory(&dst_rect, bgra, UINT32(w * 4));
        if (FAILED(hr)) {
            if (hr == D2DERR_RECREATE_TARGET) discard_target();
            return false;
        }
        D2D1_SIZE_F sz = target->GetSize();
        target->BeginDraw();
        target->DrawBitmap(bitmap, D2D1::RectF(0.0f, 0.0f, sz.width, sz.height),
                           1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        hr = target->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            discard_target();
        }
        return SUCCEEDED(hr);
    }

    ~GpuPresenter() { shutdown(); }
};

FrameHost* g_host = nullptr;
GpuPresenter g_gpu;
bool g_show_fps = false;
bool g_jump_queued = false;
bool g_restart_queued = false;
bool g_quit = false;
bool g_fullscreen = false;
WINDOWPLACEMENT g_prev_wp{sizeof(WINDOWPLACEMENT)};

void toggle_fullscreen(HWND hwnd) {
    DWORD style = GetWindowLongW(hwnd, GWL_STYLE);
    if (!g_fullscreen) {
        MONITORINFO mi{sizeof(MONITORINFO)};
        if (GetWindowPlacement(hwnd, &g_prev_wp) &&
            GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            SetWindowLongW(hwnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
            SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                         mi.rcMonitor.right - mi.rcMonitor.left,
                         mi.rcMonitor.bottom - mi.rcMonitor.top,
                         SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            g_fullscreen = true;
        }
    } else {
        SetWindowLongW(hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(hwnd, &g_prev_wp);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        g_fullscreen = false;
    }
}

bool g_mute_toggle = false;

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_DESTROY || msg == WM_CLOSE) {
        g_quit = true;
        g_gpu.discard_target();
        PostQuitMessage(0);
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_SIZE) { g_gpu.resize(hwnd); return 0; }
    if (msg == WM_KEYDOWN) {
        if (wp == VK_F3 && !(lp & (1 << 30))) g_show_fps = !g_show_fps;
        if (wp == VK_F11 && !(lp & (1 << 30))) toggle_fullscreen(hwnd);
        if (wp == 'M' && !(lp & (1 << 30))) g_mute_toggle = true;
        if (wp == VK_SPACE && !(lp & (1 << 30))) g_jump_queued = true;
        if (wp == 'R' && !(lp & (1 << 30))) g_restart_queued = true;
        if (wp == 'T' && !(lp & (1 << 30)) && g_host) g_host->atmosphere = (g_host->atmosphere + 1) % 4;
        if (wp >= '1' && wp <= '5' && g_host) g_host->quality = uint32_t(wp - '1');
        if (wp == VK_ESCAPE) { g_quit = true; PostQuitMessage(0); }
        return 0;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        if (g_host && !g_gpu.present(hwnd, g_host->fb.data(), g_host->width, g_host->height)) {
            RECT rc{}; GetClientRect(hwnd, &rc);
            SetStretchBltMode(hdc, COLORONCOLOR);
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = g_host->width;
            bmi.bmiHeader.biHeight = -g_host->height;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            StretchDIBits(hdc, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                          0, 0, g_host->width, g_host->height,
                          g_host->fb.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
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
    // Load native plugin DLLs from plugins/ beside the exe; which ones tick
    // is decided by logic/plugins.json (missing config = all enabled).
    {
        auto base_u8 = exe_dir.u8string();
        std::string base_dir(reinterpret_cast<const char*>(base_u8.data()), base_u8.size());
        std::string plugins_json = read_file(exe_dir / "logic" / "plugins.json");
        auto enabled_ids = neon::plugins::enabled_plugin_ids(plugins_json);
        game.plugin_report = game.plugins.load_from_dir(
            (exe_dir / "plugins").string(), enabled_ids, base_dir);
        for (const auto& warning : game.plugin_report.warnings) {
            std::cout << "[neon] " << warning << "\n";
        }
        for (const auto& error : game.plugin_report.errors) {
            std::cout << "[neon] plugin error: " << error << "\n";
        }
    }
    FrameHost host;
    const bool using_shared = host.shared.load(exe_dir);

    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--selftest") {
            game.sound_enabled = false;
            for (int t = 0; t < 60; ++t) game.update(1.0f / 60.0f, 1.0f, 0.0f, t == 10, false, 0.0f);
            host.render(game, true, 60);
            int varied = 0;
            uint32_t first = host.fb[0];
            for (size_t k = 0; k < host.fb.size(); k += 97) if (host.fb[k] != first) ++varied;
            bool ok = varied > 20 && game.ticks >= 1;
#ifdef _WIN32
            ok = ok && using_shared;
#endif
            std::cout << "{\"passed\": " << (ok ? "true" : "false")
                      << ", \"renderer\": \"" << (using_shared ? "neon_render.dll" : "fallback")
                      << "\", \"title\": \"" << game.title
                      << "\", \"seed\": " << game.seed
                      << ", \"ticks\": " << game.ticks
                      << ", \"varied_pixels\": " << varied
                      << ", \"plugins\": " << game.plugin_report.enabled_count()
                      << ", \"plugin_ids\": [";
            bool first_id = true;
            for (const auto& plugin : game.plugin_report.plugins) {
                if (!plugin.loaded || !plugin.enabled) continue;
                if (!first_id) std::cout << ", ";
                first_id = false;
                std::cout << "\"" << plugin.id << "\"";
            }
            std::cout << "]}\n";
            game.plugins.shutdown();
            return ok ? 0 : 1;
        }
    }

#ifdef _WIN32
    timeBeginPeriod(1);
    g_host = &host;
    g_gpu.init();
    WNDCLASSW wc{};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"NeonStandaloneGame";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    std::wstring wtitle(game.title.begin(), game.title.end());
    HWND hwnd = CreateWindowW(wc.lpszClassName, wtitle.c_str(), WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                              CW_USEDEFAULT, CW_USEDEFAULT, 1280, 720, nullptr, nullptr, wc.hInstance, nullptr);
    constexpr float kFixedDt = 1.0f / 60.0f;
    constexpr auto kFrameBudget = std::chrono::microseconds(16667);
    auto last = std::chrono::steady_clock::now();
    auto next_frame = last + kFrameBudget;
    float accum = 0.0f;
    float fps_accum = 0.0f;
    int fps_frames = 0, fps_display = 60;
    while (!g_quit && hwnd) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (g_quit) break;
        if (IsIconic(hwnd)) {
            Sleep(50);
            last = std::chrono::steady_clock::now();
            next_frame = last + kFrameBudget;
            continue;
        }
        auto now = std::chrono::steady_clock::now();
        float dt = std::clamp(std::chrono::duration<float>(now - last).count(), 0.0f, 0.08f);
        last = now;
        fps_accum += dt; ++fps_frames;
        if (fps_accum >= 0.4f) {
            fps_display = std::max(1, int(std::round(fps_frames / fps_accum)));
            fps_accum = 0.0f; fps_frames = 0;
        }
        if (g_restart_queued) { game.restart(); accum = 0.0f; g_restart_queued = false; }
        if (g_mute_toggle) { game.sound_enabled = !game.sound_enabled; g_mute_toggle = false; }
        const bool focused = (GetForegroundWindow() == hwnd);
        float fwd = 0.0f, str = 0.0f;
        bool sprint = false;
        if (focused) {
            fwd = ((GetAsyncKeyState('W') & 0x8000) || (GetAsyncKeyState(VK_UP) & 0x8000) ? 1.0f : 0.0f) -
                  ((GetAsyncKeyState('S') & 0x8000) || (GetAsyncKeyState(VK_DOWN) & 0x8000) ? 1.0f : 0.0f);
            str = ((GetAsyncKeyState('D') & 0x8000) || (GetAsyncKeyState(VK_RIGHT) & 0x8000) ? 1.0f : 0.0f) -
                  ((GetAsyncKeyState('A') & 0x8000) || (GetAsyncKeyState(VK_LEFT) & 0x8000) ? 1.0f : 0.0f);
            if (GetAsyncKeyState('Q') & 0x8000) host.cam_yaw += 1.6f * dt;
            if (GetAsyncKeyState('E') & 0x8000) host.cam_yaw -= 1.6f * dt;
            sprint = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        } else {
            g_jump_queued = false;
        }
        bool j = g_jump_queued; g_jump_queued = false;

        // Fixed-timestep physics accumulator keeps motion stable across varying frame times.
        accum += dt;
        int steps = 0;
        while (accum >= kFixedDt && steps < 4) {
            game.update(kFixedDt, fwd, str, j, sprint, host.cam_yaw);
            j = false;
            accum -= kFixedDt;
            ++steps;
        }
        if (steps == 0) {
            game.update(dt, fwd, str, j, sprint, host.cam_yaw);
            accum = 0.0f;
        }
        host.render(game, g_show_fps, fps_display);
        if (!g_gpu.present(hwnd, host.fb.data(), host.width, host.height)) {
            InvalidateRect(hwnd, nullptr, FALSE);
            UpdateWindow(hwnd);
        }
        auto after = std::chrono::steady_clock::now();
        if (after < next_frame) {
            std::this_thread::sleep_until(next_frame);
            next_frame += kFrameBudget;
        } else {
            next_frame = after + kFrameBudget;
        }
    }
    audio_fx().shutdown();
    game.plugins.shutdown();
    g_gpu.shutdown();
    timeEndPeriod(1);
    return 0;
#else
    return 0;
#endif
}
