#include "ecs/animation.h"
#include <algorithm>
#include <cmath>

namespace neon::ecs {

void AnimationSystem::update(World& world, f32 dt) {
    if (!std::isfinite(dt) || dt <= 0) return;
    world.view<Animator, AnimationEvents>([dt](Entity, Animator& clip, AnimationEvents& queue) {
        if (!clip.playing || !std::isfinite(clip.duration) || clip.duration <= 0 ||
            !std::isfinite(clip.elapsed) || clip.elapsed < 0 || clip.elapsed >= clip.duration) return;
        // Bound catch-up after a stall to avoid unbounded event allocation.
        const double end = std::min<double>(clip.elapsed + static_cast<double>(dt),
                                            static_cast<double>(clip.duration) * (clip.looping ? 32.0 : 1.0));
        for (double base = 0; base < end; base += clip.duration) {
            for (const auto& marker : clip.markers) {
                if (marker.time < 0 || marker.time >= clip.duration) continue;
                const double time = base + marker.time;
                if (time >= clip.elapsed && time < end) queue.pending.push_back(marker.event);
            }
        }
        if (!clip.looping && end >= clip.duration) {
            clip.playing = false;
            clip.elapsed = clip.duration;
        } else {
            clip.elapsed = std::fmod(end, clip.duration);
            if (clip.elapsed >= clip.duration) clip.elapsed = 0;
        }
    });
}

} // namespace neon::ecs
