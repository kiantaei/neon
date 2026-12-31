//! Branching Dialogue & Quest Editor model (`neon.dialogue.v1`).
//!
//! A dialogue graph belongs to one NPC (created in the NPC Creator) and holds
//! conversation nodes with player choices. Choices can be gated by TriggerGraph
//! flags (item checks like `has_key == true` or `gold >= 50`), apply effects
//! (set flags, change score/gold, advance quest steps), and jump to other
//! nodes or end the conversation. Nodes and choices can also carry a sound
//! (played when the line shows / the choice is picked) and per-line text
//! styling (typewriter speed, color, size). [`DialogueGraph::compile_to_triggers`] turns
//! the whole conversation into ordinary `neon.triggers.v1` nodes so the C++
//! engine runs it with zero new runtime concepts.

use crate::tools::{TriggerEdge, TriggerGraph, TriggerNode};
use crate::Json;
use std::collections::{HashMap, HashSet, VecDeque};

#[derive(Debug, Clone)]
pub struct DialogueChoice {
    /// Player-facing choice text.
    pub text: String,
    /// Next dialogue node id; empty means "End conversation".
    pub target: String,
    /// Required flag (empty = always available), e.g. `gold` or `has_key`.
    pub condition_flag: String,
    pub condition_op: String,
    pub condition_value: String,
    /// Flag written when this choice is picked (empty = none).
    pub set_flag: String,
    pub set_value: String,
    /// Score/currency delta applied to `score_flag` (0 = none).
    pub add_score: i32,
    /// Flag key that `add_score` modifies (defaults to `score`; merchants use `gold`).
    pub score_flag: String,
    /// Quest id advanced by this choice (empty = none).
    pub advance_quest: String,
    /// Quest step id to advance to.
    pub quest_step: String,
    /// Sound played when this choice is picked (empty = none), e.g. `assets/sounds/coin.wav`.
    pub sound: String,
}

impl Default for DialogueChoice {
    fn default() -> Self {
        Self {
            text: String::new(),
            target: String::new(),
            condition_flag: String::new(),
            condition_op: "==".to_string(),
            condition_value: String::new(),
            set_flag: String::new(),
            set_value: String::new(),
            add_score: 0,
            score_flag: String::new(),
            advance_quest: String::new(),
            quest_step: String::new(),
            sound: String::new(),
        }
    }
}

impl DialogueChoice {
    pub fn new(text: &str, target: &str) -> Self {
        Self {
            text: text.to_string(),
            target: target.to_string(),
            ..Self::default()
        }
    }

    pub fn to_json(&self) -> Json {
        Json::obj([
            ("text", self.text.clone().into()),
            ("target", self.target.clone().into()),
            ("condition_flag", self.condition_flag.clone().into()),
            ("condition_op", self.condition_op.clone().into()),
            ("condition_value", self.condition_value.clone().into()),
            ("set_flag", self.set_flag.clone().into()),
            ("set_value", self.set_value.clone().into()),
            ("add_score", (self.add_score as f64).into()),
            ("score_flag", self.score_flag.clone().into()),
            ("advance_quest", self.advance_quest.clone().into()),
            ("quest_step", self.quest_step.clone().into()),
            ("sound", self.sound.clone().into()),
        ])
    }

    pub fn from_json(val: &Json) -> Self {
        let get = |k: &str| val.get(k).and_then(Json::as_str).unwrap_or("").to_string();
        Self {
            text: get("text"),
            target: get("target"),
            condition_flag: get("condition_flag"),
            condition_op: {
                let op = get("condition_op");
                if op.is_empty() { "==".to_string() } else { op }
            },
            condition_value: get("condition_value"),
            set_flag: get("set_flag"),
            set_value: get("set_value"),
            add_score: val.get("add_score").and_then(Json::as_i64).unwrap_or(0) as i32,
            score_flag: get("score_flag"),
            advance_quest: get("advance_quest"),
            quest_step: get("quest_step"),
            sound: get("sound"),
        }
    }

    /// Whether this choice is visible/available under `flags`.
    pub fn is_available(&self, flags: &HashMap<String, String>) -> bool {
        if self.condition_flag.trim().is_empty() {
            return true;
        }
        let cur = flags.get(&self.condition_flag).cloned().unwrap_or_else(|| "false".to_string());
        let expect = if self.condition_value.is_empty() { "true" } else { self.condition_value.as_str() };
        eval_compare(&cur, &self.condition_op, expect)
    }
}

/// Numeric-aware comparison shared by dialogue conditions and trigger checks.
pub fn eval_compare(cur: &str, op: &str, expect: &str) -> bool {
    if let (Ok(a), Ok(b)) = (cur.trim().parse::<f64>(), expect.trim().parse::<f64>()) {
        return match op {
            "!=" => (a - b).abs() > 1e-9,
            "<" => a < b,
            "<=" => a <= b,
            ">" => a > b,
            ">=" => a >= b,
            _ => (a - b).abs() < 1e-9,
        };
    }
    match op {
        "!=" => cur != expect,
        "<" => cur < expect,
        "<=" => cur <= expect,
        ">" => cur > expect,
        ">=" => cur >= expect,
        _ => cur == expect,
    }
}

#[derive(Debug, Clone)]
pub struct DialogueNode {
    pub id: String,
    /// Speaker display name; empty = the owning NPC.
    pub speaker: String,
    pub text: String,
    /// Sound played when this line is shown (empty = none), e.g. `assets/sounds/hello.wav`.
    pub sound: String,
    /// Typewriter speed in characters per second (0 = instant).
    pub typewriter_speed: f32,
    /// CSS-style text color for this line, e.g. `#ffd166` (empty = default).
    pub text_color: String,
    /// Font size in pixels for this line (0 = default).
    pub font_size: f32,
    pub choices: Vec<DialogueChoice>,
    pub x: f32,
    pub y: f32,
}

