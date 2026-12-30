#include "catch_amalgamated.hpp"
#include <cstring>
#include "render/renderer.h"
#include "render/png_writer.h"
#include "render/primitives.h"
#include "render/visibility.h"
#include "render/daylight.h"
#include "render/graphics_settings.h"
#include "core/seed_rng.h"
#include "third_party/stb/stb_image.h"

using namespace neon;

TEST_CASE("Ultra is a distinct engine preset and keeps authored lighting", "[render]") {
    using namespace render;
    bool valid = false;
    const auto preset = parse_graphics_preset("Ultra", &valid);
    REQUIRE(valid);
    REQUIRE(preset == GraphicsQualityPreset::Ultra);
    REQUIRE(parse_graphics_preset("very_high") == GraphicsQualityPreset::VeryHigh);
    RenderSettings settings;
    settings.time_of_day = 17.5f;
    GraphicsSettings::for_preset(preset).apply_to(settings);
    REQUIRE(settings.width == 1920);
    REQUIRE(settings.height == 1080);
    REQUIRE(settings.samples_per_pixel == 32);
    REQUIRE(settings.indirect_diffuse);
    REQUIRE(settings.soft_shadows_enabled);
    REQUIRE(settings.max_bounces == 8);
    REQUIRE(settings.time_of_day == 17.5f);
}

TEST_CASE("Hardware preset recommendation targets low-spec and integrated GPUs", "[render]") {
    using namespace render;
    constexpr u64 kGiB = 1024ULL * 1024ULL * 1024ULL;
    // 8 GB RAM, 4C/8T Ryzen 5 7520U + integrated Radeon 610M -> Low
    REQUIRE(GraphicsSettings::recommended_preset_for_hardware(8ULL * kGiB, 8, true) ==
            GraphicsQualityPreset::Low);
    REQUIRE(GraphicsSettings::recommended_preset_for_hardware(8ULL * kGiB, 12, false) ==
            GraphicsQualityPreset::Low);
    REQUIRE(GraphicsSettings::recommended_preset_for_hardware(16ULL * kGiB, 16, true) ==
            GraphicsQualityPreset::Medium);
    REQUIRE(GraphicsSettings::recommended_preset_for_hardware(16ULL * kGiB, 12, false) ==
            GraphicsQualityPreset::High);
    REQUIRE(GraphicsSettings::recommended_preset_for_hardware(32ULL * kGiB, 16, false) ==
            GraphicsQualityPreset::ExtraHigh);
    const auto low = GraphicsSettings::for_preset(GraphicsQualityPreset::Low);
    REQUIRE(low.render_scale == Catch::Approx(0.75f));
    REQUIRE(low.shadow_pcf_samples == 4);
    REQUIRE_FALSE(low.sky_clouds);
}

TEST_CASE("Solar hours preserve local lights and drive both sky and shadows", "[render]") {
    render::RenderSettings settings;
    render::Daylight sky;
    std::vector<render::Light> lights(2);
    lights[0].type = render::LightType::Sphere;
    lights[1].type = render::LightType::Directional;
    sky.prepare(settings, lights);
    REQUIRE(sky.sky.empty());
    REQUIRE(lights.size() == 2);
    settings.time_of_day = 12;
    settings.cloud_cover = 0;
    sky.prepare(settings, lights);
    REQUIRE(lights.size() == 2);
    REQUIRE(lights.front().type == render::LightType::Sphere);
    const auto sun = lights.back();
    REQUIRE(sun.direction.y < -0.8f);
    REQUIRE(sky.sample(-sun.direction).x > sky.sample({0,1,0}).x);
    const auto noon = sky.sample({0,1,0});
    settings.time_of_day = 0;
    sky.prepare(settings, lights);
    REQUIRE(lights.size() == 2);
    REQUIRE(lights.back().intensity < sun.intensity);
    REQUIRE(lights.back().direction.y < 0);
    REQUIRE(sky.sample({0,1,0}).z < noon.z);
    REQUIRE(sky.sample(-lights.back().direction).z > noon.z);
    const auto midnight = sky.sample({0,0,-1});
    settings.time_of_day = 24;
    sky.prepare(settings,lights);
    REQUIRE(sky.sample({0,0,-1}).x == midnight.x);
}

