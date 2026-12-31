#include "catch_amalgamated.hpp"
#include "environment/weather.h"
#include "environment/worldgen.h"
#include "scene/scene.h"
#include "scripting/cutscene.h"
#include "ui/inputmap.h"
#include "ui/language.h"
#include "ui/tracker.h"

#include <cmath>
#include <string>
#include <unordered_map>

using namespace neon;
using namespace neon::environment;
using namespace neon::scripting;
using namespace neon::ui;

namespace {

bool any_contains(const std::vector<std::string>& items, const std::string& needle) {
    for (const auto& s : items) {
        if (s.find(needle) != std::string::npos) return true;
    }
    return false;
}

bool approx(f32 a, f32 b, f32 eps = 1e-3f) { return std::fabs(a - b) <= eps; }

} // namespace

// ------------------------------------------------------------------ cutscene

TEST_CASE("Cutscene preset round-trips and samples the timeline", "[director]") {
    auto cs = Cutscene::make_preset("intro");
    REQUIRE_FALSE(cs.has_errors());
    REQUIRE(cs.total_duration() == Catch::Approx(10.0f));
    REQUIRE(cs.clips.size() == 5);

    const auto j = cs.to_json();
    REQUIRE(j["format"].as_string() == "neon.cutscene.v1");
    Cutscene parsed;
    std::string err;
    REQUIRE(parsed.from_json(j, &err));
    REQUIRE(parsed.clips.size() == cs.clips.size());
    REQUIRE(parsed.clips[2].sound == "assets/sounds/intro_line.wav");
    REQUIRE(parsed.clips[2].subtitle_key == "intro.line1");

    // Camera push-in midpoint (t=2 of 0..4s): x lerps -6 -> -1.5.
    const auto mid = cs.sample(2.0f);
    REQUIRE(approx(mid.camera_position[0], -3.75f, 0.01f));
    REQUIRE(approx(mid.fov, 52.5f, 0.01f));
    // Edge fades: black at t=0, clear in the middle.
    REQUIRE(cs.sample(0.0f).fade_alpha > 0.9f);
    REQUIRE(cs.sample(5.0f).fade_alpha < 0.05f);
    // Letterbox bars fully in mid-cutscene, easing at the very start.
    REQUIRE(approx(cs.sample(5.0f).letterbox, 0.14f));
    REQUIRE(cs.sample(0.1f).letterbox < 0.14f);
    // Dialogue line carries its sound + speaker.
    const auto line = cs.sample(5.0f);
    REQUIRE(line.dialogue_speaker == "Guide");
    REQUIRE(line.dialogue_sound == "assets/sounds/intro_line.wav");
    REQUIRE(line.active_kind == "dialogue");
    // Title card near the end.
    REQUIRE(cs.sample(8.5f).title == "NEON ADVENTURE");
    // sample_json exposes skip info for the HUD.
    const auto sj = cs.sample_json(5.0f);
    REQUIRE(sj["skippable"].as_bool() == true);
    REQUIRE(sj["total"].as_number() == Catch::Approx(10.0));
}

TEST_CASE("Cutscene validation flags duplicate clip ids", "[director]") {
    auto cs = Cutscene::make_preset("intro");
    cs.clips.push_back(cs.clips[0]);
    REQUIRE(cs.has_errors());
    REQUIRE(any_contains(cs.validate(), "duplicate clip id"));
}

// ------------------------------------------------------------------- weather

TEST_CASE("Weather presets round-trip and sample day/night", "[director]") {
    auto w = Weather::make_preset("sunset_rain");
    REQUIRE_FALSE(w.has_errors());
    REQUIRE(Weather::preset_names().size() == 7);

    const auto j = w.to_json();
    REQUIRE(j["format"].as_string() == "neon.weather.v1");
    Weather parsed;
    std::string err;
    REQUIRE(parsed.from_json(j, &err));
    REQUIRE(parsed.id == "sunset_rain");
    REQUIRE(approx(parsed.rain, 0.8f));

    const Weather clear;
    const auto noon = clear.sample(12.0f);
    REQUIRE(noon.sun_intensity > 0.5f);
    REQUIRE_FALSE(noon.is_night);
    const auto night = clear.sample(0.0f);
    REQUIRE(night.is_night);
    REQUIRE(night.moon_intensity > 0.3f);
    REQUIRE(night.sun_intensity < 0.05f);

    const auto storm = Weather::make_preset("storm").sample(16.0f);
    REQUIRE(storm.perf_cost > 0.5f);
    REQUIRE(storm.sky_color[0] < noon.sky_color[0] + 0.3f);

    const auto sj = clear.sample_json(12.0f);
    REQUIRE(sj["sky_color"].is_array());
    REQUIRE(sj["is_night"].as_bool() == false);
}

