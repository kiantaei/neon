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

struct ClipPoly {
    std::array<Vec3, 12> verts{};
    usize count = 0;
};

// Sutherland-Hodgman: keeps the part of the polygon with dot(p, n) <= limit.
void clip_poly(const ClipPoly& in, const Vec3& n, f32 limit, ClipPoly& out) {
    out.count = 0;
    if (in.count == 0) return;
    const auto push = [&](const Vec3& v) {
        if (out.count < out.verts.size()) out.verts[out.count++] = v;
    };
    for (usize i = 0; i < in.count; ++i) {
        const Vec3 p = in.verts[i];
        const Vec3 q = in.verts[(i + 1) % in.count];
        const f32 dp = math::dot(p, n) - limit;
        const f32 dq = math::dot(q, n) - limit;
        if (dp <= 0.0f) push(p);
        if ((dp < 0.0f && dq > 0.0f) || (dp > 0.0f && dq < 0.0f))
            push(p + (q - p) * (dp / (dp - dq)));
    }
}

// Picks at most four points that span the widest area: a face contact needs no
// more, and a small stable set converges far better than a clipped octagon.
template <typename Contact>
void reduce_to_four(std::array<Contact, 12>& points, usize& count, const Vec3& normal) {
    if (count <= 4) return;
    std::array<Contact, 4> kept{};
    usize kept_count = 0;
    const auto take = [&](auto score) {
        usize best = 0;
        for (usize i = 1; i < count; ++i)
            if (score(points[i].point) > score(points[best].point)) best = i;
        kept[kept_count++] = points[best];
        for (usize i = best + 1; i < count; ++i) points[i - 1] = points[i];
        --count;
    };
    // Fixed directions keep the choice the same from one step to the next.
    const Vec3 u = math::cross(normal, std::abs(normal.x) < 0.7f ? Vec3(1, 0, 0) : Vec3(0, 1, 0))
                       .normalized();
    const Vec3 v = math::cross(normal, u);
    for (const Vec3& direction : {u + v * 0.3f, -u - v * 0.3f, v - u * 0.3f, -v + u * 0.3f})
        take([&](const Vec3& p) { return math::dot(p, direction); });
    for (usize i = 0; i < kept_count; ++i) points[i] = kept[i];
    count = kept_count;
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
        out.contacts[0] = contact;
        out.contact_count = 1;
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

    out.contact_count = 0;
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
        out.contacts[0] = contact;
        out.contact_count = 1;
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
    ClipPoly poly_a, poly_b;
    poly_a.verts[0] = c + e1 + e2;
    poly_a.verts[1] = c - e1 + e2;
    poly_a.verts[2] = c - e1 - e2;
    poly_a.verts[3] = c + e1 - e2;
    poly_a.count = 4;

    for (int k = 1; k < 3; ++k) {
        const int side = (r + k) % 3;
        const f32 centre = math::dot(ref.position, rx[side]);
        clip_poly(poly_a, rx[side], centre + ref.half_extents[side], poly_b);
        clip_poly(poly_b, -rx[side], -centre + ref.half_extents[side], poly_a);
    }

    const f32 plane = math::dot(ref.position, n) + ref.half_extents[r];
    out.normal = use_b ? -n : n;
    std::array<Contact, 12> candidates{};
    usize cand_count = 0;
    for (usize pi = 0; pi < poly_a.count; ++pi) {
        const Vec3& p = poly_a.verts[pi];
        const f32 separation = math::dot(p, n) - plane;
        if (separation > kMargin) continue;
        Contact contact;
        contact.point = p - n * (separation * 0.5f);
        contact.penetration = -separation;
        // Clipping can emit near-identical corners; keeping both doubles their impulse.
        bool duplicate = false;
        for (usize oi = 0; oi < cand_count; ++oi) {
            if ((candidates[oi].point - contact.point).length_sq() < 0.02f * 0.02f) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate && cand_count < candidates.size()) candidates[cand_count++] = contact;
    }
    reduce_to_four(candidates, cand_count, n);
    out.contact_count = static_cast<u8>(std::min(cand_count, kMaxContacts));
    for (u8 i = 0; i < out.contact_count; ++i) out.contacts[i] = candidates[i];
    return out.contact_count > 0;
}

