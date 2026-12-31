// =============================================================================
// NEON Plugin SDK — neon_plugin.h
// =============================================================================
// Build your own gameplay systems, physics effects and tools as native C++
// DLLs (.dll on Windows, .so on Linux) that NEON loads at runtime.
//
// A plugin is a small shared library that exports ONE C function:
//
//     extern "C" NEON_PLUGIN_API const NeonPluginInfo* neon_plugin_info();
//
// and optionally neon_plugin_tick / neon_plugin_shutdown (both are declared
// in NeonPluginInfo below). The host (engine or exported game) calls:
//
//   1. neon_plugin_info()          -> id, name, version, api version, hooks
//   2. hooks.on_load(ctx)          -> once, when the plugin is loaded
//   3. hooks.on_tick(ctx, frame)   -> every game tick, in load order
//   4. hooks.on_shutdown(ctx)      -> once, before the DLL is unloaded
//
// Game logic stays 100% native C++: plugins are compiled C++ code, they ship
// beside the .exe like every other DLL, and no scripting language is involved.
//
// Copy this single header into your plugin project. See docs/PLUGINS.md for
// the full tutorial and plugins/examples/ for ready-to-build examples.
// =============================================================================
#pragma once

#include <cstdint>

#ifdef __cplusplus
extern "C" {
#endif

/// Bump when the ABI changes in a breaking way. The host refuses plugins
/// built against a different major version.
#define NEON_PLUGIN_API_VERSION 1

/// Export macro. On Windows your plugin exports must use __declspec(dllexport)
/// (or a .def file); on Linux/GCC the default visibility is enough.
#if defined(_WIN32)
#  if defined(NEON_PLUGIN_EXPORTS)
#    define NEON_PLUGIN_API __declspec(dllexport)
#  else
#    define NEON_PLUGIN_API __declspec(dllimport)
#  endif
#else
#  define NEON_PLUGIN_API __attribute__((visibility("default")))
#endif

/// One frame of player/game state handed to every plugin tick.
///
/// The first fields mirror the classic NeonFrame used by src/game.cpp
/// (`neon_tick`). Plugins may READ the inputs (position, controls, timing)
/// and ADJUST the outputs (speed, jump, gravity, pickup radius, points) —
/// the host clamps the results to sane ranges before applying them, exactly
/// like it does for neon_tick.
typedef struct NeonPluginFrame {
    /// Player position (world units, Y is up).
    float x, y, z;
    /// Seconds since the game started.
    float elapsed;
    /// Seconds since the previous tick (fixed step, usually 1/60).
    float dt;
    /// Movement input, roughly -1..1 (forward/back, strafe left/right).
    float forward, strafe;
    /// 1 while the player stands on ground, 0 in the air.
    int grounded;
    /// 1 only on the tick the jump button was pressed.
    int jump_pressed;
    /// Sprint/boost held (Shift).
    int sprint;
    /// Pickups collected so far this run.
    int pickups;
    /// ---- outputs (plugins may adjust these) ----
    float speed;          ///< horizontal move speed
    float jump;           ///< jump velocity
    float gravity;        ///< downward acceleration
    float pickup_radius;  ///< how close you must be to grab a pickup
    int points_per_pickup;
    /// Reserved for future fields — always zero today. Plugins must not
    /// rely on them; the host zeroes this area before every tick.
    float reserved[8];
} NeonPluginFrame;

/// Optional context passed to your hooks. `user_data` is whatever your
/// plugin returned from on_load (keep per-plugin state there), `base_dir`
/// is the folder the game executable runs from (UTF-8).
typedef struct NeonPluginContext {
    void* user_data;
    const char* base_dir;
    /// ABI version the host is running (NEON_PLUGIN_API_VERSION).
    int api_version;
} NeonPluginContext;

typedef void* (*NeonPluginLoadFn)(const NeonPluginContext* ctx);
typedef void (*NeonPluginTickFn)(NeonPluginContext* ctx, NeonPluginFrame* frame);
typedef void (*NeonPluginShutdownFn)(NeonPluginContext* ctx);

/// Static description of a plugin, returned by neon_plugin_info().
typedef struct NeonPluginInfo {
    /// ABI version this plugin was built against (NEON_PLUGIN_API_VERSION).
    int api_version;
    /// Unique machine id, e.g. "double_jump". Lowercase letters, digits, _.
    const char* id;
    /// Human-readable name shown in the IDE and logs, e.g. "Double Jump".
    const char* name;
    /// Plugin version, e.g. "1.0.0".
    const char* version;
    /// Author / studio name (shown in the IDE).
    const char* author;
    /// Short one-line description of what the plugin does.
    const char* description;
    /// Category hint: "gameplay", "physics", "tool", "audio", ...
    const char* category;
    /// Required hooks. on_tick may be NULL for load-only plugins; on_load
    /// and on_shutdown may be NULL too.
    NeonPluginLoadFn on_load;
    NeonPluginTickFn on_tick;
    NeonPluginShutdownFn on_shutdown;
} NeonPluginInfo;

/// The one function every plugin MUST export.
NEON_PLUGIN_API const NeonPluginInfo* neon_plugin_info(void);

#ifdef __cplusplus
} // extern "C"
#endif

// -----------------------------------------------------------------------------
// Minimal plugin template (C++):
//
//   #define NEON_PLUGIN_EXPORTS
//   #include "neon_plugin.h"
//
//   namespace {
//   void* on_load(const NeonPluginContext* ctx) { (void)ctx; return nullptr; }
//   void on_tick(NeonPluginContext* ctx, NeonPluginFrame* frame) {
//       (void)ctx;
//       frame->jump *= 1.25f;  // stronger jumps, everywhere
//   }
//   void on_shutdown(NeonPluginContext* ctx) { (void)ctx; }
//   const NeonPluginInfo kInfo = {
//       NEON_PLUGIN_API_VERSION, "my_plugin", "My Plugin", "1.0.0",
//       "You", "Does something fun", "gameplay",
//       on_load, on_tick, on_shutdown,
//   };
//   } // namespace
//
//   extern "C" NEON_PLUGIN_API const NeonPluginInfo* neon_plugin_info(void) {
//       return &kInfo;
//   }
// -----------------------------------------------------------------------------
