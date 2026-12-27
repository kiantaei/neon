#include "physics/rigid_world.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace neon {
namespace physics {
namespace {

using math::Quat;
using math::Vec3;

constexpr f32 kMargin = 0.01f;  // contacts are created slightly before touching
constexpr f32 kSlop = 0.005f;   // penetration left uncorrected to avoid jitter
constexpr f32 kBeta = 0.2f;     // fraction of penetration removed per step
constexpr f32 kBounceSpeed = 1.0f;
constexpr f32 kSleepSpeed = 0.05f; // m/s and rad/s
constexpr f32 kSleepDelay = 0.5f;  // seconds

std::array<Vec3, 3> axes_of(const RigidBody& box) {
    return {box.orientation.rotate(Vec3(1, 0, 0)), box.orientation.rotate(Vec3(0, 1, 0)),
            box.orientation.rotate(Vec3(0, 0, 1))};
}

// Half the length of the box's shadow on a unit axis.
f32 extent_on(const RigidBody& box, const std::array<Vec3, 3>& axes, const Vec3& axis) {
    if (box.shape == Shape::Sphere) return box.radius;
    f32 result = 0.0f;
    for (int i = 0; i < 3; ++i) result += box.half_extents[i] * std::abs(math::dot(axes[i], axis));
    return result;
}

// World-space inverse inertia tensor of a solid body applied to v.
Vec3 apply_inverse_inertia(const RigidBody& box, const Vec3& v) {
    if (box.mass <= 0.0f) return Vec3(0, 0, 0);
    if (box.shape == Shape::Sphere) return v * (2.5f / (box.mass * box.radius * box.radius));
    const Vec3 h = box.half_extents;
    const Vec3 local = box.orientation.conjugate().rotate(v);
    const f32 k = 3.0f / box.mass;
    return box.orientation.rotate(Vec3(local.x * k / (h.y * h.y + h.z * h.z),
                                       local.y * k / (h.x * h.x + h.z * h.z),
                                       local.z * k / (h.x * h.x + h.y * h.y)));
}

// Sutherland-Hodgman: keeps the part of the polygon with dot(p, n) <= limit.
std::vector<Vec3> clip(const std::vector<Vec3>& polygon, const Vec3& n, f32 limit) {
    std::vector<Vec3> out;
    for (usize i = 0; i < polygon.size(); ++i) {
        const Vec3 p = polygon[i];
        const Vec3 q = polygon[(i + 1) % polygon.size()];
        const f32 dp = math::dot(p, n) - limit;
        const f32 dq = math::dot(q, n) - limit;
        if (dp <= 0.0f) out.push_back(p);
        if ((dp < 0.0f && dq > 0.0f) || (dp > 0.0f && dq < 0.0f))
            out.push_back(p + (q - p) * (dp / (dp - dq)));
    }
    return out;
}

// Picks at most four points that span the widest area: a face contact needs no
// more, and a small stable set converges far better than a clipped octagon.
template <typename Contact>
void reduce_to_four(std::vector<Contact>& points, const Vec3& normal) {
    if (points.size() <= 4) return;
    std::vector<Contact> kept;
    const auto take = [&](auto score) {
        usize best = 0;
        for (usize i = 1; i < points.size(); ++i)
            if (score(points[i].point) > score(points[best].point)) best = i;
        kept.push_back(points[best]);
        points.erase(points.begin() + static_cast<std::ptrdiff_t>(best));
    };
    // Fixed directions keep the choice the same from one step to the next.
    const Vec3 u = math::cross(normal, std::abs(normal.x) < 0.7f ? Vec3(1, 0, 0) : Vec3(0, 1, 0))
                       .normalized();
    const Vec3 v = math::cross(normal, u);
    for (const Vec3& direction : {u + v * 0.3f, -u - v * 0.3f, v - u * 0.3f, -v + u * 0.3f})
        take([&](const Vec3& p) { return math::dot(p, direction); });
    points = std::move(kept);
}

// Contact between two spheres; the normal points from a toward b.
bool sphere_sphere(const RigidBody& a, const RigidBody& b, Vec3& normal, Vec3& point,
                   f32& penetration) {
    const Vec3 d = b.position - a.position;
    const f32 distance = d.length();
    penetration = a.radius + b.radius - distance;
    if (penetration < -kMargin) return false;
    normal = distance > 1e-6f ? d * (1.0f / distance) : Vec3(0, 1, 0);
    point = a.position + normal * (a.radius - penetration * 0.5f);
    return true;
}

// Contact between a box and a sphere; the normal points from box to sphere.
bool box_sphere(const RigidBody& box, const RigidBody& ball, Vec3& normal, Vec3& point,
                f32& penetration) {
    const Vec3 h = box.half_extents;
    const Vec3 centre = box.orientation.conjugate().rotate(ball.position - box.position);
    Vec3 closest(std::clamp(centre.x, -h.x, h.x), std::clamp(centre.y, -h.y, h.y),
                 std::clamp(centre.z, -h.z, h.z));
    Vec3 local_normal = centre - closest;
    const f32 distance = local_normal.length();
    if (distance > 1e-6f) {
        penetration = ball.radius - distance;
        if (penetration < -kMargin) return false;
        local_normal = local_normal * (1.0f / distance);
    } else {
        // The centre is inside the box: leave through the nearest face.
        int axis = 0;
        for (int i = 1; i < 3; ++i)
            if (h[i] - std::abs(centre[i]) < h[axis] - std::abs(centre[axis])) axis = i;
        const f32 sign = centre[axis] < 0.0f ? -1.0f : 1.0f;
        penetration = ball.radius + h[axis] - std::abs(centre[axis]);
        local_normal = Vec3(axis == 0 ? sign : 0.0f, axis == 1 ? sign : 0.0f,
                            axis == 2 ? sign : 0.0f);
        closest = centre + local_normal * (h[axis] - std::abs(centre[axis]));
    }
    normal = box.orientation.rotate(local_normal);
    point = box.position + box.orientation.rotate(closest) - normal * (penetration * 0.5f);
    return true;
}

} // namespace

u32 RigidWorld::add_body(const RigidBody& box) {
    const auto finite = [](const Vec3& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };
    const Quat q = box.orientation;
    const f32 q_length = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    if (!finite(box.position) || !finite(box.velocity) || !finite(box.angular_velocity) ||
        !finite(box.half_extents) || box.half_extents.x <= 0.0f || box.half_extents.y <= 0.0f ||
        box.half_extents.z <= 0.0f || !std::isfinite(box.mass) || box.mass < 0.0f ||
        !(box.friction >= 0.0f) || !(box.restitution >= 0.0f) || !std::isfinite(q_length) ||
        q_length < 1e-8f || !std::isfinite(box.radius) || box.radius <= 0.0f ||
        !(box.angular_damping >= 0.0f))
        throw std::invalid_argument("invalid rigid body parameters");
    bodies_.push_back(box);
    bodies_.back().orientation = q.normalized();
    State state;
    state.position = bodies_.back().position;
    state.orientation = bodies_.back().orientation;
    state_.push_back(state);
    return static_cast<u32>(bodies_.size() - 1);
}

bool RigidWorld::collide(const RigidBody& a, const RigidBody& b, Manifold& out) const {
    if (a.shape == Shape::Sphere || b.shape == Shape::Sphere) {
        Contact contact;
        Vec3 normal;
        bool hit;
        if (a.shape == Shape::Sphere && b.shape == Shape::Sphere) {
            hit = sphere_sphere(a, b, normal, contact.point, contact.penetration);
        } else if (a.shape == Shape::Box) {
            hit = box_sphere(a, b, normal, contact.point, contact.penetration);
        } else {
            hit = box_sphere(b, a, normal, contact.point, contact.penetration);
            normal = -normal;
        }
        if (!hit) return false;
        out.normal = normal;
        out.contacts.assign(1, contact);
        return true;
    }
    const auto ax = axes_of(a);
    const auto bx = axes_of(b);
    const Vec3 d = b.position - a.position;
    const auto overlap_on = [&](const Vec3& n) {
        return extent_on(a, ax, n) + extent_on(b, bx, n) - std::abs(math::dot(d, n));
    };

    // Separating axis test: 3 + 3 face normals, then 9 edge-edge directions.
    f32 face_a = F32_INF, face_b = F32_INF, edge_overlap = F32_INF;
    int index_a = 0, index_b = 0, edge_i = -1, edge_j = -1;
    Vec3 edge_axis;
    for (int i = 0; i < 3; ++i) {
        const f32 oa = overlap_on(ax[i]);
        const f32 ob = overlap_on(bx[i]);
        if (oa < -kMargin || ob < -kMargin) return false;
        if (oa < face_a) { face_a = oa; index_a = i; }
        if (ob < face_b) { face_b = ob; index_b = i; }
    }
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            Vec3 n = math::cross(ax[i], bx[j]);
            if (n.length_sq() < 1e-6f) continue; // parallel edges
            n = n.normalized();
            const f32 o = overlap_on(n);
            if (o < -kMargin) return false;
            if (o < edge_overlap) { edge_overlap = o; edge_i = i; edge_j = j; edge_axis = n; }
        }
    }

    out.contacts.clear();
    const bool use_b = face_b < face_a - 0.001f;
    const f32 best_face = use_b ? face_b : face_a;

    if (edge_i >= 0 && edge_overlap < best_face - 0.005f) {
        const Vec3 n = math::dot(edge_axis, d) < 0.0f ? -edge_axis : edge_axis;
        Vec3 pa = a.position, pb = b.position;
        for (int k = 0; k < 3; ++k) {
            if (k != edge_i)
                pa += ax[k] * (math::dot(ax[k], n) > 0.0f ? a.half_extents[k] : -a.half_extents[k]);
            if (k != edge_j)
                pb += bx[k] * (math::dot(bx[k], n) < 0.0f ? b.half_extents[k] : -b.half_extents[k]);
        }
        // Closest points between the two supporting edges.
        const Vec3 u = ax[edge_i], v = bx[edge_j], w = pa - pb;
        const f32 uv = math::dot(u, v), uw = math::dot(u, w), vw = math::dot(v, w);
        const f32 denom = std::max(1.0f - uv * uv, 1e-6f);
        const f32 s = std::clamp((uv * vw - uw) / denom, -a.half_extents[edge_i],
                                 a.half_extents[edge_i]);
        const f32 t = std::clamp((vw - uv * uw) / denom, -b.half_extents[edge_j],
                                 b.half_extents[edge_j]);
        out.normal = n;
        Contact contact;
        contact.point = (pa + u * s + pb + v * t) * 0.5f;
        contact.penetration = edge_overlap;
        out.contacts.push_back(contact);
        return true;
    }

    // Face contact: clip the most opposed face of the other box to this one.
    const RigidBody& ref = use_b ? b : a;
    const RigidBody& inc = use_b ? a : b;
    const auto& rx = use_b ? bx : ax;
    const auto& ix = use_b ? ax : bx;
    const int r = use_b ? index_b : index_a;
    const Vec3 toward = inc.position - ref.position;
    const Vec3 n = math::dot(rx[r], toward) < 0.0f ? -rx[r] : rx[r];

    int m = 0;
    for (int k = 1; k < 3; ++k)
        if (std::abs(math::dot(ix[k], n)) > std::abs(math::dot(ix[m], n))) m = k;
    const Vec3 face = ix[m] * (math::dot(ix[m], n) > 0.0f ? -inc.half_extents[m]
                                                          : inc.half_extents[m]);
    const int m1 = (m + 1) % 3, m2 = (m + 2) % 3;
    const Vec3 e1 = ix[m1] * inc.half_extents[m1];
    const Vec3 e2 = ix[m2] * inc.half_extents[m2];
    const Vec3 c = inc.position + face;
    std::vector<Vec3> polygon = {c + e1 + e2, c - e1 + e2, c - e1 - e2, c + e1 - e2};

    for (int k = 1; k < 3; ++k) {
        const int side = (r + k) % 3;
        const f32 centre = math::dot(ref.position, rx[side]);
        polygon = clip(polygon, rx[side], centre + ref.half_extents[side]);
        polygon = clip(polygon, -rx[side], -centre + ref.half_extents[side]);
    }

    const f32 plane = math::dot(ref.position, n) + ref.half_extents[r];
    out.normal = use_b ? -n : n;
    for (const Vec3& p : polygon) {
        const f32 separation = math::dot(p, n) - plane;
        if (separation > kMargin) continue;
        Contact contact;
        contact.point = p - n * (separation * 0.5f);
        contact.penetration = -separation;
        // Clipping can emit near-identical corners; keeping both doubles their impulse.
        const bool duplicate =
            std::any_of(out.contacts.begin(), out.contacts.end(), [&](const Contact& other) {
                return (other.point - contact.point).length_sq() < 0.02f * 0.02f;
            });
        if (!duplicate) out.contacts.push_back(contact);
    }
    reduce_to_four(out.contacts, n);
    return !out.contacts.empty();
}

