#include "scripting/trigger_graph.h"

#include "core/platform/fs.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <queue>
#include <sstream>
#include <unordered_set>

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

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool parse_number(const std::string& s, double& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end && *end == '\0' && std::isfinite(out);
}

ScriptValue parse_literal(const std::string& raw) {
    const std::string t = trim(raw);
    const std::string lo = to_lower(t);
    if (lo == "true") return ScriptValue::from_bool(true);
    if (lo == "false") return ScriptValue::from_bool(false);
    double num = 0.0;
    if (parse_number(t, num)) return ScriptValue::from_number(num);
    return ScriptValue::from_string(t);
}

} // namespace

std::string ScriptValue::as_string() const {
    if (kind == Kind::String) return s;
    if (kind == Kind::Bool) return b ? "true" : "false";
    std::ostringstream oss;
    oss << n;
    return oss.str();
}

ScriptValue Blackboard::get(const std::string& key) const {
    const auto it = values_.find(key);
    return it == values_.end() ? ScriptValue::from_bool(false) : it->second;
}

bool Blackboard::get_bool(const std::string& key, bool def) const {
    const auto it = values_.find(key);
    return it == values_.end() ? def : it->second.as_bool();
}

double Blackboard::get_number(const std::string& key, double def) const {
    const auto it = values_.find(key);
    return it == values_.end() ? def : it->second.as_number();
}

std::string Blackboard::get_string(const std::string& key, const std::string& def) const {
    const auto it = values_.find(key);
    return it == values_.end() ? def : it->second.as_string();
}

const char* trigger_node_kind_name(TriggerNodeKind k) {
    switch (k) {
        case TriggerNodeKind::OnEnter: return "on_enter";
        case TriggerNodeKind::OnExit: return "on_exit";
        case TriggerNodeKind::OnInteract: return "on_interact";
        case TriggerNodeKind::OnPickup: return "on_pickup";
        case TriggerNodeKind::OnTimer: return "on_timer";
        case TriggerNodeKind::OnQuestEvent: return "on_quest_event";
        case TriggerNodeKind::Condition: return "condition";
        case TriggerNodeKind::SetFlag: return "set_flag";
        case TriggerNodeKind::AddScore: return "add_score";
        case TriggerNodeKind::OpenDoor: return "open_door";
        case TriggerNodeKind::SpawnPrefab: return "spawn_prefab";
        case TriggerNodeKind::PlaySound: return "play_sound";
        case TriggerNodeKind::AdvanceQuest: return "advance_quest";
        case TriggerNodeKind::SetDialogue: return "set_dialogue";
        case TriggerNodeKind::Log: return "log";
    }
    return "log";
}

TriggerNodeKind parse_trigger_node_kind(const std::string& name, bool* ok) {
    const std::string n = to_lower(name);
    if (ok) *ok = true;
    if (n == "on_enter" || n == "enter") return TriggerNodeKind::OnEnter;
    if (n == "on_exit" || n == "exit") return TriggerNodeKind::OnExit;
    if (n == "on_interact" || n == "interact") return TriggerNodeKind::OnInteract;
    if (n == "on_pickup" || n == "pickup") return TriggerNodeKind::OnPickup;
    if (n == "on_timer" || n == "timer") return TriggerNodeKind::OnTimer;
    if (n == "on_quest_event" || n == "quest") return TriggerNodeKind::OnQuestEvent;
    if (n == "condition" || n == "if") return TriggerNodeKind::Condition;
    if (n == "set_flag" || n == "set") return TriggerNodeKind::SetFlag;
    if (n == "add_score" || n == "score") return TriggerNodeKind::AddScore;
    if (n == "open_door") return TriggerNodeKind::OpenDoor;
    if (n == "spawn_prefab" || n == "spawn") return TriggerNodeKind::SpawnPrefab;
    if (n == "play_sound" || n == "sound") return TriggerNodeKind::PlaySound;
    if (n == "advance_quest") return TriggerNodeKind::AdvanceQuest;
    if (n == "set_dialogue" || n == "dialogue") return TriggerNodeKind::SetDialogue;
    if (n == "log") return TriggerNodeKind::Log;
    if (ok) *ok = false;
    return TriggerNodeKind::Log;
}

void TriggerGraph::clear() {
    nodes_.clear();
    edges_.clear();
    timer_accum_.clear();
}

void TriggerGraph::add_node(TriggerNode node) {
    nodes_.push_back(std::move(node));
}

bool TriggerGraph::add_edge(const std::string& from, const std::string& to, const std::string& branch) {
    if (!find_node(from) || !find_node(to)) return false;
    edges_.push_back(TriggerEdge{from, to, branch});
    return true;
}

const TriggerNode* TriggerGraph::find_node(const std::string& id) const {
    for (const auto& n : nodes_) {
        if (n.id == id) return &n;
    }
    return nullptr;
}

