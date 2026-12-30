#include "profiling/auto_tuner.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace neon {
namespace profiling {

namespace {

f32 quantize_scale(f32 s, f32 lo = 0.55f, f32 hi = 1.0f) {
    const f32 clamped = std::clamp(s, lo, hi);
    return std::round(clamped * 20.0f) / 20.0f;
}

std::string fmt1(f32 v) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(1) << v;
    return oss.str();
}

std::string fmt_pct(f32 s) {
    return std::to_string(static_cast<int>(std::round(s * 100.0f))) + "%";
}

f32 effective_frame_ms(const FrameBudgetSummary& p) {
    if (p.p95_total_ms > 0.0f) return std::max(p.avg_total_ms, p.p95_total_ms * 0.9f);
    if (p.avg_total_ms > 0.0f) return p.avg_total_ms;
    return p.avg_render_ms;
}

bool has_ram_pressure(const AutoTuneInput& input, f64& out_share_pct, bool& out_low_ram) {
    const u64 total = input.profiler.total_memory_bytes;
    const u64 rss = input.profiler.process_memory_bytes;
    out_low_ram = (total > 0 && total <= input.low_ram_threshold_bytes);
    out_share_pct = (total > 0 && rss > 0)
        ? (static_cast<f64>(rss) / static_cast<f64>(total)) * 100.0
        : 0.0;
    return out_low_ram || out_share_pct >= 58.0;
}

} // namespace

const char* auto_tune_severity_name(AutoTuneSeverity s) {
    switch (s) {
        case AutoTuneSeverity::Info: return "info";
        case AutoTuneSeverity::Warning: return "warning";
        case AutoTuneSeverity::Critical: return "critical";
    }
    return "info";
}

