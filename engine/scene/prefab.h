// =============================================================================
// NEON Engine - reusable prefab templates & GPU instance batching
// =============================================================================
// Supports authoring reusable prefab templates (trees, lamps, crates, debris,
// pickups, gates), instantiating them into a `scene::Scene` with transform
// overrides, and grouping repeated props into flat GPU-ready instance batches
// with optional distance/radius culling to keep large worlds fast on low-spec
// hardware.
// =============================================================================
#pragma once

#include "core/math/mat.h"
#include "core/math/transform.h"
#include "core/types.h"
#include "scene/scene.h"
#include "serialization/json.h"

#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace neon {
namespace scene {

struct PrefabChild {
    std::string name;
    std::string mesh;
    std::string material;
    math::Transform local_transform;
    bool instanced = true;
};

struct Prefab {
    std::string name;
    std::string category = "prop"; // prop, foliage, light, debris, pickup, structure
    std::string mesh;
    std::string material;
    math::Transform base_transform;
    bool instanced = true;
    f32 cull_distance = 160.0f;
    std::vector<std::string> tags;
    std::map<std::string, std::string> properties;
    std::vector<PrefabChild> children;

    json::Value to_json() const;
    static bool from_json(const json::Value& value, Prefab& out, std::string* error = nullptr);
};

// Component attached to instantiated prefab entities so editors/runtime can
// inspect or re-batch them cleanly.
struct PrefabInstance {
    std::string prefab_name;
    std::string mesh;
    std::string material;
    bool instanced = true;
};

struct PrefabSpawnOptions {
    math::Vec3 position{0, 0, 0};
    math::Vec3 scale{1, 1, 1};
    f32 yaw_radians = 0.0f;
    std::string override_name;
    std::string override_material;
};

class PrefabLibrary {
public:
    void register_prefab(Prefab prefab);
    const Prefab* get(const std::string& name) const;
    bool remove(const std::string& name);
    std::vector<std::string> names() const;
    usize count() const { return prefabs_.size(); }

    // Load built-in starter templates (tree, lamp, crate, rock, debris, pickup).
    void register_defaults();

    // Instantiate a prefab (and its children) into `scene`. Returns the root entity.
    ecs::Entity instantiate(Scene& scene, const std::string& prefab_name,
                            const PrefabSpawnOptions& options = {}) const;

    // Scatter `count` deterministic instances around `center` in a ring/grid.
    std::vector<ecs::Entity> scatter(Scene& scene, const std::string& prefab_name,
                                     const math::Vec3& center, f32 radius,
                                     u32 count, u32 seed = 1337) const;

    bool save_json(const std::string& path, std::string* error = nullptr) const;
    bool load_json(const std::string& path, std::string* error = nullptr);

private:
    std::map<std::string, Prefab> prefabs_;
};

// Key grouping repeated meshes sharing the same geometry & material.
struct InstanceBatchKey {
    std::string mesh;
    std::string material;
    bool operator==(const InstanceBatchKey& o) const {
        return mesh == o.mesh && material == o.material;
    }
};

struct InstanceBatchKeyHash {
    usize operator()(const InstanceBatchKey& k) const;
};

struct InstanceBatch {
    std::string mesh;
    std::string material;
    std::vector<math::Mat4> transforms;
    std::vector<math::Vec4> tints;
};

// Collects repeated prop transforms into compact per-(mesh, material) batches
// so a renderer draws hundreds of trees/lamps/debris in a handful of instanced
// draw calls instead of one draw call per prop.
class InstanceBatchBuilder {
public:
    void clear();
    void reserve(usize expected_instances);

    void add(const std::string& mesh, const std::string& material,
             const math::Mat4& transform, const math::Vec4& tint = {1, 1, 1, 1});

    // Collect every instanced entity from `scene`, culling beyond `max_distance`
    // from `camera_pos` when `max_distance > 0`.
    usize collect_from_scene(const Scene& scene, const math::Vec3& camera_pos = {0, 0, 0},
                             f32 max_distance = 0.0f);

    const std::vector<InstanceBatch>& batches() const { return batches_; }
    usize batch_count() const { return batches_.size(); }
    usize total_instances() const { return total_instances_; }
    // Draw-call reduction ratio: total_instances / max(1, batch_count).
    f32 average_batch_size() const {
        return batches_.empty() ? 0.0f : static_cast<f32>(total_instances_) / static_cast<f32>(batches_.size());
    }

private:
    std::vector<InstanceBatch> batches_;
    std::unordered_map<InstanceBatchKey, usize, InstanceBatchKeyHash> lookup_;
    usize total_instances_ = 0;
};

} // namespace scene
} // namespace neon
