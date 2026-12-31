// =============================================================================
// NEON Engine - Plugin DLL system implementation
// =============================================================================
#include "plugins/plugin.h"
#include "serialization/json.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  define NOMINMAX
#  include <windows.h>
#else
#  include <dlfcn.h>
#endif
namespace neon {
namespace plugins {
namespace {

#if defined(_WIN32)
void* open_library(const std::string& path) {
    return reinterpret_cast<void*>(LoadLibraryA(path.c_str()));
}
void* find_symbol(void* handle, const char* name) {
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(handle), name));
}
void close_library(void* handle) {
    if (handle) FreeLibrary(reinterpret_cast<HMODULE>(handle));
}
#elif defined(__APPLE__)
void* open_library(const std::string& path) { return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL); }
void* find_symbol(void* handle, const char* name) { return dlsym(handle, name); }
void close_library(void* handle) {
    if (handle) dlclose(handle);
}
#else
void* open_library(const std::string& path) { return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL); }
void* find_symbol(void* handle, const char* name) { return dlsym(handle, name); }
void close_library(void* handle) {
    if (handle) dlclose(handle);
}
#endif

using InfoFn = const NeonPluginInfo* (*)();

std::string base_name(const std::string& path) {
    const auto pos = path.find_last_of("/\\");
    return pos == std::string::npos ? path : path.substr(pos + 1);
}

std::string lower_copy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool ends_with(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

} // namespace

usize PluginLoadReport::loaded_count() const {
    usize n = 0;
    for (const auto& p : plugins) if (p.loaded) ++n;
    return n;
}
usize PluginLoadReport::enabled_count() const {
    usize n = 0;
    for (const auto& p : plugins) if (p.loaded && p.enabled) ++n;
    return n;
}

PluginManager::~PluginManager() { shutdown(); }

const char* PluginManager::library_extension() {
#if defined(_WIN32)
    return ".dll";
#elif defined(__APPLE__)
    return ".dylib";
#else
    return ".so";
#endif
}

bool PluginManager::is_library_file(const std::string& path) {
    const std::string name = lower_copy(base_name(path));
    return ends_with(name, library_extension());
}

const LoadedPlugin* PluginManager::find(const std::string& id) const {
    for (const auto& p : plugins_) {
        if (p.id == id) return &p;
    }
    return nullptr;
}

std::vector<std::string> PluginManager::ids() const {
    std::vector<std::string> out;
    out.reserve(plugins_.size());
    for (const auto& p : plugins_) out.push_back(p.id);
    return out;
}

bool PluginManager::load_file(const std::string& path, const std::string& base_dir, std::string* error) {
    auto fail = [&](const std::string& message) {
        last_errors_.push_back(message);
        if (error) *error = message;
        return false;
    };
    if (!is_library_file(path)) {
        return fail("Not a plugin library (" + std::string(library_extension()) + "): " + path);
    }
    void* handle = open_library(path);
    if (!handle) {
        return fail("Could not load plugin DLL '" + base_name(path) +
                    "'. It may be missing, corrupt, or built for another platform.");
    }
    auto* info_fn = reinterpret_cast<InfoFn>(find_symbol(handle, "neon_plugin_info"));
    if (!info_fn) {
        close_library(handle);
        return fail("Plugin '" + base_name(path) + "' does not export neon_plugin_info(). "
                    "Build it against sdk/include/neon_plugin.h.");
    }
    const NeonPluginInfo* info = info_fn();
    if (!info || !info->id || !*info->id) {
        close_library(handle);
        return fail("Plugin '" + base_name(path) + "' returned no plugin info (missing id).");
    }
    if (info->api_version != NEON_PLUGIN_API_VERSION) {
        close_library(handle);
        return fail(std::string("Plugin '") + info->id + "' was built for Neon plugin API v" +
                    std::to_string(info->api_version) + " but this host runs v" +
                    std::to_string(NEON_PLUGIN_API_VERSION) + ". Rebuild the plugin with the current SDK.");
    }
    if (find(info->id)) {
        close_library(handle);
        return fail("Duplicate plugin id '" + std::string(info->id) + "' in '" + base_name(path) +
                    "' — only the first copy loads.");
    }
    LoadedPlugin plugin;
    plugin.id = info->id;
    plugin.name = info->name ? info->name : info->id;
    plugin.version = info->version ? info->version : "";
    plugin.author = info->author ? info->author : "";
    plugin.description = info->description ? info->description : "";
    plugin.category = info->category ? info->category : "";
    plugin.file_name = base_name(path);
    plugin.path = path;
    plugin.api_version = info->api_version;
    plugin.handle = handle;
    plugin.info = *info;
    plugin.ctx.user_data = nullptr;
    plugin.ctx.base_dir = base_dir.c_str();
    plugin.ctx.api_version = NEON_PLUGIN_API_VERSION;
    plugin.loaded = true;
    plugin.enabled = true;
    if (plugin.info.on_load) {
        plugin.ctx.user_data = plugin.info.on_load(&plugin.ctx);
    }
    plugins_.push_back(std::move(plugin));
    return true;
}