void RigidWorld::detect() {
    // Sweep and prune along X.
    spans_.clear();
    spans_.reserve(bodies_.size());
    for (u32 i = 0; i < bodies_.size(); ++i) {
        const auto ax = axes_of(bodies_[i]);
        Vec3 e(extent_on(bodies_[i], ax, Vec3(1, 0, 0)), extent_on(bodies_[i], ax, Vec3(0, 1, 0)),
               extent_on(bodies_[i], ax, Vec3(0, 0, 1)));
        e += Vec3(kMargin, kMargin, kMargin);
        spans_.push_back({i, bodies_[i].position - e, bodies_[i].position + e});
    }
    std::sort(spans_.begin(), spans_.end(),
              [](const Span& a, const Span& b) { return a.lo.x < b.lo.x; });

    next_manifolds_.clear();
    if (next_manifolds_.capacity() < manifolds_.size()) next_manifolds_.reserve(manifolds_.size());
    contact_count_ = 0;
    const auto find_old = [&](u64 key) -> const Manifold* {
        const auto it = std::lower_bound(
            manifolds_.begin(), manifolds_.end(), key,
            [](const Manifold& m, u64 target) { return m.key() < target; });
        if (it != manifolds_.end() && it->key() == key) return &(*it);
        return nullptr;
    };
    for (usize i = 0; i < spans_.size(); ++i) {
        const Span& si = spans_[i];
        for (usize j = i + 1; j < spans_.size() && spans_[j].lo.x <= si.hi.x; ++j) {
            const Span& sj = spans_[j];
            if (si.lo.y > sj.hi.y || sj.lo.y > si.hi.y ||
                si.lo.z > sj.hi.z || sj.lo.z > si.hi.z)
                continue;
            const u32 a = std::min(si.index, sj.index);
            const u32 b = std::max(si.index, sj.index);
            if (bodies_[a].mass <= 0.0f && bodies_[b].mass <= 0.0f) continue;

            const u64 key = (static_cast<u64>(a) << 32) | static_cast<u64>(b);
            const Manifold* old = find_old(key);
            if (old && inactive(a) && inactive(b)) {
                // Nothing moved: keep the contacts and their stored impulses without re-running SAT.
                contact_count_ += old->contact_count;
                next_manifolds_.push_back(*old);
                continue;
            }

            Manifold manifold;
            manifold.a = a;
            manifold.b = b;
            if (!collide(bodies_[a], bodies_[b], manifold)) continue;

            const RigidBody& box_a = bodies_[a];
            const Quat inv_qa = box_a.orientation.conjugate();
            const bool round =
                box_a.shape == Shape::Sphere || bodies_[b].shape == Shape::Sphere;
            std::array<bool, kMaxContacts> used{};
            const u8 prev_count = old ? old->contact_count : 0;
            for (u8 ci = 0; ci < manifold.contact_count; ++ci) {
                Contact& contact = manifold.contacts[ci];
                contact.local_a = inv_qa.rotate(contact.point - box_a.position);
                // Warm start from the nearest point of the previous step. Each
                // old point is used once, so no impulse is ever counted twice.
                u8 nearest = prev_count;
                // A rolling sphere's single contact is always the same one.
                f32 best = round ? F32_INF : 0.1f * 0.1f;
                for (u8 k = 0; k < prev_count; ++k) {
                    if (used[k]) continue;
                    const f32 distance = (old->contacts[k].local_a - contact.local_a).length_sq();
                    if (distance < best) {
                        best = distance;
                        nearest = k;
                    }
                }
                if (nearest == prev_count) continue;
                contact.normal_impulse = old->contacts[nearest].normal_impulse;
                contact.friction_impulse = old->contacts[nearest].friction_impulse;
                used[nearest] = true;
            }
            contact_count_ += manifold.contact_count;
            next_manifolds_.push_back(manifold);
        }
    }
    std::sort(next_manifolds_.begin(), next_manifolds_.end(),
              [](const Manifold& x, const Manifold& y) { return x.key() < y.key(); });
    manifolds_.swap(next_manifolds_);
}

