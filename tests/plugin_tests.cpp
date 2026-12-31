// NEON Engine - Plugin DLL system tests
//
// Covers the config parsing helpers (enabled_plugin_ids / plugin_enabled_in),
// the platform library-file check, and — when the test build provides a real
// plugin library path (NEON_TEST_PLUGIN_PATH) — actually loading the example
// Double Jump plugin, ticking it, and shutting it down.
#include "catch_amalgamated.hpp"
#include "plugins/plugin.h"
#include <cctype>
#include <cmath>

using neon::plugins::PluginManager;
using neon::plugins::enabled_plugin_ids;
using neon::plugins::plugin_enabled_in;

TEST_CASE("plugin config lists enabled ids in file order", "[plugins]") {
    const std::string json =
        "{\"format\":\"neon.plugins.v1\",\"id\":\"plugins\",\"plugins\":["
        "{\"id\":\"double_jump\",\"enabled\":true},"
        "{\"id\":\"speed_boost\",\"enabled\":false},"
        "{\"id\":\"weather_fx\"}]}";
    const auto ids = enabled_plugin_ids(json);
    REQUIRE(ids.size() == 2);
    REQUIRE(ids[0] == "double_jump");
    REQUIRE(ids[1] == "weather_fx"); // no "enabled" field => enabled by default
    REQUIRE(plugin_enabled_in(json, "double_jump"));
    REQUIRE_FALSE(plugin_enabled_in(json, "speed_boost"));
    REQUIRE_FALSE(plugin_enabled_in(json, "never_listed"));
}

TEST_CASE("plugin config tolerates malformed input", "[plugins]") {
    REQUIRE(enabled_plugin_ids("").empty());
    REQUIRE(enabled_plugin_ids("not json").empty());
    REQUIRE(enabled_plugin_ids(R"({"plugins":42})").empty());
    REQUIRE(enabled_plugin_ids(R"([1,2,3])").empty());
    // Empty/missing config means "everything enabled" for the helper.
    REQUIRE(plugin_enabled_in("", "anything"));
    REQUIRE(plugin_enabled_in(R"({"plugins":[]})", "anything"));
}

TEST_CASE("plugin library file detection follows the platform extension", "[plugins]") {
    const std::string ext = PluginManager::library_extension();
    REQUIRE((ext == ".dll" || ext == ".so" || ext == ".dylib"));
    REQUIRE(PluginManager::is_library_file("plugins/double_jump" + ext));
    std::string upper_ext = ext;
    for (auto& c : upper_ext) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    REQUIRE(PluginManager::is_library_file("plugins/DOUBLE_JUMP" + upper_ext));
    REQUIRE_FALSE(PluginManager::is_library_file("plugins/readme.txt"));
    REQUIRE_FALSE(PluginManager::is_library_file("plugins/double_jump.cpp"));
    REQUIRE_FALSE(PluginManager::is_library_file("plugins/double_jump"));
}

TEST_CASE("loading a missing folder is a warning, never a crash", "[plugins]") {
    PluginManager manager;
    const auto report = manager.load_from_dir("/definitely/not/a/real/plugins/folder", {}, "/tmp");
    REQUIRE(report.loaded_count() == 0);
    REQUIRE(report.errors.empty());
    REQUIRE_FALSE(report.warnings.empty());
    REQUIRE(manager.empty());
}

TEST_CASE("loading a non-library file fails cleanly", "[plugins]") {
    PluginManager manager;
    std::string error;
    REQUIRE_FALSE(manager.load_file("plugins/readme.txt", "/tmp", &error));
    REQUIRE(error.find("Not a plugin library") != std::string::npos);
    REQUIRE(manager.empty());
}

#ifdef NEON_TEST_PLUGIN_PATH
TEST_CASE("example plugin DLL loads, ticks and shuts down", "[plugins]") {
    PluginManager manager;
    std::string error;
    REQUIRE(manager.load_file(NEON_TEST_PLUGIN_PATH, "/tmp", &error));
    REQUIRE(manager.size() == 1);
    const auto* plugin = manager.find("double_jump");
    REQUIRE(plugin != nullptr);
    REQUIRE(plugin->loaded);
    REQUIRE(plugin->enabled);

    // Airborne second jump press: jump output grows by 20%.
    NeonPluginFrame frame{};
    frame.grounded = 0;
    frame.jump_pressed = 1;
    frame.jump = 8.2f;
    frame.speed = 6.0f;
    frame.gravity = 22.0f;
    frame.pickup_radius = 0.8f;
    frame.points_per_pickup = 10;
    manager.tick(frame);
    REQUIRE(frame.jump == Catch::Approx(9.84f));

    // Grounded jump press: the example leaves the frame alone.
    NeonPluginFrame grounded_frame = frame;
    grounded_frame.grounded = 1;
    grounded_frame.jump = 8.2f;
    manager.tick(grounded_frame);
    REQUIRE(grounded_frame.jump == Catch::Approx(8.2f));

    // Duplicate id: loading the same DLL again is refused.
    std::string dup_error;
    REQUIRE_FALSE(manager.load_file(NEON_TEST_PLUGIN_PATH, "/tmp", &dup_error));
    REQUIRE(dup_error.find("Duplicate") != std::string::npos);

    manager.shutdown();
    REQUIRE(manager.empty());
    manager.shutdown(); // safe to call twice
}
#endif