TEST_CASE("Time of day is opt-in and rejects out-of-range hours", "[render]") {
    render::RenderSettings settings;
    REQUIRE_FALSE(settings.to_json().contains("time_of_day"));
    settings.time_of_day = 17.5f;
    settings.cloud_cover = 0.25f;
    settings.sky_rotation_deg = 90;
    std::string error;
    auto json = settings.to_json();
    const auto saved = render::RenderSettings::from_json(json, &error);
    REQUIRE(error.empty());
    REQUIRE(saved.time_of_day == 17.5f);
    REQUIRE(saved.cloud_cover == 0.25f);
    REQUIRE(saved.sky_rotation_deg == 90);
    json["time_of_day"] = neon::json::Value(25.0);
    render::RenderSettings::from_json(json, &error);
    REQUIRE_FALSE(error.empty());
}

TEST_CASE("BVH traversal is deterministic across worker counts", "[render]") {
    render::RenderSettings settings;
    settings.width = 64;
    settings.height = 36;
    settings.samples_per_pixel = 2;
    settings.worker_threads = 1;
    auto scene = render::build_demo_scene(settings);
    render::Renderer renderer;
    const auto first = renderer.render(scene);
    const auto stats = renderer.telemetry();
    REQUIRE(first.valid());
    REQUIRE(stats.bvh_nodes > 1);
    REQUIRE(stats.shadow_rays > 0);
    REQUIRE(stats.ray_triangle_tests > 0);
    REQUIRE(stats.ray_triangle_tests < stats.primary_rays * stats.triangles);
    scene.settings.worker_threads = 3;
    renderer.prepare(scene);
    const auto second = renderer.render(scene);
    REQUIRE(first.pixels == second.pixels);
    REQUIRE(stats.ray_triangle_tests == renderer.telemetry().ray_triangle_tests);
}

TEST_CASE("Empty scenes skip triangle traversal", "[render]") {
    render::RenderScene scene;
    scene.settings.width = 8;
    scene.settings.height = 8;
    render::Renderer renderer;
    REQUIRE(renderer.render(scene).valid());
    REQUIRE(renderer.telemetry().ray_triangle_tests == 0);
}

TEST_CASE("Clip bounds preserve partially visible and mirrored meshes", "[render]") {
    render::MeshBounds bounds;
    const auto identity = math::Mat4::identity();
    REQUIRE(bounds.visible(identity));
    bounds.include({-1, -1, -1});
    bounds.include({1, 1, 1});
    const auto mirrored = math::Mat4::scaling({-2, 0.5f, 1});
    REQUIRE(bounds.visible(math::Mat4::translation({2.9f, 0, 0}) * mirrored));
    REQUIRE_FALSE(bounds.visible(math::Mat4::translation({3.1f, 0, 0}) * mirrored));
    const auto perspective = math::Mat4::perspective(1, 1, 0.25f, 100);
    REQUIRE(bounds.visible(perspective * math::Mat4::translation({0, 0, -4})));
    REQUIRE_FALSE(bounds.visible(perspective * math::Mat4::translation({0, 0, 4})));
    REQUIRE_FALSE(bounds.visible(perspective * math::Mat4::translation({0, 0, -110})));
}

TEST_CASE("SeedRng produces deterministic repeatable sequences", "[core]") {
    core::SeedRng a(421337);
    core::SeedRng b(421337);
    core::SeedRng c(999999);
    const auto v1 = a.next_u64();
    const auto v2 = b.next_u64();
    REQUIRE(v1 == v2);
    REQUIRE(v1 != c.next_u64());
    const float f = a.next_f32();
    REQUIRE(f >= 0.0f);
    REQUIRE(f < 1.0f);
    REQUIRE(f == b.next_f32());
    const float r = a.range(-5.0f, 10.0f);
    REQUIRE(r >= -5.0f);
    REQUIRE(r < 10.0f);
}

