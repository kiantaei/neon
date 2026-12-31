// =============================================================================
// NEON Engine - Branching Dialogue & Quest graph (neon.dialogue.v1)
// =============================================================================
// A dialogue graph belongs to one NPC (created in the NPC Creator) and holds
// conversation nodes with player choices. Choices can be gated by TriggerGraph
// flags (item checks like `has_key == true` or `gold >= 50`), apply effects
// (set flags, change score/gold, advance quest steps), and jump to other
// nodes or end the conversation. `compile_to_triggers()` turns the whole
// conversation into ordinary neon.triggers.v1 nodes so the existing trigger
// runtime runs it with zero new runtime concepts.
// =============================================================================
#pragma once

#include "core/types.h"
#include "scripting/trigger_graph.h"
#include "serialization/json.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace neon {
namespace scripting {

struct DialogueChoice {
    std::string text;              // player-facing choice text
    std::string target;            // next dialogue node id; empty = End conversation
    std::string condition_flag;    // required flag (empty = always available)
    std::string condition_op = "==";
    std::string condition_value;   // empty defaults to "true"
    std::string set_flag;          // flag written when picked (empty = none)
    std::string set_value;         // empty defaults to "true"
    int add_score = 0;             // score/currency delta (0 = none)
    std::string score_flag;        // key modified by add_score (empty = "score")
    std::string advance_quest;     // quest id advanced by this choice (empty = none)
    std::string quest_step;        // quest step id to advance to
    std::string sound;             // sound played when picked (empty = none)

    bool is_available(const std::unordered_map<std::string, std::string>& flags) const;
    json::Value to_json() const;
    static DialogueChoice from_json(const json::Value& value);
};

// Numeric-aware comparison used for choice conditions (mirrors the Rust core).
bool eval_compare(const std::string& cur, const std::string& op, const std::string& expect);

struct DialogueNode {
    std::string id;
    std::string speaker;           // empty = owning NPC name
    std::string text;
    std::string sound;             // sound played when the line shows (empty = none)
    f32 typewriter_speed = 0.0f;   // chars/sec (0 = instant)
    std::string text_color;        // CSS color for this line (empty = default)
    f32 font_size = 0.0f;          // pixels (0 = default)
    std::vector<DialogueChoice> choices;
    f32 x = 0.0f;                  // visual editor position
    f32 y = 0.0f;

    json::Value to_json() const;
    static DialogueNode from_json(const json::Value& value);
};

struct QuestStep {
    std::string id;
    std::string title;
    std::string objective;
    std::string complete_flag;     // flag set when the step completes (empty = none)

    json::Value to_json() const;
    static QuestStep from_json(const json::Value& value);
};

struct QuestDef {
    std::string id;
    std::string title;
    std::string description;
    std::vector<QuestStep> steps;

    const QuestStep* find_step(const std::string& step_id) const;
    json::Value to_json() const;
    static QuestDef from_json(const json::Value& value);
};

struct ChooseOutcome {
    std::string next_node;         // empty = conversation ended
    std::vector<std::string> log;
};

class DialogueGraph {
public:
    std::string id;                // also the trigger-node prefix namespace
    std::string npc_id;            // owning NPC id from the NPC Creator (slug)
    std::string npc_name;          // owning NPC entity/trigger name
    std::string start_node;
    std::vector<DialogueNode> nodes;
    std::vector<QuestDef> quests;

    const DialogueNode* find_node(const std::string& node_id) const;
    const QuestDef* find_quest(const std::string& quest_id) const;

    // Prefix for every trigger node compiled from this graph: dlg_<id>
    std::string trigger_prefix() const;

    // Validation issues. Entries prefixed with "warning:" are non-fatal.
    std::vector<std::string> validate() const;
    bool has_errors() const;

    // Compile the conversation into a neon.triggers.v1 graph.
    TriggerGraph compile_to_triggers() const;

    // Apply choice `choice_index` of `node_id` to `flags` (mutated in place).
    // Returns false (and fills `error`) when the node/choice does not exist or
    // the choice is gated by an unmet condition.
    bool apply_choice(const std::string& node_id, usize choice_index,
                      std::unordered_map<std::string, std::string>& flags,
                      ChooseOutcome& out, std::string* error = nullptr) const;

    // Starter conversations keyed by NPC role/preset (merchant, guard, quest_giver).
    static DialogueGraph make_preset(const std::string& name);

    json::Value to_json() const;
    bool from_json(const json::Value& value, std::string* error = nullptr);
    bool save(const std::string& path, std::string* error = nullptr) const;
    bool load(const std::string& path, std::string* error = nullptr);
};

// Encodes node text styling into a set_dialogue node's op field:
// "" = default style, else "tw=<chars/sec>;color=<css>;size=<px>".
std::string dialogue_style_op(const DialogueNode& node);

// Lowercase slug used for trigger node ids (`dlg_<id>_...`).
std::string sanitize_dialogue_id(const std::string& raw);

} // namespace scripting
} // namespace neon
