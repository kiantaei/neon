#include "scripting/dialogue.h"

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

bool parse_number(const std::string& s, double& out) {
    const std::string t = trim(s);
    if (t.empty()) return false;
    char* end = nullptr;
    out = std::strtod(t.c_str(), &end);
    return end && *end == '\0' && std::isfinite(out);
}

std::string num_to_string(double v) {
    std::ostringstream oss;
    if (v == static_cast<double>(static_cast<int64_t>(v))) {
        oss << static_cast<int64_t>(v);
    } else {
        oss << v;
    }
    return oss.str();
}

std::string flag_or(const std::unordered_map<std::string, std::string>& flags,
                    const std::string& key, const std::string& def) {
    const auto it = flags.find(key);
    return it == flags.end() ? def : it->second;
}

std::string style_num(double v) {
    if (v == static_cast<double>(static_cast<int64_t>(v))) {
        return std::to_string(static_cast<int64_t>(v));
    }
    return num_to_string(v);
}

} // namespace

std::string sanitize_dialogue_id(const std::string& raw) {
    std::string out;
    for (char ch : trim(raw)) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (std::isalnum(c) || ch == '_') {
            out.push_back(static_cast<char>(std::tolower(c)));
        } else if (out.empty() || out.back() != '_') {
            out.push_back('_');
        }
    }
    const usize a = out.find_first_not_of('_');
    if (a == std::string::npos) return "npc";
    const usize b = out.find_last_not_of('_');
    return out.substr(a, b - a + 1);
}

std::string dialogue_style_op(const DialogueNode& node) {
    std::string out;
    const auto add = [&](const std::string& part) {
        if (!out.empty()) out += ";";
        out += part;
    };
    if (node.typewriter_speed > 0.0f) add("tw=" + style_num(node.typewriter_speed));
    const std::string color = trim(node.text_color);
    if (!color.empty()) add("color=" + color);
    if (node.font_size > 0.0f) add("size=" + style_num(node.font_size));
    return out;
}

bool eval_compare(const std::string& cur, const std::string& op, const std::string& expect) {
    double a = 0.0, b = 0.0;
    if (parse_number(cur, a) && parse_number(expect, b)) {
        if (op == "==") return a == b;
        if (op == "!=") return a != b;
        if (op == "<") return a < b;
        if (op == "<=") return a <= b;
        if (op == ">") return a > b;
        if (op == ">=") return a >= b;
        return a == b;
    }
    if (op == "==") return cur == expect;
    if (op == "!=") return cur != expect;
    if (op == "<") return cur < expect;
    if (op == "<=") return cur <= expect;
    if (op == ">") return cur > expect;
    if (op == ">=") return cur >= expect;
    return cur == expect;
}

// ---------------------------------------------------------------- DialogueChoice

bool DialogueChoice::is_available(const std::unordered_map<std::string, std::string>& flags) const {
    if (trim(condition_flag).empty()) return true;
    const std::string op = condition_op.empty() ? "==" : condition_op;
    const std::string expect = condition_value.empty() ? "true" : condition_value;
    return eval_compare(flag_or(flags, condition_flag, ""), op, expect);
}

json::Value DialogueChoice::to_json() const {
    json::Value o(json::Type::Object);
    o["text"] = json::Value(text);
    o["target"] = json::Value(target);
    o["condition_flag"] = json::Value(condition_flag);
    o["condition_op"] = json::Value(condition_op);
    o["condition_value"] = json::Value(condition_value);
    o["set_flag"] = json::Value(set_flag);
    o["set_value"] = json::Value(set_value);
    o["add_score"] = json::Value(add_score);
    o["score_flag"] = json::Value(score_flag);
    o["advance_quest"] = json::Value(advance_quest);
    o["quest_step"] = json::Value(quest_step);
    o["sound"] = json::Value(sound);
    return o;
}

DialogueChoice DialogueChoice::from_json(const json::Value& v) {
    DialogueChoice c;
    if (!v.is_object()) return c;
    c.text = v["text"].as_string();
    c.target = v["target"].as_string();
    c.condition_flag = v["condition_flag"].as_string();
    c.condition_op = v["condition_op"].as_string("==");
    c.condition_value = v["condition_value"].as_string();
    c.set_flag = v["set_flag"].as_string();
    c.set_value = v["set_value"].as_string();
    c.add_score = v["add_score"].as_int(0);
    c.score_flag = v["score_flag"].as_string();
    c.advance_quest = v["advance_quest"].as_string();
    c.quest_step = v["quest_step"].as_string();
    c.sound = v["sound"].as_string();
    return c;
}

