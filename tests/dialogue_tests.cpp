#include "catch_amalgamated.hpp"
#include "core/platform/fs.h"
#include "core/platform/process.h"
#include "scripting/dialogue.h"
#include "scripting/trigger_graph.h"

#include <string>
#include <unordered_map>

using namespace neon;
using namespace neon::scripting;

namespace {

bool any_contains(const std::vector<std::string>& items, const std::string& needle) {
    for (const auto& s : items) {
        if (s.find(needle) != std::string::npos) return true;
    }
    return false;
}

} // namespace

TEST_CASE("Dialogue merchant preset validates, compiles and round-trips", "[dialogue]") {
    auto g = DialogueGraph::make_preset("merchant");
    REQUIRE(g.npc_name == "Merchant Bram");
    REQUIRE(g.start_node == "greeting");
    REQUIRE_FALSE(g.has_errors());
    REQUIRE(g.find_quest("rat_cellar") != nullptr);

    // JSON round-trip preserves the graph.
    const auto j = g.to_json();
    REQUIRE(j["format"].as_string() == "neon.dialogue.v1");
    DialogueGraph parsed;
    std::string err;
    REQUIRE(parsed.from_json(j, &err));
    REQUIRE(parsed.nodes.size() == g.nodes.size());
    REQUIRE(parsed.quests.size() == 1);
    REQUIRE(parsed.nodes[0].choices.size() == 3);
    REQUIRE(parsed.nodes[0].choices[0].condition_flag == "gold");
    REQUIRE(parsed.nodes[0].choices[0].add_score == -50);
    REQUIRE_FALSE(parsed.has_errors());

    // Compiles to a valid neon.triggers.v1 graph using only existing node kinds.
    auto triggers = g.compile_to_triggers();
    std::vector<std::string> terrs;
    REQUIRE(triggers.validate(&terrs));
    REQUIRE(triggers.find_node("dlg_merchant_talk") != nullptr);
    REQUIRE(triggers.find_node("dlg_merchant_talk")->kind == TriggerNodeKind::OnInteract);
    REQUIRE(triggers.find_node("dlg_merchant_talk")->target == "Merchant Bram");
    const TriggerNode* say = triggers.find_node("dlg_merchant_greeting_say");
    REQUIRE(say != nullptr);
    REQUIRE(say->kind == TriggerNodeKind::SetDialogue);
    REQUIRE(say->value.find("Bram's Goods") != std::string::npos);
    // Buy choice: gold >= 50 condition with true/false branches + effects.
    const TriggerNode* check = triggers.find_node("dlg_merchant_greeting_c1_check");
    REQUIRE(check != nullptr);
    REQUIRE(check->kind == TriggerNodeKind::Condition);
    REQUIRE(check->target == "gold");
    REQUIRE(check->op == ">=");
    REQUIRE(check->value == "50");
    REQUIRE(triggers.find_node("dlg_merchant_greeting_c1_hidden") != nullptr);
    const TriggerNode* setflag = triggers.find_node("dlg_merchant_greeting_c1_setflag");
    REQUIRE(setflag != nullptr);
    REQUIRE(setflag->kind == TriggerNodeKind::SetFlag);
    REQUIRE(setflag->target == "has_potion");
    const TriggerNode* score = triggers.find_node("dlg_merchant_greeting_c1_score");
    REQUIRE(score != nullptr);
    REQUIRE(score->kind == TriggerNodeKind::AddScore);
    REQUIRE(score->target == "gold");
    REQUIRE(score->value == "-50");
    // Quest accept emits advance_quest with the step title as value.
    const TriggerNode* quest = triggers.find_node("dlg_merchant_work_c1_quest");
    REQUIRE(quest != nullptr);
    REQUIRE(quest->kind == TriggerNodeKind::AdvanceQuest);
    REQUIRE(quest->target == "rat_cellar");
    REQUIRE(quest->value == "Clear the cellar");

    // Compiled graph survives its own JSON round-trip (runtime format intact).
    TriggerGraph parsed_triggers;
    REQUIRE(parsed_triggers.from_json(triggers.to_json(), &err));
    REQUIRE(parsed_triggers.node_count() == triggers.node_count());
}

