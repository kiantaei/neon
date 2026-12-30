// =============================================================================
// NEON Engine - live asset hot-reload watcher
// =============================================================================
// Lightweight, dependency-free polling watcher for shaders, textures, materials,
// scenes, and scripts. Uses (mtime, file_size) + optional content hash checking
// with configurable debounce so saving in the IDE updates the engine without
// triggering half-written reads or restarting the game.
// =============================================================================
#pragma once

#include "core/types.h"

#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace neon {
namespace resources {

enum class AssetKind : u8 {
    Other = 0,
    Shader,
    Texture,
    Material,
    Scene,
    Script,
    Prefab,
};

struct ReloadEvent {
    std::string path;
    AssetKind kind = AssetKind::Other;
    u64 content_hash = 0;
    u64 file_size = 0;
    bool deleted = false;
    bool created = false;
};

using ReloadCallback = std::function<void(const ReloadEvent&)>;

AssetKind classify_asset_path(const std::string& path);
const char* asset_kind_name(AssetKind kind);
u64 fnv1a_hash_bytes(const void* data, usize size);

class HotReloadWatcher {
public:
    explicit HotReloadWatcher(std::chrono::milliseconds debounce = std::chrono::milliseconds(80))
        : debounce_(debounce) {}

    // Track a single file path. Returns false if path is empty.
    bool watch_file(const std::string& path);

    // Recursively track matching asset files inside a directory.
    usize watch_directory(const std::string& dir, bool recursive = true);

    void unwatch(const std::string& path);
    void clear();

    usize watched_count() const { return entries_.size(); }
    void set_debounce(std::chrono::milliseconds debounce) { debounce_ = debounce; }
    std::chrono::milliseconds debounce() const { return debounce_; }

    // Subscribe to reload events matching a kind (or AssetKind::Other for all).
    void on_reload(AssetKind filter, ReloadCallback cb);
    void on_any_reload(ReloadCallback cb);

    // Poll tracked files (and optionally re-scan watched directories for new files).
    // Returns all settled reload events and invokes registered callbacks.
    std::vector<ReloadEvent> poll(bool force_ignore_debounce = false);

private:
    struct Entry {
        std::string canonical_key;
        std::string original_path;
        AssetKind kind = AssetKind::Other;
        std::filesystem::file_time_type last_write{};
        u64 last_size = 0;
        u64 last_hash = 0;
        bool exists = false;
        bool pending = false;
        std::chrono::steady_clock::time_point pending_since{};
    };

    struct Listener {
        AssetKind filter = AssetKind::Other;
        bool match_all = true;
        ReloadCallback callback;
    };

    std::string normalize_key(const std::string& path) const;
    bool compute_file_hash(const std::filesystem::path& p, u64& out_hash, u64& out_size) const;
    void dispatch(const ReloadEvent& ev);

    std::chrono::milliseconds debounce_;
    std::unordered_map<std::string, Entry> entries_;
    std::vector<std::pair<std::string, bool>> watched_dirs_;
    std::vector<Listener> listeners_;
};

} // namespace resources
} // namespace neon
