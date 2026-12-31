//! Procedural World Generator model (`neon.worldgen.v1`).
//!
//! Type a seed, pick a kind (village / forest / dungeon / city block), and get a
//! deterministic layout of prefab placements, paths and spawn points built from
//! the project's prefabs. Every placement can be tweaked (moved, rotated,
//! scaled, toggled) or locked; locked pieces survive regeneration. The result
//! applies directly to a scene as entities with `prefab` extras.
use crate::scene::{Entity, Scene};
use crate::Json;
use std::collections::HashSet;

/// Tiny deterministic PRNG (splitmix64) so seeds are stable everywhere.
pub struct Rng(u64);
impl Rng {
    pub fn new(seed: u64) -> Self {
        Self(seed.wrapping_add(0x9E37_79B9_7F4A_7C15))
    }
    pub fn next_u64(&mut self) -> u64 {
        self.0 = self.0.wrapping_add(0x9E37_79B9_7F4A_7C15);
        let mut z = self.0;
        z = (z ^ (z >> 30)).wrapping_mul(0xBF58_476D_1CE4_E5B9);
        z = (z ^ (z >> 27)).wrapping_mul(0x94D0_49BB_1331_11EB);
        z ^ (z >> 31)
    }
    /// Uniform f32 in [0, 1).
    pub fn next_f32(&mut self) -> f32 {
        (self.next_u64() >> 40) as f32 / (1u64 << 24) as f32
    }
    pub fn range(&mut self, lo: f32, hi: f32) -> f32 {
        lo + (hi - lo) * self.next_f32()
    }
    pub fn pick<'a>(&mut self, items: &[&'a str]) -> &'a str {
        if items.is_empty() {
            return "";
        }
        let i = (self.next_u64() % items.len() as u64) as usize;
        items[i]
    }
}

#[derive(Debug, Clone)]
pub struct Placement {
    pub id: String,
    /// Prefab name this placement instances.
    pub prefab: String,
    pub position: [f32; 3],
    /// Yaw in degrees.
    pub rotation_y: f32,
    pub scale: f32,
    /// Locked placements are kept verbatim across regeneration.
    pub locked: bool,
    /// User disabled this placement (kept in the list, skipped in the scene).
    pub enabled: bool,
    /// `building` | `prop` | `tree` | `spawn` | `path` | `goal` | `npc` | `pickup`
    pub role: String,
}
impl Placement {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("prefab", self.prefab.clone().into()),
            ("position", Json::Array(self.position.iter().map(|v| (*v as f64).into()).collect())),
            ("rotation_y", (self.rotation_y as f64).into()),
            ("scale", (self.scale as f64).into()),
            ("locked", self.locked.into()),
            ("enabled", self.enabled.into()),
            ("role", self.role.clone().into()),
        ])
    }
    pub fn from_json(val: &Json) -> Self {
        let get = |k: &str| val.get(k).and_then(Json::as_str).unwrap_or("").to_string();
        let mut pos = [0.0f32; 3];
        if let Some(a) = val.get("position").and_then(Json::as_array) {
            for (i, v) in a.iter().take(3).enumerate() {
                pos[i] = v.as_f64().unwrap_or(0.0) as f32;
            }
        }
        Self {
            id: get("id"),
            prefab: get("prefab"),
            position: pos,
            rotation_y: val.get("rotation_y").and_then(Json::as_f64).unwrap_or(0.0) as f32,
            scale: val.get("scale").and_then(Json::as_f64).unwrap_or(1.0) as f32,
            locked: val.get("locked").and_then(Json::as_bool).unwrap_or(false),
            enabled: val.get("enabled").and_then(Json::as_bool).unwrap_or(true),
            role: {
                let r = get("role");
                if r.is_empty() { "prop".to_string() } else { r }
            },
        }
    }
}

