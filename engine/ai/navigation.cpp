#include "ai/navigation.h"

#include "core/math/vec.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>
#include <stdexcept>

namespace neon {
namespace ai {
namespace {

constexpr f32 kEpsilon = 1.0e-6f;
constexpr f32 kSqrtTwo = 1.4142135623730951f;

f32 length_squared(const math::Vec3& value) {
    return value.length_sq();
}

bool finite_vector(const math::Vec3& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

math::Vec3 normalized_or_zero(const math::Vec3& value) {
    const f32 squared = length_squared(value);
    if (!std::isfinite(squared) || squared <= kEpsilon * kEpsilon) return {};
    return value / std::sqrt(squared);
}

f32 octile_distance(usize from_x, usize from_y, usize to_x, usize to_y) {
    const f32 dx = std::abs(static_cast<f32>(to_x) - static_cast<f32>(from_x));
    const f32 dy = std::abs(static_cast<f32>(to_y) - static_cast<f32>(from_y));
    return dx + dy + (kSqrtTwo - 2.0f) * std::min(dx, dy);
}

bool world_cell(const math::Vec3& world, const NavigationGrid& grid, usize& x, usize& y) {
    if (!grid.valid() || !finite_vector(world)) return false;
    const math::Vec3 relative = world - grid.origin;
    const f64 gx = std::floor(static_cast<f64>(relative.x) / grid.cell_size);
    const f64 gy = std::floor(static_cast<f64>(relative.z) / grid.cell_size);
    if (gx < 0.0 || gy < 0.0 || gx >= static_cast<f64>(grid.width) ||
        gy >= static_cast<f64>(grid.height)) return false;
    x = static_cast<usize>(gx);
    y = static_cast<usize>(gy);
    return true;
}

bool circle_intersects_cell(const math::Vec3& position, f32 radius, usize x, usize y,
                            const NavigationGrid& grid) {
    const f32 min_x = grid.origin.x + static_cast<f32>(x) * grid.cell_size;
    const f32 min_z = grid.origin.z + static_cast<f32>(y) * grid.cell_size;
    const f32 max_x = min_x + grid.cell_size;
    const f32 max_z = min_z + grid.cell_size;
    const f32 closest_x = std::clamp(position.x, min_x, max_x);
    const f32 closest_z = std::clamp(position.z, min_z, max_z);
    const f32 dx = position.x - closest_x;
    const f32 dz = position.z - closest_z;
    return dx * dx + dz * dz < radius * radius;
}

bool position_is_walkable(const math::Vec3& position, f32 radius, const NavigationGrid& grid) {
    if (!grid.valid() || !std::isfinite(radius) || radius < 0.0f || !finite_vector(position)) return false;
    usize center_x = 0;
    usize center_y = 0;
    if (!world_cell(position, grid, center_x, center_y)) return false;
    if (radius == 0.0f) return grid.walkable(center_x, center_y);

    // Keep the complete agent circle inside the grid. Doing this before
    // converting coordinates to integers also avoids out-of-range casts for
    // extreme caller-provided radii.
    const f64 grid_width = static_cast<f64>(grid.width) * grid.cell_size;
    const f64 grid_height = static_cast<f64>(grid.height) * grid.cell_size;
    if (static_cast<f64>(position.x) - radius < static_cast<f64>(grid.origin.x) ||
        static_cast<f64>(position.x) + radius > static_cast<f64>(grid.origin.x) + grid_width ||
        static_cast<f64>(position.z) - radius < static_cast<f64>(grid.origin.z) ||
        static_cast<f64>(position.z) + radius > static_cast<f64>(grid.origin.z) + grid_height)
        return false;

    // A tangent to the maximum boundary maps to the first cell past the
    // grid. The geometric check above already rejects circles extending
    // outside it, so only scan valid cells.
    const auto to_cell = [&](f64 world, f32 origin, usize extent) {
        const f64 cell = std::floor((world - origin) / grid.cell_size);
        return static_cast<std::ptrdiff_t>(
            std::clamp(cell, 0.0, static_cast<f64>(extent - 1)));
    };
    const std::ptrdiff_t min_x = to_cell(static_cast<f64>(position.x) - radius, grid.origin.x, grid.width);
    const std::ptrdiff_t max_x = to_cell(static_cast<f64>(position.x) + radius, grid.origin.x, grid.width);
    const std::ptrdiff_t min_y = to_cell(static_cast<f64>(position.z) - radius, grid.origin.z, grid.height);
    const std::ptrdiff_t max_y = to_cell(static_cast<f64>(position.z) + radius, grid.origin.z, grid.height);
    for (std::ptrdiff_t y = min_y; y <= max_y; ++y) {
        for (std::ptrdiff_t x = min_x; x <= max_x; ++x) {
            if (x < 0 || y < 0 || x >= static_cast<std::ptrdiff_t>(grid.width) ||
                y >= static_cast<std::ptrdiff_t>(grid.height)) return false;
            const usize ux = static_cast<usize>(x);
            const usize uy = static_cast<usize>(y);
            if (!grid.walkable(ux, uy) &&
                circle_intersects_cell(position, radius, ux, uy, grid)) return false;
        }
    }
    return true;
}

bool segment_is_walkable(const math::Vec3& start, const math::Vec3& end, f32 radius,
                         const NavigationGrid& grid) {
    if (!position_is_walkable(start, radius, grid) || !position_is_walkable(end, radius, grid))
        return false;
    // A swept circle intersects a cell if the segment enters the cell or
    // passes within its radius of a corner. Endpoint clearance was checked above.
    const auto cell = [&](f32 value, f32 origin, usize extent) {
        const double index = std::floor((static_cast<double>(value) - origin) / grid.cell_size);
        return static_cast<usize>(std::clamp(index, 0.0, static_cast<double>(extent - 1)));
    };
    const usize x0 = cell(std::min(start.x, end.x) - radius, grid.origin.x, grid.width);
    const usize x1 = cell(std::max(start.x, end.x) + radius, grid.origin.x, grid.width);
    const usize y0 = cell(std::min(start.z, end.z) - radius, grid.origin.z, grid.height);
    const usize y1 = cell(std::max(start.z, end.z) + radius, grid.origin.z, grid.height);
    const math::Vec2 delta{end.x - start.x, end.z - start.z};
    const f32 length_sq = math::dot(delta, delta);
    if (length_sq == 0) return true;
    for (usize y = y0; y <= y1; ++y) {
        for (usize x = x0; x <= x1; ++x) {
            if (grid.walkable(x, y)) continue;
            const math::Vec2 lo{grid.origin.x + static_cast<f32>(x) * grid.cell_size - start.x,
                                grid.origin.z + static_cast<f32>(y) * grid.cell_size - start.z};
            const auto hi = lo + math::Vec2(grid.cell_size);
            f32 enter = 0, leave = 1;
            for (int axis = 0; axis < 2; ++axis) {
                if (delta[axis] == 0) {
                    if (lo[axis] > 0 || hi[axis] < 0) enter = 2;
                    continue;
                }
                const f32 a = lo[axis] / delta[axis], b = hi[axis] / delta[axis];
                enter = std::max(enter, std::min(a, b));
                leave = std::min(leave, std::max(a, b));
            }
            if (enter <= leave) return false;
            for (const auto corner : {lo, hi, math::Vec2{lo.x, hi.y}, math::Vec2{hi.x, lo.y}}) {
                const f32 t = std::clamp(math::dot(corner, delta) / length_sq, 0.0f, 1.0f);
                const auto gap = corner - delta * t;
                if (math::dot(gap, gap) < radius * radius) return false;
            }
        }
    }
    return true;
}

struct QueueItem {
    f32 priority = 0.0f;
    f32 cost = 0.0f;
    usize index = 0;
};

struct QueueCompare {
    bool operator()(const QueueItem& left, const QueueItem& right) const {
        if (left.priority != right.priority) return left.priority > right.priority;
        return left.index > right.index;
    }
};

// Reusable per-thread A* scratch storage avoids 3 full-grid heap allocations and
// zero-fills on every query while keeping find_path() const and thread-safe.
// Bounded to 262,144 cells (~4 MB max) so one-off huge grids do not stay pinned on 8 GB RAM systems.
constexpr usize kMaxCachedAStarCells = 262144;
struct AStarScratch {
    std::vector<f32> costs;
    std::vector<usize> parents;
    std::vector<u32> cost_stamp;
    std::vector<u32> closed_stamp;
    std::vector<QueueItem> heap;
    std::vector<NavigationPathPoint> reversed;
    u32 stamp = 0;

    u32 prepare(usize cells) {
        if (cost_stamp.size() < cells) {
            costs.resize(cells);
            parents.resize(cells);
            cost_stamp.assign(cells, 0);
            closed_stamp.assign(cells, 0);
            stamp = 1;
        } else {
            ++stamp;
            if (stamp == 0) {
                std::fill(cost_stamp.begin(), cost_stamp.end(), 0);
                std::fill(closed_stamp.begin(), closed_stamp.end(), 0);
                stamp = 1;
            }
        }
        heap.clear();
        reversed.clear();
        return stamp;
    }

    void trim_if_huge() {
        if (cost_stamp.size() > kMaxCachedAStarCells) {
            std::vector<f32>().swap(costs);
            std::vector<usize>().swap(parents);
            std::vector<u32>().swap(cost_stamp);
            std::vector<u32>().swap(closed_stamp);
            std::vector<QueueItem>().swap(heap);
            std::vector<NavigationPathPoint>().swap(reversed);
            stamp = 0;
        }
    }
};

} // namespace

usize NavigationGrid::index(usize x, usize y) const {
    if (!in_bounds(x, y)) throw std::out_of_range("navigation cell is out of bounds");
    const usize cell_index = y * width + x;
    if (cell_index >= cells.size()) throw std::out_of_range("navigation cell storage is not allocated");
    return cell_index;
}

bool NavigationGrid::valid() const {
    return width > 0 && height > 0 && width <= std::numeric_limits<usize>::max() / height &&
           std::isfinite(cell_size) && cell_size > 0.0f && finite_vector(origin) &&
           cells.size() == width * height && (costs.empty() || costs.size() == cells.size());
}

bool NavigationGrid::in_bounds(usize x, usize y) const {
    return x < width && y < height;
}

bool NavigationGrid::walkable(usize x, usize y) const {
    if (!in_bounds(x, y)) return false;
    const usize cell_index = y * width + x;
    return cell_index < cells.size() && cells[cell_index] == NavigationCell::Walkable;
}

void NavigationGrid::set_cell(usize x, usize y, NavigationCell cell) {
    if (cell != NavigationCell::Walkable && cell != NavigationCell::Blocked)
        throw std::invalid_argument("invalid navigation cell value");
    cells[index(x, y)] = cell;
}

void NavigationGrid::resize(usize new_width, usize new_height, f32 new_cell_size,
                            const math::Vec3& new_origin) {
    if (new_width == 0 || new_height == 0 ||
        new_width > std::numeric_limits<usize>::max() / new_height ||
        !std::isfinite(new_cell_size) || new_cell_size <= 0.0f || !finite_vector(new_origin))
        throw std::invalid_argument("invalid navigation grid dimensions");
    width = new_width;
    height = new_height;
    cell_size = new_cell_size;
    origin = new_origin;
    cells.assign(width * height, NavigationCell::Walkable);
    costs.clear();
}

void NavigationGrid::set_cost(usize x, usize y, u32 cost) {
    const auto cell = index(x, y);
    if (!cost) throw std::invalid_argument("navigation costs must be positive");
    if (costs.empty()) costs.assign(cells.size(), 1);
    costs[cell] = cost;
}

bool NavigationGrid::fits(math::Vec3 position, f32 radius) const {
    return position_is_walkable(position, radius, *this);
}

bool NavigationGrid::sweep_clear(math::Vec3 from, math::Vec3 to, f32 radius) const {
    return segment_is_walkable(from, to, radius, *this);
}

NavigationGridNavigator::NavigationGridNavigator(const NavigationGrid& grid) : grid_(grid) {
    if (!grid_.valid()) throw std::invalid_argument("navigation grid is invalid");
}

void NavigationGridNavigator::set_grid(const NavigationGrid& grid) {
    if (!grid.valid()) throw std::invalid_argument("navigation grid is invalid");
    grid_ = grid;
}

NavigationPath NavigationGridNavigator::find_path(const math::Vec3& start,
                                                  const math::Vec3& goal,
                                                  PathFindingSettings settings) const {
    if (!grid_.valid()) throw std::runtime_error("navigation grid is invalid");
    if (!finite_vector(start) || !finite_vector(goal))
        throw std::invalid_argument("path endpoints must be finite");
    usize start_x = 0;
    usize start_y = 0;
    usize goal_x = 0;
    usize goal_y = 0;
    if (!world_cell(start, grid_, start_x, start_y) || !world_cell(goal, grid_, goal_x, goal_y))
        return {};
    return find_path(start_x, start_y, goal_x, goal_y, settings);
}

NavigationPath NavigationGridNavigator::find_path(usize start_x, usize start_y,
                                                  usize goal_x, usize goal_y,
                                                  PathFindingSettings settings) const {
    NavigationPath path;
    if (!grid_.valid()) throw std::runtime_error("navigation grid is invalid");
    if (settings.cost != PathCost::Manhattan && settings.cost != PathCost::Octile)
        throw std::invalid_argument("invalid path cost mode");
    if (!std::isfinite(settings.radius) || settings.radius < 0) return path;
    if (!grid_.walkable(start_x, start_y) || !grid_.walkable(goal_x, goal_y)) return path;

    if (settings.radius > 0 &&
        (!grid_.fits(grid_to_world(start_x, start_y, grid_), settings.radius) ||
         !grid_.fits(grid_to_world(goal_x, goal_y, grid_), settings.radius))) return path;
    const usize start_index = grid_.index(start_x, start_y);
    const usize goal_index = grid_.index(goal_x, goal_y);
    const usize cell_count = grid_.cells.size();
    thread_local AStarScratch scratch;
    const u32 stamp = scratch.prepare(cell_count);
    struct TrimGuard {
        AStarScratch& s;
        ~TrimGuard() { s.trim_if_huge(); }
    } guard{scratch};
    auto& costs = scratch.costs;
    auto& parents = scratch.parents;
    auto& cost_stamp = scratch.cost_stamp;
    auto& closed_stamp = scratch.closed_stamp;
    auto& heap = scratch.heap;
    const QueueCompare cmp{};
    const auto push_heap = [&](const QueueItem& item) {
        heap.push_back(item);
        std::push_heap(heap.begin(), heap.end(), cmp);
    };
    const auto pop_heap = [&]() -> QueueItem {
        std::pop_heap(heap.begin(), heap.end(), cmp);
        const QueueItem item = heap.back();
        heap.pop_back();
        return item;
    };
    const auto heuristic = [&](usize cell) {
        const usize x = cell % grid_.width;
        const usize y = cell / grid_.width;
        if (settings.cost == PathCost::Manhattan) {
            return static_cast<f32>(std::abs(static_cast<std::ptrdiff_t>(x) - static_cast<std::ptrdiff_t>(goal_x)) +
                                    std::abs(static_cast<std::ptrdiff_t>(y) - static_cast<std::ptrdiff_t>(goal_y)));
        }
        return octile_distance(x, y, goal_x, goal_y);
    };
    costs[start_index] = 0.0f;
    cost_stamp[start_index] = stamp;
    parents[start_index] = cell_count;
    push_heap({heuristic(start_index), 0.0f, start_index});

    constexpr std::ptrdiff_t directions[8][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1},
                                        {-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    while (!heap.empty()) {
        const QueueItem current = pop_heap();
        if (closed_stamp[current.index] == stamp || current.cost != costs[current.index]) continue;
        closed_stamp[current.index] = stamp;
        ++path.visited_nodes;
        if (settings.maximum_expansions != 0 && path.visited_nodes > settings.maximum_expansions) {
            path.found = false;
            path.points.clear();
            return path;
        }
        if (current.index == goal_index) {
            path.found = true;
            auto& reversed = scratch.reversed;
            reversed.clear();
            usize cursor = goal_index;
            while (true) {
                const usize x = cursor % grid_.width;
                const usize y = cursor / grid_.width;
                reversed.push_back({x, y, grid_to_world(x, y, grid_)});
                if (cursor == start_index) break;
                cursor = parents[cursor];
                if (cursor == cell_count) {
                    path.found = false;
                    reversed.clear();
                    break;
                }
            }
            path.points.assign(reversed.rbegin(), reversed.rend());
            return path;
        }

        const std::ptrdiff_t x = static_cast<std::ptrdiff_t>(current.index % grid_.width);
        const std::ptrdiff_t y = static_cast<std::ptrdiff_t>(current.index / grid_.width);
        const usize direction_count = settings.cost == PathCost::Manhattan ? 4 : 8;
        for (usize direction_index = 0; direction_index < direction_count; ++direction_index) {
            const std::ptrdiff_t dx = directions[direction_index][0];
            const std::ptrdiff_t dy = directions[direction_index][1];
            const std::ptrdiff_t next_x = x + dx;
            const std::ptrdiff_t next_y = y + dy;
            if (next_x < 0 || next_y < 0 || next_x >= static_cast<std::ptrdiff_t>(grid_.width) ||
                next_y >= static_cast<std::ptrdiff_t>(grid_.height)) continue;
            const usize nx = static_cast<usize>(next_x);
            const usize ny = static_cast<usize>(next_y);
            if (!grid_.walkable(nx, ny)) continue;
            if (settings.prevent_corner_clipping && dx != 0 && dy != 0 &&
                (!grid_.walkable(static_cast<usize>(x + dx), static_cast<usize>(y)) ||
                 !grid_.walkable(static_cast<usize>(x), static_cast<usize>(y + dy))))
                continue;
            const usize neighbor = grid_.index(nx, ny);
            if (closed_stamp[neighbor] == stamp) continue;
            const f32 step_cost = dx != 0 && dy != 0 ? kSqrtTwo : 1.0f;
            if (settings.radius > 0 &&
                !grid_.sweep_clear(grid_to_world(static_cast<usize>(x), static_cast<usize>(y), grid_),
                                   grid_to_world(nx, ny, grid_), settings.radius)) continue;
            const u32 weight = grid_.costs.empty() ? 1 : std::max(1u, grid_.costs[neighbor]);
            const f32 candidate = costs[current.index] + step_cost * static_cast<f32>(weight);
            if (cost_stamp[neighbor] != stamp || candidate < costs[neighbor]) {
                costs[neighbor] = candidate;
                cost_stamp[neighbor] = stamp;
                parents[neighbor] = current.index;
                push_heap({candidate + heuristic(neighbor), candidate, neighbor});
            }
        }
    }
    return path;
}

usize world_to_grid(const math::Vec3& world, const NavigationGrid& grid) {
    usize x = 0;
    usize y = 0;
    if (!world_cell(world, grid, x, y)) throw std::out_of_range("world position is outside the navigation grid");
    return grid.index(x, y);
}

math::Vec3 grid_to_world(usize x, usize y, const NavigationGrid& grid) {
    if (!grid.in_bounds(x, y)) throw std::out_of_range("grid cell is outside navigation grid");
    return grid.origin + math::Vec3((static_cast<f32>(x) + 0.5f) * grid.cell_size, 0.0f,
                                    (static_cast<f32>(y) + 0.5f) * grid.cell_size);
}

CrowdSimulator::CrowdSimulator(const NavigationGrid& grid) : navigator_(grid) {}

void CrowdSimulator::set_grid(const NavigationGrid& grid) {
    navigator_.set_grid(grid);
}

void CrowdSimulator::add_agent(const CrowdAgentInput& input) {
    if (!finite_vector(input.position) || !finite_vector(input.velocity) || !finite_vector(input.target) ||
        !std::isfinite(input.radius) || input.radius < 0.0f || !std::isfinite(input.maximum_speed) ||
        input.maximum_speed < 0.0f || !std::isfinite(input.steering_gain) || input.steering_gain < 0.0f)
        throw std::invalid_argument("invalid crowd agent input");
    usize x = 0;
    usize y = 0;
    if (!world_cell(input.position, navigator_.grid(), x, y) || !navigator_.grid().walkable(x, y))
        throw std::invalid_argument("crowd agent starts outside a walkable navigation cell");
    if (!position_is_walkable(input.position, input.radius, navigator_.grid()))
        throw std::invalid_argument("crowd agent overlaps a blocked navigation cell");
    agents_.push_back({x, y, input.position, input.velocity, input.target, input.radius,
                       input.maximum_speed, input.steering_gain, AgentMoveState::Idle});
}

CrowdStepResult CrowdSimulator::step(const CrowdSteeringSettings& settings) {
    if (!navigator_.grid().valid() || !std::isfinite(settings.delta_seconds) || settings.delta_seconds <= 0.0f ||
        !std::isfinite(settings.separation_radius) || settings.separation_radius <= 0.0f ||
        !std::isfinite(settings.separation_strength) || settings.separation_strength < 0.0f ||
        !std::isfinite(settings.maximum_acceleration) || settings.maximum_acceleration < 0.0f)
        throw std::invalid_argument("invalid crowd steering settings");

    CrowdStepResult result;
    result.agents = agents_;
    for (usize i = 0; i < agents_.size(); ++i) {
        CrowdAgent& agent = result.agents[i];
        const math::Vec3 to_target = agent.target - agent.position;
        const f32 target_distance = std::sqrt(std::max(0.0f, length_squared(to_target)));
        const f32 arrival_radius = std::max(0.05f, agent.radius);
        bool blocked = false;
        if (target_distance <= arrival_radius || agent.maximum_speed == 0.0f || agent.steering_gain == 0.0f) {
            agent.velocity = {};
            agent.state = AgentMoveState::Idle;
            continue;
        }

        const f32 arrival_speed = std::min(agent.maximum_speed, target_distance / settings.delta_seconds);
        math::Vec3 desired = normalized_or_zero(to_target) * arrival_speed;
        math::Vec3 separation;
        const f32 sep_radius_sq = settings.separation_radius * settings.separation_radius;
        for (usize j = 0; j < result.agents.size(); ++j) {
            if (i == j) continue;
            math::Vec3 offset = agent.position - result.agents[j].position;
            f32 distance_squared = length_squared(offset);
            if (distance_squared >= sep_radius_sq) continue;
            if (distance_squared <= kEpsilon * kEpsilon) {
                offset = i < j ? math::Vec3(-1.0f, 0.0f, 0.0f) : math::Vec3(1.0f, 0.0f, 0.0f);
                separation += offset;
                ++result.collisions_avoided;
            } else {
                const f32 distance = std::sqrt(distance_squared);
                const f32 weight = (settings.separation_radius - distance) / settings.separation_radius;
                separation += normalized_or_zero(offset) * weight;
                ++result.collisions_avoided;
            }
        }
        desired += separation * settings.separation_strength * agent.maximum_speed;
        if (desired.length() > agent.maximum_speed) desired = normalized_or_zero(desired) * agent.maximum_speed;
        desired *= agent.steering_gain;
        if (desired.length() > agent.maximum_speed) desired = normalized_or_zero(desired) * agent.maximum_speed;

        math::Vec3 acceleration = desired - agent.velocity;
        if (acceleration.length() > settings.maximum_acceleration)
            acceleration = normalized_or_zero(acceleration) * settings.maximum_acceleration;
        agent.velocity += acceleration * settings.delta_seconds;
        if (agent.velocity.length() > agent.maximum_speed)
            agent.velocity = normalized_or_zero(agent.velocity) * agent.maximum_speed;

        const math::Vec3 old_position = agent.position;
        math::Vec3 candidate = old_position;
        candidate.x += agent.velocity.x * settings.delta_seconds;
        if (segment_is_walkable(old_position, candidate, agent.radius, navigator_.grid())) {
            agent.position = candidate;
        } else {
            agent.velocity.x = 0.0f;
            blocked = true;
        }
        candidate = agent.position;
        candidate.z += agent.velocity.z * settings.delta_seconds;
        if (segment_is_walkable(agent.position, candidate, agent.radius, navigator_.grid())) {
            agent.position = candidate;
        } else {
            agent.velocity.z = 0.0f;
            blocked = true;
        }
        if (agent.position == old_position && length_squared(agent.velocity) <= kEpsilon * kEpsilon)
            agent.velocity = {};
        usize next_x = agent.navigation_x;
        usize next_y = agent.navigation_y;
        if (!world_cell(agent.position, navigator_.grid(), next_x, next_y) ||
            !navigator_.grid().walkable(next_x, next_y)) {
            agent.velocity = {};
            blocked = true;
        } else {
            agent.navigation_x = next_x;
            agent.navigation_y = next_y;
        }
        agent.state = blocked ? AgentMoveState::Blocked :
                      (length_squared(agent.velocity) > kEpsilon * kEpsilon ? AgentMoveState::Moving
                                                                          : AgentMoveState::Idle);
    }
    agents_ = result.agents;
    return result;
}

void CrowdSimulator::synchronize(const std::vector<CrowdAgent>& agents) {
    for (const auto& agent : agents) {
        if (agent.navigation_x >= navigator_.grid().width || agent.navigation_y >= navigator_.grid().height ||
            !navigator_.grid().walkable(agent.navigation_x, agent.navigation_y) ||
            !finite_vector(agent.position) || !finite_vector(agent.velocity) || !finite_vector(agent.target) ||
            !std::isfinite(agent.radius) || agent.radius < 0.0f || !std::isfinite(agent.maximum_speed) ||
            agent.maximum_speed < 0.0f || !std::isfinite(agent.steering_gain) || agent.steering_gain < 0.0f)
            throw std::invalid_argument("invalid synchronized crowd agent");
        usize x = 0;
        usize y = 0;
        if (!world_cell(agent.position, navigator_.grid(), x, y) || x != agent.navigation_x ||
            y != agent.navigation_y || !position_is_walkable(agent.position, agent.radius, navigator_.grid()))
            throw std::invalid_argument("synchronized crowd agent is outside its walkable cell");
    }
    agents_ = agents;
}

} // namespace ai
} // namespace neon
