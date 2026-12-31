#include "catch_amalgamated.hpp"
#include "gameplay/combat.h"
#include "gameplay/destructibles.h"
#include "gameplay/inventory.h"
#include "gameplay/music.h"
#include "gameplay/progression.h"
#include <cmath>
#include <string>
#include <vector>
using namespace neon;
using namespace neon::gameplay;
namespace {
bool any_contains(const std::vector<std::string>& items, const std::string& needle) {
    for (const auto& s : items) {
        if (s.find(needle) != std::string::npos) return true;
    }
    return false;
}
bool approx(double a, double b, double eps = 1e-3) { return std::fabs(a - b) <= eps; }
} // namespace

// ------------------------------------------------------------------- combat
TEST_CASE("Combat boss preset round-trips and phases multiply damage", "[gameplay]") {
    auto c = CombatConfig::make_preset("boss");
    REQUIRE_FALSE(c.has_errors());
    REQUIRE(c.fighters.size() == 2);
    const auto j = c.to_json();
    REQUIRE(j["format"].as_string() == "neon.combat.v1");
    CombatConfig back;
    REQUIRE(back.from_json(j));
    REQUIRE(back.fighters.size() == 2);
    const Fighter* boss = back.fighter("cellar_boss");
    REQUIRE(boss != nullptr);
    REQUIRE(boss->phases.size() == 3);
    // Calm phase: 1x attack, tail sweep only.
    const auto calm = back.simulate("cellar_boss", 0.9f);
    REQUIRE(calm["phase"].as_string() == "phase_1");
    REQUIRE(approx(calm["attack_mult"].as_number(), 1.0));
    REQUIRE(calm["abilities"].size() == 1);
    // Enraged phase: 1.5x attack, summon unlocked.
    const auto enraged = back.simulate("cellar_boss", 0.3f);
    REQUIRE(enraged["phase"].as_string() == "phase_2");
    REQUIRE(approx(enraged["attack_mult"].as_number(), 1.5));
    REQUIRE(enraged["abilities"].size() == 2);
    REQUIRE(approx(enraged["weapons"][0]["damage"].as_number(), 36.0)); // 24 * 1.5
    // Desperate phase.
    const auto desperate = back.simulate("cellar_boss", 0.1f);
    REQUIRE(desperate["phase"].as_string() == "phase_3");
    REQUIRE(approx(desperate["attack_mult"].as_number(), 2.0));
    // Unknown fighter errors cleanly.
    REQUIRE(back.simulate("nope", 1.0f)["error"].as_string().find("unknown") != std::string::npos);
}

TEST_CASE("Combat validation flags duplicate fighters", "[gameplay]") {
    auto c = CombatConfig::make_preset("default");
    c.fighters.push_back(c.fighters.front());
    REQUIRE(c.has_errors());
    REQUIRE(any_contains(c.validate(), "duplicate fighter"));
}

// ---------------------------------------------------------------- inventory
TEST_CASE("Inventory preset round-trips, shops price and gate", "[gameplay]") {
    auto inv = InventoryConfig::make_preset("default");
    REQUIRE_FALSE(inv.has_errors());
    REQUIRE(inv.items.size() == 10);
    const auto j = inv.to_json();
    REQUIRE(j["format"].as_string() == "neon.inventory.v1");
    InventoryConfig back;
    REQUIRE(back.from_json(j));
    REQUIRE(back.items.size() == 10);
    REQUIRE(back.shops.size() == 2);
    REQUIRE(back.recipes.size() == 2);
    // Rarity colors resolve.
    REQUIRE(rarity_color("legendary") == "#ffb84d");
    REQUIRE(rarity_color("common") == "#9aa3ad");
    // Bram's shop is open; blacksmith is gated.
    FlagMap flags;
    const auto bram = back.shop_shelf("brams_shop", flags);
    REQUIRE(bram["open"].as_bool());
    REQUIRE(bram["items"].size() == 4);
    const auto locked = back.shop_shelf("blacksmith", flags);
    REQUIRE_FALSE(locked["open"].as_bool());
    flags["met_blacksmith"] = "true";
    const auto open = back.shop_shelf("blacksmith", flags);
    REQUIRE(open["open"].as_bool());
    REQUIRE(approx(open["items"][0]["price"].as_number(), 540.0)); // 450 * 1.2
    // Unknown shop errors.
    REQUIRE(back.shop_shelf("nope", flags)["error"].as_string().find("unknown") != std::string::npos);
}

TEST_CASE("Inventory crafting checks ingredients and station", "[gameplay]") {
    auto inv = InventoryConfig::make_preset("default");
    CountMap have;
    have["herb"] = 1.0;
    FlagMap flags;
    auto chk = inv.craft_check("craft_antidote", have, flags);
    REQUIRE_FALSE(chk["can_craft"].as_bool());
    REQUIRE_FALSE(chk["station_ok"].as_bool());
    REQUIRE(chk["missing"].size() == 2);
    have["herb"] = 3.0;
    have["health_potion"] = 1.0;
    flags["at_alchemy_table"] = "true";
    chk = inv.craft_check("craft_antidote", have, flags);
    REQUIRE(chk["can_craft"].as_bool());
}

