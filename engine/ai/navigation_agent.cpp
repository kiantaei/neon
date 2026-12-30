#include "ai/navigation_agent.h"
#include "core/math/transform.h"
#include <algorithm>
#include <cmath>

namespace neon::ai {
namespace {
math::Vec2 plane(math::Vec3 p) { return {p.x, p.z}; }
math::Vec3 point(math::Vec2 p) { return {p.x, 0, p.y}; }
f32 length_sq(math::Vec2 p) { return p.x * p.x + p.y * p.y; }
f32 length(math::Vec2 p) { return std::sqrt(length_sq(p)); }
}

Navigation2D::Navigation2D(const NavigationGrid& grid, NavigationOptions2D options)
    : navigator_(grid), options_(options) {}

void Navigation2D::set_snapshot(const NavigationGrid& grid) {
    navigator_.set_grid(grid);
    entries_.clear();
}

void Navigation2D::update(ecs::World& world, f32 dt) {
    events_.clear();
    if (!std::isfinite(dt) || dt <= 0) return;
    const auto& grid = navigator_.grid();
    struct Agent {
        ecs::Entity entity;
        NavigationAgent2D& settings;
        math::Transform& pose;
        math::Vec2 position;
        Entry& state;
    };
    std::vector<Agent> agents;
    std::erase_if(entries_, [&](const auto& pair) {
        const auto entity = ecs::Entity{static_cast<u32>(pair.first), static_cast<u32>(pair.first >> 32)};
        return !world.has_component<NavigationAgent2D>(entity) ||
               !world.has_component<math::Transform>(entity) ||
               !world.get_component<NavigationAgent2D>(entity).enabled;
    });
    world.view<NavigationAgent2D, math::Transform>([&](ecs::Entity id, auto& agent, auto& pose) {
        agent.velocity = {};
        if (!agent.enabled) {
            agent.arrived = agent.stuck = agent.unreachable = false;
            return;
        }
        agents.push_back({id, agent, pose, plane(pose.position), entries_[id.value]});
    });

    std::vector<Agent*> requests;
    for (auto& item : agents) {
        auto& a = item.settings;
        auto& state = item.state;
        if (state.target != a.target || state.radius != a.radius) {
            state = {};
            state.target = a.target;
            state.radius = a.radius;
            state.last_position = item.position;
            a.arrived = a.stuck = a.unreachable = false;
        }
        state.retry -= dt;
        if (length(a.target - item.position) <= std::max(0.0f, a.arrival_distance) &&
            grid.sweep_clear(point(item.position), point(a.target), a.radius)) continue;
        // Keep a usable route while moving. Replanning from the same cell
        // every interval can send a slow agent back to its starting center.
        if (state.retry <= 0 && (!state.path.found || a.stuck)) {
            if (!state.waiting) state.waiting = ++sequence_;
            requests.push_back(&item);
        }
    }
    std::sort(requests.begin(), requests.end(), [](const Agent* a, const Agent* b) {
        return a->state.waiting < b->state.waiting;
    });
    requests.resize(std::min(requests.size(), options_.requests_per_step));
    const auto solve = [&](usize index) {
        auto& item = *requests[index];
        auto& state = item.state;
        state.path = {};
        state.next = 0;
        if (!grid.fits(point(item.position), state.radius) || !grid.fits(point(state.target), state.radius))
            return;
        PathFindingSettings settings;
        settings.radius = state.radius;
        state.path = navigator_.find_path(point(item.position), point(state.target), settings);
        if (!state.path.found) return;
        auto& points = state.path.points;
        if (!grid.sweep_clear(point(item.position), points.front().position, state.radius) ||
            !grid.sweep_clear(points.back().position, point(state.target), state.radius))
            state.path = {};
    };
    if (options_.jobs) options_.jobs->parallel_for(requests.size(), solve);
    else for (usize i = 0; i < requests.size(); ++i) solve(i);
    for (auto* item : requests) {
        auto& state = item->state;
        state.retry = std::max(0.0f, item->settings.repath_interval);
        state.waiting = 0;
        state.attempted = true;
        if (state.path.found) events_.push_back({item->entity, NavigationEventKind2D::Replanned});
    }

    for (auto& item : agents) {
        auto& a = item.settings;
        auto& state = item.state;
        const auto raise = [&](bool& flag, bool value, NavigationEventKind2D kind) {
            if (value && !flag) events_.push_back({item.entity, kind});
            flag = value;
        };
        const auto clear = [&](math::Vec2 destination) {
            return grid.sweep_clear(point(item.position), point(destination), a.radius);
        };
        const auto arrived = [&](math::Vec2 position) {
            return length(a.target - position) <= std::max(0.0f, a.arrival_distance) &&
                   grid.sweep_clear(point(position), point(a.target), a.radius);
        };
        raise(a.arrived, arrived(item.position), NavigationEventKind2D::Arrived);
        raise(a.unreachable, !a.arrived && !state.path.found && state.attempted,
              NavigationEventKind2D::Unreachable);
        if (a.arrived || !state.path.found || !std::isfinite(a.speed) || a.speed <= 0) {
            state.stalled = 0;
            a.stuck = false;
            continue;
        }
        const auto& points = state.path.points;
        while (state.next < points.size()) {
            const auto waypoint = plane(points[state.next].position);
            const auto following = state.next + 1 < points.size() ? plane(points[state.next + 1].position) : a.target;
            if (length(waypoint - item.position) > std::max(0.0001f, a.waypoint_distance) ||
                !clear(following)) break;
            ++state.next;
        }
        const auto waypoint = state.next < points.size() ? plane(points[state.next].position) : a.target;
        const auto delta = waypoint - item.position;
        const f32 distance = length(delta);
        math::Vec2 desired = distance > 0 ? delta / distance : math::Vec2{};
        auto direction = desired;
        if (a.avoidance) {
            for (const auto& other : agents) {
                if (other.entity == item.entity) continue;
                const auto away = item.position - other.position;
                const f32 range = std::min(a.neighbour_distance, a.radius + other.settings.radius + a.speed * dt);
                if (range <= 0.0f) continue;
                const f32 gap_sq = length_sq(away);
                if (gap_sq >= range * range) continue;
                const f32 gap = std::sqrt(gap_sq);
                if (gap >= range) continue;
                const auto normal = gap > 0 ? away / gap : math::Vec2{item.entity.value < other.entity.value ? -1.f : 1.f, 0};
                const f32 strength = a.avoidance_weight * (1 - gap / range);
                direction += normal * strength;
                if (math::dot(desired, normal) < -0.5f)
                    direction += math::Vec2{-normal.y, normal.x} * strength;
            }
        }
        const f32 stride = std::min(distance, a.speed * dt);
        const f32 magnitude = length(direction);
        auto motion = magnitude > 0 ? direction * (stride / magnitude) : math::Vec2{};
        if (!clear(item.position + motion)) motion = desired * stride;
        if (!clear(item.position + motion)) motion = {};
        a.velocity = motion / dt;
        if (a.apply_motion) {
            item.pose.position += point(motion);
            raise(a.arrived, arrived(plane(item.pose.position)), NavigationEventKind2D::Arrived);
        }
        const auto current = plane(item.pose.position);
        state.stalled = length(current - state.last_position) > 0.00001f ? 0 : state.stalled + dt;
        state.last_position = current;
        raise(a.stuck, !a.arrived && state.stalled >= std::max(0.0f, a.stuck_seconds),
              NavigationEventKind2D::Stuck);
        if (a.stuck) state.retry = 0;
        if (a.arrived) {
            state.path = {};
            state.retry = 0;
            state.waiting = 0;
        }
    }
}

} // namespace neon::ai