// ---------------------------------------------------------------- DialogueNode

json::Value DialogueNode::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["speaker"] = json::Value(speaker);
    o["text"] = json::Value(text);
    o["sound"] = json::Value(sound);
    o["typewriter_speed"] = json::Value(static_cast<double>(typewriter_speed));
    o["text_color"] = json::Value(text_color);
    o["font_size"] = json::Value(static_cast<double>(font_size));
    o["x"] = json::Value(static_cast<double>(x));
    o["y"] = json::Value(static_cast<double>(y));
    json::Value arr(json::Type::Array);
    for (const auto& c : choices) arr.push_back(c.to_json());
    o["choices"] = std::move(arr);
    return o;
}

DialogueNode DialogueNode::from_json(const json::Value& v) {
    DialogueNode n;
    if (!v.is_object()) return n;
    n.id = v["id"].as_string();
    n.speaker = v["speaker"].as_string();
    n.text = v["text"].as_string();
    n.sound = v["sound"].as_string();
    n.typewriter_speed = static_cast<f32>(v["typewriter_speed"].as_number(0.0));
    n.text_color = v["text_color"].as_string();
    n.font_size = static_cast<f32>(v["font_size"].as_number(0.0));
    n.x = static_cast<f32>(v["x"].as_number(0.0));
    n.y = static_cast<f32>(v["y"].as_number(0.0));
    const auto& choices = v["choices"];
    if (choices.is_array()) {
        for (usize i = 0; i < choices.size(); ++i) {
            n.choices.push_back(DialogueChoice::from_json(choices[i]));
        }
    }
    return n;
}

// ---------------------------------------------------------------- QuestStep / QuestDef

json::Value QuestStep::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["title"] = json::Value(title);
    o["objective"] = json::Value(objective);
    o["complete_flag"] = json::Value(complete_flag);
    return o;
}

QuestStep QuestStep::from_json(const json::Value& v) {
    QuestStep s;
    if (!v.is_object()) return s;
    s.id = v["id"].as_string();
    s.title = v["title"].as_string();
    s.objective = v["objective"].as_string();
    s.complete_flag = v["complete_flag"].as_string();
    return s;
}

const QuestStep* QuestDef::find_step(const std::string& step_id) const {
    for (const auto& s : steps) {
        if (s.id == step_id) return &s;
    }
    return nullptr;
}

json::Value QuestDef::to_json() const {
    json::Value o(json::Type::Object);
    o["id"] = json::Value(id);
    o["title"] = json::Value(title);
    o["description"] = json::Value(description);
    json::Value arr(json::Type::Array);
    for (const auto& s : steps) arr.push_back(s.to_json());
    o["steps"] = std::move(arr);
    return o;
}

QuestDef QuestDef::from_json(const json::Value& v) {
    QuestDef q;
    if (!v.is_object()) return q;
    q.id = v["id"].as_string();
    q.title = v["title"].as_string();
    q.description = v["description"].as_string();
    const auto& steps = v["steps"];
    if (steps.is_array()) {
        for (usize i = 0; i < steps.size(); ++i) {
            q.steps.push_back(QuestStep::from_json(steps[i]));
        }
    }
    return q;
}

// ---------------------------------------------------------------- DialogueGraph

const DialogueNode* DialogueGraph::find_node(const std::string& node_id) const {
    for (const auto& n : nodes) {
        if (n.id == node_id) return &n;
    }
    return nullptr;
}

const QuestDef* DialogueGraph::find_quest(const std::string& quest_id) const {
    for (const auto& q : quests) {
        if (q.id == quest_id) return &q;
    }
    return nullptr;
}

std::string DialogueGraph::trigger_prefix() const {
    return "dlg_" + sanitize_dialogue_id(id);
}

