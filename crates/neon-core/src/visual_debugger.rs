//! Visual Debugger with Breakpoints — a steppable debug session over the
//! TriggerGraph (and, through it, dialogue + quest logic compiled with
//! [`crate::dialogue::DialogueGraph::compile_to_triggers`]).
//!
//! `start` seeds the same BFS queue as `TriggerGraph::simulate` and pauses
//! before the first node. `step` executes exactly one node; `continue_run`
//! runs to the next breakpoint or the end. While paused, variables can be
//! inspected (sorted snapshot + watch list) and edited — the next condition
//! re-evaluates against the edited value, so no debug-print logs are needed.
//! Combat is covered by [`combat_snapshot`], which reuses the Combat
//! Designer's `simulate` sheet for the current fighter/HP/flags.

use crate::combat::CombatConfig;
use crate::dialogue::{eval_compare, flags_to_json};
use crate::tools::TriggerGraph;
use crate::Json;
use std::collections::{HashMap, HashSet, VecDeque};

#[derive(Debug, Clone)]
pub struct DebugBreakpoint {
    pub node_id: String,
    pub enabled: bool,
    pub hit_count: u64,
    /// Optional watch-style condition, e.g. `gold >= 50` (empty = always hit).
    pub condition: String,
}

impl DebugBreakpoint {
    pub fn new(node_id: &str) -> Self {
        Self {
            node_id: node_id.to_string(),
            enabled: true,
            hit_count: 0,
            condition: String::new(),
        }
    }

    pub fn to_json(&self) -> Json {
        Json::obj([
            ("node_id", self.node_id.clone().into()),
            ("enabled", Json::Bool(self.enabled)),
            ("hit_count", Json::number(self.hit_count as f64)),
            ("condition", self.condition.clone().into()),
        ])
    }
}

/// One paused/finished report from the session. Mirrors the C++ `DebugStep`.
#[derive(Debug, Clone)]
pub struct DebugStep {
    pub paused: bool,
    pub finished: bool,
    pub at_breakpoint: bool,
    pub node_id: String,
    pub kind: String,
    /// `true`/`false` when a condition just executed, else empty.
    pub branch: String,
    /// Actions emitted by the last executed node: `{action,target,value}`.
    pub actions: Vec<Json>,
    pub steps_executed: usize,
    pub cycle_guard_hit: bool,
}

#[derive(Debug, Clone)]
pub struct DebugSession {
    graph: TriggerGraph,
    flags: HashMap<String, String>,
    queue: VecDeque<String>,
    breakpoints: Vec<DebugBreakpoint>,
    watches: Vec<String>,
    executed: Vec<String>,
    steps: usize,
    max_steps: usize,
    current_node: String,
    finished: bool,
    cycle_guard_hit: bool,
}

fn parse_number(s: &str) -> Option<f64> {
    let t = s.trim();
    if t.is_empty() {
        return None;
    }
    t.parse::<f64>().ok().filter(|v| v.is_finite())
}

fn format_number(v: f64) -> String {
    if (v - v.round()).abs() < 1e-9 {
        format!("{}", v.round() as i64)
    } else {
        format!("{v}")
    }
}

impl DebugSession {
    /// Start a paused run. `flags` becomes the live variable store.
    pub fn start(
        graph: TriggerGraph,
        event_kind: &str,
        target: &str,
        flags: HashMap<String, String>,
        max_steps: usize,
    ) -> Result<Self, String> {
        let queue: VecDeque<String> = graph
            .nodes
            .iter()
            .filter(|n| {
                n.kind == event_kind
                    && (n.target.is_empty() || n.target == "*" || n.target == target)
            })
            .map(|n| n.id.clone())
            .collect();
        if queue.is_empty() {
            return Err(format!("no trigger node matches {event_kind}({target})"));
        }
        let current_node = queue.front().cloned().unwrap_or_default();
        Ok(Self {
            graph,
            flags,
            queue,
            breakpoints: Vec::new(),
            watches: Vec::new(),
            executed: Vec::new(),
            steps: 0,
            max_steps: max_steps.max(1),
            current_node,
            finished: false,
            cycle_guard_hit: false,
        })
    }

