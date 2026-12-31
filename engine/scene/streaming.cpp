// =============================================================================
// NEON Engine - open-world chunk streaming implementation
// =============================================================================
#include "scene/streaming.h"

#include "core/platform/fs.h"
#include "scene/prefab.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>
#include <utility>

namespace neon {
namespace scene {
namespace {

bool fail(std::string* error, const std::string& message) {
    if (error) *error = message;
    return false;
}

bool finite3(const math::Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

i32 chunk_index_for(f32 value, f32 size) {
    // floor division that is correct for negative coordinates:
    // value -1 with size 64 belongs to chunk -1 ([-64, 0)), not chunk 0.
    const f32 q = std::floor(value / size);
    if (!std::isfinite(q)) return 0;
    const f64 clamped = std::max<f64>(std::min<f64>(q, 1000000000.0), -1000000000.0);
    return static_cast<i32>(clamped);
}

f32 clamp_finite(f32 v, f32 lo, f32 hi, f32 fallback) {
    return std::isfinite(v) ? std::max(lo, std::min(hi, v)) : fallback;
}

std::string join_path(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    return fs::join(a, b);
}

bool is_absolute_path(const std::string& p) {
    if (p.empty()) return false;
    if (p[0] == '/' || p[0] == '\\') return true;
    return p.size() > 2 && p[1] == ':' && (p[2] == '/' || p[2] == '\\');
}

// Entity names inside one chunk must be unique in the target scene, and the
// scene loader rejects duplicates. Prefix with the chunk coord and de-dupe
// against the live scene so streamed content can never collide with (or be
// rejected because of) hand-placed entities.
void collect_scene_names(const Scene& scene, std::unordered_set<std::string>& names) {
    auto& world = const_cast<ecs::World&>(scene.world());
    world.view<Name>([&](ecs::Entity, const Name& n) { names.insert(n.value); });
}

std::string unique_name(const std::string& wanted, std::unordered_set<std::string>& taken) {
    if (taken.insert(wanted).second) return wanted;
    for (u32 i = 1;; ++i) {
        std::string candidate = wanted + "#" + std::to_string(i);
        if (taken.insert(candidate).second) return candidate;
    }
}

} // namespace

WorldStreamer::WorldStreamer(StreamingConfig config) : config_(config.clamped()) {}

StreamingConfig StreamingConfig::clamped() const {
    StreamingConfig c = *this;
    c.chunk_size = clamp_finite(c.chunk_size, 4.0f, 4096.0f, 64.0f);
    c.load_radius = clamp_finite(c.load_radius, 0.0f, 100000.0f, 96.0f);
    // Hysteresis invariant: unload radius is always strictly beyond load.
    c.unload_radius = clamp_finite(c.unload_radius, 0.0f, 200000.0f, c.load_radius * 1.5f);
    if (c.unload_radius <= c.load_radius) c.unload_radius = c.load_radius * 1.5f + 1.0f;
    if (c.max_loads_per_update == 0) c.max_loads_per_update = 1;
    return c;
}

// ---------------------------------------------------------------------------
// Chunk grid math
// ---------------------------------------------------------------------------

ChunkCoord WorldStreamer::chunk_at(const math::Vec3& position) const {
    const f32 size = config_.chunk_size;
    return ChunkCoord{chunk_index_for(position.x, size), chunk_index_for(position.z, size)};
}

math::Vec3 WorldStreamer::chunk_center(const ChunkCoord& coord) const {
    const f32 size = config_.chunk_size;
    return math::Vec3((static_cast<f32>(coord.x) + 0.5f) * size, 0.0f,
                      (static_cast<f32>(coord.z) + 0.5f) * size);
}

f32 WorldStreamer::distance_to_chunk(const ChunkCoord& coord, const math::Vec3& position) const {
    const f32 size = config_.chunk_size;
    const f32 min_x = static_cast<f32>(coord.x) * size;
    const f32 min_z = static_cast<f32>(coord.z) * size;
    const f32 dx = std::max({min_x - position.x, 0.0f, position.x - (min_x + size)});
    const f32 dz = std::max({min_z - position.z, 0.0f, position.z - (min_z + size)});
    return std::sqrt(dx * dx + dz * dz);
}

bool WorldStreamer::wants_load(const WorldChunk& chunk, const math::Vec3& player_pos) const {
    math::Vec3 d = chunk_center(chunk.coord) - player_pos;
    d.y = 0.0f;
    return d.length() <= config_.load_radius;
}

bool WorldStreamer::wants_unload(const WorldChunk& chunk, const math::Vec3& player_pos) const {
    math::Vec3 d = chunk_center(chunk.coord) - player_pos;
    d.y = 0.0f;
    return d.length() > config_.unload_radius;
}

// ---------------------------------------------------------------------------
// Manifest
// ---------------------------------------------------------------------------

json::Value WorldStreamer::manifest_json() const {
    json::Value root(json::Type::Object);
    root["format"] = json::Value("neon.world");
    root["version"] = json::Value(1);
    root["chunk_size"] = json::Value(static_cast<double>(config_.chunk_size));
    root["load_radius"] = json::Value(static_cast<double>(config_.load_radius));
    root["unload_radius"] = json::Value(static_cast<double>(config_.unload_radius));
    root["max_loads_per_update"] = json::Value(static_cast<double>(config_.max_loads_per_update));
    root["max_entities"] = json::Value(static_cast<double>(config_.max_entities));
    root["max_resident_chunks"] = json::Value(static_cast<double>(config_.max_resident_chunks));

    json::Value arr(json::Type::Array);
    for (const auto& item : chunks_) {
        const WorldChunk& c = item.second;
        json::Value o(json::Type::Object);
        o["x"] = json::Value(static_cast<double>(c.coord.x));
        o["z"] = json::Value(static_cast<double>(c.coord.z));
        if (!c.scene.empty()) o["scene"] = json::Value(c.scene);
        if (!c.name.empty()) o["name"] = json::Value(c.name);
        json::Value placements(json::Type::Array);
        for (const auto& p : c.placements) {
            json::Value po(json::Type::Object);
            po["prefab"] = json::Value(p.prefab);
            json::Value pos(json::Type::Array);
            pos.push_back(json::Value(static_cast<double>(p.position.x)));
            pos.push_back(json::Value(static_cast<double>(p.position.y)));
            pos.push_back(json::Value(static_cast<double>(p.position.z)));
            po["position"] = std::move(pos);
            po["yaw"] = json::Value(static_cast<double>(p.yaw_radians));
            po["scale"] = json::Value(static_cast<double>(p.scale));
            placements.push_back(std::move(po));
        }
        if (!placements.empty()) o["placements"] = std::move(placements);
        arr.push_back(std::move(o));
    }
    root["chunks"] = std::move(arr);
    return root;
}

bool WorldStreamer::load_manifest_json(const json::Value& value, const std::string& base_dir,
                                       std::string* error) {
    if (error) error->clear();
    if (!value.is_object()) return fail(error, "world manifest root must be an object");
    if (value["format"].as_string() != "neon.world")
        return fail(error, "unsupported world format (expected neon.world)");
    if (value["version"].as_int(-1) != 1) return fail(error, "unsupported world version");

    StreamingConfig cfg = config_;
    if (value.contains("chunk_size")) cfg.chunk_size = static_cast<f32>(value["chunk_size"].as_number(cfg.chunk_size));
    if (value.contains("load_radius")) cfg.load_radius = static_cast<f32>(value["load_radius"].as_number(cfg.load_radius));
    if (value.contains("unload_radius")) cfg.unload_radius = static_cast<f32>(value["unload_radius"].as_number(cfg.unload_radius));
    if (value.contains("max_loads_per_update"))
        cfg.max_loads_per_update = static_cast<u32>(std::max(1.0, value["max_loads_per_update"].as_number(2.0)));
    if (value.contains("max_entities"))
        cfg.max_entities = static_cast<usize>(std::max(0.0, value["max_entities"].as_number(0.0)));
    if (value.contains("max_resident_chunks"))
        cfg.max_resident_chunks = static_cast<usize>(std::max(0.0, value["max_resident_chunks"].as_number(0.0)));
    config_ = cfg.clamped();

    const json::Value& chunks = value["chunks"];
    if (!chunks.is_array()) return fail(error, "world manifest 'chunks' must be an array");

    std::map<ChunkCoord, WorldChunk> parsed;
    for (size_t i = 0; i < chunks.size(); ++i) {
        const json::Value& item = chunks[i];
        if (!item.is_object()) return fail(error, "world chunk must be an object");
        WorldChunk c;
        c.coord.x = item["x"].as_int(0);
        c.coord.z = item["z"].as_int(0);
        c.scene = item["scene"].as_string();
        c.name = item["name"].as_string();
        const json::Value& placements = item["placements"];
        if (placements.is_array()) {
            for (size_t j = 0; j < placements.size(); ++j) {
                const json::Value& po = placements[j];
                if (!po.is_object()) continue;
                ChunkPlacement p;
                p.prefab = po["prefab"].as_string();
                if (p.prefab.empty()) continue;
                const json::Value& pos = po["position"];
                if (pos.is_array() && pos.size() >= 3) {
                    p.position = math::Vec3(static_cast<f32>(pos[0].as_number()),
                                            static_cast<f32>(pos[1].as_number()),
                                            static_cast<f32>(pos[2].as_number()));
                }
                p.yaw_radians = static_cast<f32>(po["yaw"].as_number(0.0));
                p.scale = static_cast<f32>(po["scale"].as_number(1.0));
                if (finite3(p.position) && std::isfinite(p.yaw_radians) && std::isfinite(p.scale))
                    c.placements.push_back(std::move(p));
            }
        }
        if (c.scene.empty() && c.placements.empty())
            return fail(error, "world chunk has neither a scene nor placements");
        if (!parsed.emplace(c.coord, std::move(c)).second)
            return fail(error, "duplicate world chunk coordinate");
    }

    unload_all();
    chunks_ = std::move(parsed);
    manifest_dir_ = base_dir;
    return true;
}

bool WorldStreamer::load_manifest(const std::string& path, std::string* error) {
    if (error) error->clear();
    std::string contents;
    if (!fs::read_file(path, contents)) return fail(error, "could not read world manifest: " + path);
    std::string parse_error;
    const json::Value value = json::parse(contents, &parse_error);
    if (!parse_error.empty()) return fail(error, parse_error);
    return load_manifest_json(value, fs::dirname(path), error);
}

bool load_world_manifest(WorldStreamer& streamer, const std::string& manifest_path, std::string* error) {
    return streamer.load_manifest(manifest_path, error);
}

void WorldStreamer::add_chunk(WorldChunk chunk) {
    const ChunkCoord coord = chunk.coord;
    if (is_resident(coord)) deactivate_chunk(coord);
    chunks_[coord] = std::move(chunk);
}

void WorldStreamer::clear_chunks() {
    unload_all();
    chunks_.clear();
    pending_.clear();
}

const WorldChunk* WorldStreamer::find_chunk(const ChunkCoord& coord) const {
    const auto it = chunks_.find(coord);
    return it == chunks_.end() ? nullptr : &it->second;
}

std::vector<ChunkCoord> WorldStreamer::chunk_coords() const {
    std::vector<ChunkCoord> out;
    out.reserve(chunks_.size());
    for (const auto& item : chunks_) out.push_back(item.first);
    return out;
}

// ---------------------------------------------------------------------------
// Residency
// ---------------------------------------------------------------------------

void WorldStreamer::attach_scene(Scene* scene) {
    unload_all();
    scene_ = scene;
}

std::string WorldStreamer::chunk_scene_path(const WorldChunk& chunk) const {
    if (chunk.scene.empty() || is_absolute_path(chunk.scene)) return chunk.scene;
    return join_path(manifest_dir_, chunk.scene);
}

bool WorldStreamer::activate_chunk(const ChunkCoord& coord) {
    auto cit = chunks_.find(coord);
    if (cit == chunks_.end()) {
        note_error("unknown chunk");
        return false;
    }
    if (residents_.count(coord) != 0) return true;
    if (!scene_) {
        note_error("no scene attached to the streamer");
        return false;
    }
    WorldChunk& chunk = cit->second;

    std::vector<ecs::Entity> spawned;
    auto rollback = [&]() {
        for (const ecs::Entity e : spawned) scene_->destroy_entity(e);
        spawned.clear();
    };

    std::unordered_set<std::string> taken;
    collect_scene_names(*scene_, taken);
    const std::string prefix = "chunk[" + std::to_string(coord.x) + "," + std::to_string(coord.z) + "]/";

    // Scene-file content: merge a loaded copy into the target scene.
    if (!chunk.scene.empty()) {
        Scene incoming("chunk");
        std::string err;
        const std::string path = chunk_scene_path(chunk);
        if (!incoming.load(path, &err)) {
            note_error("chunk scene load failed (" + path + "): " + err);
            return false;
        }
        const std::vector<ecs::Entity> incoming_entities = incoming.world().entities();
        for (const ecs::Entity src : incoming_entities) {
            std::string wanted = prefix + "entity";
            if (incoming.world().has_component<Name>(src)) {
                const std::string& n = incoming.world().get_component<Name>(src).value;
                if (!n.empty()) wanted = prefix + n;
            }
            const ecs::Entity dst = scene_->create_entity(unique_name(wanted, taken));
            spawned.push_back(dst);
            if (incoming.world().has_component<math::Transform>(src)) {
                scene_->world().add_component<math::Transform>(
                    dst, incoming.world().get_component<math::Transform>(src));
            }
            scene_->world().add_component<StreamedChunk>(dst, StreamedChunk{coord});
        }
    }

    // Inline prefab placements.
    for (const ChunkPlacement& p : chunk.placements) {
        if (!prefabs_) {
            if (!spawned.empty()) rollback();
            note_error("chunk has prefab placements but no prefab library is set");
            return false;
        }
        PrefabSpawnOptions opts;
        opts.position = p.position;
        opts.yaw_radians = p.yaw_radians;
        opts.scale = math::Vec3(p.scale, p.scale, p.scale);
        opts.override_name = unique_name(prefix + p.prefab, taken);
        const ecs::Entity root = prefabs_->instantiate(*scene_, p.prefab, opts);
        if (!root.valid()) {
            rollback();
            note_error("unknown prefab in chunk: " + p.prefab);
            return false;
        }
        // instantiate() also created children named "<root>/..."; tag the
        // whole subtree by scanning for the prefix we just claimed.
        spawned.push_back(root);
        auto& world = scene_->world();
        world.view<Name>([&](ecs::Entity e, const Name& n) {
            if (n.value == opts.override_name ||
                n.value.rfind(opts.override_name + "/", 0) == 0) {
                if (!world.has_component<StreamedChunk>(e))
                    world.add_component<StreamedChunk>(e, StreamedChunk{coord});
                if (std::find(spawned.begin(), spawned.end(), e) == spawned.end())
                    spawned.push_back(e);
            }
        });
    }

    ResidentChunk resident;
    resident.entities = spawned;
    resident.entity_count = spawned.size();
    residents_[coord] = std::move(resident);
    resident_entities_ += spawned.size();
    chunk.resident = true;
    last_error_.clear();
    return true;
}

bool WorldStreamer::deactivate_chunk(const ChunkCoord& coord) {
    auto it = residents_.find(coord);
    if (it == residents_.end()) return false;
    if (scene_) {
        for (const ecs::Entity e : it->second.entities) scene_->destroy_entity(e);
    }
    resident_entities_ -= std::min(resident_entities_, it->second.entity_count);
    residents_.erase(it);
    if (auto cit = chunks_.find(coord); cit != chunks_.end()) cit->second.resident = false;
    pending_.erase(std::remove(pending_.begin(), pending_.end(), coord), pending_.end());
    return true;
}

void WorldStreamer::unload_all() {
    if (scene_) {
        for (auto& item : residents_)
            for (const ecs::Entity e : item.second.entities) scene_->destroy_entity(e);
    }
    residents_.clear();
    resident_entities_ = 0;
    pending_.clear();
    for (auto& item : chunks_) item.second.resident = false;
}

ChunkState WorldStreamer::state(const ChunkCoord& coord) const {
    if (residents_.count(coord) != 0) return ChunkState::Resident;
    if (chunks_.count(coord) == 0) return ChunkState::Missing;
    return ChunkState::Unloaded;
}

bool WorldStreamer::is_resident(const ChunkCoord& coord) const {
    return residents_.count(coord) != 0;
}

usize WorldStreamer::resident_chunk_count() const { return residents_.size(); }
usize WorldStreamer::resident_entity_count() const { return resident_entities_; }

std::vector<ChunkCoord> WorldStreamer::wanted_chunks(const math::Vec3& player_pos) const {
    std::vector<std::pair<f32, ChunkCoord>> scored;
    scored.reserve(chunks_.size());
    for (const auto& item : chunks_) {
        if (wants_load(item.second, player_pos))
            scored.emplace_back(distance_to_chunk(item.first, player_pos), item.first);
    }
    std::sort(scored.begin(), scored.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<ChunkCoord> out;
    out.reserve(scored.size());
    for (auto& s : scored) out.push_back(s.second);
    return out;
}

// ---------------------------------------------------------------------------
// Per-frame streaming step
// ---------------------------------------------------------------------------

StreamUpdateResult WorldStreamer::update(const math::Vec3& player_pos) {
    StreamUpdateResult result;
    if (!scene_ || !finite3(player_pos)) {
        result.resident_chunks = residents_.size();
        result.resident_entities = resident_entities_;
        result.pending = pending_.size();
        return result;
    }

    // 1) Unload chunks beyond the (larger) unload radius, farthest first.
    std::vector<std::pair<f32, ChunkCoord>> far;
    for (const auto& item : residents_) {
        const auto cit = chunks_.find(item.first);
        if (cit == chunks_.end() || wants_unload(cit->second, player_pos))
            far.emplace_back(distance_to_chunk(item.first, player_pos), item.first);
    }
    std::sort(far.begin(), far.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& item : far) {
        if (deactivate_chunk(item.second)) ++result.unloaded_now;
    }

    // 2) Enforce hard budgets even inside the unload radius: shed the
    //    farthest resident chunks until entity/chunk caps hold again.
    auto over_budget = [&]() {
        if (config_.max_resident_chunks > 0 && residents_.size() > config_.max_resident_chunks) return true;
        if (config_.max_entities > 0 && resident_entities_ > config_.max_entities) return true;
        return false;
    };
    while (over_budget() && !residents_.empty()) {
        ChunkCoord victim = residents_.begin()->first;
        f32 best = -1.0f;
        for (const auto& item : residents_) {
            const f32 d = distance_to_chunk(item.first, player_pos);
            if (d > best) { best = d; victim = item.first; }
        }
        if (!deactivate_chunk(victim)) break;
        ++result.unloaded_now;
    }

    // 3) Activate wanted chunks, nearest first, within the per-update budget
    //    and the hard caps. The rest stay pending for the next update.
    pending_ = wanted_chunks(player_pos);
    pending_.erase(std::remove_if(pending_.begin(), pending_.end(),
                                   [&](const ChunkCoord& c) { return is_resident(c); }),
                   pending_.end());
    u32 budget = config_.max_loads_per_update;
    std::vector<ChunkCoord> still_pending;
    for (const ChunkCoord& coord : pending_) {
        const bool chunk_cap = config_.max_resident_chunks > 0 &&
                               residents_.size() >= config_.max_resident_chunks;
        const bool entity_cap = config_.max_entities > 0 &&
                                resident_entities_ >= config_.max_entities;
        if (budget == 0 || chunk_cap || entity_cap) {
            still_pending.push_back(coord);
            continue;
        }
        if (activate_chunk(coord)) {
            --budget;
            ++result.loaded_now;
        } else {
            // Failed chunks are not retried every frame; they re-enter the
            // wanted set naturally on the next update after a fix/reload.
            result.budget_capped = true;
        }
    }
    pending_ = std::move(still_pending);

    result.pending = pending_.size();
    result.resident_chunks = residents_.size();
    result.resident_entities = resident_entities_;
    result.budget_capped = result.budget_capped || !pending_.empty();
    return result;
}

json::Value WorldStreamer::to_json() const {
    json::Value root(json::Type::Object);
    root["chunk_size"] = json::Value(static_cast<double>(config_.chunk_size));
    root["load_radius"] = json::Value(static_cast<double>(config_.load_radius));
    root["unload_radius"] = json::Value(static_cast<double>(config_.unload_radius));
    root["max_loads_per_update"] = json::Value(static_cast<double>(config_.max_loads_per_update));
    root["max_entities"] = json::Value(static_cast<double>(config_.max_entities));
    root["max_resident_chunks"] = json::Value(static_cast<double>(config_.max_resident_chunks));
    root["chunks_total"] = json::Value(static_cast<double>(chunks_.size()));
    root["chunks_resident"] = json::Value(static_cast<double>(residents_.size()));
    root["entities_resident"] = json::Value(static_cast<double>(resident_entities_));
    root["pending"] = json::Value(static_cast<double>(pending_.size()));
    json::Value pending_arr(json::Type::Array);
    for (const ChunkCoord& c : pending_) {
        json::Value o(json::Type::Object);
        o["x"] = json::Value(static_cast<double>(c.x));
        o["z"] = json::Value(static_cast<double>(c.z));
        pending_arr.push_back(std::move(o));
    }
    root["pending_chunks"] = std::move(pending_arr);
    if (!last_error_.empty()) root["last_error"] = json::Value(last_error_);
    return root;
}

// ---------------------------------------------------------------------------
// Scene splitting (authoring-time helper used by the IDE and tests)
// ---------------------------------------------------------------------------

ChunkSplitReport split_scene_into_chunks(const Scene& source, const std::string& out_dir,
                                         f32 chunk_size, std::string* error) {
    ChunkSplitReport report;
    if (error) error->clear();
    const f32 size = clamp_finite(chunk_size, 4.0f, 4096.0f, 64.0f);

    std::map<ChunkCoord, std::vector<ecs::Entity>> by_chunk;
    auto& world = const_cast<ecs::World&>(source.world());
    world.view<math::Transform>([&](ecs::Entity e, const math::Transform&) {
        ChunkCoord c{chunk_index_for(world.get_component<math::Transform>(e).position.x, size),
                     chunk_index_for(world.get_component<math::Transform>(e).position.z, size)};
        by_chunk[c].push_back(e);
    });
    report.entities_skipped = world.living_entity_count();
    for (const auto& item : by_chunk) report.entities_skipped -= item.second.size();

    if (!fs::make_dirs(out_dir)) {
        report.error = "could not create chunk directory: " + out_dir;
        if (error) *error = report.error;
        return report;
    }

    WorldStreamer streamer(StreamingConfig{size, 96.0f, 144.0f, 2, 0, 0});
    for (const auto& item : by_chunk) {
        const ChunkCoord& coord = item.first;
        Scene chunk("chunk_" + std::to_string(coord.x) + "_" + std::to_string(coord.z));
        for (const ecs::Entity src : item.second) {
            std::string name = "entity_" + std::to_string(src.value);
            if (world.has_component<Name>(src) && !world.get_component<Name>(src).value.empty())
                name = world.get_component<Name>(src).value;
            const ecs::Entity dst = chunk.create_entity(name);
            chunk.world().add_component<math::Transform>(
                dst, world.get_component<math::Transform>(src));
            ++report.entities_placed;
        }
        const std::string file_name = "chunk_" + std::to_string(coord.x) + "_" +
                                      std::to_string(coord.z) + ".scene.json";
        std::string save_error;
        if (!chunk.save(fs::join(out_dir, file_name), &save_error)) {
            report.error = "could not write chunk " + file_name + ": " + save_error;
            if (error) *error = report.error;
            return report;
        }
        WorldChunk wc;
        wc.coord = coord;
        wc.scene = file_name;
        wc.name = chunk.name();
        streamer.add_chunk(std::move(wc));
        ++report.chunks_written;
    }

    std::string save_error;
    if (!fs::write_file(fs::join(out_dir, "world.json"),
                        json::stringify(streamer.manifest_json(), 2))) {
        report.error = "could not write world manifest in: " + out_dir;
        if (error) *error = report.error;
        return report;
    }
    report.ok = true;
    return report;
}

} // namespace scene
} // namespace neon
