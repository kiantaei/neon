#pragma once

#include "core/math/transform.h"
#include "ecs/animation.h"

#include <map>
#include <span>
#include <string>
#include <string_view>

namespace neon::particles {

struct ParticleDraw {
    math::Vec3 pos{};
    f32 size = 1;
    math::Vec3 color{1, 1, 1};
    f32 alpha = 1;
    f32 rotation = 0;
    bool additive = false;
    bool ring = false;
};

struct Particle {
    math::Vec3 pos{}, vel{}, color{1, 1, 1};
    f32 size = 1, growth = 0, life = 1, max_life = 1;
    f32 alpha = 1, drag = 0, gravity = 0, rot = 0, rot_vel = 0;
    bool additive = false, ring = false;

    ParticleDraw draw() const;
};

struct Burst {
    Particle initial;
    u32 count = 12;
    // Independent velocity variation along each world axis.
    math::Vec3 spread{1, 1, 1};
};

using ecs::AnimationEvent;
using ecs::AnimationEvents;

class ParticleSystem final : public ecs::System {
public:
    explicit ParticleSystem(usize capacity = 4096, u32 seed = 1,
                            std::string channel = "particle");
    bool define(std::string name, const Burst& burst);
    bool emit(std::string_view name, math::Vec3 anchor, math::Vec3 offset = {});
    bool spawn(Particle particle);
    bool dispatch(const AnimationEvent& event, const math::Transform& transform);
    void update(ecs::World& world, f32 dt) override;
    const char* name() const override { return "particles"; }
    void advance(f32 dt);
    void set_capacity(usize capacity);
    usize size() const { return particles_.size(); }
    std::span<const Particle> particles() const { return particles_; }

private:
    std::map<std::string, Burst, std::less<>> bursts_;
    std::vector<Particle> particles_;
    usize capacity_;
    u32 seed_;
    std::string channel_;
};

} // namespace neon::particles
