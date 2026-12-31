//! Cross-platform IDE tooling primitives shared with the C++ engine:
//! - Live asset hot-reload tracking (`HotReloadTracker`)
//! - Reusable prefab templates and instanced scatter (`PrefabTemplate`)
//! - Visual trigger graphs matching `neon.triggers.v1` JSON (`TriggerGraph`)
//! - Lightweight process/system memory telemetry (`memory_snapshot`)

use std::collections::HashMap;
use std::fs;
use std::path::{Path, PathBuf};
use std::time::UNIX_EPOCH;

use crate::json::Json;
use crate::scene::{Entity, Scene, Transform};

// ---- Asset hot-reload --------------------------------------------------------

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AssetKind {
    Shader,
    Texture,
    Material,
    Scene,
    Prefab,
    Script,
}

impl AssetKind {
    pub fn as_str(self) -> &'static str {
        match self {
            AssetKind::Shader => "shader",
            AssetKind::Texture => "texture",
            AssetKind::Material => "material",
            AssetKind::Scene => "scene",
            AssetKind::Prefab => "prefab",
            AssetKind::Script => "script",
        }
    }

    pub fn classify(path: &Path) -> Option<Self> {
        let name = path.file_name()?.to_string_lossy().to_ascii_lowercase();
        if name.ends_with(".scene.json") || name.ends_with(".scene") {
            return Some(AssetKind::Scene);
        }
        if name.ends_with(".prefab.json") || name.ends_with(".prefab") {
            return Some(AssetKind::Prefab);
        }
        if name.ends_with(".material.json") || name.ends_with(".mat") || name.ends_with(".mtl") {
            return Some(AssetKind::Material);
        }
        if name.ends_with(".triggers.json") || name.ends_with(".script.json") || name.ends_with(".neonscript") {
            return Some(AssetKind::Script);
        }
        let ext = path.extension()?.to_string_lossy().to_ascii_lowercase();
        match ext.as_str() {
            "glsl" | "vert" | "frag" | "comp" | "geom" | "hlsl" | "wgsl" => Some(AssetKind::Shader),
            "png" | "jpg" | "jpeg" | "tga" | "bmp" | "hdr" | "webp" => Some(AssetKind::Texture),
            // Fully native: no Lua/JS/Python script languages in the engine.
            // Script assets are Neon data only (.triggers.json / .script.json
            // / .neonscript, handled above).
            _ => None,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct HotReloadEvent {
    pub path: String,
    pub kind: AssetKind,
}

#[derive(Debug, Default)]
pub struct HotReloadTracker {
    seen: HashMap<PathBuf, (u64, u128)>,
    initialized: bool,
}

impl HotReloadTracker {
    pub fn new() -> Self {
        Self::default()
    }

    /// Scan `root` (skipping heavy build directories) and return changed assets.
    /// The first scan seeds the baseline and returns an empty list.
    pub fn poll(&mut self, root: &Path) -> Vec<HotReloadEvent> {
        let mut current = HashMap::new();
        scan_assets(root, root, 0, &mut current);
        let mut events = Vec::new();
        if self.initialized {
            for (rel, stamp) in &current {
                if self.seen.get(rel) != Some(stamp) {
                    if let Some(kind) = AssetKind::classify(rel) {
                        events.push(HotReloadEvent {
                            path: rel.to_string_lossy().replace('\\', "/"),
                            kind,
                        });
                    }
                }
            }
        }
        self.seen = current;
        self.initialized = true;
        events.sort_by(|a, b| a.path.cmp(&b.path));
        events
    }
}

fn scan_assets(root: &Path, dir: &Path, depth: usize, out: &mut HashMap<PathBuf, (u64, u128)>) {
    if depth > 6 {
        return;
    }
    let Ok(entries) = fs::read_dir(dir) else {
        return;
    };
    for entry in entries.flatten() {
        let path = entry.path();
        let name = entry.file_name().to_string_lossy().to_string();
        if name.starts_with('.') || matches!(name.as_str(), "target" | "build" | "node_modules" | "dist") {
            continue;
        }
        let Ok(meta) = entry.metadata() else {
            continue;
        };
        if meta.is_dir() {
            scan_assets(root, &path, depth + 1, out);
        } else if meta.is_file() && AssetKind::classify(&path).is_some() {
            let mtime = meta
                .modified()
                .ok()
                .and_then(|t| t.duration_since(UNIX_EPOCH).ok())
                .map(|d| d.as_nanos())
                .unwrap_or(0);
            let rel = path.strip_prefix(root).unwrap_or(&path).to_path_buf();
            out.insert(rel, (meta.len(), mtime));
        }
    }
}

// ---- Prefabs & instanced scatter --------------------------------------------

#[derive(Debug, Clone)]
pub struct PrefabTemplate {
    pub name: String,
    pub category: String,
    pub mesh: String,
    pub material: String,
    pub color: [f32; 3],
    pub scale: [f32; 3],
    pub instanced: bool,
}

impl PrefabTemplate {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("name", self.name.clone().into()),
            ("category", self.category.clone().into()),
            ("mesh", self.mesh.clone().into()),
            ("material", self.material.clone().into()),
            ("instanced", Json::Bool(self.instanced)),
            ("color", Json::Array(self.color.iter().map(|&v| (v as f64).into()).collect())),
            ("scale", Json::Array(self.scale.iter().map(|&v| (v as f64).into()).collect())),
        ])
    }
}

