//! Combat & Boss Designer model (`neon.combat.v1`).
//!
//! Fighters with melee combos, ranged weapons, abilities and cooldowns, plus
//! boss phases. Everything is data: the runtime picks the fighter by id (for
//! example an NPC or a boss), drives the skeletal animation state machine with
//! the `anim_state` values listed here, and applies damage numbers / hit
//! effects using the style settings. No combat code needed in C++.

use crate::dialogue::eval_compare;
use crate::Json;
use std::collections::HashMap;

#[derive(Debug, Clone)]
pub struct Weapon {
    pub id: String,
    pub name: String,
    /// `melee` | `ranged`
    pub kind: String,
    pub damage: f32,
    /// Seconds between swings/shots.
    pub cooldown: f32,
    /// Reach in meters (melee) or projectile speed (ranged).
    pub range: f32,
    /// Animation state machine state played on attack.
    pub anim_state: String,
    pub sound: String,
    /// Ranged only: projectile prefab name.
    pub projectile: String,
    pub ammo: String,
}

#[derive(Debug, Clone)]
pub struct Ability {
    pub id: String,
    pub name: String,
    pub cooldown: f32,
    pub damage: f32,
    /// `damage` | `heal` | `buff` | `dash` | `stun`
    pub effect: String,
    pub duration: f32,
    pub anim_state: String,
    pub sound: String,
    /// TriggerGraph flag set when the ability lands (quest/boss hooks).
    pub sets_flag: String,
}

#[derive(Debug, Clone)]
pub struct ComboStep {
    pub input: String,
    pub damage: f32,
    pub anim_state: String,
    /// Finisher step multiplier (last hit of a chain).
    pub finisher: bool,
}

#[derive(Debug, Clone)]
pub struct BossPhase {
    pub id: String,
    pub name: String,
    /// Phase is active while HP fraction is at or below this (0..1).
    pub hp_below: f32,
    pub attack_mult: f32,
    pub speed_mult: f32,
    /// Ability ids unlocked in this phase (comma list in JSON: array).
    pub abilities: Vec<String>,
    pub message: String,
    /// Flag set when the boss enters this phase.
    pub sets_flag: String,
}

#[derive(Debug, Clone)]
pub struct Fighter {
    pub id: String,
    pub name: String,
    /// `player` | `npc` | `boss`
    pub role: String,
    pub max_health: f32,
    pub move_speed: f32,
    pub attack_range: f32,
    /// NPC id this fighter is attached to (NPC Creator), empty = standalone.
    pub npc_id: String,
    /// Idle / move animation states for the state machine hookup.
    pub idle_state: String,
    pub move_state: String,
    pub hurt_state: String,
    pub death_state: String,
    pub weapons: Vec<Weapon>,
    pub abilities: Vec<Ability>,
    pub combo: Vec<ComboStep>,
    pub phases: Vec<BossPhase>,
}

