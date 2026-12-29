#include "catch_amalgamated.hpp"
#include "render/renderer.h"
#include "render/visibility.h"
#include "render/daylight.h"
#include "render/graphics_settings.h"
#include "core/seed_rng.h"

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
