#include "catch_amalgamated.hpp"

#include "core/math/quat.h"
#include "ecs/skeletal_animation.h"
#include "profiling/profiler.h"
#include "render/dynamic_resolution.h"
#include "render/glb_io.h"
#include "render/graphics_settings.h"
#include "resources/hot_reload.h"
#include "scene/prefab.h"
#include "scripting/trigger_graph.h"
#include "serialization/json.h"

#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

TEST_CASE("HotReloadWatcher detects shader create, modify, and delete", "[hot_reload]") {
    const fs::path dir = fs::temp_directory_path() / "neon_hot_reload_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    neon::resources::HotReloadWatcher watcher(std::chrono::milliseconds(0));
    REQUIRE(watcher.watch_directory(dir.string()) == 0);

    int callback_hits = 0;
    watcher.on_reload(neon::resources::AssetKind::Shader, [&](const neon::resources::ReloadEvent& ev) {
        if (ev.kind == neon::resources::AssetKind::Shader) ++callback_hits;
    });

    const fs::path shader = dir / "water.frag";
    {
        std::ofstream out(shader);
        out << "#version 330 core\nvoid main(){}\n";
    }
    auto ev1 = watcher.poll(true);
    REQUIRE(ev1.size() == 1);
    REQUIRE(ev1[0].created);
    REQUIRE(ev1[0].kind == neon::resources::AssetKind::Shader);

    {
        std::ofstream out(shader);
        out << "#version 330 core\nvoid main(){ /* v2 */ }\n";
    }
    auto ev2 = watcher.poll(true);
    REQUIRE(ev2.size() == 1);
    REQUIRE_FALSE(ev2[0].created);
    REQUIRE_FALSE(ev2[0].deleted);

    fs::remove(shader, ec);
    auto ev3 = watcher.poll(true);
    REQUIRE(ev3.size() == 1);
    REQUIRE(ev3[0].deleted);
    REQUIRE(callback_hits == 3);

    REQUIRE(neon::resources::classify_asset_path("levels/city.scene.json") ==
            neon::resources::AssetKind::Scene);
    REQUIRE(neon::resources::classify_asset_path("prefabs/pine.prefab.json") ==
            neon::resources::AssetKind::Prefab);
    REQUIRE(neon::resources::classify_asset_path("scripts/door.triggers.json") ==
            neon::resources::AssetKind::Script);
    REQUIRE(neon::resources::classify_asset_path("mats/chrome.material.json") ==
            neon::resources::AssetKind::Material);

    fs::remove_all(dir, ec);
}

TEST_CASE("FrameProfiler summarizes percentiles, overlay lines, and JSON", "[profiler]") {
    neon::profiling::FrameProfiler fp;
    for (int i = 1; i <= 100; ++i) {
        neon::profiling::FrameSample s;
        s.total_ms = (i <= 90) ? 10.0f : 22.0f;
        s.physics_ms = 2.0f;
        s.ai_ms = 1.0f;
        s.audio_ms = 0.5f;
        s.render_ms = s.total_ms - 4.0f;
        s.script_ms = 0.5f;
        s.draw_calls = 42;
        s.instanced_draws = 6;
        s.triangles = 18000;
        s.render_scale = 0.75f;
        s.process_memory_bytes = 256ULL * 1024 * 1024;
        s.total_memory_bytes = 8ULL * 1024 * 1024 * 1024;
        fp.push(s);
    }

    const auto summary = fp.summarize();
    REQUIRE(summary.sample_count == 100);
    REQUIRE(summary.p95_total_ms == Catch::Approx(22.0f));
    REQUIRE(summary.over_60fps_budget);
    REQUIRE(summary.last_instanced_draws == 6);
    REQUIRE(summary.last_render_scale == Catch::Approx(0.75f));

    const auto lines = fp.format_overlay_lines();
    REQUIRE(lines.size() == 4);
    REQUIRE(lines[0].find("FPS") != std::string::npos);
    REQUIRE(lines[2].find("INST 6") != std::string::npos);
    REQUIRE(lines[3].find("256.0 MB") != std::string::npos);

    std::string parse_err;
    neon::json::Value parsed = neon::json::parse(fp.to_json(), &parse_err);
    REQUIRE(parse_err.empty());
    REQUIRE(parsed["draw_calls"].as_int() == 42);
    REQUIRE(parsed["over_60fps_budget"].as_bool());
}

