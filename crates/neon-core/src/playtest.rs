//! Auto Playtest & Bug-Hunter Agent for the NEON IDE.
//!
//! Runs a deterministic simulated playthrough over the open scene, NPC metadata,
//! `logic/main.triggers.json` trigger graph, goal reachability, and live Profiler
//! frame-time history. Reports exact fixes and provides safe one-click auto-fixes.

use std::collections::{HashMap, HashSet, VecDeque};
use std::fs;
use std::path::Path;

use crate::json::Json;
use crate::scene::Scene;
use crate::tools::{memory_snapshot, TriggerEdge, TriggerGraph, TriggerNode};

#[derive(Debug, Clone)]
pub struct PlaytestFinding {
    pub severity: String,     // error | warning | info
    pub category: String,     // stuck_npc | broken_trigger | unreachable_goal | perf_spike | scene_health
    pub target: String,
    pub message: String,
    pub fix: String,
    pub auto_fix_id: String,
}

impl PlaytestFinding {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("severity", self.severity.clone().into()),
            ("category", self.category.clone().into()),
            ("target", self.target.clone().into()),
            ("message", self.message.clone().into()),
            ("fix", self.fix.clone().into()),
            ("auto_fix_id", self.auto_fix_id.clone().into()),
        ])
    }
}

#[derive(Debug, Clone)]
pub struct PlaytestReport {
    pub health_score: i32,
    pub sim_ticks_run: usize,
    pub npcs_checked: usize,
    pub trigger_nodes_checked: usize,
    pub goals_checked: usize,
    pub error_count: usize,
    pub warning_count: usize,
    pub avg_frame_ms: f32,
    pub p95_frame_ms: f32,
    pub findings: Vec<PlaytestFinding>,
}

impl PlaytestReport {
    pub fn summary(&self) -> String {
        format!(
            "Health {}/100 · {} errors · {} warnings · {} NPCs · {} triggers · {} goals",
            self.health_score,
            self.error_count,
            self.warning_count,
            self.npcs_checked,
            self.trigger_nodes_checked,
            self.goals_checked
        )
    }

    pub fn to_json(&self) -> Json {
        Json::obj([
            ("health_score", (self.health_score as f64).into()),
            ("sim_ticks_run", (self.sim_ticks_run as f64).into()),
            ("npcs_checked", (self.npcs_checked as f64).into()),
            ("trigger_nodes_checked", (self.trigger_nodes_checked as f64).into()),
            ("goals_checked", (self.goals_checked as f64).into()),
            ("error_count", (self.error_count as f64).into()),
            ("warning_count", (self.warning_count as f64).into()),
            ("avg_frame_ms", (self.avg_frame_ms as f64).into()),
            ("p95_frame_ms", (self.p95_frame_ms as f64).into()),
            ("summary", self.summary().into()),
            ("findings", Json::Array(self.findings.iter().map(PlaytestFinding::to_json).collect())),
        ])
    }
}

fn extra_value<'a>(extra: &'a [(String, Json)], key: &str) -> Option<&'a Json> {
    extra.iter().find(|(k, _)| k == key).map(|(_, v)| v)
}

fn is_event_kind(kind: &str) -> bool {
    matches!(
        kind,
        "on_enter" | "on_exit" | "on_interact" | "on_pickup" | "on_timer" | "on_quest_event"
    )
}

fn dist3(a: [f32; 3], b: [f32; 3]) -> f32 {
    let dx = a[0] - b[0];
    let dy = a[1] - b[1];
    let dz = a[2] - b[2];
    (dx * dx + dy * dy + dz * dz).sqrt()
}

pub fn load_project_triggers(project_root: &Path) -> Option<TriggerGraph> {
    let path = project_root.join("logic").join("main.triggers.json");
    let text = fs::read_to_string(path).ok()?;
    let json = Json::parse(&text).ok()?;
    TriggerGraph::from_json(&json).ok()
}

