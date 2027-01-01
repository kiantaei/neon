#include "catch_amalgamated.hpp"
#include "ai/pet_companion.h"
#include <cmath>
#include <string>
#include <vector>
using namespace neon;
using namespace neon::ai;
namespace {
bool approx(double a, double b, double eps = 1e-3) { return std::fabs(a - b) <= eps; }
bool has_event(const PetAction& a, PetEventKind k) {
    for (const auto& e : a.events) if (e.kind == k) return true;
    return false;
}
PetBrain tamed_dog() {
    PetBrain b(PetCollection::make_preset("dog"));
    b.set_position(math::Vec3(0, 0, 0));
    b.interact_feed(true);
    b.interact_feed(true);
    b.interact_feed(true); // trust 0.25*1.5*3 >= 0.7
    return b;
}
} // namespace

TEST_CASE("Pets presets round-trip and validate", "[pets]") {
    PetCollection c;
    c.pets = PetCollection::presets();
    REQUIRE_FALSE(c.has_errors());
    REQUIRE(c.pets.size() == 5);
    const auto j = c.to_json();
    REQUIRE(j["format"].as_string() == "neon.pets.v1");
    PetCollection back;
    REQUIRE(back.from_json(j));
    REQUIRE(back.pets.size() == 5);
    const PetConfig* dog = back.pet("buddy");
    REQUIRE(dog != nullptr);
    REQUIRE(dog->species == "dog");
    REQUIRE(dog->sound_alert.find("bark") != std::string::npos);
    // Duplicate id is an error.
    back.pets.push_back(back.pets.front());
    REQUIRE(back.has_errors());
}

TEST_CASE("Pet taming: feed raises trust, wild pet refuses commands", "[pets]") {
    PetBrain b(PetCollection::make_preset("dog"));
    b.set_position(math::Vec3(0, 0, 0));
    REQUIRE_FALSE(b.tamed());
    REQUIRE_FALSE(b.cmd_follow());
    REQUIRE_FALSE(b.cmd_sit());
    PetInputs in;
    in.owner = math::Vec3(3, 0, 0);
    auto refused = b.tick(0.1f, in);
    REQUIRE(has_event(refused, PetEventKind::CommandRefused));
    // Feeding with the tame item tames faster (0.25 plain, 0.375 with item).
    REQUIRE_FALSE(b.interact_feed(false)); // trust 0.25
    REQUIRE_FALSE(b.tamed());
    REQUIRE_FALSE(b.interact_feed(true));  // trust 0.625, still shy of 0.7
    REQUIRE(b.interact_feed(true));        // trust 1.0 -> tamed
    REQUIRE(b.tamed());
    auto a = b.tick(0.1f, in);
    REQUIRE(has_event(a, PetEventKind::Tamed));
    REQUIRE(b.cmd_follow());
}

TEST_CASE("Pet follow keeps distance band and teleports when far", "[pets]") {
    auto b = tamed_dog();
    REQUIRE(b.cmd_follow());
    PetInputs in;
    in.owner = math::Vec3(10, 0, 0);
    auto a = b.tick(0.1f, in);
    REQUIRE(a.moving);
    REQUIRE(approx(a.target.x, 10.0));
    // Very far owner: cheap teleport catch-up instead of running.
    in.owner = math::Vec3(200, 0, 0);
    auto far = b.tick(0.1f, in);
    REQUIRE(far.teleport);
    REQUIRE(has_event(far, PetEventKind::Teleported));
    // Inside the band: stand still.
    b.set_position(math::Vec3(199, 0, 0));
    in.owner = math::Vec3(200, 0, 0);
    auto near = b.tick(0.1f, in);
    REQUIRE_FALSE(near.moving);
}

TEST_CASE("Pet sit and stay hold position", "[pets]") {
    auto b = tamed_dog();
    b.set_position(math::Vec3(5, 0, 5));
    REQUIRE(b.cmd_sit());
    PetInputs in;
    in.owner = math::Vec3(20, 0, 20); // near enough that the pet stays awake
    auto a = b.tick(0.1f, in);
    REQUIRE(a.sit_pose);
    REQUIRE_FALSE(a.moving);
    REQUIRE(a.sound.find("sit") != std::string::npos);
    // Stay pins the pet to where it was told.
    REQUIRE(b.cmd_stay());
    b.set_position(math::Vec3(9, 0, 9)); // dragged away somehow
    auto s = b.tick(0.1f, in);
    REQUIRE(s.state == PetState::Stay);
    REQUIRE(s.moving);
    REQUIRE(approx(s.target.x, 5.0));
    REQUIRE(approx(s.target.z, 5.0));
}