std::vector<std::string> DialogueGraph::validate() const {
    std::vector<std::string> issues;
    if (trim(id).empty()) {
        issues.push_back("warning: dialogue graph has no id");
    }
    std::unordered_set<std::string> seen;
    for (const auto& n : nodes) {
        if (trim(n.id).empty()) {
            issues.push_back("error: dialogue node with empty id");
            continue;
        }
        if (!seen.insert(n.id).second) {
            issues.push_back("error: duplicate dialogue node id '" + n.id + "'");
        }
        if (trim(n.text).empty()) {
            issues.push_back("warning: node '" + n.id + "' has empty dialogue text");
        }
        for (usize i = 0; i < n.choices.size(); ++i) {
            const auto& c = n.choices[i];
            if (trim(c.text).empty()) {
                issues.push_back("warning: node '" + n.id + "' choice " + std::to_string(i + 1) + " has empty text");
            }
            if (!c.target.empty() && !find_node(c.target)) {
                issues.push_back("error: node '" + n.id + "' choice '" + c.text + "' jumps to missing node '" + c.target + "'");
            }
            if (!c.advance_quest.empty()) {
                const QuestDef* q = find_quest(c.advance_quest);
                if (!q) {
                    issues.push_back("error: node '" + n.id + "' advances unknown quest '" + c.advance_quest + "'");
                } else if (!c.quest_step.empty() && !q->find_step(c.quest_step)) {
                    issues.push_back("error: node '" + n.id + "' advances quest '" + c.advance_quest + "' to missing step '" + c.quest_step + "'");
                }
            }
        }
    }
    if (trim(start_node).empty()) {
        issues.push_back("error: no start node set");
    } else if (!find_node(start_node)) {
        issues.push_back("error: start node '" + start_node + "' not found");
    }
    if (find_node(start_node)) {
        std::unordered_set<std::string> reachable;
        std::queue<std::string> queue;
        queue.push(start_node);
        while (!queue.empty()) {
            const std::string cur_id = queue.front();
            queue.pop();
            if (!reachable.insert(cur_id).second) continue;
            if (const DialogueNode* node = find_node(cur_id)) {
                for (const auto& c : node->choices) {
                    if (!c.target.empty()) queue.push(c.target);
                }
            }
        }
        for (const auto& n : nodes) {
            if (!n.id.empty() && !reachable.count(n.id)) {
                issues.push_back("warning: node '" + n.id + "' is unreachable from start '" + start_node + "'");
            }
        }
    }
    for (const auto& q : quests) {
        std::unordered_set<std::string> step_ids;
        for (const auto& s : q.steps) {
            if (trim(s.id).empty()) {
                issues.push_back("warning: quest '" + q.id + "' has a step with empty id");
            } else if (!step_ids.insert(s.id).second) {
                issues.push_back("error: quest '" + q.id + "' has duplicate step id '" + s.id + "'");
            }
        }
    }
    return issues;
}

bool DialogueGraph::has_errors() const {
    for (const auto& i : validate()) {
        if (i.rfind("error:", 0) == 0) return true;
    }
    return false;
}

