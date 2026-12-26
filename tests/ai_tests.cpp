#include "catch_amalgamated.hpp"

#include "ai/behavior_tree.h"
#include "ai/navigation.h"
#include "ai/hex_navigation.h"
#include "ai/navigation_agent.h"
#include "core/math/transform.h"

#include <cmath>

TEST_CASE("behavior blackboard and control flow execute real callbacks", "[ai]") {
    neon::ai::Blackboard blackboard;
    blackboard.set("health", 25.0f);
    blackboard.set("name", "guard");
    blackboard.set("alerted", true);
    REQUIRE(blackboard.get_number("health") == Catch::Approx(25.0f));
    REQUIRE(blackboard.get_string("name") == "guard");
    REQUIRE(blackboard.get_bool("alerted"));
    REQUIRE(blackboard.get_number("missing", 7.0f) == Catch::Approx(7.0f));
    blackboard.set("health", false);
    REQUIRE(blackboard.get_number("health", 3.0f) == Catch::Approx(3.0f));
    blackboard.erase("name");
    REQUIRE_FALSE(blackboard.contains("name"));

    int actions = 0;
    std::vector<neon::ai::NodePtr> sequence_children;
    sequence_children.push_back(std::make_unique<neon::ai::Condition>(
        [&](neon::ai::Blackboard& board) { return board.get_bool("alerted"); }));
    sequence_children.push_back(std::make_unique<neon::ai::Action>(
        [&](neon::ai::Blackboard&) { ++actions; return neon::ai::NodeStatus::Success; }));
    neon::ai::BehaviorTree tree(std::make_unique<neon::ai::Sequence>(std::move(sequence_children)));
    REQUIRE(tree.tick(blackboard) == neon::ai::NodeStatus::Success);
    REQUIRE(actions == 1);

    std::vector<neon::ai::NodePtr> selector_children;
    selector_children.push_back(std::make_unique<neon::ai::Condition>(
        [](neon::ai::Blackboard&) { return false; }));
    selector_children.push_back(std::make_unique<neon::ai::Inverter>(
        std::make_unique<neon::ai::Condition>([](neon::ai::Blackboard&) { return true; })));
    neon::ai::Selector selector(std::move(selector_children));
    REQUIRE(selector.tick(blackboard) == neon::ai::NodeStatus::Failure);

    neon::ai::BehaviorTree running_tree(std::make_unique<neon::ai::Action>(
        [](neon::ai::Blackboard&) { return neon::ai::NodeStatus::Running; }));
    REQUIRE(running_tree.tick(blackboard) == neon::ai::NodeStatus::Running);
    blackboard.clear();
    REQUIRE_FALSE(blackboard.contains("health"));
}

TEST_CASE("A star routes around blocked cells and respects movement costs", "[ai]") {
    neon::ai::NavigationGrid grid;
    grid.resize(5, 5, 1.0f, neon::math::Vec3(10.0f, 0.0f, 20.0f));
    for (neon::usize y = 0; y < 4; ++y) grid.set_cell(2, y, neon::ai::NavigationCell::Blocked);
    neon::ai::NavigationGridNavigator navigator(grid);
    const auto path = navigator.find_path(0, 0, 4, 0);
    REQUIRE(path.found);
    REQUIRE(path.points.size() > 5);
    REQUIRE(path.visited_nodes > 0);
    REQUIRE(path.points.front().x == 0);
    REQUIRE(path.points.front().y == 0);
    REQUIRE(path.points.back().x == 4);
    REQUIRE(path.points.back().y == 0);
    for (const auto& point : path.points) REQUIRE(grid.walkable(point.x, point.y));

    const auto world_path = navigator.find_path(neon::ai::grid_to_world(0, 0, grid),
                                                neon::ai::grid_to_world(4, 0, grid));
    REQUIRE(world_path.found);
    REQUIRE(world_path.points.size() == path.points.size());
    REQUIRE(neon::ai::world_to_grid(neon::ai::grid_to_world(2, 1, grid), grid) == grid.index(2, 1));

    neon::ai::NavigationGrid open_grid;
    open_grid.resize(3, 3);
    neon::ai::NavigationGridNavigator open_navigator(open_grid);
    const auto diagonal = open_navigator.find_path(0, 0, 2, 2);
    REQUIRE(diagonal.found);
    REQUIRE(diagonal.points.size() == 3);
    neon::ai::PathFindingSettings manhattan;
    manhattan.cost = neon::ai::PathCost::Manhattan;
    const auto orthogonal = open_navigator.find_path(0, 0, 2, 2, manhattan);
    REQUIRE(orthogonal.found);
    REQUIRE(orthogonal.points.size() == 5);
    for (neon::usize i = 1; i < orthogonal.points.size(); ++i) {
        const auto dx = orthogonal.points[i].x > orthogonal.points[i - 1].x ? 1 : 0;
        const auto dy = orthogonal.points[i].y > orthogonal.points[i - 1].y ? 1 : 0;
        REQUIRE(dx + dy == 1);
    }
}

