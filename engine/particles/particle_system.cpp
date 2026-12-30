#include "particles/particle_system.h"
#include "core/math/math_utils.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace neon::particles {
namespace {
bool finite(math::Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool valid(const Particle& p) {
    return finite(p.pos) && finite(p.vel) && finite(p.color) &&
           std::isfinite(p.life) && p.life > 0 && std::isfinite(p.size) && p.size > 0 &&
           std::isfinite(p.alpha) && std::isfinite(p.growth) && std::isfinite(p.gravity) &&
           std::isfinite(p.drag) && p.drag >= 0 && std::isfinite(p.rot) && std::isfinite(p.rot_vel);
}
} // namespace

ParticleDraw Particle::draw() const {
    const f32 fade = max_life > 0 ? std::clamp(life / max_life, 0.0f, 1.0f) : 0;
    return {pos, size, color, alpha * fade, rot, additive, ring};
}

ParticleSystem::ParticleSystem(usize capacity, u32 seed, std::string channel)
    : capacity_(capacity), seed_(seed ? seed : 1), channel_(std::move(channel)) {}

void ParticleSystem::set_capacity(usize capacity) {
    capacity_ = capacity;
    if (particles_.size() > capacity)
        particles_.erase(particles_.begin(), particles_.end() - capacity);
    if (particles_.capacity() > 64 && capacity * 2 < particles_.capacity())
        particles_.shrink_to_fit();
}

bool ParticleSystem::define(std::string name, const Burst& burst) {
    if (name.empty() || !burst.count || !valid(burst.initial) || !finite(burst.spread) ||
        burst.spread.x < 0 || burst.spread.y < 0 || burst.spread.z < 0) return false;
    bursts_.insert_or_assign(std::move(name), burst);
    return true;
}

bool ParticleSystem::spawn(Particle particle) {
    if (particles_.size() >= capacity_ || !valid(particle)) return false;
    particle.max_life = particle.life;
    particle.alpha = std::clamp(particle.alpha, 0.0f, 1.0f);
    particles_.push_back(particle);
    return true;
}

bool ParticleSystem::emit(std::string_view name, math::Vec3 anchor, math::Vec3 offset) {
    const auto found = bursts_.find(name);
    if (found == bursts_.end() || !finite(anchor + offset)) return false;
    const Burst& burst = found->second;
    const usize count = std::min<usize>(burst.count, capacity_ - particles_.size());
    const usize before = particles_.size();
    if (particles_.capacity() < before + count) particles_.reserve(before + count);
    const math::Vec3 spawn_pos = burst.initial.pos + anchor + offset;
    const f32 clamped_alpha = std::clamp(burst.initial.alpha, 0.0f, 1.0f);
    const bool base_valid = finite(spawn_pos) && finite(burst.initial.color) &&
                            std::isfinite(burst.initial.life) && burst.initial.life > 0 &&
                            std::isfinite(burst.initial.size) && burst.initial.size > 0 &&
                            std::isfinite(burst.initial.alpha) && std::isfinite(burst.initial.growth) &&
                            std::isfinite(burst.initial.gravity) && std::isfinite(burst.initial.drag) &&
                            burst.initial.drag >= 0 && std::isfinite(burst.initial.rot) &&
                            std::isfinite(burst.initial.rot_vel);
    if (!base_valid) return false;
    for (usize i = 0; i < count; ++i) {
        Particle p = burst.initial;
        p.pos = spawn_pos;
        for (int axis = 0; axis < 3; ++axis)
            p.vel[axis] += math::rand_range(seed_, -burst.spread[axis], burst.spread[axis]);
        if (!finite(p.vel)) continue;
        p.max_life = p.life;
        p.alpha = clamped_alpha;
        particles_.push_back(p);
    }
    return particles_.size() != before;
}

bool ParticleSystem::dispatch(const AnimationEvent& event, const math::Transform& transform) {
    return event.channel == channel_ && emit(event.value, transform.transform_point(event.offset));
}

void ParticleSystem::update(ecs::World& world, f32 dt) {
    advance(dt);
    world.view<AnimationEvents, math::Transform>([this](ecs::Entity, AnimationEvents& events,
                                                        const math::Transform& transform) {
        std::erase_if(events.pending, [&](const AnimationEvent& event) {
            if (event.channel != channel_) return false;
            dispatch(event, transform);
            return true;
        });
    });
}

void ParticleSystem::advance(f32 dt) {
    if (!std::isfinite(dt) || dt <= 0) return;
    const usize count = particles_.size();
    usize write = 0;
    for (usize read = 0; read < count; ++read) {
        Particle& p = particles_[read];
        p.life -= dt;
        if (p.life <= 0) continue;
        p.vel *= std::max(0.0f, 1.0f - p.drag * dt);
        p.vel.y -= p.gravity * dt;
        p.pos += p.vel * dt;
        p.size = std::max(0.02f, p.size + p.growth * dt);
        p.rot += p.rot_vel * dt;
        if (!finite(p.pos) || !finite(p.vel) || !std::isfinite(p.size) || !std::isfinite(p.rot))
            continue;
        if (write != read) particles_[write] = p;
        ++write;
    }
    particles_.resize(write);
}

} // namespace neon::particles