void RigidWorld::detect() {
    // Sweep and prune along X.
    struct Span { u32 index; Vec3 lo, hi; };
    std::vector<Span> spans;
    spans.reserve(bodies_.size());
    for (u32 i = 0; i < bodies_.size(); ++i) {
        const auto ax = axes_of(bodies_[i]);
        Vec3 e(extent_on(bodies_[i], ax, Vec3(1, 0, 0)), extent_on(bodies_[i], ax, Vec3(0, 1, 0)),
               extent_on(bodies_[i], ax, Vec3(0, 0, 1)));
        e += Vec3(kMargin, kMargin, kMargin);
        spans.push_back({i, bodies_[i].position - e, bodies_[i].position + e});
    }
    std::sort(spans.begin(), spans.end(),
              [](const Span& a, const Span& b) { return a.lo.x < b.lo.x; });

    Manifolds next;
    contact_count_ = 0;
    for (usize i = 0; i < spans.size(); ++i) {
        for (usize j = i + 1; j < spans.size() && spans[j].lo.x <= spans[i].hi.x; ++j) {
            if (spans[i].lo.y > spans[j].hi.y || spans[j].lo.y > spans[i].hi.y ||
                spans[i].lo.z > spans[j].hi.z || spans[j].lo.z > spans[i].hi.z)
                continue;
            const u32 a = std::min(spans[i].index, spans[j].index);
            const u32 b = std::max(spans[i].index, spans[j].index);
            if (bodies_[a].mass <= 0.0f && bodies_[b].mass <= 0.0f) continue;

            Manifold manifold;
            manifold.a = a;
            manifold.b = b;
            if (!collide(bodies_[a], bodies_[b], manifold)) continue;

            const auto old = manifolds_.find({a, b});
            if (old != manifolds_.end() && inactive(a) && inactive(b)) {
                // Nothing moved: keep the contacts and their stored impulses.
                contact_count_ += old->second.contacts.size();
                next.emplace(old->first, old->second);
                continue;
            }
            const RigidBody& box_a = bodies_[a];
            const bool round =
                box_a.shape == Shape::Sphere || bodies_[b].shape == Shape::Sphere;
            std::vector<Contact> previous;
            if (old != manifolds_.end()) previous = old->second.contacts;
            for (Contact& contact : manifold.contacts) {
                contact.local_a =
                    box_a.orientation.conjugate().rotate(contact.point - box_a.position);
                // Warm start from the nearest point of the previous step. Each
                // old point is used once, so no impulse is ever counted twice.
                usize nearest = previous.size();
                // A rolling sphere's single contact is always the same one.
                f32 best = round ? F32_INF : 0.1f * 0.1f;
                for (usize k = 0; k < previous.size(); ++k) {
                    const f32 distance = (previous[k].local_a - contact.local_a).length_sq();
                    if (distance < best) {
                        best = distance;
                        nearest = k;
                    }
                }
                if (nearest == previous.size()) continue;
                contact.normal_impulse = previous[nearest].normal_impulse;
                contact.friction_impulse = previous[nearest].friction_impulse;
                previous.erase(previous.begin() + static_cast<std::ptrdiff_t>(nearest));
            }
            contact_count_ += manifold.contacts.size();
            next.emplace(std::make_pair(a, b), std::move(manifold));
        }
    }
    manifolds_ = std::move(next);
}

