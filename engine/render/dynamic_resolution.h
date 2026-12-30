// =============================================================================
// NEON Engine - automatic dynamic resolution scaling controller
// =============================================================================
// Smoothly adjusts internal `render_scale` to sustain a target frame rate
// (e.g., 60 FPS / 16.67 ms on integrated GPUs such as Radeon 610M) while
// keeping HUD rendering crisp at full native resolution. Uses hysteresis,
// exponential smoothing, and quantized scale steps to prevent FBO thrashing
// and visible resolution pumping.
// =============================================================================
#pragma once

#include "core/types.h"

#include <string>

namespace neon {
namespace render {

struct DynamicResolutionConfig {
    bool enabled = true;
    f32 target_fps = 60.0f;
    f32 min_scale = 0.55f;
    f32 max_scale = 1.0f;
    f32 step_down = 0.05f;      // snapped quantum when scaling down
    f32 step_up = 0.05f;        // snapped quantum when scaling up
    f32 scale_quantum = 0.05f;  // prevents per-frame FBO reallocation
    f32 over_budget_ratio = 1.06f;  // scale down above target_ms * 1.06
    f32 under_budget_ratio = 0.84f; // scale up below target_ms * 0.84
    int down_frames = 8;        // consecutive heavy frames before stepping down
    int up_frames = 28;         // consecutive light frames before stepping up
    int cooldown_frames = 18;   // wait between adjustments
    f32 ema_alpha = 0.25f;      // frame time smoothing factor
    f32 upscale_sharpness = 0.35f; // RCAS-style sharpening when scale < 1
};

class DynamicResolutionController {
public:
    DynamicResolutionController() = default;
    explicit DynamicResolutionController(const DynamicResolutionConfig& config);

    void configure(const DynamicResolutionConfig& config);
    const DynamicResolutionConfig& config() const { return config_; }

    void reset(f32 initial_scale = 1.0f);

    // Feed the latest frame duration in milliseconds and return the recommended
    // internal `render_scale` clamped to [min_scale, max_scale].
    f32 update(f32 frame_time_ms);

    f32 current_scale() const { return current_scale_; }
    f32 smoothed_frame_ms() const { return smoothed_ms_; }
    f32 target_frame_ms() const;
    bool is_throttled() const { return current_scale_ + 1e-4f < config_.max_scale; }
    int adjustments() const { return adjustments_; }

    // Effective internal render resolution for a native backbuffer size.
    void scaled_dimensions(int native_w, int native_h, int& out_w, int& out_h) const;

    // Compact label for profiler HUD (e.g. "75% 960x540").
    std::string status_label(int native_w, int native_h) const;

private:
    f32 clamp_and_quantize(f32 s) const;

    DynamicResolutionConfig config_{};
    f32 current_scale_ = 1.0f;
    f32 smoothed_ms_ = 0.0f;
    bool has_sample_ = false;
    int over_streak_ = 0;
    int under_streak_ = 0;
    int cooldown_ = 0;
    int adjustments_ = 0;
};

} // namespace render
} // namespace neon
