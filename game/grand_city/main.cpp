// =============================================================================
// NEON: GRAND CITY - Open-world GTA-style game executable (NEON Engine + GL 3.3)
// =============================================================================
// Modes:
//   neon_grand_city.exe                                  Playable windowed game
//   neon_grand_city.exe --selftest                       Headless JSON test
//   neon_grand_city.exe --capture out.png [--scenario S] Real GPU PNG capture
//                                         [--width W] [--height H] [--quality Q]
// =============================================================================
#ifdef _WIN32

#include "game/grand_city/grand_city_audio.h"
#include "game/grand_city/grand_city_sim.h"
#include "game/grand_city/grand_city_view.h"
#include "gpu/gl33.h"
#include "gpu/renderer.h"

#include "core/platform/fs.h"
#include "render/graphics_settings.h"
#include "serialization/json.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

using namespace neon;
using namespace neon::gcity;

namespace {

struct AppState {
    bool running = true;
    int width = 1280;
    int height = 720;
    bool right_mouse = false;
    bool left_mouse = false;
    int last_mx = -1, last_my = -1;
    f32 look_dx = 0.0f, look_dy = 0.0f;

    // Edge-triggered key flags
    bool f_prev = false, v_prev = false, m_prev = false, tab_prev = false;
    bool f1_prev = false, f2_prev = false, f4_prev = false, esc_prev = false;
    bool f5_prev = false, f6_prev = false, f7_prev = false, f8_prev = false, f9_prev = false;
    bool t_prev = false, y_prev = false, u_prev = false, r_prev = false;
    bool k_prev = false, g_prev = false, b_prev = false, q_prev = false;
    bool p_prev = false, c_prev = false;