TEST_CASE("Dialogue simulation applies buy, quest and reward effects", "[dialogue]") {
    auto g = DialogueGraph::make_preset("merchant");
    std::unordered_map<std::string, std::string> flags{{"gold", "120"}};

    // Broke player cannot take the gated buy choice.
    flags["gold"] = "30";
    ChooseOutcome out;
    std::string err;
    REQUIRE_FALSE(g.apply_choice("greeting", 0, flags, out, &err));
    REQUIRE(err.find("hidden") != std::string::npos);

    // Rich player buys the potion: gold 120 -> 70, has_potion set.
    flags["gold"] = "120";
    REQUIRE(g.apply_choice("greeting", 0, flags, out, &err));
    REQUIRE(out.next_node == "bought");
    REQUIRE(flags.at("gold") == "70");
    REQUIRE(flags.at("has_potion") == "true");

    // Accept the rat-cellar quest.
    REQUIRE(g.apply_choice("work", 0, flags, out, &err));
    REQUIRE(out.next_node == "accepted");
    REQUIRE(flags.at("quest_rat_cellar") == "active");

    // Reward needs the rat tail; without it the choice is rejected.
    REQUIRE_FALSE(g.apply_choice("accepted", 0, flags, out, &err));
    flags["has_rat_tail"] = "true";
    REQUIRE(g.apply_choice("accepted", 0, flags, out, &err));
    REQUIRE(out.next_node == "reward");
    REQUIRE(flags.at("gold") == "190");
    REQUIRE(flags.at("quest_rat_cellar") == "done");
    REQUIRE(flags.at("quest_rat_cellar_done") == "true");

    // Ending a conversation yields an empty next node + END log line.
    REQUIRE(g.apply_choice("reward", 0, flags, out, &err));
    REQUIRE(out.next_node.empty());
    REQUIRE(any_contains(out.log, "END conversation"));
}

TEST_CASE("Dialogue guard and quest_giver presets compile and validate", "[dialogue]") {
    auto guard = DialogueGraph::make_preset("guard");
    REQUIRE_FALSE(guard.has_errors());
    auto gt = guard.compile_to_triggers();
    REQUIRE(gt.find_node("dlg_guard_talk") != nullptr);
    REQUIRE(gt.find_node("dlg_guard_lost_c1_check") != nullptr);
    std::unordered_map<std::string, std::string> flags{{"gold", "150"}};
    ChooseOutcome out;
    std::string err;
    REQUIRE(guard.apply_choice("lost", 0, flags, out, &err));
    REQUIRE(flags.at("gold") == "50");
    REQUIRE(flags.at("guard_bribed") == "true");

    auto elder = DialogueGraph::make_preset("quest_giver");
    REQUIRE_FALSE(elder.has_errors());
    REQUIRE(elder.find_quest("main_quest") != nullptr);
    auto et = elder.compile_to_triggers();
    REQUIRE(et.find_node("dlg_quest_giver_greeting_c2_quest") != nullptr);
    REQUIRE(et.find_node("dlg_quest_giver_greeting_c2_quest")->value == "Investigate the tower");

    // Unknown preset names fall back to the quest giver.
    auto fallback = DialogueGraph::make_preset("whatever");
    REQUIRE(fallback.npc_name == "Elder Mira");
}