void RigidWorld::solve(f32 dt) {
    const usize count = bodies_.size();
    push_.assign(count, Vec3(0, 0, 0));
    turn_.assign(count, Vec3(0, 0, 0)); // position correction only
    inv_inertia_.resize(count);
    for (usize i = 0; i < count; ++i) {
        const RigidBody& body = bodies_[i];
        if (inactive(static_cast<u32>(i))) {
            inv_inertia_[i] = {};
            continue;
        }
        if (body.shape == Shape::Sphere) {
            const f32 s = 2.5f / (body.mass * body.radius * body.radius);
            inv_inertia_[i] = {s, 0.0f, 0.0f, s, 0.0f, s};
        } else {
            const auto ax = axes_of(body);
            const Vec3 h = body.half_extents;
            const f32 k = 3.0f / body.mass;
            const f32 d0 = k / (h.y * h.y + h.z * h.z);
            const f32 d1 = k / (h.x * h.x + h.z * h.z);
            const f32 d2 = k / (h.x * h.x + h.y * h.y);
            inv_inertia_[i] = {
                d0 * ax[0].x * ax[0].x + d1 * ax[1].x * ax[1].x + d2 * ax[2].x * ax[2].x,
                d0 * ax[0].x * ax[0].y + d1 * ax[1].x * ax[1].y + d2 * ax[2].x * ax[2].y,
                d0 * ax[0].x * ax[0].z + d1 * ax[1].x * ax[1].z + d2 * ax[2].x * ax[2].z,
                d0 * ax[0].y * ax[0].y + d1 * ax[1].y * ax[1].y + d2 * ax[2].y * ax[2].y,
                d0 * ax[0].y * ax[0].z + d1 * ax[1].y * ax[1].z + d2 * ax[2].y * ax[2].z,
                d0 * ax[0].z * ax[0].z + d1 * ax[1].z * ax[1].z + d2 * ax[2].z * ax[2].z,
            };
        }
    }

    const auto apply = [](f32 inv_m, const InvInertia& inv_i, Vec3& v, Vec3& w,
                          const Vec3& r, const Vec3& impulse) {
        v += impulse * inv_m;
        w += inv_i.mul(math::cross(r, impulse));
    };
    const auto effective_mass = [](f32 inv_ma, const InvInertia& ia, f32 inv_mb,
                                   const InvInertia& ib, const Vec3& ra, const Vec3& rb,
                                   const Vec3& n) {
        const Vec3 ta = math::cross(ia.mul(math::cross(ra, n)), ra);
        const Vec3 tb = math::cross(ib.mul(math::cross(rb, n)), rb);
        const f32 k = inv_ma + inv_mb + math::dot(n, ta + tb);
        return k > 1e-9f ? 1.0f / k : 0.0f;
    };
    const auto relative = [](const Vec3& va, const Vec3& wa, const Vec3& vb, const Vec3& wb,
                             const Vec3& ra, const Vec3& rb) {
        return vb + math::cross(wb, rb) - va - math::cross(wa, ra);
    };

    // Build active solver list and precompute invariant per-contact quantities once per step.
    solver_manifolds_.clear();
    solver_contacts_.clear();
    const f32 bias_scale = kBeta / dt;
    for (Manifold& m : manifolds_) {
        if (inactive(m.a) && inactive(m.b)) continue;
        RigidBody& a = bodies_[m.a];
        RigidBody& b = bodies_[m.b];
        const f32 restitution = std::max(a.restitution, b.restitution);
        const f32 inv_ma = a.inverse_mass();
        const f32 inv_mb = b.inverse_mass();
        const InvInertia& ia = inv_inertia_[m.a];
        const InvInertia& ib = inv_inertia_[m.b];
        const Vec3 n = m.normal;
        const Vec3 t1 = math::cross(n, std::abs(n.x) < 0.7f ? Vec3(1, 0, 0) : Vec3(0, 1, 0))
                            .normalized();
        const Vec3 t2 = math::cross(n, t1);
        const u32 first = static_cast<u32>(solver_contacts_.size());
        for (u8 ci = 0; ci < m.contact_count; ++ci) {
            Contact& c = m.contacts[ci];
            const Vec3 ra = c.point - a.position;
            const Vec3 rb = c.point - b.position;
            // Bounce targets come from the approach speed before any impulse is applied.
            const f32 speed = math::dot(relative(a.velocity, a.angular_velocity, b.velocity,
                                                 b.angular_velocity, ra, rb), n);
            if (c.penetration < 0.0f) c.target_speed = c.penetration / dt; // may close the gap
            if (speed < -kBounceSpeed && restitution > 0.0f)
                c.target_speed = -restitution * speed;

            SolverContact sc;
            sc.ra = ra;
            sc.rb = rb;
            sc.kn = effective_mass(inv_ma, ia, inv_mb, ib, ra, rb, n);
            sc.kt1 = effective_mass(inv_ma, ia, inv_mb, ib, ra, rb, t1);
            sc.kt2 = effective_mass(inv_ma, ia, inv_mb, ib, ra, rb, t2);
            sc.bias = bias_scale * std::max(c.penetration - kSlop, 0.0f);
            sc.contact = &c;
            solver_contacts_.push_back(sc);
        }
        solver_manifolds_.push_back({m.a, m.b, n, t1, t2, std::sqrt(a.friction * b.friction),
                                     first, m.contact_count});
    }

    // Warm-start all active contacts.
    for (const SolverManifold& sm : solver_manifolds_) {
        RigidBody& a = bodies_[sm.a];
        RigidBody& b = bodies_[sm.b];
        const f32 inv_ma = a.inverse_mass();
        const f32 inv_mb = b.inverse_mass();
        const InvInertia& ia = inv_inertia_[sm.a];
        const InvInertia& ib = inv_inertia_[sm.b];
        for (u32 p = 0; p < sm.count; ++p) {
            const SolverContact& sc = solver_contacts_[sm.first + p];
            Contact& c = *sc.contact;
            c.friction_impulse -= sm.normal * math::dot(c.friction_impulse, sm.normal);
            const Vec3 impulse = sm.normal * c.normal_impulse + c.friction_impulse;
            apply(inv_ma, ia, a.velocity, a.angular_velocity, sc.ra, -impulse);
            apply(inv_mb, ib, b.velocity, b.angular_velocity, sc.rb, impulse);
        }
    }

    for (u32 iteration = 0; iteration < iterations_; ++iteration) {
        const bool reverse = (iteration & 1) != 0;
        for (const SolverManifold& sm : solver_manifolds_) {
            RigidBody& a = bodies_[sm.a];
            RigidBody& b = bodies_[sm.b];
            const f32 inv_ma = a.inverse_mass();
            const f32 inv_mb = b.inverse_mass();
            const InvInertia& ia = inv_inertia_[sm.a];
            const InvInertia& ib = inv_inertia_[sm.b];
            const Vec3 n = sm.normal;
            const Vec3 t1 = sm.t1;
            const Vec3 t2 = sm.t2;
            const f32 mu = sm.mu;

            for (u32 p = 0; p < sm.count; ++p) {
                const SolverContact& sc = solver_contacts_[sm.first + (reverse ? sm.count - 1 - p : p)];
                Contact& c = *sc.contact;
                const Vec3 ra = sc.ra;
                const Vec3 rb = sc.rb;

                // Friction, limited by the normal impulse (Coulomb cone).
                Vec3 wanted = c.friction_impulse;
                {
                    const f32 s1 = math::dot(
                        relative(a.velocity, a.angular_velocity, b.velocity, b.angular_velocity, ra, rb), t1);
                    wanted -= t1 * (s1 * sc.kt1);
                    const f32 s2 = math::dot(
                        relative(a.velocity, a.angular_velocity, b.velocity, b.angular_velocity, ra, rb), t2);
                    wanted -= t2 * (s2 * sc.kt2);
                }
                const f32 limit = mu * c.normal_impulse;
                const f32 wanted_sq = wanted.length_sq();
                if (wanted_sq > limit * limit) {
                    const f32 inv_len = 1.0f / std::sqrt(wanted_sq);
                    wanted = wanted * (limit * inv_len);
                }
                const Vec3 friction = wanted - c.friction_impulse;
                c.friction_impulse = wanted;
                apply(inv_ma, ia, a.velocity, a.angular_velocity, ra, -friction);
                apply(inv_mb, ib, b.velocity, b.angular_velocity, rb, friction);

                const f32 k = sc.kn;
                const f32 speed = math::dot(
                    relative(a.velocity, a.angular_velocity, b.velocity, b.angular_velocity, ra, rb),
                    n);
                const f32 total = std::max(c.normal_impulse + (c.target_speed - speed) * k, 0.0f);
                const Vec3 impulse = n * (total - c.normal_impulse);
                c.normal_impulse = total;
                apply(inv_ma, ia, a.velocity, a.angular_velocity, ra, -impulse);
                apply(inv_mb, ib, b.velocity, b.angular_velocity, rb, impulse);

                // Split impulse: push overlapping boxes apart without adding velocity.
                const f32 push_speed = math::dot(
                    relative(push_[sm.a], turn_[sm.a], push_[sm.b], turn_[sm.b], ra, rb), n);
                const f32 pushed = std::max(c.push_impulse + (sc.bias - push_speed) * k, 0.0f);
                const Vec3 correction = n * (pushed - c.push_impulse);
                c.push_impulse = pushed;
                apply(inv_ma, ia, push_[sm.a], turn_[sm.a], ra, -correction);
                apply(inv_mb, ib, push_[sm.b], turn_[sm.b], rb, correction);
            }
        }
    }

    for (u32 i = 0; i < count; ++i) {
        RigidBody& body = bodies_[i];
        if (inactive(i)) continue;
        body.angular_velocity = body.angular_velocity * (1.0f / (1.0f + body.angular_damping * dt));
        body.position += (body.velocity + push_[i]) * dt;
        const Vec3 w = body.angular_velocity + turn_[i];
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
        for (const Manifold& m : manifolds_) {
            if (m.a == i) wake(m.b);
            if (m.b == i) wake(m.a);
        }
    }
}

