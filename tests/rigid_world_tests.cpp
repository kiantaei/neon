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