impl DialogueNode {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("speaker", self.speaker.clone().into()),
            ("text", self.text.clone().into()),
            ("sound", self.sound.clone().into()),
            ("typewriter_speed", (self.typewriter_speed as f64).into()),
            ("text_color", self.text_color.clone().into()),
            ("font_size", (self.font_size as f64).into()),
            ("x", (self.x as f64).into()),
            ("y", (self.y as f64).into()),
            ("choices", Json::Array(self.choices.iter().map(DialogueChoice::to_json).collect())),
        ])
    }

    pub fn from_json(val: &Json) -> Self {
        let get = |k: &str| val.get(k).and_then(Json::as_str).unwrap_or("").to_string();
        Self {
            id: get("id"),
            speaker: get("speaker"),
            text: get("text"),
            sound: get("sound"),
            typewriter_speed: val.get("typewriter_speed").and_then(Json::as_f64).unwrap_or(0.0) as f32,
            text_color: get("text_color"),
            font_size: val.get("font_size").and_then(Json::as_f64).unwrap_or(0.0) as f32,
            x: val.get("x").and_then(Json::as_f64).unwrap_or(0.0) as f32,
            y: val.get("y").and_then(Json::as_f64).unwrap_or(0.0) as f32,
            choices: val
                .get("choices")
                .and_then(Json::as_array)
                .map(|arr| arr.iter().map(DialogueChoice::from_json).collect())
                .unwrap_or_default(),
        }
    }
}

#[derive(Debug, Clone)]
pub struct QuestStep {
    pub id: String,
    pub title: String,
    pub objective: String,
    /// Flag set to `true` when the quest advances into this step via dialogue.
    pub complete_flag: String,
}

impl QuestStep {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("title", self.title.clone().into()),
            ("objective", self.objective.clone().into()),
            ("complete_flag", self.complete_flag.clone().into()),
        ])
    }

    pub fn from_json(val: &Json) -> Self {
        let get = |k: &str| val.get(k).and_then(Json::as_str).unwrap_or("").to_string();
        Self {
            id: get("id"),
            title: get("title"),
            objective: get("objective"),
            complete_flag: get("complete_flag"),
        }
    }
}

#[derive(Debug, Clone)]
pub struct QuestDef {
    pub id: String,
    pub title: String,
    pub description: String,
    pub steps: Vec<QuestStep>,
}

impl QuestDef {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("title", self.title.clone().into()),
            ("description", self.description.clone().into()),
            ("steps", Json::Array(self.steps.iter().map(QuestStep::to_json).collect())),
        ])
    }

    pub fn from_json(val: &Json) -> Self {
        let get = |k: &str| val.get(k).and_then(Json::as_str).unwrap_or("").to_string();
        Self {
            id: get("id"),
            title: get("title"),
            description: get("description"),
            steps: val
                .get("steps")
                .and_then(Json::as_array)
                .map(|arr| arr.iter().map(QuestStep::from_json).collect())
                .unwrap_or_default(),
        }
    }

    pub fn find_step(&self, step_id: &str) -> Option<&QuestStep> {
        self.steps.iter().find(|s| s.id == step_id)
    }
}

#[derive(Debug, Clone, Default)]
pub struct DialogueGraph {
    /// Graph id (also the trigger-node prefix namespace).
    pub id: String,
    /// Owning NPC id from the NPC Creator (slug).
    pub npc_id: String,
    /// Owning NPC entity/trigger name, e.g. `City Guard_2`.
    pub npc_name: String,
    pub start_node: String,
    pub nodes: Vec<DialogueNode>,
    pub quests: Vec<QuestDef>,
}

/// Lowercase slug used for trigger node ids (`dlg_<id>_...`).
pub fn sanitize_id(raw: &str) -> String {
    let mut out = String::new();
    for ch in raw.trim().chars() {
        if ch.is_ascii_alphanumeric() || ch == '_' {
            out.push(ch.to_ascii_lowercase());
        } else if !out.ends_with('_') {
            out.push('_');
        }
    }
    let trimmed = out.trim_matches('_').to_string();
    if trimmed.is_empty() { "npc".to_string() } else { trimmed }
}

/// Encodes a node's text styling into the `set_dialogue` node's `op` field so
/// the runtime can read it without a format change: empty = default style,
/// otherwise `tw=<chars/sec>;color=<css>;size=<px>` (empty parts omitted).
pub fn dialogue_style_op(node: &DialogueNode) -> String {
    let mut parts: Vec<String> = Vec::new();
    if node.typewriter_speed > 0.0 {
        parts.push(format!("tw={}", trim_num(node.typewriter_speed as f64)));
    }
    let color = node.text_color.trim();
    if !color.is_empty() {
        parts.push(format!("color={color}"));
    }
    if node.font_size > 0.0 {
        parts.push(format!("size={}", trim_num(node.font_size as f64)));
    }
    parts.join(";")
}
fn trim_num(v: f64) -> String {
    if (v - v.round()).abs() < 1e-9 {
        format!("{}", v.round() as i64)
    } else {
        format!("{v}")
    }
}
impl DialogueGraph {
    pub fn find_node(&self, id: &str) -> Option<&DialogueNode> {
        self.nodes.iter().find(|n| n.id == id)
    }

    pub fn find_quest(&self, id: &str) -> Option<&QuestDef> {
        self.quests.iter().find(|q| q.id == id)
    }

