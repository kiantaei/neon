// =============================================================================
// NEON Engine - Plugin DLL system (native C++ plugins)
// =============================================================================
// Loads user-made plugin shared libraries (.dll / .so) from a folder and
// calls their hooks every tick. Plugins are plain native C++ built against
// sdk/include/neon_plugin.h — no scripting runtime anywhere. The exported
// game ships plugin DLLs right beside the .exe and loads them from the
// plugins/ folder (see logic/plugins.json for which ones are enabled).
//
// Safety rules enforced here:
//   * ABI version must match NEON_PLUGIN_API_VERSION exactly.
//   * Plugin ids must be unique (the second DLL with the same id is skipped).
//   * Only files with the platform library extension are considered.
//   * A plugin that fails to load never stops the game — it is logged and
//     skipped, and the remaining plugins keep running.
// =============================================================================
#pragma once
#include "core/types.h"
#include "neon_plugin.h"
#include <string>
#include <vector>
namespace neon {
namespace plugins {

struct LoadedPlugin {
    std::string id;
    std::string name;
    std::string version;
    std::string author;
    std::string description;
    std::string category;
    std::string file_name; // DLL file name, e.g. "double_jump.dll"
    std::string path;      // full path it was loaded from
    int api_version = 0;
    void* handle = nullptr; // HMODULE / dlopen handle (opaque here)
    NeonPluginInfo info{};
    NeonPluginContext ctx{};
    bool loaded = false;
    bool enabled = false;
};

struct PluginLoadReport {
    std::vector<LoadedPlugin> plugins;
    std::vector<std::string> warnings;
    std::vector<std::string> errors;
    usize loaded_count() const;
    usize enabled_count() const;
};

class PluginManager {
public:
    PluginManager() = default;
    ~PluginManager();
    PluginManager(const PluginManager&) = delete;
    PluginManager& operator=(const PluginManager&) = delete;

    // Scan `dir` for plugin libraries and load them in file-name order.
    // `enabled_ids` (when non-empty) restricts loading to those plugin ids;
    // an empty list loads every plugin found. `base_dir` is passed to hooks.
    PluginLoadReport load_from_dir(const std::string& dir,
                                   const std::vector<std::string>& enabled_ids,
                                   const std::string& base_dir);
    // Load one specific DLL/.so file. Returns true when it is now running.
    bool load_file(const std::string& path, const std::string& base_dir, std::string* error = nullptr);
    // Call on_tick for every loaded plugin, in load order. The frame is
    // clamped to the same sane ranges the host applies to neon_tick.
    void tick(NeonPluginFrame& frame);
    // Call on_shutdown and unload every DLL. Safe to call twice.
    void shutdown();

    const std::vector<LoadedPlugin>& plugins() const { return plugins_; }
    usize size() const { return plugins_.size(); }
    bool empty() const { return plugins_.empty(); }
    const LoadedPlugin* find(const std::string& id) const;
    std::vector<std::string> ids() const;

    // Platform library extension for this build: ".dll", ".so" or ".dylib".
    static const char* library_extension();
    // True when `path` looks like a plugin library file name.
    static bool is_library_file(const std::string& path);

private:
    std::vector<LoadedPlugin> plugins_;
    std::vector<std::string> last_errors_;
};

// Parse logic/plugins.json style text: {"plugins":[{"id":"...","enabled":true}]}.
// Returns the enabled ids in file order. Malformed input yields an empty list.
std::vector<std::string> enabled_plugin_ids(const std::string& json_text);
// True when the JSON enables the given id (or has no entry at all => enabled
// by default only when the list is empty; see enabled_plugin_ids).
bool plugin_enabled_in(const std::string& json_text, const std::string& id);

} // namespace plugins
} // namespace neon