bool TriggerGraph::eval_condition(const TriggerNode& node) const {
    return eval_condition_on(blackboard(), node);
}

bool TriggerGraph::eval_condition_on(const Blackboard& bb, const TriggerNode& node) const {
    const ScriptValue lhs = bb.get(node.target);
    const ScriptValue rhs = parse_literal(node.value.empty() ? "true" : node.value);
    if (lhs.kind == ScriptValue::Kind::Number || rhs.kind == ScriptValue::Kind::Number) {
        const double a = lhs.as_number();
        const double b = rhs.as_number();
        if (node.op == "==") return std::fabs(a - b) < 1e-6;
        if (node.op == "!=") return std::fabs(a - b) >= 1e-6;
        if (node.op == "<") return a < b;
        if (node.op == "<=") return a <= b;
        if (node.op == ">") return a > b;
        if (node.op == ">=") return a >= b;
    }
    if (node.op == "!=") return lhs.as_string() != rhs.as_string();
    return lhs.as_string() == rhs.as_string();
}

void TriggerGraph::emit(const TriggerActionEvent& ev, std::vector<TriggerActionEvent>& out) {
    out.push_back(ev);
    for (const auto& h : handlers_) h(ev);
}

std::string TriggerGraph::execute_node_for_debug(const TriggerNode& node, Blackboard& bb,
                                                 std::vector<TriggerActionEvent>& out) {
    std::string required_branch;
    switch (node.kind) {
        case TriggerNodeKind::OnEnter:
        case TriggerNodeKind::OnExit:
        case TriggerNodeKind::OnInteract:
        case TriggerNodeKind::OnPickup:
        case TriggerNodeKind::OnTimer:
        case TriggerNodeKind::OnQuestEvent:
            break;
        case TriggerNodeKind::Condition:
            required_branch = eval_condition_on(bb, node) ? "true" : "false";
            break;
        case TriggerNodeKind::SetFlag:
            bb.set(node.target, parse_literal(node.value.empty() ? "true" : node.value));
            emit({"set_flag", node.target, node.value.empty() ? "true" : node.value}, out);
            break;
        case TriggerNodeKind::AddScore: {
            double delta = 1.0;
            parse_number(node.value.empty() ? "1" : node.value, delta);
            const std::string key = node.target.empty() ? "score" : node.target;
            const double next = bb.get_number(key, 0.0) + delta;
            bb.set_number(key, next);
            emit({"add_score", key, std::to_string(next)}, out);
            break;
        }
        case TriggerNodeKind::OpenDoor:
            bb.set_bool(node.target + ".open", true);
            emit({"open_door", node.target, node.value}, out);
            break;
        case TriggerNodeKind::SpawnPrefab:
            emit({"spawn_prefab", node.target, node.value}, out);
            break;
        case TriggerNodeKind::PlaySound:
            emit({"play_sound", node.target, node.value}, out);
            break;
        case TriggerNodeKind::AdvanceQuest: {
            const std::string key = node.target.empty() ? "quest_stage" : node.target;
            const double next = bb.get_number(key, 0.0) + 1.0;
            bb.set_number(key, next);
            emit({"advance_quest", key, node.value.empty() ? std::to_string(next) : node.value}, out);
            break;
        }
        case TriggerNodeKind::SetDialogue:
            emit({"set_dialogue", node.target, node.value}, out);
            break;
        case TriggerNodeKind::Log:
            emit({"log", node.target, node.value}, out);
            break;
    }
    return required_branch;
}

std::vector<TriggerActionEvent> TriggerGraph::fire(TriggerNodeKind event_kind,
                                                   const std::string& target,
                                                   int max_steps) {
    std::vector<TriggerActionEvent> executed;
    std::queue<std::string> q;
    for (const auto& n : nodes_) {
        if (n.kind == event_kind && (n.target.empty() || n.target == "*" || n.target == target)) {
            q.push(n.id);
        }
    }

    int steps = 0;
    while (!q.empty() && steps < max_steps) {
        const std::string id = q.front();
        q.pop();
        ++steps;
        const TriggerNode* node = find_node(id);
        if (!node) continue;

        const std::string required_branch = execute_node_for_debug(*node, blackboard(), executed);

        for (const auto& e : edges_) {
            if (e.from != id) continue;
            if (!required_branch.empty() && !e.branch.empty() && e.branch != required_branch) continue;
            q.push(e.to);
        }
    }
    return executed;
}