pub fn default_prefabs() -> Vec<PrefabTemplate> {
    vec![
        PrefabTemplate {
            name: "pine_tree".into(),
            category: "foliage".into(),
            mesh: "cone".into(),
            material: "foliage_pine".into(),
            color: [0.16, 0.48, 0.28],
            scale: [1.1, 2.8, 1.1],
            instanced: true,
        },
        PrefabTemplate {
            name: "street_lamp".into(),
            category: "light".into(),
            mesh: "cylinder".into(),
            material: "metal_dark".into(),
            color: [0.95, 0.84, 0.46],
            scale: [0.22, 3.6, 0.22],
            instanced: true,
        },
        PrefabTemplate {
            name: "crate_stack".into(),
            category: "prop".into(),
            mesh: "cube".into(),
            material: "wood_crate".into(),
            color: [0.72, 0.52, 0.31],
            scale: [1.1, 1.1, 1.1],
            instanced: true,
        },
        PrefabTemplate {
            name: "rock_cluster".into(),
            category: "foliage".into(),
            mesh: "sphere".into(),
            material: "granite".into(),
            color: [0.46, 0.48, 0.52],
            scale: [1.5, 0.9, 1.3],
            instanced: true,
        },
        PrefabTemplate {
            name: "debris_chunk".into(),
            category: "debris".into(),
            mesh: "cube".into(),
            material: "concrete_worn".into(),
            color: [0.56, 0.57, 0.60],
            scale: [0.65, 0.45, 0.55],
            instanced: true,
        },
        PrefabTemplate {
            name: "health_pickup".into(),
            category: "pickup".into(),
            mesh: "cube".into(),
            material: "emissive_mint".into(),
            color: [0.22, 0.92, 0.68],
            scale: [0.55, 0.55, 0.55],
            instanced: false,
        },
        PrefabTemplate {
            name: "trigger_gate".into(),
            category: "structure".into(),
            mesh: "cube".into(),
            material: "steel_brushed".into(),
            color: [0.28, 0.64, 0.96],
            scale: [3.2, 3.0, 0.4],
            instanced: false,
        },
    ]
}

pub fn spawn_prefab_into_scene(
    scene: &mut Scene,
    prefab: &PrefabTemplate,
    count: usize,
    radius: f32,
) -> usize {
    let n = count.max(1).min(256);
    let mut rng: u32 = 0x9e3779b9 ^ (scene.entities.len() as u32).wrapping_mul(1664525);
    let next01 = |state: &mut u32| -> f32 {
        let mut x = *state;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        *state = x;
        (x & 0x00FF_FFFF) as f32 / 16_777_216.0
    };
    for i in 0..n {
        let (x, z, s_mul) = if n == 1 {
            let ring = (scene.entities.len() % 8) as f32 * 0.785398;
            let dist = if scene.entities.is_empty() { 0.0 } else { 3.5 };
            (ring.cos() * dist, ring.sin() * dist, 1.0)
        } else {
            let ang = next01(&mut rng) * std::f32::consts::TAU;
            let d = next01(&mut rng).sqrt() * radius.max(2.0);
            (ang.cos() * d, ang.sin() * d, 0.85 + next01(&mut rng) * 0.35)
        };
        let label = if n == 1 {
            format!("{}_{}", prefab.name, scene.entities.len())
        } else {
            format!("{}_inst_{}_{}", prefab.name, scene.entities.len(), i)
        };
        let entity = Entity {
            handle: format!("prefab_{}_{}", scene.entities.len() + 1, i),
            name: label,
            transform: Transform {
                position: [x, prefab.scale[1] * s_mul * 0.5, z],
                rotation: {
                    let half = if n == 1 { 0.0 } else { next01(&mut rng) * std::f32::consts::PI };
                    [0.0, half.sin(), 0.0, half.cos()]
                },
                scale: [
                    prefab.scale[0] * s_mul,
                    prefab.scale[1] * s_mul,
                    prefab.scale[2] * s_mul,
                ],
            },
            has_transform: true,
            extra: vec![
                ("prefab".into(), Json::from(prefab.name.as_str())),
                ("mesh".into(), Json::from(prefab.mesh.as_str())),
                ("instanced".into(), Json::Bool(prefab.instanced)),
                (
                    "color".into(),
                    Json::Array(prefab.color.iter().map(|c| Json::number(*c as f64)).collect()),
                ),
            ],
        };
        scene.entities.push(entity);
    }
    n
}