void RigidWorld::solve(f32 dt) {
    std::vector<Vec3> push(bodies_.size()), turn(bodies_.size()); // position correction only

    const auto apply = [](RigidBody& body, Vec3& v, Vec3& w, const Vec3& r, const Vec3& impulse) {
        v += impulse * body.inverse_mass();
        w += apply_inverse_inertia(body, math::cross(r, impulse));
    };
    const auto effective_mass = [](const RigidBody& a, const RigidBody& b, const Vec3& ra,
                                   const Vec3& rb, const Vec3& n) {
        const Vec3 ta = math::cross(apply_inverse_inertia(a, math::cross(ra, n)), ra);
        const Vec3 tb = math::cross(apply_inverse_inertia(b, math::cross(rb, n)), rb);
        const f32 k = a.inverse_mass() + b.inverse_mass() + math::dot(n, ta + tb);
        return k > 1e-9f ? 1.0f / k : 0.0f;
    };
    const auto relative = [](const Vec3& va, const Vec3& wa, const Vec3& vb, const Vec3& wb,
                             const Vec3& ra, const Vec3& rb) {
        return vb + math::cross(wb, rb) - va - math::cross(wa, ra);
    };

    // Bounce targets come from the approach speed before any impulse is applied.
    for (auto& entry : manifolds_) {
        Manifold& m = entry.second;
        if (inactive(m.a) && inactive(m.b)) continue;
        RigidBody& a = bodies_[m.a];
        RigidBody& b = bodies_[m.b];
        const f32 restitution = std::max(a.restitution, b.restitution);
        for (Contact& c : m.contacts) {
            const f32 speed = math::dot(relative(a.velocity, a.angular_velocity, b.velocity,
                                                 b.angular_velocity, c.point - a.position,
                                                 c.point - b.position),
                                        m.normal);
            if (c.penetration < 0.0f) c.target_speed = c.penetration / dt; // may close the gap
            if (speed < -kBounceSpeed && restitution > 0.0f)
                c.target_speed = -restitution * speed;
        }
    }
    for (auto& entry : manifolds_) {
        Manifold& m = entry.second;
        if (inactive(m.a) && inactive(m.b)) continue;
        RigidBody& a = bodies_[m.a];
        RigidBody& b = bodies_[m.b];
        for (Contact& c : m.contacts) {
            c.friction_impulse -= m.normal * math::dot(c.friction_impulse, m.normal);
            const Vec3 impulse = m.normal * c.normal_impulse + c.friction_impulse;
            apply(a, a.velocity, a.angular_velocity, c.point - a.position, -impulse);
            apply(b, b.velocity, b.angular_velocity, c.point - b.position, impulse);
        }
    }

    for (u32 iteration = 0; iteration < iterations_; ++iteration) {
        for (auto& entry : manifolds_) {
            Manifold& m = entry.second;
            if (inactive(m.a) && inactive(m.b)) continue;
            RigidBody& a = bodies_[m.a];
            RigidBody& b = bodies_[m.b];
            const Vec3 n = m.normal;
            const Vec3 t1 = math::cross(n, std::abs(n.x) < 0.7f ? Vec3(1, 0, 0) : Vec3(0, 1, 0))
                                .normalized();
            const Vec3 t2 = math::cross(n, t1);
            const f32 mu = std::sqrt(a.friction * b.friction);

            for (usize p = 0; p < m.contacts.size(); ++p) {
                Contact& c = m.contacts[(iteration & 1) ? m.contacts.size() - 1 - p : p];
                const Vec3 ra = c.point - a.position;
                const Vec3 rb = c.point - b.position;

                // Friction, limited by the normal impulse (Coulomb cone).
                Vec3 wanted = c.friction_impulse;
                for (const Vec3& t : {t1, t2}) {
                    const f32 speed = math::dot(
                        relative(a.velocity, a.angular_velocity, b.velocity, b.angular_velocity,
                                 ra, rb),
                        t);
                    wanted -= t * (speed * effective_mass(a, b, ra, rb, t));
                }
                const f32 limit = mu * c.normal_impulse;
                if (wanted.length() > limit) wanted = wanted.normalized() * limit;
                const Vec3 friction = wanted - c.friction_impulse;
                c.friction_impulse = wanted;
                apply(a, a.velocity, a.angular_velocity, ra, -friction);
                apply(b, b.velocity, b.angular_velocity, rb, friction);

                const f32 k = effective_mass(a, b, ra, rb, n);
                const f32 speed = math::dot(
                    relative(a.velocity, a.angular_velocity, b.velocity, b.angular_velocity, ra, rb),
                    n);
                const f32 total = std::max(c.normal_impulse + (c.target_speed - speed) * k, 0.0f);
                const Vec3 impulse = n * (total - c.normal_impulse);
                c.normal_impulse = total;
                apply(a, a.velocity, a.angular_velocity, ra, -impulse);
                apply(b, b.velocity, b.angular_velocity, rb, impulse);

                // Split impulse: push overlapping boxes apart without adding velocity.
                const f32 bias = kBeta / dt * std::max(c.penetration - kSlop, 0.0f);
                const f32 push_speed = math::dot(
                    relative(push[m.a], turn[m.a], push[m.b], turn[m.b], ra, rb), n);
                const f32 pushed = std::max(c.push_impulse + (bias - push_speed) * k, 0.0f);
                const Vec3 correction = n * (pushed - c.push_impulse);
                c.push_impulse = pushed;
                apply(a, push[m.a], turn[m.a], ra, -correction);
                apply(b, push[m.b], turn[m.b], rb, correction);
            }
        }
    }

    for (u32 i = 0; i < bodies_.size(); ++i) {
        RigidBody& body = bodies_[i];
        if (inactive(i)) continue;
        body.angular_velocity = body.angular_velocity * (1.0f / (1.0f + body.angular_damping * dt));
        body.position += (body.velocity + push[i]) * dt;
        const Vec3 w = body.angular_velocity + turn[i];
        const Quat spin = Quat(w.x, w.y, w.z, 0.0f) * body.orientation;
        const f32 half = 0.5f * dt;
        Quat& q = body.orientation;
        q = Quat(q.x + spin.x * half, q.y + spin.y * half, q.z + spin.z * half,
                 q.w + spin.w * half)
                .normalized();
    }
}

