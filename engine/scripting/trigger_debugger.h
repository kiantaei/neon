// =============================================================================
// NEON Engine - Visual Debugger with breakpoints for the TriggerGraph
// =============================================================================
// A steppable debug session over a TriggerGraph: start a paused execution,
// step node-by-node (or continue to the next breakpoint), and inspect / edit
// blackboard variables while paused — no debug-print logs required. The same
// execution core powers TriggerGraph::fire(), so behaviour is identical; the
// session only adds pause points, breakpoints, watch variables and a live
// blackboard snapshot. Dialogue graphs compiled with compile_to_triggers()
// and quest logic step through the exact same path.
// =============================================================================
#pragma once

#include "core/types.h"
#include "scripting/trigger_graph.h"

#include <functional>
#include <map>
#include <queue>
#include <set>
#include <string>
#include <vector>

namespace neon {
namespace scripting {

struct DebugBreakpoint {
    std::string node_id;
    bool enabled = true;
    int hit_count = 0;
    std::string condition; // optional watch-style condition, e.g. "gold >= 50"
};

struct DebugStep {
    bool paused = false;       // execution is stopped before `node_id`
    bool finished = false;     // the whole run completed
    bool at_breakpoint = false;
    std::string node_id;       // node about to execute (when paused) or just executed
    std::string kind;          // trigger_node_kind_name of node_id
    std::string branch;        // "true"/"false" when a condition just ran, else ""
    std::vector<TriggerActionEvent> actions; // actions emitted by the last step
    int steps_executed = 0;    // total nodes executed in this session
    bool cycle_guard_hit = false;
};

using DebugPauseHandler = std::function<void(const DebugStep&)>;

class TriggerDebugger {
public:
    // Begin a paused run of `event_kind`/`target` against `graph` using `bb`
    // as the live blackboard. Returns false when the graph has no node for
    // the event (and fills `error`). Execution stops before the first node.
    bool start(TriggerGraph& graph, Blackboard& bb, TriggerNodeKind event_kind,
               const std::string& target, int max_steps = 64, std::string* error = nullptr);

    // Execute exactly one queued node, then pause before the next.
    DebugStep step();
    // Run until the next breakpoint (or the end of the queue).
    DebugStep continue_run();
    // Pause before the next node (only meaningful between calls).
    void pause() { paused_ = true; }
    void stop();

    bool set_breakpoint(const std::string& node_id, bool enabled = true,
                        const std::string& condition = "");
    bool remove_breakpoint(const std::string& node_id);
    bool has_breakpoint(const std::string& node_id) const;
    const std::vector<DebugBreakpoint>& breakpoints() const { return breakpoints_; }

    // Watch variables shown live in the IDE (snapshot subset).
    void add_watch(const std::string& key);
    void remove_watch(const std::string& key);
    std::vector<std::string> watches() const { return watches_; }

    // Edit a variable while paused (parsed like a SetFlag literal).
    bool set_variable(const std::string& key, const std::string& value);
    // Sorted "key -> display string" view of the live blackboard.
    std::vector<std::pair<std::string, std::string>> snapshot() const;
    std::vector<std::pair<std::string, std::string>> watch_snapshot() const;

    void on_pause(DebugPauseHandler handler) { pause_handler_ = std::move(handler); }

    bool running() const { return running_; }
    bool paused() const { return paused_; }
    bool finished() const { return finished_; }
    const std::string& current_node() const { return current_node_; }
    const std::vector<std::string>& executed_nodes() const { return executed_; }
    const std::vector<TriggerActionEvent>& actions() const { return actions_; }
    int steps_executed() const { return steps_; }
    Blackboard& blackboard() { return *blackboard_; }

    // Shared execution core used by TriggerGraph::fire() and this debugger:
    // runs one node against `graph`/`bb`, appends emitted actions to `out`
    // (graph action handlers still fire), and reports the taken branch.
    static std::string execute_node(TriggerGraph& graph, Blackboard& bb, const TriggerNode& node,
                                    std::vector<TriggerActionEvent>& out);
    // Seed the entry-node queue exactly like fire() does.
    static std::queue<std::string> entry_queue(const TriggerGraph& graph,
                                               TriggerNodeKind event_kind,
                                               const std::string& target);
    // True when `condition` ("key op value", op in == != < <= > >=) holds for `bb`.
    static bool eval_watch_condition(const Blackboard& bb, const std::string& condition);

private:
    DebugStep advance(bool stop_at_breakpoints, bool single_step);
    bool breakpoint_peek(const std::string& node_id) const;
    bool breakpoint_hit(const std::string& node_id);
    DebugStep make_step(const std::string& node_id, const std::string& branch,
                        const std::vector<TriggerActionEvent>& last_actions,
                        bool at_bp) const;

    TriggerGraph* graph_ = nullptr;
    Blackboard* blackboard_ = nullptr;
    std::queue<std::string> queue_;
    std::vector<DebugBreakpoint> breakpoints_;
    std::vector<std::string> watches_;
    std::vector<std::string> executed_;
    std::vector<TriggerActionEvent> actions_;
    std::string current_node_;
    int steps_ = 0;
    int max_steps_ = 64;
    bool running_ = false;
    bool paused_ = false;
    bool finished_ = false;
    bool cycle_guard_hit_ = false;
    DebugPauseHandler pause_handler_;
};

} // namespace scripting
} // namespace neon