    pub fn set_breakpoint(&mut self, node_id: &str, enabled: bool, condition: &str) -> bool {
        if !self.graph.nodes.iter().any(|n| n.id == node_id) {
            return false;
        }
        if let Some(bp) = self.breakpoints.iter_mut().find(|b| b.node_id == node_id) {
            bp.enabled = enabled;
            bp.condition = condition.to_string();
            return true;
        }
        let mut bp = DebugBreakpoint::new(node_id);
        bp.enabled = enabled;
        bp.condition = condition.to_string();
        self.breakpoints.push(bp);
        true
    }

    pub fn remove_breakpoint(&mut self, node_id: &str) -> bool {
        let before = self.breakpoints.len();
        self.breakpoints.retain(|b| b.node_id != node_id);
        self.breakpoints.len() != before
    }

    pub fn has_breakpoint(&self, node_id: &str) -> bool {
        self.breakpoints
            .iter()
            .any(|b| b.node_id == node_id && b.enabled)
    }

    pub fn breakpoints(&self) -> &[DebugBreakpoint] {
        &self.breakpoints
    }

    pub fn add_watch(&mut self, key: &str) {
        if !self.watches.iter().any(|w| w == key) {
            self.watches.push(key.to_string());
        }
    }

    pub fn remove_watch(&mut self, key: &str) {
        self.watches.retain(|w| w != key);
    }

    pub fn watches(&self) -> &[String] {
        &self.watches
    }

    /// Edit a variable while paused (value is stored as a literal string,
    /// exactly like an engine blackboard entry).
    pub fn set_variable(&mut self, key: &str, value: &str) -> bool {
        if key.trim().is_empty() {
            return false;
        }
        self.flags.insert(key.to_string(), value.to_string());
        true
    }

    /// Sorted snapshot of every variable (flags/gold/NPC state).
    pub fn snapshot(&self) -> Vec<(String, String)> {
        let mut keys: Vec<&String> = self.flags.keys().collect();
        keys.sort();
        keys.into_iter()
            .map(|k| (k.clone(), self.flags[k].clone()))
            .collect()
    }

    pub fn watch_snapshot(&self) -> Vec<(String, String)> {
        self.watches
            .iter()
            .map(|k| {
                (
                    k.clone(),
                    self.flags.get(k).cloned().unwrap_or_else(|| "(unset)".to_string()),
                )
            })
            .collect()
    }

    pub fn flags(&self) -> &HashMap<String, String> {
        &self.flags
    }

    pub fn current_node(&self) -> &str {
        &self.current_node
    }

    pub fn executed_nodes(&self) -> &[String] {
        &self.executed
    }

    pub fn finished(&self) -> bool {
        self.finished
    }

    fn eval_condition(&self, target: &str, op: &str, value: &str) -> bool {
        let cur = self.flags.get(target).cloned().unwrap_or_else(|| "false".to_string());
        let expect = if value.is_empty() { "true" } else { value };
        eval_compare(&cur, op, expect)
    }

    fn eval_watch(&self, condition: &str) -> bool {
        let parts: Vec<&str> = condition.split_whitespace().collect();
        if parts.len() < 2 {
            return false;
        }
        let expect = if parts.len() > 2 { parts[2] } else { "true" };
        self.eval_condition(parts[0], parts[1], expect)
    }

    fn breakpoint_peek(&self, node_id: &str) -> bool {
        self.breakpoints.iter().any(|bp| {
            bp.enabled
                && bp.node_id == node_id
                && (bp.condition.trim().is_empty() || self.eval_watch(&bp.condition))
        })
    }

    fn breakpoint_hit(&mut self, node_id: &str) -> bool {
        let mut hit = false;
        let conditions: Vec<(usize, String)> = self
            .breakpoints
            .iter()
            .enumerate()
            .filter(|(_, bp)| bp.enabled && bp.node_id == node_id)
            .map(|(i, bp)| (i, bp.condition.clone()))
            .collect();
        let mut hit_indices: Vec<usize> = Vec::new();
        for (i, condition) in &conditions {
            if condition.trim().is_empty() || self.eval_watch(condition) {
                hit = true;
                hit_indices.push(*i);
            }
        }
        for i in hit_indices {
            self.breakpoints[i].hit_count += 1;
        }
        hit
    }