TEST_CASE("A star rejects blocked endpoints and diagonal corner cutting", "[ai]") {
    neon::ai::NavigationGrid grid;
    grid.resize(2, 2);
    grid.set_cell(1, 0, neon::ai::NavigationCell::Blocked);
    grid.set_cell(0, 1, neon::ai::NavigationCell::Blocked);
    neon::ai::NavigationGridNavigator navigator(grid);
    const auto path = navigator.find_path(0, 0, 1, 1);
    REQUIRE_FALSE(path.found);
    REQUIRE(path.points.empty());
    REQUIRE(navigator.find_path(1, 0, 0, 0).points.empty());
    REQUIRE(navigator.find_path(neon::math::Vec3(-1.0f, 0.0f, 0.0f),
                                neon::math::Vec3(0.5f, 0.0f, 0.5f)).points.empty());

    neon::ai::NavigationGridNavigator capped(grid);
    neon::ai::PathFindingSettings settings;
    settings.maximum_expansions = 1;
    REQUIRE_FALSE(capped.find_path(0, 0, 1, 1, settings).found);
}

TEST_CASE("crowd steering moves agents, separates them, and stops at walls", "[ai]") {
    neon::ai::NavigationGrid grid;
    grid.resize(10, 10);
    neon::ai::CrowdSimulator crowd(grid);
    neon::ai::CrowdAgentInput first;
    first.position = neon::ai::grid_to_world(1, 1, grid);
    first.target = neon::ai::grid_to_world(8, 1, grid);
    first.radius = 0.1f;
    first.maximum_speed = 2.0f;
    crowd.add_agent(first);
    neon::ai::CrowdAgentInput second = first;
    second.position = neon::ai::grid_to_world(2, 1, grid);
    second.target = neon::ai::grid_to_world(1, 1, grid);
    crowd.add_agent(second);
    neon::ai::CrowdSteeringSettings settings;
    settings.delta_seconds = 0.1f;
    settings.maximum_acceleration = 20.0f;
    settings.separation_radius = 1.2f;
    const auto result = crowd.step(settings);
    REQUIRE(result.agents.size() == 2);
    REQUIRE(result.collisions_avoided > 0);
    REQUIRE(result.agents[0].position.x != first.position.x);
    REQUIRE(std::isfinite(result.agents[0].position.x));
    REQUIRE(std::isfinite(result.agents[0].velocity.x));

    neon::ai::NavigationGrid wall_grid;
    wall_grid.resize(3, 3);
    for (neon::usize y = 0; y < 3; ++y) wall_grid.set_cell(1, y, neon::ai::NavigationCell::Blocked);
    neon::ai::CrowdSimulator blocked_crowd(wall_grid);
    neon::ai::CrowdAgentInput blocked_agent;
    blocked_agent.position = neon::ai::grid_to_world(0, 1, wall_grid);
    blocked_agent.target = neon::ai::grid_to_world(2, 1, wall_grid);
    blocked_agent.radius = 0.1f;
    blocked_agent.maximum_speed = 2.0f;
    blocked_crowd.add_agent(blocked_agent);
    neon::ai::CrowdStepResult blocked_result;
    for (neon::usize i = 0; i < 30; ++i) blocked_result = blocked_crowd.step(settings);
    REQUIRE(blocked_result.agents[0].state == neon::ai::AgentMoveState::Blocked);
    REQUIRE(blocked_result.agents[0].position.x < 1.0f);

    neon::ai::CrowdSimulator arrived(grid);
    neon::ai::CrowdAgentInput arrived_agent;
    arrived_agent.position = neon::ai::grid_to_world(1, 1, grid);
    arrived_agent.target = arrived_agent.position;
    arrived.add_agent(arrived_agent);
    REQUIRE(arrived.step(settings).agents[0].state == neon::ai::AgentMoveState::Idle);

    neon::ai::NavigationGrid tunneling_grid;
    tunneling_grid.resize(5, 1);
    tunneling_grid.set_cell(2, 0, neon::ai::NavigationCell::Blocked);
    neon::ai::CrowdSimulator tunneling_crowd(tunneling_grid);
    neon::ai::CrowdAgentInput tunneling_agent;
    tunneling_agent.position = neon::ai::grid_to_world(0, 0, tunneling_grid);
    tunneling_agent.target = neon::ai::grid_to_world(4, 0, tunneling_grid);
    tunneling_agent.radius = 0.0f;
    tunneling_agent.maximum_speed = 20.0f;
    tunneling_crowd.add_agent(tunneling_agent);
    neon::ai::CrowdSteeringSettings tunneling_settings;
    tunneling_settings.delta_seconds = 1.0f;
    tunneling_settings.maximum_acceleration = 100.0f;
    const auto tunneling_result = tunneling_crowd.step(tunneling_settings);
    REQUIRE(tunneling_result.agents[0].state == neon::ai::AgentMoveState::Blocked);
    REQUIRE(tunneling_result.agents[0].position.x < 1.5f);
}

