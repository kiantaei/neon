// =============================================================================
// NEON Engine - open-world chunk streaming
// =============================================================================
// A large map is split into square XZ chunks (for example 64x64 m cells).
// Only the chunks around the player stay loaded in the ECS world; chunks
// behind the player are unloaded and their memory is freed, which keeps an
// 8 GB laptop smooth in a world that feels huge.
//
// The design is built around three low-spec rules:
//   1. Hysteresis - a chunk loads at `load_radius` but only unloads beyond
//      `unload_radius` (strictly larger), so walking back and forth across a
//      border never thrashes loads/unloads.
//   2. Budget - at most `max_loads_per_update` chunks are activated per
//      update and at most `max_entities` entities are kept resident, so a
//      teleport or a fast vehicle never causes a multi-second hitch.
//   3. Nearest-first - pending chunks activate closest-to-player first, so
//      the area the player can actually see fills in before the periphery.
//
// Chunk content comes from a world manifest (`neon.world` JSON): each chunk
// references a scene file (any `neon.scene`) plus inline prefab placements.
// Loading is synchronous file IO + entity creation on the calling thread;
// `update()` bounds how much of it happens per frame. Games that need IO off
// the main thread can pre-warm with `jobs::JobSystem` and call
// `activate_chunk()` themselves - the residency bookkeeping is identical.
//
// The engine, the exported game and DLLs stay fully native: chunk files are
// plain JSON data beside the exe, exactly like scenes today.
// =============================================================================
#pragma once

#include "core/math/transform.h"
#include "core/types.h"
#include "ecs/entity.h"
#include "scene/scene.h"
#include "serialization/json.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace neon {
namespace scene {

class PrefabLibrary;

// Integer chunk coordinate on the XZ grid. The world is divided into square
// cells of `chunk_size` metres; chunk (0,0) spans [0,size) x [0,size).
struct ChunkCoord {
    i32 x = 0;
    i32 z = 0;
    bool operator==(const ChunkCoord& o) const { return x == o.x && z == o.z; }
    bool operator<(const ChunkCoord& o) const { return x != o.x ? x < o.x : z < o.z; }
};

// One prefab placement inside a chunk (world-space, baked at authoring time).
struct ChunkPlacement {
    std::string prefab;
    math::Vec3 position{0, 0, 0};
    f32 yaw_radians = 0.0f;
    f32 scale = 1.0f;
};

// A single chunk of the world: a scene file plus inline placements. `resident`
// is runtime state owned by WorldStreamer (true while its entities exist).
struct WorldChunk {
    ChunkCoord coord{};
    std::string scene; // project-relative .scene.json path, may be empty
    std::string name;  // optional label for tools/logs
    std::vector<ChunkPlacement> placements;
    bool resident = false;
};

// Streaming tunables. Defaults target an 8 GB / integrated-GPU laptop:
// 64 m chunks, a 3x3 fully-loaded neighbourhood, gentle activation budget.
struct StreamingConfig {
    f32 chunk_size = 64.0f;      // metres per chunk edge (XZ)
    f32 load_radius = 96.0f;     // chunk centre within this distance loads
    f32 unload_radius = 144.0f;  // chunk centre beyond this unloads (> load)
    u32 max_loads_per_update = 2; // activation budget per update() call
    usize max_entities = 20000;  // hard resident-entity budget (0 = unlimited)
    usize max_resident_chunks = 0; // hard resident-chunk budget (0 = unlimited)

    // Clamps ranges and enforces the hysteresis invariant
    // (unload_radius strictly greater than load_radius).
    StreamingConfig clamped() const;
};

enum class ChunkState { Unloaded, Resident, Missing };

// Result of one streamer update: what changed this call, for HUD/profiler.
struct StreamUpdateResult {
    usize loaded_now = 0;
    usize unloaded_now = 0;
    usize pending = 0; // wanted but over budget
    usize resident_chunks = 0;
    usize resident_entities = 0;
    bool budget_capped = false;
};

// Marker component on every entity a chunk spawns, so tools (and
// InstanceBatchBuilder-style passes) can tell streamed content apart.
struct StreamedChunk {
    ChunkCoord coord{};
};

// Splits one big scene into per-chunk scene files + a manifest. Entities are
// assigned to the chunk containing their XZ position; entities without a
// transform are skipped (reported via `skipped`). The source scene is never
// modified. Chunk files use the standard `neon.scene` format, so the IDE
// scene pane and the native export treat them like any other level file.
struct ChunkSplitReport {
    usize chunks_written = 0;
    usize entities_placed = 0;
    usize entities_skipped = 0;
    bool ok = false;
    std::string error;
};
ChunkSplitReport split_scene_into_chunks(const Scene& source, const std::string& out_dir,
                                         f32 chunk_size, std::string* error = nullptr);

// Runtime streamer. Owns chunk residency inside one target Scene: activating
// a chunk merges its scene file (and prefab placements) into the target with
// collision-safe entity names; deactivating destroys exactly those entities.
class WorldStreamer {
public:
    explicit WorldStreamer(StreamingConfig config = {});