std::vector<TriggerActionEvent> TriggerGraph::tick(f32 dt, int max_steps) {
    std::vector<TriggerActionEvent> all;
    if (!std::isfinite(dt) || dt <= 0.0f) return all;
    for (const auto& n : nodes_) {
        if (n.kind != TriggerNodeKind::OnTimer) continue;
        double interval = 1.0;
        parse_number(n.value, interval);
        interval = std::max(0.05, interval);
        f32& acc = timer_accum_[n.id];
        acc += dt;
        if (acc >= static_cast<f32>(interval)) {
            acc = std::fmod(acc, static_cast<f32>(interval));
            auto evs = fire(TriggerNodeKind::OnTimer, n.target, max_steps);
            all.insert(all.end(), evs.begin(), evs.end());
        }
    }
    return all;
}

bool TriggerGraph::validate(std::vector<std::string>* errors) const {
    bool ok = true;
    std::unordered_set<std::string> ids;
    for (const auto& n : nodes_) {
        if (n.id.empty()) {
            if (errors) errors->push_back("trigger node has empty id");
            ok = false;
        } else if (!ids.insert(n.id).second) {
            if (errors) errors->push_back("duplicate trigger node id: " + n.id);
            ok = false;
        }
    }
    for (const auto& e : edges_) {
        if (ids.find(e.from) == ids.end()) {
            if (errors) errors->push_back("edge references unknown source node: " + e.from);
            ok = false;
        }
        if (ids.find(e.to) == ids.end()) {
            if (errors) errors->push_back("edge references unknown target node: " + e.to);
            ok = false;
        }
    }
    return ok;
}

TriggerGraph TriggerGraph::make_preset(const std::string& preset_name) {
    TriggerGraph g;
    if (preset_name == "locked_door") {
        g.add_node({"n_interact", TriggerNodeKind::OnInteract, "door_01", "", "", 40, 80});
        g.add_node({"n_check_key", TriggerNodeKind::Condition, "has_key", "==", "true", 240, 80});
        g.add_node({"n_open", TriggerNodeKind::OpenDoor, "door_01", "", "", 460, 40});
        g.add_node({"n_chime", TriggerNodeKind::PlaySound, "sfx_unlock", "", "", 660, 40});
        g.add_node({"n_locked", TriggerNodeKind::SetDialogue, "hud", "", "Locked — find the keycard.", 460, 140});
        g.add_edge("n_interact", "n_check_key");
        g.add_edge("n_check_key", "n_open", "true");
        g.add_edge("n_open", "n_chime");
        g.add_edge("n_check_key", "n_locked", "false");
    } else if (preset_name == "coin_pickup") {
        g.add_node({"n_pick", TriggerNodeKind::OnPickup, "coin", "", "", 40, 80});
        g.add_node({"n_score", TriggerNodeKind::AddScore, "score", "", "10", 240, 80});
        g.add_node({"n_sfx", TriggerNodeKind::PlaySound, "sfx_coin", "", "", 440, 80});
        g.add_edge("n_pick", "n_score");
        g.add_edge("n_score", "n_sfx");
    } else if (preset_name == "quest_npc") {
        g.add_node({"n_talk", TriggerNodeKind::OnInteract, "npc_guide", "", "", 40, 80});
        g.add_node({"n_adv", TriggerNodeKind::AdvanceQuest, "main_quest", "", "Investigate the tower", 240, 80});
        g.add_node({"n_say", TriggerNodeKind::SetDialogue, "npc_guide", "", "Head north to the signal tower.", 460, 80});
        g.add_edge("n_talk", "n_adv");
        g.add_edge("n_adv", "n_say");
    }
    return g;
}

json::Value TriggerGraph::to_json() const {
    json::Value root(json::Type::Object);
    root["format"] = json::Value("neon.triggers.v1");

    json::Value nodes_arr(json::Type::Array);
    for (const auto& n : nodes_) {
        json::Value o(json::Type::Object);
        o["id"] = json::Value(n.id);
        o["kind"] = json::Value(trigger_node_kind_name(n.kind));
        o["target"] = json::Value(n.target);
        o["op"] = json::Value(n.op);
        o["value"] = json::Value(n.value);
        o["x"] = json::Value(static_cast<double>(n.x));
        o["y"] = json::Value(static_cast<double>(n.y));
        nodes_arr.push_back(std::move(o));
    }
    root["nodes"] = std::move(nodes_arr);

    json::Value edges_arr(json::Type::Array);
    for (const auto& e : edges_) {
        json::Value o(json::Type::Object);
        o["from"] = json::Value(e.from);
        o["to"] = json::Value(e.to);
        o["branch"] = json::Value(e.branch);
        edges_arr.push_back(std::move(o));
    }
    root["edges"] = std::move(edges_arr);
    return root;
}