AutoTuneReport analyze_and_tune(const AutoTuneInput& input) {
    AutoTuneReport report;
    report.target_fps = std::clamp(input.target_fps, 15.0f, 240.0f);
    report.target_frame_ms = 1000.0f / report.target_fps;
    report.current_frame_ms = effective_frame_ms(input.profiler);
    report.tuned_settings = input.current_settings;

    f64 ram_share_pct = 0.0;
    bool low_ram = false;
    const bool ram_pressure = has_ram_pressure(input, ram_share_pct, low_ram);
    report.low_spec_detected = low_ram || input.integrated_gpu || input.aggressive;

    const bool frame_over = report.current_frame_ms > report.target_frame_ms * 1.05f;
    const bool frame_severe = report.current_frame_ms > report.target_frame_ms * 1.45f;
    const u32 draws = input.profiler.last_draw_calls;
    const bool draw_heavy = draws >= 100 || input.repeated_uninstanced_props >= 3;

    auto& tuned = report.tuned_settings;
    f32 saved_ms = 0.0f;
    u32 saved_draws = 0;

    // 1. Instance repeated props to slash draw calls and CPU driver overhead.
    if (input.repeated_uninstanced_props >= 3 ||
        (draws >= 120 && input.instanced_entities * 2 < input.total_entities)) {
        const u32 est_draws = input.repeated_uninstanced_props >= 3
            ? (input.repeated_uninstanced_props > input.unique_meshes
                   ? input.repeated_uninstanced_props - input.unique_meshes
                   : input.repeated_uninstanced_props - 1)
            : (draws / 3);
        const f32 est_ms = std::clamp(static_cast<f32>(est_draws) * 0.06f, 0.4f, 6.0f);
        AutoTuneAction act;
        act.id = "instance_repeated_props";
        act.severity = (est_draws >= 40 || input.repeated_uninstanced_props >= 12)
            ? AutoTuneSeverity::Critical
            : AutoTuneSeverity::Warning;
        act.category = "instancing";
        act.title = "Instance repeated scene props";
        act.reason = "Repeated props without instancing amplify draw calls and CPU submission cost on integrated GPUs.";
        act.current_value = std::to_string(input.instanced_entities) + " instanced / " +
                            std::to_string(draws) + " draws";
        act.recommended_value = "Enable instancing (~" + std::to_string(est_draws) + " fewer draws)";
        act.estimated_ms_saved = est_ms;
        act.estimated_draw_calls_saved = est_draws;
        act.safe_auto_apply = true;
        report.actions.push_back(act);
        saved_ms += est_ms;
        saved_draws += est_draws;
    }

    // 2. Tighten shadow budget (map size, PCF taps, frustum extent, soft shadows).
    if ((frame_over || report.low_spec_detected) &&
        (tuned.shadow_map_size > 1024 || tuned.shadow_pcf_samples > 4 ||
         tuned.shadow_extent > 60.0f || (frame_severe && tuned.soft_shadows))) {
        const std::string cur = std::to_string(tuned.shadow_map_size) + "px · " +
                                std::to_string(tuned.shadow_pcf_samples) + " PCF · " +
                                fmt1(tuned.shadow_extent) + "m";
        const bool tight = frame_severe || input.aggressive || low_ram;
        const int next_map = tight ? std::min(tuned.shadow_map_size, 1024)
                                   : std::min(tuned.shadow_map_size, 1536);
        const int next_pcf = tight ? std::min(tuned.shadow_pcf_samples, 4)
                                   : std::min(tuned.shadow_pcf_samples, 8);
        const f32 next_ext = tight ? std::min(tuned.shadow_extent, 52.0f)
                                   : std::min(tuned.shadow_extent, 65.0f);
        const bool next_soft = tight ? false : tuned.soft_shadows;

        f32 est_ms = 0.0f;
        if (next_map < tuned.shadow_map_size) est_ms += (tuned.shadow_map_size >= 4096 ? 2.4f : 1.1f);
        if (next_pcf < tuned.shadow_pcf_samples) est_ms += (tuned.shadow_pcf_samples >= 16 ? 1.8f : 0.8f);
        if (!next_soft && tuned.soft_shadows) est_ms += 0.9f;
        est_ms = std::max(0.5f, est_ms);

        tuned.shadow_map_size = next_map;
        tuned.shadow_pcf_samples = next_pcf;
        tuned.shadow_extent = next_ext;
        tuned.soft_shadows = next_soft;
        tuned.shadow_quality = tight ? "low" : "medium";

        AutoTuneAction act;
        act.id = "tighten_shadow_budget";
        act.severity = frame_severe ? AutoTuneSeverity::Critical : AutoTuneSeverity::Warning;
        act.category = "shadows";
        act.title = "Tighten shadow map & PCF budget";
        act.reason = "Oversized shadow maps and high PCF sample counts saturate fill-rate and memory bandwidth on iGPUs.";
        act.current_value = cur;
        act.recommended_value = std::to_string(next_map) + "px · " +
                                std::to_string(next_pcf) + " PCF · " +
                                fmt1(next_ext) + "m" + (next_soft ? "" : " (hard)");
        act.estimated_ms_saved = est_ms;
        act.safe_auto_apply = true;
        report.actions.push_back(act);
        saved_ms += est_ms;
    }

    // 3. Enable dynamic resolution + RCAS sharpening and lower render_scale if over budget.
    const f32 cur_scale = input.profiler.last_render_scale > 0.1f
        ? input.profiler.last_render_scale
        : tuned.render_scale;
    const f32 ratio = report.current_frame_ms > 0.1f
        ? (report.target_frame_ms / report.current_frame_ms)
        : 1.0f;
    const f32 suggested_scale = frame_over
        ? quantize_scale(std::min(cur_scale, cur_scale * std::sqrt(std::max(0.32f, ratio))))
        : (report.low_spec_detected ? std::min(cur_scale, 0.75f) : cur_scale);

    if ((!tuned.dynamic_resolution && (frame_over || report.low_spec_detected)) ||
        (frame_over && suggested_scale + 0.04f < cur_scale)) {
        const std::string cur_desc = (tuned.dynamic_resolution ? "DRS on · " : "DRS off · ") + fmt_pct(cur_scale);
        const f32 next_scale = std::min(cur_scale, suggested_scale);
        const f32 est_ms = frame_over
            ? std::clamp((1.0f - (next_scale * next_scale) / std::max(0.25f, cur_scale * cur_scale)) *
                             report.current_frame_ms * 0.65f, 0.8f, 12.0f)
            : 1.0f;

        tuned.dynamic_resolution = true;
        tuned.min_render_scale = std::min(tuned.min_render_scale, 0.55f);
        tuned.target_fps = report.target_fps;
        tuned.render_scale = next_scale;
        tuned.upscale_sharpness = std::max(tuned.upscale_sharpness, 0.42f);

        AutoTuneAction act;
        act.id = "enable_dynamic_resolution";
        act.severity = frame_severe ? AutoTuneSeverity::Critical : AutoTuneSeverity::Warning;
        act.category = "resolution";
        act.title = "Enable dynamic resolution & sharp upscaling";
        act.reason = "Scaling internal render resolution down while sharpening keeps HUD crisp and protects 60 FPS on iGPUs.";
        act.current_value = cur_desc;
        act.recommended_value = "DRS on · " + fmt_pct(next_scale) + " (min 55%, sharp 0.42)";
        act.estimated_ms_saved = est_ms;
        act.safe_auto_apply = true;
        report.actions.push_back(act);
        saved_ms += est_ms;
    }

    // 4. Trim heavy post-FX / MSAA / volumetric & particle budgets.
    if ((frame_over || report.low_spec_detected) &&
        (tuned.volumetric_lighting || tuned.water_reflections || tuned.msaa_samples > 0 ||
         tuned.max_particles > 1500 || tuned.max_dynamic_lights > 12)) {
        const bool had_vol = tuned.volumetric_lighting;
        const bool had_refl = tuned.water_reflections;
        const int had_msaa = tuned.msaa_samples;
        f32 est_ms = 0.0f;
        if (had_vol) { tuned.volumetric_lighting = false; est_ms += 1.6f; }
        if (had_refl) { tuned.water_reflections = false; est_ms += 1.4f; }
        if (had_msaa > 0) { tuned.msaa_samples = 0; tuned.fxaa_enabled = true; tuned.anti_aliasing = "fxaa"; est_ms += 1.5f; }
        if (tuned.max_particles > 1500) { tuned.max_particles = 1200; est_ms += 0.4f; }
        if (tuned.max_dynamic_lights > 12) { tuned.max_dynamic_lights = 8; est_ms += 0.6f; }
        tuned.bloom_mips = std::min(tuned.bloom_mips, 2);

        AutoTuneAction act;
        act.id = "trim_post_fx";
        act.severity = (frame_severe || had_msaa >= 4) ? AutoTuneSeverity::Warning : AutoTuneSeverity::Info;
        act.category = "post_fx";
        act.title = "Trim post-FX, MSAA & particle budgets";
        act.reason = "Volumetrics, reflections, and MSAA compete for bandwidth on shared-memory integrated GPUs; FXAA stays cheap and readable.";
        act.current_value = "MSAA " + std::to_string(had_msaa) + "x" +
                            (had_vol ? " · Vol" : "") + (had_refl ? " · Refl" : "");
        act.recommended_value = "FXAA · Vol off · Refl off · 1200 particles · 8 lights";
        act.estimated_ms_saved = est_ms;
        act.safe_auto_apply = true;
        report.actions.push_back(act);
        saved_ms += est_ms;
    }

    // 5. Lower texture resolution & anisotropic filtering under RAM pressure.
    if (ram_pressure && (tuned.texture_resolution > 1024 || tuned.anisotropic_filtering > 4.0f)) {
        const int prev_res = tuned.texture_resolution;
        const f32 prev_af = tuned.anisotropic_filtering;
        const int next_res = (input.aggressive || ram_share_pct >= 72.0) ? 512 : 1024;
        tuned.texture_resolution = std::min(tuned.texture_resolution, next_res);
        tuned.anisotropic_filtering = std::min(tuned.anisotropic_filtering, 4.0f);
        tuned.texture_quality = next_res <= 512 ? "low" : "medium";

        AutoTuneAction act;
        act.id = "lower_texture_memory";
        act.severity = (ram_share_pct >= 70.0) ? AutoTuneSeverity::Critical : AutoTuneSeverity::Warning;
        act.category = "memory";
        act.title = "Cap texture resolution for 8 GB RAM";
        act.reason = "High-resolution textures exhaust shared system RAM on 8 GB / iGPU laptops and trigger paging stutters.";
        act.current_value = std::to_string(prev_res) + "px · " + fmt1(prev_af) + "x AF";
        act.recommended_value = std::to_string(tuned.texture_resolution) + "px · 4.0x AF";
        act.estimated_ms_saved = 0.7f;
        act.safe_auto_apply = true;
        report.actions.push_back(act);
        saved_ms += 0.7f;
    }

    // 6. Recommend canonical preset tier step-down.
    const auto rec_preset = (report.low_spec_detected && (frame_severe || ram_pressure || draw_heavy))
        ? render::GraphicsQualityPreset::Low
        : (frame_over || report.low_spec_detected)
            ? render::GraphicsQualityPreset::Medium
            : input.current_settings.preset;
    report.recommended_preset = render::graphics_preset_name(rec_preset);

    if (static_cast<int>(rec_preset) < static_cast<int>(input.current_settings.preset)) {
        AutoTuneAction act;
        act.id = "lower_quality_preset";
        act.severity = frame_severe ? AutoTuneSeverity::Critical : AutoTuneSeverity::Warning;
        act.category = "preset";
        act.title = "Switch baseline quality preset";
        act.reason = "Dropping the baseline preset aligns shadows, reflections, and shaders with available RAM/iGPU headroom.";
        act.current_value = render::graphics_preset_name(input.current_settings.preset);
        act.recommended_value = report.recommended_preset;
        act.estimated_ms_saved = 1.5f;
        act.safe_auto_apply = true;
        report.actions.push_back(act);
        tuned.preset = rec_preset;
    }

    report.estimated_ms_saved = saved_ms;
    report.estimated_draw_calls_saved = saved_draws;
    report.estimated_frame_ms_after = report.current_frame_ms > 0.0f
        ? std::max(4.0f, report.current_frame_ms - saved_ms)
        : 0.0f;
    report.needs_tuning = !report.actions.empty();

    int score = 100;
    for (const auto& a : report.actions) {
        if (a.severity == AutoTuneSeverity::Critical) score -= 22;
        else if (a.severity == AutoTuneSeverity::Warning) score -= 12;
        else score -= 4;
    }
    report.health_score = std::clamp(score, 0, 100);
    return report;
}

