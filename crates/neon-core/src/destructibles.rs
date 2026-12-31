//! Destructible Props & Vehicles model (`neon.destructibles.v1`).
//!
//! Breakable props with health, staged damage, debris pools and loot drops,
//! plus simple driving/physics presets for cars and carts. Debris is pooled
//! and instanced so breaking things stays cheap on integrated GPUs: the
//! runtime spawns from the pool instead of allocating.

use crate::Json;

#[derive(Debug, Clone)]
pub struct DebrisPiece {
    /// Prefab spawned as a chunk of debris.
    pub prefab: String,
    pub count: f64,
    pub spread: f64,
    pub lifetime: f64,
}

#[derive(Debug, Clone)]
pub struct Destructible {
    pub id: String,
    /// Prefab name of the prop (crate, wall, barrel...).
    pub prefab: String,
    pub max_health: f64,
    /// Damage stages (e.g. cracked, broken) — visuals swap per stage.
    pub stages: f64,
    /// Prefab shown when fully destroyed (empty = disappears into debris).
    pub broken_prefab: String,
    pub debris: Vec<DebrisPiece>,
    /// Pool size shared by this prop type (instancing budget).
    pub debris_pool: f64,
    pub break_sound: String,
    pub hit_sound: String,
    /// Loot item id dropped on break (empty = none).
    pub drops_item: String,
    pub drops_count: f64,
    /// Flag set when broken (TriggerGraph hook, e.g. `crate_opened`).
    pub sets_flag: String,
    /// Explosive barrels chain-damage nearby destructibles.
    pub explosive: bool,
    pub explosion_radius: f64,
    pub explosion_damage: f64,
}

#[derive(Debug, Clone)]
pub struct Vehicle {
    pub id: String,
    pub name: String,
    /// Prefab name of the vehicle body.
    pub prefab: String,
    /// `car` | `cart` | `boat` | `bike`
    pub kind: String,
    pub max_speed: f64,
    pub acceleration: f64,
    pub turn_rate: f64,
    pub grip: f64,
    pub mass: f64,
    /// Camera follow distance behind the vehicle.
    pub camera_distance: f64,
    pub engine_sound: String,
    /// Input action that drives forward (from the input map).
    pub drive_action: String,
    pub brake_action: String,
}

#[derive(Debug, Clone)]
pub struct DestructiblesConfig {
    pub id: String,
    pub props: Vec<Destructible>,
    pub vehicles: Vec<Vehicle>,
    /// Global debris pool cap (hard budget for iGPU machines).
    pub debris_budget: f64,
    pub debris_gravity: f64,
}

fn s(v: &Json, k: &str) -> String {
    v.get(k).and_then(Json::as_str).unwrap_or("").to_string()
}
fn n(v: &Json, k: &str, d: f64) -> f64 {
    v.get(k).and_then(Json::as_f64).unwrap_or(d)
}
fn arr(v: &Json, k: &str) -> Vec<Json> {
    v.get(k).and_then(Json::as_array).map(|a| a.to_vec()).unwrap_or_default()
}

