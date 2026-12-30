// =============================================================================
// NEON Engine - rotating rigid boxes and spheres
// =============================================================================
// Oriented boxes and spheres with angular dynamics, contact generation, a
// warm-started sequential-impulse solver and sleeping of resting groups.
// Separate from the older sphere-only PhysicsWorld; the two do not interact.
#pragma once

#include "core/math/quat.h"
#include "core/math/vec.h"
#include "core/types.h"

#include <array>
#include <utility>
#include <vector>

namespace neon {
namespace physics {

enum class Shape { Box, Sphere };

struct RigidBody {
    Shape shape = Shape::Box;
    math::Vec3 position{0.0f, 0.0f, 0.0f};
    math::Quat orientation;
    math::Vec3 velocity{0.0f, 0.0f, 0.0f};
    math::Vec3 angular_velocity{0.0f, 0.0f, 0.0f}; // world space, rad/s
    math::Vec3 half_extents{0.5f, 0.5f, 0.5f}; // boxes
    f32 radius = 0.5f;                          // spheres
    f32 mass = 1.0f; // zero makes the box static
    f32 friction = 0.6f;
    f32 restitution = 0.0f;
    f32 angular_damping = 0.0f; // per second; a little stops balls rolling forever

    f32 inverse_mass() const { return mass > 0.0f ? 1.0f / mass : 0.0f; }
};

using RigidBox = RigidBody;

class RigidWorld {
public:
    explicit RigidWorld(u32 iterations = 20) : iterations_(iterations ? iterations : 1) {}

    // Returns the body's index. Throws std::invalid_argument on bad input.
    u32 add_body(const RigidBody& body);
    u32 add_box(const RigidBody& box) { return add_body(box); }
    RigidBody& body(u32 index) { return bodies_.at(index); }
    const RigidBody& body(u32 index) const { return bodies_.at(index); }
    RigidBody& box(u32 index) { return body(index); }
    const RigidBody& box(u32 index) const { return body(index); }
    usize body_count() const { return bodies_.size(); }
    usize box_count() const { return bodies_.size(); }

    // Resting groups sleep after half a second. Moving a body, giving it a
    // velocity or hitting it wakes it again; wake() does so explicitly.
    bool sleeping(u32 index) const { return state_.at(index).sleeping; }
    void wake(u32 index);
    void set_sleeping_enabled(bool enabled);
    usize contact_count() const { return contact_count_; }
    void set_gravity(const math::Vec3& gravity);

    // Advances one fixed step; 1/60 s or smaller is recommended.
    void step(f32 dt);

private:
    static constexpr usize kMaxContacts = 4;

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
        std::array<Contact, kMaxContacts> contacts{};
        u8 contact_count = 0;
        u64 key() const { return (static_cast<u64>(a) << 32) | static_cast<u64>(b); }
    };
    struct Span {
        u32 index = 0;
        math::Vec3 lo;
        math::Vec3 hi;
    };
    struct InvInertia {
        f32 xx = 0.0f, xy = 0.0f, xz = 0.0f;
        f32 yy = 0.0f, yz = 0.0f, zz = 0.0f;
        math::Vec3 mul(const math::Vec3& v) const {
            return {xx * v.x + xy * v.y + xz * v.z,
                    xy * v.x + yy * v.y + yz * v.z,
                    xz * v.x + yz * v.y + zz * v.z};
        }
    };
    struct SolverContact {
        math::Vec3 ra;
        math::Vec3 rb;
        f32 kn = 0.0f;
        f32 kt1 = 0.0f;
        f32 kt2 = 0.0f;
        f32 bias = 0.0f;
        Contact* contact = nullptr;
    };
    struct SolverManifold {
        u32 a = 0, b = 0;
        math::Vec3 normal;
        math::Vec3 t1;
        math::Vec3 t2;
        f32 mu = 0.0f;
        u32 first = 0;
        u32 count = 0;
    };
    using Manifolds = std::vector<Manifold>;
    struct State {
        bool sleeping = false;
        f32 still_for = 0.0f; // seconds spent below the sleep speed
        math::Vec3 position;  // pose after the last step, to notice edits
        math::Quat orientation;
    };

    bool collide(const RigidBody& a, const RigidBody& b, Manifold& out) const;
    void wake_disturbed();
    void detect();
    void compute_islands();
    void wake_islands();
    void sleep_islands(f32 dt);
    bool inactive(u32 index) const {
        return bodies_[index].mass <= 0.0f || state_[index].sleeping;
    }
    void solve(f32 dt);

    std::vector<RigidBody> bodies_;
    std::vector<State> state_;
    bool sleeping_enabled_ = true;
    Manifolds manifolds_;
    Manifolds next_manifolds_;
    std::vector<Span> spans_;
    std::vector<math::Vec3> push_;
    std::vector<math::Vec3> turn_;
    std::vector<InvInertia> inv_inertia_;
    std::vector<SolverManifold> solver_manifolds_;
    std::vector<SolverContact> solver_contacts_;
    std::vector<u32> island_parent_;
    std::vector<u8> island_restless_;
    std::vector<u8> island_touching_;
    math::Vec3 gravity_{0.0f, -9.81f, 0.0f};
    u32 iterations_;
    usize contact_count_ = 0;
};

} // namespace physics
} // namespace neon
