// =============================================================================
// NEON Engine - model import/export for the renderer: OBJ loading (positions,
// normals, triangulated faces), OBJ export of generated meshes, and the JSON
// render-scene description consumed by the CLI and MCP tools.
// =============================================================================
#include "render/renderer.h"
#include "render/primitives.h"
#include "render/glb_io.h"
#include "render/shader_graph.h"
#include "core/math/quat.h"

#include "core/platform/fs.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace neon {
namespace render {

namespace {

math::Vec3 vec3_from_json(const json::Value& value, const math::Vec3& fallback) {
    if (!value.is_array() || value.size() != 3) return fallback;
    return math::Vec3(static_cast<f32>(value[0].as_number(fallback.x)),
                      static_cast<f32>(value[1].as_number(fallback.y)),
                      static_cast<f32>(value[2].as_number(fallback.z)));
}

math::Mat4 transform_from_json(const json::Value& value) {
    if (!value.is_object()) return math::Mat4::identity();
    const math::Vec3 translation = vec3_from_json(value["position"], math::Vec3(0, 0, 0));
    const math::Vec3 scale = vec3_from_json(value["scale"], math::Vec3(1, 1, 1));
    math::Mat4 transform = math::Mat4::translation(translation) * math::Mat4::scaling(scale);
    if (value.contains("rotation")) {
        const auto& r = value["rotation"];
        if (r.is_array() && r.size() == 4) {
            math::Quat q(static_cast<f32>(r[0].as_number(0.0)), static_cast<f32>(r[1].as_number(0.0)),
                         static_cast<f32>(r[2].as_number(0.0)), static_cast<f32>(r[3].as_number(1.0)));
            const f32 len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
            if (len > 1e-6f) {
                q = math::Quat(q.x / len, q.y / len, q.z / len, q.w / len);
                transform = transform * q.to_matrix();
            }
        }
    }
    if (value.contains("rotation_deg")) {
        const math::Vec3 rotation = vec3_from_json(value["rotation_deg"], math::Vec3(0, 0, 0));
        transform = transform * math::Mat4::rotation_euler(
            rotation.x * DEG2RAD, rotation.y * DEG2RAD, rotation.z * DEG2RAD);
    }
    return transform;
}

Material material_from_json(const json::Value& value) {
    Material material;
    if (!value.is_object()) return material;
    material.albedo = vec3_from_json(value["albedo"], material.albedo);
    material.roughness = static_cast<f32>(value["roughness"].as_number(0.5));
    material.metallic = static_cast<f32>(value["metallic"].as_number(0.0));
    material.emission = vec3_from_json(value["emission"], material.emission);
    // A visual shader graph ("shader_graph": { ... } inline object, or a
    // path to a logic/shaders/<id>.shadergraph.json file) compiles to the
    // same native PBR fields at the origin point; explicit albedo /
    // roughness / metallic / emission fields above already ran, so re-apply
    // them only when present to keep them authoritative over the graph.
    if (value.contains("shader_graph")) {
        const json::Value& sg = value["shader_graph"];
        ShaderGraphContext ctx;
        Material compiled;
        bool ok = false;
        if (sg.is_object()) {
            ok = compile_shader_graph(sg, ctx, compiled);
        } else if (sg.is_string()) {
            std::ifstream file(sg.as_string(""));
            if (file) {
                std::stringstream buffer;
                buffer << file.rdbuf();
                ok = compile_shader_graph_json(buffer.str(), ctx, compiled);
            }
        }
        if (ok) {
            material.albedo = compiled.albedo;
            material.roughness = compiled.roughness;
            material.metallic = compiled.metallic;
            material.emission = compiled.emission;
            if (value.contains("albedo")) material.albedo = vec3_from_json(value["albedo"], material.albedo);
            if (value.contains("roughness")) material.roughness = static_cast<f32>(value["roughness"].as_number(material.roughness));
            if (value.contains("metallic")) material.metallic = static_cast<f32>(value["metallic"].as_number(material.metallic));
            if (value.contains("emission")) material.emission = vec3_from_json(value["emission"], material.emission);
        }
    }
    return material;
}

} // namespace

bool load_obj_mesh(const std::string& path, Mesh& mesh, std::string* error) {
    if (!fs::is_file(path)) {
        if (error) *error = "not a file: " + path;
        return false;
    }
    std::ifstream file(path);
    if (!file) {
        if (error) *error = "cannot open file: " + path;
        return false;
    }
    std::string line;
    std::vector<math::Vec3> positions;
    std::vector<math::Vec3> normals;
    std::vector<i32> remap; // OBJ position index -> local vertex index
    mesh.vertices.clear();
    mesh.indices.clear();
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream tokens(line);
        std::string tag;
        tokens >> tag;
        if (tag == "v") {
            f32 x = 0, y = 0, z = 0;
            tokens >> x >> y >> z;
            positions.push_back(math::Vec3(x, y, z));
        } else if (tag == "vn") {
            f32 x = 0, y = 0, z = 0;
            tokens >> x >> y >> z;
            normals.push_back(math::Vec3(x, y, z));
        } else if (tag == "f") {
            std::vector<std::string> parts;
            std::string part;
            while (tokens >> part) parts.push_back(part);
            if (parts.size() < 3) continue;
            // Each part is v, v/vt, v//vn or v/vt/vn (1-based indices).
            // Corners referencing the same position are deduplicated through
            // remap so shared vertices are not duplicated per face.
            std::vector<u32> corner_indices;
            for (const std::string& token : parts) {
                const usize slash = token.find('/');
                const long v_index = std::atol(token.substr(0, slash == std::string::npos
                    ? token.size() : slash).c_str());
                long n_index = 0;
                if (token.find("//") != std::string::npos) {
                    n_index = std::atol(token.substr(token.find("//") + 2).c_str());
                } else {
                    const usize last_slash = token.rfind('/');
                    if (last_slash != std::string::npos && last_slash != slash)
                        n_index = std::atol(token.substr(last_slash + 1).c_str());
                }
                if (v_index <= 0 || static_cast<usize>(v_index) > positions.size()) continue;
                const usize source_index = static_cast<usize>(v_index - 1);
                if (remap.size() < positions.size()) remap.resize(positions.size(), -1);
                if (remap[source_index] < 0) {
                    Vertex vertex;
                    vertex.position = positions[source_index];
                    if (n_index > 0 && static_cast<usize>(n_index) <= normals.size())
                        vertex.normal = normals[static_cast<usize>(n_index - 1)];
                    else
                        vertex.normal = math::Vec3(0, 1, 0);
                    remap[source_index] = static_cast<i32>(mesh.vertices.size());
                    mesh.vertices.push_back(vertex);
                }
                corner_indices.push_back(static_cast<u32>(remap[source_index]));
            }
            // Triangulate the face as a fan.
            for (usize i = 1; i + 1 < corner_indices.size(); ++i) {
                mesh.indices.push_back(corner_indices[0]);
                mesh.indices.push_back(corner_indices[i]);
                mesh.indices.push_back(corner_indices[i + 1]);
            }
        }
    }
    if (mesh.vertices.empty() || mesh.indices.size() < 3) {
        if (error) *error = "OBJ file contains no triangulated faces: " + path;
        return false;
    }
    // Fill missing normals with smooth geometric normals per corner.
    for (usize i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const u32 a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
        math::Vec3 n = math::cross(mesh.vertices[b].position - mesh.vertices[a].position,
                                   mesh.vertices[c].position - mesh.vertices[a].position);
        const f32 len = n.length();
        n = len > 1e-10f ? n / len : math::Vec3(0, 1, 0);
        Vertex& va = mesh.vertices[a];
        if (va.normal == math::Vec3(0, 1, 0)) va.normal = n;
        Vertex& vb = mesh.vertices[b];
        if (vb.normal == math::Vec3(0, 1, 0)) vb.normal = n;
        Vertex& vc = mesh.vertices[c];
        if (vc.normal == math::Vec3(0, 1, 0)) vc.normal = n;
    }
    return true;
}