impl Destructible {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("prefab", self.prefab.clone().into()),
            ("max_health", self.max_health.into()),
            ("stages", self.stages.into()),
            ("broken_prefab", self.broken_prefab.clone().into()),
            ("debris", Json::Array(self.debris.iter().map(|d| Json::obj([
                ("prefab", d.prefab.clone().into()),
                ("count", d.count.into()),
                ("spread", d.spread.into()),
                ("lifetime", d.lifetime.into()),
            ])).collect())),
            ("debris_pool", self.debris_pool.into()),
            ("break_sound", self.break_sound.clone().into()),
            ("hit_sound", self.hit_sound.clone().into()),
            ("drops_item", self.drops_item.clone().into()),
            ("drops_count", self.drops_count.into()),
            ("sets_flag", self.sets_flag.clone().into()),
            ("explosive", self.explosive.into()),
            ("explosion_radius", self.explosion_radius.into()),
            ("explosion_damage", self.explosion_damage.into()),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            id: s(v, "id"),
            prefab: s(v, "prefab"),
            max_health: n(v, "max_health", 30.0),
            stages: n(v, "stages", 1.0),
            broken_prefab: s(v, "broken_prefab"),
            debris: arr(v, "debris").iter().map(|x| DebrisPiece {
                prefab: s(x, "prefab"),
                count: n(x, "count", 3.0),
                spread: n(x, "spread", 1.5),
                lifetime: n(x, "lifetime", 4.0),
            }).collect(),
            debris_pool: n(v, "debris_pool", 24.0),
            break_sound: s(v, "break_sound"),
            hit_sound: s(v, "hit_sound"),
            drops_item: s(v, "drops_item"),
            drops_count: n(v, "drops_count", 1.0),
            sets_flag: s(v, "sets_flag"),
            explosive: v.get("explosive").and_then(Json::as_bool).unwrap_or(false),
            explosion_radius: n(v, "explosion_radius", 5.0),
            explosion_damage: n(v, "explosion_damage", 60.0),
        }
    }
    /// Damage stage for a health fraction: 0 = intact ... `stages` = destroyed.
    pub fn stage_at(&self, hp_fraction: f64) -> f64 {
        let frac = hp_fraction.clamp(0.0, 1.0);
        if frac <= 0.0 {
            return self.stages;
        }
        let stages = self.stages.max(1.0);
        ((1.0 - frac) * stages).ceil().min(stages)
    }
}
impl Vehicle {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("name", self.name.clone().into()),
            ("prefab", self.prefab.clone().into()),
            ("kind", self.kind.clone().into()),
            ("max_speed", self.max_speed.into()),
            ("acceleration", self.acceleration.into()),
            ("turn_rate", self.turn_rate.into()),
            ("grip", self.grip.into()),
            ("mass", self.mass.into()),
            ("camera_distance", self.camera_distance.into()),
            ("engine_sound", self.engine_sound.clone().into()),
            ("drive_action", self.drive_action.clone().into()),
            ("brake_action", self.brake_action.clone().into()),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            id: s(v, "id"),
            name: s(v, "name"),
            prefab: s(v, "prefab"),
            kind: { let k = s(v, "kind"); if k.is_empty() { "car".into() } else { k } },
            max_speed: n(v, "max_speed", 18.0),
            acceleration: n(v, "acceleration", 8.0),
            turn_rate: n(v, "turn_rate", 1.8),
            grip: n(v, "grip", 0.85),
            mass: n(v, "mass", 900.0),
            camera_distance: n(v, "camera_distance", 8.0),
            engine_sound: s(v, "engine_sound"),
            drive_action: { let a = s(v, "drive_action"); if a.is_empty() { "move".into() } else { a } },
            brake_action: s(v, "brake_action"),
        }
    }
}

