#include "catch_amalgamated.hpp"
#include "scripting/dialogue.h"
#include "scripting/trigger_debugger.h"
#include "scripting/trigger_graph.h"

#include <string>
using namespace neon;
using namespace neon::scripting;

TEST_CASE("Visual debugger steps the locked door node by node", "[debugger]") {
    auto graph = TriggerGraph::make_preset("locked_door");
    Blackboard bb;
    bb.set_bool("has_key", true);
    TriggerDebugger dbg;
    std::string err;
    REQUIRE(dbg.start(graph, bb, TriggerNodeKind::OnInteract, "door_01", 64, &err));
    REQUIRE(dbg.paused());
    REQUIRE(dbg.current_node() == "n_interact");

    auto s1 = dbg.step();
    REQUIRE(s1.paused);
    REQUIRE(s1.node_id == "n_check_key");
    REQUIRE(s1.steps_executed == 1);

    auto s2 = dbg.step();
    REQUIRE(s2.branch == "true");
    REQUIRE(s2.node_id == "n_open");

    auto done = dbg.continue_run();
    REQUIRE(done.finished);
    REQUIRE_FALSE(done.paused);
    REQUIRE(bb.get_bool("door_01.open"));
    REQUIRE(dbg.executed_nodes().size() == 4);
    REQUIRE(dbg.executed_nodes()[0] == "n_interact");
    REQUIRE(dbg.executed_nodes()[1] == "n_check_key");
    REQUIRE(dbg.executed_nodes()[2] == "n_open");
    REQUIRE(dbg.executed_nodes()[3] == "n_chime");
}

TEST_CASE("Visual debugger pauses at breakpoints and edits variables live", "[debugger]") {
    auto graph = TriggerGraph::make_preset("locked_door");
    Blackboard bb;
    bb.set_bool("has_key", false);
    TriggerDebugger dbg;
    std::string err;
    REQUIRE(dbg.start(graph, bb, TriggerNodeKind::OnInteract, "door_01", 64, &err));
    REQUIRE(dbg.set_breakpoint("n_check_key"));

    auto hit = dbg.continue_run();
    REQUIRE(hit.paused);
    REQUIRE(hit.at_breakpoint);
    REQUIRE(hit.node_id == "n_check_key");

    // Flip the key while paused: the condition must take the true branch.
    REQUIRE(dbg.set_variable("has_key", "true"));
    REQUIRE(bb.get_bool("has_key"));
    auto done = dbg.continue_run();
    REQUIRE(done.finished);
    REQUIRE(bb.get_bool("door_01.open"));
    REQUIRE(dbg.breakpoints().front().hit_count >= 1);
}

TEST_CASE("Visual debugger conditional breakpoints and watches", "[debugger]") {
    auto graph = TriggerGraph::make_preset("coin_pickup");
    Blackboard bb;
    bb.set_number("score", 5);
    TriggerDebugger dbg;
    dbg.add_watch("score");
    std::string err;
    REQUIRE(dbg.start(graph, bb, TriggerNodeKind::OnPickup, "coin", 64, &err));
    REQUIRE(dbg.set_breakpoint("n_score", true, "score >= 10"));
    auto done = dbg.continue_run();
    REQUIRE(done.finished); // score was 5, so the breakpoint never fired
    REQUIRE(bb.get_number("score") == 15.0);
    auto watches = dbg.watch_snapshot();
    REQUIRE(watches.size() == 1);
    REQUIRE(watches[0].first == "score");
    REQUIRE(watches[0].second == "15");
}

TEST_CASE("Visual debugger cycle guard still caps steps", "[debugger]") {
    TriggerGraph graph;
    graph.add_node({"a", TriggerNodeKind::OnInteract, "x", "", "", 0, 0});
    graph.add_node({"b", TriggerNodeKind::Log, "x", "", "loop", 100, 0});
    graph.add_edge("a", "b");
    graph.add_edge("b", "a");
    Blackboard bb;
    TriggerDebugger dbg;
    std::string err;
    REQUIRE(dbg.start(graph, bb, TriggerNodeKind::OnInteract, "x", 8, &err));
    auto done = dbg.continue_run();
    REQUIRE(done.finished);
    REQUIRE(done.cycle_guard_hit);
    REQUIRE(dbg.steps_executed() == 8);
}

TEST_CASE("Visual debugger steps compiled dialogue logic", "[debugger]") {
    auto dialogue = DialogueGraph::make_preset("merchant");
    auto graph = dialogue.compile_to_triggers();
    Blackboard bb;
    bb.set_number("gold", 120);
    TriggerDebugger dbg;
    std::string err;
    REQUIRE(dbg.start(graph, bb, TriggerNodeKind::OnInteract, "Merchant Bram", 128, &err));
    REQUIRE(dbg.set_breakpoint("dlg_merchant_greeting_c1_check"));
    auto hit = dbg.continue_run();
    REQUIRE(hit.paused);
    REQUIRE(hit.at_breakpoint);
    REQUIRE(bb.get_number("gold") == 120.0);
    auto done = dbg.continue_run();
    REQUIRE(done.finished);
    REQUIRE(bb.get_number("gold") == 70.0);
    REQUIRE(bb.get_bool("has_potion"));
}

TEST_CASE("TriggerGraph fire keeps its behaviour after the shared-core refactor", "[debugger]") {
    auto graph = TriggerGraph::make_preset("locked_door");
    Blackboard bb;
    bb.set_bool("has_key", true);
    graph.set_blackboard(&bb);
    auto actions = graph.fire(TriggerNodeKind::OnInteract, "door_01");
    REQUIRE(actions.size() == 2);
    REQUIRE(actions[0].action == "open_door");
    REQUIRE(actions[1].action == "play_sound");
    REQUIRE(bb.get_bool("door_01.open"));
}
