#include "catch_amalgamated.hpp"

#include "profiling/auto_tuner.h"

using namespace neon::profiling;
using namespace neon::render;

TEST_CASE("Auto-tuner detects 8GB iGPU bottlenecks and applies safe optimizations", "[auto_tuner]") {
    AutoTuneInput input;
    input.current_settings = GraphicsSettings::for_preset(GraphicsQualityPreset::ExtraHigh);
    input.profiler.avg_total_ms = 31.5f;
    input.profiler.p95_total_ms = 39.0f;
    input.profiler.last_draw_calls = 190;
    input.profiler.last_instanced_draws = 0;
    input.profiler.last_render_scale = 1.0f;
    input.profiler.process_memory_bytes = 5ULL * 1024ULL * 1024ULL * 1024ULL;
    input.profiler.total_memory_bytes = 8ULL * 1024ULL * 1024ULL * 1024ULL;
    input.total_entities = 60;
    input.instanced_entities = 0;
    input.repeated_uninstanced_props = 24;
    input.unique_meshes = 3;
    input.target_fps = 60.0f;
    input.integrated_gpu = true;

    const auto report = analyze_and_tune(input);
    REQUIRE(report.low_spec_detected);
    REQUIRE(report.needs_tuning);
    REQUIRE(report.estimated_ms_saved > 5.0f);
    REQUIRE(report.estimated_draw_calls_saved >= 20);
    REQUIRE(report.recommended_preset == "Low");
    REQUIRE(report.health_score < 50);

    bool saw_inst = false;
    bool saw_shadow = false;
    bool saw_drs = false;
    bool saw_post = false;
    bool saw_tex = false;
    for (const auto& a : report.actions) {
        if (a.id == "instance_repeated_props") saw_inst = true;
        if (a.id == "tighten_shadow_budget") saw_shadow = true;
        if (a.id == "enable_dynamic_resolution") saw_drs = true;
        if (a.id == "trim_post_fx") saw_post = true;
        if (a.id == "lower_texture_memory") saw_tex = true;
    }
    CHECK(saw_inst);
    CHECK(saw_shadow);
    CHECK(saw_drs);
    CHECK(saw_post);
    CHECK(saw_tex);

    GraphicsSettings target = input.current_settings;
    apply_auto_tune(report, target);
    CHECK(target.shadow_map_size <= 1024);
    CHECK(target.shadow_pcf_samples <= 4);
    CHECK_FALSE(target.soft_shadows);
    CHECK(target.dynamic_resolution);
    CHECK(target.render_scale < 0.9f);
    CHECK_FALSE(target.volumetric_lighting);
    CHECK_FALSE(target.water_reflections);
    CHECK(target.msaa_samples == 0);
    CHECK(target.texture_resolution <= 1024);

    // Partial single-action apply only mutates shadows.
    GraphicsSettings partial = input.current_settings;
    REQUIRE(apply_auto_tune_action("tighten_shadow_budget", input, partial));
    CHECK(partial.shadow_map_size <= 1024);
    CHECK(partial.texture_resolution == input.current_settings.texture_resolution);

    const auto json = report.to_json();
    CHECK(json.contains("actions"));
    CHECK(json.contains("recommended_preset"));
    CHECK(json["actions"].size() == report.actions.size());
}

TEST_CASE("Auto-tuner reports clean score on healthy desktop frame budget", "[auto_tuner]") {
    AutoTuneInput input;
    input.current_settings = GraphicsSettings::for_preset(GraphicsQualityPreset::Medium);
    input.current_settings.dynamic_resolution = true;
    input.profiler.avg_total_ms = 10.2f;
    input.profiler.p95_total_ms = 12.1f;
    input.profiler.last_draw_calls = 32;
    input.profiler.last_render_scale = 0.9f;
    input.profiler.process_memory_bytes = 2ULL * 1024ULL * 1024ULL * 1024ULL;
    input.profiler.total_memory_bytes = 32ULL * 1024ULL * 1024ULL * 1024ULL;
    input.total_entities = 20;
    input.instanced_entities = 14;
    input.repeated_uninstanced_props = 0;
    input.unique_meshes = 4;

    const auto report = analyze_and_tune(input);
    CHECK_FALSE(report.low_spec_detected);
    CHECK_FALSE(report.needs_tuning);
    CHECK(report.health_score == 100);
    CHECK(report.actions.empty());
}
