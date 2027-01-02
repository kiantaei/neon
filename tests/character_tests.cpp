#include "catch_amalgamated.hpp"
#include "characters/character_creator.h"
#include <cmath>
#include <string>
#include <vector>
using namespace neon;
using namespace neon::characters;
namespace {
bool approx(double a, double b, double eps = 1e-3) { return std::fabs(a - b) <= eps; }
} // namespace

TEST_CASE("Character presets cover every slider section", "[characters]") {
    const auto presets = CharacterCollection::presets();
    REQUIRE(presets.size() == 5);
    REQUIRE(presets[0].id == "knight");
    REQUIRE(presets[0].outfit_style == "armor");
    REQUIRE(presets[0].scar_style == "cheek");
    REQUIRE(presets[1].id == "mage");
    REQUIRE(presets[1].body_type == "slender");
    REQUIRE(presets[1].tattoo_style == "symbol");
    REQUIRE(presets[1].accessory == "necklace");
    REQUIRE(presets[2].id == "rogue");
    REQUIRE(presets[2].hair_style == "mohawk");
    REQUIRE(presets[2].accessory == "hood");
    REQUIRE(presets[3].id == "captain");
    REQUIRE(presets[3].facial_hair == "beard");
    REQUIRE(presets[4].id == "android");
    REQUIRE(presets[4].hair_style == "bald");
    REQUIRE(presets[4].accessory == "visor");
    // Each preset clamps cleanly and produces a distinct description.
    for (const auto& p : presets) {
        CharacterConfig copy = p;
        copy.clamp_all();
        REQUIRE(copy.height >= 0.7f);
        REQUIRE(copy.height <= 1.4f);
        REQUIRE_FALSE(p.describe().empty());
        REQUIRE_FALSE(p.portrait_prompt().empty());
    }
}

TEST_CASE("Character config round-trips through JSON and clamps sliders", "[characters]") {
    CharacterConfig c = CharacterCollection::preset("mage");
    c.name = "Kael";
    c.dialogue_name = "Kael the Mage";
    c.height = 1.15f;
    c.jaw_width = 0.8f;
    c.freckles = 0.45f;
    const auto j = c.to_json();
    REQUIRE(j["id"].as_string() == "mage");
    REQUIRE(j["name"].as_string() == "Kael");
    const CharacterConfig back = CharacterConfig::from_json(j);
    REQUIRE(back.id == "mage");
    REQUIRE(back.name == "Kael");
    REQUIRE(back.display_name() == "Kael the Mage");
    REQUIRE(approx(back.height, 1.15f));
    REQUIRE(approx(back.jaw_width, 0.8f));
    REQUIRE(approx(back.freckles, 0.45f));
    REQUIRE(back.tattoo_style == "symbol");

    // Out-of-range values clamp on load instead of breaking the mesh.
    const auto wild = json::parse(
        R"({"id":"wild","height":9.0,"build":-3.0,"shoulder_width":0.1,"voice_pitch":99.0,"jaw_width":7.0,"skin_tone":[2.0,-1.0,0.5]})");
    const CharacterConfig clamped = CharacterConfig::from_json(wild);
    REQUIRE(approx(clamped.height, 1.4f));
    REQUIRE(approx(clamped.build, 0.0f));
    REQUIRE(approx(clamped.shoulder_width, 0.5f));
    REQUIRE(approx(clamped.voice_pitch, 2.0f));
    REQUIRE(approx(clamped.jaw_width, 1.0f));
    REQUIRE(approx(clamped.skin_tone.x, 1.0f));
    REQUIRE(approx(clamped.skin_tone.y, 0.0f));

    // Missing fields keep sane defaults (older saves stay valid).
    const CharacterConfig bare = CharacterConfig::from_json(json::parse(R"({"id":"bare"})"));
    REQUIRE(bare.id == "bare");
    REQUIRE(bare.body_type == "average");
    REQUIRE(approx(bare.height, 1.0f));
}