PluginLoadReport PluginManager::load_from_dir(const std::string& dir,
                                              const std::vector<std::string>& enabled_ids,
                                              const std::string& base_dir) {
    PluginLoadReport report;
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) {
        report.warnings.push_back("Plugins folder not found: " + dir + " (no plugins loaded)");
        return report;
    }
    std::vector<std::string> files;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const std::string path = entry.path().string();
        if (is_library_file(path)) files.push_back(path);
    }
    std::sort(files.begin(), files.end());
    const bool restrict = !enabled_ids.empty();
    for (const auto& path : files) {
        std::string error;
        const usize before = plugins_.size();
        if (!load_file(path, base_dir, &error)) {
            report.errors.push_back(error);
            continue;
        }
        if (plugins_.size() == before) continue;
        LoadedPlugin& plugin = plugins_.back();
        if (restrict) {
            plugin.enabled = std::find(enabled_ids.begin(), enabled_ids.end(), plugin.id) != enabled_ids.end();
            if (!plugin.enabled) {
                report.warnings.push_back("Plugin '" + plugin.id + "' is disabled in plugins.json (loaded but not ticking)");
            }
        }
    }
    report.plugins = plugins_;
    last_errors_ = report.errors;
    return report;
}

void PluginManager::tick(NeonPluginFrame& frame) {
    for (auto& plugin : plugins_) {
        if (!plugin.loaded || !plugin.enabled || !plugin.info.on_tick) continue;
        plugin.info.on_tick(&plugin.ctx, &frame);
        // Same sane clamps the host applies to neon_tick outputs.
        frame.speed = std::clamp(frame.speed, 0.5f, 35.0f);
        frame.jump = std::clamp(frame.jump, 1.0f, 30.0f);
        frame.gravity = std::clamp(frame.gravity, 0.0f, 100.0f);
        frame.pickup_radius = std::clamp(frame.pickup_radius, 0.1f, 5.0f);
        frame.points_per_pickup = std::clamp(frame.points_per_pickup, 1, 10000);
    }
}

void PluginManager::shutdown() {
    for (auto it = plugins_.rbegin(); it != plugins_.rend(); ++it) {
        if (it->loaded && it->info.on_shutdown) {
            it->info.on_shutdown(&it->ctx);
        }
    }
    for (auto& plugin : plugins_) {
        if (plugin.handle) close_library(plugin.handle);
        plugin.handle = nullptr;
        plugin.loaded = false;
    }
    plugins_.clear();
}

std::vector<std::string> enabled_plugin_ids(const std::string& json_text) {
    std::vector<std::string> out;
    std::string error;
    const json::Value root = json::parse(json_text, &error);
    if (root.is_null() || !root.is_object()) return out;
    const json::Value& list = root["plugins"];
    if (!list.is_array()) return out;
    for (usize i = 0; i < list.size(); ++i) {
        const json::Value& item = list[i];
        if (!item.is_object()) continue;
        const std::string id = item["id"].as_string();
        if (id.empty()) continue;
        if (item.contains("enabled") && item["enabled"].is_bool() && !item["enabled"].as_bool()) continue;
        out.push_back(id);
    }
    return out;
}

bool plugin_enabled_in(const std::string& json_text, const std::string& id) {
    const auto ids = enabled_plugin_ids(json_text);
    if (ids.empty()) return true; // no config => everything enabled by default
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

} // namespace plugins
} // namespace neon