pub fn run_playtest(
    scene: &Scene,
    triggers: Option<&TriggerGraph>,
    frame_history_ms: &[f32],
    sim_ticks: usize,
) -> PlaytestReport {
    let mut findings = Vec::new();
    let mut push = |severity: &str, category: &str, target: &str, message: String, fix: &str, auto_fix_id: &str| {
        findings.push(PlaytestFinding {
            severity: severity.into(),
            category: category.into(),
            target: target.into(),
            message,
            fix: fix.into(),
            auto_fix_id: auto_fix_id.into(),
        });
    };

    let mut known_targets: HashSet<String> = HashSet::new();
    let mut mesh_counts: HashMap<String, usize> = HashMap::new();
    let mut uninstanced_repeated = 0usize;
    let mut npcs_checked = 0usize;
    let mut goals_checked = 0usize;
    let mut has_key_entity = false;
    let mut player_spawn = [0.0f32, 0.0, 0.0];

    for e in &scene.entities {
        known_targets.insert(e.name.clone());
        let lo = e.name.to_ascii_lowercase();
        if lo.contains("spawn") || lo.contains("player") {
            player_spawn = e.transform.position;
        }
        if lo.contains("key") || lo.contains("keycard") {
            has_key_entity = true;
        }
        if let Some(m) = extra_value(&e.extra, "mesh").and_then(Json::as_str) {
            *mesh_counts.entry(m.to_string()).or_insert(0) += 1;
        }
    }
    for (mesh, count) in &mesh_counts {
        if *count >= 3 {
            let uninst = scene.entities.iter().filter(|e| {
                extra_value(&e.extra, "mesh").and_then(Json::as_str) == Some(mesh.as_str())
                    && extra_value(&e.extra, "instanced").and_then(Json::as_bool) != Some(true)
                    && extra_value(&e.extra, "npc").is_none()
            }).count();
            uninstanced_repeated += uninst;
        }
    }

    // 1. Check NPCs via simulated patrol ticks.
    for e in &scene.entities {
        let Some(npc) = extra_value(&e.extra, "npc") else { continue };
        npcs_checked += 1;
        let role = npc.get("role").and_then(Json::as_str).unwrap_or("villager");
        let behavior = npc.get("behavior").and_then(Json::as_str).unwrap_or("idle");
        let speed = npc.get("speed").and_then(Json::as_f32).unwrap_or(2.5);
        let pos = e.transform.position;
        if !pos.iter().all(|v| v.is_finite()) {
            push(
                "error",
                "stuck_npc",
                &e.name,
                format!("NPC '{}' has a non-finite spawn position.", e.name),
                "Reset transform.position to [0, 0, 0].",
                "add_patrol_waypoints",
            );
            continue;
        }
        if behavior == "patrol" || role == "guard" {
            let wps: Vec<[f32; 3]> = npc
                .get("waypoints")
                .and_then(Json::as_array)
                .map(|arr| arr.iter().filter_map(Json::as_vec_n::<3>).collect())
                .unwrap_or_default();
            if wps.len() < 2 {
                push(
                    "warning",
                    "stuck_npc",
                    &e.name,
                    format!("Patrolling NPC '{}' has {} waypoints and will stand stuck.", e.name, wps.len()),
                    "Click Auto-Fix to generate a 2-point patrol route (+6m on X).",
                    "add_patrol_waypoints",
                );
            } else {
                let mut cur = wps[0];
                let mut next = 1usize;
                let mut traveled = 0.0f32;
                let dt = 1.0 / 60.0;
                for _ in 0..sim_ticks.max(10) {
                    let g = wps[next % wps.len()];
                    let d = dist3(cur, g);
                    if d < 0.05 {
                        next += 1;
                        continue;
                    }
                    let step = d.min(speed.max(0.0) * dt);
                    cur = [
                        cur[0] + (g[0] - cur[0]) * (step / d),
                        cur[1] + (g[1] - cur[1]) * (step / d),
                        cur[2] + (g[2] - cur[2]) * (step / d),
                    ];
                    traveled += step;
                }
                if traveled < 0.1 {
                    push(
                        "warning",
                        "stuck_npc",
                        &e.name,
                        format!("NPC '{}' moved only {:.2}m over {} ticks (zero speed or overlapping waypoints).", e.name, traveled, sim_ticks),
                        "Set speed >= 2.0 and space waypoints at least 2.0m apart.",
                        "add_patrol_waypoints",
                    );
                }
            }
        }
        let glb_p = npc.get("glb_path").and_then(Json::as_str).unwrap_or("");
        let mdl_p = npc.get("model_path").and_then(Json::as_str).unwrap_or("");
        if glb_p.is_empty() && mdl_p.is_empty() {
            push(
                "info",
                "scene_health",
                &e.name,
                format!("NPC '{}' has no .glb or .model.json attached.", e.name),
                "Generate or import a GLB in the NPCs pane.",
                "",
            );
        }
    }

    // 2. Check Trigger Graph chains & key reachability.
    let mut trigger_nodes_checked = 0usize;
    let mut checks_key = false;
    let mut sets_key = false;
    if let Some(g) = triggers {
        trigger_nodes_checked = g.nodes.len();
        let node_ids: HashSet<&str> = g.nodes.iter().map(|n| n.id.as_str()).collect();
        let mut out_edges: HashMap<&str, Vec<&TriggerEdge>> = HashMap::new();
        for edge in &g.edges {
            if !node_ids.contains(edge.from.as_str()) || !node_ids.contains(edge.to.as_str()) {
                push(
                    "error",
                    "broken_trigger",
                    "trigger_graph",
                    format!("Dangling trigger edge '{}' -> '{}' references a missing node.", edge.from, edge.to),
                    "Click Auto-Fix to prune dangling edges from logic/main.triggers.json.",
                    "prune_dangling_edges",
                );
                continue;
            }
            out_edges.entry(edge.from.as_str()).or_default().push(edge);
        }

        let mut reachable: HashSet<&str> = HashSet::new();
        let mut q = VecDeque::new();
        for n in &g.nodes {
            if is_event_kind(&n.kind) {
                reachable.insert(n.id.as_str());
                q.push_back(n.id.as_str());
            }
            if n.kind == "condition" && n.target == "has_key" {
                checks_key = true;
            }
            if n.kind == "set_flag" && n.target == "has_key" {
                sets_key = true;
            }
        }
        while let Some(cur) = q.pop_front() {
            if let Some(list) = out_edges.get(cur) {
                for e in list {
                    if reachable.insert(e.to.as_str()) {
                        q.push_back(e.to.as_str());
                    }
                }
            }
        }
        for n in &g.nodes {
            if !is_event_kind(&n.kind) && !reachable.contains(n.id.as_str()) {
                push(
                    "warning",
                    "broken_trigger",
                    &n.id,
                    format!("Trigger node '{}' ({}) is unreachable from any event.", n.id, n.kind),
                    "Connect an event node (on_interact / on_pickup / on_enter) into it or remove it.",
                    "",
                );
            }
            if n.kind == "condition" {
                let edges = out_edges.get(n.id.as_str());
                let has_true = edges.is_some_and(|l| l.iter().any(|e| e.branch == "true" || e.branch.is_empty()));
                let has_false = edges.is_some_and(|l| l.iter().any(|e| e.branch == "false"));
                if !has_true {
                    push(
                        "error",
                        "broken_trigger",
                        &n.id,
                        format!("Condition node '{}' is missing a 'true' branch.", n.id),
                        "Wire a 'true' edge to the unlocked/success action node.",
                        "",
                    );
                } else if !has_false {
                    push(
                        "warning",
                        "broken_trigger",
                        &n.id,
                        format!("Condition node '{}' is missing a 'false' fallback branch.", n.id),
                        "Add a 'false' branch to show a hint dialogue when locked.",
                        "",
                    );
                }
            }
            if is_event_kind(&n.kind) && !n.target.is_empty() && n.target != "*" && !known_targets.is_empty() && !known_targets.contains(&n.target) {
                push(
                    "info",
                    "broken_trigger",
                    &n.id,
                    format!("Event '{}' targets '{}', which is not currently in this scene.", n.id, n.target),
                    "Spawn an entity/NPC with that name or update the trigger target.",
                    "",
                );
            }
        }
    }

    // 3. Goal reachability & key dependency.
    for e in &scene.entities {
        let lo = e.name.to_ascii_lowercase();
        if lo.contains("goal") || lo.contains("exit") || lo.contains("gate") || lo.contains("pickup") {
            goals_checked += 1;
            let d = dist3(player_spawn, e.transform.position);
            let dy = e.transform.position[1] - player_spawn[1];
            if d > 120.0 {
                push(
                    "warning",
                    "unreachable_goal",
                    &e.name,
                    format!("Goal '{}' is {:.1}m away from spawn (>120m budget).", e.name, d),
                    "Move the goal closer or place a checkpoint along the route.",
                    "",
                );
            }
            if dy > 6.0 {
                push(
                    "warning",
                    "unreachable_goal",
                    &e.name,
                    format!("Goal '{}' sits {:.1}m above spawn (above normal jump reach).", e.name, dy),
                    "Add stepped platforms or a ramp leading up to the goal.",
                    "",
                );
            }
        }
    }
    if checks_key && !sets_key && !has_key_entity {
        push(
            "error",
            "unreachable_goal",
            "has_key",
            "Trigger checks 'has_key', but no key pickup or set_flag(has_key) trigger exists.".into(),
            "Click Auto-Fix to add an on_pickup(gate_key) -> set_flag(has_key=true) chain.",
            "add_key_trigger",
        );
    }

    // 4. Profiler frame-time spikes, instancing & RAM.
    let mut avg_frame_ms = 0.0f32;
    let mut p95_frame_ms = 0.0f32;
    if !frame_history_ms.is_empty() {
        let sum: f32 = frame_history_ms.iter().sum();
        avg_frame_ms = sum / frame_history_ms.len() as f32;
        let mut sorted = frame_history_ms.to_vec();
        sorted.sort_by(|a, b| a.partial_cmp(b).unwrap_or(std::cmp::Ordering::Equal));
        let p95_idx = ((sorted.len() - 1) as f32 * 0.95).round() as usize;
        p95_frame_ms = sorted[p95_idx];
        let max_ms = *sorted.last().unwrap_or(&0.0);
        if p95_frame_ms > 33.3 {
            push(
                "error",
                "perf_spike",
                "frame_p95",
                format!("Frame-time spike: p95 is {p95_frame_ms:.1} ms (<30 FPS, max {max_ms:.1} ms)."),
                "Enable Auto Dynamic Resolution in Profiler and instance repeated props.",
                "instance_repeated_props",
            );
        } else if avg_frame_ms > 16.6 || p95_frame_ms > 22.0 {
            push(
                "warning",
                "perf_spike",
                "frame_budget",
                format!("Frame time exceeds 60 FPS budget (avg {avg_frame_ms:.1} ms, p95 {p95_frame_ms:.1} ms)."),
                "Turn on Auto Dynamic Resolution with RCAS sharpening in the Profiler pane.",
                "",
            );
        }
    }
    if uninstanced_repeated > 0 {
        push(
            "warning",
            "perf_spike",
            "draw_calls",
            format!("{uninstanced_repeated} repeated props share meshes without GPU instancing."),
            "Click Auto-Fix to mark repeated non-NPC props as instanced=true.",
            "instance_repeated_props",
        );
    }
    let (rss, total) = memory_snapshot();
    if total > 0 && (rss as f64 / total as f64) > 0.70 {
        push(
            "warning",
            "perf_spike",
            "memory",
            format!("Process RAM is {:.0}% of system RAM.", (rss as f64 / total as f64) * 100.0),
            "Unload unused assets or lower texture/shadow budget for 8 GB systems.",
            "",
        );
    }

    let error_count = findings.iter().filter(|f| f.severity == "error").count();
    let warning_count = findings.iter().filter(|f| f.severity == "warning").count();
    let score = (100 - error_count as i32 * 18 - warning_count as i32 * 6).clamp(0, 100);

    PlaytestReport {
        health_score: score,
        sim_ticks_run: sim_ticks,
        npcs_checked,
        trigger_nodes_checked,
        goals_checked,
        error_count,
        warning_count,
        avg_frame_ms,
        p95_frame_ms,
        findings,
    }
}