TEST_CASE("crowd circles may touch any grid boundary without crossing it", "[ai]") {
    neon::ai::NavigationGrid grid;
    grid.resize(3, 3);
    const auto add_at = [&](const neon::math::Vec3& position) {
        neon::ai::CrowdSimulator crowd(grid);
        neon::ai::CrowdAgentInput input;
        input.position = position;
        input.target = position;
        input.radius = 0.5f;
        crowd.add_agent(input);
    };

    for (const auto& point : {neon::math::Vec3(0.5f, 0.0f, 1.5f),
                              neon::math::Vec3(2.5f, 0.0f, 1.5f),
                              neon::math::Vec3(1.5f, 0.0f, 0.5f),
                              neon::math::Vec3(1.5f, 0.0f, 2.5f),
                              neon::math::Vec3(0.5f, 0.0f, 0.5f),
                              neon::math::Vec3(2.5f, 0.0f, 0.5f),
                              neon::math::Vec3(0.5f, 0.0f, 2.5f),
                              neon::math::Vec3(2.5f, 0.0f, 2.5f)}) {
        CAPTURE(point.x, point.z);
        CHECK_NOTHROW(add_at(point));
    }

    CHECK_NOTHROW(add_at(neon::math::Vec3(2.49f, 0.0f, 1.5f)));
    CHECK_THROWS_AS(add_at(neon::math::Vec3(2.51f, 0.0f, 1.5f)), std::invalid_argument);
    CHECK_THROWS_AS(add_at(neon::math::Vec3(0.49f, 0.0f, 1.5f)), std::invalid_argument);
    CHECK_THROWS_AS(add_at(neon::math::Vec3(1.5f, 0.0f, 0.49f)), std::invalid_argument);
    CHECK_THROWS_AS(add_at(neon::math::Vec3(1.5f, 0.0f, 2.51f)), std::invalid_argument);

    // The outer bounds check must not replace collision checks against real cells.
    grid.set_cell(2, 2, neon::ai::NavigationCell::Blocked);
    CHECK_NOTHROW(add_at(neon::math::Vec3(2.5f, 0.0f, 1.5f)));
    CHECK_THROWS_AS(add_at(neon::math::Vec3(2.5f, 0.0f, 1.51f)), std::invalid_argument);
    CHECK_THROWS_AS(add_at(neon::math::Vec3(2.5f, 0.0f, 2.5f)), std::invalid_argument);

    grid.resize(3, 3, 2.0f, neon::math::Vec3(-5.0f, 0.0f, 10.0f));
    CHECK_NOTHROW(add_at(neon::math::Vec3(0.5f, 0.0f, 15.5f)));
    CHECK_THROWS_AS(add_at(neon::math::Vec3(0.51f, 0.0f, 15.5f)), std::invalid_argument);
}