TEST_CASE("Collection switches the active player instantly and resolves speakers", "[characters]") {
    CharacterCollection col;
    col.characters = CharacterCollection::presets();
    col.active_id = "knight";
    REQUIRE_FALSE(col.has_errors());
    REQUIRE(col.active() != nullptr);
    REQUIRE(col.active()->id == "knight");

    // Instant switch — same call path the IDE and gameplay use.
    REQUIRE(col.set_active("mage"));
    REQUIRE(col.active()->id == "mage");
    REQUIRE_FALSE(col.set_active("missing"));

    // Dialogue/cutscene speakers: player aliases resolve to the ACTIVE
    // character (same face/portrait everywhere), NPCs pass through.
    REQUIRE(col.resolve_speaker("player") != nullptr);
    REQUIRE(col.resolve_speaker("player")->id == "mage");
    REQUIRE(col.resolve_speaker("YOU") != nullptr);
    REQUIRE(col.resolve_speaker("Mage") != nullptr);
    REQUIRE(col.resolve_speaker("mage") != nullptr);
    REQUIRE(col.resolve_speaker("Shopkeeper") == nullptr);
    REQUIRE(col.resolve_speaker("Guard") == nullptr);
    REQUIRE(col.resolve_speaker("") == nullptr);

    // Duplicate ids and a dangling active_id are validation errors.
    CharacterCollection bad;
    bad.characters = {CharacterCollection::preset("knight"), CharacterCollection::preset("knight")};
    bad.active_id = "ghost";
    REQUIRE(bad.has_errors());
    REQUIRE(bad.validate().size() >= 2);
}

TEST_CASE("Appearance matches the shared NPC shape and flags feed dialogue/quests", "[characters]") {
    const CharacterConfig c = CharacterCollection::preset("captain");
    const auto app = c.appearance_json();
    REQUIRE(app["body_type"].as_string() == "robust");
    REQUIRE(approx(app["height"].as_number(), 1.08f));
    REQUIRE(app["primary_color"].is_array());
    REQUIRE(app["primary_color"].size() == 3);
    REQUIRE(app["accessory"].as_string() == "cap");
    REQUIRE(app["weapon"].as_string() == "none");

    const auto morph = c.morph_params();
    REQUIRE(morph.contains("build"));
    REQUIRE(morph.contains("jaw_width"));
    REQUIRE(morph.contains("hair_thickness"));
    REQUIRE(morph.contains("scar_opacity"));

    FlagMap flags;
    c.write_flags(flags);
    REQUIRE(flags["player_name"] == "Captain");
    REQUIRE(flags["player_character_captain"] == "true");
    REQUIRE(flags["player_body_type"] == "robust");
    REQUIRE(flags["player_outfit"] == "uniform");
    REQUIRE(flags["player_hair"] == "buzz");
    REQUIRE(flags["player_accessory"] == "cap");
}

TEST_CASE("Collection saves and loads logic/characters.json shape", "[characters]") {
    CharacterCollection col;
    col.characters = CharacterCollection::presets();
    col.active_id = "rogue";
    const auto j = col.to_json();
    REQUIRE(j["format"].as_string() == "neon.characters.v1");
    REQUIRE(j["active_id"].as_string() == "rogue");
    REQUIRE(j["characters"].size() == 5);
    CharacterCollection back;
    REQUIRE(back.from_json(j));
    REQUIRE(back.active() != nullptr);
    REQUIRE(back.active()->id == "rogue");
    REQUIRE(back.character("android") != nullptr);
    REQUIRE(back.character("android")->accessory == "visor");
    // File IO round-trip.
    const std::string path = "neon_characters_test.json";
    REQUIRE(col.save(path));
    CharacterCollection loaded;
    std::string err;
    REQUIRE(loaded.load(path, &err));
    REQUIRE(loaded.active()->id == "rogue");
    std::remove(path.c_str());
}
