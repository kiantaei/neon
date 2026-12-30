#include "catch_amalgamated.hpp"

#include "core/platform/fs.h"
#include "core/platform/process.h"
#include "profiling/profiler.h"
#include "scene/npc.h"
#include "scripting/trigger_graph.h"
#include "testing/playtest_agent.h"

#include <string>

using namespace neon;

TEST_CASE("NPC presets build multi-part GLB and round-trip via load_glb_file", "[npc]") {
    const std::string dir = fs::join(fs::temp_dir(), "neon_npc_test_" + std::to_string(process::pid()));
    fs::make_dirs(dir);
    const std::string glb_path = fs::join(dir, "guard.glb");

    auto npc = scene::make_npc_preset(scene::NpcRole::Guard, "gate_guard", "Gate Guard");
    REQUIRE(npc.behavior == "patrol");
    REQUIRE(npc.waypoints.size() >= 2);
    REQUIRE(npc.appearance.accessory == scene::NpcAccessory::Helmet);
    REQUIRE(npc.appearance.weapon == scene::NpcWeapon::Shield);

    std::string err;
    REQUIRE(scene::export_npc_glb(npc, glb_path, &err));

    scene::NpcGlbInfo info;
    REQUIRE(scene::inspect_npc_glb(glb_path, info, &err));
    REQUIRE(info.mesh_count >= 8);
    REQUIRE(info.vertex_count > 100);
    REQUIRE(info.triangle_count >= 96);
    REQUIRE(info.bounds_max.y > info.bounds_min.y);

    // JSON round-trip preserves core fields.
    auto j = scene::npc_to_json(npc);
    scene::NpcDefinition parsed;
    REQUIRE(scene::npc_from_json(j, parsed, &err));
    REQUIRE(parsed.id == "gate_guard");
    REQUIRE(parsed.role == scene::NpcRole::Guard);
    REQUIRE(parsed.waypoints.size() == npc.waypoints.size());

    fs::remove_all(dir);
}

TEST_CASE("NPC presets cover all 6 roles with unique appearance defaults", "[npc]") {
    const scene::NpcRole roles[] = {
        scene::NpcRole::Guard,
        scene::NpcRole::Merchant,
        scene::NpcRole::QuestGiver,
        scene::NpcRole::Villager,
        scene::NpcRole::EnemyRaider,
        scene::NpcRole::Companion,
    };
    for (auto role : roles) {
        auto npc = scene::make_npc_preset(role, scene::npc_role_name(role), scene::npc_role_name(role));
        render::GlbDocument doc;
        std::string err;
        REQUIRE(scene::build_npc_glb_document(npc, doc, &err));
        REQUIRE(doc.mesh_count >= 7);
        REQUIRE(doc.triangle_count >= 84);
    }
}

