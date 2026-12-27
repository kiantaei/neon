#include "catch_amalgamated.hpp"
#include "physics/rigid_world.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

using namespace neon;
using math::Quat;
using math::Vec3;
using physics::RigidBox;
using physics::RigidWorld;

namespace {

RigidBox make_box(Vec3 position, Vec3 half = Vec3(0.5f, 0.5f, 0.5f), f32 mass = 1.0f) {
    RigidBox box;
    box.position = position;
    box.half_extents = half;
    box.mass = mass;
    return box;
}

void add_ground(RigidWorld& world) {
    world.add_box(make_box(Vec3(0, -0.5f, 0), Vec3(50, 0.5f, 50), 0.0f));
}

RigidBox make_ball(Vec3 position, float radius = 0.5f, float mass = 1.0f) {
    RigidBox ball = make_box(position, Vec3(0.5f, 0.5f, 0.5f), mass);
    ball.shape = physics::Shape::Sphere;
    ball.radius = radius;
    return ball;
}

void run(RigidWorld& world, float seconds) {
    for (int i = 0; i < static_cast<int>(seconds * 60.0f); ++i) world.step(1.0f / 60.0f);
}

} // namespace

TEST_CASE("rigid box comes to rest on static ground", "[physics][rigid]") {
    RigidWorld world;
    add_ground(world);
    const u32 id = world.add_box(make_box(Vec3(0, 3, 0)));
    run(world, 4.0f);
    CHECK(world.box(id).position.y == Catch::Approx(0.5f).margin(0.02f));
    CHECK(world.box(id).velocity.length() < 0.02f);
    CHECK(world.box(id).angular_velocity.length() < 0.02f);
    CHECK(world.contact_count() == 4);
}

TEST_CASE("tilted box tumbles and settles flat on a face", "[physics][rigid]") {
    RigidWorld world;
    add_ground(world);
    RigidBox box = make_box(Vec3(0, 3, 0));
    box.orientation = Quat::from_axis_angle(Vec3(1, 0.3f, 0.6f), 0.7f);
    const u32 id = world.add_box(box);
    run(world, 6.0f);
    const Quat q = world.box(id).orientation;
    const float upright = std::max({std::abs(q.rotate(Vec3(1, 0, 0)).y),
                                    std::abs(q.rotate(Vec3(0, 1, 0)).y),
                                    std::abs(q.rotate(Vec3(0, 0, 1)).y)});
    CHECK(upright > 0.999f);
    CHECK(world.box(id).position.y == Catch::Approx(0.5f).margin(0.02f));
    CHECK(world.box(id).angular_velocity.length() < 0.05f);
}

TEST_CASE("a tower of ten boxes stays standing", "[physics][rigid]") {
    RigidWorld world;
    add_ground(world);
    for (int i = 0; i < 10; ++i) world.add_box(make_box(Vec3(0, 0.5f + i * 1.0f, 0)));
    run(world, 10.0f);
    const Vec3 top = world.box(10).position;
    CHECK(top.y == Catch::Approx(9.5f).margin(0.1f));
    CHECK(std::abs(top.x) < 0.05f);
    CHECK(std::abs(top.z) < 0.05f);
    CHECK(world.box(10).velocity.length() < 0.05f);
}

TEST_CASE("an off-centre hit makes a box spin and conserves momentum", "[physics][rigid]") {
    RigidWorld world;
    world.set_gravity(Vec3(0, 0, 0));
    RigidBox bullet = make_box(Vec3(-3, 0.4f, 0));
    bullet.velocity = Vec3(5, 0, 0);
    const u32 a = world.add_box(bullet);
    const u32 b = world.add_box(make_box(Vec3(0, 0, 0)));
    run(world, 1.0f);
    CHECK(world.box(a).velocity.x + world.box(b).velocity.x == Catch::Approx(5.0f).margin(0.01f));
    CHECK(world.box(b).velocity.x > 0.5f);
    CHECK(std::abs(world.box(b).angular_velocity.z) > 0.1f);
}

TEST_CASE("edge to edge contact separates crossing boxes", "[physics][rigid]") {
    RigidWorld world;
    world.set_gravity(Vec3(0, 0, 0));
    RigidBox lower = make_box(Vec3(0, 0, 0), Vec3(2, 0.2f, 0.2f), 0.0f);
    lower.orientation = Quat::from_axis_angle(Vec3(1, 0, 0), 0.785398f);
    RigidBox upper = make_box(Vec3(0, 1, 0), Vec3(0.2f, 0.2f, 2));
    upper.orientation = Quat::from_axis_angle(Vec3(0, 0, 1), 0.785398f);
    upper.velocity = Vec3(0, -2, 0);
    world.add_box(lower);
    const u32 id = world.add_box(upper);
    run(world, 1.0f);
    CHECK(world.box(id).position.y > 0.5f);
    CHECK(world.box(id).velocity.y > -0.05f);
}

