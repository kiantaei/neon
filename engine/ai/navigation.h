// =============================================================================
// NEON Engine - grid A* navigation and crowd steering
// =============================================================================
#pragma once

#include "core/types.h"
#include "core/math/vec.h"

#include <cstddef>
#include <stdexcept>
#include <string>
#include <vector>

namespace neon {
namespace ai {

enum class NavigationCell : u8 {
    Walkable = 0,
    Blocked = 1,
};

struct NavigationGrid {
    usize width = 0;
    usize height = 0;
    f32 cell_size = 1.0f;
    math::Vec3 origin;
    std::vector<NavigationCell> cells;
    // Optional entry costs, at least one per tile. Empty means uniform cost.
    std::vector<u32> costs;
    void set_cost(usize x, usize y, u32 cost);
    bool fits(math::Vec3 position, f32 radius) const;
    bool sweep_clear(math::Vec3 from, math::Vec3 to, f32 radius) const;

    bool valid() const;
    bool in_bounds(usize x, usize y) const;
    bool walkable(usize x, usize y) const;
    void set_cell(usize x, usize y, NavigationCell cell);
    usize index(usize x, usize y) const;
    void resize(usize new_width, usize new_height, f32 new_cell_size = 1.0f,
                const math::Vec3& new_origin = {});
};

struct NavigationPathPoint {
    usize x = 0;
    usize y = 0;
    math::Vec3 position;
};

struct NavigationPath {
    std::vector<NavigationPathPoint> points;
    usize visited_nodes = 0;
    bool found = false;
};

enum class PathCost { Manhattan = 0, Octile = 1 };

struct PathFindingSettings {
    PathCost cost = PathCost::Octile;
    usize maximum_expansions = 0; // Zero means no explicit cap.
    f32 radius = 0;
    bool prevent_corner_clipping = true;
};

class NavigationGridNavigator {
public:
    NavigationGridNavigator() = default;
    explicit NavigationGridNavigator(const NavigationGrid& grid);

    void set_grid(const NavigationGrid& grid);
    const NavigationGrid& grid() const { return grid_; }

    NavigationPath find_path(const math::Vec3& start, const math::Vec3& goal,
                             PathFindingSettings settings = {}) const;
    NavigationPath find_path(usize start_x, usize start_y, usize goal_x, usize goal_y,
                             PathFindingSettings settings = {}) const;

private:
    NavigationGrid grid_;
};

enum class AgentMoveState { Idle, Moving, Blocked };

struct CrowdAgent {
    usize navigation_x = 0;
    usize navigation_y = 0;
    math::Vec3 position;
    math::Vec3 velocity;
    math::Vec3 target;
    f32 radius = 0.4f;
    f32 maximum_speed = 2.0f;
    f32 steering_gain = 1.0f;
    AgentMoveState state = AgentMoveState::Idle;
};

struct CrowdAgentInput {
    math::Vec3 position;
    math::Vec3 velocity;
    math::Vec3 target;
    f32 radius = 0.4f;
    f32 maximum_speed = 2.0f;
    f32 steering_gain = 1.0f;
};

struct CrowdSteeringSettings {
    f32 delta_seconds = 1.0f / 60.0f;
    f32 separation_radius = 1.0f;
    f32 separation_strength = 1.2f;
    f32 maximum_acceleration = 8.0f;
};

struct CrowdStepResult {
    std::vector<CrowdAgent> agents;
    usize collisions_avoided = 0;
};

class CrowdSimulator {
public:
    CrowdSimulator() = default;
    explicit CrowdSimulator(const NavigationGrid& grid);
    void set_grid(const NavigationGrid& grid);
    const NavigationGrid& grid() const { return navigator_.grid(); }

    void add_agent(const CrowdAgentInput& input);
    usize agent_count() const { return agents_.size(); }
    const std::vector<CrowdAgent>& agents() const { return agents_; }
    void clear_agents() { agents_.clear(); }

    CrowdStepResult step(const CrowdSteeringSettings& settings = {});
    void synchronize(const std::vector<CrowdAgent>& agents);

private:
    NavigationGridNavigator navigator_;
    std::vector<CrowdAgent> agents_;
};

usize world_to_grid(const math::Vec3& world, const NavigationGrid& grid);
math::Vec3 grid_to_world(usize x, usize y, const NavigationGrid& grid);

} // namespace ai
} // namespace neon