// ---- Trigger graph (matches C++ neon.triggers.v1 format) ---------------------

#[derive(Debug, Clone)]
pub struct TriggerNode {
    pub id: String,
    pub kind: String,
    pub target: String,
    pub op: String,
    pub value: String,
    pub x: f32,
    pub y: f32,
}

#[derive(Debug, Clone)]
pub struct TriggerEdge {
    pub from: String,
    pub to: String,
    pub branch: String,
}

#[derive(Debug, Clone, Default)]
pub struct TriggerGraph {
    pub nodes: Vec<TriggerNode>,
    pub edges: Vec<TriggerEdge>,
}

impl TriggerGraph {
    pub fn preset(name: &str) -> Self {
        match name {
            "coin_pickup" => Self {
                nodes: vec![
                    TriggerNode { id: "n_pick".into(), kind: "on_pickup".into(), target: "coin".into(), op: "==".into(), value: "".into(), x: 24.0, y: 50.0 },
                    TriggerNode { id: "n_score".into(), kind: "add_score".into(), target: "score".into(), op: "==".into(), value: "10".into(), x: 230.0, y: 50.0 },
                    TriggerNode { id: "n_sfx".into(), kind: "play_sound".into(), target: "sfx_coin".into(), op: "==".into(), value: "".into(), x: 430.0, y: 50.0 },
                ],
                edges: vec![
                    TriggerEdge { from: "n_pick".into(), to: "n_score".into(), branch: "".into() },
                    TriggerEdge { from: "n_score".into(), to: "n_sfx".into(), branch: "".into() },
                ],
            },
            "quest_npc" => Self {
                nodes: vec![
                    TriggerNode { id: "n_talk".into(), kind: "on_interact".into(), target: "npc_guide".into(), op: "==".into(), value: "".into(), x: 24.0, y: 50.0 },
                    TriggerNode { id: "n_adv".into(), kind: "advance_quest".into(), target: "main_quest".into(), op: "==".into(), value: "Investigate the tower".into(), x: 230.0, y: 50.0 },
                    TriggerNode { id: "n_say".into(), kind: "set_dialogue".into(), target: "npc_guide".into(), op: "==".into(), value: "Head north to the signal tower.".into(), x: 430.0, y: 50.0 },
                ],
                edges: vec![
                    TriggerEdge { from: "n_talk".into(), to: "n_adv".into(), branch: "".into() },
                    TriggerEdge { from: "n_adv".into(), to: "n_say".into(), branch: "".into() },
                ],
            },
            _ => Self {
                nodes: vec![
                    TriggerNode { id: "n_interact".into(), kind: "on_interact".into(), target: "door_01".into(), op: "==".into(), value: "".into(), x: 24.0, y: 56.0 },
                    TriggerNode { id: "n_check".into(), kind: "condition".into(), target: "has_key".into(), op: "==".into(), value: "true".into(), x: 220.0, y: 56.0 },
                    TriggerNode { id: "n_open".into(), kind: "open_door".into(), target: "door_01".into(), op: "==".into(), value: "".into(), x: 420.0, y: 18.0 },
                    TriggerNode { id: "n_sfx".into(), kind: "play_sound".into(), target: "sfx_unlock".into(), op: "==".into(), value: "".into(), x: 610.0, y: 18.0 },
                    TriggerNode { id: "n_locked".into(), kind: "set_dialogue".into(), target: "hud".into(), op: "==".into(), value: "Locked — find the keycard.".into(), x: 420.0, y: 108.0 },
                ],
                edges: vec![
                    TriggerEdge { from: "n_interact".into(), to: "n_check".into(), branch: "".into() },
                    TriggerEdge { from: "n_check".into(), to: "n_open".into(), branch: "true".into() },
                    TriggerEdge { from: "n_open".into(), to: "n_sfx".into(), branch: "".into() },
                    TriggerEdge { from: "n_check".into(), to: "n_locked".into(), branch: "false".into() },
                ],
            },
        }
    }

    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.triggers.v1".into()),
            (
                "nodes",
                Json::Array(
                    self.nodes
                        .iter()
                        .map(|n| {
                            Json::obj([
                                ("id", n.id.clone().into()),
                                ("kind", n.kind.clone().into()),
                                ("target", n.target.clone().into()),
                                ("op", n.op.clone().into()),
                                ("value", n.value.clone().into()),
                                ("x", (n.x as f64).into()),
                                ("y", (n.y as f64).into()),
                            ])
                        })
                        .collect(),
                ),
            ),
            (
                "edges",
                Json::Array(
                    self.edges
                        .iter()
                        .map(|e| {
                            Json::obj([
                                ("from", e.from.clone().into()),
                                ("to", e.to.clone().into()),
                                ("branch", e.branch.clone().into()),
                            ])
                        })
                        .collect(),
                ),
            ),
        ])
    }

    pub fn from_json(val: &Json) -> Result<Self, String> {
        let mut g = Self::default();
        if let Some(nodes) = val.get("nodes").and_then(|v| v.as_array()) {
            for n in nodes {
                let id = n.get("id").and_then(|v| v.as_str()).unwrap_or("").to_string();
                if id.is_empty() {
                    return Err("trigger node missing id".into());
                }
                g.nodes.push(TriggerNode {
                    id,
                    kind: n.get("kind").and_then(|v| v.as_str()).unwrap_or("log").to_string(),
                    target: n.get("target").and_then(|v| v.as_str()).unwrap_or("").to_string(),
                    op: n.get("op").and_then(|v| v.as_str()).unwrap_or("==").to_string(),
                    value: n.get("value").and_then(|v| v.as_str()).unwrap_or("").to_string(),
                    x: n.get("x").and_then(|v| v.as_f64()).unwrap_or(0.0) as f32,
                    y: n.get("y").and_then(|v| v.as_f64()).unwrap_or(0.0) as f32,
                });
            }
        }
        if let Some(edges) = val.get("edges").and_then(|v| v.as_array()) {
            for e in edges {
                g.edges.push(TriggerEdge {
                    from: e.get("from").and_then(|v| v.as_str()).unwrap_or("").to_string(),
                    to: e.get("to").and_then(|v| v.as_str()).unwrap_or("").to_string(),
                    branch: e.get("branch").and_then(|v| v.as_str()).unwrap_or("").to_string(),
                });
            }
        }
        Ok(g)
    }

    /// Test-fire an event against `flags` and return formatted execution log lines.
    pub fn simulate(&self, event_kind: &str, target: &str, flags: &HashMap<String, String>) -> Vec<String> {
        let mut queue: Vec<String> = self
            .nodes
            .iter()
            .filter(|n| n.kind == event_kind && (n.target.is_empty() || n.target == "*" || n.target == target))
            .map(|n| n.id.clone())
            .collect();
        let mut log = Vec::new();
        let mut steps = 0usize;
        while let Some(id) = queue.first().cloned() {
            queue.remove(0);
            steps += 1;
            if steps > 64 {
                log.push("STOP cycle guard triggered (64 steps)".into());
                break;
            }
            let Some(node) = self.nodes.iter().find(|n| n.id == id) else {
                continue;
            };
            let mut branch_needed = String::new();
            match node.kind.as_str() {
                "condition" => {
                    let cur = flags.get(&node.target).map(|s| s.as_str()).unwrap_or("false");
                    let expect = if node.value.is_empty() { "true" } else { node.value.as_str() };
                    let passed = if node.op == "!=" { cur != expect } else { cur == expect };
                    branch_needed = if passed { "true".into() } else { "false".into() };
                    log.push(format!("CHECK {} {} {} -> {}", node.target, node.op, expect, branch_needed));
                }
                "on_interact" | "on_pickup" | "on_enter" | "on_exit" | "on_timer" | "on_quest_event" => {
                    log.push(format!("EVENT {}({})", node.kind, if target.is_empty() { &node.target } else { target }));
                }
                _ => {
                    log.push(format!("ACTION {}({}) {}", node.kind, node.target, node.value).trim().to_string());
                }
            }
            for e in &self.edges {
                if e.from != id {
                    continue;
                }
                if !branch_needed.is_empty() && !e.branch.is_empty() && e.branch != branch_needed {
                    continue;
                }
                queue.push(e.to.clone());
            }
        }
        if log.is_empty() {
            log.push(format!("No trigger matched {event_kind}({target})"));
        }
        log
    }
}