TEST_CASE("invalid rigid boxes are rejected", "[physics][rigid]") {
    RigidWorld world;
    CHECK_THROWS_AS(world.add_box(make_box(Vec3(0, 0, 0), Vec3(0, 1, 1))), std::invalid_argument);
    CHECK_THROWS_AS(world.add_box(make_box(Vec3(0, 0, 0), Vec3(1, 1, 1), -1.0f)),
                    std::invalid_argument);
    CHECK_THROWS_AS(world.step(0.0f), std::invalid_argument);
}

TEST_CASE("a sliding ball starts to roll", "[physics][rigid][sphere]") {
    RigidWorld world;
    add_ground(world);
    RigidBox ball = make_ball(Vec3(0, 0.5f, 0));
    ball.velocity = Vec3(5, 0, 0);
    const u32 id = world.add_body(ball);
    run(world, 2.0f);
    const RigidBox& after = world.body(id);
    CHECK(after.position.y == Catch::Approx(0.5f).margin(0.02f));
    // Rolling without slipping: speed = spin * radius, at 5/7 of the start speed.
    CHECK(after.velocity.x == Catch::Approx(5.0f * 5.0f / 7.0f).margin(0.1f));
    CHECK(-after.angular_velocity.z * 0.5f == Catch::Approx(after.velocity.x).margin(0.05f));
}

TEST_CASE("balls bounce off each other and conserve momentum", "[physics][rigid][sphere]") {
    RigidWorld world;
    world.set_gravity(Vec3(0, 0, 0));
    RigidBox moving = make_ball(Vec3(-2, 0, 0));
    moving.velocity = Vec3(4, 0, 0);
    moving.restitution = 1.0f;
    const u32 a = world.add_body(moving);
    const u32 b = world.add_body(make_ball(Vec3(0, 0, 0)));
    run(world, 1.0f);
    CHECK(world.body(a).velocity.x == Catch::Approx(0.0f).margin(0.05f));
    CHECK(world.body(b).velocity.x == Catch::Approx(4.0f).margin(0.05f));
}

TEST_CASE("a resting stack sleeps and a ball wakes and topples it", "[physics][rigid][sleep]") {
    RigidWorld world;
    add_ground(world);
    for (int i = 0; i < 6; ++i) world.add_box(make_box(Vec3(0, 0.5f + i * 1.0f, 0)));
    run(world, 4.0f);
    for (u32 id = 1; id <= 6; ++id) CHECK(world.sleeping(id));
    CHECK(world.contact_count() == 24);

    RigidBox ball = make_ball(Vec3(-6, 1.5f, 0), 0.6f, 8.0f);
    ball.velocity = Vec3(14, 1, 0);
    world.add_body(ball);
    run(world, 3.0f);
    CHECK(world.body(6).position.y < 3.0f);
    CHECK(std::abs(world.body(2).position.x) > 0.5f);
}

TEST_CASE("sleeping boxes fall when their support moves away", "[physics][rigid][sleep]") {
    RigidWorld world;
    add_ground(world);
    const u32 shelf = world.add_box(make_box(Vec3(0, 2, 0), Vec3(1, 0.1f, 1), 0.0f));
    const u32 crate = world.add_box(make_box(Vec3(0, 2.6f, 0)));
    run(world, 2.0f);
    REQUIRE(world.sleeping(crate));
    world.body(shelf).position = Vec3(20, 2, 0);
    run(world, 2.0f);
    CHECK(world.body(crate).position.y == Catch::Approx(0.5f).margin(0.02f));
}

TEST_CASE("giving a sleeping box a velocity wakes it", "[physics][rigid][sleep]") {
    RigidWorld world;
    add_ground(world);
    const u32 id = world.add_box(make_box(Vec3(0, 0.5f, 0)));
    run(world, 2.0f);
    REQUIRE(world.sleeping(id));
    world.body(id).velocity = Vec3(0, 5, 0);
    world.step(1.0f / 60.0f);
    CHECK_FALSE(world.sleeping(id));
    CHECK(world.body(id).position.y > 0.55f);
}
