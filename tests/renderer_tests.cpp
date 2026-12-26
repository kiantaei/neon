#include "catch_amalgamated.hpp"
#include "render/renderer.h"
#include "render/visibility.h"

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