// ---- Memory telemetry --------------------------------------------------------

/// Returns `(process_rss_bytes, total_system_ram_bytes)`.
pub fn memory_snapshot() -> (u64, u64) {
    #[cfg(target_os = "linux")]
    {
        let mut rss = 0u64;
        if let Ok(status) = fs::read_to_string("/proc/self/status") {
            for line in status.lines() {
                if let Some(rest) = line.strip_prefix("VmRSS:") {
                    if let Some(kb) = rest.split_whitespace().next().and_then(|s| s.parse::<u64>().ok()) {
                        rss = kb * 1024;
                    }
                    break;
                }
            }
        }
        let mut total = 0u64;
        if let Ok(meminfo) = fs::read_to_string("/proc/meminfo") {
            for line in meminfo.lines() {
                if let Some(rest) = line.strip_prefix("MemTotal:") {
                    if let Some(kb) = rest.split_whitespace().next().and_then(|s| s.parse::<u64>().ok()) {
                        total = kb * 1024;
                    }
                    break;
                }
            }
        }
        (rss, total)
    }
    #[cfg(not(target_os = "linux"))]
    {
        (0, 0)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hot_reload_detects_shader_and_scene_updates() {
        let dir = std::env::temp_dir().join(format!("neon_hr_rust_{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let sh = dir.join("sky.frag");
        fs::write(&sh, "void main(){}").unwrap();

        let mut tracker = HotReloadTracker::new();
        assert!(tracker.poll(&dir).is_empty());

        fs::write(&sh, "void main(){ /* updated */ }").unwrap();
        let events = tracker.poll(&dir);
        assert_eq!(events.len(), 1);
        assert_eq!(events[0].kind, AssetKind::Shader);
        assert_eq!(events[0].path, "sky.frag");
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn prefab_scatter_populates_scene() {
        let mut scene = Scene::new("Test");
        let tree = default_prefabs().into_iter().find(|p| p.name == "pine_tree").unwrap();
        let spawned = spawn_prefab_into_scene(&mut scene, &tree, 24, 20.0);
        assert_eq!(spawned, 24);
        assert_eq!(scene.entities.len(), 24);
    }

    #[test]
    fn native_boundary_no_web_or_script_assets() {
        // Fully native: HTML/CSS/JS/WASM (and Lua/Python script languages)
        // are never engine assets. They exist only in the IDE editor UI.
        for web in [
            "index.html", "page.htm", "style.css", "app.js", "mod.mjs", "game.wasm",
            "theme.scss", "a.ts", "a.tsx", "a.lua", "a.luau", "a.py",
        ] {
            assert_eq!(AssetKind::classify(Path::new(web)), None, "{web} must not classify as an engine asset");
        }
        // The user's own native textures/models/data classify normally.
        assert_eq!(AssetKind::classify(Path::new("textures/hero.png")), Some(AssetKind::Texture));
        assert_eq!(AssetKind::classify(Path::new("level.scene.json")), Some(AssetKind::Scene));
        assert_eq!(AssetKind::classify(Path::new("logic/main.triggers.json")), Some(AssetKind::Script));
    }

    #[test]
    fn trigger_graph_preset_roundtrips_and_simulates() {
        let g = TriggerGraph::preset("locked_door");
        let parsed = TriggerGraph::from_json(&g.to_json()).unwrap();
        assert_eq!(parsed.nodes.len(), g.nodes.len());

        let mut flags = HashMap::new();
        let locked = parsed.simulate("on_interact", "door_01", &flags);
        assert!(locked.iter().any(|l| l.contains("set_dialogue")));

        flags.insert("has_key".into(), "true".into());
        let unlocked = parsed.simulate("on_interact", "door_01", &flags);
        assert!(unlocked.iter().any(|l| l.contains("open_door")));
        assert!(unlocked.iter().any(|l| l.contains("play_sound")));
    }
}
