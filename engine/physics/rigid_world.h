// =============================================================================
// NEON Engine - rigid boxes with rotation
// =============================================================================
// Oriented boxes with angular dynamics, SAT collision detection with clipped
// contact manifolds, and a warm-started sequential-impulse solver. Separate
// from the sphere-only PhysicsWorld; the two do not collide with each other.
#pragma once

#include "core/math/quat.h"
#include "core/math/vec.h"
#include "core/types.h"

#include <map>
#include <utility>
#include <vector>

namespace neon {
namespace physics {

struct RigidBox {
    math::Vec3 position{0.0f, 0.0f, 0.0f};
    math::Quat orientation;
    math::Vec3 velocity{0.0f, 0.0f, 0.0f};
    math::Vec3 angular_velocity{0.0f, 0.0f, 0.0f}; // world space, rad/s
    math::Vec3 half_extents{0.5f, 0.5f, 0.5f};
    f32 mass = 1.0f; // zero makes the box static
    f32 friction = 0.6f;
    f32 restitution = 0.0f;

    f32 inverse_mass() const { return mass > 0.0f ? 1.0f / mass : 0.0f; }
};

class RigidWorld {
public:
    explicit RigidWorld(u32 iterations = 20) : iterations_(iterations ? iterations : 1) {}

    // Returns the box's index. Throws std::invalid_argument on bad input.
    u32 add_box(const RigidBox& box);
    RigidBox& box(u32 index) { return boxes_.at(index); }
    const RigidBox& box(u32 index) const { return boxes_.at(index); }
    usize box_count() const { return boxes_.size(); }
    usize contact_count() const { return contact_count_; }
    void set_gravity(const math::Vec3& gravity) { gravity_ = gravity; }

    // Advances one fixed step; 1/60 s or smaller is recommended.
    void step(f32 dt);

private:
    struct Contact {
        math::Vec3 point;
        math::Vec3 local_a; // used to match points between steps
        f32 penetration = 0.0f;
        f32 normal_impulse = 0.0f;
        math::Vec3 friction_impulse;
        f32 push_impulse = 0.0f;
        f32 target_speed = 0.0f;
    };
    struct Manifold {
        u32 a = 0, b = 0;
        math::Vec3 normal; // from A toward B
        std::vector<Contact> contacts;
    };
    using Manifolds = std::map<std::pair<u32, u32>, Manifold>;

    bool collide(const RigidBox& a, const RigidBox& b, Manifold& out) const;
    void detect();
    void solve(f32 dt);

    std::vector<RigidBox> boxes_;
    Manifolds manifolds_;
    math::Vec3 gravity_{0.0f, -9.81f, 0.0f};
    u32 iterations_;
    usize contact_count_ = 0;
};

} // namespace physics
} // namespace neon