void apply_auto_tune(const AutoTuneReport& report, render::GraphicsSettings& target) {
    target = report.tuned_settings;
}

bool apply_auto_tune_action(const std::string& action_id,
                            const AutoTuneInput& input,
                            render::GraphicsSettings& target) {
    const auto report = analyze_and_tune(input);
    if (action_id == "all") {
        target = report.tuned_settings;
        return !report.actions.empty();
    }
    if (action_id == "tighten_shadow_budget") {
        target.shadow_map_size = report.tuned_settings.shadow_map_size;
        target.shadow_pcf_samples = report.tuned_settings.shadow_pcf_samples;
        target.shadow_extent = report.tuned_settings.shadow_extent;
        target.soft_shadows = report.tuned_settings.soft_shadows;
        target.shadow_quality = report.tuned_settings.shadow_quality;
        return true;
    }
    if (action_id == "enable_dynamic_resolution") {
        target.dynamic_resolution = report.tuned_settings.dynamic_resolution;
        target.min_render_scale = report.tuned_settings.min_render_scale;
        target.render_scale = report.tuned_settings.render_scale;
        target.target_fps = report.tuned_settings.target_fps;
        target.upscale_sharpness = report.tuned_settings.upscale_sharpness;
        return true;
    }
    if (action_id == "trim_post_fx") {
        target.volumetric_lighting = report.tuned_settings.volumetric_lighting;
        target.water_reflections = report.tuned_settings.water_reflections;
        target.msaa_samples = report.tuned_settings.msaa_samples;
        target.fxaa_enabled = report.tuned_settings.fxaa_enabled;
        target.anti_aliasing = report.tuned_settings.anti_aliasing;
        target.max_particles = report.tuned_settings.max_particles;
        target.max_dynamic_lights = report.tuned_settings.max_dynamic_lights;
        target.bloom_mips = report.tuned_settings.bloom_mips;
        return true;
    }
    if (action_id == "lower_texture_memory") {
        target.texture_resolution = report.tuned_settings.texture_resolution;
        target.anisotropic_filtering = report.tuned_settings.anisotropic_filtering;
        target.texture_quality = report.tuned_settings.texture_quality;
        return true;
    }
    if (action_id == "lower_quality_preset") {
        target = render::GraphicsSettings::for_preset(
            render::parse_graphics_preset(report.recommended_preset));
        return true;
    }
    return false;
}

