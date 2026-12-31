// =============================================================================
// NEON Plugin Example — Speed Boost
// =============================================================================
// A tiny native C++ plugin with per-plugin state: after the player collects
// 3 pickups, they run 50% faster and gravity drops 10%, so the whole level
// feels floatier and faster. `on_load` returns a state object and the host
// hands it back to every later hook through ctx->user_data.
//
// Build (Windows, MSVC Developer Command Prompt):
//   cl /LD /EHsc /I ..\..\sdk\include speed_boost.cpp /Fe:speed_boost.dll
// Build (Linux):
//   g++ -shared -fPIC -I ../../sdk/include speed_boost.cpp -o speed_boost.so
// Then put the DLL in your game's plugins/ folder and enable "speed_boost"
// in logic/plugins.json (or with the Plugins pane in the IDE).
// Full tutorial: docs/PLUGINS.md
// =============================================================================

#define NEON_PLUGIN_EXPORTS
#include "neon_plugin.h"

namespace {

struct State {
    int pickups_at_boost = -1; // pickups count when the boost first kicked in
};

void* on_load(const NeonPluginContext* ctx) {
    (void)ctx;
    return new State(); // kept alive until on_shutdown deletes it
}

void on_tick(NeonPluginContext* ctx, NeonPluginFrame* frame) {
    auto* state = static_cast<State*>(ctx->user_data);
    if (frame->pickups >= 3) {
        if (state && state->pickups_at_boost < 0) {
            state->pickups_at_boost = frame->pickups;
        }
        frame->speed *= 1.5f;    // 50% faster running
        frame->gravity *= 0.9f;  // floatier jumps
    }
}

void on_shutdown(NeonPluginContext* ctx) {
    delete static_cast<State*>(ctx->user_data);
    ctx->user_data = nullptr;
}

const NeonPluginInfo kInfo = {
    NEON_PLUGIN_API_VERSION,
    "speed_boost",      // unique machine id (used in plugins.json)
    "Speed Boost",      // human-readable name
    "1.0.0",            // plugin version
    "NEON examples",    // author
    "After 3 pickups: 50% faster, 10% lighter gravity.", // description
    "physics",          // category
    on_load,
    on_tick,
    on_shutdown,
};

} // namespace

extern "C" NEON_PLUGIN_API const NeonPluginInfo* neon_plugin_info(void) {
    return &kInfo;
}
