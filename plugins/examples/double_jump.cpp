// =============================================================================
// NEON Plugin Example — Double Jump
// =============================================================================
// A tiny native C++ plugin: while the player is in the air, pressing jump
// again makes the jump stronger, so the second jump goes higher than the
// first. Copy this file, rename the id, change the numbers — that is a
// complete Neon plugin.
//
// Build (Windows, MSVC Developer Command Prompt):
//   cl /LD /EHsc /I ..\..\sdk\include double_jump.cpp /Fe:double_jump.dll
// Build (Linux):
//   g++ -shared -fPIC -I ../../sdk/include double_jump.cpp -o double_jump.so
// Then put the DLL in your game's plugins/ folder and enable "double_jump"
// in logic/plugins.json (or with the Plugins pane in the IDE).
// Full tutorial: docs/PLUGINS.md
// =============================================================================

#define NEON_PLUGIN_EXPORTS
#include "neon_plugin.h"

namespace {

void* on_load(const NeonPluginContext* ctx) {
    (void)ctx;
    return nullptr; // no per-plugin state needed
}

void on_tick(NeonPluginContext* ctx, NeonPluginFrame* frame) {
    (void)ctx;
    // Second jump in mid-air: boost it a little. The host clamps the result
    // to the same ranges it applies to your game.cpp neon_tick outputs.
    if (!frame->grounded && frame->jump_pressed) {
        frame->jump *= 1.20f;
    }
}

void on_shutdown(NeonPluginContext* ctx) {
    (void)ctx;
}

const NeonPluginInfo kInfo = {
    NEON_PLUGIN_API_VERSION,
    "double_jump",      // unique machine id (used in plugins.json)
    "Double Jump",      // human-readable name
    "1.0.0",            // plugin version
    "NEON examples",    // author
    "A second jump press in mid-air jumps 20% higher.", // description
    "gameplay",         // category
    on_load,
    on_tick,
    on_shutdown,
};

} // namespace

extern "C" NEON_PLUGIN_API const NeonPluginInfo* neon_plugin_info(void) {
    return &kInfo;
}
