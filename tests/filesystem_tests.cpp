#include "catch_amalgamated.hpp"

#include "core/platform/fs.h"
#include <chrono>
#include <filesystem>
#include <fstream>

TEST_CASE("recursive removal unlinks directory and dangling symlinks", "[filesystem]") {
    namespace stdfs = std::filesystem;
    const auto base = stdfs::temp_directory_path() /
        ("neon_remove_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup { stdfs::path path; ~Cleanup() { std::error_code ec; stdfs::remove_all(path, ec); } } cleanup{base};
    const auto tree = base / "tree";
    const auto outside = base / "outside";
    stdfs::create_directories(tree);
    stdfs::create_directories(outside);
    std::ofstream(outside / "keep.txt") << "keep";
    std::error_code ec;
    stdfs::create_directory_symlink(outside, tree / "link", ec);
    if (ec) { WARN("Directory symlinks unavailable: " << ec.message()); return; }
    stdfs::create_symlink(base / "missing", tree / "dangling", ec);
    REQUIRE_FALSE(ec);
    REQUIRE(neon::fs::remove_all(tree.string()));
    REQUIRE_FALSE(stdfs::exists(tree));
    REQUIRE(stdfs::exists(outside / "keep.txt"));
    stdfs::create_directory_symlink(outside, tree, ec);
    REQUIRE_FALSE(ec);
    REQUIRE(neon::fs::remove_all(tree.string() + "/"));
    REQUIRE(stdfs::exists(outside / "keep.txt"));
    REQUIRE_FALSE(stdfs::is_symlink(stdfs::symlink_status(tree)));
}

TEST_CASE("path normalization preserves Windows and UNC roots", "[filesystem]") {
    REQUIRE(neon::fs::normalize(R"(C:\Users\neon\..\assets)") == "C:/Users/assets");
    REQUIRE(neon::fs::normalize("C:/") == "C:/");
    REQUIRE(neon::fs::normalize("C:foo/../bar") == "C:bar");
    REQUIRE(neon::fs::normalize("//server/share/assets/../triangle.obj") ==
            "//server/share/triangle.obj");
    REQUIRE(neon::fs::normalize("/tmp/../var") == "/var");
}

TEST_CASE("path joins preserve absolute Windows paths", "[filesystem]") {
    REQUIRE(neon::fs::join("C:/project", "assets/triangle.obj") ==
            "C:/project/assets/triangle.obj");
    REQUIRE(neon::fs::join("C:/project", "D:/shared/triangle.obj") ==
            "D:/shared/triangle.obj");
    REQUIRE(neon::fs::join("C:/project", R"(\\server\share\triangle.obj)") ==
            "//server/share/triangle.obj");
    REQUIRE(neon::fs::absolute("D:/a/neon/tests/data") == "D:/a/neon/tests/data");
    REQUIRE(neon::fs::dirname("C:/triangle.obj") == "C:/");
    REQUIRE(neon::fs::dirname("C:/assets/triangle.obj") == "C:/assets");
}