    fn kind_of(&self, node_id: &str) -> String {
        self.graph
            .nodes
            .iter()
            .find(|n| n.id == node_id)
            .map(|n| n.kind.clone())
            .unwrap_or_default()
    }

    fn make_step(
        &self,
        node_id: &str,
        branch: &str,
        actions: Vec<Json>,
        at_breakpoint: bool,
    ) -> DebugStep {
        DebugStep {
            paused: !self.finished,
            finished: self.finished,
            at_breakpoint,
            node_id: node_id.to_string(),
            kind: self.kind_of(node_id),
            branch: branch.to_string(),
            actions,
            steps_executed: self.steps,
            cycle_guard_hit: self.cycle_guard_hit,
        }
    }

    /// Execute one node (the same semantics as the C++ engine / `simulate`).
    fn execute_one(&mut self, id: &str) -> (String, Vec<Json>) {
        let Some(node) = self.graph.nodes.iter().find(|n| n.id == id).cloned() else {
            return (String::new(), Vec::new());
        };
        let mut branch = String::new();
        let mut actions = Vec::new();
        let emit = |actions: &mut Vec<Json>, action: &str, target: &str, value: &str| {
            actions.push(Json::obj([
                ("action", action.to_string().into()),
                ("target", target.to_string().into()),
                ("value", value.to_string().into()),
            ]));
        };
        match node.kind.as_str() {
            "condition" => {
                branch = if self.eval_condition(&node.target, &node.op, &node.value) {
                    "true".to_string()
                } else {
                    "false".to_string()
                };
            }
            "set_flag" => {
                let v = if node.value.is_empty() { "true" } else { node.value.as_str() };
                self.flags.insert(node.target.clone(), v.to_string());
                emit(&mut actions, "set_flag", &node.target, v);
            }
            "add_score" => {
                let delta = parse_number(&node.value).unwrap_or(1.0);
                let key = if node.target.is_empty() { "score".to_string() } else { node.target.clone() };
                let cur = self
                    .flags
                    .get(&key)
                    .and_then(|s| parse_number(s))
                    .unwrap_or(0.0);
                let next = cur + delta;
                self.flags.insert(key.clone(), format_number(next));
                emit(&mut actions, "add_score", &key, &format_number(next));
            }
            "open_door" => {
                self.flags.insert(format!("{}.open", node.target), "true".to_string());
                emit(&mut actions, "open_door", &node.target, &node.value);
            }
            "advance_quest" => {
                let key = if node.target.is_empty() {
                    "quest_stage".to_string()
                } else {
                    node.target.clone()
                };
                let cur = self
                    .flags
                    .get(&key)
                    .and_then(|s| parse_number(s))
                    .unwrap_or(0.0);
                let next = cur + 1.0;
                self.flags.insert(key.clone(), format_number(next));
                let shown = if node.value.is_empty() {
                    format_number(next)
                } else {
                    node.value.clone()
                };
                emit(&mut actions, "advance_quest", &key, &shown);
            }
            "on_interact" | "on_pickup" | "on_enter" | "on_exit" | "on_timer" | "on_quest_event" => {}
            "spawn_prefab" => emit(&mut actions, "spawn_prefab", &node.target, &node.value),
            "play_sound" => emit(&mut actions, "play_sound", &node.target, &node.value),
            "set_dialogue" => emit(&mut actions, "set_dialogue", &node.target, &node.value),
            "log" => emit(&mut actions, "log", &node.target, &node.value),
            _ => emit(&mut actions, &node.kind, &node.target, &node.value),
        }
        (branch, actions)
    }