TEST_CASE("Weather cycle advances the hour deterministically", "[director]") {
    Weather w;
    w.day_length_hours = 1.0f;
    w.start_hour = 6.0f;
    w.cycle_speed = 1.0f;
    REQUIRE(approx(w.hour_at(0.0f), 6.0f));
    REQUIRE(approx(w.hour_at(1800.0f), 18.0f));
    REQUIRE(approx(w.hour_at(3600.0f), 6.0f));
    w.day_length_hours = 0.0f;
    REQUIRE(w.has_errors());
}

// ------------------------------------------------------------------ worldgen

TEST_CASE("Worldgen is deterministic and locked placements survive", "[director]") {
    auto a = WorldGenSpec::make_preset("village");
    a.generate();
    const usize first_len = a.placements.size();
    REQUIRE(first_len > 10);
    std::vector<std::string> snapshot;
    for (const auto& p : a.placements) snapshot.push_back(p.id);

    a.placements[0].locked = true;
    a.placements[0].id = "locked_tower";
    a.placements[0].prefab = "tower";
    a.placements[0].position[0] = 12.0f;
    a.placements[0].position[1] = 0.0f;
    a.placements[0].position[2] = -3.0f;
    const std::string locked_id = "locked_tower";
    a.generate();
    bool found = false;
    for (const auto& p : a.placements) {
        if (p.id == locked_id && p.locked && approx(p.position[0], 12.0f) && approx(p.position[2], -3.0f)) {
            found = true;
        }
    }
    REQUIRE(found);

    auto b = WorldGenSpec::make_preset("village");
    b.generate();
    std::vector<std::string> b_ids;
    for (const auto& p : b.placements) b_ids.push_back(p.id);
    REQUIRE(b_ids == snapshot);

    // Round-trip + scene JSON that the engine scene loader accepts.
    WorldGenSpec parsed;
    std::string err;
    REQUIRE(parsed.from_json(a.to_json(), &err));
    REQUIRE(parsed.seed == a.seed);
    REQUIRE(parsed.placements.size() == a.placements.size());
    const auto sj = a.to_scene_json();
    REQUIRE(sj["format"].as_string() == "neon.scene");
    REQUIRE(sj["worldgen"]["format"].as_string() == "neon.worldgen.v1");
    scene::Scene sc;
    REQUIRE(sc.load_json(sj, &err));
    usize enabled = 0;
    bool has_spawn = false, has_goal = false;
    for (const auto& p : a.placements) {
        if (p.enabled) ++enabled;
        if (p.role == "spawn") has_spawn = true;
        if (p.role == "goal") has_goal = true;
    }
    REQUIRE(sc.entity_count() == enabled);
    REQUIRE(has_spawn);
    REQUIRE(has_goal);
    REQUIRE_FALSE(a.has_errors());
}

TEST_CASE("Worldgen kinds change the layout", "[director]") {
    auto f = WorldGenSpec::make_preset("forest");
    f.generate();
    usize trees = 0;
    for (const auto& p : f.placements) {
        REQUIRE(p.role != "building");
        if (p.role == "tree") ++trees;
    }
    REQUIRE(trees >= 20);
}

// ------------------------------------------------------------------ tracker