TriggerGraph DialogueGraph::compile_to_triggers() const {
    const std::string prefix = trigger_prefix();
    const std::string npc_target = trim(npc_name).empty() ? "npc" : npc_name;
    const auto say_id = [&](const std::string& node_id) {
        return prefix + "_" + sanitize_dialogue_id(node_id) + "_say";
    };
    TriggerGraph g;

    g.add_node({prefix + "_talk", TriggerNodeKind::OnInteract, npc_target, "==", "", 16.0f, 16.0f});
    // The talk -> start edge is added after the loop below: add_edge()
    // requires both endpoint nodes to exist, and the start say-node is
    // only created inside the loop.
    const std::string start_say = find_node(start_node) ? say_id(start_node) : std::string();

    for (const auto& node : nodes) {
        const std::string nid = sanitize_dialogue_id(node.id);
        const std::string speaker = trim(node.speaker).empty() ? npc_target : node.speaker;
        const std::string say = say_id(node.id);
        g.add_node({say, TriggerNodeKind::SetDialogue, npc_target, dialogue_style_op(node), speaker + ": " + node.text, node.x, node.y});
        if (!trim(node.sound).empty()) {
            const std::string snd = prefix + "_" + nid + "_sound";
            g.add_node({snd, TriggerNodeKind::PlaySound, node.sound, "==", "", node.x, node.y + 24.0f});
            g.add_edge(say, snd);
        }

        for (usize i = 0; i < node.choices.size(); ++i) {
            const auto& choice = node.choices[i];
            const std::string tag = prefix + "_" + nid + "_c" + std::to_string(i + 1);
            std::string prev = say;
            std::string branch;
            f32 px = node.x + 220.0f;
            const f32 py = node.y + 30.0f + static_cast<f32>(i) * 26.0f;

            if (!trim(choice.condition_flag).empty()) {
                const std::string check_id = tag + "_check";
                g.add_node({check_id, TriggerNodeKind::Condition, choice.condition_flag,
                            choice.condition_op.empty() ? "==" : choice.condition_op,
                            choice.condition_value.empty() ? "true" : choice.condition_value, px, py});
                g.add_edge(prev, check_id);
                const std::string hidden_id = tag + "_hidden";
                const std::string op = choice.condition_op.empty() ? "==" : choice.condition_op;
                const std::string expect = choice.condition_value.empty() ? "true" : choice.condition_value;
                g.add_node({hidden_id, TriggerNodeKind::Log, npc_target, "==",
                            "Hidden choice '" + choice.text + "' (needs " + choice.condition_flag + " " + op + " " + expect + ")",
                            px, py + 52.0f});
                g.add_edge(check_id, hidden_id, "false");
                prev = check_id;
                branch = "true";
                px += 200.0f;
            }

            const auto link = [&](const std::string& from, const std::string& to) {
                g.add_edge(from, to, branch);
                px += 190.0f;
                branch.clear();
            };

            if (!trim(choice.sound).empty()) {
                const std::string id2 = tag + "_sound";
                g.add_node({id2, TriggerNodeKind::PlaySound, choice.sound, "==", "", px, py});
                link(prev, id2);
                prev = id2;
            }
            if (!trim(choice.set_flag).empty()) {
                const std::string id2 = tag + "_setflag";
                g.add_node({id2, TriggerNodeKind::SetFlag, choice.set_flag, "==",
                            choice.set_value.empty() ? "true" : choice.set_value, px, py});
                link(prev, id2);
                prev = id2;
            }
            if (choice.add_score != 0) {
                const std::string id2 = tag + "_score";
                g.add_node({id2, TriggerNodeKind::AddScore,
                            choice.score_flag.empty() ? "score" : choice.score_flag, "==",
                            std::to_string(choice.add_score), px, py});
                link(prev, id2);
                prev = id2;
            }
            if (!trim(choice.advance_quest).empty()) {
                const std::string id2 = tag + "_quest";
                std::string step_title = choice.quest_step;
                if (const QuestDef* q = find_quest(choice.advance_quest)) {
                    if (const QuestStep* s = q->find_step(choice.quest_step)) {
                        step_title = s->title;
                    }
                }
                g.add_node({id2, TriggerNodeKind::AdvanceQuest, choice.advance_quest, "==", step_title, px, py});
                link(prev, id2);
                prev = id2;
            }

            if (!trim(choice.target).empty() && find_node(choice.target)) {
                g.add_edge(prev, say_id(choice.target), branch);
            } else {
                const std::string end_id = tag + "_end";
                g.add_node({end_id, TriggerNodeKind::Log, npc_target, "==", "End conversation", px, py});
                g.add_edge(prev, end_id, branch);
            }
        }
    }
    if (!start_say.empty()) {
        g.add_edge(prefix + "_talk", start_say);
    }
    return g;
}