    fn advance(&mut self, stop_at_breakpoints: bool, single_step: bool) -> DebugStep {
        if self.finished {
            let mut s = self.make_step(&self.current_node.clone(), "", Vec::new(), false);
            s.paused = false;
            s.finished = true;
            return s;
        }
        let mut last_actions: Vec<Json> = Vec::new();
        let mut last_branch = String::new();
        let mut last_node = self.current_node.clone();
        // Resuming from a pause: the queue front is the node we are already
        // stopped on — execute it rather than re-pausing on its breakpoint.
        let mut skip_first = true;
        while let Some(id) = self.queue.front().cloned() {
            if self.steps >= self.max_steps {
                self.cycle_guard_hit = true;
                self.finished = true;
                break;
            }
            if stop_at_breakpoints && !skip_first && self.breakpoint_peek(&id) {
                self.breakpoint_hit(&id);
                self.current_node = id.clone();
                return self.make_step(&id, &last_branch, last_actions, true);
            }
            skip_first = false;
            self.queue.pop_front();
            self.steps += 1;
            last_node = id.clone();
            if !self.graph.nodes.iter().any(|n| n.id == id) {
                continue;
            }
            self.executed.push(id.clone());
            let (branch, actions) = self.execute_one(&id);
            last_branch = branch.clone();
            last_actions = actions;
            for e in &self.graph.edges {
                if e.from != id {
                    continue;
                }
                if !branch.is_empty() && !e.branch.is_empty() && e.branch != branch {
                    continue;
                }
                self.queue.push_back(e.to.clone());
            }
            if single_step {
                if self.queue.is_empty() {
                    self.finished = true;
                    self.current_node = id.clone();
                    let mut s = self.make_step(&id, &last_branch, last_actions, false);
                    s.paused = false;
                    s.finished = true;
                    return s;
                }
                let next = self.queue.front().cloned().unwrap_or_default();
                self.current_node = next.clone();
                let at_bp = self.breakpoint_peek(&next);
                return self.make_step(&next, &last_branch, last_actions, at_bp);
            }
        }
        self.finished = true;
        self.current_node = last_node.clone();
        let mut s = self.make_step(&last_node, &last_branch, last_actions, false);
        s.paused = false;
        s.finished = true;
        s
    }

    /// Execute exactly one node, then pause before the next.
    pub fn step(&mut self) -> DebugStep {
        self.advance(false, true)
    }

    /// Run until the next breakpoint or the end of the queue.
    pub fn continue_run(&mut self) -> DebugStep {
        self.advance(true, false)
    }

    /// Full state report for the IDE: step info + variables + watches +
    /// breakpoints + trace. `last` carries the actions of the latest move.
    pub fn state_json(&self, last: &DebugStep) -> Json {
        let vars: Vec<Json> = self
            .snapshot()
            .into_iter()
            .map(|(k, v)| {
                Json::obj([
                    ("key", k.into()),
                    ("value", v.into()),
                ])
            })
            .collect();
        let watch_vars: Vec<Json> = self
            .watch_snapshot()
            .into_iter()
            .map(|(k, v)| {
                Json::obj([
                    ("key", k.into()),
                    ("value", v.into()),
                ])
            })
            .collect();
        Json::obj([
            ("paused", Json::Bool(last.paused)),
            ("finished", Json::Bool(last.finished)),
            ("at_breakpoint", Json::Bool(last.at_breakpoint)),
            ("node_id", last.node_id.clone().into()),
            ("kind", last.kind.clone().into()),
            ("branch", last.branch.clone().into()),
            ("actions", Json::Array(last.actions.clone())),
            ("steps_executed", Json::number(last.steps_executed as f64)),
            ("cycle_guard_hit", Json::Bool(last.cycle_guard_hit)),
            ("current_node", self.current_node.clone().into()),
            ("flags", flags_to_json(&self.flags)),
            ("variables", Json::Array(vars)),
            ("watches", Json::Array(watch_vars)),
            (
                "watch_keys",
                Json::Array(self.watches.iter().map(|w| Json::from(w.as_str())).collect()),
            ),
            (
                "breakpoints",
                Json::Array(self.breakpoints.iter().map(DebugBreakpoint::to_json).collect()),
            ),
            (
                "executed",
                Json::Array(self.executed.iter().map(|e| Json::from(e.as_str())).collect()),
            ),
        ])
    }

    /// Initial paused report right after `start`.
    pub fn initial_step(&self) -> DebugStep {
        DebugStep {
            paused: true,
            finished: false,
            at_breakpoint: self.breakpoint_peek(&self.current_node),
            node_id: self.current_node.clone(),
            kind: self.kind_of(&self.current_node),
            branch: String::new(),
            actions: Vec::new(),
            steps_executed: 0,
            cycle_guard_hit: false,
        }
    }

