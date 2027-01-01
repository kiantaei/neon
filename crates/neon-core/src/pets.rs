//! Pet & Companion AI model (`neon.pets.v1`) — mirror of the C++ engine
//! brain in `engine/ai/pet_companion.h`.
//!
//! Tameable pets that follow, sit, stay, fetch items, ride vehicles, or
//! attack on command. Everything is data: loyalty, speed, per-reaction
//! sounds, reaction flags, and emotion thresholds. Pets share the same
//! flags HashMap<String,String> as dialogue/quests (`pet_<id>_state`,
//! `pet_<id>_loyalty`, `pet_<id>_emotion`, `pet_<id>_tamed`, plus custom
//! reaction flags), so TriggerGraph and dialogue react to pets for free.
//!
//! Performance: decisions are throttled (0.25 s think timer), steering is
//! plain seek/arrive, far pets sleep, and follow uses a cheap teleport
//! catch-up beyond `teleport_range` — smooth on weak PCs and iGPU laptops.

use crate::Json;
use std::collections::HashMap;

pub type FlagMap = HashMap<String, String>;

#[derive(Debug, Clone)]
pub struct PetConfig {
    pub id: String,
    pub name: String,
    /// dog | cat | wolf | robot | dragon | custom
    pub species: String,
    /// Scene NPC this pet is attached to (optional).
    pub npc_id: String,
    /// Starting loyalty 0..1 (1 = perfectly obedient best friend).
    pub loyalty: f32,
    pub speed: f32,
    pub follow_distance: f32,
    /// Beyond this range a following pet teleports to catch up (cheap!).
    pub teleport_range: f32,
    pub attack_damage: f32,
    pub attack_range: f32,
    pub attack_cooldown: f32,
    /// Trust needed to tame (0..1).
    pub tame_threshold: f32,
    /// Trust gained per feed (petting gives 60%).
    pub tame_gain: f32,
    /// Loyalty lost per second while ignored.
    pub loyalty_decay: f32,
    pub tameable: bool,
    pub can_fetch: bool,
    pub can_ride: bool,
    pub can_attack: bool,
    /// Inventory item that tames 1.5x faster (optional).
    pub tame_item: String,
    /// Quest flag that must be "true" before taming works (optional).
    pub tame_flag: String,
    // Sounds (project-relative media paths, may be empty).
    pub sound_idle: String,
    pub sound_happy: String,
    pub sound_alert: String,
    pub sound_attack: String,
    pub sound_fetch: String,
    pub sound_return: String,
    pub sound_sit: String,
    // Reaction flags written on events (empty = pet_<id>_… default).
    pub flag_tamed: String,
    pub flag_fetched: String,
    pub flag_attacked: String,
    // Emotion thresholds.
    pub happy_above: f32,
    pub scared_below: f32,
    pub hungry_below: f32,
}

impl Default for PetConfig {
    fn default() -> Self {
        Self {
            id: String::new(),
            name: String::new(),
            species: "dog".into(),
            npc_id: String::new(),
            loyalty: 0.75,
            speed: 5.0,
            follow_distance: 2.2,
            teleport_range: 30.0,
            attack_damage: 12.0,
            attack_range: 2.0,
            attack_cooldown: 1.0,
            tame_threshold: 0.7,
            tame_gain: 0.25,
            loyalty_decay: 0.004,
            tameable: true,
            can_fetch: true,
            can_ride: true,
            can_attack: true,
            tame_item: String::new(),
            tame_flag: String::new(),
            sound_idle: String::new(),
            sound_happy: String::new(),
            sound_alert: String::new(),
            sound_attack: String::new(),
            sound_fetch: String::new(),
            sound_return: String::new(),
            sound_sit: String::new(),
            flag_tamed: String::new(),
            flag_fetched: String::new(),
            flag_attacked: String::new(),
            happy_above: 0.75,
            scared_below: 0.3,
            hungry_below: 0.35,
        }
    }
}

fn clamp01(v: f32) -> f32 {
    if v < 0.0 { 0.0 } else if v > 1.0 { 1.0 } else { v }
}