bool DialogueGraph::apply_choice(const std::string& node_id, usize choice_index,
                                 std::unordered_map<std::string, std::string>& flags,
                                 ChooseOutcome& out, std::string* error) const {
    out = ChooseOutcome{};
    const DialogueNode* node = find_node(node_id);
    if (!node) {
        if (error) *error = "dialogue node '" + node_id + "' not found";
        return false;
    }
    if (choice_index >= node->choices.size()) {
        if (error) *error = "node '" + node_id + "' has no choice #" + std::to_string(choice_index);
        return false;
    }
    const DialogueChoice& choice = node->choices[choice_index];
    if (!choice.is_available(flags)) {
        const std::string op = choice.condition_op.empty() ? "==" : choice.condition_op;
        const std::string expect = choice.condition_value.empty() ? "true" : choice.condition_value;
        if (error) {
            *error = "choice '" + choice.text + "' is hidden (needs " + choice.condition_flag + " " + op + " " + expect + ")";
        }
        return false;
    }

    out.log.push_back("PLAYER: " + choice.text);
    if (!trim(choice.sound).empty()) {
        out.log.push_back("play sound " + choice.sound);
    }
    if (!trim(choice.set_flag).empty()) {
        const std::string val = choice.set_value.empty() ? "true" : choice.set_value;
        flags[choice.set_flag] = val;
        out.log.push_back("set " + choice.set_flag + " = " + val);
    }
    if (choice.add_score != 0) {
        const std::string key = choice.score_flag.empty() ? "score" : choice.score_flag;
        double cur = 0.0;
        parse_number(flag_or(flags, key, ""), cur);
        const double next = cur + static_cast<double>(choice.add_score);
        flags[key] = num_to_string(next);
        out.log.push_back(key + " " + num_to_string(cur) + (choice.add_score >= 0 ? " +" : " ") + std::to_string(choice.add_score));
    }
    if (!trim(choice.advance_quest).empty()) {
        out.log.push_back("quest " + choice.advance_quest + " -> " + choice.quest_step);
        if (const QuestDef* q = find_quest(choice.advance_quest)) {
            if (const QuestStep* s = q->find_step(choice.quest_step)) {
                if (!trim(s->complete_flag).empty()) {
                    flags[s->complete_flag] = "true";
                    out.log.push_back("set " + s->complete_flag + " = true");
                }
            }
        }
    }

    if (!trim(choice.target).empty() && find_node(choice.target)) {
        out.next_node = choice.target;
    } else {
        out.next_node.clear();
        out.log.push_back("END conversation");
    }
    return true;
}

json::Value DialogueGraph::to_json() const {
    json::Value o(json::Type::Object);
    o["format"] = json::Value("neon.dialogue.v1");
    o["id"] = json::Value(id);
    o["npc_id"] = json::Value(npc_id);
    o["npc_name"] = json::Value(npc_name);
    o["start_node"] = json::Value(start_node);
    json::Value nodes_arr(json::Type::Array);
    for (const auto& n : nodes) nodes_arr.push_back(n.to_json());
    o["nodes"] = std::move(nodes_arr);
    json::Value quests_arr(json::Type::Array);
    for (const auto& q : quests) quests_arr.push_back(q.to_json());
    o["quests"] = std::move(quests_arr);
    return o;
}

bool DialogueGraph::from_json(const json::Value& v, std::string* error) {
    if (!v.is_object()) {
        if (error) *error = "dialogue graph must be a JSON object";
        return false;
    }
    id = v["id"].as_string();
    npc_id = v["npc_id"].as_string();
    npc_name = v["npc_name"].as_string();
    start_node = v["start_node"].as_string();
    nodes.clear();
    const auto& nodes_arr = v["nodes"];
    if (nodes_arr.is_array()) {
        for (usize i = 0; i < nodes_arr.size(); ++i) {
            nodes.push_back(DialogueNode::from_json(nodes_arr[i]));
        }
    }
    quests.clear();
    const auto& quests_arr = v["quests"];
    if (quests_arr.is_array()) {
        for (usize i = 0; i < quests_arr.size(); ++i) {
            quests.push_back(QuestDef::from_json(quests_arr[i]));
        }
    }
    return true;
}

bool DialogueGraph::save(const std::string& path, std::string* error) const {
    const std::string text = json::stringify(to_json(), 2) + "\n";
    if (!fs::write_file(path, text)) {
        if (error) *error = "failed to write dialogue graph: " + path;
        return false;
    }
    return true;
}

bool DialogueGraph::load(const std::string& path, std::string* error) {
    std::string text;
    if (!fs::read_file(path, text)) {
        if (error) *error = "failed to read dialogue graph: " + path;
        return false;
    }
    std::string perr;
    const json::Value v = json::parse(text, &perr);
    if (!perr.empty()) {
        if (error) *error = perr;
        return false;
    }
    return from_json(v, error);
}

// ---------------------------------------------------------------- Presets