// Dynamic bodies joined by contacts form an island. Static bodies do not link
// them, so two separate stacks on one floor sleep independently.
void RigidWorld::compute_islands() {
    island_parent_.resize(bodies_.size());
    for (u32 i = 0; i < island_parent_.size(); ++i) island_parent_[i] = i;
    const auto root = [&](u32 i) {
        while (island_parent_[i] != i) i = island_parent_[i] = island_parent_[island_parent_[i]];
        return i;
    };
    for (const Manifold& m : manifolds_) {
        if (bodies_[m.a].mass > 0.0f && bodies_[m.b].mass > 0.0f)
            island_parent_[root(m.a)] = root(m.b);
    }
    for (u32 i = 0; i < island_parent_.size(); ++i) island_parent_[i] = root(i);
}

// One restless member wakes its whole island.
void RigidWorld::wake_islands() {
    island_restless_.assign(bodies_.size(), 0);
    for (u32 i = 0; i < bodies_.size(); ++i)
        if (bodies_[i].mass > 0.0f && !state_[i].sleeping && state_[i].still_for < kSleepDelay)
            island_restless_[island_parent_[i]] = 1;
    for (u32 i = 0; i < bodies_.size(); ++i)
        if (state_[i].sleeping && island_restless_[island_parent_[i]]) wake(i);
}