    /// Serializable session for the stateless editor commands: the client
    /// sends this back on every step/continue call.
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.debug.session.v1".into()),
            ("graph", self.graph.to_json()),
            ("flags", flags_to_json(&self.flags)),
            ("queue", Json::Array(self.queue.iter().map(|q| Json::from(q.as_str())).collect())),
            (
                "breakpoints",
                Json::Array(self.breakpoints.iter().map(DebugBreakpoint::to_json).collect()),
            ),
            (
                "watch_keys",
                Json::Array(self.watches.iter().map(|w| Json::from(w.as_str())).collect()),
            ),
            (
                "executed",
                Json::Array(self.executed.iter().map(|e| Json::from(e.as_str())).collect()),
            ),
            ("steps", Json::number(self.steps as f64)),
            ("max_steps", Json::number(self.max_steps as f64)),
            ("current_node", self.current_node.clone().into()),
            ("finished", Json::Bool(self.finished)),
            ("cycle_guard_hit", Json::Bool(self.cycle_guard_hit)),
        ])
    }

    pub fn from_json(val: &Json) -> Result<Self, String> {
        if val.get("format").and_then(Json::as_str) != Some("neon.debug.session.v1") {
            return Err("not a neon.debug.session.v1 session".into());
        }
        let graph_val = val.get("graph").ok_or("session missing graph")?;
        let graph = TriggerGraph::from_json(graph_val)?;
        let mut flags: HashMap<String, String> = HashMap::new();
        if let Some(obj) = val.get("flags").and_then(Json::as_object) {
            for (k, v) in obj {
                flags.insert(k.clone(), v.to_display_string());
            }
        }
        let mut queue: VecDeque<String> = VecDeque::new();
        if let Some(arr) = val.get("queue").and_then(Json::as_array) {
            for q in arr {
                queue.push_back(q.to_display_string());
            }
        }
        let mut breakpoints = Vec::new();
        if let Some(arr) = val.get("breakpoints").and_then(Json::as_array) {
            for b in arr {
                breakpoints.push(DebugBreakpoint {
                    node_id: b.get("node_id").and_then(Json::as_str).unwrap_or("").to_string(),
                    enabled: b.get("enabled").and_then(Json::as_bool).unwrap_or(true),
                    hit_count: b.get("hit_count").and_then(Json::as_f64).unwrap_or(0.0) as u64,
                    condition: b.get("condition").and_then(Json::as_str).unwrap_or("").to_string(),
                });
            }
        }
        let mut watches = Vec::new();
        if let Some(arr) = val.get("watch_keys").and_then(Json::as_array) {
            for w in arr {
                watches.push(w.to_display_string());
            }
        }
        let mut executed = Vec::new();
        if let Some(arr) = val.get("executed").and_then(Json::as_array) {
            for e in arr {
                executed.push(e.to_display_string());
            }
        }
        Ok(Self {
            graph,
            flags,
            queue,
            breakpoints,
            watches,
            executed,
            steps: val.get("steps").and_then(Json::as_f64).unwrap_or(0.0) as usize,
            max_steps: val.get("max_steps").and_then(Json::as_f64).unwrap_or(64.0) as usize,
            current_node: val
                .get("current_node")
                .and_then(Json::as_str)
                .unwrap_or("")
                .to_string(),
            finished: val.get("finished").and_then(Json::as_bool).unwrap_or(false),
            cycle_guard_hit: val
                .get("cycle_guard_hit")
                .and_then(Json::as_bool)
                .unwrap_or(false),
        })
    }
}

/// Combat snapshot for the debugger's "watch NPC/combat state" view: reuses
/// the Combat Designer's simulate sheet (fighter, HP, boss phase, weapons,
/// abilities) against the session flags.
pub fn combat_snapshot(
    config: &CombatConfig,
    fighter_id: &str,
    hp_fraction: f32,
    flags: &HashMap<String, String>,
) -> Json {
    config.simulate(fighter_id, hp_fraction, flags)
}

/// Breakpoints + watches persisted by the IDE (`logic/debug.json`).
#[derive(Debug, Clone, Default)]
pub struct DebugConfig {
    pub breakpoints: Vec<DebugBreakpoint>,
    pub watches: Vec<String>,
}