namespace {

DialogueChoice make_choice(const std::string& text, const std::string& target) {
    DialogueChoice c;
    c.text = text;
    c.target = target;
    return c;
}

DialogueGraph merchant_preset() {
    DialogueGraph g;
    g.id = "merchant";
    g.npc_id = "merchant";
    g.npc_name = "Merchant Bram";
    g.start_node = "greeting";

    DialogueNode greeting;
    greeting.id = "greeting";
    greeting.text = "Welcome to Bram's Goods! What catches your eye?";
    greeting.x = 24.0f;
    greeting.y = 40.0f;
    {
        DialogueChoice buy = make_choice("Buy a potion (50 gold)", "bought");
        buy.condition_flag = "gold";
        buy.condition_op = ">=";
        buy.condition_value = "50";
        buy.set_flag = "has_potion";
        buy.set_value = "true";
        buy.add_score = -50;
        buy.score_flag = "gold";
        greeting.choices.push_back(buy);
    }
    greeting.choices.push_back(make_choice("Got any work?", "work"));
    greeting.choices.push_back(make_choice("Just browsing", "bye"));

    DialogueNode bought;
    bought.id = "bought";
    bought.text = "One potion, coming up. Drink it when you're hurt!";
    bought.x = 320.0f;
    bought.y = 24.0f;
    bought.choices.push_back(make_choice("Thanks, bye", ""));

    DialogueNode work;
    work.id = "work";
    work.text = "Rats in my cellar, bold as brass! Clear them out and bring me a rat tail — I'll pay 120 gold.";
    work.x = 320.0f;
    work.y = 150.0f;
    {
        DialogueChoice accept = make_choice("I'll clear them out", "accepted");
        accept.set_flag = "quest_rat_cellar";
        accept.set_value = "active";
        accept.advance_quest = "rat_cellar";
        accept.quest_step = "accepted";
        work.choices.push_back(accept);
    }
    work.choices.push_back(make_choice("Maybe later", "bye"));

    DialogueNode accepted;
    accepted.id = "accepted";
    accepted.text = "Cellar's down the trapdoor. Mind the barrels!";
    accepted.x = 560.0f;
    accepted.y = 150.0f;
    {
        DialogueChoice reward = make_choice("I have a rat tail", "reward");
        reward.condition_flag = "has_rat_tail";
        reward.condition_op = "==";
        reward.condition_value = "true";
        reward.set_flag = "quest_rat_cellar";
        reward.set_value = "done";
        reward.add_score = 120;
        reward.score_flag = "gold";
        reward.advance_quest = "rat_cellar";
        reward.quest_step = "complete";
        accepted.choices.push_back(reward);
    }
    accepted.choices.push_back(make_choice("On it", ""));

    DialogueNode reward_node;
    reward_node.id = "reward";
    reward_node.text = "Ha! One tail, as promised. 120 gold — pleasure doing business.";
    reward_node.x = 800.0f;
    reward_node.y = 150.0f;
    reward_node.choices.push_back(make_choice("Pleasure doing business", ""));

    DialogueNode bye;
    bye.id = "bye";
    bye.text = "Safe travels, friend.";
    bye.x = 320.0f;
    bye.y = 280.0f;
    bye.choices.push_back(make_choice("Farewell", ""));

    g.nodes = {greeting, bought, work, accepted, reward_node, bye};

    QuestDef quest;
    quest.id = "rat_cellar";
    quest.title = "Rat Cellar";
    quest.description = "Clear Bram's cellar of rats and bring back a rat tail.";
    QuestStep s1;
    s1.id = "accepted";
    s1.title = "Clear the cellar";
    s1.objective = "Defeat the cellar rats and take a rat tail";
    QuestStep s2;
    s2.id = "complete";
    s2.title = "Return to Bram";
    s2.objective = "Give Bram the rat tail";
    s2.complete_flag = "quest_rat_cellar_done";
    quest.steps = {s1, s2};
    g.quests = {quest};
    return g;
}

DialogueGraph guard_preset() {
    DialogueGraph g;
    g.id = "guard";
    g.npc_id = "guard";
    g.npc_name = "City Guard";
    g.start_node = "greeting";

    DialogueNode greeting;
    greeting.id = "greeting";
    greeting.text = "Halt! State your business at the gate.";
    greeting.x = 24.0f;
    greeting.y = 40.0f;
    {
        DialogueChoice pass = make_choice("Show travel pass", "pass_ok");
        pass.condition_flag = "has_pass";
        pass.condition_op = "==";
        pass.condition_value = "true";
        pass.set_flag = "guard_passed";
        pass.set_value = "true";
        greeting.choices.push_back(pass);
    }
    greeting.choices.push_back(make_choice("I lost my pass…", "lost"));
    greeting.choices.push_back(make_choice("Never mind", ""));

    DialogueNode pass_ok;
    pass_ok.id = "pass_ok";
    pass_ok.text = "Pass checks out. Move along, traveler.";
    pass_ok.x = 320.0f;
    pass_ok.y = 24.0f;
    pass_ok.choices.push_back(make_choice("Thank you", ""));

    DialogueNode lost;
    lost.id = "lost";
    lost.text = "No pass, no entry. That's the rule — unless your purse speaks first. 100 gold.";
    lost.x = 320.0f;
    lost.y = 170.0f;
    {
        DialogueChoice bribe = make_choice("Slip him 100 gold", "bribed");
        bribe.condition_flag = "gold";
        bribe.condition_op = ">=";
        bribe.condition_value = "100";
        bribe.set_flag = "guard_bribed";
        bribe.set_value = "true";
        bribe.add_score = -100;
        bribe.score_flag = "gold";
        lost.choices.push_back(bribe);
    }
    lost.choices.push_back(make_choice("I'll come back with a pass", ""));

    DialogueNode bribed;
    bribed.id = "bribed";
    bribed.text = "…You didn't see anything. Go on, quickly.";
    bribed.x = 580.0f;
    bribed.y = 170.0f;
    bribed.choices.push_back(make_choice("Understood", ""));

    g.nodes = {greeting, pass_ok, lost, bribed};
    return g;
}

DialogueGraph quest_giver_preset() {
    DialogueGraph g;
    g.id = "quest_giver";
    g.npc_id = "elder";
    g.npc_name = "Elder Mira";
    g.start_node = "greeting";

    DialogueNode greeting;
    greeting.id = "greeting";
    greeting.text = "The signal tower has gone dark, child. Will you investigate?";
    greeting.x = 24.0f;
    greeting.y = 40.0f;
    greeting.choices.push_back(make_choice("Tell me about the tower", "lore"));
    {
        DialogueChoice accept = make_choice("I'll investigate the tower", "accepted");
        accept.set_flag = "quest_main";
        accept.set_value = "active";
        accept.advance_quest = "main_quest";
        accept.quest_step = "investigate";
        greeting.choices.push_back(accept);
    }

    DialogueNode lore;
    lore.id = "lore";
    lore.text = "It warned the valley for a hundred years. Three nights dark… something is wrong up there.";
    lore.x = 320.0f;
    lore.y = 24.0f;
    lore.choices.push_back(make_choice("I'll investigate the tower", "accepted"));

    DialogueNode accepted;
    accepted.id = "accepted";
    accepted.text = "Head north past the broken bridge. Come back and tell me what you find.";
    accepted.x = 320.0f;
    accepted.y = 170.0f;
    {
        DialogueChoice complete = make_choice("I found the signal tower (quest active)", "complete");
        complete.condition_flag = "quest_main";
        complete.condition_op = "==";
        complete.condition_value = "active";
        complete.set_flag = "quest_main";
        complete.set_value = "done";
        complete.add_score = 200;
        complete.score_flag = "score";
        complete.advance_quest = "main_quest";
        complete.quest_step = "complete";
        accepted.choices.push_back(complete);
    }
    accepted.choices.push_back(make_choice("I will, Elder", ""));

    DialogueNode complete_node;
    complete_node.id = "complete";
    complete_node.text = "Then the valley owes you its light again. Take this reward — you've earned it.";
    complete_node.x = 580.0f;
    complete_node.y = 170.0f;
    complete_node.choices.push_back(make_choice("Thank you, Elder", ""));

    g.nodes = {greeting, lore, accepted, complete_node};

    QuestDef quest;
    quest.id = "main_quest";
    quest.title = "The Dark Tower";
    quest.description = "Investigate the signal tower north of the valley.";
    QuestStep s1;
    s1.id = "investigate";
    s1.title = "Investigate the tower";
    s1.objective = "Reach the signal tower and find out why it went dark";
    QuestStep s2;
    s2.id = "complete";
    s2.title = "Report to Elder Mira";
    s2.objective = "Return to Elder Mira with your findings";
    s2.complete_flag = "quest_main_done";
    quest.steps = {s1, s2};
    g.quests = {quest};
    return g;
}

} // namespace

DialogueGraph DialogueGraph::make_preset(const std::string& name) {
    if (name == "merchant") return merchant_preset();
    if (name == "guard") return guard_preset();
    return quest_giver_preset();
}

} // namespace scripting
} // namespace neon