    /// Prefix for every trigger node compiled from this graph.
    pub fn trigger_prefix(&self) -> String {
        format!("dlg_{}", sanitize_id(&self.id))
    }

    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.dialogue.v1".into()),
            ("id", self.id.clone().into()),
            ("npc_id", self.npc_id.clone().into()),
            ("npc_name", self.npc_name.clone().into()),
            ("start_node", self.start_node.clone().into()),
            ("nodes", Json::Array(self.nodes.iter().map(DialogueNode::to_json).collect())),
            ("quests", Json::Array(self.quests.iter().map(QuestDef::to_json).collect())),
        ])
    }

    pub fn from_json(val: &Json) -> Result<Self, String> {
        let get = |k: &str| val.get(k).and_then(Json::as_str).unwrap_or("").to_string();
        let mut g = Self {
            id: get("id"),
            npc_id: get("npc_id"),
            npc_name: get("npc_name"),
            start_node: get("start_node"),
            nodes: Vec::new(),
            quests: Vec::new(),
        };
        if let Some(arr) = val.get("nodes").and_then(Json::as_array) {
            for n in arr {
                g.nodes.push(DialogueNode::from_json(n));
            }
        }
        if let Some(arr) = val.get("quests").and_then(Json::as_array) {
            for q in arr {
                g.quests.push(QuestDef::from_json(q));
            }
        }
        Ok(g)
    }

    /// Validation issues. Entries prefixed with `warning:` are non-fatal.
    pub fn validate(&self) -> Vec<String> {
        let mut issues = Vec::new();
        if self.id.trim().is_empty() {
            issues.push("warning: dialogue graph has no id".to_string());
        }
        let mut seen: HashSet<&str> = HashSet::new();
        for n in &self.nodes {
            if n.id.trim().is_empty() {
                issues.push("error: dialogue node with empty id".to_string());
                continue;
            }
            if !seen.insert(n.id.as_str()) {
                issues.push(format!("error: duplicate dialogue node id '{}'", n.id));
            }
            if n.text.trim().is_empty() {
                issues.push(format!("warning: node '{}' has empty dialogue text", n.id));
            }
            for (i, c) in n.choices.iter().enumerate() {
                if c.text.trim().is_empty() {
                    issues.push(format!("warning: node '{}' choice {} has empty text", n.id, i + 1));
                }
                if !c.target.is_empty() && self.find_node(&c.target).is_none() {
                    issues.push(format!(
                        "error: node '{}' choice '{}' jumps to missing node '{}'",
                        n.id, c.text, c.target
                    ));
                }
                if !c.advance_quest.is_empty() {
                    match self.find_quest(&c.advance_quest) {
                        None => issues.push(format!(
                            "error: node '{}' advances unknown quest '{}'",
                            n.id, c.advance_quest
                        )),
                        Some(q) => {
                            if !c.quest_step.is_empty() && q.find_step(&c.quest_step).is_none() {
                                issues.push(format!(
                                    "error: node '{}' advances quest '{}' to missing step '{}'",
                                    n.id, c.advance_quest, c.quest_step
                                ));
                            }
                        }
                    }
                }
            }
        }
        if self.start_node.trim().is_empty() {
            issues.push("error: no start node set".to_string());
        } else if self.find_node(&self.start_node).is_none() {
            issues.push(format!("error: start node '{}' not found", self.start_node));
        }
        // Reachability (ignoring conditions).
        if self.find_node(&self.start_node).is_some() {
            let mut reachable: HashSet<String> = HashSet::new();
            let mut queue: VecDeque<String> = VecDeque::new();
            queue.push_back(self.start_node.clone());
            while let Some(id) = queue.pop_front() {
                if !reachable.insert(id.clone()) {
                    continue;
                }
                if let Some(node) = self.find_node(&id) {
                    for c in &node.choices {
                        if !c.target.is_empty() {
                            queue.push_back(c.target.clone());
                        }
                    }
                }
            }
            for n in &self.nodes {
                if !n.id.is_empty() && !reachable.contains(&n.id) {
                    issues.push(format!("warning: node '{}' is unreachable from start '{}'", n.id, self.start_node));
                }
            }
        }
        for q in &self.quests {
            let mut step_ids: HashSet<&str> = HashSet::new();
            for s in &q.steps {
                if s.id.trim().is_empty() {
                    issues.push(format!("warning: quest '{}' has a step with empty id", q.id));
                } else if !step_ids.insert(s.id.as_str()) {
                    issues.push(format!("error: quest '{}' has duplicate step id '{}'", q.id, s.id));
                }
            }
        }
        issues
    }

    pub fn has_errors(&self) -> bool {
        self.validate().iter().any(|i| i.starts_with("error:"))
    }

    /// Compiles the conversation into a `neon.triggers.v1` graph.
    ///
    /// Flow per node: `set_dialogue` (say) -> optional `condition` check ->
    /// effect nodes (`set_flag` / `add_score` / `advance_quest`) -> next
    /// node's `set_dialogue`, or a `log` end node. Gated choices get a
    /// `false` branch to a hidden-choice `log` node.
    pub fn compile_to_triggers(&self) -> TriggerGraph {
        let prefix = self.trigger_prefix();
        let npc_target = if self.npc_name.trim().is_empty() { "npc".to_string() } else { self.npc_name.clone() };
        let say_id = |node_id: &str| format!("{prefix}_{}_say", sanitize_id(node_id));
        let mut g = TriggerGraph::default();

        g.nodes.push(TriggerNode {
            id: format!("{prefix}_talk"),
            kind: "on_interact".to_string(),
            target: npc_target.clone(),
            op: "==".to_string(),
            value: String::new(),
            x: 16.0,
            y: 16.0,
        });
        if let Some(start) = self.find_node(&self.start_node) {
            g.edges.push(TriggerEdge {
                from: format!("{prefix}_talk"),
                to: say_id(&start.id),
                branch: String::new(),
            });
        }

        for node in &self.nodes {
            let nid = sanitize_id(&node.id);
            let speaker = if node.speaker.trim().is_empty() { npc_target.clone() } else { node.speaker.clone() };
            let say = say_id(&node.id);
            g.nodes.push(TriggerNode {
                id: say.clone(),
                kind: "set_dialogue".to_string(),
                target: npc_target.clone(),
                op: dialogue_style_op(node),
                value: format!("{speaker}: {}", node.text),
                x: node.x,
                y: node.y,
            });
            if !node.sound.trim().is_empty() {
                let snd = format!("{prefix}_{nid}_sound");
                g.nodes.push(TriggerNode {
                    id: snd.clone(),
                    kind: "play_sound".to_string(),
                    target: node.sound.clone(),
                    op: "==".to_string(),
                    value: String::new(),
                    x: node.x,
                    y: node.y + 24.0,
                });
                g.edges.push(TriggerEdge {
                    from: say.clone(),
                    to: snd,
                    branch: String::new(),
                });
            }

            for (i, choice) in node.choices.iter().enumerate() {
                let tag = format!("{prefix}_{nid}_c{}", i + 1);
                let mut prev = say.clone();
                let mut branch = String::new();
                let mut px = node.x + 220.0;
                let py = node.y + 30.0 + (i as f32) * 26.0;

                if !choice.condition_flag.trim().is_empty() {
                    let check_id = format!("{tag}_check");
                    g.nodes.push(TriggerNode {
                        id: check_id.clone(),
                        kind: "condition".to_string(),
                        target: choice.condition_flag.clone(),
                        op: if choice.condition_op.is_empty() { "==".to_string() } else { choice.condition_op.clone() },
                        value: if choice.condition_value.is_empty() { "true".to_string() } else { choice.condition_value.clone() },
                        x: px,
                        y: py,
                    });
                    g.edges.push(TriggerEdge { from: prev, to: check_id.clone(), branch: String::new() });
                    let hidden_id = format!("{tag}_hidden");
                    g.nodes.push(TriggerNode {
                        id: hidden_id.clone(),
                        kind: "log".to_string(),
                        target: npc_target.clone(),
                        op: "==".to_string(),
                        value: format!(
                            "Hidden choice '{}' (needs {} {} {})",
                            choice.text, choice.condition_flag, choice.condition_op, choice.condition_value
                        ),
                        x: px,
                        y: py + 52.0,
                    });
                    g.edges.push(TriggerEdge { from: check_id.clone(), to: hidden_id, branch: "false".to_string() });
                    prev = check_id;
                    branch = "true".to_string();
                    px += 200.0;
                }

                let link = |g: &mut TriggerGraph, from: &str, to: &str, branch: &str, px: &mut f32| {
                    g.edges.push(TriggerEdge { from: from.to_string(), to: to.to_string(), branch: branch.to_string() });
                    *px += 190.0;
                };

                if !choice.sound.trim().is_empty() {
                    let id = format!("{tag}_sound");
                    g.nodes.push(TriggerNode {
                        id: id.clone(),
                        kind: "play_sound".to_string(),
                        target: choice.sound.clone(),
                        op: "==".to_string(),
                        value: String::new(),
                        x: px,
                        y: py,
                    });
                    link(&mut g, &prev, &id, &branch, &mut px);
                    prev = id;
                    branch = String::new();
                }
                if !choice.set_flag.trim().is_empty() {
                    let id = format!("{tag}_setflag");
                    g.nodes.push(TriggerNode {
                        id: id.clone(),
                        kind: "set_flag".to_string(),
                        target: choice.set_flag.clone(),
                        op: "==".to_string(),
                        value: if choice.set_value.is_empty() { "true".to_string() } else { choice.set_value.clone() },
                        x: px,
                        y: py,
                    });
                    link(&mut g, &prev, &id, &branch, &mut px);
                    prev = id;
                    branch = String::new();
                }
                if choice.add_score != 0 {
                    let id = format!("{tag}_score");
                    g.nodes.push(TriggerNode {
                        id: id.clone(),
                        kind: "add_score".to_string(),
                        target: if choice.score_flag.is_empty() { "score".to_string() } else { choice.score_flag.clone() },
                        op: "==".to_string(),
                        value: choice.add_score.to_string(),
                        x: px,
                        y: py,
                    });
                    link(&mut g, &prev, &id, &branch, &mut px);
                    prev = id;
                    branch = String::new();
                }
                if !choice.advance_quest.trim().is_empty() {
                    let id = format!("{tag}_quest");
                    let step_title = self
                        .find_quest(&choice.advance_quest)
                        .and_then(|q| q.find_step(&choice.quest_step))
                        .map(|s| s.title.clone())
                        .unwrap_or_else(|| choice.quest_step.clone());
                    g.nodes.push(TriggerNode {
                        id: id.clone(),
                        kind: "advance_quest".to_string(),
                        target: choice.advance_quest.clone(),
                        op: "==".to_string(),
                        value: step_title,
                        x: px,
                        y: py,
                    });
                    link(&mut g, &prev, &id, &branch, &mut px);
                    prev = id;
                    branch = String::new();
                }

                if !choice.target.trim().is_empty() && self.find_node(&choice.target).is_some() {
                    g.edges.push(TriggerEdge {
                        from: prev,
                        to: say_id(&choice.target),
                        branch,
                    });
                } else {
                    let end_id = format!("{tag}_end");
                    g.nodes.push(TriggerNode {
                        id: end_id.clone(),
                        kind: "log".to_string(),
                        target: npc_target.clone(),
                        op: "==".to_string(),
                        value: "End conversation".to_string(),
                        x: px,
                        y: py,
                    });
                    g.edges.push(TriggerEdge { from: prev, to: end_id, branch });
                }
            }
        }
        g
    }

    /// Starter conversations keyed by NPC role/preset (`merchant`, `guard`, `quest_giver`).
    pub fn preset(name: &str) -> Self {
        match name {
            "merchant" => Self {
                id: "merchant".to_string(),
                npc_id: "merchant".to_string(),
                npc_name: "Merchant Bram".to_string(),
                start_node: "greeting".to_string(),
                nodes: vec![
                    DialogueNode {
                        id: "greeting".to_string(),
                        speaker: String::new(),
                        sound: String::new(),
                        typewriter_speed: 0.0,
                        text_color: String::new(),
                        font_size: 0.0,
                        text: "Welcome to Bram's Goods! What catches your eye?".to_string(),
                        x: 24.0,
                        y: 40.0,
                        choices: vec![
                            DialogueChoice {
                                text: "Buy a potion (50 gold)".to_string(),
                                target: "bought".to_string(),
                                condition_flag: "gold".to_string(),
                                condition_op: ">=".to_string(),
                                condition_value: "50".to_string(),
                                set_flag: "has_potion".to_string(),
                                set_value: "true".to_string(),
                                add_score: -50,
                                score_flag: "gold".to_string(),
                                ..DialogueChoice::default()
                            },
                            DialogueChoice::new("Got any work?", "work"),
                            DialogueChoice::new("Just browsing", "bye"),
                        ],
                    },
                    DialogueNode {
                        id: "bought".to_string(),
                        speaker: String::new(),
                        sound: String::new(),
                        typewriter_speed: 0.0,
                        text_color: String::new(),
                        font_size: 0.0,
                        text: "One potion, coming up. Drink it when you're hurt!".to_string(),
                        x: 320.0,
                        y: 24.0,
                        choices: vec![DialogueChoice::new("Thanks, bye", "")],
                    },
                    DialogueNode {
                        id: "work".to_string(),
                        speaker: String::new(),
                        sound: String::new(),
                        typewriter_speed: 0.0,
                        text_color: String::new(),
                        font_size: 0.0,
                        text: "Rats in my cellar, bold as brass! Clear them out and bring me a rat tail — I'll pay 120 gold.".to_string(),
                        x: 320.0,
                        y: 150.0,
                        choices: vec![
                            DialogueChoice {
                                text: "I'll clear them out".to_string(),
                                target: "accepted".to_string(),
                                set_flag: "quest_rat_cellar".to_string(),
                                set_value: "active".to_string(),
                                advance_quest: "rat_cellar".to_string(),
                                quest_step: "accepted".to_string(),
                                ..DialogueChoice::default()
                            },
                            DialogueChoice::new("Maybe later", "bye"),
                        ],
                    },
                    DialogueNode {
                        id: "accepted".to_string(),
                        speaker: String::new(),
                        sound: String::new(),
                        typewriter_speed: 0.0,
                        text_color: String::new(),
                        font_size: 0.0,
                        text: "Cellar's down the trapdoor. Mind the barrels!".to_string(),
                        x: 560.0,
                        y: 150.0,
                        choices: vec![
                            DialogueChoice {
                                text: "I have a rat tail".to_string(),
                                target: "reward".to_string(),
                                condition_flag: "has_rat_tail".to_string(),
                                condition_op: "==".to_string(),
                                condition_value: "true".to_string(),
                                set_flag: "quest_rat_cellar".to_string(),
                                set_value: "done".to_string(),
                                add_score: 120,
                                score_flag: "gold".to_string(),
                                advance_quest: "rat_cellar".to_string(),
                                quest_step: "complete".to_string(),
                                ..DialogueChoice::default()
                            },
                            DialogueChoice::new("On it", ""),
                        ],
                    },
                    DialogueNode {
                        id: "reward".to_string(),
                        speaker: String::new(),
                        sound: String::new(),
                        typewriter_speed: 0.0,
                        text_color: String::new(),
                        font_size: 0.0,
                        text: "Ha! One tail, as promised. 120 gold — pleasure doing business.".to_string(),
                        x: 800.0,
                        y: 150.0,
                        choices: vec![DialogueChoice::new("Pleasure doing business", "")],
                    },
                    DialogueNode {
                        id: "bye".to_string(),
                        speaker: String::new(),
                        sound: String::new(),
                        typewriter_speed: 0.0,
                        text_color: String::new(),
                        font_size: 0.0,
                        text: "Safe travels, friend.".to_string(),
                        x: 320.0,
                        y: 280.0,
                        choices: vec![DialogueChoice::new("Farewell", "")],
                    },
                ],
                quests: vec![QuestDef {
                    id: "rat_cellar".to_string(),
                    title: "Rat Cellar".to_string(),
                    description: "Clear Bram's cellar of rats and bring back a rat tail.".to_string(),
                    steps: vec![
                        QuestStep {
                            id: "accepted".to_string(),
                            title: "Clear the cellar".to_string(),
                            objective: "Defeat the cellar rats and take a rat tail".to_string(),
                            complete_flag: String::new(),
                        },
                        QuestStep {
                            id: "complete".to_string(),
                            title: "Return to Bram".to_string(),
                            objective: "Give Bram the rat tail".to_string(),
                            complete_flag: "quest_rat_cellar_done".to_string(),
                        },
                    ],
                }],
            },
            "guard" => Self {
                id: "guard".to_string(),
                npc_id: "guard".to_string(),
                npc_name: "City Guard".to_string(),
                start_node: "greeting".to_string(),
                nodes: vec![
                    DialogueNode {
                        id: "greeting".to_string(),
                        speaker: String::new(),
                        sound: String::new(),
                        typewriter_speed: 0.0,
                        text_color: String::new(),
                        font_size: 0.0,
                        text: "Halt! State your business at the gate.".to_string(),
                        x: 24.0,
                        y: 40.0,
                        choices: vec![
                            DialogueChoice {
                                text: "Show travel pass".to_string(),
                                target: "pass_ok".to_string(),
                                condition_flag: "has_pass".to_string(),
                                condition_op: "==".to_string(),
                                condition_value: "true".to_string(),
                                set_flag: "guard_passed".to_string(),
                                set_value: "true".to_string(),
                                ..DialogueChoice::default()
                            },
                            DialogueChoice::new("I lost my pass…", "lost"),
                            DialogueChoice::new("Never mind", ""),
                        ],
                    },
                    DialogueNode {
                        id: "pass_ok".to_string(),
                        speaker: String::new(),
                        sound: String::new(),
                        typewriter_speed: 0.0,
                        text_color: String::new(),
                        font_size: 0.0,
                        text: "Pass checks out. Move along, traveler.".to_string(),
                        x: 320.0,
                        y: 24.0,
                        choices: vec![DialogueChoice::new("Thank you", "")],
                    },
                    DialogueNode {
                        id: "lost".to_string(),
                        speaker: String::new(),
                        sound: String::new(),
                        typewriter_speed: 0.0,
                        text_color: String::new(),
                        font_size: 0.0,
                        text: "No pass, no entry. That's the rule — unless your purse speaks first. 100 gold.".to_string(),
                        x: 320.0,
                        y: 170.0,
                        choices: vec![
                            DialogueChoice {
                                text: "Slip him 100 gold".to_string(),
                                target: "bribed".to_string(),
                                condition_flag: "gold".to_string(),
                                condition_op: ">=".to_string(),
                                condition_value: "100".to_string(),
                                set_flag: "guard_bribed".to_string(),
                                set_value: "true".to_string(),
                                add_score: -100,
                                score_flag: "gold".to_string(),
                                ..DialogueChoice::default()
                            },
                            DialogueChoice::new("I'll come back with a pass", ""),
                        ],
                    },
                    DialogueNode {
                        id: "bribed".to_string(),
                        speaker: String::new(),
                        sound: String::new(),
                        typewriter_speed: 0.0,
                        text_color: String::new(),
                        font_size: 0.0,
                        text: "…You didn't see anything. Go on, quickly.".to_string(),
                        x: 580.0,
                        y: 170.0,
                        choices: vec![DialogueChoice::new("Understood", "")],
                    },
                ],
                quests: Vec::new(),
            },
            _ => Self {
                id: "quest_giver".to_string(),
                npc_id: "elder".to_string(),
                npc_name: "Elder Mira".to_string(),
                start_node: "greeting".to_string(),
                nodes: vec![
                    DialogueNode {
                        id: "greeting".to_string(),
                        speaker: String::new(),
                        sound: String::new(),
                        typewriter_speed: 0.0,
                        text_color: String::new(),
                        font_size: 0.0,
                        text: "The signal tower has gone dark, child. Will you investigate?".to_string(),
                        x: 24.0,
                        y: 40.0,
                        choices: vec![
                            DialogueChoice {
                                text: "Tell me about the tower".to_string(),
                                target: "lore".to_string(),
                                ..DialogueChoice::default()
                            },
                            DialogueChoice {
                                text: "I'll investigate the tower".to_string(),
                                target: "accepted".to_string(),
                                set_flag: "quest_main".to_string(),
                                set_value: "active".to_string(),
                                advance_quest: "main_quest".to_string(),
                                quest_step: "investigate".to_string(),
                                ..DialogueChoice::default()
                            },
                        ],
                    },
                    DialogueNode {
                        id: "lore".to_string(),
                        speaker: String::new(),
                        sound: String::new(),
                        typewriter_speed: 0.0,
                        text_color: String::new(),
                        font_size: 0.0,
                        text: "It warned the valley for a hundred years. Three nights dark… something is wrong up there.".to_string(),
                        x: 320.0,
                        y: 24.0,
                        choices: vec![DialogueChoice::new("I'll investigate the tower", "accepted")],
                    },
                    DialogueNode {
                        id: "accepted".to_string(),
                        speaker: String::new(),
                        sound: String::new(),
                        typewriter_speed: 0.0,
                        text_color: String::new(),
                        font_size: 0.0,
                        text: "Head north past the broken bridge. Come back and tell me what you find.".to_string(),
                        x: 320.0,
                        y: 170.0,
                        choices: vec![
                            DialogueChoice {
                                text: "I found the signal tower (quest active)".to_string(),
                                target: "complete".to_string(),
                                condition_flag: "quest_main".to_string(),
                                condition_op: "==".to_string(),
                                condition_value: "active".to_string(),
                                set_flag: "quest_main".to_string(),
                                set_value: "done".to_string(),
                                add_score: 200,
                                score_flag: "score".to_string(),
                                advance_quest: "main_quest".to_string(),
                                quest_step: "complete".to_string(),
                                ..DialogueChoice::default()
                            },
                            DialogueChoice::new("I will, Elder", ""),
                        ],
                    },
                    DialogueNode {
                        id: "complete".to_string(),
                        speaker: String::new(),
                        sound: String::new(),
                        typewriter_speed: 0.0,
                        text_color: String::new(),
                        font_size: 0.0,
                        text: "Then the valley owes you its light again. Take this reward — you've earned it.".to_string(),
                        x: 580.0,
                        y: 170.0,
                        choices: vec![DialogueChoice::new("Thank you, Elder", "")],
                    },
                ],
                quests: vec![QuestDef {
                    id: "main_quest".to_string(),
                    title: "The Dark Tower".to_string(),
                    description: "Investigate the signal tower north of the valley.".to_string(),
                    steps: vec![
                        QuestStep {
                            id: "investigate".to_string(),
                            title: "Investigate the tower".to_string(),
                            objective: "Reach the signal tower and find out why it went dark".to_string(),
                            complete_flag: String::new(),
                        },
                        QuestStep {
                            id: "complete".to_string(),
                            title: "Report to Elder Mira".to_string(),
                            objective: "Return to Elder Mira with your findings".to_string(),
                            complete_flag: "quest_main_done".to_string(),
                        },
                    ],
                }],
            },
        }
    }
}