impl Default for DestructiblesConfig {
    fn default() -> Self {
        Self {
            id: "destructibles".to_string(),
            props: Vec::new(),
            vehicles: Vec::new(),
            debris_budget: 160.0,
            debris_gravity: 9.8,
        }
    }
}
impl DestructiblesConfig {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.destructibles.v1".into()),
            ("id", self.id.clone().into()),
            ("props", Json::Array(self.props.iter().map(Destructible::to_json).collect())),
            ("vehicles", Json::Array(self.vehicles.iter().map(Vehicle::to_json).collect())),
            ("debris_budget", self.debris_budget.into()),
            ("debris_gravity", self.debris_gravity.into()),
        ])
    }
    pub fn from_json(val: &Json) -> Result<Self, String> {
        let mut c = Self::default();
        let id = s(val, "id");
        if !id.is_empty() { c.id = id; }
        c.props = arr(val, "props").iter().map(Destructible::from_json).collect();
        c.vehicles = arr(val, "vehicles").iter().map(Vehicle::from_json).collect();
        c.debris_budget = n(val, "debris_budget", 160.0);
        c.debris_gravity = n(val, "debris_gravity", 9.8);
        Ok(c)
    }
    pub fn prop(&self, id: &str) -> Option<&Destructible> {
        self.props.iter().find(|p| p.id == id)
    }
    pub fn vehicle(&self, id: &str) -> Option<&Vehicle> {
        self.vehicles.iter().find(|v| v.id == id)
    }
    pub fn validate(&self) -> Vec<String> {
        let mut issues = Vec::new();
        let mut seen = std::collections::HashSet::new();
        for p in &self.props {
            if p.id.is_empty() {
                issues.push("error: destructible prop without an id".to_string());
            } else if !seen.insert(p.id.as_str()) {
                issues.push(format!("error: duplicate prop id '{}'", p.id));
            }
            if p.max_health <= 0.0 {
                issues.push(format!("warning: prop '{}' has no health", p.id));
            }
            if p.debris.is_empty() && p.broken_prefab.is_empty() {
                issues.push(format!("warning: prop '{}' has no debris or broken prefab", p.id));
            }
        }
        let total_pool: f64 = self.props.iter().map(|p| p.debris_pool).sum();
        if total_pool > self.debris_budget && self.debris_budget > 0.0 {
            issues.push(format!(
                "warning: debris pools ({total_pool}) exceed the global budget ({})",
                self.debris_budget
            ));
        }
        for v in &self.vehicles {
            if v.max_speed <= 0.0 {
                issues.push(format!("warning: vehicle '{}' has no top speed", v.id));
            }
        }
        issues
    }
    /// Simulates breaking one prop: damage stage, debris spawn plan (clamped
    /// to the pool), drops, flags and explosion chain info.
    pub fn simulate_break(&self, prop_id: &str, damage: f64) -> Json {
        let Some(p) = self.prop(prop_id) else {
            return Json::obj([("error", format!("unknown prop '{prop_id}'").into())]);
        };
        let health_after = (p.max_health - damage).max(0.0);
        let frac = if p.max_health > 0.0 { health_after / p.max_health } else { 0.0 };
        let destroyed = health_after <= 0.0;
        let mut debris_plan: Vec<Json> = Vec::new();
        let mut pooled = 0.0;
        if destroyed {
            for d in &p.debris {
                let take = d.count.min((p.debris_pool - pooled).max(0.0));
                pooled += take;
                debris_plan.push(Json::obj([
                    ("prefab", d.prefab.clone().into()),
                    ("count", take.into()),
                    ("spread", d.spread.into()),
                    ("lifetime", d.lifetime.into()),
                ]));
            }
        }
        Json::obj([
            ("prop", p.id.clone().into()),
            ("prefab", p.prefab.clone().into()),
            ("health_before", p.max_health.into()),
            ("damage", damage.into()),
            ("health_after", health_after.into()),
            ("stage", p.stage_at(frac).into()),
            ("destroyed", destroyed.into()),
            ("broken_prefab", if destroyed { p.broken_prefab.clone() } else { String::new() }.into()),
            ("break_sound", if destroyed { p.break_sound.clone() } else { String::new() }.into()),
            ("hit_sound", if destroyed { String::new() } else { p.hit_sound.clone() }.into()),
            ("debris", Json::Array(debris_plan)),
            ("debris_pooled", pooled.into()),
            ("drops_item", if destroyed { p.drops_item.clone() } else { String::new() }.into()),
            ("drops_count", if destroyed { p.drops_count } else { 0.0 }.into()),
            ("sets_flag", if destroyed { p.sets_flag.clone() } else { String::new() }.into()),
            ("explosive", (destroyed && p.explosive).into()),
            ("explosion_radius", if destroyed && p.explosive { p.explosion_radius } else { 0.0 }.into()),
            ("explosion_damage", if destroyed && p.explosive { p.explosion_damage } else { 0.0 }.into()),
        ])
    }
    /// Drive model preview: speed after `seconds` of full throttle from rest.
    pub fn drive_preview(&self, vehicle_id: &str, seconds: f64) -> Json {
        let Some(v) = self.vehicle(vehicle_id) else {
            return Json::obj([("error", format!("unknown vehicle '{vehicle_id}'").into())]);
        };
        let mut speed = 0.0f64;
        let mut distance = 0.0f64;
        let dt = 0.05;
        let mut t = 0.0;
        while t < seconds.max(0.0) {
            speed = (speed + v.acceleration * dt).min(v.max_speed);
            distance += speed * dt;
            t += dt;
        }
        Json::obj([
            ("vehicle", v.id.clone().into()),
            ("name", v.name.clone().into()),
            ("kind", v.kind.clone().into()),
            ("seconds", seconds.into()),
            ("speed", speed.into()),
            ("speed_kmh", (speed * 3.6).into()),
            ("distance", distance.into()),
            ("turn_rate", v.turn_rate.into()),
            ("grip", v.grip.into()),
            ("mass", v.mass.into()),
            ("camera_distance", v.camera_distance.into()),
        ])
    }
    pub fn preset(name: &str) -> Self {
        let mut c = Self::default();
        let debris = |prefab: &str, count: f64, spread: f64| DebrisPiece {
            prefab: prefab.into(),
            count,
            spread,
            lifetime: 4.0,
        };
        c.props = vec![
            Destructible {
                id: "wooden_crate".into(),
                prefab: "crate".into(),
                max_health: 25.0,
                stages: 2.0,
                broken_prefab: "crate_broken".into(),
                debris: vec![debris("plank", 4.0, 1.2)],
                debris_pool: 24.0,
                break_sound: "assets/sounds/crate_break.wav".into(),
                hit_sound: "assets/sounds/crate_hit.wav".into(),
                drops_item: "health_potion".into(),
                drops_count: 1.0,
                sets_flag: "crate_opened".into(),
                explosive: false,
                explosion_radius: 0.0,
                explosion_damage: 0.0,
            },
            Destructible {
                id: "stone_wall".into(),
                prefab: "wall".into(),
                max_health: 120.0,
                stages: 3.0,
                broken_prefab: "rubble".into(),
                debris: vec![debris("chunk", 8.0, 2.0)],
                debris_pool: 40.0,
                break_sound: "assets/sounds/stone_break.wav".into(),
                hit_sound: "assets/sounds/stone_hit.wav".into(),
                drops_item: String::new(),
                drops_count: 0.0,
                sets_flag: "wall_broken".into(),
                explosive: false,
                explosion_radius: 0.0,
                explosion_damage: 0.0,
            },
            Destructible {
                id: "powder_barrel".into(),
                prefab: "barrel".into(),
                max_health: 15.0,
                stages: 1.0,
                broken_prefab: String::new(),
                debris: vec![debris("splinter", 5.0, 2.5)],
                debris_pool: 24.0,
                break_sound: "assets/sounds/explosion.wav".into(),
                hit_sound: "assets/sounds/barrel_hit.wav".into(),
                drops_item: String::new(),
                drops_count: 0.0,
                sets_flag: "barrel_exploded".into(),
                explosive: true,
                explosion_radius: 6.0,
                explosion_damage: 80.0,
            },
        ];
        c.vehicles = vec![
            Vehicle {
                id: "pickup".into(),
                name: "Pickup Truck".into(),
                prefab: "pickup".into(),
                kind: "car".into(),
                max_speed: 22.0,
                acceleration: 9.0,
                turn_rate: 1.7,
                grip: 0.85,
                mass: 1100.0,
                camera_distance: 9.0,
                engine_sound: "assets/sounds/engine.wav".into(),
                drive_action: "move".into(),
                brake_action: "brake".into(),
            },
            Vehicle {
                id: "mine_cart".into(),
                name: "Mine Cart".into(),
                prefab: "cart".into(),
                kind: "cart".into(),
                max_speed: 10.0,
                acceleration: 6.0,
                turn_rate: 2.4,
                grip: 0.95,
                mass: 320.0,
                camera_distance: 7.0,
                engine_sound: String::new(),
                drive_action: "move".into(),
                brake_action: "brake".into(),
            },
        ];
        let _ = name;
        c
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn preset_roundtrips() {
        let c = DestructiblesConfig::preset("default");
        let j = c.to_json();
        let back = DestructiblesConfig::from_json(&j).unwrap();
        assert_eq!(back.props.len(), 3);
        assert_eq!(back.vehicles.len(), 2);
        assert_eq!(j.get("format").and_then(Json::as_str), Some("neon.destructibles.v1"));
        assert!(back.validate().iter().all(|i| !i.starts_with("error:")));
    }
    #[test]
    fn break_simulation_stages_and_explosion() {
        let c = DestructiblesConfig::preset("default");
        let hit = c.simulate_break("wooden_crate", 10.0);
        assert_eq!(hit.get("destroyed").and_then(Json::as_bool), Some(false));
        assert_eq!(hit.get("stage").and_then(Json::as_f64), Some(1.0));
        let smashed = c.simulate_break("powder_barrel", 99.0);
        assert_eq!(smashed.get("destroyed").and_then(Json::as_bool), Some(true));
        assert_eq!(smashed.get("explosive").and_then(Json::as_bool), Some(true));
        assert_eq!(smashed.get("explosion_damage").and_then(Json::as_f64), Some(80.0));
        assert_eq!(smashed.get("sets_flag").and_then(Json::as_str), Some("barrel_exploded"));
    }
    #[test]
    fn drive_preview_caps_at_top_speed() {
        let c = DestructiblesConfig::preset("default");
        let far = c.drive_preview("pickup", 30.0);
        assert_eq!(far.get("speed").and_then(Json::as_f64), Some(22.0));
        let near = c.drive_preview("pickup", 0.5);
        assert!(near.get("speed").and_then(Json::as_f64).unwrap() < 22.0);
    }
}