#[derive(Debug, Clone)]
pub struct CombatConfig {
    pub id: String,
    pub fighters: Vec<Fighter>,
    /// Damage number styling.
    pub damage_numbers: bool,
    pub damage_color: String,
    pub crit_color: String,
    pub heal_color: String,
    pub damage_font_size: f32,
    pub hit_stop: f32,
    pub screen_shake: f32,
    /// Hit effect prefab spawned on impact (empty = none).
    pub hit_effect: String,
    pub crit_chance: f32,
    pub crit_mult: f32,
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
fn strs(v: &Json, k: &str) -> Vec<String> {
    arr(v, k).iter().filter_map(Json::as_str).map(|x| x.to_string()).collect()
}
fn jarr(items: &[String]) -> Json {
    Json::Array(items.iter().map(|x| x.clone().into()).collect())
}

impl Weapon {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("name", self.name.clone().into()),
            ("kind", self.kind.clone().into()),
            ("damage", (self.damage as f64).into()),
            ("cooldown", (self.cooldown as f64).into()),
            ("range", (self.range as f64).into()),
            ("anim_state", self.anim_state.clone().into()),
            ("sound", self.sound.clone().into()),
            ("projectile", self.projectile.clone().into()),
            ("ammo", self.ammo.clone().into()),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            id: s(v, "id"),
            name: s(v, "name"),
            kind: { let k = s(v, "kind"); if k.is_empty() { "melee".into() } else { k } },
            damage: n(v, "damage", 10.0) as f32,
            cooldown: n(v, "cooldown", 0.5) as f32,
            range: n(v, "range", 2.0) as f32,
            anim_state: s(v, "anim_state"),
            sound: s(v, "sound"),
            projectile: s(v, "projectile"),
            ammo: s(v, "ammo"),
        }
    }
}
impl Ability {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("name", self.name.clone().into()),
            ("cooldown", (self.cooldown as f64).into()),
            ("damage", (self.damage as f64).into()),
            ("effect", self.effect.clone().into()),
            ("duration", (self.duration as f64).into()),
            ("anim_state", self.anim_state.clone().into()),
            ("sound", self.sound.clone().into()),
            ("sets_flag", self.sets_flag.clone().into()),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            id: s(v, "id"),
            name: s(v, "name"),
            cooldown: n(v, "cooldown", 5.0) as f32,
            damage: n(v, "damage", 0.0) as f32,
            effect: { let e = s(v, "effect"); if e.is_empty() { "damage".into() } else { e } },
            duration: n(v, "duration", 0.0) as f32,
            anim_state: s(v, "anim_state"),
            sound: s(v, "sound"),
            sets_flag: s(v, "sets_flag"),
        }
    }
}
impl ComboStep {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("input", self.input.clone().into()),
            ("damage", (self.damage as f64).into()),
            ("anim_state", self.anim_state.clone().into()),
            ("finisher", self.finisher.into()),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            input: s(v, "input"),
            damage: n(v, "damage", 10.0) as f32,
            anim_state: s(v, "anim_state"),
            finisher: v.get("finisher").and_then(Json::as_bool).unwrap_or(false),
        }
    }
}
impl BossPhase {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("name", self.name.clone().into()),
            ("hp_below", (self.hp_below as f64).into()),
            ("attack_mult", (self.attack_mult as f64).into()),
            ("speed_mult", (self.speed_mult as f64).into()),
            ("abilities", jarr(&self.abilities)),
            ("message", self.message.clone().into()),
            ("sets_flag", self.sets_flag.clone().into()),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            id: s(v, "id"),
            name: s(v, "name"),
            hp_below: n(v, "hp_below", 1.0) as f32,
            attack_mult: n(v, "attack_mult", 1.0) as f32,
            speed_mult: n(v, "speed_mult", 1.0) as f32,
            abilities: strs(v, "abilities"),
            message: s(v, "message"),
            sets_flag: s(v, "sets_flag"),
        }
    }
}
impl Fighter {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("name", self.name.clone().into()),
            ("role", self.role.clone().into()),
            ("max_health", (self.max_health as f64).into()),
            ("move_speed", (self.move_speed as f64).into()),
            ("attack_range", (self.attack_range as f64).into()),
            ("npc_id", self.npc_id.clone().into()),
            ("idle_state", self.idle_state.clone().into()),
            ("move_state", self.move_state.clone().into()),
            ("hurt_state", self.hurt_state.clone().into()),
            ("death_state", self.death_state.clone().into()),
            ("weapons", Json::Array(self.weapons.iter().map(Weapon::to_json).collect())),
            ("abilities", Json::Array(self.abilities.iter().map(Ability::to_json).collect())),
            ("combo", Json::Array(self.combo.iter().map(ComboStep::to_json).collect())),
            ("phases", Json::Array(self.phases.iter().map(BossPhase::to_json).collect())),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            id: s(v, "id"),
            name: s(v, "name"),
            role: { let r = s(v, "role"); if r.is_empty() { "npc".into() } else { r } },
            max_health: n(v, "max_health", 100.0) as f32,
            move_speed: n(v, "move_speed", 4.0) as f32,
            attack_range: n(v, "attack_range", 2.0) as f32,
            npc_id: s(v, "npc_id"),
            idle_state: { let x = s(v, "idle_state"); if x.is_empty() { "idle".into() } else { x } },
            move_state: { let x = s(v, "move_state"); if x.is_empty() { "run".into() } else { x } },
            hurt_state: { let x = s(v, "hurt_state"); if x.is_empty() { "hurt".into() } else { x } },
            death_state: { let x = s(v, "death_state"); if x.is_empty() { "death".into() } else { x } },
            weapons: arr(v, "weapons").iter().map(Weapon::from_json).collect(),
            abilities: arr(v, "abilities").iter().map(Ability::from_json).collect(),
            combo: arr(v, "combo").iter().map(ComboStep::from_json).collect(),
            phases: arr(v, "phases").iter().map(BossPhase::from_json).collect(),
        }
    }
    /// Active boss phase for an HP fraction (first phase whose threshold the
    /// fraction is at/below). Non-bosses have no phases.
    pub fn phase_at(&self, hp_fraction: f32) -> Option<&BossPhase> {
        // Most-progressed matching phase: the applicable phase with the
        // lowest hp_below threshold still >= the current fraction.
        self.phases
            .iter()
            .filter(|p| hp_fraction <= p.hp_below + 1e-6)
            .min_by(|a, b| a.hp_below.partial_cmp(&b.hp_below).unwrap_or(std::cmp::Ordering::Equal))
    }
}