/// Outcome of picking one choice during simulation/play.
#[derive(Debug, Clone)]
pub struct ChooseOutcome {
    /// Next node id, or `None` when the conversation ends.
    pub next_node: Option<String>,
    pub log: Vec<String>,
    pub flags: HashMap<String, String>,
}

/// Applies choice `choice_index` of `node_id` to `flags` (mutated in place).
pub fn apply_choice(
    graph: &DialogueGraph,
    node_id: &str,
    choice_index: usize,
    flags: &mut HashMap<String, String>,
) -> Result<ChooseOutcome, String> {
    let node = graph
        .find_node(node_id)
        .ok_or_else(|| format!("dialogue node '{node_id}' not found"))?;
    let choice = node
        .choices
        .get(choice_index)
        .ok_or_else(|| format!("node '{node_id}' has no choice #{choice_index}"))?;
    if !choice.is_available(flags) {
        return Err(format!(
            "choice '{}' is unavailable (needs {} {} {})",
            choice.text,
            choice.condition_flag,
            if choice.condition_op.is_empty() { "==" } else { &choice.condition_op },
            if choice.condition_value.is_empty() { "true" } else { &choice.condition_value }
        ));
    }
    let mut log = vec![format!("PLAYER: {}", choice.text)];
    if !choice.sound.trim().is_empty() {
        log.push(format!("play sound {}", choice.sound));
    }
    if !choice.set_flag.trim().is_empty() {
        let v = if choice.set_value.is_empty() { "true".to_string() } else { choice.set_value.clone() };
        flags.insert(choice.set_flag.clone(), v.clone());
        log.push(format!("set {} = {}", choice.set_flag, v));
    }
    if choice.add_score != 0 {
        let key = if choice.score_flag.trim().is_empty() { "score".to_string() } else { choice.score_flag.clone() };
        let cur: i64 = flags.get(&key).and_then(|s| s.trim().parse::<i64>().ok()).unwrap_or(0);
        let next = cur + choice.add_score as i64;
        flags.insert(key.clone(), next.to_string());
        log.push(format!("{} {} {:+}", key, cur, choice.add_score));
    }
    if !choice.advance_quest.trim().is_empty() {
        let step_label = if choice.quest_step.is_empty() { "(next stage)".to_string() } else { choice.quest_step.clone() };
        log.push(format!("quest {} -> {}", choice.advance_quest, step_label));
        if let Some(step) = graph
            .find_quest(&choice.advance_quest)
            .and_then(|q| q.find_step(&choice.quest_step))
        {
            if !step.complete_flag.trim().is_empty() {
                flags.insert(step.complete_flag.clone(), "true".to_string());
                log.push(format!("set {} = true", step.complete_flag));
            }
        }
    }
    let next_node = if choice.target.trim().is_empty() {
        log.push("END conversation".to_string());
        None
    } else {
        Some(choice.target.clone())
    };
    Ok(ChooseOutcome {
        next_node,
        log,
        flags: flags.clone(),
    })
}

