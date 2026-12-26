#include "catch_amalgamated.hpp"
#include "render/renderer.h"

using namespace neon;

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