void RigidWorld::wake(u32 index) {
    State& state = state_.at(index);
    state.sleeping = false;
    state.still_for = 0.0f;
}

void RigidWorld::set_sleeping_enabled(bool enabled) {
    sleeping_enabled_ = enabled;
    if (!enabled)
        for (u32 i = 0; i < state_.size(); ++i) wake(i);
}

void RigidWorld::set_gravity(const Vec3& gravity) {
    if ((gravity - gravity_).length_sq() > 0.0f)
        for (u32 i = 0; i < state_.size(); ++i) wake(i);
    gravity_ = gravity;
}

// Wakes bodies the caller has edited since the last step, and whatever they
// were touching: a support that moves away must not leave a box hanging.
void RigidWorld::wake_disturbed() {
    for (u32 i = 0; i < bodies_.size(); ++i) {
        const RigidBody& body = bodies_[i];
        const State& state = state_[i];
        const Quat q = body.orientation, p = state.orientation;
        const bool moved = (body.position - state.position).length_sq() > 0.0f || q.x != p.x ||
                           q.y != p.y || q.z != p.z || q.w != p.w;
        const bool pushed = (state.sleeping || body.mass <= 0.0f) &&
                            (body.velocity.length_sq() > 0.0f ||
                             body.angular_velocity.length_sq() > 0.0f);
        if (!moved && !pushed) continue;
        wake(i);
        for (const auto& entry : manifolds_) {
            if (entry.second.a == i) wake(entry.second.b);
            if (entry.second.b == i) wake(entry.second.a);
        }
    }
}

