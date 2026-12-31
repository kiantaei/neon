// Open-world chunk streaming: grid math, hysteresis, activation budgets,
// resident caps, scene splitting and manifest round-trips.
#include "catch_amalgamated.hpp"

#include "core/platform/fs.h"
#include "scene/prefab.h"
#include "scene/streaming.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>

using namespace neon::scene;
using neon::f32;
using neon::math::Vec3;

namespace {

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        path = std::filesystem::temp_directory_path() /
               ("neon-stream-test-" + std::to_string(reinterpret_cast<unsigned long long>(this)));
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    std::string str() const { return path.generic_string(); }
};

bool near(f32 a, f32 b, f32 eps = 0.01f) { return std::abs(a - b) <= eps; }

} // namespace

TEST_CASE("streaming chunk grid math handles negatives", "[streaming]") {
    WorldStreamer s(StreamingConfig{64.0f, 96.0f, 144.0f, 2, 0, 0});
    REQUIRE(s.chunk_at(Vec3(0, 0, 0)) == ChunkCoord{0, 0});
    REQUIRE(s.chunk_at(Vec3(63.9f, 0, 63.9f)) == ChunkCoord{0, 0});
    REQUIRE(s.chunk_at(Vec3(64, 0, 64)) == ChunkCoord{1, 1});
    REQUIRE(s.chunk_at(Vec3(-0.1f, 0, -1)) == ChunkCoord{-1, -1});
    REQUIRE(s.chunk_at(Vec3(-64, 0, -64)) == ChunkCoord{-1, -1});
    REQUIRE(s.chunk_at(Vec3(-64.1f, 0, 128)) == ChunkCoord{-2, 2});
    const Vec3 c = s.chunk_center(ChunkCoord{-1, 2});
    REQUIRE(near(c.x, -32.0f));
    REQUIRE(near(c.z, 160.0f));
    REQUIRE(near(s.distance_to_chunk(ChunkCoord{0, 0}, Vec3(10, 0, 10)), 0.0f));
    REQUIRE(near(s.distance_to_chunk(ChunkCoord{1, 0}, Vec3(10, 0, 10)), 54.0f));
    REQUIRE(near(s.distance_to_chunk(ChunkCoord{-1, -1}, Vec3(0, 0, 0)), 0.0f));
}

TEST_CASE("streaming config clamps and enforces hysteresis", "[streaming]") {
    StreamingConfig c{64.0f, 100.0f, 50.0f, 0, 0, 0}; // unload < load: invalid
    const StreamingConfig fixed = c.clamped();
    REQUIRE(fixed.unload_radius > fixed.load_radius);
    REQUIRE(fixed.max_loads_per_update >= 1);
    StreamingConfig bad{0.0f, -5.0f, std::numeric_limits<f32>::quiet_NaN(), 2, 0, 0};
    const StreamingConfig fixed2 = bad.clamped();
    REQUIRE(fixed2.chunk_size >= 4.0f);
    REQUIRE(fixed2.load_radius >= 0.0f);
    REQUIRE(fixed2.unload_radius > fixed2.load_radius);
}