/// Flags map -> JSON object (string values).
pub fn flags_to_json(flags: &HashMap<String, String>) -> Json {
    let mut out = Json::object();
    let mut keys: Vec<&String> = flags.keys().collect();
    keys.sort();
    for k in keys {
        out.set(k, flags[k].clone().into());
    }
    out
}

/// JSON object -> flags map (values via display string).
pub fn flags_from_json(val: &Json) -> HashMap<String, String> {
    let mut flags = HashMap::new();
    if let Some(entries) = val.as_object() {
        for (k, v) in entries {
            flags.insert(k.clone(), v.to_display_string());
        }
    }
    flags
}

#[cfg(test)]
mod tests {
    use super::*;

    fn flags(pairs: &[(&str, &str)]) -> HashMap<String, String> {
        pairs.iter().map(|(k, v)| (k.to_string(), v.to_string())).collect()
    }

    #[test]
    fn merchant_preset_validates_and_roundtrips() {
        let g = DialogueGraph::preset("merchant");
        assert!(g.validate().is_empty(), "issues: {:?}", g.validate());
        let parsed = DialogueGraph::from_json(&g.to_json()).unwrap();
        assert_eq!(parsed.nodes.len(), g.nodes.len());
        assert_eq!(parsed.quests.len(), 1);
        assert_eq!(parsed.start_node, "greeting");
    }