bool TriggerGraph::from_json(const json::Value& value, std::string* error) {
    if (!value.is_object()) {
        if (error) *error = "trigger graph must be a JSON object";
        return false;
    }
    clear();
    const auto& nodes = value["nodes"];
    if (nodes.is_array()) {
        for (usize i = 0; i < nodes.size(); ++i) {
            const auto& o = nodes[i];
            if (!o.is_object()) continue;
            bool ok = false;
            TriggerNode n;
            n.id = o["id"].as_string();
            n.kind = parse_trigger_node_kind(o["kind"].as_string("log"), &ok);
            n.target = o["target"].as_string();
            n.op = o["op"].as_string("==");
            n.value = o["value"].as_string();
            n.x = static_cast<f32>(o["x"].as_number(0.0));
            n.y = static_cast<f32>(o["y"].as_number(0.0));
            nodes_.push_back(std::move(n));
        }
    }
    const auto& edges = value["edges"];
    if (edges.is_array()) {
        for (usize i = 0; i < edges.size(); ++i) {
            const auto& o = edges[i];
            if (!o.is_object()) continue;
            edges_.push_back(TriggerEdge{
                o["from"].as_string(),
                o["to"].as_string(),
                o["branch"].as_string(),
            });
        }
    }
    std::vector<std::string> errs;
    if (!validate(&errs)) {
        if (error && !errs.empty()) *error = errs.front();
        return false;
    }
    return true;
}

bool TriggerGraph::save(const std::string& path, std::string* error) const {
    if (!fs::write_file(path, json::stringify(to_json(), 2))) {
        if (error) *error = "failed to write trigger graph: " + path;
        return false;
    }
    return true;
}

bool TriggerGraph::load(const std::string& path, std::string* error) {
    std::string text;
    if (!fs::read_file(path, text)) {
        if (error) *error = "failed to read trigger graph: " + path;
        return false;
    }
    std::string perr;
    json::Value val = json::parse(text, &perr);
    if (!perr.empty()) {
        if (error) *error = perr;
        return false;
    }
    return from_json(val, error);
}

bool compile_script_rules(const std::string& source, TriggerGraph& out_graph,
                          std::string* error) {
    out_graph.clear();
    std::istringstream lines(source);
    std::string line;
    int rule_idx = 0;
    while (std::getline(lines, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || (line.size() >= 2 && line[0] == '/' && line[1] == '/')) {
            continue;
        }
        const usize arrow = line.find("->");
        if (arrow == std::string::npos) {
            if (error) *error = "rule missing '->': " + line;
            return false;
        }
        std::string head = trim(line.substr(0, arrow));
        std::string body = trim(line.substr(arrow + 2));
        if (head.rfind("when ", 0) == 0) head = trim(head.substr(5));

        std::string cond_part;
        const usize if_pos = head.find(" if ");
        if (if_pos != std::string::npos) {
            cond_part = trim(head.substr(if_pos + 4));
            head = trim(head.substr(0, if_pos));
        }

        std::istringstream hss(head);
        std::string ev_name, ev_target;
        hss >> ev_name >> ev_target;
        bool kind_ok = false;
        const TriggerNodeKind kind = parse_trigger_node_kind("on_" + to_lower(ev_name), &kind_ok);
        const TriggerNodeKind final_kind = kind_ok ? kind : parse_trigger_node_kind(ev_name, &kind_ok);
        if (!kind_ok) {
            if (error) *error = "unknown trigger event: " + ev_name;
            return false;
        }

        const std::string prefix = "r" + std::to_string(rule_idx++);
        const std::string ev_id = prefix + "_event";
        out_graph.add_node({ev_id, final_kind, ev_target, "", "", 40.0f, rule_idx * 90.0f});
        std::string prev_id = ev_id;
        std::string branch;

        if (!cond_part.empty()) {
            std::istringstream css(cond_part);
            std::string key, op, val;
            css >> key >> op >> val;
            if (op.empty()) { op = "=="; val = "true"; }
            const std::string cid = prefix + "_if";
            out_graph.add_node({cid, TriggerNodeKind::Condition, key, op, val, 240.0f, rule_idx * 90.0f});
            out_graph.add_edge(prev_id, cid);
            prev_id = cid;
            branch = "true";
        }

        std::istringstream ass(body);
        std::string act;
        int act_idx = 0;
        while (std::getline(ass, act, ';')) {
            act = trim(act);
            if (act.empty()) continue;
            std::istringstream tk(act);
            std::string cmd, target, rest;
            tk >> cmd >> target;
            std::getline(tk, rest);
            rest = trim(rest);
            bool aok = false;
            const TriggerNodeKind akind = parse_trigger_node_kind(cmd, &aok);
            if (!aok) {
                if (error) *error = "unknown action: " + cmd;
                return false;
            }
            const std::string aid = prefix + "_a" + std::to_string(act_idx++);
            out_graph.add_node({aid, akind, target, "", rest, 440.0f + act_idx * 180.0f, rule_idx * 90.0f});
            out_graph.add_edge(prev_id, aid, branch);
            prev_id = aid;
            branch.clear();
        }
    }
    return true;
}

} // namespace scripting
} // namespace neon