TEST_CASE("Daylight silver-lining clouds remain finite and brighten sunward", "[render]") {
    render::RenderSettings settings;
    settings.time_of_day = 16.5f;
    settings.cloud_cover = 0.65f;
    render::Daylight sky;
    std::vector<render::Light> lights;
    sky.prepare(settings, lights);
    REQUIRE_FALSE(sky.sky.empty());
    const auto sample = sky.sample({0.3f, 0.35f, -0.8f});
    REQUIRE(std::isfinite(sample.x));
    REQUIRE(std::isfinite(sample.y));
    REQUIRE(std::isfinite(sample.z));
    REQUIRE(sample.x > 0.0f);
}

TEST_CASE("Banded GI filter matches across worker counts and tracks luminance without lum buffer", "[render]") {
    render::RenderSettings settings;
    settings.width = 40;
    settings.height = 140; // spans multiple 64-row filter bands
    settings.samples_per_pixel = 2;
    settings.indirect_diffuse = true;
    settings.max_bounces = 1;
    settings.worker_threads = 1;

    render::RenderScene scene;
    scene.settings = settings;
    scene.meshes.push_back(render::create_box({2.0f, 2.0f, 2.0f}));
    render::Material mat;
    mat.albedo = {0.75f, 0.45f, 0.3f};
    mat.roughness = 0.7f;
    scene.materials.push_back(mat);
    render::Light sun;
    sun.type = render::LightType::Directional;
    sun.direction = math::Vec3{-0.4f, -0.8f, -0.5f}.normalized();
    sun.intensity = 2.2f;
    scene.lights.push_back(sun);
    scene.camera.position = {0.0f, 1.5f, 5.0f};
    scene.camera.target = {0.0f, 0.0f, 0.0f};

    render::Renderer single;
    const auto one = single.render(scene);
    const auto t1 = single.telemetry();

    scene.settings.worker_threads = 4;
    render::Renderer multi;
    const auto four = multi.render(scene);
    const auto t4 = multi.telemetry();

    REQUIRE(one.pixels == four.pixels);
    REQUIRE(t1.min_luminance <= t1.average_luminance);
    REQUIRE(t1.average_luminance <= t1.max_luminance);
    REQUIRE(t1.max_luminance > 0.0f);
    REQUIRE(t1.average_luminance == Catch::Approx(t4.average_luminance).margin(1e-5f));
}

TEST_CASE("Streaming PNG encoder round-trips multi-block images", "[render]") {
    constexpr u32 width = 200;
    constexpr u32 height = 100; // 80,100 raw bytes => spans multiple 65,535-byte deflate blocks
    std::vector<u8> rgba(static_cast<usize>(width) * height * 4);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            const usize i = (static_cast<usize>(y) * width + x) * 4;
            rgba[i + 0] = static_cast<u8>((x * 7 + y * 3) & 255);
            rgba[i + 1] = static_cast<u8>((y * 11) & 255);
            rgba[i + 2] = static_cast<u8>((x * 5 ^ y * 13) & 255);
            rgba[i + 3] = 255;
        }
    }
    std::string error;
    const auto encoded = render::encode_png(width, height, rgba, &error);
    REQUIRE(error.empty());
    REQUIRE(!encoded.empty());

    int dw = 0, dh = 0, comp = 0;
    stbi_uc* decoded = stbi_load_from_memory(encoded.data(), static_cast<int>(encoded.size()), &dw, &dh, &comp, 4);
    REQUIRE(decoded != nullptr);
    REQUIRE(dw == static_cast<int>(width));
    REQUIRE(dh == static_cast<int>(height));
    REQUIRE(std::memcmp(decoded, rgba.data(), rgba.size()) == 0);
    stbi_image_free(decoded);
}