    const StreamingConfig& config() const { return config_; }
    void set_config(const StreamingConfig& config) { config_ = config.clamped(); }

    // Chunk grid helpers (also used by tools/tests).
    ChunkCoord chunk_at(const math::Vec3& position) const;
    math::Vec3 chunk_center(const ChunkCoord& coord) const;
    // Inclusive XZ distance from `position` to the chunk's square area
    // (0 when inside). Used for nearest-first ordering.
    f32 distance_to_chunk(const ChunkCoord& coord, const math::Vec3& position) const;

    // Manifest + chunk registry.
    bool load_manifest(const std::string& path, std::string* error = nullptr);
    bool load_manifest_json(const json::Value& value, const std::string& base_dir,
                            std::string* error = nullptr);
    json::Value manifest_json() const;
    void add_chunk(WorldChunk chunk); // replaces any chunk with the same coord
    void clear_chunks();
    usize chunk_count() const { return chunks_.size(); }
    const WorldChunk* find_chunk(const ChunkCoord& coord) const;
    std::vector<ChunkCoord> chunk_coords() const;

    // Binds the scene chunks stream into. Call before update(); switching
    // scenes unloads everything first so no entities leak across levels.
    void attach_scene(Scene* scene);
    Scene* scene() { return scene_; }
    const Scene* scene() const { return scene_; }

    // Registers the prefab library used for inline placements (optional;
    // scene-file chunks work without it).
    void set_prefab_library(const PrefabLibrary* library) { prefabs_ = library; }

    // One streaming step around `player_pos`: activate wanted chunks
    // (nearest first, within budget), unload chunks beyond the unload
    // radius (or over the entity/chunk budgets, farthest first).
    StreamUpdateResult update(const math::Vec3& player_pos);

    // Immediate activation/deactivation (teleports, pre-warming from jobs).
    // Returns false when the chunk is unknown or its scene file fails to
    // load; failures are kept in last_error() and never leave partial
    // entities behind.
    bool activate_chunk(const ChunkCoord& coord);
    bool deactivate_chunk(const ChunkCoord& coord);
    void unload_all();

    ChunkState state(const ChunkCoord& coord) const;
    bool is_resident(const ChunkCoord& coord) const;
    usize resident_chunk_count() const;
    usize resident_entity_count() const;
    usize pending_count() const { return pending_.size(); }
    const std::string& last_error() const { return last_error_; }

    // Chunks the player wants loaded right now (within load radius), sorted
    // nearest-first. Pure query - does not change residency.
    std::vector<ChunkCoord> wanted_chunks(const math::Vec3& player_pos) const;

    json::Value to_json() const; // snapshot for HUD/profiler/tools

private:
    struct ResidentChunk {
        std::vector<ecs::Entity> entities;
        usize entity_count = 0;
    };

    bool wants_load(const WorldChunk& chunk, const math::Vec3& player_pos) const;
    bool wants_unload(const WorldChunk& chunk, const math::Vec3& player_pos) const;
    std::string chunk_scene_path(const WorldChunk& chunk) const;
    void note_error(const std::string& message) { last_error_ = message; }

    StreamingConfig config_;
    std::map<ChunkCoord, WorldChunk> chunks_;
    std::map<ChunkCoord, ResidentChunk> residents_;
    std::vector<ChunkCoord> pending_; // wanted but over budget, nearest-first
    Scene* scene_ = nullptr;
    const PrefabLibrary* prefabs_ = nullptr;
    std::string manifest_dir_;
    std::string last_error_;
    usize resident_entities_ = 0;
};

// Convenience: build a streamer + manifest from a directory of chunk files
// written by split_scene_into_chunks() (manifest at `<dir>/world.json`).
bool load_world_manifest(WorldStreamer& streamer, const std::string& manifest_path,
                         std::string* error = nullptr);

} // namespace scene
} // namespace neon