    #[test]
    fn compiles_to_triggers_with_condition_branches() {
        let g = DialogueGraph::preset("merchant");
        let t = g.compile_to_triggers();
        // Entry interact node + say nodes exist.
        assert!(t.nodes.iter().any(|n| n.id == "dlg_merchant_talk" && n.kind == "on_interact"));
        assert!(t.nodes.iter().any(|n| n.kind == "set_dialogue" && n.value.contains("Welcome to Bram")));
        // Gold condition with true/false branches.
        let check = t.nodes.iter().find(|n| n.kind == "condition" && n.target == "gold").expect("gold check");
        assert_eq!(check.op, ">=");
        assert!(t.edges.iter().any(|e| e.from == check.id && e.branch == "true"));
        assert!(t.edges.iter().any(|e| e.from == check.id && e.branch == "false"));
        // Effects: set_flag has_potion, add_score gold -50, advance_quest rat_cellar.
        assert!(t.nodes.iter().any(|n| n.kind == "set_flag" && n.target == "has_potion"));
        assert!(t.nodes.iter().any(|n| n.kind == "add_score" && n.target == "gold" && n.value == "-50"));
        assert!(t.nodes.iter().any(|n| n.kind == "advance_quest" && n.target == "rat_cellar"));
        // Compiled graph survives trigger JSON roundtrip.
        let parsed = TriggerGraph::from_json(&t.to_json()).unwrap();
        assert_eq!(parsed.nodes.len(), t.nodes.len());
    }