// Dynamic bodies joined by contacts form an island. Static bodies do not link
// them, so two separate stacks on one floor sleep independently.
std::vector<u32> RigidWorld::islands() const {
    std::vector<u32> parent(bodies_.size());
    for (u32 i = 0; i < parent.size(); ++i) parent[i] = i;
    const auto root = [&](u32 i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    for (const auto& entry : manifolds_) {
        const u32 a = entry.second.a, b = entry.second.b;
        if (bodies_[a].mass > 0.0f && bodies_[b].mass > 0.0f) parent[root(a)] = root(b);
    }
    for (u32 i = 0; i < parent.size(); ++i) parent[i] = root(i);
    return parent;
}

// One restless member wakes its whole island.
void RigidWorld::wake_islands() {
    const std::vector<u32> island = islands();
    std::vector<bool> restless(bodies_.size(), false);
    for (u32 i = 0; i < bodies_.size(); ++i)
        if (bodies_[i].mass > 0.0f && !state_[i].sleeping && state_[i].still_for < kSleepDelay)
            restless[island[i]] = true;
    for (u32 i = 0; i < bodies_.size(); ++i)
        if (state_[i].sleeping && restless[island[i]]) wake(i);
}

void RigidWorld::sleep_islands(f32 dt) {
    const std::vector<u32> island = islands();
    std::vector<bool> restless(bodies_.size(), false), touching(bodies_.size(), false);
    for (const auto& entry : manifolds_) {
        touching[island[entry.second.a]] = true;
        touching[island[entry.second.b]] = true;
    }
    for (u32 i = 0; i < bodies_.size(); ++i) {
        const RigidBody& body = bodies_[i];
        State& state = state_[i];
        if (body.mass <= 0.0f || state.sleeping) continue;
        const bool still = body.velocity.length_sq() < kSleepSpeed * kSleepSpeed &&
                           body.angular_velocity.length_sq() < kSleepSpeed * kSleepSpeed;
        state.still_for = still ? state.still_for + dt : 0.0f;
        if (state.still_for < kSleepDelay) restless[island[i]] = true;
    }
    const bool weightless = gravity_.length_sq() == 0.0f;
    for (u32 i = 0; i < bodies_.size(); ++i) {
        RigidBody& body = bodies_[i];
        State& state = state_[i];
        // Under gravity only something that is resting on something may sleep.
        if (sleeping_enabled_ && body.mass > 0.0f && !restless[island[i]] &&
            (weightless || touching[island[i]])) {
            state.sleeping = true;
            body.velocity = Vec3(0, 0, 0);
            body.angular_velocity = Vec3(0, 0, 0);
        }
        state.position = body.position;
        state.orientation = body.orientation;
    }
}

void RigidWorld::step(f32 dt) {
    if (!std::isfinite(dt) || dt <= 0.0f)
        throw std::invalid_argument("physics step must be finite and positive");
    wake_disturbed();
    detect();
    wake_islands();
    for (u32 i = 0; i < bodies_.size(); ++i)
        if (!inactive(i)) bodies_[i].velocity += gravity_ * dt;
    solve(dt);
    sleep_islands(dt);
}

} // namespace physics
} // namespace neon
