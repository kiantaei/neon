#include "catch_amalgamated.hpp"
#include "particles/particle_system.h"

using namespace neon;
using namespace neon::particles;

TEST_CASE("Animation bursts follow the entity and consume only their channel", "[particles]") {
    ecs::World world;
    auto system = std::make_unique<ParticleSystem>(2);
    auto& particles = *system;
    world.add_system(std::move(system));
    Burst burst;
    burst.count = 4;
    burst.spread = {};
    burst.initial.vel = {0, 2, 0};
    REQUIRE(particles.define("dust", burst));
    const auto actor = world.create_entity();
    auto& transform = world.add_component<math::Transform>(actor);
    transform.position = {3, 4, 5};
    transform.scale = {2, 1, 1};
    auto& events = world.add_component<AnimationEvents>(actor);
    events.pending = {{"sound", "step"}, {"particle", "dust", {1, 0, 0}}};
    world.update(0.25f);
    REQUIRE(particles.size() == 2);
    REQUIRE(particles.particles()[0].pos == math::Vec3(5, 4, 5));
    REQUIRE(events.pending.size() == 1);
    REQUIRE(events.pending[0].channel == "sound");
    REQUIRE_FALSE(particles.emit("dust", {}));
    world.update(0.5f);
    REQUIRE(particles.particles()[0].pos.y == 5);
    REQUIRE(particles.particles()[0].draw().alpha == 0.5f);
    world.update(0.5f);
    REQUIRE(particles.size() == 0);
    REQUIRE_FALSE(particles.emit("unknown", {}));
    REQUIRE(particles.emit("dust", {}));
    particles.set_capacity(0);
    REQUIRE(particles.size() == 0);
}