/// Apply a safe one-click auto-fix (returns a short summary of what changed).
pub fn apply_auto_fix(project_root: &Path, scene: &mut Scene, fix_id: &str) -> Result<String, String> {
    match fix_id {
        "add_patrol_waypoints" => {
            let mut fixed = 0usize;
            for e in &mut scene.entities {
                let pos = e.transform.position;
                let safe_pos = if pos.iter().all(|v| v.is_finite()) { pos } else { [0.0, 0.0, 0.0] };
                e.transform.position = safe_pos;
                if let Some((_, Json::Object(map))) = e.extra.iter_mut().find(|(k, _)| k == "npc") {
                    let needs = map.iter().find(|(k, _)| k == "waypoints").and_then(|(_, v)| v.as_array()).map(|a| a.len()).unwrap_or(0) < 2;
                    let is_patrol = map.iter().find(|(k, _)| k == "behavior").and_then(|(_, v)| v.as_str()) == Some("patrol")
                        || map.iter().find(|(k, _)| k == "role").and_then(|(_, v)| v.as_str()) == Some("guard");
                    if is_patrol && needs {
                        let wps = Json::Array(vec![
                            Json::Array(safe_pos.iter().map(|&c| (c as f64).into()).collect()),
                            Json::Array(vec![(safe_pos[0] as f64 + 6.0).into(), (safe_pos[1] as f64).into(), (safe_pos[2] as f64).into()]),
                        ]);
                        if let Some(slot) = map.iter_mut().find(|(k, _)| k == "waypoints") {
                            slot.1 = wps;
                        } else {
                            map.push(("waypoints".into(), wps));
                        }
                        if let Some(sp) = map.iter_mut().find(|(k, _)| k == "speed") {
                            if sp.1.as_f32().unwrap_or(0.0) < 2.0 {
                                sp.1 = 3.0.into();
                            }
                        }
                        fixed += 1;
                    }
                }
            }
            Ok(format!("Updated patrol waypoints on {fixed} NPC(s)"))
        }
        "instance_repeated_props" => {
            let mut counts: HashMap<String, usize> = HashMap::new();
            for e in &scene.entities {
                if extra_value(&e.extra, "npc").is_some() {
                    continue;
                }
                if let Some(m) = extra_value(&e.extra, "mesh").and_then(Json::as_str) {
                    *counts.entry(m.to_string()).or_insert(0) += 1;
                }
            }
            let mut updated = 0usize;
            for e in &mut scene.entities {
                if extra_value(&e.extra, "npc").is_some() {
                    continue;
                }
                let mesh = extra_value(&e.extra, "mesh").and_then(Json::as_str).unwrap_or("").to_string();
                if counts.get(&mesh).copied().unwrap_or(0) >= 3 {
                    if let Some(slot) = e.extra.iter_mut().find(|(k, _)| k == "instanced") {
                        if slot.1.as_bool() != Some(true) {
                            slot.1 = Json::Bool(true);
                            updated += 1;
                        }
                    } else {
                        e.extra.push(("instanced".into(), Json::Bool(true)));
                        updated += 1;
                    }
                }
            }
            Ok(format!("Marked {updated} repeated prop(s) as instanced"))
        }
        "prune_dangling_edges" => {
            let path = project_root.join("logic").join("main.triggers.json");
            let mut g = load_project_triggers(project_root).ok_or("No logic/main.triggers.json found")?;
            let valid: HashSet<String> = g.nodes.iter().map(|n| n.id.clone()).collect();
            let before = g.edges.len();
            g.edges.retain(|e| valid.contains(&e.from) && valid.contains(&e.to));
            let removed = before - g.edges.len();
            fs::write(&path, g.to_json().to_pretty_string()).map_err(|e| e.to_string())?;
            Ok(format!("Removed {removed} dangling trigger edge(s)"))
        }
        "add_key_trigger" => {
            let logic_dir = project_root.join("logic");
            let _ = fs::create_dir_all(&logic_dir);
            let path = logic_dir.join("main.triggers.json");
            let mut g = load_project_triggers(project_root).unwrap_or_else(|| TriggerGraph::preset("locked_door"));
            if !g.nodes.iter().any(|n| n.id == "ev_auto_key") {
                g.nodes.push(TriggerNode {
                    id: "ev_auto_key".into(),
                    kind: "on_pickup".into(),
                    target: "gate_key".into(),
                    op: "==".into(),
                    value: String::new(),
                    x: 24.0,
                    y: 160.0,
                });
                g.nodes.push(TriggerNode {
                    id: "act_auto_key".into(),
                    kind: "set_flag".into(),
                    target: "has_key".into(),
                    op: "==".into(),
                    value: "true".into(),
                    x: 240.0,
                    y: 160.0,
                });
                g.edges.push(TriggerEdge {
                    from: "ev_auto_key".into(),
                    to: "act_auto_key".into(),
                    branch: String::new(),
                });
                fs::write(&path, g.to_json().to_pretty_string()).map_err(|e| e.to_string())?;
            }
            Ok("Added gate_key pickup -> set_flag(has_key=true) trigger chain".into())
        }
        _ => Err(format!("Unknown auto-fix '{fix_id}'")),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::scene::{Entity, Transform};

    #[test]
    fn playtest_catches_and_autofixes_stuck_npc_props_and_missing_key() {
        let dir = std::env::temp_dir().join(format!("neon_pt_rust_{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(dir.join("logic")).unwrap();

        let mut scene = Scene::new("Level");
        // Stuck guard without waypoints.
        scene.entities.push(Entity {
            handle: "g1".into(),
            name: "guard_1".into(),
            transform: Transform::default(),
            has_transform: true,
            extra: vec![("npc".into(), Json::obj([
                ("role", "guard".into()),
                ("behavior", "patrol".into()),
                ("speed", 3.0.into()),
                ("waypoints", Json::Array(vec![])),
            ]))],
        });
        // 3 uninstanced crates.
        for i in 0..3 {
            scene.entities.push(Entity {
                handle: format!("c{i}"),
                name: format!("crate_{i}"),
                transform: Transform::default(),
                has_transform: true,
                extra: vec![("mesh".into(), "cube".into())],
            });
        }
        // Trigger checking has_key without granting it + dangling edge.
        let mut g = TriggerGraph::preset("locked_door");
        g.edges.push(TriggerEdge { from: "n_interact".into(), to: "ghost_node".into(), branch: String::new() });
        fs::write(dir.join("logic/main.triggers.json"), g.to_json().to_pretty_string()).unwrap();

        let before = run_playtest(&scene, Some(&g), &[12.0, 41.0, 14.0], 60);
        assert!(before.error_count >= 2);
        assert!(before.findings.iter().any(|f| f.auto_fix_id == "add_patrol_waypoints"));
        assert!(before.findings.iter().any(|f| f.auto_fix_id == "instance_repeated_props"));
        assert!(before.findings.iter().any(|f| f.auto_fix_id == "prune_dangling_edges"));
        assert!(before.findings.iter().any(|f| f.auto_fix_id == "add_key_trigger"));

        for fix in ["add_patrol_waypoints", "instance_repeated_props", "prune_dangling_edges", "add_key_trigger"] {
            apply_auto_fix(&dir, &mut scene, fix).unwrap();
        }
        let g_after = load_project_triggers(&dir).unwrap();
        let after = run_playtest(&scene, Some(&g_after), &[10.5, 11.2, 12.1], 60);
        assert!(after.error_count == 0);
        assert!(after.health_score > before.health_score);
        let _ = fs::remove_dir_all(&dir);
    }
}