#[derive(Debug, Clone)]
pub struct WorldGenSpec {
    pub id: String,
    /// `village` | `forest` | `dungeon` | `city`
    pub kind: String,
    pub seed: u64,
    /// World size in meters (square, centered on origin).
    pub size: f32,
    /// Prefab pool per role, chosen by the generator.
    pub buildings: Vec<String>,
    pub props: Vec<String>,
    pub trees: Vec<String>,
    /// Density multipliers (0..2).
    pub building_density: f32,
    pub prop_density: f32,
    /// Number of player spawn points.
    pub spawns: usize,
    /// Include an NPC spawn for quest-givers.
    pub npc_spawns: usize,
    /// Include a goal marker (quest destination).
    pub goal: bool,
    /// Path style: `ring` | `cross` | `grid`
    pub path_style: String,
    pub placements: Vec<Placement>,
}
impl Default for WorldGenSpec {
    fn default() -> Self {
        Self {
            id: "generated_world".to_string(),
            kind: "village".to_string(),
            seed: 1337,
            size: 60.0,
            buildings: vec!["house_a".to_string(), "house_b".to_string(), "tower".to_string()],
            props: vec!["barrel".to_string(), "crate".to_string(), "lamp".to_string()],
            trees: vec!["pine".to_string(), "oak".to_string()],
            building_density: 1.0,
            prop_density: 1.0,
            spawns: 1,
            npc_spawns: 1,
            goal: true,
            path_style: "ring".to_string(),
            placements: Vec::new(),
        }
    }
}
impl WorldGenSpec {
    pub fn to_json(&self) -> Json {
        let arr = |v: &[String]| Json::Array(v.iter().map(|s| s.clone().into()).collect());
        Json::obj([
            ("format", "neon.worldgen.v1".into()),
            ("id", self.id.clone().into()),
            ("kind", self.kind.clone().into()),
            ("seed", (self.seed as f64).into()),
            ("size", (self.size as f64).into()),
            ("buildings", arr(&self.buildings)),
            ("props", arr(&self.props)),
            ("trees", arr(&self.trees)),
            ("building_density", (self.building_density as f64).into()),
            ("prop_density", (self.prop_density as f64).into()),
            ("spawns", (self.spawns as f64).into()),
            ("npc_spawns", (self.npc_spawns as f64).into()),
            ("goal", self.goal.into()),
            ("path_style", self.path_style.clone().into()),
            ("placements", Json::Array(self.placements.iter().map(Placement::to_json).collect())),
        ])
    }
    pub fn from_json(val: &Json) -> Result<Self, String> {
        let get = |k: &str| val.get(k).and_then(Json::as_str).unwrap_or("").to_string();
        let num = |k: &str, d: f64| val.get(k).and_then(Json::as_f64).unwrap_or(d) as f32;
        let strs = |k: &str| -> Vec<String> {
            val.get(k)
                .and_then(Json::as_array)
                .map(|a| a.iter().filter_map(Json::as_str).map(|s| s.to_string()).collect())
                .unwrap_or_default()
        };
        let mut w = Self::default();
        w.id = {
            let v = get("id");
            if v.is_empty() { w.id.clone() } else { v }
        };
        w.kind = {
            let v = get("kind");
            if v.is_empty() { w.kind.clone() } else { v }
        };
        w.seed = val.get("seed").and_then(Json::as_i64).unwrap_or(1337).max(0) as u64;
        w.size = num("size", 60.0);
        let b = strs("buildings");
        if !b.is_empty() { w.buildings = b; }
        let p = strs("props");
        if !p.is_empty() { w.props = p; }
        let t = strs("trees");
        if !t.is_empty() { w.trees = t; }
        w.building_density = num("building_density", 1.0);
        w.prop_density = num("prop_density", 1.0);
        w.spawns = val.get("spawns").and_then(Json::as_usize).unwrap_or(1);
        w.npc_spawns = val.get("npc_spawns").and_then(Json::as_usize).unwrap_or(1);
        w.goal = val.get("goal").and_then(Json::as_bool).unwrap_or(true);
        w.path_style = {
            let v = get("path_style");
            if v.is_empty() { w.path_style.clone() } else { v }
        };
        w.placements = val
            .get("placements")
            .and_then(Json::as_array)
            .map(|a| a.iter().map(Placement::from_json).collect())
            .unwrap_or_default();
        Ok(w)
    }
    pub fn validate(&self) -> Vec<String> {
        let mut issues = Vec::new();
        if !matches!(self.kind.as_str(), "village" | "forest" | "dungeon" | "city") {
            issues.push(format!("warning: unknown world kind '{}'", self.kind));
        }
        if self.size <= 0.0 {
            issues.push("error: world size must be positive".to_string());
        }
        if self.buildings.is_empty() && self.kind != "forest" {
            issues.push("warning: no building prefabs in the pool".to_string());
        }
        let mut seen: HashSet<&str> = HashSet::new();
        for p in &self.placements {
            if !seen.insert(p.id.as_str()) {
                issues.push(format!("error: duplicate placement id '{}'", p.id));
            }
        }
        issues
    }
    pub fn has_errors(&self) -> bool {
        self.validate().iter().any(|i| i.starts_with("error:"))
    }