    bool enter_exit = false;
    bool cycle_cam = false;
    bool toggle_mission = false;
    bool toggle_map = false;
    bool toggle_help = false;
    bool toggle_hud = false;
    bool cycle_gfx = false;
    bool quit = false;
    bool toggle_pause = false;
    bool advance_time = false;
    bool toggle_time_flow = false;
    bool toggle_rain = false;
    bool toggle_bullet = false;
    bool toggle_radio = false;
    bool toggle_siren = false;
    bool honk = false;
    bool clear_wanted = false;
    bool add_wanted = false;
    bool spawn_super = false, spawn_muscle = false, spawn_police = false, spawn_heli = false;
    bool photo = false;
    int weapon_select = -1;
};

bool key_down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

bool edge_key(int vk, bool& prev) {
    const bool now = key_down(vk);
    const bool fired = now && !prev;
    prev = now;
    return fired;
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    auto* app = reinterpret_cast<AppState*>(GetWindowLongPtrA(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTA*>(lparam);
            SetWindowLongPtrA(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return DefWindowProcA(hwnd, msg, wparam, lparam);
        }
        case WM_CLOSE:
            if (app) app->running = false;
            return 0;
        case WM_DESTROY:
            if (app) app->running = false;
            PostQuitMessage(0);
            return 0;
        case WM_SIZE:
            if (app && wparam != SIZE_MINIMIZED) {
                app->width = std::max(320, static_cast<int>(LOWORD(lparam)));
                app->height = std::max(240, static_cast<int>(HIWORD(lparam)));
            }
            return 0;
        case WM_RBUTTONDOWN:
            if (app) { app->right_mouse = true; app->last_mx = -1; }
            SetCapture(hwnd);
            return 0;
        case WM_RBUTTONUP:
            if (app) { app->right_mouse = false; app->last_mx = -1; }
            if (!app || !app->left_mouse) ReleaseCapture();
            return 0;
        case WM_LBUTTONDOWN:
            if (app) app->left_mouse = true;
            return 0;
        case WM_LBUTTONUP:
            if (app) app->left_mouse = false;
            return 0;
        case WM_MOUSEMOVE:
            if (app && app->right_mouse) {
                const int x = static_cast<short>(LOWORD(lparam));
                const int y = static_cast<short>(HIWORD(lparam));
                if (app->last_mx >= 0) {
                    app->look_dx += static_cast<f32>(x - app->last_mx);
                    app->look_dy += static_cast<f32>(y - app->last_my);
                }
                app->last_mx = x;
                app->last_my = y;
            }
            return 0;
        default:
            return DefWindowProcA(hwnd, msg, wparam, lparam);
    }
}

std::string find_asset_dir(const std::string& explicit_dir) {
    if (!explicit_dir.empty()) return explicit_dir;
    if (fs::is_dir("assets/models")) return "assets/models";
    char buf[MAX_PATH]{};
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    const std::string dir = fs::dirname(buf);
    for (const char* suffix : {"/../../../assets/models", "/../../assets/models", "/../assets/models", "/assets/models"}) {
        const std::string cand = fs::absolute(fs::join(dir, suffix));
        if (fs::is_dir(cand)) return cand;
    }
    return "assets/models";
}

void apply_renderer_quality(gpu::Renderer& r, const render::GraphicsSettings& gs) {
    r.set_shadow_map_size(gs.shadow_map_size);
    r.set_shadow_pcf_samples(gs.shadow_pcf_samples);
    r.set_shadow_softness(gs.shadow_softness);
    r.set_msaa_samples(gs.msaa_samples);
    r.set_fxaa_enabled(gs.fxaa_enabled);
    r.set_anisotropy(gs.anisotropic_filtering);
    r.set_mipmaps_enabled(gs.mipmaps);
    r.set_normal_maps_enabled(gs.normal_maps);
    r.set_emissive_maps_enabled(gs.emissive_maps);
    r.set_bloom_enabled(gs.bloom_enabled);
    r.set_bloom_threshold(gs.bloom_threshold);
    r.set_bloom_mips(gs.bloom_mips);
    r.set_vignette(gs.vignette);
    r.set_chromatic_aberration(gs.chromatic_aberration);
    r.set_water_enabled(gs.water_reflections);
    r.set_volumetric_enabled(gs.volumetric_lighting);
    r.set_particles_enabled(gs.max_particles > 0);
    r.set_max_particles(gs.max_particles);
    r.set_max_lights(gs.max_dynamic_lights);
    r.set_sky_clouds_enabled(gs.sky_clouds);
}

void poll_controls(AppState& app) {
    app.enter_exit = edge_key('F', app.f_prev);
    app.cycle_cam = edge_key('V', app.v_prev);
    app.toggle_mission = edge_key('M', app.m_prev);
    app.toggle_map = edge_key(VK_TAB, app.tab_prev);
    app.toggle_help = edge_key(VK_F1, app.f1_prev);
    app.toggle_hud = edge_key(VK_F2, app.f2_prev);
    app.cycle_gfx = edge_key(VK_F4, app.f4_prev);
    app.spawn_super = edge_key(VK_F5, app.f5_prev);
    app.spawn_muscle = edge_key(VK_F6, app.f6_prev);
    app.spawn_police = edge_key(VK_F7, app.f7_prev);
    app.spawn_heli = edge_key(VK_F8, app.f8_prev);
    app.photo = edge_key(VK_F9, app.f9_prev);
    app.quit = edge_key(VK_ESCAPE, app.esc_prev);
    app.advance_time = edge_key('T', app.t_prev);
    app.toggle_time_flow = edge_key('Y', app.y_prev);
    app.toggle_rain = edge_key('U', app.u_prev);
    app.clear_wanted = edge_key('K', app.k_prev);
    app.add_wanted = edge_key('G', app.g_prev);
    app.toggle_siren = edge_key('B', app.b_prev);
    app.honk = edge_key('Q', app.q_prev);
    app.toggle_pause = edge_key('P', app.p_prev);
    app.toggle_bullet = edge_key('C', app.c_prev);
    app.toggle_radio = edge_key('R', app.r_prev);
    if (key_down('1')) app.weapon_select = 0;
    else if (key_down('2')) app.weapon_select = 1;
    else if (key_down('3')) app.weapon_select = 2;
    else if (key_down('4')) app.weapon_select = 3;
    else app.weapon_select = -1;
}

InputState build_input(AppState& app) {
    InputState in;
    in.move_y = (key_down('W') ? 1.0f : 0.0f) - (key_down('S') ? 1.0f : 0.0f);
    in.move_x = (key_down('D') ? 1.0f : 0.0f) - (key_down('A') ? 1.0f : 0.0f);
    in.sprint = key_down(VK_SHIFT);
    in.handbrake = key_down(VK_SPACE);
    in.jump = key_down(VK_SPACE);
    in.descend = key_down('X') || key_down(VK_CONTROL);
    in.enter_exit = app.enter_exit;
    in.shoot = app.left_mouse || key_down('J');
    in.cam_left = key_down(VK_LEFT);
    in.cam_right = key_down(VK_RIGHT);
    in.cam_up = key_down(VK_UP);
    in.cam_down = key_down(VK_DOWN);
    in.look_dx = app.look_dx;
    in.look_dy = app.look_dy;
    in.look_held = app.right_mouse;
    app.look_dx = 0.0f;
    app.look_dy = 0.0f;
    return in;
}

HWND create_game_window(AppState& app, int w, int h, bool visible) {
    WNDCLASSA wc{};
    wc.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    wc.lpszClassName = "NeonGrandCityWindow";
    RegisterClassA(&wc);

    DWORD style = WS_OVERLAPPEDWINDOW;
    if (!visible) style = WS_POPUP;
    RECT rc{0, 0, w, h};
    AdjustWindowRect(&rc, style, FALSE);
    HWND hwnd = CreateWindowExA(
        0, wc.lpszClassName, "NEON: GRAND CITY — Open World", style,
        CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
        nullptr, nullptr, wc.hInstance, &app);
    if (hwnd && visible) {
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
    }
    return hwnd;
}

bool run_selftest() {
    Sim sim;
    sim.init(2026);
    bool ok = true;
    json::Value checks(json::Type::Array);
    auto check = [&](bool cond, const char* name) {
        if (!cond) ok = false;
        json::Value c(json::Type::Object);
        c["name"] = json::Value(name);
        c["ok"] = json::Value(cond);
        checks.push_back(c);
        std::cout << (cond ? "PASS " : "FAIL ") << name << '\n';
    };

    check(sim.buildings.size() >= 20, "city_buildings_generated");
    check(sim.vehicles.size() >= 10, "traffic_and_parked_vehicles_spawned");
    check(sim.peds.size() >= 10, "pedestrians_and_police_spawned");
    check(sim.pickups.size() >= 5, "pickups_spawned");

    // Step simulation and verify vehicle driving physics
    sim.setup_scenario("street_chase");
    const math::Vec3 start_pos = sim.player_body.pos;
    InputState drive;
    drive.move_y = 1.0f;
    drive.sprint = true;
    for (int i = 0; i < 120; ++i) sim.step(1.0f / 60.0f, drive);
    check((sim.player_body.pos - start_pos).length() > 8.0f, "player_driving_and_nitro");

    // Wanted level & police pursuit
    sim.add_crime(120.0f, sim.player_body.pos);
    for (int i = 0; i < 30; ++i) sim.step(1.0f / 60.0f, InputState{});
    check(sim.wanted_stars() >= 1, "wanted_level_system");

    // Mission activation
    sim.start_mission(MissionType::StreetRace);
    check(sim.mission.active, "mission_system_active");

    // Helicopter scenario
    sim.setup_scenario("heli_air");
    check(sim.in_vehicle_id >= 0, "helicopter_flight_scenario");

    json::Value report(json::Type::Object);
    report["game"] = json::Value("NEON: GRAND CITY");
    report["passed"] = json::Value(ok);
    report["buildings"] = json::Value(static_cast<double>(sim.buildings.size()));
    report["vehicles"] = json::Value(static_cast<double>(sim.vehicles.size()));
    report["peds"] = json::Value(static_cast<double>(sim.peds.size()));
    report["pickups"] = json::Value(static_cast<double>(sim.pickups.size()));
    report["wanted_stars"] = json::Value(static_cast<double>(sim.wanted_stars()));
    report["checks"] = checks;
    std::cout << json::stringify(report, 2) << '\n';
    return ok;
}

int run_capture(const std::string& out_path, const std::string& scenario,
                int w, int h, const std::string& quality_name, const std::string& asset_dir) {
    AppState app;
    app.width = w;
    app.height = h;
    HWND hwnd = create_game_window(app, w, h, true);
    if (!hwnd) {
        std::cerr << "grand_city: failed to create capture window\n";
        return 1;
    }
    std::string error;
    GpuGlContext ctx;
    if (!ctx.create(hwnd, &error)) {
        std::cerr << "grand_city: OpenGL context failed: " << error << '\n';
        DestroyWindow(hwnd);
        return 1;
    }
    gpu::Renderer renderer;
    auto gs = render::GraphicsSettings::for_preset(render::parse_graphics_preset(quality_name));
    if (!renderer.initialize(ctx, w, h, &error, gs.shadow_map_size, gs.msaa_samples > 0)) {
        std::cerr << "grand_city: renderer init failed: " << error << '\n';
        ctx.destroy();
        DestroyWindow(hwnd);
        return 1;
    }
    apply_renderer_quality(renderer, gs);

    Sim sim;
    sim.init(2026);
    sim.setup_scenario(scenario.empty() ? "street_chase" : scenario);

    GameView view;
    if (!view.initialize(renderer, find_asset_dir(asset_dir), sim, &error)) {
        std::cerr << "grand_city: view init failed: " << error << '\n';
        renderer.shutdown();
        ctx.destroy();
        DestroyWindow(hwnd);
        return 1;
    }
    view.set_graphics_settings(gs, sim);
    view.show_help = false;
    view.help_hint_timer = 0.0f;

    // Warm up a few simulation & GPU frames for stable lighting/shadows/particles.
    InputState in;
    in.move_y = 0.0f;
    for (int i = 0; i < 6; ++i) {
        MSG msg{};
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        sim.step(1.0f / 60.0f, in);
        view.render(sim, in, 1.0f / 60.0f);
        SwapBuffers(ctx.hdc);
    }

    const bool saved = renderer.capture_png(out_path, &error);
    json::Value out(json::Type::Object);
    out["game"] = json::Value("NEON: GRAND CITY");
    out["scenario"] = json::Value(scenario.empty() ? "street_chase" : scenario);
    out["quality"] = json::Value(gs.preset_name());
    out["width"] = json::Value(static_cast<double>(w));
    out["height"] = json::Value(static_cast<double>(h));
    out["gpu"] = json::Value(ctx.renderer_name);
    out["output"] = json::Value(out_path);
    out["saved"] = json::Value(saved);
    if (!saved) out["error"] = json::Value(error);
    std::cout << json::stringify(out, 2) << '\n';

    view.shutdown();
    renderer.shutdown();
    ctx.destroy();
    DestroyWindow(hwnd);
    return saved ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    bool selftest = false;
    std::string capture_path;
    std::string scenario;
    std::string asset_dir;
    std::string quality_name = "extra_high";
    int w = 1280, h = 720;

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--selftest") selftest = true;
        else if (a == "--capture" && i + 1 < argc) capture_path = argv[++i];
        else if (a == "--scenario" && i + 1 < argc) scenario = argv[++i];
        else if (a == "--asset-dir" && i + 1 < argc) asset_dir = argv[++i];
        else if (a == "--quality" && i + 1 < argc) quality_name = argv[++i];
        else if (a == "--width" && i + 1 < argc) w = std::max(320, std::atoi(argv[++i]));
        else if (a == "--height" && i + 1 < argc) h = std::max(240, std::atoi(argv[++i]));
    }

    if (selftest) return run_selftest() ? 0 : 1;
    if (!capture_path.empty()) return run_capture(capture_path, scenario, w, h, quality_name, asset_dir);

    AppState app;
    app.width = w;
    app.height = h;
    HWND hwnd = create_game_window(app, w, h, true);
    if (!hwnd) return 1;

    std::string error;
    GpuGlContext ctx;
    if (!ctx.create(hwnd, &error)) {
        MessageBoxA(hwnd, error.c_str(), "NEON: GRAND CITY — OpenGL Error", MB_ICONERROR);
        DestroyWindow(hwnd);
        return 1;
    }

    const render::GraphicsQualityPreset preset_order[] = {
        render::GraphicsQualityPreset::Low,
        render::GraphicsQualityPreset::Medium,
        render::GraphicsQualityPreset::High,
        render::GraphicsQualityPreset::VeryHigh,
        render::GraphicsQualityPreset::ExtraHigh,
    };
    int preset_idx = 4; // Extra High default
    auto gs = render::GraphicsSettings::for_preset(render::parse_graphics_preset(quality_name));
    for (int i = 0; i < 5; ++i) {
        if (preset_order[i] == gs.preset) preset_idx = i;
    }

    gpu::Renderer renderer;
    if (!renderer.initialize(ctx, w, h, &error, gs.shadow_map_size, gs.msaa_samples > 0)) {
        MessageBoxA(hwnd, error.c_str(), "NEON: GRAND CITY — Renderer Error", MB_ICONERROR);
        ctx.destroy();
        DestroyWindow(hwnd);
        return 1;
    }
    apply_renderer_quality(renderer, gs);
    if (g_gl.wglSwapInterval) g_gl.wglSwapInterval(gs.vsync ? 1 : 0);

    Sim sim;
    sim.init(2026);
    if (!scenario.empty()) sim.setup_scenario(scenario);
    else sim.setup_scenario("street_chase");

    GameView view;
    if (!view.initialize(renderer, find_asset_dir(asset_dir), sim, &error)) {
        MessageBoxA(hwnd, error.c_str(), "NEON: GRAND CITY — Asset Error", MB_ICONERROR);
        renderer.shutdown();
        ctx.destroy();
        DestroyWindow(hwnd);
        return 1;
    }
    view.set_graphics_settings(gs, sim);
    view.show_help = false;
    view.help_hint_timer = 0.0f;

    GameAudio audio;
    audio.start();

    using Clock = std::chrono::steady_clock;
    auto prev = Clock::now();
    f32 accum = 0.0f;
    constexpr f32 FIXED_DT = 1.0f / 60.0f;
    int last_w = w, last_h = h;

    while (app.running) {
        MSG msg{};
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) app.running = false;
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        if (!app.running) break;

        if (app.width != last_w || app.height != last_h) {
            last_w = app.width;
            last_h = app.height;
            renderer.resize(last_w, last_h);
        }

        poll_controls(app);
        if (app.quit) break;
        if (app.toggle_pause) sim.paused = !sim.paused;
        if (app.toggle_help) {
            view.show_help = !view.show_help;
            view.help_hint_timer = 0.0f;
        }
        if (app.toggle_map) view.show_map = !view.show_map;
        if (app.toggle_hud) view.show_hud = !view.show_hud;
        if (app.cycle_cam) sim.cam.mode = (sim.cam.mode + 1) % 5;
        if (app.toggle_mission) {
            if (sim.mission.active) sim.fail_mission("ABORTED");
            else sim.start_next_mission();
        }
        if (app.advance_time) sim.time_of_day = std::fmod(sim.time_of_day + 3.0f, 24.0f);
        if (app.toggle_time_flow) sim.time_flow = !sim.time_flow;
        if (app.toggle_rain) {
            sim.rain = sim.rain > 0.2f ? 0.0f : 0.85f;
            sim.wetness = sim.rain > 0.2f ? 0.9f : 0.3f;
        }
        if (app.toggle_bullet) sim.bullet_time = sim.bullet_time > 0.1f ? 0.0f : 6.0f;
        if (app.toggle_radio) sim.radio_on = !sim.radio_on;
        if (app.clear_wanted) sim.clear_wanted();
        if (app.add_wanted) sim.add_crime(120.0f, sim.player_body.pos);
        if (app.weapon_select >= 0) sim.weapon = static_cast<Weapon>(app.weapon_select);
        if (app.cycle_gfx) {
            preset_idx = (preset_idx + 1) % 5;
            gs = render::GraphicsSettings::for_preset(preset_order[preset_idx]);
            apply_renderer_quality(renderer, gs);
            view.set_graphics_settings(gs, sim);
            if (g_gl.wglSwapInterval) g_gl.wglSwapInterval(gs.vsync ? 1 : 0);
        }
        const math::Vec3 ahead = sim.player_body.pos + sim.forward_of(sim.player_body.yaw) * 7.5f;
        if (app.spawn_super) sim.spawn_vehicle(render::VehicleArchetype::Super, ahead, sim.player_body.yaw, {1.0f, 0.25f, 0.18f});
        if (app.spawn_muscle) sim.spawn_vehicle(render::VehicleArchetype::Muscle, ahead, sim.player_body.yaw, {0.15f, 0.72f, 1.0f});
        if (app.spawn_police) sim.spawn_vehicle(render::VehicleArchetype::Police, ahead, sim.player_body.yaw, {0.1f, 0.12f, 0.18f});
        if (app.spawn_heli) sim.spawn_helicopter(ahead + math::Vec3(0, 1.0f, 0), sim.player_body.yaw, false, true);
        if (app.toggle_siren && sim.in_vehicle_id >= 0) {
            if (auto* v = sim.find_vehicle(sim.in_vehicle_id)) v->siren = !v->siren;
        }
        if (app.honk && sim.in_vehicle_id >= 0) {
            if (auto* v = sim.find_vehicle(sim.in_vehicle_id)) v->horn_timer = 0.6f;
        }
        if (app.photo) {
            std::string perr;
            renderer.capture_png("grand-city-photo.png", &perr);
        }

        const auto now = Clock::now();
        f32 frame_dt = std::chrono::duration<f32>(now - prev).count();
        prev = now;
        frame_dt = std::min(frame_dt, 0.05f);

        InputState in = build_input(app);
        accum += frame_dt;
        while (accum >= FIXED_DT) {
            sim.step(FIXED_DT, in);
            in.enter_exit = false;
            accum -= FIXED_DT;
        }

        view.render(sim, in, frame_dt);
        audio.update(sim, sim.player_body.pos.x, sim.player_body.pos.z, sim.player_body.yaw,
                     sim.in_vehicle_id >= 0);
        SwapBuffers(ctx.hdc);
    }

    audio.stop();
    view.shutdown();
    renderer.shutdown();
    ctx.destroy();
    DestroyWindow(hwnd);
    return 0;
}

#else
int main() { return 0; }
#endif