    #[test]
    fn simulating_buy_choice_applies_effects_and_quest() {
        let g = DialogueGraph::preset("merchant");
        let mut f = flags(&[("gold", "120")]);
        let out = apply_choice(&g, "greeting", 0, &mut f).unwrap();
        assert_eq!(out.next_node.as_deref(), Some("bought"));
        assert_eq!(f.get("gold").map(|s| s.as_str()), Some("70"));
        assert_eq!(f.get("has_potion").map(|s| s.as_str()), Some("true"));

        // Broke players cannot pick the gated choice.
        let mut poor = flags(&[("gold", "10")]);
        assert!(apply_choice(&g, "greeting", 0, &mut poor).is_err());

        // Accept quest -> advance_quest + flag; then reward path completes quest.
        let mut f2 = flags(&[("gold", "0")]);
        let o = apply_choice(&g, "work", 0, &mut f2).unwrap();
        assert_eq!(o.next_node.as_deref(), Some("accepted"));
        assert_eq!(f2.get("quest_rat_cellar").map(|s| s.as_str()), Some("active"));
        f2.insert("has_rat_tail".to_string(), "true".to_string());
        let o2 = apply_choice(&g, "accepted", 0, &mut f2).unwrap();
        assert_eq!(o2.next_node.as_deref(), Some("reward"));
        assert_eq!(f2.get("gold").map(|s| s.as_str()), Some("120"));
        assert_eq!(f2.get("quest_rat_cellar_done").map(|s| s.as_str()), Some("true"));
    }