impl PetConfig {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("name", self.name.clone().into()),
            ("species", self.species.clone().into()),
            ("npc_id", self.npc_id.clone().into()),
            ("loyalty", (self.loyalty as f64).into()),
            ("speed", (self.speed as f64).into()),
            ("follow_distance", (self.follow_distance as f64).into()),
            ("teleport_range", (self.teleport_range as f64).into()),
            ("attack_damage", (self.attack_damage as f64).into()),
            ("attack_range", (self.attack_range as f64).into()),
            ("attack_cooldown", (self.attack_cooldown as f64).into()),
            ("tame_threshold", (self.tame_threshold as f64).into()),
            ("tame_gain", (self.tame_gain as f64).into()),
            ("loyalty_decay", (self.loyalty_decay as f64).into()),
            ("tameable", Json::Bool(self.tameable)),
            ("can_fetch", Json::Bool(self.can_fetch)),
            ("can_ride", Json::Bool(self.can_ride)),
            ("can_attack", Json::Bool(self.can_attack)),
            ("tame_item", self.tame_item.clone().into()),
            ("tame_flag", self.tame_flag.clone().into()),
            ("sounds", Json::obj([
                ("idle", self.sound_idle.clone().into()),
                ("happy", self.sound_happy.clone().into()),
                ("alert", self.sound_alert.clone().into()),
                ("attack", self.sound_attack.clone().into()),
                ("fetch", self.sound_fetch.clone().into()),
                ("return", self.sound_return.clone().into()),
                ("sit", self.sound_sit.clone().into()),
            ])),
            ("reactions", Json::obj([
                ("tamed", self.flag_tamed.clone().into()),
                ("fetched", self.flag_fetched.clone().into()),
                ("attacked", self.flag_attacked.clone().into()),
            ])),
            ("emotions", Json::obj([
                ("happy_above", (self.happy_above as f64).into()),
                ("scared_below", (self.scared_below as f64).into()),
                ("hungry_below", (self.hungry_below as f64).into()),
            ])),
        ])
    }

    pub fn from_json(v: &Json) -> Self {
        let mut c = PetConfig::default();
        if v.as_object().is_none() {
            return c;
        }
        let get_str = |key: &str| v.get(key).and_then(Json::as_str).unwrap_or("").to_string();
        let get_f32 = |key: &str, def: f32| v.get(key).and_then(Json::as_f32).unwrap_or(def);
        let get_bool = |key: &str, def: bool| v.get(key).and_then(Json::as_bool).unwrap_or(def);
        c.id = get_str("id");
        c.name = get_str("name");
        let sp = get_str("species");
        if !sp.is_empty() { c.species = sp; }
        c.npc_id = get_str("npc_id");
        c.loyalty = clamp01(get_f32("loyalty", 0.75));
        c.speed = get_f32("speed", 5.0);
        c.follow_distance = get_f32("follow_distance", 2.2);
        c.teleport_range = get_f32("teleport_range", 30.0);
        c.attack_damage = get_f32("attack_damage", 12.0);
        c.attack_range = get_f32("attack_range", 2.0);
        c.attack_cooldown = get_f32("attack_cooldown", 1.0);
        c.tame_threshold = clamp01(get_f32("tame_threshold", 0.7));
        c.tame_gain = get_f32("tame_gain", 0.25);
        c.loyalty_decay = get_f32("loyalty_decay", 0.004);
        c.tameable = get_bool("tameable", true);
        c.can_fetch = get_bool("can_fetch", true);
        c.can_ride = get_bool("can_ride", true);
        c.can_attack = get_bool("can_attack", true);
        c.tame_item = get_str("tame_item");
        c.tame_flag = get_str("tame_flag");
        if let Some(s) = v.get("sounds") {
            let gs = |k: &str| s.get(k).and_then(Json::as_str).unwrap_or("").to_string();
            c.sound_idle = gs("idle");
            c.sound_happy = gs("happy");
            c.sound_alert = gs("alert");
            c.sound_attack = gs("attack");
            c.sound_fetch = gs("fetch");
            c.sound_return = gs("return");
            c.sound_sit = gs("sit");
        }
        if let Some(r) = v.get("reactions") {
            let gs = |k: &str| r.get(k).and_then(Json::as_str).unwrap_or("").to_string();
            c.flag_tamed = gs("tamed");
            c.flag_fetched = gs("fetched");
            c.flag_attacked = gs("attacked");
        }
        if let Some(e) = v.get("emotions") {
            let gf = |k: &str, d: f32| e.get(k).and_then(Json::as_f32).unwrap_or(d);
            c.happy_above = clamp01(gf("happy_above", 0.75));
            c.scared_below = clamp01(gf("scared_below", 0.3));
            c.hungry_below = clamp01(gf("hungry_below", 0.35));
        }
        c
    }
}

#[derive(Debug, Clone)]
pub struct PetCollection {
    pub id: String,
    pub pets: Vec<PetConfig>,
}

impl Default for PetCollection {
    fn default() -> Self {
        Self { id: "pets".into(), pets: Vec::new() }
    }
}

impl PetCollection {
    pub fn pet(&self, pid: &str) -> Option<&PetConfig> {
        self.pets.iter().find(|p| p.id == pid)
    }

    pub fn validate(&self) -> Vec<String> {
        let mut issues = Vec::new();
        let mut seen = std::collections::HashSet::new();
        for p in &self.pets {
            if p.id.is_empty() {
                issues.push("error: pet without an id".into());
            } else if !seen.insert(p.id.clone()) {
                issues.push(format!("error: duplicate pet id '{}'", p.id));
            }
            if p.speed < 0.0 {
                issues.push(format!("error: pet '{}' speed must be >= 0", p.id));
            }
            if !(0.0..=1.0).contains(&p.loyalty) {
                issues.push(format!("warning: pet '{}' loyalty must be 0..1", p.id));
            }
            if !(0.0..=1.0).contains(&p.tame_threshold) {
                issues.push(format!("warning: pet '{}' tame_threshold must be 0..1", p.id));
            }
            if p.follow_distance < 0.0 {
                issues.push(format!("warning: pet '{}' follow_distance must be >= 0", p.id));
            }
        }
        issues
    }

