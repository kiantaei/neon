#include "scene/npc.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace neon {
namespace scene {

namespace {

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

render::GlbMesh make_box_part(const std::string& name,
                              const math::Vec3& center,
                              const math::Vec3& half,
                              const math::Vec3& color,
                              f32 roughness = 0.55f,
                              f32 metallic = 0.1f,
                              const math::Vec3& emission = {0, 0, 0}) {
    render::GlbMesh gm;
    gm.name = name;
    gm.material.albedo = color;
    gm.material.roughness = roughness;
    gm.material.metallic = metallic;
    gm.material.emission = emission;

    const struct Face { math::Vec3 n; math::Vec3 v[4]; } faces[6] = {
        {{ 0,  0,  1}, {{-half.x, -half.y,  half.z}, { half.x, -half.y,  half.z}, { half.x,  half.y,  half.z}, {-half.x,  half.y,  half.z}}},
        {{ 0,  0, -1}, {{ half.x, -half.y, -half.z}, {-half.x, -half.y, -half.z}, {-half.x,  half.y, -half.z}, { half.x,  half.y, -half.z}}},
        {{ 1,  0,  0}, {{ half.x, -half.y,  half.z}, { half.x, -half.y, -half.z}, { half.x,  half.y, -half.z}, { half.x,  half.y,  half.z}}},
        {{-1,  0,  0}, {{-half.x, -half.y, -half.z}, {-half.x, -half.y,  half.z}, {-half.x,  half.y,  half.z}, {-half.x,  half.y, -half.z}}},
        {{ 0,  1,  0}, {{-half.x,  half.y,  half.z}, { half.x,  half.y,  half.z}, { half.x,  half.y, -half.z}, {-half.x,  half.y, -half.z}}},
        {{ 0, -1,  0}, {{-half.x, -half.y, -half.z}, { half.x, -half.y, -half.z}, { half.x, -half.y,  half.z}, {-half.x, -half.y,  half.z}}},
    };

    gm.mesh.vertices.reserve(24);
    gm.mesh.indices.reserve(36);
    for (const auto& f : faces) {
        const u32 base = static_cast<u32>(gm.mesh.vertices.size());
        const math::Vec2 uvs[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        for (int i = 0; i < 4; ++i) {
            render::Vertex v;
            v.position = center + f.v[i];
            v.normal = f.n;
            v.uv = uvs[i];
            v.color = {1.0f, 1.0f, 1.0f};
            gm.mesh.vertices.push_back(v);
        }
        gm.mesh.indices.push_back(base + 0);
        gm.mesh.indices.push_back(base + 1);
        gm.mesh.indices.push_back(base + 2);
        gm.mesh.indices.push_back(base + 0);
        gm.mesh.indices.push_back(base + 2);
        gm.mesh.indices.push_back(base + 3);
    }
    return gm;
}

json::Value vec3_json(const math::Vec3& v) {
    json::Value a(json::Type::Array);
    a.push_back(static_cast<double>(v.x));
    a.push_back(static_cast<double>(v.y));
    a.push_back(static_cast<double>(v.z));
    return a;
}

bool read_vec3(const json::Value& val, math::Vec3& out) {
    if (!val.is_array() || val.size() < 3) return false;
    out.x = static_cast<f32>(val[0].as_number(0.0));
    out.y = static_cast<f32>(val[1].as_number(0.0));
    out.z = static_cast<f32>(val[2].as_number(0.0));
    return true;
}

} // namespace

const char* npc_role_name(NpcRole role) {
    switch (role) {
        case NpcRole::Guard: return "guard";
        case NpcRole::Merchant: return "merchant";
        case NpcRole::QuestGiver: return "quest_giver";
        case NpcRole::Villager: return "villager";
        case NpcRole::EnemyRaider: return "enemy_raider";
        case NpcRole::Companion: return "companion";
    }
    return "villager";
}

NpcRole parse_npc_role(const std::string& s, bool* ok) {
    const std::string lo = to_lower(s);
    if (ok) *ok = true;
    if (lo == "guard") return NpcRole::Guard;
    if (lo == "merchant") return NpcRole::Merchant;
    if (lo == "quest_giver" || lo == "quest") return NpcRole::QuestGiver;
    if (lo == "villager") return NpcRole::Villager;
    if (lo == "enemy_raider" || lo == "raider" || lo == "enemy") return NpcRole::EnemyRaider;
    if (lo == "companion" || lo == "ally") return NpcRole::Companion;
    if (ok) *ok = false;
    return NpcRole::Villager;
}

const char* npc_body_type_name(NpcBodyType body) {
    switch (body) {
        case NpcBodyType::Humanoid: return "humanoid";
        case NpcBodyType::Robust: return "robust";
        case NpcBodyType::Slender: return "slender";
        case NpcBodyType::Robot: return "robot";
        case NpcBodyType::Tiny: return "tiny";
    }
    return "humanoid";
}

const char* npc_accessory_name(NpcAccessory acc) {
    switch (acc) {
        case NpcAccessory::None: return "none";
        case NpcAccessory::Helmet: return "helmet";
        case NpcAccessory::Hat: return "hat";
        case NpcAccessory::Cloak: return "cloak";
        case NpcAccessory::Wings: return "wings";
        case NpcAccessory::Halo: return "halo";
        case NpcAccessory::Backpack: return "backpack";
        case NpcAccessory::Visor: return "visor";
    }
    return "none";
}

const char* npc_weapon_name(NpcWeapon weapon) {
    switch (weapon) {
        case NpcWeapon::None: return "none";
        case NpcWeapon::Sword: return "sword";
        case NpcWeapon::Staff: return "staff";
        case NpcWeapon::Shield: return "shield";
        case NpcWeapon::Blaster: return "blaster";
    }
    return "none";
}

NpcDefinition make_npc_preset(NpcRole role,
                              const std::string& id,
                              const std::string& name) {
    NpcDefinition n;
    n.id = id;
    n.name = name;
    n.role = role;
    n.trigger_id = id;

    switch (role) {
        case NpcRole::Guard:
            n.behavior = "patrol";
            n.health = 140.0f;
            n.speed = 3.2f;
            n.aggro_range = 10.0f;
            n.dialogue = "Move along, citizen. Keep the road clear.";
            n.waypoints = {{0.0f, 0.0f, 0.0f}, {6.0f, 0.0f, 0.0f}};
            n.appearance = {NpcBodyType::Robust, 1.88f, 0.95f, 1.18f,
                            {0.26f, 0.40f, 0.64f}, {0.22f, 0.24f, 0.28f}, {0.90f, 0.74f, 0.28f},
                            NpcAccessory::Helmet, NpcWeapon::Shield};
            break;
        case NpcRole::Merchant:
            n.behavior = "trade";
            n.health = 90.0f;
            n.speed = 2.0f;
            n.dialogue = "Looking for gear, potions, or rare relics?";
            n.appearance = {NpcBodyType::Humanoid, 1.72f, 1.05f, 1.02f,
                            {0.62f, 0.36f, 0.20f}, {0.28f, 0.22f, 0.16f}, {0.95f, 0.78f, 0.30f},
                            NpcAccessory::Backpack, NpcWeapon::None};
            break;
        case NpcRole::QuestGiver:
            n.behavior = "quest";
            n.health = 100.0f;
            n.speed = 2.2f;
            n.dialogue = "Find the lost gate key beyond the ridge.";
            n.appearance = {NpcBodyType::Slender, 1.78f, 1.02f, 0.92f,
                            {0.20f, 0.56f, 0.74f}, {0.16f, 0.22f, 0.34f}, {0.42f, 0.92f, 1.0f},
                            NpcAccessory::Halo, NpcWeapon::Staff};
            break;
        case NpcRole::Villager:
            n.behavior = "idle";
            n.health = 70.0f;
            n.speed = 2.5f;
            n.dialogue = "Quiet day in the district.";
            n.appearance = {NpcBodyType::Humanoid, 1.70f, 1.0f, 0.96f,
                            {0.34f, 0.62f, 0.42f}, {0.30f, 0.28f, 0.24f}, {0.86f, 0.80f, 0.64f},
                            NpcAccessory::Hat, NpcWeapon::None};
            break;
        case NpcRole::EnemyRaider:
            n.behavior = "chase_attack";
            n.health = 120.0f;
            n.speed = 4.4f;
            n.aggro_range = 14.0f;
            n.dialogue = "Halt! Hand over what you carry!";
            n.waypoints = {{0.0f, 0.0f, 0.0f}, {4.0f, 0.0f, 4.0f}};
            n.appearance = {NpcBodyType::Robust, 1.92f, 0.96f, 1.24f,
                            {0.68f, 0.20f, 0.22f}, {0.16f, 0.14f, 0.16f}, {1.0f, 0.44f, 0.18f},
                            NpcAccessory::Visor, NpcWeapon::Sword};
            break;
        case NpcRole::Companion:
            n.behavior = "follow";
            n.health = 110.0f;
            n.speed = 4.8f;
            n.dialogue = "Right behind you — ready when you are.";
            n.appearance = {NpcBodyType::Robot, 1.48f, 1.18f, 0.90f,
                            {0.22f, 0.72f, 0.82f}, {0.16f, 0.20f, 0.26f}, {0.38f, 0.98f, 0.72f},
                            NpcAccessory::Wings, NpcWeapon::Blaster};
            break;
    }
    return n;
}

bool build_npc_glb_document(const NpcDefinition& npc,
                            render::GlbDocument& out_doc,
                            std::string* error) {
    out_doc = render::GlbDocument{};
    out_doc.generator = "NEON Engine NPC Builder";

    const auto& a = npc.appearance;
    const f32 h = std::max(0.6f, std::min(3.5f, a.height));
    f32 body_w = 0.22f * a.shoulder_width;
    f32 body_d = 0.13f;
    f32 head_s = 0.16f * a.head_scale;
    if (a.body_type == NpcBodyType::Robust) { body_w *= 1.28f; body_d *= 1.22f; }
    else if (a.body_type == NpcBodyType::Slender) { body_w *= 0.82f; body_d *= 0.86f; }
    else if (a.body_type == NpcBodyType::Tiny) { body_w *= 0.72f; head_s *= 1.32f; }

    const f32 leg_h = h * 0.42f;
    const f32 torso_h = h * 0.34f;
    const f32 arm_h = h * 0.32f;
    const f32 head_y = leg_h + torso_h + head_s + 0.03f;
    const f32 torso_y = leg_h + torso_h * 0.5f;
    const f32 metallic = (a.body_type == NpcBodyType::Robot) ? 0.78f : 0.18f;
    const f32 rough = (a.body_type == NpcBodyType::Robot) ? 0.28f : 0.56f;

    out_doc.meshes.push_back(make_box_part("leg_l", {-body_w * 0.48f, leg_h * 0.5f, 0.0f}, {0.08f, leg_h * 0.5f, 0.09f}, a.secondary_color, 0.65f, metallic));
    out_doc.meshes.push_back(make_box_part("leg_r", { body_w * 0.48f, leg_h * 0.5f, 0.0f}, {0.08f, leg_h * 0.5f, 0.09f}, a.secondary_color, 0.65f, metallic));
    out_doc.meshes.push_back(make_box_part("torso", {0.0f, torso_y, 0.0f}, {body_w, torso_h * 0.5f, body_d}, a.primary_color, rough, metallic));
    out_doc.meshes.push_back(make_box_part("arm_l", {-(body_w + 0.085f), torso_y + 0.02f, 0.0f}, {0.068f, arm_h * 0.5f, 0.07f}, a.primary_color, rough, metallic));
    out_doc.meshes.push_back(make_box_part("arm_r", { (body_w + 0.085f), torso_y + 0.02f, 0.0f}, {0.068f, arm_h * 0.5f, 0.07f}, a.primary_color, rough, metallic));
    const math::Vec3 skin = (a.body_type == NpcBodyType::Robot) ? a.secondary_color : math::Vec3{0.88f, 0.72f, 0.60f};
    out_doc.meshes.push_back(make_box_part("head", {0.0f, head_y, 0.0f}, {head_s, head_s, head_s}, skin, 0.55f, metallic * 0.5f));
    out_doc.meshes.push_back(make_box_part("eyes", {0.0f, head_y + head_s * 0.10f, head_s + 0.01f}, {head_s * 0.65f, head_s * 0.16f, 0.015f}, a.accent_color, 0.2f, 0.1f, a.accent_color * 0.45f));

    switch (a.accessory) {
        case NpcAccessory::Helmet:
            out_doc.meshes.push_back(make_box_part("helmet", {0.0f, head_y + head_s * 0.55f, 0.0f}, {head_s * 1.12f, head_s * 0.52f, head_s * 1.12f}, a.accent_color, 0.30f, 0.72f));
            break;
        case NpcAccessory::Hat:
            out_doc.meshes.push_back(make_box_part("hat_brim", {0.0f, head_y + head_s * 0.96f, 0.0f}, {head_s * 1.65f, 0.03f, head_s * 1.65f}, a.accent_color, 0.72f, 0.05f));
            out_doc.meshes.push_back(make_box_part("hat_crown", {0.0f, head_y + head_s * 1.32f, 0.0f}, {head_s * 0.92f, head_s * 0.45f, head_s * 0.92f}, a.accent_color, 0.70f, 0.05f));
            break;
        case NpcAccessory::Cloak:
            out_doc.meshes.push_back(make_box_part("cloak", {0.0f, torso_y - 0.10f, -(body_d + 0.045f)}, {body_w * 1.08f, torso_h * 0.85f, 0.03f}, a.accent_color, 0.78f, 0.0f));
            break;
        case NpcAccessory::Wings:
            out_doc.meshes.push_back(make_box_part("wing_l", {-(body_w + 0.26f), torso_y + 0.10f, -(body_d + 0.05f)}, {0.22f, 0.16f, 0.025f}, a.accent_color, 0.25f, 0.55f, a.accent_color * 0.25f));
            out_doc.meshes.push_back(make_box_part("wing_r", { (body_w + 0.26f), torso_y + 0.10f, -(body_d + 0.05f)}, {0.22f, 0.16f, 0.025f}, a.accent_color, 0.25f, 0.55f, a.accent_color * 0.25f));
            break;
        case NpcAccessory::Halo:
            out_doc.meshes.push_back(make_box_part("halo", {0.0f, head_y + head_s + 0.16f, 0.0f}, {head_s * 1.15f, 0.026f, head_s * 1.15f}, a.accent_color, 0.18f, 0.2f, a.accent_color * 0.8f));
            break;
        case NpcAccessory::Backpack:
            out_doc.meshes.push_back(make_box_part("backpack", {0.0f, torso_y + 0.02f, -(body_d + 0.11f)}, {body_w * 0.78f, torso_h * 0.48f, 0.11f}, a.secondary_color, 0.68f, 0.12f));
            break;
        case NpcAccessory::Visor:
            out_doc.meshes.push_back(make_box_part("visor", {0.0f, head_y + head_s * 0.10f, head_s + 0.03f}, {head_s * 1.04f, head_s * 0.24f, 0.03f}, a.accent_color, 0.15f, 0.65f, a.accent_color * 0.6f));
            break;
        case NpcAccessory::None:
            break;
    }

    switch (a.weapon) {
        case NpcWeapon::Sword:
            out_doc.meshes.push_back(make_box_part("sword_blade", {body_w + 0.15f, torso_y + 0.16f, 0.26f}, {0.025f, 0.36f, 0.045f}, {0.82f, 0.86f, 0.92f}, 0.20f, 0.90f));
            break;
        case NpcWeapon::Staff:
            out_doc.meshes.push_back(make_box_part("staff", {body_w + 0.16f, h * 0.48f, 0.16f}, {0.028f, h * 0.46f, 0.028f}, a.secondary_color, 0.45f, 0.35f));
            out_doc.meshes.push_back(make_box_part("staff_orb", {body_w + 0.16f, h * 0.96f, 0.16f}, {0.08f, 0.08f, 0.08f}, a.accent_color, 0.16f, 0.10f, a.accent_color * 0.85f));
            break;
        case NpcWeapon::Shield:
            out_doc.meshes.push_back(make_box_part("shield", {-(body_w + 0.18f), torso_y, 0.12f}, {0.035f, 0.32f, 0.22f}, a.accent_color, 0.32f, 0.68f));
            break;
        case NpcWeapon::Blaster:
            out_doc.meshes.push_back(make_box_part("blaster", {body_w + 0.14f, torso_y + 0.02f, 0.24f}, {0.045f, 0.065f, 0.18f}, {0.20f, 0.24f, 0.30f}, 0.28f, 0.80f));
            break;
        case NpcWeapon::None:
            break;
    }

    // Recompute summary counts & bounds.
    out_doc.mesh_count = static_cast<u32>(out_doc.meshes.size());
    out_doc.node_count = out_doc.mesh_count;
    out_doc.scene_count = 1;
    out_doc.material_count = out_doc.mesh_count;
    out_doc.has_bounds = false;
    for (const auto& gm : out_doc.meshes) {
        out_doc.vertex_count += static_cast<u32>(gm.mesh.vertices.size());
        out_doc.triangle_count += static_cast<u32>(gm.mesh.indices.size() / 3);
        for (const auto& v : gm.mesh.vertices) {
            if (!out_doc.has_bounds) {
                out_doc.bounds_min = out_doc.bounds_max = v.position;
                out_doc.has_bounds = true;
            } else {
                out_doc.bounds_min.x = std::min(out_doc.bounds_min.x, v.position.x);
                out_doc.bounds_min.y = std::min(out_doc.bounds_min.y, v.position.y);
                out_doc.bounds_min.z = std::min(out_doc.bounds_min.z, v.position.z);
                out_doc.bounds_max.x = std::max(out_doc.bounds_max.x, v.position.x);
                out_doc.bounds_max.y = std::max(out_doc.bounds_max.y, v.position.y);
                out_doc.bounds_max.z = std::max(out_doc.bounds_max.z, v.position.z);
            }
        }
    }
    if (out_doc.meshes.empty()) {
        if (error) *error = "NPC document has no geometry";
        return false;
    }
    return true;
}

bool export_npc_glb(const NpcDefinition& npc,
                    const std::string& path,
                    std::string* error) {
    render::GlbDocument doc;
    if (!build_npc_glb_document(npc, doc, error)) return false;
    return render::save_glb_file(doc, path, error);
}

bool inspect_npc_glb(const std::string& path,
                     NpcGlbInfo& out,
                     std::string* error) {
    render::GlbDocument doc;
    if (!render::load_glb_file(path, doc, error)) return false;
    out.path = path;
    out.mesh_count = doc.mesh_count;
    out.vertex_count = doc.vertex_count;
    out.triangle_count = doc.triangle_count;
    out.skeleton_count = static_cast<u32>(doc.skeletons.size());
    out.animation_count = static_cast<u32>(doc.animations.size());
    out.bounds_min = doc.bounds_min;
    out.bounds_max = doc.bounds_max;
    out.generator = doc.generator;
    return true;
}

json::Value npc_to_json(const NpcDefinition& npc) {
    json::Value obj(json::Type::Object);
    obj["id"] = npc.id;
    obj["name"] = npc.name;
    obj["role"] = npc_role_name(npc.role);
    obj["behavior"] = npc.behavior;
    obj["health"] = static_cast<double>(npc.health);
    obj["speed"] = static_cast<double>(npc.speed);
    obj["aggro_range"] = static_cast<double>(npc.aggro_range);
    obj["dialogue"] = npc.dialogue;
    obj["glb_path"] = npc.glb_path;
    obj["model_path"] = npc.model_path;
    obj["trigger_id"] = npc.trigger_id;
    obj["spawn_pos"] = vec3_json(npc.spawn_pos);
    json::Value wps(json::Type::Array);
    for (const auto& wp : npc.waypoints) wps.push_back(vec3_json(wp));
    obj["waypoints"] = std::move(wps);

    json::Value app(json::Type::Object);
    app["body_type"] = npc_body_type_name(npc.appearance.body_type);
    app["height"] = static_cast<double>(npc.appearance.height);
    app["head_scale"] = static_cast<double>(npc.appearance.head_scale);
    app["shoulder_width"] = static_cast<double>(npc.appearance.shoulder_width);
    app["primary_color"] = vec3_json(npc.appearance.primary_color);
    app["secondary_color"] = vec3_json(npc.appearance.secondary_color);
    app["accent_color"] = vec3_json(npc.appearance.accent_color);
    app["accessory"] = npc_accessory_name(npc.appearance.accessory);
    app["weapon"] = npc_weapon_name(npc.appearance.weapon);
    obj["appearance"] = std::move(app);
    return obj;
}

bool npc_from_json(const json::Value& value,
                   NpcDefinition& out,
                   std::string* error) {
    if (!value.is_object()) {
        if (error) *error = "NPC JSON must be an object";
        return false;
    }
    out = make_npc_preset(parse_npc_role(value["role"].as_string("villager")),
                          value["id"].as_string(""),
                          value["name"].as_string("NPC"));
    if (out.id.empty()) {
        if (error) *error = "NPC missing id";
        return false;
    }
    if (value.contains("behavior")) out.behavior = value["behavior"].as_string(out.behavior);
    if (value.contains("health")) out.health = static_cast<f32>(value["health"].as_number(out.health));
    if (value.contains("speed")) out.speed = static_cast<f32>(value["speed"].as_number(out.speed));
    if (value.contains("aggro_range")) out.aggro_range = static_cast<f32>(value["aggro_range"].as_number(out.aggro_range));
    if (value.contains("dialogue")) out.dialogue = value["dialogue"].as_string(out.dialogue);
    if (value.contains("glb_path")) out.glb_path = value["glb_path"].as_string("");
    if (value.contains("model_path")) out.model_path = value["model_path"].as_string("");
    if (value.contains("trigger_id")) out.trigger_id = value["trigger_id"].as_string(out.id);
    read_vec3(value["spawn_pos"], out.spawn_pos);
    if (const auto& wps = value["waypoints"]; wps.is_array()) {
        out.waypoints.clear();
        for (usize i = 0; i < wps.size(); ++i) {
            math::Vec3 p;
            if (read_vec3(wps[i], p)) out.waypoints.push_back(p);
        }
    }
    if (const auto& app = value["appearance"]; app.is_object()) {
        if (app.contains("height")) out.appearance.height = static_cast<f32>(app["height"].as_number(out.appearance.height));
        if (app.contains("head_scale")) out.appearance.head_scale = static_cast<f32>(app["head_scale"].as_number(out.appearance.head_scale));
        if (app.contains("shoulder_width")) out.appearance.shoulder_width = static_cast<f32>(app["shoulder_width"].as_number(out.appearance.shoulder_width));
        read_vec3(app["primary_color"], out.appearance.primary_color);
        read_vec3(app["secondary_color"], out.appearance.secondary_color);
        read_vec3(app["accent_color"], out.appearance.accent_color);
    }
    return true;
}

} // namespace scene
} // namespace neon
