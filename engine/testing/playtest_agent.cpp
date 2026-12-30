#include "testing/playtest_agent.h"

#include <algorithm>
#include <cmath>
#include <queue>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace neon {
namespace testing {

namespace {

bool is_finite_vec3(const math::Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool point_inside(const math::Vec3& p, const ObstacleAabb& b) {
    return p.x >= b.min.x && p.x <= b.max.x &&
           p.y >= b.min.y && p.y <= b.max.y &&
           p.z >= b.min.z && p.z <= b.max.z;
}

f32 dist3(const math::Vec3& a, const math::Vec3& b) {
    const math::Vec3 d = a - b;
    return std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
}

bool is_event_kind(scripting::TriggerNodeKind k) {
    using K = scripting::TriggerNodeKind;
    return k == K::OnEnter || k == K::OnExit || k == K::OnInteract ||
           k == K::OnPickup || k == K::OnTimer || k == K::OnQuestEvent;
}

void push_finding(PlaytestReport& r,
                  PlaytestSeverity sev,
                  PlaytestCategory cat,
                  std::string target,
                  std::string msg,
                  std::string fix,
                  std::string auto_fix_id = "") {
    if (sev == PlaytestSeverity::Error) ++r.error_count;
    else if (sev == PlaytestSeverity::Warning) ++r.warning_count;
    r.findings.push_back({sev, cat, std::move(target), std::move(msg), std::move(fix), std::move(auto_fix_id)});
}

} // namespace

const char* playtest_severity_name(PlaytestSeverity s) {
    switch (s) {
        case PlaytestSeverity::Info: return "info";
        case PlaytestSeverity::Warning: return "warning";
        case PlaytestSeverity::Error: return "error";
    }
    return "info";
}

const char* playtest_category_name(PlaytestCategory c) {
    switch (c) {
        case PlaytestCategory::StuckNpc: return "stuck_npc";
        case PlaytestCategory::BrokenTrigger: return "broken_trigger";
        case PlaytestCategory::UnreachableGoal: return "unreachable_goal";
        case PlaytestCategory::PerfSpike: return "perf_spike";
        case PlaytestCategory::SceneHealth: return "scene_health";
    }
    return "scene_health";
}

std::string PlaytestReport::summary() const {
    std::ostringstream oss;
    oss << "Playtest health " << health_score << "/100 (" << error_count << " errors, "
        << warning_count << " warnings across " << npcs_checked << " NPCs, "
        << trigger_nodes_checked << " trigger nodes, " << goals_checked << " goals)";
    return oss.str();
}

json::Value PlaytestReport::to_json() const {
    json::Value obj(json::Type::Object);
    obj["health_score"] = health_score;
    obj["sim_ticks_run"] = static_cast<int64_t>(sim_ticks_run);
    obj["npcs_checked"] = static_cast<int64_t>(npcs_checked);
    obj["trigger_nodes_checked"] = static_cast<int64_t>(trigger_nodes_checked);
    obj["goals_checked"] = static_cast<int64_t>(goals_checked);
    obj["error_count"] = static_cast<int64_t>(error_count);
    obj["warning_count"] = static_cast<int64_t>(warning_count);
    obj["summary"] = summary();
    json::Value arr(json::Type::Array);
    for (const auto& f : findings) {
        json::Value item(json::Type::Object);
        item["severity"] = playtest_severity_name(f.severity);
        item["category"] = playtest_category_name(f.category);
        item["target"] = f.target;
        item["message"] = f.message;
        item["fix"] = f.fix;
        item["auto_fix_id"] = f.auto_fix_id;
        arr.push_back(std::move(item));
    }
    obj["findings"] = std::move(arr);
    return obj;
}

PlaytestReport run_playtest(const PlaytestInput& input) {
    PlaytestReport r;
    r.sim_ticks_run = input.sim_ticks;
    r.npcs_checked = static_cast<u32>(input.npcs.size());
    r.goals_checked = static_cast<u32>(input.goal_positions.size());

    std::unordered_set<std::string> targets(input.known_targets.begin(), input.known_targets.end());
    for (const auto& npc : input.npcs) {
        if (!npc.id.empty()) targets.insert(npc.id);
        if (!npc.name.empty()) targets.insert(npc.name);
        if (!npc.trigger_id.empty()) targets.insert(npc.trigger_id);
    }

    // 1. Simulated NPC movement & stuck detection.
    for (const auto& npc : input.npcs) {
        const std::string tag = npc.id.empty() ? npc.name : npc.id;
        if (!is_finite_vec3(npc.spawn_pos)) {
            push_finding(r, PlaytestSeverity::Error, PlaytestCategory::StuckNpc, tag,
                         "NPC spawn position contains NaN or Inf.",
                         "Reset spawn_pos to a finite ground coordinate like [0, 0, 0].",
                         "reset_npc_spawn");
            continue;
        }
        for (const auto& ob : input.obstacles) {
            if (point_inside(npc.spawn_pos, ob)) {
                push_finding(r, PlaytestSeverity::Error, PlaytestCategory::StuckNpc, tag,
                             "NPC spawns inside obstacle '" + ob.name + "' and cannot move.",
                             "Offset spawn_pos outside the AABB of '" + ob.name + "' by at least 1.0 unit.",
                             "unstuck_npc");
            }
        }
        if (npc.behavior == "patrol" || npc.role == scene::NpcRole::Guard) {
            if (npc.waypoints.size() < 2) {
                push_finding(r, PlaytestSeverity::Warning, PlaytestCategory::StuckNpc, tag,
                             "Patrolling NPC '" + npc.name + "' has fewer than 2 waypoints and will stand stuck.",
                             "Add at least 2 distinct waypoints (e.g. spawn + 6m offset on X).",
                             "add_patrol_waypoints");
            } else {
                // Step simulated patrol along waypoints to verify non-zero travel.
                math::Vec3 pos = npc.waypoints[0];
                usize next_idx = 1;
                f32 traveled = 0.0f;
                bool hit_obstacle = false;
                for (u32 t = 0; t < input.sim_ticks; ++t) {
                    const math::Vec3 goal = npc.waypoints[next_idx % npc.waypoints.size()];
                    const math::Vec3 delta = goal - pos;
                    const f32 d = std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
                    if (d < 0.05f) {
                        ++next_idx;
                        continue;
                    }
                    const f32 step = std::min(d, std::max(0.0f, npc.speed) * input.sim_dt);
                    const math::Vec3 candidate = pos + (delta * (step / d));
                    for (const auto& ob : input.obstacles) {
                        if (point_inside(candidate, ob)) { hit_obstacle = true; break; }
                    }
                    if (hit_obstacle) break;
                    pos = candidate;
                    traveled += step;
                }
                if (hit_obstacle) {
                    push_finding(r, PlaytestSeverity::Error, PlaytestCategory::StuckNpc, tag,
                                 "Patrol path for '" + npc.name + "' collides with an obstacle during simulation.",
                                 "Move blocking waypoint around the obstacle AABB.",
                                 "reroute_patrol");
                } else if (traveled < 0.1f) {
                    push_finding(r, PlaytestSeverity::Warning, PlaytestCategory::StuckNpc, tag,
                                 "NPC '" + npc.name + "' moved < 0.1m over " + std::to_string(input.sim_ticks) + " simulated ticks (degenerate waypoints or zero speed).",
                                 "Set speed >= 2.0 and separate waypoints by at least 2.0m.",
                                 "add_patrol_waypoints");
                }
            }
        }
        if (npc.glb_path.empty() && npc.model_path.empty()) {
            push_finding(r, PlaytestSeverity::Info, PlaytestCategory::SceneHealth, tag,
                         "NPC '" + npc.name + "' has no GLB or .model.json attached.",
                         "Generate a procedural GLB or import a .glb in the NPC Creator pane.");
        }
    }

    // 2. Trigger graph chain integrity & key-source analysis.
    bool graph_checks_key = false;
    bool graph_sets_key = false;
    if (input.triggers) {
        r.trigger_nodes_checked = static_cast<u32>(input.triggers->node_count());
        std::vector<std::string> errors;
        if (!input.triggers->validate(&errors)) {
            for (const auto& err : errors) {
                push_finding(r, PlaytestSeverity::Error, PlaytestCategory::BrokenTrigger, "trigger_graph",
                             err,
                             "Remove or reconnect the invalid trigger edge/node ID.",
                             "prune_dangling_edges");
            }
        }

        const auto& nodes = input.triggers->nodes();
        const auto& edges = input.triggers->edges();
        std::unordered_map<std::string, const scripting::TriggerNode*> by_id;
        std::unordered_map<std::string, std::vector<const scripting::TriggerEdge*>> out_edges;
        for (const auto& n : nodes) by_id[n.id] = &n;
        for (const auto& e : edges) out_edges[e.from].push_back(&e);

        std::queue<std::string> q;
        std::unordered_set<std::string> reachable;
        for (const auto& n : nodes) {
            if (is_event_kind(n.kind)) {
                reachable.insert(n.id);
                q.push(n.id);
            }
            if (n.kind == scripting::TriggerNodeKind::Condition && n.target == "has_key") {
                graph_checks_key = true;
            }
            if (n.kind == scripting::TriggerNodeKind::SetFlag && n.target == "has_key") {
                graph_sets_key = true;
            }
        }
        while (!q.empty()) {
            const std::string cur = q.front();
            q.pop();
            const auto it = out_edges.find(cur);
            if (it == out_edges.end()) continue;
            for (const auto* e : it->second) {
                if (by_id.count(e->to) && reachable.insert(e->to).second) {
                    q.push(e->to);
                }
            }
        }

        for (const auto& n : nodes) {
            if (!is_event_kind(n.kind) && !reachable.count(n.id)) {
                push_finding(r, PlaytestSeverity::Warning, PlaytestCategory::BrokenTrigger, n.id,
                             "Trigger node '" + n.id + "' is unreachable from any event entry point.",
                             "Connect an event node (on_interact / on_pickup / on_enter) to '" + n.id + "' or delete it.");
            }
            if (n.kind == scripting::TriggerNodeKind::Condition) {
                bool has_true = false, has_false = false;
                if (auto it = out_edges.find(n.id); it != out_edges.end()) {
                    for (const auto* e : it->second) {
                        if (e->branch == "true" || e->branch.empty()) has_true = true;
                        if (e->branch == "false") has_false = true;
                    }
                }
                if (!has_true) {
                    push_finding(r, PlaytestSeverity::Error, PlaytestCategory::BrokenTrigger, n.id,
                                 "Condition node '" + n.id + "' has no 'true' branch edge.",
                                 "Add an outgoing edge with branch \"true\" to the action node.");
                } else if (!has_false) {
                    push_finding(r, PlaytestSeverity::Warning, PlaytestCategory::BrokenTrigger, n.id,
                                 "Condition node '" + n.id + "' has no 'false' fallback feedback branch.",
                                 "Wire a \"false\" branch to a set_dialogue or play_sound node so players know why it failed.");
                }
            }
            if (is_event_kind(n.kind) && !n.target.empty() && n.target != "*" && !targets.empty() && !targets.count(n.target)) {
                push_finding(r, PlaytestSeverity::Warning, PlaytestCategory::BrokenTrigger, n.id,
                             "Event '" + n.id + "' targets '" + n.target + "', which was not found in known scene/NPC targets.",
                             "Spawn an entity/NPC named '" + n.target + "' or update the trigger target.");
            }
        }
    }

    // 3. Goal reachability & key dependency check.
    if (graph_checks_key && !graph_sets_key && !input.has_key_pickup) {
        push_finding(r, PlaytestSeverity::Error, PlaytestCategory::UnreachableGoal, "has_key",
                     "A trigger checks flag 'has_key', but no pickup entity or set_flag node grants it.",
                     "Add a key pickup entity and wire on_pickup -> set_flag(has_key=true).",
                     "add_key_trigger");
    }
    for (usize i = 0; i < input.goal_positions.size(); ++i) {
        const auto& g = input.goal_positions[i];
        const std::string label = "goal_" + std::to_string(i);
        if (!is_finite_vec3(g)) {
            push_finding(r, PlaytestSeverity::Error, PlaytestCategory::UnreachableGoal, label,
                         "Goal position contains NaN/Inf.",
                         "Set a valid finite coordinate for " + label + ".");
            continue;
        }
        const f32 d = dist3(input.player_spawn, g);
        const f32 dy = g.y - input.player_spawn.y;
        if (d > input.max_goal_distance) {
            push_finding(r, PlaytestSeverity::Warning, PlaytestCategory::UnreachableGoal, label,
                         "Goal is " + std::to_string(static_cast<int>(d)) + "m from spawn (exceeds budget " + std::to_string(static_cast<int>(input.max_goal_distance)) + "m).",
                         "Bring the goal closer or add intermediate checkpoints/teleports.");
        }
        if (dy > input.player_jump_height * 2.5f) {
            push_finding(r, PlaytestSeverity::Warning, PlaytestCategory::UnreachableGoal, label,
                         "Goal sits " + std::to_string(dy) + "m above spawn, higher than player jump reach.",
                         "Add stepped platforms, stairs, or a ramp leading to " + label + ".");
        }
    }

    // 4. Profiler frame-time spikes, draw-call bloat & RAM pressure.
    const auto& p = input.profiler;
    if (p.sample_count > 0) {
        if (p.p99_total_ms > 33.3f) {
            push_finding(r, PlaytestSeverity::Error, PlaytestCategory::PerfSpike, "frame_p99",
                         "Severe frame-time spike detected: p99 is " + std::to_string(p.p99_total_ms) + " ms (<30 FPS).",
                         "Enable Auto Dynamic Resolution (min_render_scale 0.55) and switch repeated props to instanced draws.");
        } else if (p.avg_total_ms > 16.6f || p.p95_total_ms > 22.0f) {
            push_finding(r, PlaytestSeverity::Warning, PlaytestCategory::PerfSpike, "frame_budget",
                         "Frame time exceeds the 60 FPS (16.6 ms) budget (avg " + std::to_string(p.avg_total_ms) + " ms, p95 " + std::to_string(p.p95_total_ms) + " ms).",
                         "Lower shadow map size or enable Auto Dynamic Resolution with RCAS sharpening.");
        }
        if (p.total_memory_bytes > 0) {
            const f64 share = static_cast<f64>(p.process_memory_bytes) / static_cast<f64>(p.total_memory_bytes);
            if (share > 0.70) {
                push_finding(r, PlaytestSeverity::Warning, PlaytestCategory::PerfSpike, "memory",
                             "Process RAM exceeds 70% of total system memory.",
                             "Reduce texture resolution/mip count or trim unused loaded assets.");
            }
        }
    }
    if (input.scene_entities >= 12 && input.instanced_entities == 0 && input.unique_meshes < input.scene_entities) {
        push_finding(r, PlaytestSeverity::Warning, PlaytestCategory::PerfSpike, "draw_calls",
                     "Scene has " + std::to_string(input.scene_entities) + " entities across " + std::to_string(input.unique_meshes) + " meshes with zero instancing.",
                     "Mark repeated props as instanced=true to collapse draw calls.",
                     "instance_repeated_props");
    }

    int score = 100 - static_cast<int>(r.error_count) * 18 - static_cast<int>(r.warning_count) * 6;
    r.health_score = std::max(0, std::min(100, score));
    return r;
}

} // namespace testing
} // namespace neon