    pub fn has_errors(&self) -> bool {
        self.validate().iter().any(|i| i.starts_with("error:"))
    }

    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.pets.v1".into()),
            ("id", self.id.clone().into()),
            (
                "pets",
                Json::Array(self.pets.iter().map(|p| p.to_json()).collect()),
            ),
        ])
    }

    pub fn from_json(v: &Json) -> Result<Self, String> {
        if v.as_object().is_none() {
            return Err("pet config must be a JSON object".into());
        }
        let mut c = PetCollection::default();
        if let Some(id) = v.get("id").and_then(Json::as_str) {
            if !id.is_empty() {
                c.id = id.to_string();
            }
        }
        if let Some(arr) = v.get("pets").and_then(Json::as_array) {
            for item in arr {
                c.pets.push(PetConfig::from_json(item));
            }
        }
        Ok(c)
    }

    pub fn presets() -> Vec<PetConfig> {
        vec![
            PetConfig {
                id: "buddy".into(),
                name: "Buddy".into(),
                species: "dog".into(),
                loyalty: 0.8,
                speed: 5.5,
                follow_distance: 2.0,
                attack_damage: 10.0,
                tame_item: "bone".into(),
                sound_idle: "assets/sounds/dog_idle.wav".into(),
                sound_happy: "assets/sounds/dog_happy.wav".into(),
                sound_alert: "assets/sounds/dog_bark.wav".into(),
                sound_attack: "assets/sounds/dog_bite.wav".into(),
                sound_fetch: "assets/sounds/dog_fetch.wav".into(),
                sound_return: "assets/sounds/dog_return.wav".into(),
                sound_sit: "assets/sounds/dog_sit.wav".into(),
                ..Default::default()
            },
            PetConfig {
                id: "miso".into(),
                name: "Miso".into(),
                species: "cat".into(),
                loyalty: 0.55,
                speed: 4.5,
                follow_distance: 1.6,
                attack_damage: 7.0,
                tame_threshold: 0.8,
                tame_gain: 0.2,
                tame_item: "fish".into(),
                sound_idle: "assets/sounds/cat_idle.wav".into(),
                sound_happy: "assets/sounds/cat_purr.wav".into(),
                sound_alert: "assets/sounds/cat_hiss.wav".into(),
                sound_attack: "assets/sounds/cat_scratch.wav".into(),
                sound_fetch: "assets/sounds/cat_fetch.wav".into(),
                sound_return: "assets/sounds/cat_return.wav".into(),
                sound_sit: "assets/sounds/cat_sit.wav".into(),
                ..Default::default()
            },
            PetConfig {
                id: "fang".into(),
                name: "Fang".into(),
                species: "wolf".into(),
                loyalty: 0.6,
                speed: 7.0,
                follow_distance: 2.6,
                attack_damage: 18.0,
                tame_threshold: 0.85,
                tame_item: "meat".into(),
                sound_idle: "assets/sounds/wolf_idle.wav".into(),
                sound_happy: "assets/sounds/wolf_happy.wav".into(),
                sound_alert: "assets/sounds/wolf_howl.wav".into(),
                sound_attack: "assets/sounds/wolf_bite.wav".into(),
                sound_fetch: "assets/sounds/wolf_fetch.wav".into(),
                sound_return: "assets/sounds/wolf_return.wav".into(),
                sound_sit: "assets/sounds/wolf_sit.wav".into(),
                ..Default::default()
            },
            PetConfig {
                id: "bolt".into(),
                name: "Bolt".into(),
                species: "robot".into(),
                tameable: false,
                loyalty: 0.95,
                speed: 6.0,
                follow_distance: 1.8,
                attack_damage: 14.0,
                sound_idle: "assets/sounds/robot_idle.wav".into(),
                sound_happy: "assets/sounds/robot_happy.wav".into(),
                sound_alert: "assets/sounds/robot_alert.wav".into(),
                sound_attack: "assets/sounds/robot_zap.wav".into(),
                sound_fetch: "assets/sounds/robot_fetch.wav".into(),
                sound_return: "assets/sounds/robot_return.wav".into(),
                sound_sit: "assets/sounds/robot_sit.wav".into(),
                ..Default::default()
            },
            PetConfig {
                id: "ember".into(),
                name: "Ember".into(),
                species: "dragon".into(),
                tameable: false,
                loyalty: 0.85,
                speed: 8.0,
                follow_distance: 3.0,
                attack_damage: 26.0,
                attack_range: 3.0,
                sound_idle: "assets/sounds/dragon_idle.wav".into(),
                sound_happy: "assets/sounds/dragon_happy.wav".into(),
                sound_alert: "assets/sounds/dragon_roar.wav".into(),
                sound_attack: "assets/sounds/dragon_fire.wav".into(),
                sound_fetch: "assets/sounds/dragon_fetch.wav".into(),
                sound_return: "assets/sounds/dragon_return.wav".into(),
                sound_sit: "assets/sounds/dragon_sit.wav".into(),
                ..Default::default()
            },
        ]
    }

    pub fn preset(name: &str) -> PetConfig {
        Self::presets()
            .into_iter()
            .find(|p| p.id == name || p.species == name)
            .unwrap_or_else(|| Self::presets().into_iter().next().unwrap())
    }
}

// ---------------------------------------------------------------------------
// Brain simulation (mirrors the C++ PetBrain tick-for-tick rules).
// ---------------------------------------------------------------------------

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PetState {
    Wild,
    Idle,
    Follow,
    Sit,
    Stay,
    FetchGo,
    FetchReturn,
    Ride,
    Attack,
    Sleep,
}