bool save_obj_mesh(const Mesh& mesh, const std::string& path, std::string* error) {
    if (mesh.vertices.empty() || mesh.indices.size() < 3) {
        if (error) *error = "mesh has no geometry to write";
        return false;
    }
    std::ofstream file(path);
    if (!file) {
        if (error) *error = "cannot open output file: " + path;
        return false;
    }
    file << "# NEON Engine generated mesh\n";
    file.precision(6);
    for (const Vertex& vertex : mesh.vertices) {
        file << "v " << vertex.position.x << ' ' << vertex.position.y << ' '
             << vertex.position.z << '\n';
    }
    for (const Vertex& vertex : mesh.vertices) {
        file << "vn " << vertex.normal.x << ' ' << vertex.normal.y << ' '
             << vertex.normal.z << '\n';
    }
    for (usize i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const u32 a = mesh.indices[i] + 1, b = mesh.indices[i + 1] + 1, c = mesh.indices[i + 2] + 1;
        file << "f " << a << "//" << a << ' ' << b << "//" << b << ' ' << c << "//" << c << '\n';
    }
    return static_cast<bool>(file);
}

bool load_render_scene(const json::Value& root, RenderScene& scene, std::string* error) {
    if (!root.is_object()) {
        if (error) *error = "render scene must be a JSON object";
        return false;
    }
    const json::Value settings_json = root["settings"].is_object()
        ? root["settings"] : json::Value(json::Type::Object);
    scene.settings = RenderSettings::from_json(settings_json, error);
    if (error && !error->empty()) return false;

    if (root.contains("camera")) {
        const json::Value& camera = root["camera"];
        scene.camera.position = vec3_from_json(camera["position"], scene.camera.position);
        scene.camera.target = vec3_from_json(camera["target"], scene.camera.target);
        scene.camera.up = vec3_from_json(camera["up"], scene.camera.up);
        if (camera.contains("rotation_deg")) {
            const auto angles = vec3_from_json(camera["rotation_deg"], {});
            const auto rotation = math::Mat4::rotation_euler(angles.x * 0.017453293f,
                                                             angles.y * 0.017453293f,
                                                             angles.z * 0.017453293f);
            scene.camera.target = scene.camera.position + rotation.transform_dir({0,0,-1});
            scene.camera.up = rotation.transform_dir({0,1,0});
        }
        const auto projection = camera["projection"].as_string("perspective");
        if (projection == "orthographic")
            scene.camera.orthographic_size = static_cast<f32>(camera["orthographic_size"].as_number(5));
        scene.camera.near_clip = static_cast<f32>(camera["near_clip"].as_number(0.001));
        scene.camera.far_clip = static_cast<f32>(camera["far_clip"].as_number(1000000));
        if ((projection != "perspective" && projection != "orthographic") ||
            (projection == "orthographic" && !(scene.camera.orthographic_size > 0)) ||
            !(scene.camera.near_clip >= 0 && scene.camera.far_clip > scene.camera.near_clip) ||
            math::cross(scene.camera.target - scene.camera.position, scene.camera.up).length_sq() < 1e-12f) {
            if (error) *error = "Invalid camera projection, clip planes or orientation";
            return false;
        }
        scene.camera.fov_y_deg = static_cast<f32>(camera["fov_y_deg"].as_number(
            scene.camera.fov_y_deg));
        if (!(scene.camera.fov_y_deg > 0 && scene.camera.fov_y_deg < 179)) {
            if (error) *error = "Camera FOV must be between 0 and 179 degrees";
            return false;
        }
    }

    if (root.contains("lights")) {
        const json::Value& lights = root["lights"];
        if (!lights.is_array()) {
            if (error) *error = "lights must be an array";
            return false;
        }
        for (usize i = 0; i < lights.size(); ++i) {
            const json::Value& entry = lights[i];
            if (!entry.is_object()) {
                if (error) *error = "light entry must be an object";
                return false;
            }
            Light light;
            const std::string type = entry["type"].as_string("point");
            if (type == "directional" || type == "sun") {
                light.type = LightType::Directional;
                light.direction = vec3_from_json(entry["direction"], light.direction).normalized();
            } else if (type == "sphere" || type == "area") {
                light.type = LightType::Sphere;
                light.radius = static_cast<f32>(entry["radius"].as_number(0.5));
            } else {
                light.type = LightType::Point;
            }
            light.position = vec3_from_json(entry["position"], light.position);
            light.color = vec3_from_json(entry["color"], light.color);
            light.intensity = static_cast<f32>(entry["intensity"].as_number(1.0));
            light.sun_angular_radius_deg =
                static_cast<f32>(entry["sun_angular_radius_deg"].as_number(1.0));
            scene.lights.push_back(light);
        }
    }

    if (!root.contains("meshes")) {
        if (error) *error = "render scene contains no meshes";
        return false;
    }
    const json::Value& meshes = root["meshes"];
    if (!meshes.is_array()) {
        if (error) *error = "meshes must be an array";
        return false;
    }
    for (usize i = 0; i < meshes.size(); ++i) {
        const json::Value& entry = meshes[i];
        if (!entry.is_object()) {
            if (error) *error = "mesh entry must be an object";
            return false;
        }
        Mesh mesh;
        if (entry.contains("obj")) {
            std::string obj_error;
            if (!load_obj_mesh(entry["obj"].as_string(), mesh, &obj_error)) {
                if (error) *error = obj_error;
                return false;
            }
        } else if (entry.contains("glb")) {
            GlbDocument doc;
            std::string glb_error;
            const std::string glb_path = entry["glb"].as_string();
            if (!load_glb_file(glb_path, doc, &glb_error)) {
                if (error) *error = glb_error;
                return false;
            }
            if (doc.meshes.empty()) {
                if (error) *error = "GLB has no renderable geometry: " + glb_path;
                return false;
            }
            // Keep one render mesh per GLB primitive so multi-material models
            // (car paint, glass, tires, headlights, neon) render with their own
            // materials instead of collapsing into the first submesh material.
            const math::Mat4 extra_transform = transform_from_json(entry["transform"]);
            for (auto& item : doc.meshes) {
                Mesh sub;
                sub.vertices = std::move(item.mesh.vertices);
                sub.indices = std::move(item.mesh.indices);
                sub.transform = extra_transform * item.mesh.transform;
                sub.double_sided = item.mesh.double_sided ||
                                   (entry["double_sided"].is_bool() && entry["double_sided"].as_bool());
                Material mat = entry.contains("material")
                    ? material_from_json(entry["material"]) : std::move(item.material);
                if (!entry.contains("material")) {
                    if (item.base_color_texture.valid())
                        mat.base_map = std::make_shared<GlbTexture>(std::move(item.base_color_texture));
                    if (item.normal_texture.valid())
                        mat.normal_map = std::make_shared<GlbTexture>(std::move(item.normal_texture));
                    if (item.emissive_texture.valid())
                        mat.emission_map = std::make_shared<GlbTexture>(std::move(item.emissive_texture));
                }
                scene.meshes.push_back(std::move(sub));
                scene.materials.push_back(std::move(mat));
            }
            continue;
        } else {
            const std::string shape = entry["shape"].as_string("box");
            PrimitiveParams params;
            params.size = static_cast<f32>(entry["size"].as_number(1.0));
            params.height = static_cast<f32>(entry["height"].as_number(1.0));
            params.inner_radius = static_cast<f32>(entry["inner_radius"].as_number(0.35));
            params.segments = std::clamp(entry["segments"].as_int(24), 3, 512);
            params.rings = std::clamp(entry["rings"].as_int(16), 2, 512);
            params.grid_x = std::clamp(entry["grid_x"].as_int(16), 2, 512);
            params.grid_z = std::clamp(entry["grid_z"].as_int(16), 2, 512);
            params.terrain_amplitude =
                static_cast<f32>(entry["terrain_amplitude"].as_number(1.5));
            params.terrain_octaves = std::clamp(entry["terrain_octaves"].as_int(4), 1, 8);
            params.seed = static_cast<u32>(std::max(0, entry["seed"].as_int(1)));
            const std::string style = entry["terrain_style"].as_string("hills");
            if (style == "mountains") params.terrain_style = TerrainStyle::Mountains;
            else if (style == "dunes") params.terrain_style = TerrainStyle::Dunes;
            else if (style == "islands") params.terrain_style = TerrainStyle::Islands;
            else params.terrain_style = TerrainStyle::Hills;
            std::string create_error;
            if (!create_model_by_name(shape, params, mesh, &create_error)) {
                if (error) *error = create_error;
                return false;
            }
        }
        mesh.transform = transform_from_json(entry["transform"]);
        mesh.double_sided = entry["double_sided"].as_bool(mesh.double_sided);
        scene.meshes.push_back(std::move(mesh));
        scene.materials.push_back(material_from_json(entry["material"]));
    }
    return true;
}

