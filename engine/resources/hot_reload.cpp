#include "resources/hot_reload.h"

#include <algorithm>
#include <cctype>
#include <fstream>

namespace neon {
namespace resources {
namespace fs = std::filesystem;

namespace {

std::string to_lower_ext(const std::string& path) {
    const usize dot = path.find_last_of('.');
    const usize sep = path.find_last_of("/\\");
    if (dot == std::string::npos || (sep != std::string::npos && dot < sep)) return {};
    std::string ext = path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

std::string to_lower_name(const std::string& path) {
    const usize sep = path.find_last_of("/\\");
    std::string name = (sep == std::string::npos) ? path : path.substr(sep + 1);
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return name;
}

bool ends_with(const std::string& s, const char* suffix) {
    const usize n = s.size();
    usize m = 0;
    while (suffix[m] != '\0') ++m;
    return n >= m && s.compare(n - m, m, suffix) == 0;
}

} // namespace

u64 fnv1a_hash_bytes(const void* data, usize size) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    u64 h = 14695981039346656037ULL;
    for (usize i = 0; i < size; ++i) {
        h ^= static_cast<u64>(bytes[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

AssetKind classify_asset_path(const std::string& path) {
    const std::string name = to_lower_name(path);
    if (ends_with(name, ".scene.json") || ends_with(name, ".scene")) return AssetKind::Scene;
    if (ends_with(name, ".prefab.json") || ends_with(name, ".prefab")) return AssetKind::Prefab;
    if (ends_with(name, ".material.json") || ends_with(name, ".mat") || ends_with(name, ".mtl"))
        return AssetKind::Material;
    if (ends_with(name, ".triggers.json") || ends_with(name, ".script.json") ||
        ends_with(name, ".neonscript"))
        return AssetKind::Script;

    const std::string ext = to_lower_ext(path);
    if (ext == ".glsl" || ext == ".vert" || ext == ".frag" || ext == ".comp" ||
        ext == ".geom" || ext == ".hlsl" || ext == ".wgsl" || ext == ".spv")
        return AssetKind::Shader;
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" ||
        ext == ".bmp" || ext == ".hdr" || ext == ".dds" || ext == ".webp")
        return AssetKind::Texture;
    // Fully native: script assets are Neon data only (.triggers.json /
    // .script.json / .neonscript, handled above). No Lua/Python/JS/web
    // script languages exist in the engine runtime.
    return AssetKind::Other;
}

const char* asset_kind_name(AssetKind kind) {
    switch (kind) {
        case AssetKind::Shader: return "shader";
        case AssetKind::Texture: return "texture";
        case AssetKind::Material: return "material";
        case AssetKind::Scene: return "scene";
        case AssetKind::Script: return "script";
        case AssetKind::Prefab: return "prefab";
        default: return "other";
    }
}

std::string HotReloadWatcher::normalize_key(const std::string& path) const {
    std::error_code ec;
    const fs::path p = fs::path(path).lexically_normal();
    const fs::path abs = fs::absolute(p, ec);
    return ec ? p.generic_string() : abs.lexically_normal().generic_string();
}

bool HotReloadWatcher::compute_file_hash(const fs::path& p, u64& out_hash, u64& out_size) const {
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    u64 h = 14695981039346656037ULL;
    u64 total = 0;
    char buf[8192];
    while (in) {
        in.read(buf, sizeof(buf));
        const std::streamsize got = in.gcount();
        if (got <= 0) break;
        total += static_cast<u64>(got);
        for (std::streamsize i = 0; i < got; ++i) {
            h ^= static_cast<u64>(static_cast<unsigned char>(buf[i]));
            h *= 1099511628211ULL;
        }
    }
    out_hash = h;
    out_size = total;
    return true;
}

bool HotReloadWatcher::watch_file(const std::string& path) {
    if (path.empty()) return false;
    const std::string key = normalize_key(path);
    Entry e;
    e.canonical_key = key;
    e.original_path = path;
    e.kind = classify_asset_path(path);

    std::error_code ec;
    const fs::path fp(path);
    if (fs::exists(fp, ec) && !ec && fs::is_regular_file(fp, ec) && !ec) {
        e.exists = true;
        e.last_write = fs::last_write_time(fp, ec);
        compute_file_hash(fp, e.last_hash, e.last_size);
    }
    entries_[key] = std::move(e);
    return true;
}

usize HotReloadWatcher::watch_directory(const std::string& dir, bool recursive) {
    if (dir.empty()) return 0;
    std::error_code ec;
    const fs::path root(dir);
    if (!fs::exists(root, ec) || !fs::is_directory(root, ec)) return 0;

    const std::string norm_dir = normalize_key(dir);
    bool known = false;
    for (const auto& pair : watched_dirs_) {
        if (pair.first == norm_dir) {
            known = true;
            break;
        }
    }
    if (!known) watched_dirs_.push_back({norm_dir, recursive});

    usize added = 0;
    auto visit = [&](const fs::directory_entry& de) {
        std::error_code fec;
        if (!de.is_regular_file(fec) || fec) return;
        const std::string path = de.path().generic_string();
        if (classify_asset_path(path) == AssetKind::Other) return;
        const std::string key = normalize_key(path);
        if (entries_.find(key) == entries_.end()) {
            watch_file(path);
            ++added;
        }
    };

    if (recursive) {
        for (const auto& de : fs::recursive_directory_iterator(
                 root, fs::directory_options::skip_permission_denied, ec)) {
            visit(de);
        }
    } else {
        for (const auto& de : fs::directory_iterator(
                 root, fs::directory_options::skip_permission_denied, ec)) {
            visit(de);
        }
    }
    return added;
}

void HotReloadWatcher::unwatch(const std::string& path) {
    entries_.erase(normalize_key(path));
}

void HotReloadWatcher::clear() {
    entries_.clear();
    watched_dirs_.clear();
}

void HotReloadWatcher::on_reload(AssetKind filter, ReloadCallback cb) {
    if (!cb) return;
    listeners_.push_back(Listener{filter, false, std::move(cb)});
}

void HotReloadWatcher::on_any_reload(ReloadCallback cb) {
    if (!cb) return;
    listeners_.push_back(Listener{AssetKind::Other, true, std::move(cb)});
}

void HotReloadWatcher::dispatch(const ReloadEvent& ev) {
    for (const auto& listener : listeners_) {
        if (listener.match_all || listener.filter == ev.kind) {
            listener.callback(ev);
        }
    }
}

std::vector<ReloadEvent> HotReloadWatcher::poll(bool force_ignore_debounce) {
    const auto now = std::chrono::steady_clock::now();
    std::vector<ReloadEvent> events;

    // Discover newly created asset files in watched directories.
    for (const auto& dir_pair : watched_dirs_) {
        std::error_code ec;
        const fs::path root(dir_pair.first);
        if (!fs::exists(root, ec) || !fs::is_directory(root, ec)) continue;
        auto check_new = [&](const fs::directory_entry& de) {
            std::error_code fec;
            if (!de.is_regular_file(fec) || fec) return;
            const std::string path = de.path().generic_string();
            const AssetKind kind = classify_asset_path(path);
            if (kind == AssetKind::Other) return;
            const std::string key = normalize_key(path);
            if (entries_.find(key) == entries_.end()) {
                Entry e;
                e.canonical_key = key;
                e.original_path = path;
                e.kind = kind;
                e.exists = false; // triggers a 'created' event below
                e.pending = true;
                e.pending_since = now;
                entries_[key] = std::move(e);
            }
        };
        if (dir_pair.second) {
            for (const auto& de : fs::recursive_directory_iterator(
                     root, fs::directory_options::skip_permission_denied, ec)) {
                check_new(de);
            }
        } else {
            for (const auto& de : fs::directory_iterator(
                     root, fs::directory_options::skip_permission_denied, ec)) {
                check_new(de);
            }
        }
    }

    for (auto& kv : entries_) {
        Entry& e = kv.second;
        std::error_code ec;
        const fs::path fp(e.original_path);
        const bool exists_now = fs::exists(fp, ec) && !ec && fs::is_regular_file(fp, ec) && !ec;

        if (!exists_now) {
            if (e.exists) {
                if (!e.pending) {
                    e.pending = true;
                    e.pending_since = now;
                }
                if (force_ignore_debounce || (now - e.pending_since) >= debounce_) {
                    e.exists = false;
                    e.pending = false;
                    e.last_size = 0;
                    e.last_hash = 0;
                    ReloadEvent ev;
                    ev.path = e.original_path;
                    ev.kind = e.kind;
                    ev.deleted = true;
                    events.push_back(ev);
                    dispatch(ev);
                }
            }
            continue;
        }

        const auto wt = fs::last_write_time(fp, ec);
        const u64 sz = ec ? 0 : static_cast<u64>(fs::file_size(fp, ec));
        const bool meta_changed = !e.exists || wt != e.last_write || sz != e.last_size;
        if (meta_changed && !e.pending) {
            e.pending = true;
            e.pending_since = now;
        }

        if (e.pending && (force_ignore_debounce || (now - e.pending_since) >= debounce_)) {
            u64 hash = 0;
            u64 read_sz = sz;
            if (!compute_file_hash(fp, hash, read_sz)) continue; // still locked/writing
            const bool created = !e.exists;
            const bool changed = created || hash != e.last_hash || read_sz != e.last_size;
            e.exists = true;
            e.last_write = wt;
            e.last_size = read_sz;
            e.last_hash = hash;
            e.pending = false;
            if (changed) {
                ReloadEvent ev;
                ev.path = e.original_path;
                ev.kind = e.kind;
                ev.content_hash = hash;
                ev.file_size = read_sz;
                ev.created = created;
                events.push_back(ev);
                dispatch(ev);
            }
        }
    }

    return events;
}

} // namespace resources
} // namespace neon
