// =============================================================================
// NEON: NIGHT RUN - executable entry point
// =============================================================================
// Modes:
//   neon_night_run.exe                     Playable windowed game (OpenGL 3.3)
//   neon_night_run.exe --selftest          Headless gameplay verification (JSON)
//   neon_night_run.exe --capture out.png   Render frames on the real GPU and save PNG
// =============================================================================
#include "game/gl_core.h"
#include "game/gl_renderer.h"
#include "game/neon_game.h"

#include "core/platform/fs.h"
#include "serialization/json.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <GL/gl.h>

#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

using namespace neon;

namespace {

struct WindowState {
    bool running = true;
    int width = 1280;
    int height = 720;
    bool key_w = false, key_s = false, key_a = false, key_d = false;
    bool key_space = false, key_shift = false, key_f = false, key_r = false, key_esc = false;
    bool right_mouse = false;
    int mouse_dx = 0, mouse_dy = 0;
    int wheel = 0;
};

LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    auto* ws = reinterpret_cast<WindowState*>(GetWindowLongPtrA(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTA*>(lparam);
            SetWindowLongPtrA(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return DefWindowProcA(hwnd, msg, wparam, lparam);
        }
        case WM_CLOSE:
            if (ws) ws->running = false;
            return 0;
        case WM_DESTROY:
            if (ws) ws->running = false;
            PostQuitMessage(0);
            return 0;
        case WM_SIZE:
            if (ws && wparam != SIZE_MINIMIZED) {
                ws->width = std::max(320, static_cast<int>(LOWORD(lparam)));
                ws->height = std::max(240, static_cast<int>(HIWORD(lparam)));
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (ws) ws->wheel += GET_WHEEL_DELTA_WPARAM(wparam) / 120;
            return 0;
        case WM_RBUTTONDOWN:
            if (ws) ws->right_mouse = true;
            SetCapture(hwnd);
            return 0;
        case WM_RBUTTONUP:
            if (ws) ws->right_mouse = false;
            ReleaseCapture();
            return 0;
        case WM_MOUSEMOVE:
            if (ws && ws->right_mouse) {
                static int last_x = -1, last_y = -1;
                const int x = static_cast<short>(LOWORD(lparam));
                const int y = static_cast<short>(HIWORD(lparam));
                if (last_x >= 0) { ws->mouse_dx += x - last_x; ws->mouse_dy += y - last_y; }
                last_x = x; last_y = y;
            }
            return 0;
        default:
            return DefWindowProcA(hwnd, msg, wparam, lparam);
    }
}

void poll_keyboard(WindowState& ws) {
    ws.key_w = (GetAsyncKeyState('W') & 0x8000) != 0 || (GetAsyncKeyState(VK_UP) & 0x8000) != 0;
    ws.key_s = (GetAsyncKeyState('S') & 0x8000) != 0 || (GetAsyncKeyState(VK_DOWN) & 0x8000) != 0;
    ws.key_a = (GetAsyncKeyState('A') & 0x8000) != 0 || (GetAsyncKeyState(VK_LEFT) & 0x8000) != 0;
    ws.key_d = (GetAsyncKeyState('D') & 0x8000) != 0 || (GetAsyncKeyState(VK_RIGHT) & 0x8000) != 0;
    ws.key_space = (GetAsyncKeyState(VK_SPACE) & 0x8000) != 0;
    ws.key_shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    ws.key_f = (GetAsyncKeyState('F') & 0x8000) != 0;
    ws.key_r = (GetAsyncKeyState('R') & 0x8000) != 0;
    ws.key_esc = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
}

game::InputState to_input(const WindowState& ws) {
    game::InputState in;
    in.forward = ws.key_w;
    in.backward = ws.key_s;
    in.left = ws.key_a;
    in.right = ws.key_d;
    in.handbrake_or_jump = ws.key_space;
    in.boost_or_sprint = ws.key_shift;
    in.interact = ws.key_f;
    in.respawn = ws.key_r;
    in.pause = ws.key_esc;
    in.mouse_dx = static_cast<f32>(ws.mouse_dx);
    in.mouse_dy = static_cast<f32>(ws.mouse_dy);
    in.wheel = static_cast<f32>(ws.wheel);
    return in;
}

std::string find_asset_dir(const std::string& override_dir) {
    if (!override_dir.empty()) return override_dir;
    if (fs::is_dir("assets/models")) return "assets/models";
    char path[MAX_PATH]{};
    GetModuleFileNameA(nullptr, path, MAX_PATH);
    const std::string dir = fs::dirname(path);
    for (const char* suffix : {"/../../assets/models", "/../assets/models", "/assets/models"}) {
        const std::string candidate = fs::absolute(fs::join(dir, suffix));
        if (fs::is_dir(candidate)) return candidate;
    }
    return "assets/models";
}

// Script helper: steer toward a world target point.
game::InputState drive_towards(const game::Game& g, const math::Vec3& target, bool boost) {
    const auto& v = g.vehicles()[0];
    game::InputState in;
    const math::Vec3 delta = target - v.position;
    const f32 desired_yaw = std::atan2(delta.x, delta.z);
    f32 diff = desired_yaw - v.yaw;
    const f32 PI = 3.14159265f;
    while (diff > PI) diff -= 2 * PI;
    while (diff < -PI) diff += 2 * PI;
    in.forward = true;
    in.boost_or_sprint = boost;
    in.left = diff < -0.12f;
    in.right = diff > 0.12f;
    in.handbrake_or_jump = std::abs(diff) > 1.1f && v.velocity.length() > 18.0f;
    return in;
}

bool run_selftest() {
    using namespace game;
    json::Value report(json::Type::Object);
    report["mode"] = json::Value("selftest");
    bool ok = true;
    std::vector<std::string> checks;

    auto check = [&](bool condition, const std::string& name) {
        if (!condition) ok = false;
        checks.push_back(std::string(condition ? "PASS " : "FAIL ") + name);
        std::cout << (condition ? "PASS " : "FAIL ") << name << '\n';
    };

    // Scenario A: city, physics, acceleration and checkpoint arrival.
    {
        Game game;
        check(game.buildings().size() >= 40, "city buildings generated");
        check(game.checkpoints().size() == 8, "eight checkpoints");
        check(game.nav_grid().valid(), "navigation grid valid");
        for (int i = 0; i < 900; ++i) {
            if (game.hud().checkpoint_index >= 1 || game.hud().phase != GamePhase::Playing) break;
            game.step(1.0f / 60.0f, drive_towards(game, game.checkpoints()[0].position, i > 40));
        }
        report["max_speed_kmh"] = json::Value(static_cast<double>(game.stats().max_speed_kmh));
        report["checkpoints_reached"] = json::Value(static_cast<int>(game.stats().checkpoints_reached));
        check(game.stats().max_speed_kmh > 45.0f, "vehicle accelerates to >45 km/h");
        check(game.stats().checkpoints_reached >= 1, "reached checkpoint 1 in active play");
    }

    // Scenario B: vehicle exit / on-foot physics / jump / re-entry on a clean world.
    {
        Game game;
        InputState press_f; press_f.interact = true;
        game.step(1.0f / 60.0f, press_f);
        game.step(1.0f / 60.0f, InputState{});
        check(!game.hud().in_vehicle, "F exits vehicle");

        InputState run_fwd; run_fwd.forward = true; run_fwd.boost_or_sprint = true;
        const math::Vec3 foot_start = game.runner().position;
        for (int i = 0; i < 90; ++i) game.step(1.0f / 60.0f, run_fwd);
        check((game.runner().position - foot_start).length() > 3.0f, "runner moves on foot");

        InputState jump; jump.handbrake_or_jump = true;
        float max_y = game.runner().position.y;
        for (int i = 0; i < 45; ++i) {
            game.step(1.0f / 60.0f, i < 2 ? jump : InputState{});
            max_y = std::max(max_y, game.runner().position.y);
        }
        check(max_y > 0.8f, "runner jumps above ground");
        check(game.runner().position.y >= 0.0f, "runner never falls below ground");

        for (int i = 0; i < 400; ++i) {
            if (!game.runner().active) break;
            const math::Vec3 d = game.vehicles()[0].position - game.runner().position;
            if (d.length() > 2.4f) {
                InputState walk;
                const f32 dyaw = std::atan2(d.x, d.z) - game.camera_yaw;
                walk.forward = std::cos(dyaw) > -0.2f;
                walk.backward = std::cos(dyaw) < -0.7f;
                walk.right = std::sin(dyaw) > 0.2f;
                walk.left = std::sin(dyaw) < -0.2f;
                game.step(1.0f / 60.0f, walk);
            } else {
                InputState f; f.interact = true;
                game.step(1.0f / 60.0f, f);
                game.step(1.0f / 60.0f, InputState{});
            }
        }
        check(game.hud().in_vehicle, "re-enters vehicle near car");
    }

    // Scenario C: police wanted system, A* pathing, pause/resume, finiteness.
    {
        Game game;
        // Collide with traffic repeatedly to trigger wanted stars.
        for (int i = 0; i < 600; ++i) {
            if (game.hud().wanted_level > 0) break;
            InputState in; in.forward = true; in.left = (i / 60) % 2 == 1;
            game.step(1.0f / 60.0f, in);
        }
        int police_count = 0;
        for (const auto& v : game.vehicles()) if (v.role == VehicleRole::Police && v.active) police_count++;
        report["wanted_level"] = json::Value(game.hud().wanted_level);
        report["active_police"] = json::Value(police_count);
        check(police_count > 0 || game.hud().wanted_level == 0, "police spawned when wanted (or no heat)");

        const auto path = ai::NavigationGridNavigator(game.nav_grid()).find_path(
            math::Vec3(0, 0, 0), math::Vec3(44, 0, 44));
        check(path.found && path.points.size() > 5, "A* navigation finds path in city");

        InputState esc; esc.pause = true;
        game.step(1.0f / 60.0f, esc);
        check(game.hud().phase == GamePhase::Paused, "escape pauses game");
        game.step(1.0f / 60.0f, InputState{});
        game.step(1.0f / 60.0f, esc);
        check(game.hud().phase == GamePhase::Playing, "escape resumes game");

        bool finite_ok = true;
        for (const auto& v : game.vehicles())
            if (!std::isfinite(v.position.x) || !std::isfinite(v.velocity.x) || !std::isfinite(v.yaw)) finite_ok = false;
        check(finite_ok, "all vehicle states finite");
    }

    json::Value arr(json::Type::Array);
    for (const auto& c : checks) arr.push_back(json::Value(c));
    report["checks"] = arr;
    report["passed"] = json::Value(ok);
    std::cout << json::stringify(report, 2) << '\n';
    return ok;
}

int run_capture(const std::string& out_path, int frames, int width, int height,
                const std::string& asset_dir, bool showcase) {
    WindowState ws;
    ws.width = width; ws.height = height;
    const char* class_name = "NeonNightRunWindow";
    HINSTANCE inst = GetModuleHandleA(nullptr);
    WNDCLASSA wc{};
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
    wc.lpfnWndProc = window_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = class_name;
    if (!RegisterClassA(&wc)) {
        std::cerr << "RegisterClass failed\n";
        return 1;
    }
    RECT rect{0, 0, width, height};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowExA(0, class_name, "NEON: NIGHT RUN - NEON Engine",
                                WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                rect.right - rect.left, rect.bottom - rect.top,
                                nullptr, nullptr, inst, &ws);
    if (!hwnd) { std::cerr << "CreateWindow failed\n"; return 1; }
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    game::GlContext gl;
    std::string error;
    if (!gl.create(hwnd, &error)) {
        std::cerr << "OpenGL context error: " << error << '\n';
        DestroyWindow(hwnd);
        return 1;
    }
    std::cout << "GL renderer: " << gl.renderer_name << " | " << gl.version << '\n';

    game::GlRenderer renderer;
    if (!renderer.initialize(gl, width, height, &error)) {
        std::cerr << "Renderer init error: " << error << '\n';
        gl.destroy(); DestroyWindow(hwnd);
        return 1;
    }
    game::LoadedAssets assets;
    if (!renderer.load_assets(gl, asset_dir, assets, &error)) {
        std::cerr << "Asset load error: " << error << '\n';
        gl.destroy(); DestroyWindow(hwnd);
        return 1;
    }
    game::Game game_sim;
    if (!renderer.build_city(gl, game_sim.buildings(), &error)) {
        std::cerr << "City build error: " << error << '\n';
        gl.destroy(); DestroyWindow(hwnd);
        return 1;
    }
    if (!renderer.build_streamed_buildings(gl, game_sim.active_buildings(),
                                           game_sim.stream_stats().revision, &error)) {
        std::cerr << "Streamed city build error: " << error << '\n';
        gl.destroy(); DestroyWindow(hwnd);
        return 1;
    }
    if (showcase) {
        game_sim.setup_showcase_scene();
    } else {
        // Scripted action so the screenshot shows real gameplay: drive + police heat.
        for (int i = 0; i < frames; ++i) {
            auto in = drive_towards(game_sim, game_sim.checkpoints()[0].position, i > 30);
            game_sim.step(1.0f / 60.0f, in);
        }
    }
    renderer.resize(ws.width, ws.height);
    // Pump a few real frames + window messages so the WGL surface is presented,
    // then read back BEFORE SwapBuffers (back buffer is undefined after swap).
    for (int r = 0; r < 3; ++r) {
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        renderer.render(gl, game_sim, assets, game_sim.hud(), frames / 60.0f + r / 60.0f);
        glFinish();
        SwapBuffers(gl.hdc);
    }
    renderer.render(gl, game_sim, assets, game_sim.hud(), frames / 60.0f);
    glFinish();
    if (!renderer.capture_png(out_path, &error)) {
        std::cerr << "Screenshot error: " << error << '\n';
        gl.destroy(); DestroyWindow(hwnd);
        return 1;
    }
    SwapBuffers(gl.hdc);
    std::cout << "Saved screenshot: " << out_path << " (" << width << "x" << height << ")\n";

    gl.destroy();
    DestroyWindow(hwnd);
    return 0;
}

int run_playable(const std::string& asset_dir) {
    WindowState ws;
    const char* class_name = "NeonNightRunWindow";
    HINSTANCE inst = GetModuleHandleA(nullptr);
    WNDCLASSA wc{};
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
    wc.lpfnWndProc = window_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = class_name;
    RegisterClassA(&wc);

    RECT rect{0, 0, 1280, 720};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowExA(0, class_name, "NEON: NIGHT RUN - NEON Engine",
                                WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                rect.right - rect.left, rect.bottom - rect.top,
                                nullptr, nullptr, inst, &ws);
    if (!hwnd) return 1;
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    game::GlContext gl;
    std::string error;
    if (!gl.create(hwnd, &error)) {
        MessageBoxA(hwnd, error.c_str(), "NEON OpenGL Error", MB_OK | MB_ICONERROR);
        return 1;
    }
    game::GlRenderer renderer;
    if (!renderer.initialize(gl, ws.width, ws.height, &error)) {
        MessageBoxA(hwnd, error.c_str(), "NEON Renderer Error", MB_OK | MB_ICONERROR);
        return 1;
    }
    game::LoadedAssets assets;
    if (!renderer.load_assets(gl, asset_dir, assets, &error)) {
        MessageBoxA(hwnd, error.c_str(), "NEON GLB Asset Error", MB_OK | MB_ICONERROR);
        return 1;
    }
    game::Game game_sim;
    if (!renderer.build_city(gl, game_sim.buildings(), &error)) return 1;
    if (!renderer.build_streamed_buildings(gl, game_sim.active_buildings(),
                                           game_sim.stream_stats().revision, &error)) return 1;

    using Clock = std::chrono::steady_clock;
    auto prev = Clock::now();
    float accumulator = 0.0f;
    float elapsed_total = 0.0f;
    const float fixed_dt = 1.0f / 60.0f;

    while (ws.running) {
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) ws.running = false;
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        poll_keyboard(ws);

        const auto now = Clock::now();
        float frame_dt = std::chrono::duration<float>(now - prev).count();
        prev = now;
        if (frame_dt > 0.1f) frame_dt = 0.1f;
        accumulator += frame_dt;

        int steps = 0;
        while (accumulator >= fixed_dt && steps < 5) {
            game_sim.step(fixed_dt, to_input(ws));
            ws.mouse_dx = ws.mouse_dy = ws.wheel = 0;
            accumulator -= fixed_dt;
            steps++;
        }
        if (steps == 5) accumulator = 0.0f;
        elapsed_total += frame_dt;

        if ((game_sim.hud().phase == game::GamePhase::Won || game_sim.hud().phase == game::GamePhase::Lost) && ws.key_r) {
            game_sim.reset();
        }
        if (GetAsyncKeyState(VK_F9) & 0x0001) {
            renderer.capture_png("screenshot.png", &error);
        }

        renderer.resize(ws.width, ws.height);
        renderer.refresh_streamed_city(gl, game_sim, &error); // rebuild only when residency changed
        renderer.render(gl, game_sim, assets, game_sim.hud(), elapsed_total);
        SwapBuffers(gl.hdc);
        Sleep(1);
    }

    renderer.shutdown();
    gl.destroy();
    DestroyWindow(hwnd);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    std::string mode;
    std::string capture_path;
    std::string asset_dir;
    bool showcase = false;
    int frames = 210;
    int width = 1280, height = 720;

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--selftest") mode = "selftest";
        else if (a == "--capture") { mode = "capture"; capture_path = next(); }
        else if (a == "--frames") frames = std::atoi(next().c_str());
        else if (a == "--width") width = std::atoi(next().c_str());
        else if (a == "--height") height = std::atoi(next().c_str());
        else if (a == "--asset-dir") asset_dir = next();
        else if (a == "--showcase") showcase = true;
    }

    const std::string resolved_assets = find_asset_dir(asset_dir);
    if (mode == "selftest") return run_selftest() ? 0 : 1;
    if (mode == "capture") return run_capture(capture_path, frames, width, height, resolved_assets, showcase);
    return run_playable(resolved_assets);
}
