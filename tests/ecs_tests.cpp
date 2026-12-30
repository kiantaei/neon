#include "catch_amalgamated.hpp"

#include "ecs/world.h"

namespace {

struct Position {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct Velocity {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

class MovementSystem final : public neon::ecs::System {
public:
    void update(neon::ecs::World& world, neon::f32 dt) override {
        world.view<Position, Velocity>([dt](neon::ecs::Entity, Position& p,
                                            const Velocity& v) {
            p.x += v.x * dt;
            p.y += v.y * dt;
            p.z += v.z * dt;
        });
    }

    const char* name() const override { return "movement"; }
};

} // namespace

TEST_CASE("ECS entities are generation checked and recycled", "[ecs]") {
    neon::ecs::World world;
    const auto first = world.create_entity();
    const auto second = world.create_entity();

    REQUIRE(first.valid());
    REQUIRE(first != second);
    REQUIRE(world.is_alive(first));
    REQUIRE(world.living_entity_count() == 2);

    world.destroy_entity(first);
    REQUIRE_FALSE(world.is_alive(first));
    REQUIRE(world.living_entity_count() == 1);

    const auto recycled = world.create_entity();
    REQUIRE(recycled.index() == first.index());
    REQUIRE(recycled != first);
    REQUIRE(world.is_alive(recycled));
    REQUIRE_FALSE(world.is_alive(first));
}

TEST_CASE("ECS sparse stores preserve components across removal", "[ecs]") {
    neon::ecs::World world;
    const auto a = world.create_entity();
    const auto b = world.create_entity();
    const auto c = world.create_entity();

    world.add_component<Position>(a, Position{1.0f, 2.0f, 3.0f});
    world.add_component<Position>(b, Position{4.0f, 5.0f, 6.0f});
    world.add_component<Position>(c, Position{7.0f, 8.0f, 9.0f});
    world.add_component<Velocity>(a, Velocity{2.0f, 0.0f, 0.0f});

    REQUIRE(world.count<Position>() == 3);
    REQUIRE(world.has_component<Velocity>(a));
    REQUIRE_FALSE(world.has_component<Velocity>(b));

    world.remove_component<Position>(b);
    REQUIRE_FALSE(world.has_component<Position>(b));
    REQUIRE(world.count<Position>() == 2);
    REQUIRE(world.get_component<Position>(a).x == 1.0f);
    REQUIRE(world.get_component<Position>(c).x == 7.0f);

    world.destroy_entity(a);
    REQUIRE(world.count<Position>() == 1);
    REQUIRE(world.count<Velocity>() == 0);
    REQUIRE(world.get_component<Position>(c).z == 9.0f);
}

TEST_CASE("ECS views and systems update real component data", "[ecs]") {
    neon::ecs::World world;
    const auto entity = world.create_entity();
    world.add_component<Position>(entity, Position{0.0f, 1.0f, 2.0f});
    world.add_component<Velocity>(entity, Velocity{2.0f, 4.0f, -2.0f});
    world.add_component<Position>(world.create_entity(), Position{10.0f, 0.0f, 0.0f});

    int moving = 0;
    world.view<Position, Velocity>([&](neon::ecs::Entity, Position&, const Velocity&) {
        ++moving;
    });
    REQUIRE(moving == 1);

    world.add_system(std::make_unique<MovementSystem>());
    world.update(0.5f);

    const auto& position = world.get_component<Position>(entity);
    REQUIRE(position.x == 1.0f);
    REQUIRE(position.y == 3.0f);
    REQUIRE(position.z == 1.0f);
}

#include "ecs/animation.h"
#include "ecs/audio.h"
#include "ecs/text.h"
#include "particles/particle_system.h"

TEST_CASE("Animation markers drive audio and particles once per cycle", "[ecs][audio]") {
    using namespace neon;
    ecs::World world;
    world.add_system(std::make_unique<ecs::AnimationSystem>());
    auto audio = std::make_unique<ecs::AudioSystem>();
    auto& mixer = audio->mixer();
    audio::SoundSource step;
    step.duration_seconds = 0.01f;
    audio->define("step", step);
    world.add_system(std::move(audio));
    auto particles = std::make_unique<particles::ParticleSystem>();
    auto& effects = *particles;
    particles::Burst dust;
    dust.initial.life = 0.5f;
    REQUIRE(effects.define("dust", dust));
    world.add_system(std::move(particles));
    const auto actor = world.create_entity();
    world.add_component<math::Transform>(actor).position = {2, 0, 0};
    world.add_component<ecs::AnimationEvents>(actor);
    auto& clip = world.add_component<ecs::Animator>(actor);
    clip.markers = {{0, {"audio", "step"}}, {0, {"particle", "dust"}}};
    world.update(0.25f);
    REQUIRE(effects.size() == 12);
    REQUIRE(mixer.source_count() == 1);
    auto output = mixer.render(480);
    REQUIRE(output.peak > 0);
    REQUIRE(mixer.telemetry().active_sources == 0);
    world.update(0.75f);
    REQUIRE(mixer.source_count() == 0);
    REQUIRE(effects.size() == 0);
    world.update(0.1f);
    REQUIRE(mixer.source_count() == 1);
    REQUIRE(effects.size() == 12);
}

TEST_CASE("Recycled entities cannot control a replacement emitter", "[ecs][audio]") {
    using namespace neon;
    ecs::World world;
    ecs::AudioSystem audio;
    const auto old = world.create_entity();
    world.add_component<math::Transform>(old);
    world.add_component<ecs::AudioEmitter>(old);
    audio.update(world, 0);
    REQUIRE(audio.mixer().source_count() == 1);
    world.destroy_entity(old);
    const auto next = world.create_entity();
    world.add_component<math::Transform>(next).position = {1, 0, 0};
    world.add_component<ecs::Listener>(next);
    world.remove_component<ecs::Listener>(old);
    REQUIRE_FALSE(world.has_component<ecs::Listener>(old));
    audio.update(world, 0);
    REQUIRE(audio.mixer().source_count() == 0);
    REQUIRE(audio.mixer().listener().position.x == 1);
}

TEST_CASE("Localized HUD layout respects wrapping, alignment and pivot", "[ecs][text]") {
    using namespace neon::ecs;
    TextRenderer text;
    text.text = "Fallback";
    text.key = "title";
    text.auto_key = scene_text_key("Main Hall", "door");
    text.wrap = 30;
    text.pivot = {0.5f, 0.5f};
    text.outline = 1;
    Localization translations{{"scene.main_hall.door", "Open door"}};
    const auto layout = layout_text(text, translations);
    REQUIRE(layout.lines.size() == 2);
    REQUIRE(layout.lines[0].text == "Open");
    REQUIRE(layout.bounds_size.x == 26);
    REQUIRE(layout.bounds_at.y == -9);
    translations["title"] = "Exit";
    REQUIRE(shown_text(text, translations) == "Exit");
    REQUIRE(shown_text(text, {}) == "Fallback");
}

TEST_CASE("Two-component view visits exact intersection regardless of store sizes", "[ecs]") {
    struct DenseComp { int v = 0; };
    struct RareComp { int id = 0; };
    neon::ecs::World world;
    int expected_sum = 0;
    for (int i = 0; i < 100; ++i) {
        const auto e = world.create_entity();
        auto& d = world.add_component<DenseComp>(e, {i});
        REQUIRE(d.v == i);
        if (i % 10 == 0) {
            auto& r = world.add_component<RareComp>(e, {i * 2});
            REQUIRE(r.id == i * 2);
            expected_sum += i + i * 2;
        }
    }
    int count_ab = 0, sum_ab = 0;
    world.view<DenseComp, RareComp>([&](neon::ecs::Entity, DenseComp& d, RareComp& r) {
        ++count_ab;
        sum_ab += d.v + r.id;
    });
    int count_ba = 0, sum_ba = 0;
    world.view<RareComp, DenseComp>([&](neon::ecs::Entity, RareComp& r, DenseComp& d) {
        ++count_ba;
        sum_ba += d.v + r.id;
    });
    REQUIRE(count_ab == 10);
    REQUIRE(count_ba == 10);
    REQUIRE(sum_ab == expected_sum);
    REQUIRE(sum_ba == expected_sum);
}