TEST_CASE("streaming loads around player and unloads behind with hysteresis", "[streaming]") {
    TempDir dir;
    // 3x3 chunks, each with one entity at its centre.
    for (int x = -1; x <= 1; ++x) {
        for (int z = -1; z <= 1; ++z) {
            Scene chunk("c");
            const auto e = chunk.create_entity("only");
            neon::math::Transform t;
            t.position = Vec3((x + 0.5f) * 64.0f, 0, (z + 0.5f) * 64.0f);
            chunk.world().add_component<neon::math::Transform>(e, t);
            REQUIRE(chunk.save(dir.str() + "/chunk_" + std::to_string(x) + "_" +
                               std::to_string(z) + ".scene.json"));
        }
    }
    WorldStreamer streamer(StreamingConfig{64.0f, 96.0f, 144.0f, 10, 0, 0});
    for (int x = -1; x <= 1; ++x)
        for (int z = -1; z <= 1; ++z) {
            WorldChunk wc;
            wc.coord = {x, z};
            wc.scene = dir.str() + "/chunk_" + std::to_string(x) + "_" + std::to_string(z) + ".scene.json";
            streamer.add_chunk(std::move(wc));
        }
    Scene world("world");
    streamer.attach_scene(&world);

    // At the centre chunk, all 9 centres are within 96 m (diagonals ~90.5 m).
    StreamUpdateResult r = streamer.update(Vec3(32, 0, 32));
    REQUIRE(r.loaded_now == 9);
    REQUIRE(r.resident_chunks == 9);
    REQUIRE(r.resident_entities == 9);
    REQUIRE(world.entity_count() == 9);

    // Move to x=100: the west-middle chunk centre is ~132 m away - beyond
    // the 96 m load radius but inside the 144 m unload radius, so it stays
    // resident (hysteresis). The two west corners are ~161 m away, past the
    // unload radius, so exactly those unload.
    r = streamer.update(Vec3(100, 0, 32));
    REQUIRE(r.unloaded_now == 2);
    REQUIRE(r.resident_chunks == 7);
    REQUIRE(streamer.is_resident(ChunkCoord{-1, 0}));
    REQUIRE_FALSE(streamer.is_resident(ChunkCoord{-1, -1}));

    // Move far east beyond every chunk: all remaining chunks unload.
    r = streamer.update(Vec3(300, 0, 32));
    REQUIRE(r.unloaded_now == 7);
    REQUIRE(r.resident_chunks == 0);
    REQUIRE(world.entity_count() == 0);
    REQUIRE(streamer.state(ChunkCoord{-1, 0}) == ChunkState::Unloaded);
    REQUIRE(streamer.state(ChunkCoord{0, 0}) == ChunkState::Unloaded);
    REQUIRE(streamer.state(ChunkCoord{9, 9}) == ChunkState::Missing);

    // Returning reloads cleanly with no duplicate-name failures.
    r = streamer.update(Vec3(32, 0, 32));
    REQUIRE(r.loaded_now == 9);
    REQUIRE(world.entity_count() == 9);
    REQUIRE(streamer.last_error().empty());
}

TEST_CASE("streaming activation budget keeps nearest chunks first", "[streaming]") {
    WorldStreamer streamer(StreamingConfig{64.0f, 500.0f, 700.0f, 1, 0, 0});
    PrefabLibrary lib;
    lib.register_defaults();
    streamer.set_prefab_library(&lib);
    for (int x = 0; x < 5; ++x) {
        WorldChunk wc;
        wc.coord = {x, 0};
        wc.placements.push_back(ChunkPlacement{"pine_tree", Vec3(x * 64.0f + 32, 0, 32), 0.0f, 1.0f});
        streamer.add_chunk(std::move(wc));
    }
    Scene world("world");
    streamer.attach_scene(&world);

    StreamUpdateResult r = streamer.update(Vec3(32, 0, 32));
    REQUIRE(r.loaded_now == 1);
    REQUIRE(r.pending == 4);
    REQUIRE(streamer.is_resident(ChunkCoord{0, 0})); // nearest first
    REQUIRE_FALSE(streamer.is_resident(ChunkCoord{4, 0}));

    for (int i = 0; i < 4; ++i) r = streamer.update(Vec3(32, 0, 32));
    REQUIRE(r.resident_chunks == 5);
    REQUIRE(r.pending == 0);
    REQUIRE(world.entity_count() == 5);
}

TEST_CASE("streaming resident entity cap sheds farthest chunks", "[streaming]") {
    WorldStreamer streamer(StreamingConfig{64.0f, 500.0f, 700.0f, 10, 2, 0});
    PrefabLibrary lib;
    lib.register_defaults();
    streamer.set_prefab_library(&lib);
    for (int x = 0; x < 4; ++x) {
        WorldChunk wc;
        wc.coord = {x, 0};
        wc.placements.push_back(ChunkPlacement{"pine_tree", Vec3(x * 64.0f + 32, 0, 32), 0.0f, 1.0f});
        streamer.add_chunk(std::move(wc));
    }
    Scene world("world");
    streamer.attach_scene(&world);
    const StreamUpdateResult r = streamer.update(Vec3(32, 0, 32));
    REQUIRE(r.resident_entities == 2);
    REQUIRE(r.resident_chunks == 2);
    REQUIRE(streamer.is_resident(ChunkCoord{0, 0})); // nearest kept
    REQUIRE(streamer.is_resident(ChunkCoord{1, 0}));
    REQUIRE_FALSE(streamer.is_resident(ChunkCoord{3, 0}));
    REQUIRE(world.entity_count() == 2);
}

