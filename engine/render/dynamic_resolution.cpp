#include "render/dynamic_resolution.h"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace neon {
namespace render {

DynamicResolutionController::DynamicResolutionController(const DynamicResolutionConfig& config) {
    configure(config);
}

void DynamicResolutionController::configure(const DynamicResolutionConfig& config) {
    config_ = config;
    config_.target_fps = std::clamp(config_.target_fps, 15.0f, 240.0f);
    config_.min_scale = std::clamp(config_.min_scale, 0.50f, 1.0f);
    config_.max_scale = std::clamp(config_.max_scale, config_.min_scale, 1.0f);
    config_.scale_quantum = std::clamp(config_.scale_quantum, 0.01f, 0.25f);
    config_.step_down = std::clamp(config_.step_down, config_.scale_quantum, 0.25f);
    config_.step_up = std::clamp(config_.step_up, config_.scale_quantum, 0.25f);
    config_.over_budget_ratio = std::max(1.01f, config_.over_budget_ratio);
    config_.under_budget_ratio = std::clamp(config_.under_budget_ratio, 0.4f, 0.98f);
    config_.down_frames = std::max(1, config_.down_frames);
    config_.up_frames = std::max(1, config_.up_frames);
    config_.cooldown_frames = std::max(0, config_.cooldown_frames);
    config_.ema_alpha = std::clamp(config_.ema_alpha, 0.05f, 1.0f);
    config_.upscale_sharpness = std::clamp(config_.upscale_sharpness, 0.0f, 1.0f);
    current_scale_ = clamp_and_quantize(current_scale_);
}

void DynamicResolutionController::reset(f32 initial_scale) {
    current_scale_ = clamp_and_quantize(initial_scale);
    smoothed_ms_ = 0.0f;
    has_sample_ = false;
    over_streak_ = 0;
    under_streak_ = 0;
    cooldown_ = 0;
    adjustments_ = 0;
}

f32 DynamicResolutionController::target_frame_ms() const {
    return 1000.0f / std::max(15.0f, config_.target_fps);
}

f32 DynamicResolutionController::clamp_and_quantize(f32 s) const {
    const f32 clamped = std::clamp(s, config_.min_scale, config_.max_scale);
    const f32 q = config_.scale_quantum;
    const f32 snapped = std::round(clamped / q) * q;
    return std::clamp(snapped, config_.min_scale, config_.max_scale);
}

f32 DynamicResolutionController::update(f32 frame_time_ms) {
    if (!config_.enabled || !std::isfinite(frame_time_ms) || frame_time_ms <= 0.0f) {
        return current_scale_;
    }

    // Clamp extreme outlier stalls (alt-tab / shader compile) so a single hitch
    // doesn't collapse resolution unnecessarily.
    const f32 clamped_ms = std::min(frame_time_ms, target_frame_ms() * 4.0f);
    if (!has_sample_) {
        smoothed_ms_ = clamped_ms;
        has_sample_ = true;
    } else {
        smoothed_ms_ = config_.ema_alpha * clamped_ms + (1.0f - config_.ema_alpha) * smoothed_ms_;
    }

    if (cooldown_ > 0) {
        --cooldown_;
        return current_scale_;
    }

    const f32 target = target_frame_ms();
    if (smoothed_ms_ > target * config_.over_budget_ratio) {
        ++over_streak_;
        under_streak_ = 0;
        if (over_streak_ >= config_.down_frames && current_scale_ > config_.min_scale + 1e-4f) {
            const f32 next = clamp_and_quantize(current_scale_ - config_.step_down);
            if (next < current_scale_ - 1e-4f) {
                current_scale_ = next;
                ++adjustments_;
                cooldown_ = config_.cooldown_frames;
            }
            over_streak_ = 0;
        }
    } else if (smoothed_ms_ < target * config_.under_budget_ratio) {
        ++under_streak_;
        over_streak_ = 0;
        if (under_streak_ >= config_.up_frames && current_scale_ < config_.max_scale - 1e-4f) {
            const f32 next = clamp_and_quantize(current_scale_ + config_.step_up);
            if (next > current_scale_ + 1e-4f) {
                current_scale_ = next;
                ++adjustments_;
                cooldown_ = config_.cooldown_frames;
            }
            under_streak_ = 0;
        }
    } else {
        over_streak_ = 0;
        under_streak_ = 0;
    }

    return current_scale_;
}

void DynamicResolutionController::scaled_dimensions(int native_w, int native_h, int& out_w, int& out_h) const {
    out_w = std::max(64, static_cast<int>(std::lround(static_cast<f32>(std::max(1, native_w)) * current_scale_)));
    out_h = std::max(64, static_cast<int>(std::lround(static_cast<f32>(std::max(1, native_h)) * current_scale_)));
}

std::string DynamicResolutionController::status_label(int native_w, int native_h) const {
    int rw = 0, rh = 0;
    scaled_dimensions(native_w, native_h, rw, rh);
    std::ostringstream oss;
    oss << static_cast<int>(std::lround(current_scale_ * 100.0f)) << "% " << rw << "x" << rh;
    return oss.str();
}

} // namespace render
} // namespace neon