TEST_CASE("Navigation respects terrain costs and swept clearance", "[ai]") {
    using namespace neon::ai;
    NavigationGrid grid;
    grid.resize(5, 3);
    grid.set_cost(2, 1, 100);
    auto path = NavigationGridNavigator(grid).find_path(0, 1, 4, 1);
    REQUIRE(path.found);
    for (const auto& cell : path.points) REQUIRE_FALSE((cell.x == 2 && cell.y == 1));
    grid.set_cell(2, 0, NavigationCell::Blocked);
    grid.set_cell(2, 2, NavigationCell::Blocked);
    PathFindingSettings settings;
    settings.radius = 0.51f;
    REQUIRE_FALSE(NavigationGridNavigator(grid).find_path(0, 1, 4, 1, settings).found);
    REQUIRE_FALSE(grid.sweep_clear({0.5f, 0, 0.5f}, {4.5f, 0, 0.5f}, 0.1f));
    REQUIRE(grid.sweep_clear({0.5f, 0, 1.5f}, {4.5f, 0, 1.5f}, 0.49f));
}

TEST_CASE("Hex range is sorted by cost and respects blocked tiles", "[ai]") {
    using namespace neon::ai;
    HexGridNav grid{4, 4};
    grid.blocked = [](int x, int y) { return x == 2 && y == 1; };
    grid.cost = [](int x, int y) { return x == 1 && y == 1 ? 50 : 10; };
    const auto path = find_path(grid, {0, 1}, {3, 1});
    REQUIRE_FALSE(path.empty());
    REQUIRE(path.front() == HexCell{0, 1});
    REQUIRE(path.back() == HexCell{3, 1});
    const auto range = reachable_cells(grid, {0, 1}, 20);
    REQUIRE(range.front().cost == 0);
    for (const auto& item : range) {
        REQUIRE(item.cost <= 20);
        REQUIRE_FALSE(item.cell == HexCell{1, 1});
        REQUIRE_FALSE(item.cell == HexCell{2, 1});
    }
    REQUIRE(find_path(grid, {0, 1}, {2, 1}).empty());
}

TEST_CASE("ECS agents navigate around walls and recover after a grid change", "[ai]") {
    using namespace neon;
    using namespace neon::ai;
    NavigationGrid grid;
    grid.resize(5, 4);
    for (usize y = 0; y < 4; ++y) grid.set_cell(2, y, NavigationCell::Blocked);
    ecs::World world;
    jobs::JobSystem jobs(2);
    Navigation2D nav(grid, {&jobs, 1});
    auto id = world.create_entity();
    auto& pose = world.add_component<math::Transform>(id);
    pose.position = {0.5f, 3, 0.5f};
    auto& agent = world.add_component<NavigationAgent2D>(id);
    agent.target = {4.5f, 0.5f};
    nav.update(world, 0.1f);
    REQUIRE(agent.unreachable);
    REQUIRE(nav.events().front().kind == NavigationEventKind2D::Unreachable);
    grid.set_cell(2, 3, NavigationCell::Walkable);
    nav.set_snapshot(grid);
    for (int i = 0; i < 120 && !agent.arrived; ++i) {
        auto before = pose.position;
        nav.update(world, 0.1f);
        REQUIRE(grid.sweep_clear(before, pose.position, agent.radius));
    }
    REQUIRE(agent.arrived);
    REQUIRE(pose.position.y == 3);
    REQUIRE_FALSE(agent.unreachable);
    agent.target = {3.5f, 0.5f};
    agent.apply_motion = false;
    const auto before = pose.position;
    nav.update(world, 0.1f);
    REQUIRE(pose.position == before);
    REQUIRE(agent.velocity.x < 0);
}

TEST_CASE("A small request budget lets slow navigation agents make progress", "[ai]") {
    using namespace neon;
    using namespace neon::ai;
    NavigationGrid grid;
    grid.resize(3, 2);
    ecs::World world;
    jobs::JobSystem jobs(2);
    Navigation2D nav(grid, {&jobs, 1});
    for (int row = 0; row < 2; ++row) {
        const auto id = world.create_entity();
        const float z = 0.5f + row;
        world.add_component<math::Transform>(id).position = {0.5f, 0, z};
        auto& agent = world.add_component<NavigationAgent2D>(id);
        agent.target = {2.5f, z};
        agent.speed = 0.4f;
        agent.repath_interval = 0.1f;
        agent.avoidance = false;
    }
    nav.update(world, 0.1f);
    REQUIRE(nav.events().size() == 1);
    for (int frame = 0; frame < 60; ++frame) nav.update(world, 0.1f);
    for (auto id : world.entities()) REQUIRE(world.get_component<NavigationAgent2D>(id).arrived);
}