TEST_CASE("DynamicResolutionController scales down under load and recovers cleanly", "[dynamic_res]") {
    neon::render::DynamicResolutionConfig cfg;
    cfg.target_fps = 60.0f;
    cfg.min_scale = 0.55f;
    cfg.max_scale = 1.0f;
    cfg.down_frames = 4;
    cfg.up_frames = 6;
    cfg.cooldown_frames = 2;
    cfg.ema_alpha = 1.0f;

    neon::render::DynamicResolutionController drc(cfg);
    drc.reset(1.0f);
    for (int i = 0; i < 6; ++i) drc.update(24.0f);
    REQUIRE(drc.current_scale() < 1.0f);
    REQUIRE(drc.is_throttled());

    for (int i = 0; i < 40; ++i) drc.update(9.0f);
    REQUIRE(drc.current_scale() == Catch::Approx(1.0f));
    REQUIRE_FALSE(drc.is_throttled());

    int rw = 0, rh = 0;
    drc.reset(0.75f);
    drc.scaled_dimensions(1280, 720, rw, rh);
    REQUIRE(rw == 960);
    REQUIRE(rh == 540);
    REQUIRE(drc.status_label(1280, 720) == "75% 960x540");

    const auto low = neon::render::GraphicsSettings::for_preset(neon::render::GraphicsQualityPreset::Low);
    REQUIRE(low.dynamic_resolution);
    REQUIRE(low.upscale_sharpness > 0.0f);
}

TEST_CASE("PrefabLibrary roundtrips JSON, scatters instances, and batches draws", "[prefab]") {
    neon::scene::PrefabLibrary lib;
    lib.register_defaults();
    REQUIRE(lib.count() >= 7);

    const fs::path file = fs::temp_directory_path() / "neon_prefabs_test.json";
    REQUIRE(lib.save_json(file.string()));

    neon::scene::PrefabLibrary reloaded;
    REQUIRE(reloaded.load_json(file.string()));
    REQUIRE(reloaded.get("pine_tree") != nullptr);
    std::error_code ec;
    fs::remove(file, ec);

    neon::scene::Scene scene("Forest");
    const auto trees = reloaded.scatter(scene, "pine_tree", {0, 0, 0}, 30.0f, 32, 42);
    REQUIRE(trees.size() == 32);

    neon::scene::InstanceBatchBuilder builder;
    const neon::usize collected = builder.collect_from_scene(scene);
    REQUIRE(collected == 32);
    REQUIRE(builder.batch_count() == 1);
    REQUIRE(builder.average_batch_size() == Catch::Approx(32.0f));

    // Distance culling reduces distant props.
    const neon::usize culled = builder.collect_from_scene(scene, {1000, 0, 1000}, 50.0f);
    REQUIRE(culled == 0);
}

TEST_CASE("Skeletal animation blends clips, transitions states, and skins vertices", "[skeletal]") {
    neon::ecs::Skeleton skel;
    skel.name = "ArmRig";
    neon::ecs::Joint root;
    root.name = "root";
    root.parent_index = -1;
    neon::ecs::Joint tip;
    tip.name = "tip";
    tip.parent_index = 0;
    tip.bind_local.translation = {0, 1, 0};
    tip.inverse_bind = neon::math::Mat4::translation({0, -1, 0});
    skel.joints = {root, tip};

    neon::ecs::AnimationClip idle;
    idle.name = "idle";
    idle.duration = 1.0f;
    idle.looping = true;
    neon::ecs::AnimationChannel idle_ch;
    idle_ch.joint_index = 1;
    idle_ch.translations = {{0.0f, {0, 1, 0}}, {1.0f, {0, 1, 0}}};
    idle.channels.push_back(idle_ch);

    neon::ecs::AnimationClip reach;
    reach.name = "reach";
    reach.duration = 1.0f;
    reach.looping = true;
    neon::ecs::AnimationChannel reach_ch;
    reach_ch.joint_index = 1;
    reach_ch.translations = {{0.0f, {2, 1, 0}}, {1.0f, {2, 1, 0}}};
    reach.channels.push_back(reach_ch);

    neon::ecs::AnimStateMachine sm;
    sm.add_state({"idle", &idle, 1.0f, true});
    sm.add_state({"reach", &reach, 1.0f, true});
    sm.add_transition({"idle", "reach", 0.5f, "speed", false, false, false, 0.5f, neon::ecs::ConditionOp::Greater});

    neon::ecs::SkeletonPose pose;
    sm.update(skel, 0.1f, pose);
    REQUIRE(sm.current_state() == "idle");
    REQUIRE(pose.locals[1].translation.x == Catch::Approx(0.0f));

    sm.set_float("speed", 1.2f);
    sm.update(skel, 0.25f, pose); // halfway through 0.5s blend
    REQUIRE(sm.current_state() == "reach");
    REQUIRE(sm.is_blending());
    REQUIRE(pose.locals[1].translation.x == Catch::Approx(1.0f).margin(0.05f));

    sm.update(skel, 0.5f, pose); // finish blend
    REQUIRE_FALSE(sm.is_blending());
    REQUIRE(pose.locals[1].translation.x == Catch::Approx(2.0f).margin(0.01f));

    neon::ecs::SkinnedVertex v;
    v.position = {0, 1, 0};
    v.normal = {0, 1, 0};
    v.joints = {1, 0, 0, 0};
    v.weights = {1.0f, 0, 0, 0};
    std::vector<neon::math::Vec3> out_p, out_n;
    neon::ecs::skin_vertices_cpu({v}, pose.skin_matrices, out_p, out_n);
    REQUIRE(out_p[0].x == Catch::Approx(2.0f).margin(0.01f));
    REQUIRE(out_p[0].y == Catch::Approx(1.0f).margin(0.01f));
}

