// =============================================================================
// NEON Engine - Auto Playtest & Bug-Hunter Agent
// =============================================================================
// Runs a fast deterministic simulated playthrough over NPCs, trigger graphs,
// level goals/obstacles, and Profiler frame-time summaries to catch:
//   - Stuck NPCs (missing/degenerate waypoints, trapped in obstacles, zero progress)
//   - Broken trigger chains (dangling edges, unreachable nodes, missing branches, bad targets)
//   - Unreachable goals (missing key source, out-of-range distance/height)
//   - Frame-time spikes / draw-call bloat / high RAM usage from the Profiler
// Each finding includes an exact human-readable fix and optional auto_fix_id.
// =============================================================================
#pragma once

#include "core/math/vec.h"
#include "core/types.h"
#include "profiling/profiler.h"
#include "scene/npc.h"
#include "scripting/trigger_graph.h"
#include "serialization/json.h"

#include <string>
#include <vector>

namespace neon {
namespace testing {

enum class PlaytestSeverity : u8 {
    Info = 0,
    Warning,
    Error,
};

enum class PlaytestCategory : u8 {
    StuckNpc = 0,
    BrokenTrigger,
    UnreachableGoal,
    PerfSpike,
    SceneHealth,
};

struct PlaytestFinding {
    PlaytestSeverity severity = PlaytestSeverity::Warning;
    PlaytestCategory category = PlaytestCategory::SceneHealth;
    std::string target;
    std::string message;
    std::string fix;
    std::string auto_fix_id;
};

struct ObstacleAabb {
    std::string name;
    math::Vec3 min{0, 0, 0};
    math::Vec3 max{0, 0, 0};
};

struct PlaytestInput {
    std::vector<scene::NpcDefinition> npcs;
    const scripting::TriggerGraph* triggers = nullptr;
    profiling::FrameBudgetSummary profiler;
    math::Vec3 player_spawn{0, 0, 0};
    f32 player_speed = 6.0f;
    f32 player_jump_height = 2.4f;
    f32 max_goal_distance = 120.0f;
    std::vector<math::Vec3> goal_positions;
    std::vector<std::string> known_targets;
    std::vector<ObstacleAabb> obstacles;
    bool has_key_pickup = false;
    u32 scene_entities = 0;
    u32 instanced_entities = 0;
    u32 unique_meshes = 0;
    u32 sim_ticks = 60;
    f32 sim_dt = 1.0f / 60.0f;
};

struct PlaytestReport {
    int health_score = 100;
    u32 sim_ticks_run = 0;
    u32 npcs_checked = 0;
    u32 trigger_nodes_checked = 0;
    u32 goals_checked = 0;
    u32 error_count = 0;
    u32 warning_count = 0;
    std::vector<PlaytestFinding> findings;

    bool clean() const { return error_count == 0 && warning_count == 0; }
    std::string summary() const;
    json::Value to_json() const;
};

const char* playtest_severity_name(PlaytestSeverity s);
const char* playtest_category_name(PlaytestCategory c);

PlaytestReport run_playtest(const PlaytestInput& input);

} // namespace testing
} // namespace neon