impl Default for CombatConfig {
    fn default() -> Self {
        Self {
            id: "combat".to_string(),
            fighters: Vec::new(),
            damage_numbers: true,
            damage_color: "#ffd166".to_string(),
            crit_color: "#ff5964".to_string(),
            heal_color: "#7bd88f".to_string(),
            damage_font_size: 20.0,
            hit_stop: 0.05,
            screen_shake: 0.15,
            hit_effect: String::new(),
            crit_chance: 0.1,
            crit_mult: 2.0,
        }
    }
}
impl CombatConfig {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.combat.v1".into()),
            ("id", self.id.clone().into()),
            ("fighters", Json::Array(self.fighters.iter().map(Fighter::to_json).collect())),
            ("damage_numbers", self.damage_numbers.into()),
            ("damage_color", self.damage_color.clone().into()),
            ("crit_color", self.crit_color.clone().into()),
            ("heal_color", self.heal_color.clone().into()),
            ("damage_font_size", (self.damage_font_size as f64).into()),
            ("hit_stop", (self.hit_stop as f64).into()),
            ("screen_shake", (self.screen_shake as f64).into()),
            ("hit_effect", self.hit_effect.clone().into()),
            ("crit_chance", (self.crit_chance as f64).into()),
            ("crit_mult", (self.crit_mult as f64).into()),
        ])
    }
    pub fn from_json(val: &Json) -> Result<Self, String> {
        let mut c = Self::default();
        let id = s(val, "id");
        if !id.is_empty() { c.id = id; }
        c.fighters = arr(val, "fighters").iter().map(Fighter::from_json).collect();
        c.damage_numbers = val.get("damage_numbers").and_then(Json::as_bool).unwrap_or(true);
        for (key, dst) in [
            ("damage_color", &mut c.damage_color),
            ("crit_color", &mut c.crit_color),
            ("heal_color", &mut c.heal_color),
            ("hit_effect", &mut c.hit_effect),
        ] {
            let v = s(val, key);
            if !v.is_empty() { *dst = v; }
        }
        c.damage_font_size = n(val, "damage_font_size", 20.0) as f32;
        c.hit_stop = n(val, "hit_stop", 0.05) as f32;
        c.screen_shake = n(val, "screen_shake", 0.15) as f32;
        c.crit_chance = n(val, "crit_chance", 0.1) as f32;
        c.crit_mult = n(val, "crit_mult", 2.0) as f32;
        Ok(c)
    }
    pub fn fighter(&self, id: &str) -> Option<&Fighter> {
        self.fighters.iter().find(|f| f.id == id)
    }
    pub fn validate(&self) -> Vec<String> {
        let mut issues = Vec::new();
        let mut seen = std::collections::HashSet::new();
        for f in &self.fighters {
            if f.id.is_empty() {
                issues.push("error: fighter without an id".to_string());
            } else if !seen.insert(f.id.as_str()) {
                issues.push(format!("error: duplicate fighter id '{}'", f.id));
            }
            if f.max_health <= 0.0 {
                issues.push(format!("warning: fighter '{}' has no health", f.id));
            }
            if f.role == "boss" && f.phases.is_empty() {
                issues.push(format!("warning: boss '{}' has no phases", f.id));
            }
            for w in &f.weapons {
                if w.cooldown <= 0.0 {
                    issues.push(format!("warning: weapon '{}' cooldown must be positive", w.id));
                }
            }
            for p in &f.phases {
                if !(0.0..=1.0).contains(&p.hp_below) {
                    issues.push(format!("warning: phase '{}' hp_below must be 0..1", p.id));
                }
            }
        }
        if self.crit_chance < 0.0 || self.crit_chance > 1.0 {
            issues.push("warning: crit_chance must be 0..1".to_string());
        }
        issues
    }
    /// Simulates one fight exchange for the IDE preview: picks the fighter,
    /// applies its current boss phase multipliers, and returns the full combat
    /// sheet as JSON (weapons, abilities with cooldowns, combo chain, phase).
    pub fn simulate(&self, fighter_id: &str, hp_fraction: f32, flags: &HashMap<String, String>) -> Json {
        let Some(f) = self.fighter(fighter_id) else {
            return Json::obj([("error", format!("unknown fighter '{fighter_id}'").into())]);
        };
        let frac = hp_fraction.clamp(0.0, 1.0);
        let phase = f.phase_at(frac);
        let (atk_mult, spd_mult) = phase.map(|p| (p.attack_mult, p.speed_mult)).unwrap_or((1.0, 1.0));
        let unlocked: Vec<&Ability> = f
            .abilities
            .iter()
            .filter(|a| {
                phase.map(|p| p.abilities.is_empty() || p.abilities.iter().any(|id| id == &a.id)).unwrap_or(true)
            })
            .collect();
        let flag_ok = |flag: &str, op: &str, expect: &str| -> bool {
            let cur = flags.get(flag).map(|x| x.as_str()).unwrap_or("");
            eval_compare(cur, op, expect)
        };
        let _ = flag_ok;
        Json::obj([
            ("fighter", f.id.clone().into()),
            ("name", f.name.clone().into()),
            ("role", f.role.clone().into()),
            ("health", ((f.max_health * frac) as f64).into()),
            ("max_health", (f.max_health as f64).into()),
            ("hp_fraction", (frac as f64).into()),
            ("move_speed", ((f.move_speed * spd_mult) as f64).into()),
            ("phase", phase.map(|p| p.id.clone()).unwrap_or_default().into()),
            ("phase_name", phase.map(|p| p.name.clone()).unwrap_or_default().into()),
            ("phase_message", phase.map(|p| p.message.clone()).unwrap_or_default().into()),
            ("attack_mult", (atk_mult as f64).into()),
            ("idle_state", f.idle_state.clone().into()),
            ("move_state", f.move_state.clone().into()),
            ("hurt_state", f.hurt_state.clone().into()),
            ("death_state", f.death_state.clone().into()),
            ("weapons", Json::Array(f.weapons.iter().map(|w| Json::obj([
                ("id", w.id.clone().into()),
                ("name", w.name.clone().into()),
                ("kind", w.kind.clone().into()),
                ("damage", ((w.damage * atk_mult) as f64).into()),
                ("cooldown", (w.cooldown as f64).into()),
                ("range", (w.range as f64).into()),
                ("anim_state", w.anim_state.clone().into()),
                ("sound", w.sound.clone().into()),
                ("projectile", w.projectile.clone().into()),
            ])).collect())),
            ("abilities", Json::Array(unlocked.iter().map(|a| Json::obj([
                ("id", a.id.clone().into()),
                ("name", a.name.clone().into()),
                ("cooldown", (a.cooldown as f64).into()),
                ("damage", ((a.damage * atk_mult) as f64).into()),
                ("effect", a.effect.clone().into()),
                ("anim_state", a.anim_state.clone().into()),
                ("sound", a.sound.clone().into()),
                ("sets_flag", a.sets_flag.clone().into()),
            ])).collect())),
            ("combo", Json::Array(f.combo.iter().map(|c| Json::obj([
                ("input", c.input.clone().into()),
                ("damage", ((c.damage * atk_mult) as f64).into()),
                ("anim_state", c.anim_state.clone().into()),
                ("finisher", c.finisher.into()),
            ])).collect())),
            ("damage_numbers", self.damage_numbers.into()),
            ("hit_effect", self.hit_effect.clone().into()),
            ("crit_chance", (self.crit_chance as f64).into()),
            ("crit_mult", (self.crit_mult as f64).into()),
        ])
    }
    pub fn preset(name: &str) -> Self {
        let mut c = Self::default();
        match name {
            "boss" => {
                c.fighters = vec![
                    Fighter {
                        id: "cellar_boss".into(),
                        name: "Rat King".into(),
                        role: "boss".into(),
                        max_health: 1200.0,
                        move_speed: 3.2,
                        attack_range: 2.6,
                        npc_id: "rat_king".into(),
                        idle_state: "idle".into(),
                        move_state: "run".into(),
                        hurt_state: "hurt".into(),
                        death_state: "death".into(),
                        weapons: vec![Weapon {
                            id: "claw_swipe".into(),
                            name: "Claw Swipe".into(),
                            kind: "melee".into(),
                            damage: 24.0,
                            cooldown: 0.9,
                            range: 2.6,
                            anim_state: "attack_claw".into(),
                            sound: "assets/sounds/claw.wav".into(),
                            projectile: String::new(),
                            ammo: String::new(),
                        }],
                        abilities: vec![
                            Ability {
                                id: "summon_rats".into(),
                                name: "Summon Rats".into(),
                                cooldown: 12.0,
                                damage: 0.0,
                                effect: "buff".into(),
                                duration: 10.0,
                                anim_state: "summon".into(),
                                sound: "assets/sounds/squeak.wav".into(),
                                sets_flag: "boss_rats_summoned".into(),
                            },
                            Ability {
                                id: "tail_sweep".into(),
                                name: "Tail Sweep".into(),
                                cooldown: 6.0,
                                damage: 40.0,
                                effect: "damage".into(),
                                duration: 0.0,
                                anim_state: "attack_tail".into(),
                                sound: "assets/sounds/sweep.wav".into(),
                                sets_flag: String::new(),
                            },
                        ],
                        combo: vec![
                            ComboStep { input: "attack".into(), damage: 24.0, anim_state: "attack_claw".into(), finisher: false },
                            ComboStep { input: "attack".into(), damage: 24.0, anim_state: "attack_claw2".into(), finisher: false },
                            ComboStep { input: "attack".into(), damage: 48.0, anim_state: "attack_tail".into(), finisher: true },
                        ],
                        phases: vec![
                            BossPhase {
                                id: "phase_1".into(),
                                name: "Cautious".into(),
                                hp_below: 1.0,
                                attack_mult: 1.0,
                                speed_mult: 1.0,
                                abilities: vec!["tail_sweep".into()],
                                message: "The Rat King circles you...".into(),
                                sets_flag: "boss_phase_1".into(),
                            },
                            BossPhase {
                                id: "phase_2".into(),
                                name: "Enraged".into(),
                                hp_below: 0.5,
                                attack_mult: 1.5,
                                speed_mult: 1.3,
                                abilities: vec!["summon_rats".into(), "tail_sweep".into()],
                                message: "The Rat King shrieks and calls its swarm!".into(),
                                sets_flag: "boss_phase_2".into(),
                            },
                            BossPhase {
                                id: "phase_3".into(),
                                name: "Desperate".into(),
                                hp_below: 0.2,
                                attack_mult: 2.0,
                                speed_mult: 1.6,
                                abilities: vec!["summon_rats".into(), "tail_sweep".into()],
                                message: "Cornered, the Rat King fights with everything it has!".into(),
                                sets_flag: "boss_phase_3".into(),
                            },
                        ],
                    },
                    Fighter {
                        id: "guard".into(),
                        name: "Town Guard".into(),
                        role: "npc".into(),
                        max_health: 180.0,
                        move_speed: 4.2,
                        attack_range: 2.0,
                        npc_id: "bram".into(),
                        idle_state: "idle".into(),
                        move_state: "run".into(),
                        hurt_state: "hurt".into(),
                        death_state: "death".into(),
                        weapons: vec![Weapon {
                            id: "sword".into(),
                            name: "Sword".into(),
                            kind: "melee".into(),
                            damage: 14.0,
                            cooldown: 0.7,
                            range: 2.0,
                            anim_state: "attack_sword".into(),
                            sound: "assets/sounds/swing.wav".into(),
                            projectile: String::new(),
                            ammo: String::new(),
                        }],
                        abilities: vec![Ability {
                            id: "shield_bash".into(),
                            name: "Shield Bash".into(),
                            cooldown: 8.0,
                            damage: 10.0,
                            effect: "stun".into(),
                            duration: 1.5,
                            anim_state: "shield_bash".into(),
                            sound: "assets/sounds/bash.wav".into(),
                            sets_flag: String::new(),
                        }],
                        combo: vec![
                            ComboStep { input: "attack".into(), damage: 14.0, anim_state: "attack_sword".into(), finisher: false },
                            ComboStep { input: "attack".into(), damage: 14.0, anim_state: "attack_sword2".into(), finisher: false },
                            ComboStep { input: "attack".into(), damage: 28.0, anim_state: "attack_finisher".into(), finisher: true },
                        ],
                        phases: Vec::new(),
                    },
                ];
            }
            _ => {
                c.fighters = vec![Fighter {
                    id: "hero".into(),
                    name: "Hero".into(),
                    role: "player".into(),
                    max_health: 120.0,
                    move_speed: 5.0,
                    attack_range: 2.0,
                    npc_id: String::new(),
                    idle_state: "idle".into(),
                    move_state: "run".into(),
                    hurt_state: "hurt".into(),
                    death_state: "death".into(),
                    weapons: vec![
                        Weapon {
                            id: "sword".into(),
                            name: "Sword".into(),
                            kind: "melee".into(),
                            damage: 16.0,
                            cooldown: 0.45,
                            range: 2.0,
                            anim_state: "attack_sword".into(),
                            sound: "assets/sounds/swing.wav".into(),
                            projectile: String::new(),
                            ammo: String::new(),
                        },
                        Weapon {
                            id: "bow".into(),
                            name: "Bow".into(),
                            kind: "ranged".into(),
                            damage: 12.0,
                            cooldown: 0.8,
                            range: 30.0,
                            anim_state: "attack_bow".into(),
                            sound: "assets/sounds/shot.wav".into(),
                            projectile: "arrow".into(),
                            ammo: "arrow".into(),
                        },
                    ],
                    abilities: vec![Ability {
                        id: "dash_strike".into(),
                        name: "Dash Strike".into(),
                        cooldown: 5.0,
                        damage: 22.0,
                        effect: "dash".into(),
                        duration: 0.0,
                        anim_state: "dash_attack".into(),
                        sound: "assets/sounds/dash.wav".into(),
                        sets_flag: String::new(),
                    }],
                    combo: vec![
                        ComboStep { input: "attack".into(), damage: 16.0, anim_state: "attack_sword".into(), finisher: false },
                        ComboStep { input: "attack".into(), damage: 16.0, anim_state: "attack_sword2".into(), finisher: false },
                        ComboStep { input: "attack".into(), damage: 32.0, anim_state: "attack_finisher".into(), finisher: true },
                    ],
                    phases: Vec::new(),
                }];
            }
        }
        c
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn preset_roundtrips() {
        let c = CombatConfig::preset("boss");
        let j = c.to_json();
        let back = CombatConfig::from_json(&j).unwrap();
        assert_eq!(back.fighters.len(), 2);
        assert_eq!(back.fighter("cellar_boss").unwrap().phases.len(), 3);
        assert_eq!(j.get("format").and_then(Json::as_str), Some("neon.combat.v1"));
    }
    #[test]
    fn boss_phase_multipliers_apply() {
        let c = CombatConfig::preset("boss");
        let calm = c.simulate("cellar_boss", 0.9, &HashMap::new());
        assert_eq!(calm.get("phase").and_then(Json::as_str), Some("phase_1"));
        assert_eq!(calm.get("attack_mult").and_then(Json::as_f64), Some(1.0));
        let enraged = c.simulate("cellar_boss", 0.3, &HashMap::new());
        assert_eq!(enraged.get("phase").and_then(Json::as_str), Some("phase_2"));
        assert_eq!(enraged.get("attack_mult").and_then(Json::as_f64), Some(1.5));
        let desperate = c.simulate("cellar_boss", 0.1, &HashMap::new());
        assert_eq!(desperate.get("phase").and_then(Json::as_str), Some("phase_3"));
        // Phase-gated ability: summon_rats only from phase 2 up.
        let calm_ab = calm.get("abilities").and_then(Json::as_array).unwrap();
        assert_eq!(calm_ab.len(), 1);
        let enr_ab = enraged.get("abilities").and_then(Json::as_array).unwrap();
        assert_eq!(enr_ab.len(), 2);
    }
    #[test]
    fn unknown_fighter_errors() {
        let c = CombatConfig::preset("default");
        let out = c.simulate("nope", 1.0, &HashMap::new());
        assert!(out.get("error").is_some());
    }
}
