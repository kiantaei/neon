#include "catch_amalgamated.hpp"

#include "physics/physics_world.h"
#include "serialization/json.h"

#include <cmath>

TEST_CASE("plane CCD preserves impact velocity for restitution", "[physics]") {
    for (float restitution : {0.0f, 0.5f, 1.0f}) {
        neon::physics::PhysicsWorld world;
        world.set_gravity(neon::math::Vec3(0, 0, 0));
        world.add_plane(neon::physics::Plane{});
        neon::physics::SphereBody body;
        body.position = neon::math::Vec3(0, 2, 0);
        body.velocity = neon::math::Vec3(2, -10, 0);
        body.radius = 0.5f;
        body.restitution = restitution;
        body.friction = 0;
        auto handle = world.add_body(body);
        world.step(0.2f);
        REQUIRE(world.telemetry().ccd_hits == 1);
        REQUIRE(std::abs(world.get_body(handle)->velocity.y - 10 * restitution) < 1e-4f);
        REQUIRE(std::abs(world.get_body(handle)->velocity.x - 2) < 1e-4f);
        REQUIRE(world.get_body(handle)->position.y >= 0.499f);
    }
}

TEST_CASE("plane normalization preserves its equation", "[physics]") {
    neon::physics::PhysicsWorld world;
    world.set_gravity(neon::math::Vec3(0, 0, 0));
    neon::physics::Plane plane;
    plane.normal = neon::math::Vec3(0, 2, 0);
    plane.offset = -4;
    world.add_plane(plane);
    neon::physics::SphereBody body;
    body.position = neon::math::Vec3(0, 5, 0);
    body.velocity = neon::math::Vec3(0, -10, 0);
    body.radius = 0.5f;
    body.restitution = 0;
    auto handle = world.add_body(body);
    world.step(0.4f);
    REQUIRE(world.telemetry().ccd_hits == 1);
    REQUIRE(std::abs(world.get_body(handle)->position.y - 2.5f) < 1e-4f);
}

TEST_CASE("physics sphere settles on a real plane contact", "[physics]") {
    neon::physics::PhysicsWorld world(12);
    neon::physics::Plane ground;
    world.add_plane(ground);

    neon::physics::SphereBody body;
    body.position = neon::math::Vec3(0.0f, 2.0f, 0.0f);
    body.radius = 0.5f;
    body.restitution = 0.0f;
    const auto handle = world.add_body(body);
    bool saw_contact = false;
    for (int i = 0; i < 240; ++i) {
        world.step(1.0f / 60.0f);
        saw_contact = saw_contact || world.telemetry().contact_pairs > 0;
    }

    const auto* settled = world.get_body(handle);
    REQUIRE(settled != nullptr);
    REQUIRE(settled->position.y >= 0.49f);
    REQUIRE(std::abs(settled->position.y - 0.5f) < 0.08f);
    REQUIRE(std::abs(settled->velocity.y) < 0.2f);
    REQUIRE(saw_contact);
    REQUIRE(world.telemetry().solver_iterations > 0);
    REQUIRE(world.telemetry().ccd_checks > 0);
    REQUIRE(world.telemetry().frame_time_ms >= 0.0);

    std::string error;
    const auto report = neon::json::parse(world.telemetry().to_json(), &error);
    REQUIRE(error.empty());
    REQUIRE(report["solver_iterations"].as_int() > 0);
}

TEST_CASE("physics sphere collision applies an impulse", "[physics]") {
    neon::physics::PhysicsWorld world;
    world.set_gravity(neon::math::Vec3(0.0f, 0.0f, 0.0f));

    neon::physics::SphereBody a;
    a.position = neon::math::Vec3(0.0f, 0.0f, 0.0f);
    a.velocity = neon::math::Vec3(1.0f, 0.0f, 0.0f);
    a.radius = 0.5f;
    a.restitution = 1.0f;
    a.friction = 0.0f;
    neon::physics::SphereBody b = a;
    b.position = neon::math::Vec3(1.5f, 0.0f, 0.0f);
    b.velocity = neon::math::Vec3(-1.0f, 0.0f, 0.0f);
    const auto first = world.add_body(a);
    const auto second = world.add_body(b);

    world.step(0.3f);
    REQUIRE(world.get_body(first)->velocity.x < 0.0f);
    REQUIRE(world.get_body(second)->velocity.x > 0.0f);
    REQUIRE(world.telemetry().contact_pairs == 1);
}

TEST_CASE("physics raycast reports sphere intersection", "[physics]") {
    neon::physics::PhysicsWorld world;
    neon::physics::SphereBody body;
    body.radius = 1.0f;
    const auto handle = world.add_body(body);

    const auto hits = world.raycast(neon::math::Vec3(-3.0f, 0.0f, 0.0f),
                                    neon::math::Vec3(1.0f, 0.0f, 0.0f), 10.0f);
    REQUIRE(hits.size() == 1);
    REQUIRE(hits[0].body == handle);
    REQUIRE(std::abs(hits[0].distance - 2.0f) < 1e-4f);
    REQUIRE(std::abs(hits[0].normal.x + 1.0f) < 1e-4f);
    REQUIRE(world.telemetry().raycast_count == 1);
}

TEST_CASE("physics constraints and recycled handles remain valid", "[physics]") {
    neon::physics::PhysicsWorld world;
    world.set_gravity(neon::math::Vec3(0.0f, 0.0f, 0.0f));
    neon::physics::SphereBody body;
    body.radius = 0.1f;
    body.position = neon::math::Vec3(0.0f, 0.0f, 0.0f);
    const auto a = world.add_body(body);
    body.position = neon::math::Vec3(2.0f, 0.0f, 0.0f);
    const auto b = world.add_body(body);
    world.add_distance_constraint(a, b, 1.0f, 1.0f);
    world.step(1.0f / 60.0f);
    const float distance = (world.get_body(b)->position - world.get_body(a)->position).length();
    REQUIRE(std::abs(distance - 1.0f) < 0.01f);

    REQUIRE(world.remove_body(a));
    REQUIRE_FALSE(world.is_alive(a));
    const auto recycled = world.add_body(body);
    REQUIRE(recycled.index == a.index);
    REQUIRE(recycled != a);
    REQUIRE(world.is_alive(recycled));
    REQUIRE_FALSE(world.is_alive(a));
}