    #[test]
    fn validation_catches_missing_targets_and_unreachable_nodes() {
        let mut g = DialogueGraph::preset("guard");
        g.nodes[0].choices[1].target = "nowhere".to_string();
        g.nodes.push(DialogueNode {
            id: "orphan".to_string(),
            speaker: String::new(),
                        sound: String::new(),
                        typewriter_speed: 0.0,
                        text_color: String::new(),
                        font_size: 0.0,
            text: "Nobody reaches me.".to_string(),
            choices: vec![],
            x: 0.0,
            y: 0.0,
        });
        let issues = g.validate();
        assert!(issues.iter().any(|i| i.contains("missing node 'nowhere'")), "{issues:?}");
        assert!(issues.iter().any(|i| i.contains("unreachable")), "{issues:?}");
        assert!(g.has_errors());
    }

    #[test]
    fn numeric_and_string_conditions() {
        assert!(eval_compare("120", ">=", "50"));
        assert!(!eval_compare("10", ">=", "50"));
        assert!(eval_compare("true", "==", "true"));
        assert!(!eval_compare("false", "==", "true"));
        assert!(eval_compare("active", "!=", "done"));
    }
    #[test]
    fn sounds_and_text_style_roundtrip_and_compile() {
        let mut g = DialogueGraph::preset("merchant");
        g.nodes[0].sound = "assets/sounds/hello.wav".to_string();
        g.nodes[0].typewriter_speed = 45.0;
        g.nodes[0].text_color = "#ffd166".to_string();
        g.nodes[0].font_size = 22.0;
        g.nodes[0].choices[0].sound = "assets/sounds/coin.wav".to_string();
        // JSON round-trip keeps sound + styling.
        let parsed = DialogueGraph::from_json(&g.to_json()).unwrap();
        assert_eq!(parsed.nodes[0].sound, "assets/sounds/hello.wav");
        assert_eq!(parsed.nodes[0].typewriter_speed, 45.0);
        assert_eq!(parsed.nodes[0].text_color, "#ffd166");
        assert_eq!(parsed.nodes[0].font_size, 22.0);
        assert_eq!(parsed.nodes[0].choices[0].sound, "assets/sounds/coin.wav");
        // Compile emits play_sound nodes and encodes style in the say op.
        let t = g.compile_to_triggers();
        let snd = t.nodes.iter().find(|n| n.id == "dlg_merchant_greeting_sound").expect("node sound node");
        assert_eq!(snd.kind, "play_sound");
        assert_eq!(snd.target, "assets/sounds/hello.wav");
        let csnd = t.nodes.iter().find(|n| n.id == "dlg_merchant_greeting_c1_sound").expect("choice sound node");
        assert_eq!(csnd.kind, "play_sound");
        assert_eq!(csnd.target, "assets/sounds/coin.wav");
        let say = t.nodes.iter().find(|n| n.id == "dlg_merchant_greeting_say").expect("say node");
        assert_eq!(say.op, "tw=45;color=#ffd166;size=22");
        // Simulation logs the choice sound.
        let mut f = flags(&[("gold", "120")]);
        let out = apply_choice(&g, "greeting", 0, &mut f).unwrap();
        assert!(out.log.iter().any(|l| l.contains("assets/sounds/coin.wav")), "{:?}", out.log);
        // Compiled graph still validates + round-trips.
        assert!(TriggerGraph::from_json(&t.to_json()).is_ok());
    }
    #[test]
    fn old_dialogue_json_without_sound_fields_still_loads() {
        let old = r#"{"format":"neon.dialogue.v1","id":"old","npc_id":"old","npc_name":"Old NPC","start_node":"hi","nodes":[{"id":"hi","speaker":"","text":"Hello.","x":0,"y":0,"choices":[{"text":"Bye","target":"","condition_op":"==","add_score":0}]}],"quests":[]}"#;
        let parsed = DialogueGraph::from_json(&Json::parse(old).unwrap()).unwrap();
        assert_eq!(parsed.nodes[0].sound, "");
        assert_eq!(parsed.nodes[0].typewriter_speed, 0.0);
        assert_eq!(parsed.nodes[0].choices[0].sound, "");
        let t = parsed.compile_to_triggers();
        assert!(!t.nodes.iter().any(|n| n.kind == "play_sound"));
        let say = t.nodes.iter().find(|n| n.kind == "set_dialogue").unwrap();
        assert_eq!(say.op, "");
    }
}