TEST_CASE("Pet fetch goes to the item and brings it back with a flag", "[pets]") {
    auto b = tamed_dog();
    FlagMap flags;
    REQUIRE(b.cmd_fetch(math::Vec3(8, 0, 0)));
    PetInputs in;
    in.owner = math::Vec3(0, 0, 0);
    in.has_item = true;
    in.item = math::Vec3(8, 0, 0);
    auto go = b.tick(0.1f, in, &flags);
    REQUIRE(go.state == PetState::FetchGo);
    REQUIRE(go.moving);
    // Arrive at the item -> turns around.
    b.set_position(math::Vec3(8, 0, 0));
    auto turn = b.tick(0.1f, in, &flags);
    REQUIRE(turn.state == PetState::FetchReturn);
    // Arrive back at the owner -> fetched flag + event.
    b.set_position(math::Vec3(1, 0, 0));
    auto done = b.tick(0.1f, in, &flags);
    REQUIRE(done.state == PetState::Idle);
    REQUIRE(has_event(done, PetEventKind::Fetched));
    REQUIRE(flags["pet_buddy_fetched"] == "true");
    REQUIRE(flags["pet_buddy_state"] == "idle");
}

TEST_CASE("Pet ride attaches to the vehicle seat", "[pets]") {
    auto b = tamed_dog();
    REQUIRE(b.cmd_ride(math::Vec3(20, 0, 0), math::Vec3(0, 1.5f, 0)));
    PetInputs in;
    in.owner = math::Vec3(0, 0, 0);
    in.has_vehicle = true;
    in.vehicle = math::Vec3(20, 0, 0);
    auto a = b.tick(0.1f, in);
    REQUIRE(a.state == PetState::Ride);
    REQUIRE(a.teleport); // snaps onto the seat
    REQUIRE(approx(a.target.x, 20.0));
    REQUIRE(approx(a.target.y, 1.5));
    REQUIRE_FALSE(a.moving);
}

TEST_CASE("Pet attack chases, hits on cooldown, loyalty gates obedience", "[pets]") {
    auto b = tamed_dog();
    b.set_loyalty(0.9f);
    REQUIRE(b.cmd_attack(math::Vec3(30, 0, 0)));
    PetInputs in;
    in.owner = math::Vec3(0, 0, 0);
    in.has_target = true;
    in.target = math::Vec3(30, 0, 0);
    auto chase = b.tick(0.1f, in);
    REQUIRE(chase.state == PetState::Attack);
    REQUIRE(chase.moving);
    REQUIRE_FALSE(chase.attack_hit);
    // In range: hit lands once, then cooldown blocks the next tick.
    b.set_position(math::Vec3(29, 0, 0));
    FlagMap flags;
    auto hit = b.tick(0.1f, in, &flags);
    REQUIRE(hit.attack_hit);
    REQUIRE(approx(hit.damage, 10.0));
    REQUIRE(flags["pet_buddy_attacked"] == "true");
    auto blocked = b.tick(0.1f, in, &flags);
    REQUIRE_FALSE(blocked.attack_hit);
    // A neglected, disloyal pet refuses new attack commands.
    b.set_loyalty(0.1f);
    REQUIRE(b.cmd_release());
    REQUIRE_FALSE(b.cmd_attack(math::Vec3(0, 0, 0)));
    auto refused = b.tick(0.1f, in);
    REQUIRE(has_event(refused, PetEventKind::CommandRefused));
}

TEST_CASE("Pet emotions follow loyalty and decay", "[pets]") {
    PetBrain b(PetCollection::make_preset("robot")); // born tame, loyalty 0.95
    REQUIRE(b.tamed());
    b.set_position(math::Vec3(0, 0, 0));
    PetInputs in;
    in.owner = math::Vec3(1, 0, 0);
    auto happy = b.tick(0.3f, in);
    REQUIRE(happy.emotion == PetEmotion::Happy);
    // Ignored for a long time: loyalty decays, pet turns scared, then refuses.
    b.interact_ignore(100000.0f);
    REQUIRE(b.loyalty() < 0.05f);
    auto scared = b.tick(0.3f, in);
    REQUIRE(scared.emotion == PetEmotion::Scared);
    REQUIRE_FALSE(b.cmd_follow());
    // Feeding/petting a tame pet restores a little loyalty.
    const f32 before = b.loyalty();
    b.interact_pet();
    REQUIRE(b.loyalty() > before);
}

TEST_CASE("Pet flags mirror dialogue/quest flag conventions", "[pets]") {
    auto b = tamed_dog();
    FlagMap flags;
    b.write_flags(flags);
    REQUIRE(flags["pet_buddy_tamed"] == "true");
    REQUIRE(flags["pet_buddy_state"] == "idle");
    REQUIRE(flags["pet_buddy_emotion"] == "calm");
    // Custom reaction flag names are honored.
    PetConfig cfg = PetCollection::make_preset("dog");
    cfg.flag_fetched = "quest_ball_returned";
    PetBrain b2(cfg);
    b2.set_position(math::Vec3(0, 0, 0));
    b2.interact_feed(true); b2.interact_feed(true); b2.interact_feed(true);
    REQUIRE(b2.cmd_fetch(math::Vec3(1, 0, 0)));
    PetInputs in;
    in.owner = math::Vec3(0, 0, 0);
    in.has_item = true;
    in.item = math::Vec3(1, 0, 0);
    b2.set_position(math::Vec3(1, 0, 0));
    b2.tick(0.1f, in, &flags); // -> FetchReturn
    b2.set_position(math::Vec3(0, 0, 0));
    b2.tick(0.1f, in, &flags); // -> Idle + flag
    REQUIRE(flags["quest_ball_returned"] == "true");
}