bool render_scene_bounds(const RenderScene& scene, math::Vec3& lo, math::Vec3& hi) {
    bool any = false;
    for (const Mesh& mesh : scene.meshes) {
        for (const Vertex& v : mesh.vertices) {
            const math::Vec3 p = mesh.transform.transform_point(v.position);
            if (!any) {
                lo = hi = p;
                any = true;
                continue;
            }
            lo = math::Vec3{std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = math::Vec3{std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
    }
    return any;
}

bool render_scene_from_document(const json::Value& document, RenderScene& scene, std::string* error) {
    if (!document.is_object() || document["format"].as_string() != "neon.scene") {
        if (error) *error = "not a neon.scene document";
        return false;
    }
    json::Value render_doc(json::Type::Object);
    if (document.contains("settings")) render_doc["settings"] = document["settings"];
    if (document.contains("camera")) render_doc["camera"] = document["camera"];
    if (document.contains("lights")) render_doc["lights"] = document["lights"];

    json::Value meshes(json::Type::Array);
    const json::Value& entities = document["entities"];
    for (size_t i = 0; i < entities.size(); ++i) {
        const json::Value& entity = entities[i];
        if (!entity.is_object() || !entity.contains("mesh") || !entity["mesh"].is_object()) continue;
        json::Value mesh = entity["mesh"];
        if (entity.contains("transform")) mesh["transform"] = entity["transform"];
        meshes.push_back(mesh);
    }
    if (meshes.size() == 0) {
        if (error) *error = "scene has no entity with a \"mesh\" object to render";
        return false;
    }
    render_doc["meshes"] = meshes;
    if (!load_render_scene(render_doc, scene, error)) return false;

    if (scene.lights.empty()) {
        Light sun;
        sun.type = LightType::Directional;
        sun.direction = math::Vec3{-0.4f, -0.8f, -0.3f}.normalized();
        scene.lights.push_back(sun);
    }
    if (!document.contains("camera")) {
        math::Vec3 lo{0, 0, 0}, hi{0, 0, 0};
        if (render_scene_bounds(scene, lo, hi)) {
            const math::Vec3 centre = (lo + hi) * 0.5f;
            const f32 radius = std::max(0.5f, (hi - lo).length() * 0.5f);
            const f32 half_fov = scene.camera.fov_y_deg * 0.5f * 3.14159265f / 180.0f;
            const f32 distance = radius / std::tan(half_fov) * 1.25f;
            const math::Vec3 dir = math::Vec3{0.6f, 0.45f, 1.0f}.normalized();
            scene.camera.target = centre;
            scene.camera.position = centre + dir * distance;
        }
    }
    return true;
}

} // namespace render
} // namespace neon
