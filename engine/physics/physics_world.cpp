#include "physics/physics_world.h"

#include "core/platform/time.h"
#include "serialization/json.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace neon {
namespace physics {
namespace {

bool finite_vector(const math::Vec3& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

json::Value size_value(usize value) {
    return json::Value(static_cast<double>(value));
}

} // namespace

std::string PhysicsTelemetry::to_json() const {
    json::Value root(json::Type::Object);
    root["frame_time_ms"] = json::Value(frame_time_ms);
    root["active_bodies"] = size_value(active_bodies);
    root["contact_pairs"] = size_value(contact_pairs);
    root["broadphase_tests"] = size_value(broadphase_tests);
    root["narrowphase_tests"] = size_value(narrowphase_tests);
    root["solver_iterations"] = size_value(solver_iterations);
    root["ccd_checks"] = size_value(ccd_checks);
    root["ccd_hits"] = size_value(ccd_hits);
    root["raycast_count"] = size_value(raycast_count);
    root["memory_bytes"] = size_value(memory_bytes);
    root["max_penetration"] = json::Value(max_penetration);
    return json::stringify(root, 2);
}

PhysicsWorld::PhysicsWorld(usize solver_iterations)
    : solver_iterations_(solver_iterations == 0 ? 1 : solver_iterations) {}

BodyHandle PhysicsWorld::add_body(const SphereBody& body) {
    if (!finite_vector(body.position) || !finite_vector(body.velocity) ||
        !finite_vector(body.force) || !std::isfinite(body.radius) ||
        !std::isfinite(body.mass) || !std::isfinite(body.restitution) ||
        !std::isfinite(body.friction) || body.radius <= 0.0f || body.mass < 0.0f ||
        body.restitution < 0.0f || body.friction < 0.0f)
        throw std::invalid_argument("invalid sphere body parameters");

    u32 index = 0;
    u32 generation = 1;
    if (!free_indices_.empty()) {
        index = free_indices_.back();
        free_indices_.pop_back();
        generation = slots_[index].generation + 1;
        if (generation == 0) generation = 1;
        slots_[index].generation = generation;
        slots_[index].body = body;
        slots_[index].alive = true;
    } else {
        index = static_cast<u32>(slots_.size());
        BodySlot slot;
        slot.body = body;
        slot.generation = 1;
        slot.alive = true;
        slots_.push_back(std::move(slot));
    }
    ++alive_bodies_;
    return BodyHandle{index, generation};
}

bool PhysicsWorld::remove_body(BodyHandle handle) {
    if (!valid_handle(handle)) return false;
    slots_[handle.index].alive = false;
    --alive_bodies_;
    free_indices_.push_back(handle.index);
    constraints_.erase(
        std::remove_if(constraints_.begin(), constraints_.end(), [&](const auto& constraint) {
            return constraint.a == handle || constraint.b == handle;
        }),
        constraints_.end());
    return true;
}

bool PhysicsWorld::valid_handle(BodyHandle handle) const {
    return handle.valid() && handle.index < slots_.size() && slots_[handle.index].alive &&
           slots_[handle.index].generation == handle.generation;
}

bool PhysicsWorld::is_alive(BodyHandle handle) const {
    return valid_handle(handle);
}

SphereBody* PhysicsWorld::get_body(BodyHandle handle) {
    return valid_handle(handle) ? &slots_[handle.index].body : nullptr;
}

const SphereBody* PhysicsWorld::get_body(BodyHandle handle) const {
    return valid_handle(handle) ? &slots_[handle.index].body : nullptr;
}

usize PhysicsWorld::add_plane(const Plane& plane) {
    if (!finite_vector(plane.normal) || plane.normal.length_sq() <= 1e-12f ||
        !std::isfinite(plane.offset))
        throw std::invalid_argument("plane normal must be finite and nonzero");
    Plane normalized = plane;
    const f32 length = plane.normal.length();
    normalized.normal = plane.normal / length;
    normalized.offset = plane.offset / length;
    planes_.push_back(normalized);
    return planes_.size() - 1;
}

void PhysicsWorld::add_distance_constraint(BodyHandle a, BodyHandle b, f32 rest_length,
                                           f32 stiffness) {
    if (!valid_handle(a) || !valid_handle(b) || a == b || rest_length < 0.0f ||
        !std::isfinite(rest_length) || stiffness < 0.0f || stiffness > 1.0f ||
        !std::isfinite(stiffness))
        throw std::invalid_argument("invalid distance constraint");
    constraints_.push_back(DistanceConstraint{a, b, rest_length, stiffness});
}

void PhysicsWorld::step(f32 dt) {
    if (!std::isfinite(dt) || dt <= 0.0f)
        throw std::invalid_argument("physics step must be finite and positive");

    const i64 start = time::monotonic_ns();
    telemetry_ = PhysicsTelemetry{};
    telemetry_.memory_bytes = slots_.capacity() * sizeof(BodySlot) +
                              planes_.capacity() * sizeof(Plane) +
                              constraints_.capacity() * sizeof(DistanceConstraint) +
                              contacts_.capacity() * sizeof(Contact);
    for (const auto& slot : slots_) {
        if (slot.alive && slot.body.enabled && !slot.body.is_static) ++telemetry_.active_bodies;
    }

    integrate_and_collide(dt);
    telemetry_.frame_time_ms = static_cast<double>(time::monotonic_ns() - start) / 1e6;
}

void PhysicsWorld::integrate_and_collide(f32 dt) {
    for (auto& slot : slots_) {
        if (!slot.alive) continue;
        SphereBody& body = slot.body;
        if (body.enabled && !body.is_static) {
            const f32 inverse_mass = body.inverse_mass();
            body.velocity = body.velocity + (gravity_ + body.force * inverse_mass) * dt;
        }
        body.force = math::Vec3(0.0f, 0.0f, 0.0f);
    }

    for (auto& slot : slots_) {
        if (!slot.alive || !slot.body.enabled || slot.body.is_static) continue;
        const math::Vec3 old_position = slot.body.position;
        slot.body.position = old_position + slot.body.velocity * dt;
        apply_plane_ccd(slot, old_position, dt);
    }

    build_contacts();
    solve_contacts(solver_iterations_);
    telemetry_.max_penetration = max_penetration();
}

void PhysicsWorld::apply_plane_ccd(BodySlot& slot, const math::Vec3& old_position, f32 dt) {
    SphereBody& body = slot.body;
    const math::Vec3 velocity = body.velocity;
    const math::Vec3 predicted = old_position + velocity * dt;
    const f32 radius = body.radius;

    for (const auto& plane : planes_) {
        if (!plane.enabled) continue;
        ++telemetry_.ccd_checks;
        const f32 normal_speed = math::dot(plane.normal, velocity);
        const f32 old_distance = math::dot(plane.normal, old_position) + plane.offset;
        const f32 new_distance = math::dot(plane.normal, predicted) + plane.offset;
        if (normal_speed >= 0.0f || old_distance < radius || new_distance >= radius) continue;

        f32 time_of_impact = (old_distance - radius) / (-normal_speed);
        time_of_impact = std::clamp(time_of_impact, 0.0f, dt);
        body.position = old_position + velocity * time_of_impact;
        // Advance tangentially while preserving impact velocity for the solver.
        const math::Vec3 tangent_velocity = velocity - plane.normal * normal_speed;
        body.position = body.position + tangent_velocity * (dt - time_of_impact);
        ++telemetry_.ccd_hits;
        return;
    }
    body.position = predicted;
}

void PhysicsWorld::build_contacts() {
    contacts_.clear();
    struct Aabb {
        u32 index;
        f32 min_x;
        f32 max_x;
        f32 min_y;
        f32 max_y;
        f32 min_z;
        f32 max_z;
    };
    std::vector<Aabb> boxes;
    boxes.reserve(slots_.size());
    for (u32 i = 0; i < slots_.size(); ++i) {
        const auto& slot = slots_[i];
        if (!slot.alive || !slot.body.enabled) continue;
        const auto& body = slot.body;
        boxes.push_back(Aabb{i, body.position.x - body.radius, body.position.x + body.radius,
                             body.position.y - body.radius, body.position.y + body.radius,
                             body.position.z - body.radius, body.position.z + body.radius});
    }
    std::sort(boxes.begin(), boxes.end(), [](const Aabb& a, const Aabb& b) {
        return a.min_x < b.min_x;
    });

    for (usize i = 0; i < boxes.size(); ++i) {
        for (usize j = i + 1; j < boxes.size() && boxes[j].min_x <= boxes[i].max_x; ++j) {
            ++telemetry_.broadphase_tests;
            const Aabb& a = boxes[i];
            const Aabb& b = boxes[j];
            if (a.max_x < b.min_x || a.min_x > b.max_x || a.max_y < b.min_y ||
                a.min_y > b.max_y || a.max_z < b.min_z || a.min_z > b.max_z)
                continue;
            SphereBody& body_a = slots_[a.index].body;
            SphereBody& body_b = slots_[b.index].body;
            if (body_a.is_static && body_b.is_static) continue;
            ++telemetry_.narrowphase_tests;

            const math::Vec3 delta = body_b.position - body_a.position;
            const f32 radius_sum = body_a.radius + body_b.radius;
            const f32 distance_sq = delta.length_sq();
            if (distance_sq > radius_sum * radius_sum) continue;
            const f32 distance = std::sqrt(std::max(distance_sq, 0.0f));
            const math::Vec3 normal = distance > 1e-6f ? delta / distance
                                                       : math::Vec3(1.0f, 0.0f, 0.0f);
            Contact contact;
            contact.a = BodyHandle{a.index, slots_[a.index].generation};
            contact.b = BodyHandle{b.index, slots_[b.index].generation};
            contact.normal = normal;
            contact.penetration = radius_sum - distance;
            contact.restitution = std::min(body_a.restitution, body_b.restitution);
            contact.friction = std::sqrt(std::max(0.0f, body_a.friction) *
                                         std::max(0.0f, body_b.friction));
            contacts_.push_back(contact);
        }
    }

    for (u32 i = 0; i < slots_.size(); ++i) {
        auto& slot = slots_[i];
        if (!slot.alive || !slot.body.enabled || slot.body.is_static) continue;
        for (u32 plane_index = 0; plane_index < planes_.size(); ++plane_index) {
            const auto& plane = planes_[plane_index];
            if (!plane.enabled) continue;
            ++telemetry_.narrowphase_tests;
            const f32 signed_distance = math::dot(plane.normal, slot.body.position) + plane.offset;
            if (signed_distance > slot.body.radius + 1e-4f) continue;
            Contact contact;
            contact.a = BodyHandle{i, slot.generation};
            contact.plane_index = plane_index;
            contact.normal = plane.normal * -1.0f;
            contact.penetration = std::max(0.0f, slot.body.radius - signed_distance);
            contact.restitution = slot.body.restitution;
            contact.friction = slot.body.friction;
            contacts_.push_back(contact);
        }
    }
    telemetry_.contact_pairs = contacts_.size();
}

void PhysicsWorld::solve_contacts(usize iterations) {
    for (usize iteration = 0; iteration < iterations; ++iteration) {
        ++telemetry_.solver_iterations;
        for (auto& contact : contacts_) {
            SphereBody* a = get_body(contact.a);
            SphereBody* b = contact.b.valid() ? get_body(contact.b) : nullptr;
            if (!a || (contact.b.valid() && !b)) continue;
            const f32 inverse_a = a->inverse_mass();
            const f32 inverse_b = b ? b->inverse_mass() : 0.0f;
            const f32 inverse_sum = inverse_a + inverse_b;
            if (inverse_sum <= 0.0f) continue;

            math::Vec3 relative = b ? b->velocity - a->velocity : a->velocity * -1.0f;
            const f32 normal_speed = math::dot(relative, contact.normal);
            if (normal_speed >= 0.0f) continue;
            const f32 normal_impulse = -(1.0f + contact.restitution) * normal_speed / inverse_sum;
            const math::Vec3 impulse = contact.normal * normal_impulse;
            a->velocity = a->velocity - impulse * inverse_a;
            if (b) b->velocity = b->velocity + impulse * inverse_b;

            relative = b ? b->velocity - a->velocity : a->velocity * -1.0f;
            math::Vec3 tangent = relative - contact.normal * math::dot(relative, contact.normal);
            const f32 tangent_length = tangent.length();
            if (tangent_length <= 1e-6f) continue;
            tangent = tangent / tangent_length;
            f32 tangent_impulse = -math::dot(relative, tangent) / inverse_sum;
            const f32 friction_limit = contact.friction * normal_impulse;
            tangent_impulse = std::clamp(tangent_impulse, -friction_limit, friction_limit);
            const math::Vec3 friction = tangent * tangent_impulse;
            a->velocity = a->velocity - friction * inverse_a;
            if (b) b->velocity = b->velocity + friction * inverse_b;
        }

        // Positional distance constraints are solved alongside the velocity
        // iterations to keep connected bodies near their requested length.
        for (const auto& constraint : constraints_) {
            SphereBody* a = get_body(constraint.a);
            SphereBody* b = get_body(constraint.b);
            if (!a || !b) continue;
            const f32 inverse_a = a->inverse_mass();
            const f32 inverse_b = b->inverse_mass();
            const f32 inverse_sum = inverse_a + inverse_b;
            if (inverse_sum <= 0.0f) continue;
            const math::Vec3 delta = b->position - a->position;
            const f32 distance = delta.length();
            if (distance <= 1e-6f) continue;
            const f32 correction = (distance - constraint.rest_length) * constraint.stiffness /
                                   (inverse_sum * distance);
            a->position = a->position + delta * (correction * inverse_a);
            b->position = b->position - delta * (correction * inverse_b);
        }
        correct_contact_positions();
    }
    correct_contact_positions();
}

void PhysicsWorld::correct_contact_positions() {
    // Split-impulse-like positional correction reduces visible penetration
    // without adding energy to the velocity solution.
    for (const auto& contact : contacts_) {
        SphereBody* a = get_body(contact.a);
        SphereBody* b = contact.b.valid() ? get_body(contact.b) : nullptr;
        if (!a || (contact.b.valid() && !b)) continue;
        const f32 inverse_a = a->inverse_mass();
        const f32 inverse_b = b ? b->inverse_mass() : 0.0f;
        const f32 inverse_sum = inverse_a + inverse_b;
        if (inverse_sum <= 0.0f) continue;
        f32 penetration = 0.0f;
        math::Vec3 normal = contact.normal;
        if (b) {
            const math::Vec3 delta = b->position - a->position;
            const f32 distance = delta.length();
            penetration = std::max(0.0f, a->radius + b->radius - distance);
            if (distance > 1e-6f) normal = delta / distance;
        } else if (contact.plane_index < planes_.size()) {
            const auto& plane = planes_[contact.plane_index];
            const f32 signed_distance = math::dot(plane.normal, a->position) + plane.offset;
            penetration = std::max(0.0f, a->radius - signed_distance);
        }
        const f32 correction = std::max(penetration - 0.001f, 0.0f) * 0.8f / inverse_sum;
        a->position = a->position - normal * (correction * inverse_a);
        if (b) b->position = b->position + normal * (correction * inverse_b);
    }
}

f32 PhysicsWorld::max_penetration() const {
    f32 result = 0.0f;
    for (const auto& contact : contacts_) {
        const SphereBody* a = get_body(contact.a);
        const SphereBody* b = contact.b.valid() ? get_body(contact.b) : nullptr;
        if (!a || (contact.b.valid() && !b)) continue;
        f32 penetration = 0.0f;
        if (b) {
            const f32 distance = (b->position - a->position).length();
            penetration = std::max(0.0f, a->radius + b->radius - distance);
        } else if (contact.plane_index < planes_.size()) {
            const auto& plane = planes_[contact.plane_index];
            const f32 signed_distance = math::dot(plane.normal, a->position) + plane.offset;
            penetration = std::max(0.0f, a->radius - signed_distance);
        }
        result = std::max(result, penetration);
    }
    return result;
}

std::vector<RayHit> PhysicsWorld::raycast(const math::Vec3& origin,
                                          const math::Vec3& direction, f32 max_distance) {
    ++telemetry_.raycast_count;
    std::vector<RayHit> hits;
    if (!finite_vector(origin) || !finite_vector(direction) || std::isnan(max_distance) ||
        direction.length_sq() <= 1e-12f || max_distance < 0.0f)
        return hits;
    const math::Vec3 normalized = direction.normalized();

    for (u32 i = 0; i < slots_.size(); ++i) {
        const auto& slot = slots_[i];
        if (!slot.alive || !slot.body.enabled || slot.body.radius <= 0.0f) continue;
        const math::Vec3 offset = origin - slot.body.position;
        const f32 b = math::dot(offset, normalized);
        const f32 c = offset.length_sq() - slot.body.radius * slot.body.radius;
        const f32 discriminant = b * b - c;
        if (discriminant < 0.0f) continue;
        const f32 root = std::sqrt(discriminant);
        f32 distance = -b - root;
        if (distance < 0.0f) distance = -b + root;
        if (distance < 0.0f || distance > max_distance) continue;
        RayHit hit;
        hit.body = BodyHandle{i, slot.generation};
        hit.distance = distance;
        hit.point = origin + normalized * distance;
        hit.normal = (hit.point - slot.body.position) / slot.body.radius;
        hits.push_back(hit);
    }
    std::sort(hits.begin(), hits.end(), [](const RayHit& a, const RayHit& b) {
        return a.distance < b.distance;
    });
    return hits;
}

} // namespace physics
} // namespace neon
