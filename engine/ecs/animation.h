#pragma once

#include "core/math/vec.h"
#include "ecs/world.h"
#include <string>

namespace neon::ecs {

struct AnimationEvent {
    std::string channel;
    std::string value;
    math::Vec3 offset{};
};

struct AnimationEvents {
    std::vector<AnimationEvent> pending;
};

struct AnimationMarker {
    f32 time = 0;
    AnimationEvent event;
};

struct Animator {
    std::vector<AnimationMarker> markers; // Ascending time, in [0, duration).
    f32 duration = 1;
    double elapsed = 0;
    bool looping = true;
    bool playing = true;
};

// Register before the particle and audio systems. Attach AnimationEvents to
// each animated entity. A marker at zero fires when playback starts.
class AnimationSystem final : public System {
public:
    const char* name() const override { return "animation"; }
    void update(World& world, f32 dt) override;
};

} // namespace neon::ecs