    /// (Re)generates placements from the seed. Locked placements are kept
    /// verbatim; everything else is rebuilt deterministically.
    pub fn generate(&mut self) {
        let locked: Vec<Placement> = self.placements.iter().filter(|p| p.locked).cloned().collect();
        let mut rng = Rng::new(self.seed);
        let mut out: Vec<Placement> = locked;
        let mut counter = 0usize;
        let next_id = |prefix: &str, counter: &mut usize| {
            *counter += 1;
            format!("{prefix}_{counter}")
        };
        let half = self.size / 2.0;
        let buildings_pool: Vec<&str> = self.buildings.iter().map(|s| s.as_str()).collect();
        let props_pool: Vec<&str> = self.props.iter().map(|s| s.as_str()).collect();
        let trees_pool: Vec<&str> = self.trees.iter().map(|s| s.as_str()).collect();

        let scatter = |rng: &mut Rng, count: usize, min_r: f32| -> Vec<[f32; 3]> {
            let mut pts = Vec::new();
            let mut guard = 0;
            while pts.len() < count && guard < count * 40 + 40 {
                guard += 1;
                let x = rng.range(-half, half);
                let z = rng.range(-half, half);
                let r = (x * x + z * z).sqrt();
                if r < min_r {
                    continue;
                }
                if pts.iter().any(|p: &[f32; 3]| (p[0] - x).powi(2) + (p[2] - z).powi(2) < 9.0) {
                    continue;
                }
                pts.push([x, 0.0, z]);
            }
            pts
        };

        let building_count = match self.kind.as_str() {
            "forest" => 0,
            "dungeon" => (6.0 * self.building_density) as usize,
            "city" => (14.0 * self.building_density) as usize,
            _ => (8.0 * self.building_density) as usize,
        };
        if !buildings_pool.is_empty() {
            for pos in scatter(&mut rng, building_count, 6.0) {
                out.push(Placement {
                    id: next_id("building", &mut counter),
                    prefab: rng.pick(&buildings_pool).to_string(),
                    position: pos,
                    rotation_y: (rng.next_f32() * 4.0).round() * 90.0,
                    scale: rng.range(0.9, 1.25),
                    locked: false,
                    enabled: true,
                    role: "building".to_string(),
                });
            }
        }
        let tree_count = match self.kind.as_str() {
            "forest" => (36.0 * self.prop_density) as usize,
            "village" => (10.0 * self.prop_density) as usize,
            _ => (4.0 * self.prop_density) as usize,
        };
        if !trees_pool.is_empty() && tree_count > 0 {
            for pos in scatter(&mut rng, tree_count, 4.0) {
                out.push(Placement {
                    id: next_id("tree", &mut counter),
                    prefab: rng.pick(&trees_pool).to_string(),
                    position: pos,
                    rotation_y: rng.range(0.0, 360.0),
                    scale: rng.range(0.8, 1.4),
                    locked: false,
                    enabled: true,
                    role: "tree".to_string(),
                });
            }
        }
        let prop_count = (14.0 * self.prop_density) as usize;
        if !props_pool.is_empty() {
            for pos in scatter(&mut rng, prop_count, 3.0) {
                out.push(Placement {
                    id: next_id("prop", &mut counter),
                    prefab: rng.pick(&props_pool).to_string(),
                    position: pos,
                    rotation_y: rng.range(0.0, 360.0),
                    scale: rng.range(0.9, 1.1),
                    locked: false,
                    enabled: true,
                    role: "prop".to_string(),
                });
            }
        }
        // Paths: a ring road, a cross, or a loose grid of waypoint markers.
        let path_prefab = if props_pool.is_empty() { "path_marker" } else { props_pool[0] };
        let path_pts: Vec<[f32; 3]> = match self.path_style.as_str() {
            "cross" => {
                let mut v = Vec::new();
                let step = self.size / 8.0;
                let mut d = -half;
                while d <= half {
                    v.push([d, 0.0, 0.0]);
                    v.push([0.0, 0.0, d]);
                    d += step;
                }
                v
            }
            "grid" => {
                let mut v = Vec::new();
                let step = self.size / 4.0;
                let mut x = -half + step / 2.0;
                while x < half {
                    let mut z = -half + step / 2.0;
                    while z < half {
                        v.push([x, 0.0, z]);
                        z += step;
                    }
                    x += step;
                }
                v
            }
            _ => {
                // ring
                let mut v = Vec::new();
                let r = half * 0.55;
                let n = 16;
                for i in 0..n {
                    let a = (i as f32 / n as f32) * std::f32::consts::TAU;
                    v.push([(r * a.cos()), 0.0, (r * a.sin())]);
                }
                v
            }
        };
        for pos in path_pts {
            out.push(Placement {
                id: next_id("path", &mut counter),
                prefab: path_prefab.to_string(),
                position: pos,
                rotation_y: 0.0,
                scale: 1.0,
                locked: false,
                enabled: true,
                role: "path".to_string(),
            });
        }
        // Player spawns near the south edge, facing the center.
        for i in 0..self.spawns {
            let x = if self.spawns > 1 { -4.0 + (i as f32) * 8.0 } else { 0.0 };
            out.push(Placement {
                id: next_id("spawn", &mut counter),
                prefab: "player_spawn".to_string(),
                position: [x, 0.0, half - 4.0],
                rotation_y: 180.0,
                scale: 1.0,
                locked: false,
                enabled: true,
                role: "spawn".to_string(),
            });
        }
        for _ in 0..self.npc_spawns {
            out.push(Placement {
                id: next_id("npc", &mut counter),
                prefab: "npc_spawn".to_string(),
                position: [rng.range(-6.0, 6.0), 0.0, rng.range(-6.0, 6.0)],
                rotation_y: rng.range(0.0, 360.0),
                scale: 1.0,
                locked: false,
                enabled: true,
                role: "npc".to_string(),
            });
        }
        if self.goal {
            out.push(Placement {
                id: next_id("goal", &mut counter),
                prefab: "quest_goal".to_string(),
                position: [rng.range(-half * 0.6, half * 0.6), 0.0, rng.range(-half * 0.8, -half * 0.3)],
                rotation_y: 0.0,
                scale: 1.0,
                locked: false,
                enabled: true,
                role: "goal".to_string(),
            });
        }
        self.placements = out;
    }

