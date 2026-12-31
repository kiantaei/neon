// =============================================================================
// NEON Engine - visual trigger graph & lightweight game scripting
// =============================================================================
// Zero-dependency, deterministic, sandboxed gameplay logic without recompiling
// C++ every time: wire up doors, pickups, quests, timers, and NPC dialogue
// using visual trigger graphs (.triggers.json) OR readable one-line rules
// (`when interact door_01 if flag has_key -> open_door door_01; set flag open true`).
// =============================================================================
#pragma once

#include "core/types.h"
#include "serialization/json.h"

#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace neon {
namespace scripting {

struct ScriptValue {
    enum class Kind : u8 { Bool = 0, Number, String };
    Kind kind = Kind::Bool;
    bool b = false;
    double n = 0.0;
    std::string s;

    static ScriptValue from_bool(bool v) { ScriptValue r; r.kind = Kind::Bool; r.b = v; return r; }
    static ScriptValue from_number(double v) { ScriptValue r; r.kind = Kind::Number; r.n = v; return r; }
    static ScriptValue from_string(std::string v) { ScriptValue r; r.kind = Kind::String; r.s = std::move(v); return r; }

    bool as_bool() const { return kind == Kind::Bool ? b : (kind == Kind::Number ? n != 0.0 : !s.empty() && s != "false" && s != "0"); }
    double as_number() const { return kind == Kind::Number ? n : (kind == Kind::Bool ? (b ? 1.0 : 0.0) : 0.0); }
    std::string as_string() const;
};

class Blackboard {
public:
    void set(const std::string& key, ScriptValue val) { values_[key] = std::move(val); }
    void set_bool(const std::string& key, bool v) { set(key, ScriptValue::from_bool(v)); }
    void set_number(const std::string& key, double v) { set(key, ScriptValue::from_number(v)); }
    void set_string(const std::string& key, std::string v) { set(key, ScriptValue::from_string(std::move(v))); }

    bool has(const std::string& key) const { return values_.find(key) != values_.end(); }
    ScriptValue get(const std::string& key) const;
    bool get_bool(const std::string& key, bool def = false) const;
    double get_number(const std::string& key, double def = 0.0) const;
    std::string get_string(const std::string& key, const std::string& def = "") const;
    void clear() { values_.clear(); }
    const std::unordered_map<std::string, ScriptValue>& all() const { return values_; }

private:
    std::unordered_map<std::string, ScriptValue> values_;
};

enum class TriggerNodeKind : u8 {
    OnEnter = 0,
    OnExit,
    OnInteract,
    OnPickup,
    OnTimer,
    OnQuestEvent,
    Condition,
    SetFlag,
    AddScore,
    OpenDoor,
    SpawnPrefab,
    PlaySound,
    AdvanceQuest,
    SetDialogue,
    Log,
};

struct TriggerNode {
    std::string id;
    TriggerNodeKind kind = TriggerNodeKind::Log;
    std::string target;   // object/event/flag/sound/prefab identifier
    std::string op = "=="; // for Condition: ==, !=, <, <=, >, >=
    std::string value;    // literal value or message
    f32 x = 0.0f;         // visual editor position
    f32 y = 0.0f;
};

struct TriggerEdge {
    std::string from;
    std::string to;
    std::string branch; // "", "true", "false"
};

struct TriggerActionEvent {
    std::string action; // open_door, spawn_prefab, play_sound, advance_quest, dialogue, log, ...
    std::string target;
    std::string value;
};

using ActionHandler = std::function<void(const TriggerActionEvent&)>;

const char* trigger_node_kind_name(TriggerNodeKind k);
TriggerNodeKind parse_trigger_node_kind(const std::string& name, bool* ok = nullptr);

class TriggerGraph {
public:
    void clear();
    void add_node(TriggerNode node);
    bool add_edge(const std::string& from, const std::string& to, const std::string& branch = "");
    const TriggerNode* find_node(const std::string& id) const;
    usize node_count() const { return nodes_.size(); }
    usize edge_count() const { return edges_.size(); }
    const std::vector<TriggerNode>& nodes() const { return nodes_; }
    const std::vector<TriggerEdge>& edges() const { return edges_; }

    void set_blackboard(Blackboard* bb) { blackboard_ = bb; }
    Blackboard& blackboard() { return blackboard_ ? *blackboard_ : local_bb_; }
    const Blackboard& blackboard() const { return blackboard_ ? *blackboard_ : local_bb_; }

    void on_action(ActionHandler handler) { handlers_.push_back(std::move(handler)); }

    // Fire an event (e.g. kind = OnInteract, target = "door_01") and execute connected nodes.
    // Returns all executed action events; guarded against cycles via `max_steps`.
    std::vector<TriggerActionEvent> fire(TriggerNodeKind event_kind,
                                         const std::string& target,
                                         int max_steps = 64);

    // Advance periodic OnTimer nodes (value = interval seconds).
    std::vector<TriggerActionEvent> tick(f32 dt, int max_steps = 64);

    // Execute exactly one node against `bb` (the shared core behind fire()
    // and the visual debugger): appends any emitted actions to `out` (graph
    // action handlers fire too) and returns the taken branch ("true"/"false"
    // for Condition nodes, "" otherwise).
    std::string execute_node_for_debug(const TriggerNode& node, Blackboard& bb,
                                       std::vector<TriggerActionEvent>& out);

    // Validate graph integrity (unique node IDs, valid edge endpoints, safe conditions).
    bool validate(std::vector<std::string>* errors = nullptr) const;

    // Built-in starter recipes (locked_door, coin_pickup, quest_npc).
    static TriggerGraph make_preset(const std::string& preset_name);

    json::Value to_json() const;
    bool from_json(const json::Value& value, std::string* error = nullptr);
    bool save(const std::string& path, std::string* error = nullptr) const;
    bool load(const std::string& path, std::string* error = nullptr);

private:
    bool eval_condition(const TriggerNode& node) const;
    bool eval_condition_on(const Blackboard& bb, const TriggerNode& node) const;
    void emit(const TriggerActionEvent& ev, std::vector<TriggerActionEvent>& out);

    std::vector<TriggerNode> nodes_;
    std::vector<TriggerEdge> edges_;
    std::unordered_map<std::string, f32> timer_accum_;
    Blackboard local_bb_;
    Blackboard* blackboard_ = nullptr;
    std::vector<ActionHandler> handlers_;
};

// Lightweight readable rule parser compiling plain-text rules into a TriggerGraph:
//   when interact door_01 if has_key == true -> open_door door_01; play_sound chime
//   when pickup coin_01 -> add_score 10; play_sound coin
bool compile_script_rules(const std::string& source, TriggerGraph& out_graph,
                          std::string* error = nullptr);

} // namespace scripting
} // namespace neon
