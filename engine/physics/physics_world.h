// =============================================================================
// NEON Engine - CPU rigid-sphere physics foundation
// =============================================================================
#pragma once

#include "core/math/vec.h"
#include "core/types.h"

#include <string>
#include <vector>

namespace neon {
namespace physics {

constexpr u32 INVALID_BODY_INDEX = 0xFFFFFFFFu;

struct BodyHandle {
    u32 index = INVALID_BODY_INDEX;
    u32 generation = 0;

    bool valid() const { return index != INVALID_BODY_INDEX && generation != 0; }
    bool operator==(const BodyHandle& other) const {
        return index == other.index && generation == other.generation;
    }
    bool operator!=(const BodyHandle& other) const { return !(*this == other); }
};

// Linear rigid-sphere state. Angular dynamics and non-spherical shapes are
// intentionally separate roadmap items; this type implements real translation,
// mass, forces, restitution, and friction.
struct SphereBody {
    math::Vec3 position{0.0f, 0.0f, 0.0f};
    math::Vec3 velocity{0.0f, 0.0f, 0.0f};
    math::Vec3 force{0.0f, 0.0f, 0.0f};
    f32 mass = 1.0f;
    f32 radius = 0.5f;
    f32 restitution = 0.2f;
    f32 friction = 0.5f;
    bool is_static = false;
    bool enabled = true;

    f32 inverse_mass() const {
        return is_static || mass <= 0.0f ? 0.0f : 1.0f / mass;
    }
};

// Plane equation: dot(normal, point) + offset = 0. The normal points toward
// the allowed side of the plane (for a ground plane, +Y).
struct Plane {
    math::Vec3 normal{0.0f, 1.0f, 0.0f};
    f32 offset = 0.0f;
    bool enabled = true;
};

struct DistanceConstraint {
    BodyHandle a;
    BodyHandle b;
    f32 rest_length = 1.0f;
    f32 stiffness = 1.0f;
};

struct RayHit {
    BodyHandle body;
    f32 distance = 0.0f;
    math::Vec3 point{0.0f, 0.0f, 0.0f};
    math::Vec3 normal{0.0f, 1.0f, 0.0f};
};

struct PhysicsTelemetry {
    double frame_time_ms = 0.0;
    usize active_bodies = 0;
    usize contact_pairs = 0;
    usize broadphase_tests = 0;
    usize narrowphase_tests = 0;
    usize solver_iterations = 0;
    usize ccd_checks = 0;
    usize ccd_hits = 0;
    usize raycast_count = 0;
    usize memory_bytes = 0;
    f32 max_penetration = 0.0f;

    std::string to_json() const;
};

// A deterministic fixed-step world for spheres and planes. The broadphase is a
// sweep-and-prune pass on X AABBs. Contacts use sequential impulses with
// Coulomb friction and positional correction. Plane CCD handles swept plane
// crossings; sphere-sphere CCD and angular dynamics remain roadmap items.
class PhysicsWorld {
public:
    explicit PhysicsWorld(usize solver_iterations = 8);

    BodyHandle add_body(const SphereBody& body);
    bool remove_body(BodyHandle handle);
    bool is_alive(BodyHandle handle) const;
    SphereBody* get_body(BodyHandle handle);
    const SphereBody* get_body(BodyHandle handle) const;
    usize body_count() const { return alive_bodies_; }

    usize add_plane(const Plane& plane);
    void clear_planes() { planes_.clear(); }
    usize plane_count() const { return planes_.size(); }

    void add_distance_constraint(BodyHandle a, BodyHandle b, f32 rest_length,
                                 f32 stiffness = 1.0f);
    void clear_constraints() { constraints_.clear(); }

    void set_gravity(const math::Vec3& gravity) { gravity_ = gravity; }
    const math::Vec3& gravity() const { return gravity_; }

    void step(f32 dt);
    std::vector<RayHit> raycast(const math::Vec3& origin, const math::Vec3& direction,
                                f32 max_distance = F32_INF);

    const PhysicsTelemetry& telemetry() const { return telemetry_; }

private:
    struct BodySlot {
        SphereBody body;
        u32 generation = 1;
        bool alive = false;
    };
    struct Contact {
        BodyHandle a;
        BodyHandle b; // invalid for a plane contact
        u32 plane_index = INVALID_BODY_INDEX;
        math::Vec3 normal{0.0f, 1.0f, 0.0f}; // from A toward B/plane
        f32 penetration = 0.0f;
        f32 restitution = 0.0f;
        f32 friction = 0.0f;
    };
    struct Aabb {
        u32 index;
        f32 min_x, max_x;
        f32 min_y, max_y;
        f32 min_z, max_z;
    };

    bool valid_handle(BodyHandle handle) const;
    void integrate_and_collide(f32 dt);
    void build_contacts();
    void solve_contacts(usize iterations);
    void correct_contact_positions();
    void apply_plane_ccd(BodySlot& slot, const math::Vec3& old_position, f32 dt);
    f32 max_penetration() const;

    std::vector<BodySlot> slots_;
    std::vector<u32> free_indices_;
    usize alive_bodies_ = 0;
    std::vector<Plane> planes_;
    std::vector<DistanceConstraint> constraints_;
    math::Vec3 gravity_{0.0f, -9.81f, 0.0f};
    usize solver_iterations_;
    std::vector<Contact> contacts_;
    std::vector<Aabb> broadphase_boxes_;
    PhysicsTelemetry telemetry_;
};

} // namespace physics
} // namespace neon
