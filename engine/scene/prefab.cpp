#include "scene/prefab.h"

#include "core/math/quat.h"
#include "core/platform/fs.h"

#include <cmath>

namespace neon {
namespace scene {

namespace {

json::Value vec3_to_json(const math::Vec3& v) {
    json::Value a(json::Type::Array);
    a.push_back(json::Value(v.x));
    a.push_back(json::Value(v.y));
    a.push_back(json::Value(v.z));
    return a;
}

math::Vec3 vec3_from_json(const json::Value& v, const math::Vec3& fallback) {
    if (!v.is_array() || v.size() < 3) return fallback;
    return {static_cast<f32>(v[0].as_number(fallback.x)),
            static_cast<f32>(v[1].as_number(fallback.y)),
            static_cast<f32>(v[2].as_number(fallback.z))};
}

u32 xorshift32(u32& state) {
    u32 x = state ? state : 0x9e3779b9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    return x;
}

f32 rand01(u32& state) {
    return static_cast<f32>(xorshift32(state) & 0xFFFFFFu) / static_cast<f32>(0x1000000u);
}

} // namespace

json::Value Prefab::to_json() const {
    json::Value obj(json::Type::Object);
    obj["name"] = json::Value(name);
    obj["category"] = json::Value(category);
    obj["mesh"] = json::Value(mesh);
    obj["material"] = json::Value(material);
    obj["instanced"] = json::Value(instanced);
    obj["cull_distance"] = json::Value(static_cast<double>(cull_distance));
    obj["position"] = vec3_to_json(base_transform.position);
    obj["scale"] = vec3_to_json(base_transform.scale);

    json::Value tags_arr(json::Type::Array);
    for (const auto& t : tags) tags_arr.push_back(json::Value(t));
    obj["tags"] = std::move(tags_arr);

    json::Value props_obj(json::Type::Object);
    for (const auto& kv : properties) props_obj[kv.first] = json::Value(kv.second);
    obj["properties"] = std::move(props_obj);

    json::Value children_arr(json::Type::Array);
    for (const auto& c : children) {
        json::Value co(json::Type::Object);
        co["name"] = json::Value(c.name);
        co["mesh"] = json::Value(c.mesh);
        co["material"] = json::Value(c.material);
        co["instanced"] = json::Value(c.instanced);
        co["position"] = vec3_to_json(c.local_transform.position);
        co["scale"] = vec3_to_json(c.local_transform.scale);
        children_arr.push_back(std::move(co));
    }
    obj["children"] = std::move(children_arr);
    return obj;
}

bool Prefab::from_json(const json::Value& value, Prefab& out, std::string* error) {
    if (!value.is_object()) {
        if (error) *error = "prefab must be a JSON object";
        return false;
    }
    const std::string name = value["name"].as_string();
    if (name.empty()) {
        if (error) *error = "prefab is missing a non-empty 'name'";
        return false;
    }
    Prefab p;
    p.name = name;
    p.category = value["category"].as_string("prop");
    p.mesh = value["mesh"].as_string("cube");
    p.material = value["material"].as_string("default");
    p.instanced = value["instanced"].as_bool(true);
    p.cull_distance = static_cast<f32>(value["cull_distance"].as_number(160.0));
    p.base_transform.position = vec3_from_json(value["position"], {0, 0, 0});
    p.base_transform.scale = vec3_from_json(value["scale"], {1, 1, 1});

    const auto& tags = value["tags"];
    if (tags.is_array()) {
        for (usize i = 0; i < tags.size(); ++i) {
            if (tags[i].is_string()) p.tags.push_back(tags[i].as_string());
        }
    }
    const auto& props = value["properties"];
    if (props.is_object()) {
        for (const auto& kv : props.members()) {
            p.properties[kv.first] = kv.second.as_string();
        }
    }
    const auto& children = value["children"];
    if (children.is_array()) {
        for (usize i = 0; i < children.size(); ++i) {
            const auto& c = children[i];
            if (!c.is_object()) continue;
            PrefabChild child;
            child.name = c["name"].as_string("child");
            child.mesh = c["mesh"].as_string("cube");
            child.material = c["material"].as_string(p.material);
            child.instanced = c["instanced"].as_bool(p.instanced);
            child.local_transform.position = vec3_from_json(c["position"], {0, 0, 0});
            child.local_transform.scale = vec3_from_json(c["scale"], {1, 1, 1});
            p.children.push_back(std::move(child));
        }
    }

    out = std::move(p);
    return true;
}

void PrefabLibrary::register_prefab(Prefab prefab) {
    if (prefab.name.empty()) return;
    prefabs_[prefab.name] = std::move(prefab);
}

const Prefab* PrefabLibrary::get(const std::string& name) const {
    const auto it = prefabs_.find(name);
    return it == prefabs_.end() ? nullptr : &it->second;
}

bool PrefabLibrary::remove(const std::string& name) {
    return prefabs_.erase(name) > 0;
}

std::vector<std::string> PrefabLibrary::names() const {
    std::vector<std::string> result;
    result.reserve(prefabs_.size());
    for (const auto& kv : prefabs_) result.push_back(kv.first);
    return result;
}

void PrefabLibrary::register_defaults() {
    auto add = [&](const char* name, const char* cat, const char* mesh,
                   const char* mat, math::Vec3 scale, bool instanced, f32 cull) {
        Prefab p;
        p.name = name;
        p.category = cat;
        p.mesh = mesh;
        p.material = mat;
        p.base_transform.scale = scale;
        p.instanced = instanced;
        p.cull_distance = cull;
        register_prefab(std::move(p));
    };

    add("pine_tree", "foliage", "mesh://tree_pine", "mat://foliage_pine", {1.0f, 1.0f, 1.0f}, true, 220.0f);
    add("street_lamp", "light", "mesh://street_lamp", "mat://metal_dark", {1.0f, 1.0f, 1.0f}, true, 180.0f);
    add("crate_stack", "prop", "mesh://crate", "mat://wood_crate", {1.0f, 1.0f, 1.0f}, true, 120.0f);
    add("debris_chunk", "debris", "mesh://debris", "mat://concrete_worn", {0.7f, 0.7f, 0.7f}, true, 90.0f);
    add("rock_cluster", "foliage", "mesh://rock", "mat://granite", {1.2f, 0.9f, 1.1f}, true, 200.0f);
    add("health_pickup", "pickup", "mesh://pickup_med", "mat://emissive_mint", {0.5f, 0.5f, 0.5f}, false, 100.0f);
    add("trigger_gate", "structure", "mesh://gate_frame", "mat://steel_brushed", {1.0f, 1.0f, 1.0f}, false, 240.0f);
}

ecs::Entity PrefabLibrary::instantiate(Scene& scene, const std::string& prefab_name,
                                       const PrefabSpawnOptions& options) const {
    const Prefab* prefab = get(prefab_name);
    if (!prefab) return ecs::Entity::null();

    const std::string entity_name = options.override_name.empty() ? prefab->name : options.override_name;
    const ecs::Entity root = scene.create_entity(entity_name);
    math::Transform t = prefab->base_transform;
    t.position = t.position + options.position;
    t.scale = {t.scale.x * options.scale.x, t.scale.y * options.scale.y, t.scale.z * options.scale.z};
    t.rotation = math::Quat::from_axis_angle({0, 1, 0}, options.yaw_radians);
    scene.world().add_component<math::Transform>(root, t);
    scene.world().add_component<PrefabInstance>(root, PrefabInstance{
        prefab->name,
        prefab->mesh,
        options.override_material.empty() ? prefab->material : options.override_material,
        prefab->instanced,
    });

    for (const auto& c : prefab->children) {
        const ecs::Entity ce = scene.create_entity(entity_name + "/" + c.name);
        math::Transform ct;
        ct.position = t.position + t.rotation.rotate({
            c.local_transform.position.x * options.scale.x,
            c.local_transform.position.y * options.scale.y,
            c.local_transform.position.z * options.scale.z,
        });
        ct.rotation = t.rotation;
        ct.scale = {
            c.local_transform.scale.x * options.scale.x,
            c.local_transform.scale.y * options.scale.y,
            c.local_transform.scale.z * options.scale.z,
        };
        scene.world().add_component<math::Transform>(ce, ct);
        scene.world().add_component<PrefabInstance>(ce, PrefabInstance{
            prefab->name, c.mesh, c.material, c.instanced,
        });
    }
    return root;
}

std::vector<ecs::Entity> PrefabLibrary::scatter(Scene& scene, const std::string& prefab_name,
                                                const math::Vec3& center, f32 radius,
                                                u32 count, u32 seed) const {
    std::vector<ecs::Entity> spawned;
    if (!get(prefab_name) || count == 0) return spawned;
    spawned.reserve(count);
    u32 rng = seed;
    for (u32 i = 0; i < count; ++i) {
        const f32 angle = rand01(rng) * 6.28318530718f;
        const f32 dist = std::sqrt(rand01(rng)) * std::max(0.0f, radius);
        const f32 s = 0.85f + rand01(rng) * 0.35f;
        PrefabSpawnOptions opts;
        opts.position = {center.x + std::cos(angle) * dist, center.y, center.z + std::sin(angle) * dist};
        opts.scale = {s, s, s};
        opts.yaw_radians = rand01(rng) * 6.28318530718f;
        opts.override_name = prefab_name + "_" + std::to_string(i);
        spawned.push_back(instantiate(scene, prefab_name, opts));
    }
    return spawned;
}

bool PrefabLibrary::save_json(const std::string& path, std::string* error) const {
    json::Value root(json::Type::Object);
    root["format"] = json::Value("neon.prefabs.v1");
    json::Value arr(json::Type::Array);
    for (const auto& kv : prefabs_) arr.push_back(kv.second.to_json());
    root["prefabs"] = std::move(arr);
    const std::string text = json::stringify(root, 2);
    if (!fs::write_file(path, text)) {
        if (error) *error = "failed to write prefab library: " + path;
        return false;
    }
    return true;
}

bool PrefabLibrary::load_json(const std::string& path, std::string* error) {
    std::string text;
    if (!fs::read_file(path, text)) {
        if (error) *error = "failed to read prefab library: " + path;
        return false;
    }
    std::string parse_err;
    json::Value root = json::parse(text, &parse_err);
    if (!parse_err.empty()) {
        if (error) *error = parse_err;
        return false;
    }
    const auto& arr = root["prefabs"];
    if (!arr.is_array()) {
        if (error) *error = "prefab library JSON missing 'prefabs' array";
        return false;
    }
    for (usize i = 0; i < arr.size(); ++i) {
        Prefab p;
        if (!Prefab::from_json(arr[i], p, error)) return false;
        register_prefab(std::move(p));
    }
    return true;
}

usize InstanceBatchKeyHash::operator()(const InstanceBatchKey& k) const {
    usize h = std::hash<std::string>{}(k.mesh);
    h ^= std::hash<std::string>{}(k.material) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    return h;
}

void InstanceBatchBuilder::clear() {
    batches_.clear();
    lookup_.clear();
    total_instances_ = 0;
}

void InstanceBatchBuilder::reserve(usize expected_instances) {
    lookup_.reserve(std::min<usize>(expected_instances, 64));
}

void InstanceBatchBuilder::add(const std::string& mesh, const std::string& material,
                               const math::Mat4& transform, const math::Vec4& tint) {
    InstanceBatchKey key{mesh, material};
    auto it = lookup_.find(key);
    if (it == lookup_.end()) {
        const usize idx = batches_.size();
        lookup_.emplace(std::move(key), idx);
        InstanceBatch batch;
        batch.mesh = mesh;
        batch.material = material;
        batch.transforms.push_back(transform);
        batch.tints.push_back(tint);
        batches_.push_back(std::move(batch));
    } else {
        auto& batch = batches_[it->second];
        batch.transforms.push_back(transform);
        batch.tints.push_back(tint);
    }
    ++total_instances_;
}

usize InstanceBatchBuilder::collect_from_scene(const Scene& scene, const math::Vec3& camera_pos,
                                               f32 max_distance) {
    clear();
    const f32 max_d2 = max_distance > 0.0f ? max_distance * max_distance : 0.0f;
    usize added = 0;
    auto& world = const_cast<ecs::World&>(scene.world());
    world.view<math::Transform, PrefabInstance>([&](ecs::Entity, const math::Transform& t,
                                                    const PrefabInstance& inst) {
        if (!inst.instanced) return;
        if (max_d2 > 0.0f) {
            const math::Vec3 d = t.position - camera_pos;
            if (math::dot(d, d) > max_d2) return;
        }
        add(inst.mesh, inst.material, t.to_matrix());
        ++added;
    });
    return added;
}

} // namespace scene
} // namespace neon