TEST_CASE("streaming prefab placements tag entities and unload cleanly", "[streaming]") {
    WorldStreamer streamer(StreamingConfig{64.0f, 96.0f, 144.0f, 10, 0, 0});
    PrefabLibrary lib;
    lib.register_defaults();
    streamer.set_prefab_library(&lib);
    WorldChunk wc;
    wc.coord = {2, -1};
    wc.placements.push_back(ChunkPlacement{"pine_tree", Vec3(160, 0, -32), 0.5f, 1.0f});
    streamer.add_chunk(std::move(wc));
    Scene world("world");
    streamer.attach_scene(&world);

    REQUIRE(streamer.activate_chunk(ChunkCoord{2, -1}));
    REQUIRE(world.entity_count() == 1);
    bool saw_tag = false;
    world.world().view<StreamedChunk>([&](neon::ecs::Entity, const StreamedChunk& tag) {
        saw_tag = (tag.coord == ChunkCoord{2, -1});
    });
    REQUIRE(saw_tag);
    REQUIRE(streamer.deactivate_chunk(ChunkCoord{2, -1}));
    REQUIRE(world.entity_count() == 0);
    REQUIRE_FALSE(streamer.deactivate_chunk(ChunkCoord{2, -1}));
}

TEST_CASE("streaming failed chunk loads roll back without partial entities", "[streaming]") {
    WorldStreamer streamer(StreamingConfig{64.0f, 96.0f, 144.0f, 10, 0, 0});
    WorldChunk wc;
    wc.coord = {0, 0};
    wc.scene = "does_not_exist.scene.json";
    streamer.add_chunk(std::move(wc));
    Scene world("world");
    streamer.attach_scene(&world);
    REQUIRE_FALSE(streamer.activate_chunk(ChunkCoord{0, 0}));
    REQUIRE_FALSE(streamer.last_error().empty());
    REQUIRE(world.entity_count() == 0);
    REQUIRE_FALSE(streamer.is_resident(ChunkCoord{0, 0}));
}

TEST_CASE("streaming split_scene_into_chunks writes loadable chunks and manifest", "[streaming]") {
    TempDir dir;
    Scene big("BigWorld");
    auto add = [&](const char* name, f32 x, f32 z) {
        const auto e = big.create_entity(name);
        neon::math::Transform t;
        t.position = Vec3(x, 1.0f, z);
        big.world().add_component<neon::math::Transform>(e, t);
    };
    add("a", 10, 10);        // chunk 0,0
    add("b", 70, 10);        // chunk 1,0
    add("c", -10, -10);      // chunk -1,-1
    add("d", 200, 200);      // chunk 3,3
    const std::string out = dir.str() + "/chunks";
    ChunkSplitReport report = split_scene_into_chunks(big, out, 64.0f);
    REQUIRE(report.ok);
    REQUIRE(report.chunks_written == 4);
    REQUIRE(report.entities_placed == 4);
    REQUIRE(neon::fs::exists(out + "/world.json"));
    REQUIRE(neon::fs::exists(out + "/chunk_-1_-1.scene.json"));

    // The written manifest drives the streamer end-to-end.
    WorldStreamer streamer;
    std::string err;
    REQUIRE(load_world_manifest(streamer, out + "/world.json", &err));
    REQUIRE(streamer.chunk_count() == 4);
    REQUIRE(near(streamer.config().chunk_size, 64.0f));
    Scene world("world");
    streamer.attach_scene(&world);
    const StreamUpdateResult r = streamer.update(Vec3(10, 0, 10));
    REQUIRE(r.resident_chunks >= 1);
    REQUIRE(streamer.is_resident(ChunkCoord{0, 0}));
    REQUIRE(world.entity_count() == r.resident_entities);
}

TEST_CASE("streaming manifest validation rejects bad documents", "[streaming]") {
    WorldStreamer streamer;
    std::string err;
    REQUIRE_FALSE(streamer.load_manifest_json(
        neon::json::parse(R"({"format":"nope","version":1,"chunks":[]})"), "", &err));
    REQUIRE_FALSE(err.empty());
    REQUIRE_FALSE(streamer.load_manifest_json(
        neon::json::parse(R"({"format":"neon.world","version":9,"chunks":[]})"), "", &err));
    REQUIRE_FALSE(streamer.load_manifest_json(
        neon::json::parse(R"({"format":"neon.world","version":1,"chunks":[{"x":0,"z":0}]})"), "", &err));
    REQUIRE_FALSE(streamer.load_manifest_json(
        neon::json::parse(R"({"format":"neon.world","version":1,"chunks":[{"x":0,"z":0,"scene":"a.json"},{"x":0,"z":0,"scene":"b.json"}]})"), "", &err));
    REQUIRE(streamer.load_manifest_json(
        neon::json::parse(R"({"format":"neon.world","version":1,"chunk_size":32,"chunks":[{"x":0,"z":0,"scene":"a.json"}]})"), "", &err));
    REQUIRE(streamer.chunk_count() == 1);
    REQUIRE(near(streamer.config().chunk_size, 32.0f));
}