TEST_CASE("TriggerGraph executes presets, JSON roundtrip, and rule scripts", "[triggers]") {
    auto g = neon::scripting::TriggerGraph::make_preset("locked_door");
    REQUIRE(g.validate());

    auto locked = g.fire(neon::scripting::TriggerNodeKind::OnInteract, "door_01");
    REQUIRE(locked.size() == 1);
    REQUIRE(locked[0].action == "set_dialogue");

    g.blackboard().set_bool("has_key", true);
    auto opened = g.fire(neon::scripting::TriggerNodeKind::OnInteract, "door_01");
    REQUIRE(opened.size() == 2);
    REQUIRE(opened[0].action == "open_door");
    REQUIRE(opened[1].action == "play_sound");
    REQUIRE(g.blackboard().get_bool("door_01.open"));

    const fs::path file = fs::temp_directory_path() / "neon_trigger_test.triggers.json";
    REQUIRE(g.save(file.string()));
    neon::scripting::TriggerGraph loaded;
    REQUIRE(loaded.load(file.string()));
    REQUIRE(loaded.node_count() == g.node_count());
    std::error_code ec;
    fs::remove(file, ec);

    neon::scripting::TriggerGraph compiled;
    REQUIRE(neon::scripting::compile_script_rules(
        "# Pickup rule\nwhen pickup coin_01 -> add_score score 25; play_sound sfx_coin\n",
        compiled));
    auto res = compiled.fire(neon::scripting::TriggerNodeKind::OnPickup, "coin_01");
    REQUIRE(res.size() == 2);
    REQUIRE(compiled.blackboard().get_number("score") == Catch::Approx(25.0));
}

TEST_CASE("GLB decoder extracts skin skeleton and animation clips", "[glb][skeletal]") {
    // Build a minimal valid GLB 2.0 with 1 joint, 1 skin, 1 animation (2 keyframes).
    std::vector<neon::u8> bin;
    auto append_floats = [&](const std::vector<float>& fs) {
        const size_t offset = bin.size();
        bin.resize(offset + fs.size() * 4);
        std::memcpy(bin.data() + offset, fs.data(), fs.size() * 4);
        return offset;
    };
    const size_t off_t = append_floats({0.0f, 1.0f});
    const size_t off_pos = append_floats({0.0f, 0.0f, 0.0f, 3.0f, 0.0f, 0.0f});

    std::string json_str = R"({
        "asset": {"version": "2.0"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"name": "hip", "translation": [0, 0, 0]}],
        "skins": [{"name": "TestRig", "joints": [0]}],
        "buffers": [{"byteLength": )" + std::to_string(bin.size()) + R"(}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": )" + std::to_string(off_t) + R"(, "byteLength": 8},
            {"buffer": 0, "byteOffset": )" + std::to_string(off_pos) + R"(, "byteLength": 24}
        ],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": 2, "type": "SCALAR"},
            {"bufferView": 1, "componentType": 5126, "count": 2, "type": "VEC3"}
        ],
        "animations": [{
            "name": "slide",
            "samplers": [{"input": 0, "output": 1}],
            "channels": [{"sampler": 0, "target": {"node": 0, "path": "translation"}}]
        }]
    })";
    while (json_str.size() % 4 != 0) json_str.push_back(' ');
    while (bin.size() % 4 != 0) bin.push_back(0);

    std::vector<neon::u8> glb;
    auto push_u32 = [&](neon::u32 v) {
        glb.push_back(static_cast<neon::u8>(v & 0xFF));
        glb.push_back(static_cast<neon::u8>((v >> 8) & 0xFF));
        glb.push_back(static_cast<neon::u8>((v >> 16) & 0xFF));
        glb.push_back(static_cast<neon::u8>((v >> 24) & 0xFF));
    };
    const neon::u32 total = 12 + 8 + static_cast<neon::u32>(json_str.size()) + 8 + static_cast<neon::u32>(bin.size());
    push_u32(0x46546C67u); // glTF
    push_u32(2);
    push_u32(total);
    push_u32(static_cast<neon::u32>(json_str.size()));
    push_u32(0x4E4F534Au); // JSON
    glb.insert(glb.end(), json_str.begin(), json_str.end());
    push_u32(static_cast<neon::u32>(bin.size()));
    push_u32(0x004E4942u); // BIN
    glb.insert(glb.end(), bin.begin(), bin.end());

    neon::render::GlbDocument doc;
    std::string err;
    REQUIRE(neon::render::decode_glb(glb, doc, &err));
    REQUIRE(doc.skeletons.size() == 1);
    REQUIRE(doc.skeletons[0].name == "TestRig");
    REQUIRE(doc.skeletons[0].joint_count() == 1);
    REQUIRE(doc.animations.size() == 1);
    REQUIRE(doc.animations[0].name == "slide");
    REQUIRE(doc.animations[0].duration == Catch::Approx(1.0f));

    std::vector<neon::ecs::JointTransform> locals;
    doc.animations[0].sample(doc.skeletons[0], 0.5f, locals);
    REQUIRE(locals[0].translation.x == Catch::Approx(1.5f));
}