std::string AutoTuneReport::summary() const {
    if (actions.empty()) {
        return "Optimal " + std::to_string(health_score) + "/100 · no tuning changes needed";
    }
    return "Score " + std::to_string(health_score) + "/100 · " +
           std::to_string(actions.size()) + " optimization(s) · est. -" +
           fmt1(estimated_ms_saved) + " ms · -" +
           std::to_string(estimated_draw_calls_saved) + " draws · preset " +
           recommended_preset;
}

json::Value AutoTuneReport::to_json() const {
    json::Value root(json::Type::Object);
    root["low_spec_detected"] = low_spec_detected;
    root["needs_tuning"] = needs_tuning;
    root["health_score"] = health_score;
    root["target_fps"] = static_cast<double>(target_fps);
    root["target_frame_ms"] = static_cast<double>(target_frame_ms);
    root["current_frame_ms"] = static_cast<double>(current_frame_ms);
    root["estimated_frame_ms_after"] = static_cast<double>(estimated_frame_ms_after);
    root["estimated_ms_saved"] = static_cast<double>(estimated_ms_saved);
    root["estimated_draw_calls_saved"] = static_cast<int64_t>(estimated_draw_calls_saved);
    root["recommended_preset"] = recommended_preset;
    root["summary"] = summary();

    json::Value list(json::Type::Array);
    for (const auto& a : actions) {
        json::Value item(json::Type::Object);
        item["id"] = a.id;
        item["severity"] = auto_tune_severity_name(a.severity);
        item["category"] = a.category;
        item["title"] = a.title;
        item["reason"] = a.reason;
        item["current_value"] = a.current_value;
        item["recommended_value"] = a.recommended_value;
        item["estimated_ms_saved"] = static_cast<double>(a.estimated_ms_saved);
        item["estimated_draw_calls_saved"] = static_cast<int64_t>(a.estimated_draw_calls_saved);
        item["safe_auto_apply"] = a.safe_auto_apply;
        list.push_back(std::move(item));
    }
    root["actions"] = std::move(list);
    return root;
}

} // namespace profiling
} // namespace neon
