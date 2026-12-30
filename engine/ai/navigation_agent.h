#pragma once

#include "ai/navigation.h"
#include "ecs/world.h"
#include "jobs/job_system.h"
#include <unordered_map>

namespace neon::ai {

// XY here corresponds to the XZ ground plane of math::Transform.
struct NavigationAgent2D {
    math::Vec2 target{};
    f32 speed = 2, radius = 0.4f;
    f32 arrival_distance = 0.05f, waypoint_distance = 0.02f;
    f32 neighbour_distance = 2, avoidance_weight = 1;
    f32 repath_interval = 0.5f, stuck_seconds = 1;
    bool enabled = true, avoidance = true, apply_motion = true;
    math::Vec2 velocity{};
    bool arrived = false, stuck = false, unreachable = false;
};

enum class NavigationEventKind2D { Arrived, Stuck, Unreachable, Replanned };
struct NavigationEvent2D {
    ecs::Entity entity;
    NavigationEventKind2D kind;
};

struct NavigationOptions2D {
    jobs::JobSystem* jobs = nullptr; // Borrowed. All requests finish before update returns.
    usize requests_per_step = 8;
};

class Navigation2D final : public ecs::System {
public:
    explicit Navigation2D(const NavigationGrid& grid, NavigationOptions2D options = {});
    void set_snapshot(const NavigationGrid& grid);
    void update(ecs::World& world, f32 dt) override;
    const char* name() const override { return "navigation2d"; }
    const std::vector<NavigationEvent2D>& events() const { return events_; }

private:
    struct Entry {
        math::Vec2 target{}, last_position{};
        f32 radius = -1, retry = 0, stalled = 0;
        u64 waiting = 0;
        bool attempted = false;
        NavigationPath path;
        usize next = 0;
    };
    NavigationGridNavigator navigator_;
    NavigationOptions2D options_;
    std::unordered_map<u64, Entry> entries_;
    std::vector<NavigationEvent2D> events_;
    u64 sequence_ = 0;
};

} // namespace neon::ai
