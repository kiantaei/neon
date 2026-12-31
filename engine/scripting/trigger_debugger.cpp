#include "scripting/trigger_debugger.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>

namespace neon {
namespace scripting {

namespace {

std::string trim(const std::string& s) {
    usize a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    usize b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool parse_number(const std::string& s, double& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end && *end == '\0' && std::isfinite(out);
}

ScriptValue parse_literal(const std::string& raw) {
    const std::string t = trim(raw);
    if (t == "true") return ScriptValue::from_bool(true);
    if (t == "false") return ScriptValue::from_bool(false);
    double num = 0.0;
    if (parse_number(t, num)) return ScriptValue::from_number(num);
    return ScriptValue::from_string(t);
}

} // namespace

std::string TriggerDebugger::execute_node(TriggerGraph& graph, Blackboard& bb,
                                          const TriggerNode& node,
                                          std::vector<TriggerActionEvent>& out) {
    return graph.execute_node_for_debug(node, bb, out);
}

std::queue<std::string> TriggerDebugger::entry_queue(const TriggerGraph& graph,
                                                     TriggerNodeKind event_kind,
                                                     const std::string& target) {
    std::queue<std::string> q;
    for (const auto& n : graph.nodes()) {
        if (n.kind == event_kind && (n.target.empty() || n.target == "*" || n.target == target)) {
            q.push(n.id);
        }
    }
    return q;
}

bool TriggerDebugger::eval_watch_condition(const Blackboard& bb, const std::string& condition) {
    std::istringstream iss(condition);
    std::string key, op, expect;
    iss >> key >> op >> expect;
    if (key.empty() || op.empty()) return false;
    if (expect.empty()) expect = "true";
    const ScriptValue lhs = bb.get(key);
    const ScriptValue rhs = parse_literal(expect);
    if (lhs.kind == ScriptValue::Kind::Number || rhs.kind == ScriptValue::Kind::Number) {
        const double a = lhs.as_number();
        const double b = rhs.as_number();
        if (op == "==") return std::fabs(a - b) < 1e-6;
        if (op == "!=") return std::fabs(a - b) >= 1e-6;
        if (op == "<") return a < b;
        if (op == "<=") return a <= b;
        if (op == ">") return a > b;
        if (op == ">=") return a >= b;
        return false;
    }
    if (op == "!=") return lhs.as_string() != rhs.as_string();
    if (op == "<") return lhs.as_string() < rhs.as_string();
    if (op == "<=") return lhs.as_string() <= rhs.as_string();
    if (op == ">") return lhs.as_string() > rhs.as_string();
    if (op == ">=") return lhs.as_string() >= rhs.as_string();
    return lhs.as_string() == rhs.as_string();
}

bool TriggerDebugger::start(TriggerGraph& graph, Blackboard& bb, TriggerNodeKind event_kind,
                            const std::string& target, int max_steps, std::string* error) {
    stop();
    queue_ = entry_queue(graph, event_kind, target);
    if (queue_.empty()) {
        if (error) *error = "no trigger node matches the event";
        return false;
    }
    graph_ = &graph;
    blackboard_ = &bb;
    max_steps_ = std::max(1, max_steps);
    running_ = true;
    paused_ = true;
    finished_ = false;
    cycle_guard_hit_ = false;
    steps_ = 0;
    current_node_ = queue_.front();
    if (pause_handler_) {
        DebugStep s = make_step(current_node_, "", {}, breakpoint_peek(current_node_));
        s.paused = true;
        pause_handler_(s);
    }
    return true;
}

DebugStep TriggerDebugger::make_step(const std::string& node_id, const std::string& branch,
                                     const std::vector<TriggerActionEvent>& last_actions,
                                     bool at_bp) const {
    DebugStep s;
    s.paused = !finished_;
    s.finished = finished_;
    s.at_breakpoint = at_bp;
    s.node_id = node_id;
    s.branch = branch;
    s.actions = last_actions;
    s.steps_executed = steps_;
    s.cycle_guard_hit = cycle_guard_hit_;
    if (graph_ && !node_id.empty()) {
        if (const TriggerNode* n = graph_->find_node(node_id)) {
            s.kind = trigger_node_kind_name(n->kind);
        }
    }
    return s;
}

bool TriggerDebugger::breakpoint_peek(const std::string& node_id) const {
    for (const auto& bp : breakpoints_) {
        if (!bp.enabled || bp.node_id != node_id) continue;
        if (!bp.condition.empty() && blackboard_ &&
            !eval_watch_condition(*blackboard_, bp.condition)) {
            continue;
        }
        return true;
    }
    return false;
}

bool TriggerDebugger::breakpoint_hit(const std::string& node_id) {
    for (auto& bp : breakpoints_) {
        if (!bp.enabled || bp.node_id != node_id) continue;
        if (!bp.condition.empty() && blackboard_ &&
            !eval_watch_condition(*blackboard_, bp.condition)) {
            continue;
        }
        ++bp.hit_count;
        return true;
    }
    return false;
}

DebugStep TriggerDebugger::advance(bool stop_at_breakpoints, bool single_step) {
    if (!running_ || finished_) {
        DebugStep s = make_step(current_node_, "", {}, false);
        s.paused = false;
        s.finished = true;
        return s;
    }
    paused_ = false;
    std::vector<TriggerActionEvent> last_actions;
    std::string last_node = current_node_;
    std::string last_branch;
    // When resuming from a pause, the node at the front of the queue is the
    // one we are already stopped on: execute it instead of re-pausing.
    bool skip_first_breakpoint = true;

    while (!queue_.empty()) {
        if (steps_ >= max_steps_) {
            cycle_guard_hit_ = true;
            finished_ = true;
            break;
        }
        const std::string id = queue_.front();
        if (stop_at_breakpoints && !skip_first_breakpoint && breakpoint_peek(id)) {
            breakpoint_hit(id); // count the hit we are pausing on
            current_node_ = id;
            paused_ = true;
            DebugStep s = make_step(id, last_branch, last_actions, true);
            if (pause_handler_) pause_handler_(s);
            return s;
        }
        skip_first_breakpoint = false;
        queue_.pop();
        ++steps_;
        last_node = id;
        const TriggerNode* node = graph_ ? graph_->find_node(id) : nullptr;
        if (!node) continue;
        executed_.push_back(id);
        last_actions.clear();
        last_branch = execute_node(*graph_, *blackboard_, *node, last_actions);
        actions_.insert(actions_.end(), last_actions.begin(), last_actions.end());
        for (const auto& e : graph_->edges()) {
            if (e.from != id) continue;
            if (!last_branch.empty() && !e.branch.empty() && e.branch != last_branch) continue;
            queue_.push(e.to);
        }
        if (single_step) {
            if (queue_.empty()) {
                finished_ = true;
                current_node_ = id;
                DebugStep s = make_step(id, last_branch, last_actions, false);
                s.paused = false;
                s.finished = true;
                if (pause_handler_) pause_handler_(s);
                return s;
            }
            current_node_ = queue_.front();
            paused_ = true;
            DebugStep s = make_step(current_node_, last_branch, last_actions,
                                    breakpoint_peek(current_node_));
            if (pause_handler_) pause_handler_(s);
            return s;
        }
    }
    finished_ = true;
    running_ = false;
    current_node_ = last_node;
    DebugStep s = make_step(last_node, last_branch, last_actions, false);
    s.paused = false;
    s.finished = true;
    if (pause_handler_) pause_handler_(s);
    return s;
}

DebugStep TriggerDebugger::step() { return advance(false, true); }

DebugStep TriggerDebugger::continue_run() { return advance(true, false); }

void TriggerDebugger::stop() {
    running_ = false;
    paused_ = false;
    finished_ = false;
    cycle_guard_hit_ = false;
    steps_ = 0;
    current_node_.clear();
    executed_.clear();
    actions_.clear();
    while (!queue_.empty()) queue_.pop();
}

bool TriggerDebugger::set_breakpoint(const std::string& node_id, bool enabled,
                                     const std::string& condition) {
    if (!graph_ || !graph_->find_node(node_id)) return false;
    for (auto& bp : breakpoints_) {
        if (bp.node_id == node_id) {
            bp.enabled = enabled;
            bp.condition = condition;
            return true;
        }
    }
    breakpoints_.push_back(DebugBreakpoint{node_id, enabled, 0, condition});
    return true;
}

bool TriggerDebugger::remove_breakpoint(const std::string& node_id) {
    const usize before = breakpoints_.size();
    breakpoints_.erase(std::remove_if(breakpoints_.begin(), breakpoints_.end(),
                                      [&](const DebugBreakpoint& bp) { return bp.node_id == node_id; }),
                       breakpoints_.end());
    return breakpoints_.size() != before;
}

bool TriggerDebugger::has_breakpoint(const std::string& node_id) const {
    for (const auto& bp : breakpoints_) {
        if (bp.node_id == node_id && bp.enabled) return true;
    }
    return false;
}

void TriggerDebugger::add_watch(const std::string& key) {
    if (std::find(watches_.begin(), watches_.end(), key) == watches_.end()) {
        watches_.push_back(key);
    }
}

void TriggerDebugger::remove_watch(const std::string& key) {
    watches_.erase(std::remove(watches_.begin(), watches_.end(), key), watches_.end());
}

bool TriggerDebugger::set_variable(const std::string& key, const std::string& value) {
    if (!blackboard_ || key.empty()) return false;
    blackboard_->set(key, parse_literal(value));
    return true;
}

std::vector<std::pair<std::string, std::string>> TriggerDebugger::snapshot() const {
    std::vector<std::pair<std::string, std::string>> out;
    if (!blackboard_) return out;
    for (const auto& kv : blackboard_->all()) {
        out.push_back({kv.first, kv.second.as_string()});
    }
    std::sort(out.begin(), out.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    return out;
}

std::vector<std::pair<std::string, std::string>> TriggerDebugger::watch_snapshot() const {
    std::vector<std::pair<std::string, std::string>> out;
    if (!blackboard_) return out;
    for (const auto& key : watches_) {
        out.push_back({key, blackboard_->get_string(key, "(unset)")});
    }
    return out;
}

} // namespace scripting
} // namespace neon