impl DebugConfig {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.debug.v1".into()),
            (
                "breakpoints",
                Json::Array(self.breakpoints.iter().map(DebugBreakpoint::to_json).collect()),
            ),
            (
                "watches",
                Json::Array(self.watches.iter().map(|w| Json::from(w.as_str())).collect()),
            ),
        ])
    }

    pub fn from_json(val: &Json) -> Self {
        let mut cfg = Self::default();
        if let Some(arr) = val.get("breakpoints").and_then(Json::as_array) {
            for b in arr {
                cfg.breakpoints.push(DebugBreakpoint {
                    node_id: b.get("node_id").and_then(Json::as_str).unwrap_or("").to_string(),
                    enabled: b.get("enabled").and_then(Json::as_bool).unwrap_or(true),
                    hit_count: b.get("hit_count").and_then(Json::as_f64).unwrap_or(0.0) as u64,
                    condition: b.get("condition").and_then(Json::as_str).unwrap_or("").to_string(),
                });
            }
        }
        if let Some(arr) = val.get("watches").and_then(Json::as_array) {
            for w in arr {
                cfg.watches.push(w.to_display_string());
            }
        }
        cfg
    }

    /// Node ids that exist in `graph` (stale breakpoints are dropped).
    pub fn prune_to_graph(&mut self, graph: &TriggerGraph) {
        let valid: HashSet<&str> = graph.nodes.iter().map(|n| n.id.as_str()).collect();
        self.breakpoints.retain(|b| valid.contains(b.node_id.as_str()));
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::dialogue::DialogueGraph;

    fn flags(pairs: &[(&str, &str)]) -> HashMap<String, String> {
        pairs.iter().map(|(k, v)| (k.to_string(), v.to_string())).collect()
    }

    #[test]
    fn steps_locked_door_node_by_node() {
        let mut s = DebugSession::start(
            TriggerGraph::preset("locked_door"),
            "on_interact",
            "door_01",
            flags(&[("has_key", "true")]),
            64,
        )
        .unwrap();
        let first = s.initial_step();
        assert!(first.paused);
        assert_eq!(first.node_id, "n_interact");
        let s1 = s.step();
        assert!(s1.paused);
        assert_eq!(s1.node_id, "n_check");
        assert_eq!(s1.steps_executed, 1);
        let s2 = s.step();
        assert_eq!(s2.branch, "true");
        assert_eq!(s2.node_id, "n_open");
        let done = s.continue_run();
        assert!(done.finished);
        assert!(!done.paused);
        assert_eq!(s.flags().get("door_01.open").map(String::as_str), Some("true"));
        assert_eq!(
            s.executed_nodes(),
            &["n_interact".to_string(), "n_check".to_string(), "n_open".to_string(), "n_sfx".to_string()]
        );
    }

    #[test]
    fn breakpoint_pause_then_variable_edit_flips_branch() {
        let mut s = DebugSession::start(
            TriggerGraph::preset("locked_door"),
            "on_interact",
            "door_01",
            flags(&[("has_key", "false")]),
            64,
        )
        .unwrap();
        assert!(s.set_breakpoint("n_check", true, ""));
        let hit = s.continue_run();
        assert!(hit.paused);
        assert!(hit.at_breakpoint);
        assert_eq!(hit.node_id, "n_check");
        // Edit while paused — no debug prints needed.
        assert!(s.set_variable("has_key", "true"));
        let done = s.continue_run();
        assert!(done.finished);
        assert_eq!(s.flags().get("door_01.open").map(String::as_str), Some("true"));
        assert_eq!(s.breakpoints()[0].hit_count, 1);
    }

    #[test]
    fn conditional_breakpoint_and_watch_snapshot() {
        let mut s = DebugSession::start(
            TriggerGraph::preset("coin_pickup"),
            "on_pickup",
            "coin",
            flags(&[("score", "5")]),
            64,
        )
        .unwrap();
        s.add_watch("score");
        assert!(s.set_breakpoint("n_score", true, "score >= 10"));
        let done = s.continue_run();
        assert!(done.finished); // score 5 -> condition false, breakpoint never fires
        assert_eq!(s.flags().get("score").map(String::as_str), Some("15"));
        assert_eq!(s.watch_snapshot(), vec![("score".to_string(), "15".to_string())]);
        assert_eq!(s.breakpoints()[0].hit_count, 0);
    }

    #[test]
    fn cycle_guard_caps_steps() {
        let mut g = TriggerGraph::default();
        g.nodes.push(crate::tools::TriggerNode {
            id: "a".into(),
            kind: "on_interact".into(),
            target: "x".into(),
            op: "==".into(),
            value: String::new(),
            x: 0.0,
            y: 0.0,
        });
        g.nodes.push(crate::tools::TriggerNode {
            id: "b".into(),
            kind: "log".into(),
            target: "x".into(),
            op: "==".into(),
            value: "loop".into(),
            x: 100.0,
            y: 0.0,
        });
        g.edges.push(crate::tools::TriggerEdge { from: "a".into(), to: "b".into(), branch: String::new() });
        g.edges.push(crate::tools::TriggerEdge { from: "b".into(), to: "a".into(), branch: String::new() });
        let mut s = DebugSession::start(g, "on_interact", "x", HashMap::new(), 8).unwrap();
        let done = s.continue_run();
        assert!(done.finished);
        assert!(done.cycle_guard_hit);
        assert_eq!(done.steps_executed, 8);
    }

    #[test]
    fn steps_compiled_dialogue_logic() {
        let dialogue = DialogueGraph::preset("merchant");
        let graph = dialogue.compile_to_triggers();
        let mut s = DebugSession::start(
            graph,
            "on_interact",
            "Merchant Bram",
            flags(&[("gold", "120")]),
            128,
        )
        .unwrap();
        assert!(s.set_breakpoint("dlg_merchant_greeting_c1_check", true, ""));
        let hit = s.continue_run();
        assert!(hit.paused);
        assert!(hit.at_breakpoint);
        assert_eq!(s.flags().get("gold").map(String::as_str), Some("120"));
        let done = s.continue_run();
        assert!(done.finished);
        assert_eq!(s.flags().get("gold").map(String::as_str), Some("70"));
        assert_eq!(s.flags().get("has_potion").map(String::as_str), Some("true"));
    }

    #[test]
    fn session_json_round_trip_resumes_mid_run() {
        let mut s = DebugSession::start(
            TriggerGraph::preset("locked_door"),
            "on_interact",
            "door_01",
            flags(&[("has_key", "true")]),
            64,
        )
        .unwrap();
        s.add_watch("has_key");
        assert!(s.set_breakpoint("n_open", true, ""));
        let _ = s.step(); // executed n_interact, paused before n_check
        let json = s.to_json();
        let mut resumed = DebugSession::from_json(&json).unwrap();
        assert_eq!(resumed.current_node(), "n_check");
        assert!(resumed.has_breakpoint("n_open"));
        let hit = resumed.continue_run();
        assert!(hit.paused);
        assert_eq!(hit.node_id, "n_open");
        let done = resumed.continue_run();
        assert!(done.finished);
        assert_eq!(resumed.flags().get("door_01.open").map(String::as_str), Some("true"));
    }

    #[test]
    fn combat_snapshot_reports_phase_and_weapons() {
        let cfg = CombatConfig::preset("boss");
        let sheet = combat_snapshot(&cfg, "cellar_boss", 0.3, &flags(&[("gold", "10")]));
        assert_eq!(sheet.get("fighter").and_then(Json::as_str), Some("cellar_boss"));
        assert!(sheet.get("weapons").and_then(Json::as_array).is_some());
    }

    #[test]
    fn debug_config_round_trips_and_prunes() {
        let mut cfg = DebugConfig::default();
        cfg.breakpoints.push(DebugBreakpoint::new("n_check"));
        cfg.watches.push("gold".to_string());
        let json = cfg.to_json();
        let parsed = DebugConfig::from_json(&json);
        assert_eq!(parsed.breakpoints.len(), 1);
        assert_eq!(parsed.watches, vec!["gold".to_string()]);
        let graph = TriggerGraph::preset("coin_pickup");
        parsed.clone().prune_to_graph(&graph);
        let mut pruned = parsed;
        pruned.prune_to_graph(&graph);
        assert!(pruned.breakpoints.is_empty());
    }
}