impl PetState {
    pub fn name(&self) -> &'static str {
        match self {
            PetState::Wild => "wild",
            PetState::Idle => "idle",
            PetState::Follow => "follow",
            PetState::Sit => "sit",
            PetState::Stay => "stay",
            PetState::FetchGo => "fetch_go",
            PetState::FetchReturn => "fetch_return",
            PetState::Ride => "ride",
            PetState::Attack => "attack",
            PetState::Sleep => "sleep",
        }
    }
    pub fn from_name(s: &str) -> Self {
        match s {
            "wild" => PetState::Wild,
            "follow" => PetState::Follow,
            "sit" => PetState::Sit,
            "stay" => PetState::Stay,
            "fetch_go" => PetState::FetchGo,
            "fetch_return" => PetState::FetchReturn,
            "ride" => PetState::Ride,
            "attack" => PetState::Attack,
            "sleep" => PetState::Sleep,
            _ => PetState::Idle,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PetEmotion {
    Calm,
    Happy,
    Scared,
    Hungry,
    Sleepy,
    Excited,
}

impl PetEmotion {
    pub fn name(&self) -> &'static str {
        match self {
            PetEmotion::Calm => "calm",
            PetEmotion::Happy => "happy",
            PetEmotion::Scared => "scared",
            PetEmotion::Hungry => "hungry",
            PetEmotion::Sleepy => "sleepy",
            PetEmotion::Excited => "excited",
        }
    }
}

#[derive(Debug, Clone, Default)]
pub struct PetInputs {
    pub owner: [f32; 3],
    pub target: [f32; 3],
    pub item: [f32; 3],
    pub vehicle: [f32; 3],
    pub seat_offset: [f32; 3],
    pub has_target: bool,
    pub has_item: bool,
    pub has_vehicle: bool,
    pub owner_near_enemy: bool,
}

#[derive(Debug, Clone)]
pub struct PetAction {
    pub state: PetState,
    pub emotion: PetEmotion,
    pub moving: bool,
    pub target: [f32; 3],
    pub speed: f32,
    pub teleport: bool,
    pub sit_pose: bool,
    pub attack_hit: bool,
    pub damage: f32,
    pub sound: String,
    /// (kind, detail) pairs: tamed/command_accepted/command_refused/fetched/
    /// attack_hit/teleported/emotion_changed.
    pub events: Vec<(String, String)>,
}

fn dist(a: &[f32; 3], b: &[f32; 3]) -> f32 {
    let dx = a[0] - b[0];
    let dy = a[1] - b[1];
    let dz = a[2] - b[2];
    (dx * dx + dy * dy + dz * dz).sqrt()
}

/// Deterministic pet brain used by the IDE preview and by tests. Mirrors the
/// C++ `PetBrain` rules so what you preview in the NPC Creator is what runs
/// in the exported native game.
#[derive(Debug, Clone)]
pub struct PetBrain {
    pub cfg: PetConfig,
    pub state: PetState,
    pub emotion: PetEmotion,
    pub loyalty: f32,
    pub trust: f32,
    pub tamed: bool,
    pub pos: [f32; 3],
    home: [f32; 3],
    stay_pos: [f32; 3],
    item_pos: [f32; 3],
    vehicle_pos: [f32; 3],
    seat_offset: [f32; 3],
    target_pos: [f32; 3],
    think_timer: f32,
    attack_timer: f32,
    idle_sound_timer: f32,
    has_home: bool,
    pending_sound: String,
    pending_events: Vec<(String, String)>,
}

impl PetBrain {
    pub fn new(cfg: PetConfig) -> Self {
        let tamed = !cfg.tameable;
        Self {
            loyalty: clamp01(cfg.loyalty),
            state: if tamed { PetState::Idle } else { PetState::Wild },
            emotion: PetEmotion::Calm,
            trust: 0.0,
            tamed,
            cfg,
            pos: [0.0; 3],
            home: [0.0; 3],
            stay_pos: [0.0; 3],
            item_pos: [0.0; 3],
            vehicle_pos: [0.0; 3],
            seat_offset: [0.0, 1.0, 0.0],
            target_pos: [0.0; 3],
            think_timer: 0.0,
            attack_timer: 0.0,
            idle_sound_timer: 0.0,
            has_home: false,
            pending_sound: String::new(),
            pending_events: Vec::new(),
        }
    }

    fn obedient(&self) -> bool {
        self.tamed && self.loyalty >= 0.35
    }

    fn refuse(&mut self, cmd: &str) -> bool {
        self.pending_events.push(("command_refused".into(), cmd.into()));
        false
    }
    fn accept(&mut self, cmd: &str) -> bool {
        self.pending_events.push(("command_accepted".into(), cmd.into()));
        true
    }

    pub fn cmd_follow(&mut self) -> bool {
        if !self.obedient() { return self.refuse("follow"); }
        self.state = PetState::Follow;
        self.accept("follow")
    }
    pub fn cmd_sit(&mut self) -> bool {
        if !self.obedient() { return self.refuse("sit"); }
        self.state = PetState::Sit;
        self.pending_sound = self.cfg.sound_sit.clone();
        self.accept("sit")
    }
    pub fn cmd_stay(&mut self) -> bool {
        if !self.obedient() { return self.refuse("stay"); }
        self.state = PetState::Stay;
        self.stay_pos = self.pos;
        self.accept("stay")
    }
    pub fn cmd_fetch(&mut self, item_pos: [f32; 3]) -> bool {
        if !self.obedient() || !self.cfg.can_fetch { return self.refuse("fetch"); }
        self.item_pos = item_pos;
        self.state = PetState::FetchGo;
        self.pending_sound = self.cfg.sound_fetch.clone();
        self.accept("fetch")
    }
    pub fn cmd_ride(&mut self, vehicle_pos: [f32; 3], seat_offset: [f32; 3]) -> bool {
        if !self.tamed || !self.cfg.can_ride { return self.refuse("ride"); }
        self.vehicle_pos = vehicle_pos;
        self.seat_offset = seat_offset;
        self.state = PetState::Ride;
        self.accept("ride")
    }
    pub fn cmd_attack(&mut self, target_pos: [f32; 3]) -> bool {
        if !self.obedient() || !self.cfg.can_attack { return self.refuse("attack"); }
        self.target_pos = target_pos;
        self.state = PetState::Attack;
        self.attack_timer = 0.0;
        self.pending_sound = self.cfg.sound_alert.clone();
        self.accept("attack")
    }
    pub fn cmd_release(&mut self) -> bool {
        self.state = if self.tamed { PetState::Idle } else { PetState::Wild };
        self.accept("release")
    }

    /// Feed (with_tame_item = 1.5x trust). Returns true when taming completed.
    pub fn interact_feed(&mut self, with_tame_item: bool, flags: &mut FlagMap) -> bool {
        if self.tamed {
            self.loyalty = clamp01(self.loyalty + 0.05);
            return false;
        }
        if !self.cfg.tameable { return false; }
        if !self.cfg.tame_flag.is_empty()
            && flags.get(&self.cfg.tame_flag).map(String::as_str) != Some("true")
        {
            return false;
        }
        self.trust = clamp01(self.trust + self.cfg.tame_gain * if with_tame_item { 1.5 } else { 1.0 });
        if self.trust >= self.cfg.tame_threshold {
            self.complete_tame(flags);
            return true;
        }
        false
    }

    /// Pet the animal (60% trust). Returns true when taming completed.
    pub fn interact_pet(&mut self, flags: &mut FlagMap) -> bool {
        if self.tamed {
            self.loyalty = clamp01(self.loyalty + 0.02);
            return false;
        }
        if !self.cfg.tameable { return false; }
        if !self.cfg.tame_flag.is_empty()
            && flags.get(&self.cfg.tame_flag).map(String::as_str) != Some("true")
        {
            return false;
        }
        self.trust = clamp01(self.trust + self.cfg.tame_gain * 0.6);
        if self.trust >= self.cfg.tame_threshold {
            self.complete_tame(flags);
            return true;
        }
        false
    }

    fn complete_tame(&mut self, flags: &mut FlagMap) {
        self.tamed = true;
        self.state = PetState::Idle;
        self.loyalty = clamp01(self.loyalty + 0.2);
        self.pending_events.push(("tamed".into(), self.cfg.id.clone()));
        self.pending_sound = self.cfg.sound_happy.clone();
        let fname = if self.cfg.flag_tamed.is_empty() {
            format!("pet_{}_tamed", self.cfg.id)
        } else {
            self.cfg.flag_tamed.clone()
        };
        flags.insert(fname, "true".into());
    }

    pub fn interact_ignore(&mut self, seconds: f32) {
        if self.tamed && seconds > 0.0 {
            self.loyalty = clamp01(self.loyalty - self.cfg.loyalty_decay * seconds);
        }
    }

    pub fn write_flags(&self, flags: &mut FlagMap) {
        let p = format!("pet_{}_", self.cfg.id);
        flags.insert(format!("{p}state"), self.state.name().into());
        flags.insert(format!("{p}emotion"), self.emotion.name().into());
        flags.insert(
            format!("{p}loyalty"),
            format!("{}", (self.loyalty * 100.0 + 0.5) as i64),
        );
        flags.insert(
            format!("{p}tamed"),
            if self.tamed { "true".into() } else { "false".into() },
        );
    }

    fn seek(&self, out: &mut PetAction, dest: [f32; 3], arrive_radius: f32, speed_mult: f32) {
        let d = dist(&self.pos, &dest);
        if d <= arrive_radius {
            out.moving = false;
            out.speed = 0.0;
            out.target = dest;
            return;
        }
        if self.cfg.teleport_range > 0.0 && d > self.cfg.teleport_range && self.state == PetState::Follow {
            out.teleport = true;
            out.moving = false;
            out.target = dest;
            out.events.push(("teleported".into(), self.state.name().into()));
            return;
        }
        out.moving = true;
        out.target = dest;
        out.speed = self.cfg.speed * speed_mult;
    }

    pub fn tick(&mut self, dt: f32, inp: &PetInputs, flags: &mut FlagMap) -> PetAction {
        let dt = if dt < 0.0 { 0.0 } else { dt };
        let mut out = PetAction {
            state: self.state,
            emotion: self.emotion,
            moving: false,
            target: self.pos,
            speed: 0.0,
            teleport: false,
            sit_pose: false,
            attack_hit: false,
            damage: 0.0,
            sound: String::new(),
            events: Vec::new(),
        };
        if !self.pending_sound.is_empty() {
            out.sound = std::mem::take(&mut self.pending_sound);
        }
        out.events.append(&mut self.pending_events);

        if !self.has_home {
            self.home = self.pos;
            self.has_home = true;
        }

        let owner_dist = dist(&self.pos, &inp.owner);
        if owner_dist > 60.0
            && matches!(self.state, PetState::Idle | PetState::Sit | PetState::Wild)
        {
            self.state = PetState::Sleep;
            if self.emotion != PetEmotion::Sleepy {
                self.emotion = PetEmotion::Sleepy;
                out.events.push(("emotion_changed".into(), "sleepy".into()));
            }
            out.state = self.state;
            out.emotion = self.emotion;
            out.moving = false;
            self.write_flags(flags);
            return out;
        }
        if self.state == PetState::Sleep {
            if owner_dist <= 60.0 {
                self.state = if self.tamed { PetState::Idle } else { PetState::Wild };
            } else {
                out.state = self.state;
                out.emotion = self.emotion;
                out.moving = false;
                self.write_flags(flags);
                return out;
            }
        }

        if self.tamed && self.state != PetState::Ride {
            self.loyalty = clamp01(self.loyalty - self.cfg.loyalty_decay * dt);
        }
        if self.attack_timer > 0.0 {
            self.attack_timer -= dt;
        }

        self.think_timer -= dt;
        let think = self.think_timer <= 0.0;
        if think {
            self.think_timer = 0.25;
        }

        let want = if matches!(self.state, PetState::FetchGo | PetState::Attack) {
            PetEmotion::Excited
        } else if !self.tamed && self.trust < self.cfg.hungry_below {
            PetEmotion::Hungry
        } else if self.loyalty >= self.cfg.happy_above {
            PetEmotion::Happy
        } else if self.loyalty < self.cfg.scared_below {
            PetEmotion::Scared
        } else {
            PetEmotion::Calm
        };
        if want != self.emotion {
            self.emotion = want;
            out.events.push(("emotion_changed".into(), want.name().into()));
            if want == PetEmotion::Happy && out.sound.is_empty() {
                out.sound = self.cfg.sound_happy.clone();
            }
        }

        if self.tamed
            && self.loyalty < 0.2
            && matches!(
                self.state,
                PetState::Follow | PetState::Attack | PetState::FetchGo | PetState::FetchReturn
            )
        {
            self.state = PetState::Idle;
            out.events.push(("command_refused".into(), "loyalty_too_low".into()));
        }

        match self.state {
            PetState::Wild => {
                if think {
                    if owner_dist < 6.0 {
                        self.seek(&mut out, inp.owner, self.cfg.follow_distance, 1.0);
                    } else {
                        self.seek(&mut out, self.home, 1.0, 0.5);
                    }
                }
            }
            PetState::Idle => {
                if owner_dist > self.cfg.follow_distance + 1.0 {
                    self.seek(&mut out, inp.owner, self.cfg.follow_distance, 1.0);
                }
            }
            PetState::Follow => {
                if owner_dist > self.cfg.follow_distance {
                    let mult = if owner_dist > self.cfg.follow_distance * 3.0 { 1.6 } else { 1.0 };
                    self.seek(&mut out, inp.owner, self.cfg.follow_distance, mult);
                }
            }
            PetState::Sit => {
                out.sit_pose = true;
                out.moving = false;
            }
            PetState::Stay => {
                if dist(&self.pos, &self.stay_pos) > 0.4 {
                    self.seek(&mut out, self.stay_pos, 0.3, 1.2);
                }
            }
            PetState::FetchGo => {
                let item = if inp.has_item { inp.item } else { self.item_pos };
                if dist(&self.pos, &item) <= 1.2 {
                    self.state = PetState::FetchReturn;
                    out.sound = self.cfg.sound_return.clone();
                    self.loyalty = clamp01(self.loyalty + 0.03);
                } else {
                    self.seek(&mut out, item, 1.0, 1.3);
                }
            }
            PetState::FetchReturn => {
                if dist(&self.pos, &inp.owner) <= self.cfg.follow_distance + 0.6 {
                    self.state = PetState::Idle;
                    let fname = if self.cfg.flag_fetched.is_empty() {
                        format!("pet_{}_fetched", self.cfg.id)
                    } else {
                        self.cfg.flag_fetched.clone()
                    };
                    out.events.push(("fetched".into(), fname.clone()));
                    flags.insert(fname, "true".into());
                    out.sound = self.cfg.sound_happy.clone();
                } else {
                    self.seek(&mut out, inp.owner, self.cfg.follow_distance, 1.3);
                }
            }
            PetState::Ride => {
                let seat_base = if inp.has_vehicle { inp.vehicle } else { self.vehicle_pos };
                let seat = [
                    seat_base[0] + self.seat_offset[0],
                    seat_base[1] + self.seat_offset[1],
                    seat_base[2] + self.seat_offset[2],
                ];
                out.target = seat;
                out.teleport = dist(&self.pos, &seat) > 0.05;
                out.moving = false;
            }
            PetState::Attack => {
                let tgt = if inp.has_target { inp.target } else { self.target_pos };
                let d = dist(&self.pos, &tgt);
                if d > self.cfg.attack_range {
                    self.seek(&mut out, tgt, self.cfg.attack_range * 0.8, 1.4);
                } else if self.attack_timer <= 0.0 {
                    self.attack_timer = if self.cfg.attack_cooldown > 0.0 {
                        self.cfg.attack_cooldown
                    } else {
                        0.5
                    };
                    out.attack_hit = true;
                    out.damage = self.cfg.attack_damage;
                    out.sound = self.cfg.sound_attack.clone();
                    out.events.push(("attack_hit".into(), self.cfg.id.clone()));
                    let fname = if self.cfg.flag_attacked.is_empty() {
                        format!("pet_{}_attacked", self.cfg.id)
                    } else {
                        self.cfg.flag_attacked.clone()
                    };
                    flags.insert(fname, "true".into());
                }
            }
            PetState::Sleep => {}
        }

        if inp.owner_near_enemy && self.tamed && think && out.sound.is_empty() {
            out.sound = self.cfg.sound_alert.clone();
            if self.emotion != PetEmotion::Excited {
                self.emotion = PetEmotion::Excited;
                out.events.push(("emotion_changed".into(), "excited".into()));
            }
        }

        self.idle_sound_timer -= dt;
        if self.idle_sound_timer <= 0.0 {
            self.idle_sound_timer = 6.0;
            if out.sound.is_empty()
                && matches!(self.emotion, PetEmotion::Calm | PetEmotion::Happy)
            {
                out.sound = self.cfg.sound_idle.clone();
            }
        }

        out.state = self.state;
        out.emotion = self.emotion;
        self.write_flags(flags);
        out
    }

    pub fn action_to_json(&self, a: &PetAction) -> Json {
        Json::obj([
            ("state", a.state.name().into()),
            ("emotion", a.emotion.name().into()),
            ("moving", Json::Bool(a.moving)),
            ("target", Json::Array(a.target.iter().map(|&c| (c as f64).into()).collect())),
            ("speed", (a.speed as f64).into()),
            ("teleport", Json::Bool(a.teleport)),
            ("sit_pose", Json::Bool(a.sit_pose)),
            ("attack_hit", Json::Bool(a.attack_hit)),
            ("damage", (a.damage as f64).into()),
            ("sound", a.sound.clone().into()),
            (
                "events",
                Json::Array(
                    a.events
                        .iter()
                        .map(|(k, d)| {
                            Json::obj([("kind", k.clone().into()), ("detail", d.clone().into())])
                        })
                        .collect(),
                ),
            ),
            ("loyalty", (self.loyalty as f64).into()),
            ("trust", (self.trust as f64).into()),
            ("tamed", Json::Bool(self.tamed)),
        ])
    }
}

/// One-shot preview used by the IDE: run a scripted command sequence against
/// a preset/custom pet with fixed positions and return the trace + flags.
/// `script` JSON: {pet:{...config...}, pos:[x,y,z], owner:[...],
///   steps:[{dt, command, feed, pet, owner, target, item, vehicle,
///           enemy_near, ignore}]} — missing fields keep the last value.
pub fn simulate(script: &Json) -> Json {
    let mut flags: FlagMap = HashMap::new();
    if let Some(f) = script.get("flags").and_then(Json::as_object) {
        for (k, v) in f {
            if let Some(s) = v.as_str() {
                flags.insert(k.clone(), s.to_string());
            }
        }
    }
    let cfg = match script.get("pet") {
        Some(p) => PetConfig::from_json(p),
        None => PetCollection::preset("dog"),
    };
    let arr3 = |v: Option<&Json>, def: [f32; 3]| -> [f32; 3] {
        v.and_then(|j| j.as_vec_n::<3>()).unwrap_or(def)
    };
    let mut brain = PetBrain::new(cfg);
    brain.pos = arr3(script.get("pos"), [0.0; 3]);
    let mut inp = PetInputs {
        owner: arr3(script.get("owner"), [0.0; 3]),
        seat_offset: [0.0, 1.0, 0.0],
        ..Default::default()
    };
    let mut trace: Vec<Json> = Vec::new();
    let steps = script
        .get("steps")
        .and_then(Json::as_array)
        .map(|a| a.to_vec())
        .unwrap_or_default();
    for (i, step) in steps.iter().enumerate() {
        if let Some(o) = step.get("owner") {
            inp.owner = arr3(Some(o), inp.owner);
        }
        if let Some(t) = step.get("target") {
            inp.target = arr3(Some(t), inp.target);
            inp.has_target = true;
        }
        if let Some(t) = step.get("item") {
            inp.item = arr3(Some(t), inp.item);
            inp.has_item = true;
        }
        if let Some(t) = step.get("vehicle") {
            inp.vehicle = arr3(Some(t), inp.vehicle);
            inp.has_vehicle = true;
        }
        if let Some(s) = step.get("seat").and_then(|j| j.as_vec_n::<3>()) {
            inp.seat_offset = s;
        }
        inp.owner_near_enemy = step
            .get("enemy_near")
            .and_then(Json::as_bool)
            .unwrap_or(inp.owner_near_enemy);
        let cmd = step.get("command").and_then(Json::as_str).unwrap_or("");
        let accepted = match cmd {
            "follow" => Some(brain.cmd_follow()),
            "sit" => Some(brain.cmd_sit()),
            "stay" => Some(brain.cmd_stay()),
            "fetch" => Some(brain.cmd_fetch(inp.item)),
            "ride" => Some(brain.cmd_ride(inp.vehicle, inp.seat_offset)),
            "attack" => Some(brain.cmd_attack(inp.target)),
            "release" => Some(brain.cmd_release()),
            _ => None,
        };
        let mut tamed_now = false;
        if step.get("feed").and_then(Json::as_bool) == Some(true) {
            tamed_now = brain.interact_feed(true, &mut flags);
        }
        if step.get("pet").and_then(Json::as_bool) == Some(true) {
            tamed_now = brain.interact_pet(&mut flags) || tamed_now;
        }
        if let Some(sec) = step.get("ignore").and_then(Json::as_f32) {
            brain.interact_ignore(sec);
        }
        let dt = step.get("dt").and_then(Json::as_f32).unwrap_or(0.1);
        let action = brain.tick(dt, &inp, &mut flags);
        if action.teleport {
            brain.pos = action.target;
        } else if action.moving {
            // Preview movement integration so traces show the pet travelling.
            let d = dist(&brain.pos, &action.target);
            let step_len = (action.speed * dt).min(d);
            if d > 1e-6 {
                for k in 0..3 {
                    brain.pos[k] += (action.target[k] - brain.pos[k]) / d * step_len;
                }
            }
        }
        let mut entry = brain.action_to_json(&action);
        entry.set("step", (i as f64).into());
        entry.set("command", cmd.into());
        if let Some(acc) = accepted {
            entry.set("accepted", Json::Bool(acc));
        }
        entry.set("tamed_now", Json::Bool(tamed_now));
        entry.set(
            "pos",
            Json::Array(brain.pos.iter().map(|&c| (c as f64).into()).collect()),
        );
        trace.push(entry);
    }
    let mut flag_items: Vec<Json> = flags
        .iter()
        .map(|(k, v)| Json::obj([("name", k.clone().into()), ("value", v.clone().into())]))
        .collect();
    flag_items.sort_by_key(|j| j.get("name").and_then(Json::as_str).unwrap_or("").to_string());
    Json::obj([
        ("format", "neon.pets.simulate.v1".into()),
        ("pet", brain.cfg.id.clone().into()),
        ("species", brain.cfg.species.clone().into()),
        ("final_state", brain.state.name().into()),
        ("final_emotion", brain.emotion.name().into()),
        ("tamed", Json::Bool(brain.tamed)),
        ("loyalty", (brain.loyalty as f64).into()),
        ("trust", (brain.trust as f64).into()),
        ("trace", Json::Array(trace)),
        ("flags", Json::Array(flag_items)),
        ("issues", Json::Array(brain.cfg_to_issues())),
    ])
}

impl PetBrain {
    fn cfg_to_issues(&self) -> Vec<Json> {
        let coll = PetCollection {
            id: "pets".into(),
            pets: vec![self.cfg.clone()],
        };
        coll.validate().into_iter().map(Json::from).collect()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn tamed_dog() -> (PetBrain, FlagMap) {
        let mut flags = FlagMap::new();
        let mut b = PetBrain::new(PetCollection::preset("dog"));
        b.interact_feed(true, &mut flags);
        b.interact_feed(true, &mut flags);
        b.interact_feed(true, &mut flags);
        (b, flags)
    }

    #[test]
    fn presets_round_trip_and_validate() {
        let coll = PetCollection { id: "pets".into(), pets: PetCollection::presets() };
        assert!(!coll.has_errors());
        assert_eq!(coll.pets.len(), 5);
        let j = coll.to_json();
        assert_eq!(j.get("format").and_then(Json::as_str), Some("neon.pets.v1"));
        let back = PetCollection::from_json(&j).unwrap();
        assert_eq!(back.pets.len(), 5);
        let dog = back.pet("buddy").unwrap();
        assert_eq!(dog.species, "dog");
        assert!(dog.sound_alert.contains("bark"));
        let mut dup = back.clone();
        dup.pets.push(back.pets[0].clone());
        assert!(dup.has_errors());
    }

    #[test]
    fn taming_feed_and_refusals() {
        let mut flags = FlagMap::new();
        let mut b = PetBrain::new(PetCollection::preset("dog"));
        assert!(!b.tamed);
        assert!(!b.cmd_follow());
        assert!(!b.interact_feed(false, &mut flags)); // trust 0.25
        assert!(!b.interact_feed(true, &mut flags)); // 0.625
        assert!(b.interact_feed(true, &mut flags)); // tamed
        assert!(b.tamed);
        assert_eq!(flags.get("pet_buddy_tamed").map(String::as_str), Some("true"));
        assert!(b.cmd_follow());
    }

    #[test]
    fn tame_flag_gate_blocks_taming() {
        let mut cfg = PetCollection::preset("dog");
        cfg.tame_flag = "has_treat".into();
        let mut flags = FlagMap::new();
        let mut b = PetBrain::new(cfg);
        for _ in 0..10 {
            assert!(!b.interact_feed(true, &mut flags));
        }
        assert!(!b.tamed);
        flags.insert("has_treat".into(), "true".into());
        assert!(b.interact_feed(true, &mut flags) || b.interact_feed(true, &mut flags));
        assert!(b.tamed);
    }

    #[test]
    fn follow_band_and_teleport_catchup() {
        let (mut b, mut flags) = tamed_dog();
        assert!(b.cmd_follow());
        let inp = PetInputs { owner: [10.0, 0.0, 0.0], ..Default::default() };
        let a = b.tick(0.1, &inp, &mut flags);
        assert!(a.moving);
        assert_eq!(a.target[0], 10.0);
        let far = PetInputs { owner: [200.0, 0.0, 0.0], ..Default::default() };
        let a2 = b.tick(0.1, &far, &mut flags);
        assert!(a2.teleport);
        assert!(a2.events.iter().any(|(k, _)| k == "teleported"));
    }

    #[test]
    fn sit_stay_fetch_ride_attack() {
        let (mut b, mut flags) = tamed_dog();
        b.pos = [5.0, 0.0, 5.0];
        assert!(b.cmd_sit());
        let inp = PetInputs { owner: [20.0, 0.0, 20.0], ..Default::default() };
        let a = b.tick(0.1, &inp, &mut flags);
        assert!(a.sit_pose);
        assert!(!a.moving);
        assert!(b.cmd_stay());
        b.pos = [9.0, 0.0, 9.0];
        let s = b.tick(0.1, &inp, &mut flags);
        assert_eq!(s.state, PetState::Stay);
        assert!(s.moving);
        assert_eq!(s.target, [5.0, 0.0, 5.0]);

        // Fetch: go to item, return, flag set.
        assert!(b.cmd_fetch([8.0, 0.0, 0.0]));
        let fin = PetInputs {
            owner: [0.0, 0.0, 0.0],
            item: [8.0, 0.0, 0.0],
            has_item: true,
            ..Default::default()
        };
        let go = b.tick(0.1, &fin, &mut flags);
        assert_eq!(go.state, PetState::FetchGo);
        b.pos = [8.0, 0.0, 0.0];
        let turn = b.tick(0.1, &fin, &mut flags);
        assert_eq!(turn.state, PetState::FetchReturn);
        b.pos = [1.0, 0.0, 0.0];
        let done = b.tick(0.1, &fin, &mut flags);
        assert_eq!(done.state, PetState::Idle);
        assert_eq!(flags.get("pet_buddy_fetched").map(String::as_str), Some("true"));

        // Ride: snaps to the seat.
        assert!(b.cmd_ride([20.0, 0.0, 0.0], [0.0, 1.5, 0.0]));
        let vin = PetInputs {
            vehicle: [20.0, 0.0, 0.0],
            has_vehicle: true,
            ..Default::default()
        };
        let r = b.tick(0.1, &vin, &mut flags);
        assert_eq!(r.state, PetState::Ride);
        assert!(r.teleport);
        assert_eq!(r.target, [20.0, 1.5, 0.0]);

        // Attack: chase, hit once, cooldown blocks the immediate retry.
        b.loyalty = 0.9;
        assert!(b.cmd_attack([30.0, 0.0, 0.0]));
        let tin = PetInputs {
            target: [30.0, 0.0, 0.0],
            has_target: true,
            ..Default::default()
        };
        let chase = b.tick(0.1, &tin, &mut flags);
        assert!(chase.moving && !chase.attack_hit);
        b.pos = [29.0, 0.0, 0.0];
        let hit = b.tick(0.1, &tin, &mut flags);
        assert!(hit.attack_hit);
        assert_eq!(flags.get("pet_buddy_attacked").map(String::as_str), Some("true"));
        let blocked = b.tick(0.1, &tin, &mut flags);
        assert!(!blocked.attack_hit);

        // Disloyal pets refuse.
        b.loyalty = 0.1;
        assert!(b.cmd_release());
        assert!(!b.cmd_attack([0.0, 0.0, 0.0]));
    }

    #[test]
    fn emotions_and_loyalty_decay() {
        let mut flags = FlagMap::new();
        let mut b = PetBrain::new(PetCollection::preset("robot"));
        assert!(b.tamed); // born tame
        let inp = PetInputs { owner: [1.0, 0.0, 0.0], ..Default::default() };
        let happy = b.tick(0.3, &inp, &mut flags);
        assert_eq!(happy.emotion, PetEmotion::Happy);
        b.interact_ignore(100000.0);
        assert!(b.loyalty < 0.05);
        let scared = b.tick(0.3, &inp, &mut flags);
        assert_eq!(scared.emotion, PetEmotion::Scared);
        assert!(!b.cmd_follow());
    }

    #[test]
    fn simulate_script_runs_full_command_story() {
        let script = Json::parse(
            r#"{"pet":{"id":"buddy","species":"dog","speed":5.5,"follow_distance":2.0,"attack_damage":10},
              "pos":[0,0,0],"owner":[0,0,0],
              "steps":[
                {"dt":0.1,"command":"follow"},
                {"dt":0.1,"feed":true},
                {"dt":0.1,"feed":true},
                {"dt":0.1,"feed":true},
                {"dt":0.1,"feed":true},
                {"dt":0.1,"command":"follow","owner":[12,0,0]},
                {"dt":0.1,"command":"fetch","item":[6,0,0]},
                {"dt":1.5,"owner":[0,0,0]},
                {"dt":1.5},
                {"dt":1.5},
                {"dt":1.5},
                {"dt":0.1,"command":"attack","target":[3,0,0]}
              ]}"#,
        )
        .unwrap();
        let out = simulate(&script);
        assert_eq!(out.get("format").and_then(Json::as_str), Some("neon.pets.simulate.v1"));
        assert_eq!(out.get("tamed").and_then(Json::as_bool), Some(true));
        let trace = out.get("trace").and_then(Json::as_array).unwrap();
        // First follow refused (wild), tamed by step 3, fetch completes.
        assert_eq!(trace[0].get("accepted").and_then(Json::as_bool), Some(false));
        assert_eq!(trace[2].get("tamed_now").and_then(Json::as_bool), Some(true));
        let flags = out.get("flags").and_then(Json::as_array).unwrap();
        let fetched = flags.iter().any(|f| {
            f.get("name").and_then(Json::as_str) == Some("pet_buddy_fetched")
                && f.get("value").and_then(Json::as_str) == Some("true")
        });
        assert!(fetched, "fetch flag must be written: {flags:?}");
    }
}