void RigidWorld::sleep_islands(f32 dt) {
    island_restless_.assign(bodies_.size(), 0);
    island_touching_.assign(bodies_.size(), 0);
    for (const Manifold& m : manifolds_) {
        island_touching_[island_parent_[m.a]] = 1;
        island_touching_[island_parent_[m.b]] = 1;
    }
    for (u32 i = 0; i < bodies_.size(); ++i) {
        const RigidBody& body = bodies_[i];
        State& state = state_[i];
        if (body.mass <= 0.0f || state.sleeping) continue;
        const bool still = body.velocity.length_sq() < kSleepSpeed * kSleepSpeed &&
                           body.angular_velocity.length_sq() < kSleepSpeed * kSleepSpeed;
        state.still_for = still ? state.still_for + dt : 0.0f;
        if (state.still_for < kSleepDelay) island_restless_[island_parent_[i]] = 1;
    }
    const bool weightless = gravity_.length_sq() == 0.0f;
    for (u32 i = 0; i < bodies_.size(); ++i) {
        RigidBody& body = bodies_[i];
        State& state = state_[i];
        // Under gravity only something that is resting on something may sleep.
        if (sleeping_enabled_ && body.mass > 0.0f && !island_restless_[island_parent_[i]] &&
            (weightless || island_touching_[island_parent_[i]])) {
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
    compute_islands();
    wake_islands();
    for (u32 i = 0; i < bodies_.size(); ++i)
        if (!inactive(i)) bodies_[i].velocity += gravity_ * dt;
    solve(dt);
    sleep_islands(dt);
}

} // namespace physics
} // namespace neon