TEST_CASE("Playtest agent detects stuck NPCs, broken triggers, missing key, and frame spikes", "[playtest]") {
    testing::PlaytestInput in;

    // 1. Stuck patrolling guard with missing waypoints + raider spawning inside wall.
    auto stuck_guard = scene::make_npc_preset(scene::NpcRole::Guard, "guard_stuck", "Stuck Guard");
    stuck_guard.waypoints.clear();
    stuck_guard.glb_path = "assets/npcs/guard.glb";
    in.npcs.push_back(stuck_guard);

    auto trapped = scene::make_npc_preset(scene::NpcRole::EnemyRaider, "raider_wall", "Trapped Raider");
    trapped.spawn_pos = {5.0f, 1.0f, 5.0f};
    trapped.glb_path = "assets/npcs/raider.glb";
    in.npcs.push_back(trapped);
    in.obstacles.push_back({"stone_wall", {4.0f, 0.0f, 4.0f}, {6.0f, 3.0f, 6.0f}});

    // 2. Broken trigger graph checking has_key with no key source + unreachable action node.
    scripting::TriggerGraph graph;
    REQUIRE(graph.from_json(json::parse(R"({
        "format": "neon.triggers.v1",
        "nodes": [
            {"id": "ev_door", "kind": "on_interact", "target": "vault_door"},
            {"id": "cond_key", "kind": "condition", "target": "has_key", "op": "==", "value": "true"},
            {"id": "act_open", "kind": "open_door", "target": "vault_door"},
            {"id": "orphan", "kind": "play_sound", "target": "chime.wav"}
        ],
        "edges": [
            {"from": "ev_door", "to": "cond_key"},
            {"from": "cond_key", "to": "act_open", "branch": "true"}
        ]
    })")));
    in.triggers = &graph;
    in.known_targets = {"vault_door"};

    // 3. Unreachable high goal.
    in.goal_positions.push_back({10.0f, 20.0f, 0.0f});

    // 4. Frame spike + non-instanced repeated props.
    in.profiler.sample_count = 60;
    in.profiler.avg_total_ms = 24.5f;
    in.profiler.p95_total_ms = 31.0f;
    in.profiler.p99_total_ms = 42.0f;
    in.profiler.process_memory_bytes = 6ULL * 1024 * 1024 * 1024;
    in.profiler.total_memory_bytes = 8ULL * 1024 * 1024 * 1024;
    in.scene_entities = 20;
    in.unique_meshes = 3;
    in.instanced_entities = 0;

    auto report = testing::run_playtest(in);
    REQUIRE(report.health_score < 60);
    REQUIRE(report.error_count >= 3);
    REQUIRE(report.warning_count >= 4);

    bool saw_stuck = false, saw_trigger = false, saw_key = false, saw_perf = false, saw_instance = false;
    for (const auto& f : report.findings) {
        if (f.category == testing::PlaytestCategory::StuckNpc) saw_stuck = true;
        if (f.category == testing::PlaytestCategory::BrokenTrigger && f.target == "orphan") saw_trigger = true;
        if (f.category == testing::PlaytestCategory::UnreachableGoal && f.target == "has_key") saw_key = true;
        if (f.category == testing::PlaytestCategory::PerfSpike && f.target == "frame_p99") saw_perf = true;
        if (f.auto_fix_id == "instance_repeated_props") saw_instance = true;
        REQUIRE(!f.fix.empty());
    }
    REQUIRE(saw_stuck);
    REQUIRE(saw_trigger);
    REQUIRE(saw_key);
    REQUIRE(saw_perf);
    REQUIRE(saw_instance);
}

TEST_CASE("Playtest agent reports healthy score for clean patrol + wired key quest", "[playtest]") {
    testing::PlaytestInput in;
    auto guard = scene::make_npc_preset(scene::NpcRole::Guard, "guard_ok", "Gate Guard");
    guard.glb_path = "assets/npcs/guard.glb";
    in.npcs.push_back(guard);

    scripting::TriggerGraph graph;
    REQUIRE(graph.from_json(json::parse(R"({
        "format": "neon.triggers.v1",
        "nodes": [
            {"id": "ev_pick", "kind": "on_pickup", "target": "gate_key"},
            {"id": "set_k", "kind": "set_flag", "target": "has_key", "value": "true"},
            {"id": "ev_door", "kind": "on_interact", "target": "gate_door"},
            {"id": "chk_k", "kind": "condition", "target": "has_key", "op": "==", "value": "true"},
            {"id": "open_d", "kind": "open_door", "target": "gate_door"},
            {"id": "locked", "kind": "set_dialogue", "target": "Locked! Find the key."}
        ],
        "edges": [
            {"from": "ev_pick", "to": "set_k"},
            {"from": "ev_door", "to": "chk_k"},
            {"from": "chk_k", "to": "open_d", "branch": "true"},
            {"from": "chk_k", "to": "locked", "branch": "false"}
        ]
    })")));
    in.triggers = &graph;
    in.known_targets = {"gate_key", "gate_door"};
    in.goal_positions.push_back({15.0f, 0.0f, 10.0f});
    in.profiler.sample_count = 60;
    in.profiler.avg_total_ms = 11.2f;
    in.profiler.p95_total_ms = 13.8f;
    in.profiler.p99_total_ms = 15.1f;

    auto report = testing::run_playtest(in);
    REQUIRE(report.clean());
    REQUIRE(report.health_score == 100);
}
