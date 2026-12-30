// =============================================================================
// NEON Engine - Low-Spec Auto-Tuner Agent
// =============================================================================
// Reads Profiler snapshots (frame ms, draw calls, instancing, RAM, render scale)
// plus active GraphicsSettings and recommends or applies targeted optimizations
// for 8 GB RAM / integrated GPU laptops (e.g., instancing repeated props,
// tightening shadow budgets, enabling dynamic resolution with RCAS sharpening,
// trimming post-FX/MSAA, lowering texture memory, and preset step-downs).
// =============================================================================
#pragma once

#include "core/types.h"
#include "profiling/profiler.h"
#include "render/graphics_settings.h"
#include "serialization/json.h"

#include <string>
#include <vector>

namespace neon {
namespace profiling {

enum class AutoTuneSeverity : u8 {
    Info = 0,
    Warning,
    Critical,
};

struct AutoTuneAction {
    std::string id;
    AutoTuneSeverity severity = AutoTuneSeverity::Warning;
    std::string category;        // instancing | shadows | resolution | post_fx | memory | preset
    std::string title;
    std::string reason;
    std::string current_value;
    std::string recommended_value;
    f32 estimated_ms_saved = 0.0f;
    u32 estimated_draw_calls_saved = 0;
    bool safe_auto_apply = true;
};

struct AutoTuneInput {
    FrameBudgetSummary profiler{};
    render::GraphicsSettings current_settings{};
    u32 total_entities = 0;
    u32 instanced_entities = 0;
    u32 repeated_uninstanced_props = 0;
    u32 unique_meshes = 0;
    f32 target_fps = 60.0f;
    u64 low_ram_threshold_bytes = 9ULL * 1024ULL * 1024ULL * 1024ULL; // 8 GB laptops (with OS variance)
    bool integrated_gpu = false;
    bool aggressive = false;
};

struct AutoTuneReport {
    bool low_spec_detected = false;
    bool needs_tuning = false;
    int health_score = 100;
    f32 target_fps = 60.0f;
    f32 target_frame_ms = 16.67f;
    f32 current_frame_ms = 0.0f;
    f32 estimated_frame_ms_after = 0.0f;
    f32 estimated_ms_saved = 0.0f;
    u32 estimated_draw_calls_saved = 0;
    std::string recommended_preset;
    render::GraphicsSettings tuned_settings{};
    std::vector<AutoTuneAction> actions;

    std::string summary() const;
    json::Value to_json() const;
};

const char* auto_tune_severity_name(AutoTuneSeverity s);

AutoTuneReport analyze_and_tune(const AutoTuneInput& input);

// Applies all safe optimizations in `report` onto `target`.
void apply_auto_tune(const AutoTuneReport& report, render::GraphicsSettings& target);

// Applies one specific optimization by `action_id` onto `target`.
// Returns true if `action_id` was recognized and changed settings.
bool apply_auto_tune_action(const std::string& action_id,
                            const AutoTuneInput& input,
                            render::GraphicsSettings& target);

} // namespace profiling
} // namespace neon