TEST_CASE("Dialogue validation catches missing targets and unreachable nodes", "[dialogue]") {
    DialogueGraph g;
    g.id = "broken";
    g.npc_name = "Broken NPC";
    g.start_node = "start";
    DialogueNode start;
    start.id = "start";
    start.text = "Hello?";
    DialogueChoice bad;
    bad.text = "Go nowhere";
    bad.target = "missing_node";
    start.choices.push_back(bad);
    DialogueNode orphan;
    orphan.id = "orphan";
    orphan.text = "Nobody can reach me.";
    g.nodes = {start, orphan};

    auto issues = g.validate();
    REQUIRE(g.has_errors());
    REQUIRE(any_contains(issues, "missing_node"));
    REQUIRE(any_contains(issues, "unreachable"));

    // Numeric-aware condition comparisons.
    REQUIRE(eval_compare("120", ">=", "50"));
    REQUIRE_FALSE(eval_compare("30", ">=", "50"));
    REQUIRE(eval_compare("active", "==", "active"));
    REQUIRE_FALSE(eval_compare("done", "==", "active"));
    REQUIRE(eval_compare("true", "==", "true"));
}

TEST_CASE("Dialogue graph saves and loads from disk", "[dialogue]") {
    const std::string dir = fs::join(fs::temp_dir(), "neon_dialogue_test_" + std::to_string(process::pid()));
    fs::make_dirs(dir);
    const std::string path = fs::join(dir, "main.dialogue.json");
    auto g = DialogueGraph::make_preset("merchant");
    std::string err;
    REQUIRE(g.save(path, &err));
    DialogueGraph loaded;
    REQUIRE(loaded.load(path, &err));
    REQUIRE(loaded.id == "merchant");
    REQUIRE(loaded.nodes.size() == g.nodes.size());
    REQUIRE_FALSE(loaded.has_errors());
}

TEST_CASE("Dialogue sounds and text styling compile and round-trip", "[dialogue]") {
    auto g = DialogueGraph::make_preset("merchant");
    g.nodes[0].sound = "assets/sounds/hello.wav";
    g.nodes[0].typewriter_speed = 45.0f;
    g.nodes[0].text_color = "#ffd166";
    g.nodes[0].font_size = 22.0f;
    g.nodes[0].choices[0].sound = "assets/sounds/coin.wav";
    // JSON round-trip preserves sound + styling.
    const auto j = g.to_json();
    DialogueGraph parsed;
    std::string err;
    REQUIRE(parsed.from_json(j, &err));
    REQUIRE(parsed.nodes[0].sound == "assets/sounds/hello.wav");
    REQUIRE(parsed.nodes[0].typewriter_speed == 45.0f);
    REQUIRE(parsed.nodes[0].text_color == "#ffd166");
    REQUIRE(parsed.nodes[0].font_size == 22.0f);
    REQUIRE(parsed.nodes[0].choices[0].sound == "assets/sounds/coin.wav");
    // Compile: play_sound nodes + style encoded in the say node's op.
    auto triggers = g.compile_to_triggers();
    std::vector<std::string> terrs;
    REQUIRE(triggers.validate(&terrs));
    const TriggerNode* snd = triggers.find_node("dlg_merchant_greeting_sound");
    REQUIRE(snd != nullptr);
    REQUIRE(snd->kind == TriggerNodeKind::PlaySound);
    REQUIRE(snd->target == "assets/sounds/hello.wav");
    const TriggerNode* csnd = triggers.find_node("dlg_merchant_greeting_c1_sound");
    REQUIRE(csnd != nullptr);
    REQUIRE(csnd->kind == TriggerNodeKind::PlaySound);
    REQUIRE(csnd->target == "assets/sounds/coin.wav");
    const TriggerNode* say = triggers.find_node("dlg_merchant_greeting_say");
    REQUIRE(say != nullptr);
    REQUIRE(say->op == "tw=45;color=#ffd166;size=22");
    // Simulation logs the choice sound.
    std::unordered_map<std::string, std::string> flags{{"gold", "120"}};
    ChooseOutcome out;
    REQUIRE(g.apply_choice("greeting", 0, flags, out, &err));
    REQUIRE(any_contains(out.log, "assets/sounds/coin.wav"));
    // Unstyled preset nodes keep the default (empty) say op.
    auto plain = DialogueGraph::make_preset("guard").compile_to_triggers();
    const TriggerNode* plain_say = plain.find_node("dlg_guard_greeting_say");
    REQUIRE(plain_say != nullptr);
    REQUIRE(plain_say->op == "");
}
