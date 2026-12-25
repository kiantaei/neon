#include "catch_amalgamated.hpp"

#include "assets/asset_pipeline.h"
#include "render/glb_io.h"
#include "render/hero_model.h"
#include "render/renderer.h"
#include "serialization/json.h"

#include <string>
#include <vector>

using namespace neon;

TEST_CASE("GLB exporter/importer round-trips multi-material geometry", "[glb]") {
    render::GlbDocument source = render::create_interceptor_car();
    REQUIRE(source.meshes.size() == 7);
    REQUIRE(source.triangle_count > 600);
    REQUIRE(source.vertex_count > 1000);

    std::vector<u8> bytes;
    std::string error;
    REQUIRE(render::encode_glb(source, bytes, &error));
    REQUIRE(bytes.size() > 100);
    REQUIRE(std::string(reinterpret_cast<const char*>(bytes.data()), 4) == "glTF");

    render::GlbDocument decoded;
    REQUIRE(render::decode_glb(bytes, decoded, &error));
    REQUIRE(decoded.meshes.size() == source.meshes.size());
    REQUIRE(decoded.vertex_count == source.vertex_count);
    REQUIRE(decoded.triangle_count == source.triangle_count);
    REQUIRE(decoded.has_bounds);
    REQUIRE(decoded.bounds_max.y > 1.0f);
    REQUIRE(decoded.bounds_max.z > 2.0f);
    REQUIRE(decoded.meshes[0].material.metallic > 0.5f);
    REQUIRE(decoded.meshes[5].material.emission.x > 1.0f); // emissive headlights

    // Asset pipeline inspection must report real geometry, not zeros.
    const std::string path = (std::string(NEON_TEST_SOURCE_DIR) + "/assets/models/NeonInterceptor.glb");
    const auto inspection = assets::inspect_asset(path);
    REQUIRE(inspection.info.vertex_count == source.vertex_count);
    REQUIRE(inspection.info.triangle_count == source.triangle_count);
}

TEST_CASE("GLB loader decodes all online sample assets with real triangles", "[glb]") {
    const std::string base = std::string(NEON_TEST_SOURCE_DIR) + "/assets/models/";
    for (const char* name : {"Duck.glb", "CesiumMilkTruck.glb", "DamagedHelmet.glb",
                             "BoxAnimated.glb", "ToyCar.glb", "NeonRunner.glb"}) {
        render::GlbDocument doc;
        std::string error;
        REQUIRE(render::load_glb_file(base + name, doc, &error));
        REQUIRE(doc.triangle_count > 100);
        REQUIRE(doc.vertex_count > 50);
        REQUIRE(doc.has_bounds);
        REQUIRE(doc.meshes.size() >= 1);
    }
}

TEST_CASE("GLB malformed inputs are rejected with errors", "[glb]") {
    std::vector<u8> bad{'n', 'o', 't', 'g', 'l', 't', 'f', 0};
    render::GlbDocument doc;
    std::string error;
    REQUIRE_FALSE(render::decode_glb(bad, doc, &error));
    REQUIRE_FALSE(error.empty());

    // Valid magic/version but truncated JSON chunk.
    std::vector<u8> trunc(28, 0);
    trunc[0] = 'g'; trunc[1] = 'l'; trunc[2] = 'T'; trunc[3] = 'F';
    trunc[4] = 2;
    REQUIRE_FALSE(render::decode_glb(trunc, doc, &error));
    REQUIRE_FALSE(error.empty());
}

TEST_CASE("Render scene JSON can reference GLB models directly", "[glb]") {
    const std::string path = std::string(NEON_TEST_SOURCE_DIR) + "/assets/models/NeonInterceptor.glb";
    json::Value doc(json::Type::Object);
    doc["format"] = json::Value("neon.render");
    doc["settings"] = json::Value(json::Type::Object);
    json::Value meshes(json::Type::Array);
    json::Value entry(json::Type::Object);
    entry["glb"] = json::Value(path);
    meshes.push_back(entry);
    doc["meshes"] = meshes;

    render::RenderScene scene;
    std::string error;
    REQUIRE(render::load_render_scene(doc, scene, &error));
    REQUIRE(scene.meshes.size() == 7);   // per-primitive materials preserved
    REQUIRE(scene.materials.size() == 7);
    usize total_indices = 0;
    for (const auto& m : scene.meshes) total_indices += m.indices.size();
    REQUIRE(total_indices > 1800);
    REQUIRE(scene.materials[0].metallic > 0.5f);
    // Glass cabin (submesh 1) has low roughness and dark albedo, distinct from body paint.
    REQUIRE(scene.materials[1].roughness < scene.materials[0].roughness);
}

TEST_CASE("GLB loader decodes embedded baseColor textures from online models", "[glb]") {
    const std::string base = std::string(NEON_TEST_SOURCE_DIR) + "/assets/models/";
    for (const char* name : {"Duck.glb", "DamagedHelmet.glb", "CesiumMilkTruck.glb"}) {
        render::GlbDocument doc;
        std::string error;
        REQUIRE(render::load_glb_file(base + name, doc, &error));
        REQUIRE(doc.meshes.size() >= 1);
        bool found_tex = false;
        for (const auto& m : doc.meshes) {
            if (!m.base_color_texture.valid()) continue;
            found_tex = true;
            // Verify pixel data is not a uniform placeholder color.
            const auto& px = m.base_color_texture.rgba;
            bool varied = false;
            for (usize i = 4; i < px.size() && !varied; i += 4)
                if (px[i] != px[0] || px[i + 1] != px[1]) varied = true;
            REQUIRE(varied);
        }
        REQUIRE(found_tex);
    }
}