// -------------------------------------------------------------------- music
TEST_CASE("Music preset round-trips and resolves mixes", "[gameplay]") {
    auto m = MusicConfig::make_preset("default");
    REQUIRE_FALSE(m.has_errors());
    REQUIRE(m.layers.size() == 6);
    const auto j = m.to_json();
    REQUIRE(j["format"].as_string() == "neon.music.v1");
    MusicConfig back;
    REQUIRE(back.from_json(j));
    REQUIRE(back.layers.size() == 6);
    REQUIRE(back.mixes.size() == 6);
    // Combat mix: 2 layers, master volume applied (0.85 * 0.85).
    const auto combat = back.resolve("combat", "");
    REQUIRE(combat["found"].as_bool());
    REQUIRE(combat["layers"].size() == 2);
    REQUIRE(approx(combat["layers"][0]["volume"].as_number(), 0.7225, 1e-6));
    // Scene-scoped mix wins over the global one.
    StateMix scoped;
    scoped.state = "combat";
    scoped.layers = {"boss_theme"};
    scoped.crossfade = 0.5;
    scoped.scene = "cellar";
    back.mixes.push_back(scoped);
    const auto scoped_out = back.resolve("combat", "cellar");
    REQUIRE(scoped_out["layers"].size() == 1);
    REQUIRE(scoped_out["scene"].as_string() == "cellar");
    // Unknown state -> empty mix.
    REQUIRE_FALSE(back.resolve("stealth", "")["found"].as_bool());
}

// ------------------------------------------------------------ destructibles
TEST_CASE("Destructibles preset round-trips, breaks and drives", "[gameplay]") {
    auto d = DestructiblesConfig::make_preset("default");
    REQUIRE_FALSE(d.has_errors());
    REQUIRE(d.props.size() == 3);
    REQUIRE(d.vehicles.size() == 2);
    const auto j = d.to_json();
    REQUIRE(j["format"].as_string() == "neon.destructibles.v1");
    DestructiblesConfig back;
    REQUIRE(back.from_json(j));
    REQUIRE(back.props.size() == 3);
    // Partial hit: stage 1, not destroyed, no drops.
    const auto hit = back.simulate_break("wooden_crate", 10.0);
    REQUIRE_FALSE(hit["destroyed"].as_bool());
    REQUIRE(approx(hit["stage"].as_number(), 1.0));
    REQUIRE(hit["drops_item"].as_string().empty());
    // Explosive barrel: destroyed with chain damage info.
    const auto boom = back.simulate_break("powder_barrel", 99.0);
    REQUIRE(boom["destroyed"].as_bool());
    REQUIRE(boom["explosive"].as_bool());
    REQUIRE(approx(boom["explosion_damage"].as_number(), 80.0));
    REQUIRE(boom["sets_flag"].as_string() == "barrel_exploded");
    // Drive preview caps at top speed.
    const auto far = back.drive_preview("pickup", 30.0);
    REQUIRE(approx(far["speed"].as_number(), 22.0));
    const auto near = back.drive_preview("pickup", 0.5);
    REQUIRE(near["speed"].as_number() < 22.0);
    REQUIRE(near["speed"].as_number() > 0.0);
}

// -------------------------------------------------------------- progression
TEST_CASE("Progression preset round-trips and unlocks from flags", "[gameplay]") {
    auto p = ProgressionConfig::make_preset("default");
    REQUIRE_FALSE(p.has_errors());
    REQUIRE(p.achievements.size() == 6);
    const auto j = p.to_json();
    REQUIRE(j["format"].as_string() == "neon.progression.v1");
    ProgressionConfig back;
    REQUIRE(back.from_json(j));
    REQUIRE(back.achievements.size() == 6);
    REQUIRE(back.profiles.size() == 1);
    FlagMap flags;
    flags["quest_rat_cellar"] = "complete";
    flags["gold"] = "750";
    StringSet quests = {"quest_rat_cellar"};
    StringSet already;
    const auto out = back.evaluate(flags, quests, already);
    REQUIRE(approx(out["unlocked_count"].as_number(), 3.0)); // first_steps, rat_slayer, rich
    REQUIRE(out["newly_unlocked"].size() == 3);
    REQUIRE(approx(out["total_xp"].as_number(), 300.0));
    // Already-unlocked ids produce no new popups.
    StringSet seen = {"first_steps"};
    const auto out2 = back.evaluate(flags, quests, seen);
    REQUIRE(out2["newly_unlocked"].size() == 2);
    // Slot browser lists thumbnail cards.
    const auto browser = back.slot_browser("hero");
    REQUIRE(browser["slots"].size() == 3);
    REQUIRE_FALSE(browser["slots"][0]["empty"].as_bool());
    REQUIRE(browser["slots"][1]["empty"].as_bool());
    REQUIRE(browser["slots"][0]["active"].as_bool());
}