TEST_CASE("Tracker HUD state follows quest flags", "[director]") {
    auto t = TrackerConfig::make_preset("full");
    REQUIRE_FALSE(t.has_errors());

    TrackerConfig parsed;
    std::string err;
    REQUIRE(parsed.from_json(t.to_json(), &err));
    REQUIRE(parsed.quests.size() == 1);
    REQUIRE(parsed.markers.size() == 3);

    const f32 player[3] = {0.0f, 0.0f, 0.0f};
    // Inactive: no active quests, giver marker always visible.
    const auto hud0 = t.hud_state(FlagMap{}, player);
    REQUIRE(hud0["active_quests"].size() == 0);
    REQUIRE(hud0["markers"].size() == 2); // bram + potion (has_potion unset = false)

    // Active: first step shown, goal marker appears.
    const auto hud1 = t.hud_state(FlagMap{{"quest_rat_cellar", "active"}}, player);
    REQUIRE(hud1["active_quests"].size() == 1);
    REQUIRE(hud1["active_quests"][0]["step_id"].as_string() == "accepted");
    bool has_cellar = false;
    for (usize i = 0; i < hud1["markers"].size(); ++i) {
        if (hud1["markers"][i]["id"].as_string() == "cellar") has_cellar = true;
    }
    REQUIRE(has_cellar);

    // Step flag flips the objective; minimap coords stay in 0..1.
    const auto hud2 = t.hud_state(
        FlagMap{{"quest_rat_cellar", "active"}, {"quest_rat_cellar_done", "true"}}, player);
    REQUIRE(hud2["active_quests"][0]["step_id"].as_string() == "complete");
    const auto& bram = hud2["markers"][0];
    REQUIRE(bram["id"].as_string() == "bram");
    const double mx = bram["map_x"].as_number();
    REQUIRE(mx > 0.5);
    REQUIRE(mx < 0.6);
    REQUIRE(hud2["show_minimap"].as_bool() == true);
}

// ----------------------------------------------------------------- language

TEST_CASE("Language switching, fallback and subtitles work", "[director]") {
    auto sys = LanguageSystem::make_preset();
    REQUIRE_FALSE(sys.has_errors());
    REQUIRE(sys.text("intro.line1").find("legend") != std::string::npos);

    REQUIRE(sys.set_language("fa"));
    REQUIRE(sys.text("intro.line1").find("\xD8\xA7\xD9\x81\xD8\xB3\xD8\xA7\xD9\x86\xD9\x87") != std::string::npos);
    REQUIRE_FALSE(sys.set_language("xx"));

    // Missing key falls back to English, then to the key itself.
    sys.pack("fa")->strings.erase("ui.skip");
    REQUIRE(sys.text("ui.skip") == "Skip");
    REQUIRE(sys.text("no.such.key") == "no.such.key");
    REQUIRE(any_contains(sys.missing_keys("fa"), "ui.skip"));

    // Subtitle payload carries style + rtl.
    json::Value sub;
    REQUIRE(sys.subtitle_for("intro.line1", "", sub));
    REQUIRE(sub["rtl"].as_bool() == true);
    REQUIRE(sub["style"]["font_size"].as_number() == Catch::Approx(20.0));
    REQUIRE(sub["language"].as_string() == "fa");
    sys.subtitles_enabled = false;
    REQUIRE_FALSE(sys.subtitle_for("intro.line1", "hi", sub));

    // Round-trip preserves packs + current language.
    LanguageSystem parsed;
    std::string err;
    REQUIRE(parsed.from_json(sys.to_json(), &err));
    REQUIRE(parsed.packs.size() == 2);
    REQUIRE(parsed.current == "fa");
}

// ------------------------------------------------------------------ inputmap

TEST_CASE("Input map resolves all devices and round-trips", "[director]") {
    auto m = InputMap::make_preset();
    REQUIRE_FALSE(m.has_errors());
    std::string action;
    REQUIRE(m.resolve("keyboard", "w", 0.0f, action));
    REQUIRE(action == "move");
    REQUIRE(m.resolve("keyboard", "SPACE", 0.0f, action));
    REQUIRE(action == "jump");
    REQUIRE(m.resolve("gamepad", "south", 0.0f, action));
    REQUIRE(action == "jump");
    REQUIRE(m.resolve("touch", "btn_interact", 0.0f, action));
    REQUIRE(action == "interact");
    // Axis inside deadzone does not trigger; outside does.
    REQUIRE_FALSE(m.resolve("gamepad", "left_stick_y", 0.05f, action));
    REQUIRE(m.resolve("gamepad", "left_stick_y", -0.8f, action));
    REQUIRE(action == "move");
    REQUIRE(m.axis_strength("move", 0.05f) == 0.0f);
    REQUIRE(m.axis_strength("move", 1.0f) > 0.9f);
    // Touch controls list honors the toggle.
    REQUIRE(m.touch_controls_json().size() > 0);
    auto off = m;
    off.touch_enabled = false;
    REQUIRE(off.touch_controls_json().size() == 0);

    InputMap parsed;
    std::string err;
    REQUIRE(parsed.from_json(m.to_json(), &err));
    REQUIRE(parsed.bindings.size() == m.bindings.size());
    REQUIRE(parsed.resolve("keyboard", "e", 0.0f, action));
    REQUIRE(action == "interact");
}
