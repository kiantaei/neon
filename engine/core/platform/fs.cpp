#include "core/platform/fs.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#include <io.h>
#define NEON_MKDIR(p) _mkdir(p)
#define NEON_STAT _stat
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>
#include <unistd.h>
#include <errno.h>
#define NEON_STAT stat
#endif

namespace neon {
namespace fs {

static bool has_drive_prefix(const std::string& p) {
    if (p.size() < 2 || p[1] != ':') return false;
    const char c = p[0];
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

struct PathRoot {
    std::string prefix;
    size_t remainder = 0;
    bool absolute = false;
    bool drive_relative = false;
};

// Split a cleaned path into its root and the components that may contain .. .
// Drive-relative paths (C:foo) are retained as such; drive-absolute paths
// (C:/foo), POSIX paths, and UNC paths have an absolute root.
static PathRoot split_root(const std::string& p) {
    PathRoot root;
    if (p.rfind("//", 0) == 0) {
        root.absolute = true;
        const size_t server_end = p.find('/', 2);
        if (server_end == std::string::npos) {
            root.prefix = p;
            root.remainder = p.size();
            return root;
        }
        const size_t share_end = p.find('/', server_end + 1);
        if (share_end == std::string::npos) {
            root.prefix = p;
            root.remainder = p.size();
            return root;
        }
        root.prefix = p.substr(0, share_end);
        root.remainder = share_end + 1;
        return root;
    }
    if (has_drive_prefix(p) && p.size() >= 3 && p[2] == '/') {
        root.prefix = p.substr(0, 3);
        root.remainder = 3;
        root.absolute = true;
        return root;
    }
    if (!p.empty() && p[0] == '/') {
        root.prefix.assign(1, '/');
        root.remainder = 1;
        root.absolute = true;
        return root;
    }
    if (has_drive_prefix(p)) {
        root.prefix = p.substr(0, 2);
        root.remainder = 2;
        root.drive_relative = true;
    }
    return root;
}

static bool has_path_root(const std::string& p) {
    // Treat drive-qualified paths as rooted for lexical operations on every
    // host. This keeps manifests and paths portable between POSIX and Windows.
    return !p.empty() && (p[0] == '/' || has_drive_prefix(p));
}

static std::string clean_sep(std::string p) {
    for (char& c : p) if (c == '\\') c = '/';
    const bool unc = p.size() >= 2 && p[0] == '/' && p[1] == '/';
    std::string out;
    out.reserve(p.size());
    bool last_slash = false;
    for (char c : p) {
        if (c == '/') {
            // Preserve the two leading slashes of a UNC path while collapsing
            // repeated separators elsewhere.
            if (last_slash && !(unc && out.size() == 1)) continue;
            last_slash = true;
        } else {
            last_slash = false;
        }
        out += c;
    }
    return out;
}

std::string normalize(const std::string& path) {
    const std::string p = clean_sep(path);
    const PathRoot root = split_root(p);
    std::vector<std::string> parts;
    std::stringstream ss(p.substr(root.remainder));
    std::string item;
    while (std::getline(ss, item, '/')) {
        if (item.empty() || item == ".") continue;
        if (item == "..") {
            if (!parts.empty() && parts.back() != "..") parts.pop_back();
            else if (!root.absolute) parts.push_back("..");
        } else {
            parts.push_back(item);
        }
    }

    std::string out = root.prefix;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (out.empty()) {
            out = parts[i];
        } else if (root.drive_relative && i == 0) {
            out += parts[i]; // C:foo, rather than C:/foo
        } else {
            if (out.back() != '/') out += '/';
            out += parts[i];
        }
    }
    return out.empty() ? "." : out;
}

std::string join(const std::string& a, const std::string& b) {
    const std::string left = clean_sep(a);
    const std::string right = clean_sep(b);
    if (left.empty()) return normalize(right);
    if (right.empty()) return normalize(left);
    // An absolute right-hand path replaces the left-hand path, just as it
    // does for filesystem path joins on both POSIX and Windows.
    if (has_path_root(right)) return normalize(right);
    const char la = left.back(), fb = right.front();
    if (la == '/' && fb == '/') return normalize(left + right.substr(1));
    if (la == '/' || fb == '/') return normalize(left + right);
    return normalize(left + "/" + right);
}

std::string dirname(const std::string& path) {
    const std::string p = normalize(path);
    const auto pos = p.find_last_of('/');
    if (pos == std::string::npos) return ".";
    if (pos == 0) return "/";
    if (pos == 1 && p.rfind("//", 0) == 0) return p;
    if (pos == 2 && has_drive_prefix(p) && p[2] == '/') return p.substr(0, 3);
    return p.substr(0, pos);
}

std::string basename(const std::string& path) {
    const std::string p = normalize(path);
    const auto pos = p.find_last_of('/');
    return pos == std::string::npos ? p : p.substr(pos + 1);
}

std::string stem(const std::string& path) {
    const std::string b = basename(path);
    const auto pos = b.find_last_of('.');
    if (pos == std::string::npos) return b;
    return b.substr(0, pos);
}

std::string ext(const std::string& path) {
    const std::string b = basename(path);
    const auto pos = b.find_last_of('.');
    if (pos == std::string::npos) return "";
    return b.substr(pos); // includes dot
}

std::string absolute(const std::string& path) {
    const std::string p = clean_sep(path);
    if (has_path_root(p)) return normalize(p);
    return normalize(join(cwd(), p));
}

bool exists(const std::string& path) {
#ifdef _WIN32
    return _access(path.c_str(), 0) == 0;
#else
    return ::access(path.c_str(), F_OK) == 0;
#endif
}

FileStat stat(const std::string& path) {
    FileStat fs;
#ifdef _WIN32
    struct _stat s;
    if (_stat(path.c_str(), &s) != 0) return fs;
    fs.exists = true;
    fs.is_dir = (_S_IFDIR & s.st_mode) != 0;
    fs.size = s.st_size;
    fs.mtime_ns = static_cast<int64_t>(s.st_mtime) * 1000000000LL;
#else
    struct stat s;
    if (::stat(path.c_str(), &s) != 0) return fs;
    fs.exists = true;
    fs.is_dir = S_ISDIR(s.st_mode);
    fs.size = s.st_size;
    fs.mtime_ns = static_cast<int64_t>(s.st_mtime) * 1000000000LL;
#endif
    return fs;
}

bool is_dir(const std::string& path) { return stat(path).is_dir; }
bool is_file(const std::string& path) {
    FileStat s = stat(path);
    return s.exists && !s.is_dir;
}

bool make_dirs(const std::string& path) {
    const std::string p = normalize(path);
    if (p.empty() || p == ".") return true;
    const PathRoot root = split_root(p);
    if (!root.prefix.empty() && root.remainder == p.size()) return true;

    std::string cur = root.prefix;
    std::stringstream ss(p.substr(root.remainder));
    std::string item;
    while (std::getline(ss, item, '/')) {
        if (item.empty() || item == ".") continue;
        if (cur.empty()) {
            cur = item;
        } else if (root.drive_relative && cur == root.prefix) {
            cur += item;
        } else {
            cur = join(cur, item);
        }
        if (!exists(cur)) {
#ifdef _WIN32
            if (_mkdir(cur.c_str()) != 0) return false;
#else
            if (::mkdir(cur.c_str(), 0755) != 0) return false;
#endif
        }
    }
    return true;
}

// Inspect the final path component without following links. Directory reparse
// points on Windows (including junctions) must never be traversed either.
static bool remove_entry(const std::string& path, bool recursive) {
    std::string p = clean_sep(path);
    while (p.size() > 1 && p.back() == '/' && !(p.size() == 3 && has_drive_prefix(p)))
        p.pop_back();
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesA(p.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    }
    const bool directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    const bool link = (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    struct stat info;
    if (::lstat(p.c_str(), &info) != 0) return errno == ENOENT || errno == ENOTDIR;
    const bool directory = S_ISDIR(info.st_mode);
    const bool link = S_ISLNK(info.st_mode);
#endif
    if (recursive && directory && !link) {
        for (const auto& entry : list_dir(p, true)) {
            if (!remove_entry(join(p, entry), true)) return false;
        }
    }
#ifdef _WIN32
    return directory ? RemoveDirectoryA(p.c_str()) != 0 : DeleteFileA(p.c_str()) != 0;
#else
    return directory ? ::rmdir(p.c_str()) == 0 : ::unlink(p.c_str()) == 0;
#endif
}

bool remove(const std::string& path) { return remove_entry(path, false); }
bool remove_all(const std::string& path) { return remove_entry(path, true); }

bool copy_file(const std::string& src, const std::string& dst, bool overwrite) {
    if (!overwrite && exists(dst)) return false;
    make_dirs(dirname(dst));
    std::ifstream in(src, std::ios::binary);
    if (!in) return false;
    std::ofstream out(dst, std::ios::binary);
    if (!out) return false;
    out << in.rdbuf();
    return static_cast<bool>(out);
}

std::vector<std::string> list_dir(const std::string& path, bool include_dirs) {
    std::vector<std::string> out;
#ifdef _WIN32
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((path + "/*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        std::string name = fd.cFileName;
        if (name == "." || name == "..") continue;
        bool d = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (d && !include_dirs) continue;
        out.push_back(name);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR* dir = ::opendir(path.c_str());
    if (!dir) return out;
    struct dirent* e;
    while ((e = ::readdir(dir)) != nullptr) {
        std::string name = e->d_name;
        if (name == "." || name == "..") continue;
        bool d = (e->d_type == DT_DIR) ||
                 (e->d_type == DT_UNKNOWN && is_dir(join(path, name)));
        if (d && !include_dirs) continue;
        out.push_back(name);
    }
    ::closedir(dir);
#endif
    std::sort(out.begin(), out.end());
    return out;
}

bool read_file(const std::string& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return true;
}

bool read_file(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    in.seekg(0, std::ios::end);
    std::streamoff sz = in.tellg();
    in.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(sz));
    if (sz > 0) in.read(reinterpret_cast<char*>(out.data()), sz);
    return true;
}

bool write_file(const std::string& path, const std::string& data, bool append) {
    make_dirs(dirname(path));
    std::ofstream out(path, append ? (std::ios::binary | std::ios::app) : std::ios::binary);
    if (!out) return false;
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    return static_cast<bool>(out);
}

bool write_file(const std::string& path, const std::vector<uint8_t>& data) {
    make_dirs(dirname(path));
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    if (!data.empty())
        out.write(reinterpret_cast<const char*>(data.data()),
                  static_cast<std::streamsize>(data.size()));
    return static_cast<bool>(out);
}

std::string cwd() {
#ifdef _WIN32
    char buf[1024];
    GetCurrentDirectoryA(sizeof(buf), buf);
    return normalize(buf);
#else
    char buf[4096];
    return normalize(::getcwd(buf, sizeof(buf)) ? buf : ".");
#endif
}

std::string exe_dir() {
#ifdef _WIN32
    char buf[1024];
    GetModuleFileNameA(nullptr, buf, sizeof(buf));
    return dirname(buf);
#else
    char buf[4096];
    ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) { buf[n] = 0; return dirname(buf); }
    return ".";
#endif
}

std::string temp_dir() {
#ifdef _WIN32
    char buf[1024];
    GetTempPathA(sizeof(buf), buf);
    return normalize(buf);
#else
    const char* t = ::getenv("TMPDIR");
    return normalize(t ? t : "/tmp");
#endif
}

std::vector<std::string> glob(const std::string& pattern) {
    // Support a single trailing wildcard and recursive "**". For simplicity and
    // determinism we implement: split into directory prefix + basename glob.
    std::vector<std::string> out;
    std::string p = normalize(pattern);
    auto pos = p.find_last_of('/');
    std::string dir = pos == std::string::npos ? "." : p.substr(0, pos);
    std::string pat = pos == std::string::npos ? p : p.substr(pos + 1);

    std::function<void(const std::string&, const std::string&)> walk =
        [&](const std::string& base, const std::string& match) {
            for (auto& f : list_dir(base, true)) {
                if (f == "." || f == "..") continue;
                std::string full = join(base, f);
                if (is_dir(full) && match == "**") {
                    walk(full, "**");
                    out.push_back(full);
                } else if (f == match || match == "*" || match == "**") {
                    out.push_back(full);
                }
            }
        };
    walk(dir, pat);
    return out;
}

} // namespace fs
} // namespace neon