    /// Builds a scene from the enabled placements: one entity per placement
    /// with `prefab` + `worldgen` extras, plus a `worldgen` top-level block.
    pub fn to_scene(&self) -> Scene {
        let mut scene = Scene::new(format!("{}_scene", self.id));
        for p in self.placements.iter().filter(|p| p.enabled) {
            let yaw = p.rotation_y.to_radians();
            let mut ent = Entity::new(format!("wg_{}", p.id), format!("{}_{}", p.prefab, p.id));
            ent.transform.position = p.position;
            ent.transform.rotation = [0.0, (yaw / 2.0).sin(), 0.0, (yaw / 2.0).cos()];
            ent.transform.scale = [p.scale, p.scale, p.scale];
            ent.extra.push(("prefab".to_string(), p.prefab.clone().into()));
            ent.extra.push((
                "worldgen".to_string(),
                Json::obj([
                    ("id", p.id.clone().into()),
                    ("role", p.role.clone().into()),
                    ("locked", p.locked.into()),
                ]),
            ));
            scene.entities.push(ent);
        }
        scene.extra.push(("worldgen".to_string(), self.to_json()));
        scene
    }

    pub fn preset(kind: &str) -> Self {
        let mut w = Self::default();
        match kind {
            "forest" => {
                w.kind = "forest".to_string();
                w.id = "generated_forest".to_string();
                w.building_density = 0.0;
                w.prop_density = 1.4;
                w.path_style = "cross".to_string();
            }
            "dungeon" => {
                w.kind = "dungeon".to_string();
                w.id = "generated_dungeon".to_string();
                w.size = 40.0;
                w.path_style = "grid".to_string();
            }
            "city" => {
                w.kind = "city".to_string();
                w.id = "generated_city".to_string();
                w.size = 80.0;
                w.path_style = "grid".to_string();
            }
            _ => {}
        }
        w
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn generation_is_deterministic_and_locked_survive() {
        let mut a = WorldGenSpec::preset("village");
        a.generate();
        let first_len = a.placements.len();
        assert!(first_len > 10, "placements: {first_len}");
        let snapshot: Vec<String> = a.placements.iter().map(|p| p.id.clone()).collect();
        // Lock the first placement, regenerate: locked survives, others rebuilt.
        a.placements[0].locked = true;
        a.placements[0].position = [12.0, 0.0, -3.0];
        let locked_id = a.placements[0].id.clone();
        a.generate();
        assert!(a.placements.iter().any(|p| p.id == locked_id && p.locked && p.position == [12.0, 0.0, -3.0]));
        // Same seed from scratch reproduces the same first generated ids.
        let mut b = WorldGenSpec::preset("village");
        b.generate();
        let b_ids: Vec<String> = b.placements.iter().map(|p| p.id.clone()).collect();
        assert_eq!(b_ids, snapshot);
        // Round-trip + scene build.
        let parsed = WorldGenSpec::from_json(&a.to_json()).unwrap();
        assert_eq!(parsed.seed, a.seed);
        assert_eq!(parsed.placements.len(), a.placements.len());
        let scene = a.to_scene();
        assert!(!scene.entities.is_empty());
        assert!(scene.entities.iter().all(|e| e.extra.iter().any(|(k, _)| k == "prefab")));
        assert!(a.placements.iter().any(|p| p.role == "spawn"));
        assert!(a.placements.iter().any(|p| p.role == "goal"));
    }
    #[test]
    fn kinds_change_the_layout() {
        let mut f = WorldGenSpec::preset("forest");
        f.generate();
        assert!(f.placements.iter().all(|p| p.role != "building"));
        assert!(f.placements.iter().filter(|p| p.role == "tree").count() >= 20);
    }
}
