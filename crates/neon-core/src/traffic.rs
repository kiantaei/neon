//! Traffic & City Life model (`neon.traffic.v1`) — mirror of the C++ engine
//! brains in `engine/ai/traffic.h`.
//!
//! Cars that stop at traffic lights, pedestrians crossing streets, and
//! crowds that walk, wait, and flee from danger. You control traffic
//! density, schedules, and rush hour. Everything is data and everything is
//! cheap: agents think on throttled timers, far agents (outside the active
//! streaming chunks) sleep, and the per-chunk agent budget keeps 8 GB
//! laptops smooth in a huge streamed city.
//!
//! Agents write the same flags HashMap<String,String> as dialogue/quests
//! (`city_traffic_density`, `city_rush_hour`, `city_light_<id>`,
//! `city_crowd_<id>_state`, …), so TriggerGraph reacts to city life for free.
//!
//! This module is deterministic: [`simulate`] runs the exact same rules the
//! native engine runs, so the IDE preview is what the exported game does.

use crate::Json;
use std::collections::{HashMap, HashSet};

pub type FlagMap = HashMap<String, String>;

fn clamp(v: f32, lo: f32, hi: f32) -> f32 {
    if v < lo { lo } else if v > hi { hi } else { v }
}
fn clamp01(v: f32) -> f32 { clamp(v, 0.0, 1.0) }

fn dist(a: &[f32; 3], b: &[f32; 3]) -> f32 {
    let dx = a[0] - b[0];
    let dy = a[1] - b[1];
    let dz = a[2] - b[2];
    (dx * dx + dy * dy + dz * dz).sqrt()
}
fn dist_xz(a: &[f32; 3], b: &[f32; 3]) -> f32 {
    let dx = a[0] - b[0];
    let dz = a[2] - b[2];
    (dx * dx + dz * dz).sqrt()
}

// ---------------------------------------------------------------------------
// Config
// ---------------------------------------------------------------------------

#[derive(Debug, Clone)]
pub struct TrafficLight {
    pub id: String,
    pub name: String,
    pub pos: [f32; 3],
    /// Green seconds per cycle.
    pub green_secs: f32,
    /// Amber seconds before red.
    pub amber_secs: f32,
    /// Red seconds (stopped) per cycle. Cycle = green + amber + red.
    pub red_secs: f32,
    /// Phase offset in seconds (0..cycle) so intersections desync.
    pub phase_offset: f32,
    /// Traffic-light group this light belongs to (its controlled approach).
    pub group: String,
    /// World direction (XZ, not normalized) this light faces / controls.
    pub facing: [f32; 2],
    pub horn_sound: String,
    pub click_sound: String,
}

#[derive(Debug, Clone)]
pub struct Lane {
    pub id: String,
    /// Polyline waypoints (XZ used, y kept for bridges/ramps).
    pub points: Vec<[f32; 3]>,
    /// Speed limit m/s on this lane.
    pub speed_limit: f32,
    /// Traffic light id guarding this lane's end (cars stop for it).
    pub light_id: String,
    /// Lane loops back to the start (ring road / roundabout).
    pub loop_lane: bool,
    /// Crosswalk polyline id pedestrians use to cross this lane (optional).
    pub crosswalk_id: String,
}

#[derive(Debug, Clone)]
pub struct Crosswalk {
    pub id: String,
    /// Polyline pedestrians walk (curb → road → curb).
    pub points: Vec<[f32; 3]>,
    /// Traffic light id; pedestrians cross only on green man (empty = always).
    pub light_id: String,
    /// Seconds a pedestrian waits at the curb before crossing.
    pub wait_secs: f32,
}

#[derive(Debug, Clone)]
pub struct RushWindow {
    /// Start hour 0..24.
    pub start_hour: f32,
    /// End hour 0..24 (may wrap past midnight).
    pub end_hour: f32,
    /// Density multiplier inside the window (1.5 = rush hour jam).
    pub multiplier: f32,
    pub label: String,
}

#[derive(Debug, Clone)]
pub struct TrafficConfig {
    pub id: String,
    pub lights: Vec<TrafficLight>,
    pub lanes: Vec<Lane>,
    pub crosswalks: Vec<Crosswalk>,
    /// Base fraction of cars/peds active 0..1.
    pub density: f32,
    /// Max simultaneous cars (hard budget for weak PCs).
    pub max_cars: usize,
    /// Max simultaneous pedestrians (hard budget).
    pub max_pedestrians: usize,
    /// Max crowd agents (hard budget).
    pub max_crowd: usize,
    /// How often (seconds) each agent re-thinks. Higher = cheaper.
    pub think_interval: f32,
    /// Streaming chunk size metres (must match assets/world manifest).
    pub chunk_size: f32,
    /// Agents only fully simulate within this radius of the player.
    pub active_radius: f32,
    /// Beyond this radius agents are parked/sleeping (zero cost).
    pub sleep_radius: f32,
    /// Car following gap metres.
    pub car_gap: f32,
    /// Car brake reaction distance to a red light / obstacle.
    pub brake_distance: f32,
    /// Pedestrian walk speed m/s.
    pub ped_speed: f32,
    /// Crowd flee speed multiplier when danger appears.
    pub flee_speed_mult: f32,
    /// Danger radius metres around a threat that scatters crowds.
    pub danger_radius: f32,
    /// Seconds a crowd member keeps fleeing after the threat passes.
    pub flee_memory_secs: f32,
    /// Seconds between honks when stuck at a red light (0 = silent).
    pub horn_interval: f32,
    /// Rush-hour schedule windows.
    pub rush_windows: Vec<RushWindow>,
    /// Day length in game-hours per real second (24 = real time).
    pub day_length_hours: f32,
    /// Start hour 0..24.
    pub start_hour: f32,
    /// Weather label that calms traffic (e.g. "rain" slows cars).
    pub weather_slowdown: f32,
    pub horn_sound: String,
    pub siren_sound: String,
    pub crowd_sound: String,
    /// Flag set to "true" during rush hour (default city_rush_hour).
    pub flag_rush_hour: String,
    /// Flag receiving the live density 0..100 (default city_traffic_density).
    pub flag_density: String,
}

impl Default for TrafficConfig {
    fn default() -> Self {
        Self {
            id: "city_traffic".into(),
            lights: Vec::new(),
            lanes: Vec::new(),
            crosswalks: Vec::new(),
            density: 0.6,
            max_cars: 24,
            max_pedestrians: 40,
            max_crowd: 60,
            think_interval: 0.25,
            chunk_size: 64.0,
            active_radius: 96.0,
            sleep_radius: 160.0,
            car_gap: 4.0,
            brake_distance: 12.0,
            ped_speed: 1.4,
            flee_speed_mult: 2.2,
            danger_radius: 18.0,
            flee_memory_secs: 6.0,
            horn_interval: 8.0,
            rush_windows: Vec::new(),
            day_length_hours: 24.0,
            start_hour: 8.0,
            weather_slowdown: 0.7,
            horn_sound: String::new(),
            siren_sound: String::new(),
            crowd_sound: String::new(),
            flag_rush_hour: String::new(),
            flag_density: String::new(),
        }
    }
}

fn jstr(v: &Json, k: &str) -> String {
    v.get(k).and_then(Json::as_str).unwrap_or("").to_string()
}
fn jf32(v: &Json, k: &str, d: f32) -> f32 {
    v.get(k).and_then(Json::as_f32).unwrap_or(d)
}
fn jbool(v: &Json, k: &str, d: bool) -> bool {
    v.get(k).and_then(Json::as_bool).unwrap_or(d)
}
fn jarr3(v: &Json, k: &str) -> Option<[f32; 3]> {
    v.get(k).and_then(|j| j.as_vec_n::<3>())
}
fn jpoints(v: &Json, k: &str) -> Vec<[f32; 3]> {
    match v.get(k).and_then(Json::as_array) {
        Some(arr) => arr.iter().filter_map(|p| p.as_vec_n::<3>()).collect(),
        None => Vec::new(),
    }
}
fn arr3_json(a: &[f32; 3]) -> Json {
    Json::Array(a.iter().map(|&c| (c as f64).into()).collect())
}
fn points_json(points: &[[f32; 3]]) -> Json {
    Json::Array(points.iter().map(|p| arr3_json(p)).collect())
}

impl TrafficLight {
    pub fn cycle_secs(&self) -> f32 {
        (self.green_secs + self.amber_secs + self.red_secs).max(0.1)
    }
    /// Light state at cycle time t (seconds, any value): green, then amber,
    /// then red, wrapping every cycle. Two opposing lights stay synced by
    /// giving one a phase_offset of green+amber (see the downtown preset).
    pub fn state_at(&self, t: f32) -> &'static str {
        let cycle = self.cycle_secs();
        let local = (t + self.phase_offset).rem_euclid(cycle);
        if local < self.green_secs {
            "green"
        } else if local < self.green_secs + self.amber_secs {
            "amber"
        } else {
            "red"
        }
    }
    pub fn is_green_at(&self, t: f32) -> bool {
        self.state_at(t) == "green"
    }
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("name", self.name.clone().into()),
            ("pos", arr3_json(&self.pos)),
            ("green_secs", (self.green_secs as f64).into()),
            ("amber_secs", (self.amber_secs as f64).into()),
            ("red_secs", (self.red_secs as f64).into()),
            ("phase_offset", (self.phase_offset as f64).into()),
            ("group", self.group.clone().into()),
            ("facing", Json::Array(vec![(self.facing[0] as f64).into(), (self.facing[1] as f64).into()])),
            ("horn_sound", self.horn_sound.clone().into()),
            ("click_sound", self.click_sound.clone().into()),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        let facing = v
            .get("facing")
            .and_then(|j| j.as_vec_n::<2>())
            .unwrap_or([0.0, 1.0]);
        let green = jf32(v, "green_secs", 12.0).max(0.5);
        Self {
            id: jstr(v, "id"),
            name: jstr(v, "name"),
            pos: jarr3(v, "pos").unwrap_or([0.0; 3]),
            green_secs: green,
            amber_secs: jf32(v, "amber_secs", 3.0).max(0.0),
            red_secs: jf32(v, "red_secs", green).max(0.0),
            phase_offset: jf32(v, "phase_offset", 0.0),
            group: jstr(v, "group"),
            facing,
            horn_sound: jstr(v, "horn_sound"),
            click_sound: jstr(v, "click_sound"),
        }
    }
}

impl Lane {
    pub fn length(&self) -> f32 {
        let mut total = 0.0;
        for w in self.points.windows(2) {
            total += dist_xz(&w[0], &w[1]);
        }
        if self.loop_lane && self.points.len() > 2 {
            total += dist_xz(self.points.last().unwrap(), &self.points[0]);
        }
        total
    }
    /// Point at arc-length s along the lane (clamped; wraps when looping).
    pub fn point_at(&self, mut s: f32) -> [f32; 3] {
        if self.points.is_empty() {
            return [0.0; 3];
        }
        if self.points.len() == 1 {
            return self.points[0];
        }
        let total = self.length();
        if total <= 1e-6 {
            return self.points[0];
        }
        if self.loop_lane {
            s = s.rem_euclid(total);
        } else {
            s = clamp(s, 0.0, total);
        }
        let mut acc = 0.0;
        let n = self.points.len();
        let segs = if self.loop_lane { n } else { n - 1 };
        for i in 0..segs {
            let a = self.points[i];
            let b = self.points[(i + 1) % n];
            let seg = dist_xz(&a, &b);
            if seg <= 1e-9 {
                continue;
            }
            if s <= acc + seg {
                let k = (s - acc) / seg;
                return [
                    a[0] + (b[0] - a[0]) * k,
                    a[1] + (b[1] - a[1]) * k,
                    a[2] + (b[2] - a[2]) * k,
                ];
            }
            acc += seg;
        }
        if self.loop_lane { self.points[0] } else { *self.points.last().unwrap() }
    }
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("points", points_json(&self.points)),
            ("speed_limit", (self.speed_limit as f64).into()),
            ("light_id", self.light_id.clone().into()),
            ("loop_lane", Json::Bool(self.loop_lane)),
            ("crosswalk_id", self.crosswalk_id.clone().into()),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            id: jstr(v, "id"),
            points: jpoints(v, "points"),
            speed_limit: jf32(v, "speed_limit", 10.0).max(0.0),
            light_id: jstr(v, "light_id"),
            loop_lane: jbool(v, "loop_lane", false),
            crosswalk_id: jstr(v, "crosswalk_id"),
        }
    }
}

impl Crosswalk {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("points", points_json(&self.points)),
            ("light_id", self.light_id.clone().into()),
            ("wait_secs", (self.wait_secs as f64).into()),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            id: jstr(v, "id"),
            points: jpoints(v, "points"),
            light_id: jstr(v, "light_id"),
            wait_secs: jf32(v, "wait_secs", 2.0).max(0.0),
        }
    }
}

impl RushWindow {
    pub fn contains(&self, hour: f32) -> bool {
        let h = hour.rem_euclid(24.0);
        let s = self.start_hour.rem_euclid(24.0);
        let e = self.end_hour.rem_euclid(24.0);
        if s <= e {
            h >= s && h < e
        } else {
            h >= s || h < e
        }
    }
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("start_hour", (self.start_hour as f64).into()),
            ("end_hour", (self.end_hour as f64).into()),
            ("multiplier", (self.multiplier as f64).into()),
            ("label", self.label.clone().into()),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            start_hour: jf32(v, "start_hour", 8.0),
            end_hour: jf32(v, "end_hour", 10.0),
            multiplier: jf32(v, "multiplier", 1.5).max(0.0),
            label: jstr(v, "label"),
        }
    }
}

#[derive(Debug, Clone)]
pub struct TrafficCollection {
    pub id: String,
    pub configs: Vec<TrafficConfig>,
}

impl Default for TrafficCollection {
    fn default() -> Self {
        Self { id: "traffic".into(), configs: Vec::new() }
    }
}

impl TrafficCollection {
    pub fn preset(name: &str) -> TrafficConfig {
        match name {
            "night_quiet" => {
                let mut c = Self::preset("downtown");
                c.id = "night_quiet".into();
                c.density = 0.15;
                c.max_cars = 8;
                c.max_pedestrians = 10;
                c.max_crowd = 16;
                c.start_hour = 23.0;
                c.rush_windows = vec![RushWindow {
                    start_hour: 8.0,
                    end_hour: 9.0,
                    multiplier: 1.3,
                    label: "morning".into(),
                }];
                c
            }
            "rush_hour" => {
                let mut c = Self::preset("downtown");
                c.id = "rush_hour".into();
                c.density = 0.95;
                c.max_cars = 40;
                c.max_pedestrians = 70;
                c.max_crowd = 100;
                c.start_hour = 17.0;
                c
            }
            _ => {
                // downtown (default): a 4-way intersection with two crossing
                // lanes, a ring lane, synced lights and two crosswalks.
                let mut c = TrafficConfig::default();
                c.id = "downtown".into();
                c.lights = vec![
                    TrafficLight {
                        id: "light_ns".into(),
                        name: "Main × 5th (N-S)".into(),
                        pos: [0.0, 0.0, -14.0],
                        green_secs: 14.0,
                        amber_secs: 3.0,
                        red_secs: 14.0,
                        phase_offset: 0.0,
                        group: "ns".into(),
                        facing: [0.0, 1.0],
                        horn_sound: "assets/sounds/city_horn.wav".into(),
                        click_sound: String::new(),
                    },
                    TrafficLight {
                        id: "light_ew".into(),
                        name: "Main × 5th (E-W)".into(),
                        pos: [-14.0, 0.0, 0.0],
                        green_secs: 14.0,
                        amber_secs: 3.0,
                        red_secs: 14.0,
                        phase_offset: 17.0,
                        group: "ew".into(),
                        facing: [1.0, 0.0],
                        horn_sound: "assets/sounds/city_horn.wav".into(),
                        click_sound: String::new(),
                    },
                ];
                c.lanes = vec![
                    Lane {
                        id: "main_ns".into(),
                        points: vec![
                            [3.0, 0.0, -80.0],
                            [3.0, 0.0, -14.0],
                            [3.0, 0.0, 80.0],
                        ],
                        speed_limit: 11.0,
                        light_id: "light_ns".into(),
                        loop_lane: false,
                        crosswalk_id: "cross_main".into(),
                    },
                    Lane {
                        id: "fifth_ew".into(),
                        points: vec![
                            [-80.0, 0.0, 3.0],
                            [-14.0, 0.0, 3.0],
                            [80.0, 0.0, 3.0],
                        ],
                        speed_limit: 11.0,
                        light_id: "light_ew".into(),
                        loop_lane: false,
                        crosswalk_id: "cross_fifth".into(),
                    },
                    Lane {
                        id: "ring_road".into(),
                        points: vec![
                            [40.0, 0.0, -40.0],
                            [40.0, 0.0, 40.0],
                            [-40.0, 0.0, 40.0],
                            [-40.0, 0.0, -40.0],
                        ],
                        speed_limit: 8.0,
                        light_id: String::new(),
                        loop_lane: true,
                        crosswalk_id: String::new(),
                    },
                ];
                c.crosswalks = vec![
                    Crosswalk {
                        id: "cross_main".into(),
                        points: vec![
                            [-2.0, 0.0, -9.0],
                            [8.0, 0.0, -9.0],
                        ],
                        light_id: "light_ew".into(),
                        wait_secs: 2.0,
                    },
                    Crosswalk {
                        id: "cross_fifth".into(),
                        points: vec![
                            [-9.0, 0.0, -2.0],
                            [-9.0, 0.0, 8.0],
                        ],
                        light_id: "light_ns".into(),
                        wait_secs: 2.0,
                    },
                ];
                c.rush_windows = vec![
                    RushWindow { start_hour: 7.5, end_hour: 9.5, multiplier: 1.6, label: "morning rush".into() },
                    RushWindow { start_hour: 16.5, end_hour: 18.5, multiplier: 1.8, label: "evening rush".into() },
                ];
                c.horn_sound = "assets/sounds/city_horn.wav".into();
                c.siren_sound = "assets/sounds/city_siren.wav".into();
                c.crowd_sound = "assets/sounds/city_crowd.wav".into();
                c
            }
        }
    }

    pub fn presets() -> Vec<TrafficConfig> {
        vec![
            Self::preset("downtown"),
            Self::preset("rush_hour"),
            Self::preset("night_quiet"),
        ]
    }

    pub fn config(&self, id: &str) -> Option<&TrafficConfig> {
        self.configs.iter().find(|c| c.id == id)
    }

    pub fn validate(&self) -> Vec<String> {
        let mut issues = Vec::new();
        let mut seen = HashSet::new();
        for c in &self.configs {
            if c.id.is_empty() {
                issues.push("error: traffic config without an id".into());
            } else if !seen.insert(c.id.clone()) {
                issues.push(format!("error: duplicate traffic config id '{}'", c.id));
            }
            let light_ids: HashSet<&str> = c.lights.iter().map(|l| l.id.as_str()).collect();
            for l in &c.lights {
                if l.id.is_empty() {
                    issues.push(format!("error: traffic '{}' has a light without an id", c.id));
                }
                if l.green_secs <= 0.0 {
                    issues.push(format!("warning: light '{}' green_secs must be positive", l.id));
                }
            }
            for lane in &c.lanes {
                if lane.id.is_empty() {
                    issues.push(format!("error: traffic '{}' has a lane without an id", c.id));
                }
                if lane.points.len() < 2 {
                    issues.push(format!("warning: lane '{}' needs at least 2 points", lane.id));
                }
                if !lane.light_id.is_empty() && !light_ids.contains(lane.light_id.as_str()) {
                    issues.push(format!("warning: lane '{}' references unknown light '{}'", lane.id, lane.light_id));
                }
            }
            for x in &c.crosswalks {
                if !x.light_id.is_empty() && !light_ids.contains(x.light_id.as_str()) {
                    issues.push(format!("warning: crosswalk '{}' references unknown light '{}'", x.id, x.light_id));
                }
                if x.points.len() < 2 {
                    issues.push(format!("warning: crosswalk '{}' needs at least 2 points", x.id));
                }
            }
            if !(0.0..=1.0).contains(&c.density) {
                issues.push(format!("warning: traffic '{}' density must be 0..1", c.id));
            }
        }
        issues
    }

    pub fn has_errors(&self) -> bool {
        self.validate().iter().any(|i| i.starts_with("error:"))
    }

    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.traffic.v1".into()),
            ("id", self.id.clone().into()),
            (
                "traffic",
                Json::Array(self.configs.iter().map(|c| traffic_config_to_json(c)).collect()),
            ),
        ])
    }

    pub fn from_json(v: &Json) -> Result<Self, String> {
        if v.as_object().is_none() {
            return Err("traffic config must be a JSON object".into());
        }
        let mut c = TrafficCollection::default();
        if let Some(id) = v.get("id").and_then(Json::as_str) {
            if !id.is_empty() {
                c.id = id.to_string();
            }
        }
        // Accept both the collection shape {"traffic":[…]} and a bare config.
        if let Some(arr) = v.get("traffic").and_then(Json::as_array) {
            for item in arr {
                c.configs.push(traffic_config_from_json(item));
            }
        } else if v.get("lanes").is_some() || v.get("lights").is_some() {
            c.configs.push(traffic_config_from_json(v));
        }
        Ok(c)
    }
}

fn traffic_config_to_json(c: &TrafficConfig) -> Json {
    Json::obj([
        ("id", c.id.clone().into()),
        ("lights", Json::Array(c.lights.iter().map(|l| l.to_json()).collect())),
        ("lanes", Json::Array(c.lanes.iter().map(|l| l.to_json()).collect())),
        ("crosswalks", Json::Array(c.crosswalks.iter().map(|x| x.to_json()).collect())),
        ("density", (c.density as f64).into()),
        ("max_cars", (c.max_cars as f64).into()),
        ("max_pedestrians", (c.max_pedestrians as f64).into()),
        ("max_crowd", (c.max_crowd as f64).into()),
        ("think_interval", (c.think_interval as f64).into()),
        ("chunk_size", (c.chunk_size as f64).into()),
        ("active_radius", (c.active_radius as f64).into()),
        ("sleep_radius", (c.sleep_radius as f64).into()),
        ("car_gap", (c.car_gap as f64).into()),
        ("brake_distance", (c.brake_distance as f64).into()),
        ("ped_speed", (c.ped_speed as f64).into()),
        ("flee_speed_mult", (c.flee_speed_mult as f64).into()),
        ("danger_radius", (c.danger_radius as f64).into()),
        ("flee_memory_secs", (c.flee_memory_secs as f64).into()),
        ("horn_interval", (c.horn_interval as f64).into()),
        ("rush_windows", Json::Array(c.rush_windows.iter().map(|r| r.to_json()).collect())),
        ("day_length_hours", (c.day_length_hours as f64).into()),
        ("start_hour", (c.start_hour as f64).into()),
        ("weather_slowdown", (c.weather_slowdown as f64).into()),
        ("horn_sound", c.horn_sound.clone().into()),
        ("siren_sound", c.siren_sound.clone().into()),
        ("crowd_sound", c.crowd_sound.clone().into()),
        ("flag_rush_hour", c.flag_rush_hour.clone().into()),
        ("flag_density", c.flag_density.clone().into()),
    ])
}

fn traffic_config_from_json(v: &Json) -> TrafficConfig {
    let mut c = TrafficConfig::default();
    let id = jstr(v, "id");
    if !id.is_empty() {
        c.id = id;
    }
    if let Some(arr) = v.get("lights").and_then(Json::as_array) {
        c.lights = arr.iter().map(TrafficLight::from_json).collect();
    }
    if let Some(arr) = v.get("lanes").and_then(Json::as_array) {
        c.lanes = arr.iter().map(Lane::from_json).collect();
    }
    if let Some(arr) = v.get("crosswalks").and_then(Json::as_array) {
        c.crosswalks = arr.iter().map(Crosswalk::from_json).collect();
    }
    c.density = clamp01(jf32(v, "density", c.density));
    c.max_cars = jf32(v, "max_cars", c.max_cars as f32) as usize;
    c.max_pedestrians = jf32(v, "max_pedestrians", c.max_pedestrians as f32) as usize;
    c.max_crowd = jf32(v, "max_crowd", c.max_crowd as f32) as usize;
    c.think_interval = jf32(v, "think_interval", c.think_interval).max(0.01);
    c.chunk_size = jf32(v, "chunk_size", c.chunk_size).max(4.0);
    c.active_radius = jf32(v, "active_radius", c.active_radius).max(0.0);
    c.sleep_radius = jf32(v, "sleep_radius", c.sleep_radius).max(c.active_radius);
    c.car_gap = jf32(v, "car_gap", c.car_gap).max(0.0);
    c.brake_distance = jf32(v, "brake_distance", c.brake_distance).max(0.0);
    c.ped_speed = jf32(v, "ped_speed", c.ped_speed).max(0.0);
    c.flee_speed_mult = jf32(v, "flee_speed_mult", c.flee_speed_mult).max(0.0);
    c.danger_radius = jf32(v, "danger_radius", c.danger_radius).max(0.0);
    c.flee_memory_secs = jf32(v, "flee_memory_secs", c.flee_memory_secs).max(0.0);
    c.horn_interval = jf32(v, "horn_interval", c.horn_interval).max(0.0);
    if let Some(arr) = v.get("rush_windows").and_then(Json::as_array) {
        c.rush_windows = arr.iter().map(RushWindow::from_json).collect();
    }
    c.day_length_hours = jf32(v, "day_length_hours", c.day_length_hours).max(0.01);
    c.start_hour = jf32(v, "start_hour", c.start_hour);
    c.weather_slowdown = clamp01(jf32(v, "weather_slowdown", c.weather_slowdown));
    c.horn_sound = jstr(v, "horn_sound");
    c.siren_sound = jstr(v, "siren_sound");
    c.crowd_sound = jstr(v, "crowd_sound");
    c.flag_rush_hour = jstr(v, "flag_rush_hour");
    c.flag_density = jstr(v, "flag_density");
    c
}

// ---------------------------------------------------------------------------
// Schedule / density model
// ---------------------------------------------------------------------------

/// Density multiplier at an hour: product of all rush windows covering it
/// (1.0 outside rush). E.g. evening rush 1.8 × density 0.6 = 1.08 → clamped.
pub fn rush_multiplier(cfg: &TrafficConfig, hour: f32) -> f32 {
    let mut m = 1.0;
    for w in &cfg.rush_windows {
        if w.contains(hour) {
            m *= w.multiplier;
        }
    }
    m
}

/// Effective density 0..1 at an hour (rush windows applied, clamped).
pub fn effective_density(cfg: &TrafficConfig, hour: f32) -> f32 {
    clamp01(cfg.density * rush_multiplier(cfg, hour))
}

pub fn in_rush_hour(cfg: &TrafficConfig, hour: f32) -> bool {
    cfg.rush_windows.iter().any(|w| w.contains(hour))
}

/// Chunk coordinate of a position (XZ grid, same math as streaming).
pub fn chunk_coord(pos: &[f32; 3], chunk_size: f32) -> (i64, i64) {
    let cs = if chunk_size > 0.0 { chunk_size } else { 64.0 };
    ((pos[0] / cs).floor() as i64, (pos[2] / cs).floor() as i64)
}

/// LOD tier for an agent given its distance to the player:
/// 0 = full simulation, 1 = cheap (half think rate, still moves),
/// 2 = sleeping (parked/frozen, zero decision cost).
pub fn lod_tier(distance: f32, cfg: &TrafficConfig) -> u8 {
    if distance <= cfg.active_radius {
        0
    } else if distance <= cfg.sleep_radius {
        1
    } else {
        2
    }
}

// ---------------------------------------------------------------------------
// Agent brains (deterministic; mirrored in C++)
// ---------------------------------------------------------------------------

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum CarState {
    Driving,
    WaitingLight,
    Queued,
    Parked,
    Sleeping,
}
impl CarState {
    pub fn name(&self) -> &'static str {
        match self {
            CarState::Driving => "driving",
            CarState::WaitingLight => "waiting_light",
            CarState::Queued => "queued",
            CarState::Parked => "parked",
            CarState::Sleeping => "sleeping",
        }
    }
}

#[derive(Debug, Clone)]
pub struct CarAgent {
    pub id: String,
    pub lane_id: String,
    /// Arc-length along the lane.
    pub s: f32,
    pub speed: f32,
    pub state: CarState,
    pub pos: [f32; 3],
    pub horn_timer: f32,
    pub think_timer: f32,
    pub lod: u8,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PedState {
    Walking,
    WaitingCurb,
    Crossing,
    Fleeing,
    Sleeping,
}
impl PedState {
    pub fn name(&self) -> &'static str {
        match self {
            PedState::Walking => "walking",
            PedState::WaitingCurb => "waiting_curb",
            PedState::Crossing => "crossing",
            PedState::Fleeing => "fleeing",
            PedState::Sleeping => "sleeping",
        }
    }
}

#[derive(Debug, Clone)]
pub struct PedAgent {
    pub id: String,
    pub crosswalk_id: String,
    /// Arc-length along the crosswalk polyline.
    pub s: f32,
    pub state: PedState,
    pub pos: [f32; 3],
    pub wait_timer: f32,
    pub flee_timer: f32,
    pub think_timer: f32,
    pub lod: u8,
    /// Crowd anchor (plaza/home point crowd members drift around).
    pub anchor: [f32; 3],
    /// Current crowd wander target.
    pub wander_target: [f32; 3],
    /// Deterministic per-agent jitter 0..1 (no RNG in the hot path).
    pub jitter: f32,
}

#[derive(Debug, Clone, Default)]
pub struct CityInputs {
    /// Player position (streaming/LOD anchor).
    pub player: [f32; 3],
    /// Danger position (explosion, fight, siren…) that scatters crowds.
    pub danger: [f32; 3],
    pub has_danger: bool,
    /// Weather label: "rain"/"snow" apply weather_slowdown to cars.
    pub weather: String,
    /// Seconds this step.
    pub dt: f32,
    /// Cycle clock seconds (traffic-light phase time).
    pub clock: f32,
    /// Game hour 0..24.
    pub hour: f32,
}

fn light_by_id<'a>(cfg: &'a TrafficConfig, id: &str) -> Option<&'a TrafficLight> {
    cfg.lights.iter().find(|l| l.id == id)
}

/// Advance one car. `car_ahead_gap` = arc-distance to the car ahead in the
/// same lane (None = clear road). Returns (sound, event-kind-detail list).
pub fn tick_car(
    cfg: &TrafficConfig,
    car: &mut CarAgent,
    lane: &Lane,
    car_ahead_gap: Option<f32>,
    inp: &CityInputs,
) -> (String, Vec<(String, String)>) {
    let mut events = Vec::new();
    let mut sound = String::new();
    let dt = inp.dt.max(0.0);
    car.think_timer -= dt;
    let think = car.think_timer <= 0.0;
    if think {
        car.think_timer = cfg.think_interval * if car.lod >= 2 { 4.0 } else if car.lod == 1 { 2.0 } else { 1.0 };
    }

    // Sleeping cars (far outside streamed chunks) cost nothing.
    if car.lod >= 2 {
        car.state = CarState::Sleeping;
        car.speed = 0.0;
        return (sound, events);
    }

    let total = lane.length();
    let mut desired = lane.speed_limit.max(0.0);
    if inp.weather == "rain" || inp.weather == "snow" {
        desired *= cfg.weather_slowdown;
    }

    // Stop line: the light guards the END of the lane. Distance to it:
    let to_light = total - car.s;
    let light = if lane.light_id.is_empty() {
        None
    } else {
        light_by_id(cfg, &lane.light_id)
    };
    let light_state = light.map(|l| l.state_at(inp.clock));
    let must_stop = matches!(light_state, Some("red") | Some("amber"))
        && to_light <= cfg.brake_distance
        && to_light > -2.0;

    // Car ahead: keep the gap.
    if let Some(gap) = car_ahead_gap {
        if gap < cfg.car_gap + 2.0 {
            desired = desired.min((gap - cfg.car_gap).max(0.0) * 2.0);
        }
    }

    if must_stop {
        desired = 0.0;
        car.state = if car_ahead_gap.is_some() { CarState::Queued } else { CarState::WaitingLight };
        // Occasional horn while stuck (throttled).
        car.horn_timer -= dt;
        if cfg.horn_interval > 0.0 && car.horn_timer <= 0.0 && think {
            car.horn_timer = cfg.horn_interval;
            let hs = light.and_then(|l| {
                if !l.horn_sound.is_empty() { Some(l.horn_sound.clone()) } else { None }
            });
            sound = hs.unwrap_or_else(|| cfg.horn_sound.clone());
            if !sound.is_empty() {
                events.push(("horn".into(), car.id.clone()));
            }
        }
    } else {
        car.state = CarState::Driving;
        car.horn_timer = cfg.horn_interval;
    }

    // Simple accel/brake toward desired speed (no allocation, no RNG).
    let accel = 6.0;
    if car.speed < desired {
        car.speed = (car.speed + accel * dt).min(desired);
    } else {
        car.speed = (car.speed - accel * 2.0 * dt).max(desired);
    }
    if must_stop && to_light <= 0.5 {
        car.speed = 0.0;
    }

    car.s += car.speed * dt;
    if lane.loop_lane {
        if total > 0.0 {
            car.s = car.s.rem_euclid(total);
        }
    } else if car.s >= total {
        car.s = total;
        car.state = CarState::Parked;
        car.speed = 0.0;
        events.push(("arrived".into(), car.id.clone()));
    }
    car.pos = lane.point_at(car.s);
    (sound, events)
}

/// Advance one pedestrian/crowd member. Pedestrians walk a crosswalk,
/// waiting at the curb for their light; crowd members wander their anchor
/// and flee when danger is near (keeping fleeing for flee_memory_secs).
pub fn tick_ped(
    cfg: &TrafficConfig,
    ped: &mut PedAgent,
    crosswalk: Option<&Crosswalk>,
    inp: &CityInputs,
) -> Vec<(String, String)> {
    let mut events = Vec::new();
    let dt = inp.dt.max(0.0);
    ped.think_timer -= dt;
    let think = ped.think_timer <= 0.0;
    if think {
        ped.think_timer = cfg.think_interval * if ped.lod >= 2 { 4.0 } else if ped.lod == 1 { 2.0 } else { 1.0 };
    }
    if ped.lod >= 2 {
        ped.state = PedState::Sleeping;
        return events;
    }

    // Danger check (every think): scatter!
    let danger_dist = if inp.has_danger { dist_xz(&ped.pos, &inp.danger) } else { f32::INFINITY };
    if danger_dist <= cfg.danger_radius {
        ped.flee_timer = cfg.flee_memory_secs;
    }
    if ped.flee_timer > 0.0 {
        ped.flee_timer -= dt;
        if ped.state != PedState::Fleeing {
            ped.state = PedState::Fleeing;
            events.push(("flee_start".into(), ped.id.clone()));
        }
        // Run directly away from the danger (XZ), speed boosted.
        let dx = ped.pos[0] - inp.danger[0];
        let dz = ped.pos[2] - inp.danger[2];
        let len = (dx * dx + dz * dz).sqrt().max(1e-4);
        let sp = cfg.ped_speed * cfg.flee_speed_mult;
        ped.pos[0] += dx / len * sp * dt;
        ped.pos[2] += dz / len * sp * dt;
        if ped.flee_timer <= 0.0 {
            ped.state = PedState::Walking;
            events.push(("flee_end".into(), ped.id.clone()));
        }
        return events;
    }

    match ped.state {
        PedState::Fleeing => {
            // Danger gone but timer expired this tick.
            ped.state = PedState::Walking;
        }
        PedState::WaitingCurb => {
            ped.wait_timer -= dt;
            let green_ok = match crosswalk {
                None => true,
                Some(xw) if xw.light_id.is_empty() => true,
                Some(xw) => light_by_id(cfg, &xw.light_id)
                    .map(|l| l.is_green_at(inp.clock))
                    .unwrap_or(true),
            };
            if ped.wait_timer <= 0.0 && green_ok {
                ped.state = PedState::Crossing;
                events.push(("cross_start".into(), ped.id.clone()));
            }
        }
        PedState::Crossing => {
            if let Some(xw) = crosswalk {
                ped.s += cfg.ped_speed * dt;
                ped.pos = polyline_point(&xw.points, ped.s);
                if ped.s >= polyline_length(&xw.points) {
                    ped.state = PedState::Walking;
                    ped.s = 0.0;
                    // Turn around and cross back later (ping-pong).
                    events.push(("cross_done".into(), ped.id.clone()));
                }
            } else {
                ped.state = PedState::Walking;
            }
        }
        PedState::Walking | PedState::Sleeping => {
            if let Some(xw) = crosswalk {
                // Walk toward the crosswalk start, then wait, then cross.
                let start = xw.points.first().copied().unwrap_or(ped.pos);
                let d = dist_xz(&ped.pos, &start);
                if d > 0.6 {
                    move_toward(&mut ped.pos, &start, cfg.ped_speed * dt);
                } else {
                    ped.state = PedState::WaitingCurb;
                    ped.wait_timer = xw.wait_secs;
                    events.push(("wait_curb".into(), ped.id.clone()));
                }
            } else {
                // Crowd wander around the anchor (deterministic jitter).
                if think && dist_xz(&ped.pos, &ped.wander_target) < 1.0 {
                    let a = ped.jitter * 6.2831 + (ped.id.len() as f32) * 1.7;
                    let r = 4.0 + ped.jitter * 10.0;
                    ped.wander_target = [
                        ped.anchor[0] + a.cos() * r,
                        ped.pos[1],
                        ped.anchor[2] + a.sin() * r,
                    ];
                }
                move_toward(&mut ped.pos, &ped.wander_target, cfg.ped_speed * 0.6 * dt);
            }
        }
    }
    events
}

fn move_toward(pos: &mut [f32; 3], target: &[f32; 3], max_step: f32) {
    let dx = target[0] - pos[0];
    let dy = target[1] - pos[1];
    let dz = target[2] - pos[2];
    let d = (dx * dx + dy * dy + dz * dz).sqrt();
    if d <= 1e-6 || max_step <= 0.0 {
        return;
    }
    let step = max_step.min(d);
    pos[0] += dx / d * step;
    pos[1] += dy / d * step;
    pos[2] += dz / d * step;
}

pub fn polyline_length(points: &[[f32; 3]]) -> f32 {
    points.windows(2).map(|w| dist_xz(&w[0], &w[1])).sum()
}

pub fn polyline_point(points: &[[f32; 3]], mut s: f32) -> [f32; 3] {
    if points.is_empty() {
        return [0.0; 3];
    }
    if points.len() == 1 {
        return points[0];
    }
    let total = polyline_length(points);
    s = clamp(s, 0.0, total);
    let mut acc = 0.0;
    for w in points.windows(2) {
        let seg = dist_xz(&w[0], &w[1]);
        if seg <= 1e-9 {
            continue;
        }
        if s <= acc + seg {
            let k = (s - acc) / seg;
            return [
                w[0][0] + (w[1][0] - w[0][0]) * k,
                w[0][1] + (w[1][1] - w[0][1]) * k,
                w[0][2] + (w[1][2] - w[0][2]) * k,
            ];
        }
        acc += seg;
    }
    *points.last().unwrap()
}

// ---------------------------------------------------------------------------
// City simulation (deterministic preview used by the IDE pane + smoke test)
// ---------------------------------------------------------------------------

#[derive(Debug, Clone)]
pub struct CitySim {
    pub cfg: TrafficConfig,
    pub cars: Vec<CarAgent>,
    pub peds: Vec<PedAgent>,
    pub clock: f32,
    pub hour: f32,
    pub elapsed: f32,
}

impl CitySim {
    pub fn new(cfg: TrafficConfig) -> Self {
        let hour = cfg.start_hour;
        let mut sim = Self {
            cfg,
            cars: Vec::new(),
            peds: Vec::new(),
            clock: 0.0,
            hour,
            elapsed: 0.0,
        };
        sim.spawn_agents();
        sim
    }

    /// Spawn agents from the (hour-dependent) effective density. Cars spread
    /// along lanes, pedestrians on crosswalks, crowd around the first
    /// crosswalk anchors. Deterministic — no RNG.
    pub fn spawn_agents(&mut self) {
        let eff = effective_density(&self.cfg, self.hour);
        let n_cars = ((self.cfg.max_cars as f32) * eff).round() as usize;
        let n_peds = ((self.cfg.max_pedestrians as f32) * eff).round() as usize;
        let n_crowd = ((self.cfg.max_crowd as f32) * eff).round() as usize;
        self.cars.clear();
        self.peds.clear();
        if !self.cfg.lanes.is_empty() {
            for i in 0..n_cars {
                let lane = &self.cfg.lanes[i % self.cfg.lanes.len()];
                let total = lane.length().max(1.0);
                let s = total * ((i as f32) / (n_cars.max(1) as f32));
                self.cars.push(CarAgent {
                    id: format!("car_{}", i + 1),
                    lane_id: lane.id.clone(),
                    s,
                    speed: lane.speed_limit * 0.7,
                    state: CarState::Driving,
                    pos: lane.point_at(s),
                    horn_timer: self.cfg.horn_interval * (0.5 + (i % 5) as f32 * 0.3),
                    think_timer: 0.0,
                    lod: 0,
                });
            }
        }
        if !self.cfg.crosswalks.is_empty() {
            for i in 0..n_peds {
                let xw = &self.cfg.crosswalks[i % self.cfg.crosswalks.len()];
                let start = xw.points.first().copied().unwrap_or([0.0; 3]);
                self.peds.push(PedAgent {
                    id: format!("ped_{}", i + 1),
                    crosswalk_id: xw.id.clone(),
                    s: 0.0,
                    state: PedState::Walking,
                    pos: start,
                    wait_timer: 0.0,
                    flee_timer: 0.0,
                    think_timer: 0.0,
                    lod: 0,
                    anchor: start,
                    wander_target: start,
                    jitter: ((i * 37 + 11) % 100) as f32 / 100.0,
                });
            }
        }
        // Crowd members: no crosswalk, wander + flee around their anchor.
        let anchor = self
            .cfg
            .crosswalks
            .first()
            .and_then(|x| x.points.first().copied())
            .unwrap_or([0.0; 3]);
        for i in 0..n_crowd {
            let a = (i as f32) * 2.39996; // golden-angle spread, deterministic
            let r = 3.0 + (i % 12) as f32;
            let pos = [anchor[0] + a.cos() * r, 0.0, anchor[2] + a.sin() * r];
            self.peds.push(PedAgent {
                id: format!("crowd_{}", i + 1),
                crosswalk_id: String::new(),
                s: 0.0,
                state: PedState::Walking,
                pos,
                wait_timer: 0.0,
                flee_timer: 0.0,
                think_timer: 0.0,
                lod: 0,
                anchor,
                wander_target: pos,
                jitter: ((i * 53 + 7) % 100) as f32 / 100.0,
            });
        }
    }

    pub fn active_counts(&self) -> (usize, usize, usize) {
        let cars = self.cars.iter().filter(|c| c.lod < 2).count();
        let peds = self.peds.iter().filter(|p| p.lod < 2).count();
        let sleeping = self.cars.iter().filter(|c| c.lod >= 2).count()
            + self.peds.iter().filter(|p| p.lod >= 2).count();
        (cars, peds, sleeping)
    }

    /// One simulation step. Returns (events, sounds) for this tick.
    pub fn tick(&mut self, inp: &CityInputs) -> (Vec<(String, String)>, Vec<String>) {
        let mut events = Vec::new();
        let mut sounds = Vec::new();
        self.clock += inp.dt;
        self.elapsed += inp.dt;
        // Game clock: day_length_hours of game time per real second.
        if self.cfg.day_length_hours > 0.0 {
            self.hour = (self.hour + inp.dt * 24.0 / self.cfg.day_length_hours).rem_euclid(24.0);
        }

        // LOD by distance to player (streaming-friendly).
        for car in &mut self.cars {
            car.lod = lod_tier(dist_xz(&car.pos, &inp.player), &self.cfg);
        }
        for ped in &mut self.peds {
            ped.lod = lod_tier(dist_xz(&ped.pos, &inp.player), &self.cfg);
        }

        // Cars grouped by lane, sorted by s descending (leader first).
        let mut by_lane: HashMap<String, Vec<usize>> = HashMap::new();
        for (i, car) in self.cars.iter().enumerate() {
            by_lane.entry(car.lane_id.clone()).or_default().push(i);
        }
        for idxs in by_lane.values_mut() {
            idxs.sort_by(|&a, &b| {
                self.cars[b]
                    .s
                    .partial_cmp(&self.cars[a].s)
                    .unwrap_or(std::cmp::Ordering::Equal)
            });
        }
        // Snapshot gaps before anyone moves.
        let mut gaps: Vec<Option<f32>> = vec![None; self.cars.len()];
        for idxs in by_lane.values() {
            for w in idxs.windows(2) {
                gaps[w[1]] = Some((self.cars[w[0]].s - self.cars[w[1]].s).max(0.0));
            }
        }
        let cfg = self.cfg.clone();
        for (i, car) in self.cars.iter_mut().enumerate() {
            let lane = match cfg.lanes.iter().find(|l| l.id == car.lane_id) {
                Some(l) => l.clone(),
                None => continue,
            };
            let (sound, ev) = tick_car(&cfg, car, &lane, gaps[i], inp);
            if !sound.is_empty() {
                sounds.push(sound);
            }
            events.extend(ev);
        }

        let cfg2 = self.cfg.clone();
        for ped in &mut self.peds {
            let xw = if ped.crosswalk_id.is_empty() {
                None
            } else {
                cfg2.crosswalks.iter().find(|x| x.id == ped.crosswalk_id)
            };
            let ev = tick_ped(&cfg2, ped, xw, inp);
            events.extend(ev);
        }
        (events, sounds)
    }

    pub fn write_flags(&self, flags: &mut FlagMap) {
        let rush_flag = if self.cfg.flag_rush_hour.is_empty() {
            "city_rush_hour".to_string()
        } else {
            self.cfg.flag_rush_hour.clone()
        };
        let density_flag = if self.cfg.flag_density.is_empty() {
            "city_traffic_density".to_string()
        } else {
            self.cfg.flag_density.clone()
        };
        flags.insert(
            rush_flag,
            if in_rush_hour(&self.cfg, self.hour) { "true".into() } else { "false".into() },
        );
        flags.insert(
            density_flag,
            format!("{}", (effective_density(&self.cfg, self.hour) * 100.0) as i64),
        );
        for light in &self.cfg.lights {
            flags.insert(
                format!("city_light_{}", light.id),
                light.state_at(self.clock).into(),
            );
        }
        for (i, ped) in self.peds.iter().enumerate() {
            if i < 8 {
                flags.insert(
                    format!("city_ped_{}_state", ped.id),
                    ped.state.name().into(),
                );
            }
        }
    }

    pub fn summary_json(&self) -> Json {
        let eff = effective_density(&self.cfg, self.hour);
        let rush = in_rush_hour(&self.cfg, self.hour);
        let (active_cars, active_peds, sleeping) = self.active_counts();
        let mut flags = FlagMap::new();
        self.write_flags(&mut flags);
        let mut flag_items: Vec<Json> = flags
            .iter()
            .map(|(k, v)| Json::obj([("name", k.clone().into()), ("value", v.clone().into())]))
            .collect();
        flag_items.sort_by_key(|j| j.get("name").and_then(Json::as_str).unwrap_or("").to_string());
        let mut chunk_agents: Vec<Json> = Vec::new();
        {
            let mut counts: HashMap<(i64, i64), (usize, usize)> = HashMap::new();
            for car in &self.cars {
                let c = chunk_coord(&car.pos, self.cfg.chunk_size);
                counts.entry(c).or_default().0 += 1;
            }
            for ped in &self.peds {
                let c = chunk_coord(&ped.pos, self.cfg.chunk_size);
                counts.entry(c).or_default().1 += 1;
            }
            let mut keys: Vec<(i64, i64)> = counts.keys().copied().collect();
            keys.sort();
            for k in keys {
                let (cars, peds) = counts[&k];
                chunk_agents.push(Json::obj([
                    ("chunk_x", (k.0 as f64).into()),
                    ("chunk_z", (k.1 as f64).into()),
                    ("cars", (cars as f64).into()),
                    ("pedestrians", (peds as f64).into()),
                ]));
            }
        }
        Json::obj([
            ("format", "neon.traffic.simulate.v1".into()),
            ("traffic_id", self.cfg.id.clone().into()),
            ("hour", (self.hour as f64).into()),
            ("clock_secs", (self.clock as f64).into()),
            ("elapsed_secs", (self.elapsed as f64).into()),
            ("rush_hour", Json::Bool(rush)),
            ("rush_multiplier", (rush_multiplier(&self.cfg, self.hour) as f64).into()),
            ("effective_density", (eff as f64).into()),
            ("cars_total", (self.cars.len() as f64).into()),
            ("cars_active", (active_cars as f64).into()),
            ("peds_total", (self.peds.len() as f64).into()),
            ("peds_active", (active_peds as f64).into()),
            ("sleeping_agents", (sleeping as f64).into()),
            (
                "lights",
                Json::Array(
                    self.cfg
                        .lights
                        .iter()
                        .map(|l| {
                            Json::obj([
                                ("id", l.id.clone().into()),
                                ("state", l.state_at(self.clock).into()),
                            ])
                        })
                        .collect(),
                ),
            ),
            (
                "cars",
                Json::Array(
                    self.cars
                        .iter()
                        .take(24)
                        .map(|c| {
                            Json::obj([
                                ("id", c.id.clone().into()),
                                ("lane", c.lane_id.clone().into()),
                                ("state", c.state.name().into()),
                                ("speed", (c.speed as f64).into()),
                                ("pos", arr3_json(&c.pos)),
                                ("lod", (c.lod as f64).into()),
                            ])
                        })
                        .collect(),
                ),
            ),
            (
                "pedestrians",
                Json::Array(
                    self.peds
                        .iter()
                        .take(24)
                        .map(|p| {
                            Json::obj([
                                ("id", p.id.clone().into()),
                                ("state", p.state.name().into()),
                                ("pos", arr3_json(&p.pos)),
                                ("lod", (p.lod as f64).into()),
                            ])
                        })
                        .collect(),
                ),
            ),
            ("chunk_agents", Json::Array(chunk_agents)),
            ("flags", Json::Array(flag_items)),
        ])
    }
}

/// Scripted preview used by the IDE pane: run N steps of the city with the
/// given player/danger/weather, optionally moving the player or dropping a
/// danger mid-run. `script` JSON:
/// {traffic:{...config...}, player:[x,y,z], steps:[{dt, player, danger,
///   has_danger, weather}], total_steps}
pub fn simulate(script: &Json) -> Json {
    let cfg = match script.get("traffic") {
        Some(t) => traffic_config_from_json(t),
        None => TrafficCollection::preset("downtown"),
    };
    let mut inp = CityInputs {
        player: script
            .get("player")
            .and_then(|j| j.as_vec_n::<3>())
            .unwrap_or([0.0; 3]),
        dt: 0.1,
        ..Default::default()
    };
    let mut sim = CitySim::new(cfg);
    let steps_json = script.get("steps").and_then(Json::as_array);
    let mut trace: Vec<Json> = Vec::new();
    let run_step = |sim: &mut CitySim, inp: &CityInputs, trace: &mut Vec<Json>| {
        let (events, sounds) = sim.tick(inp);
        trace.push(Json::obj([
            ("step", (trace.len() as f64).into()),
            ("hour", (sim.hour as f64).into()),
            ("rush_hour", Json::Bool(in_rush_hour(&sim.cfg, sim.hour))),
            ("effective_density", (effective_density(&sim.cfg, sim.hour) as f64).into()),
            ("cars_driving", (sim.cars.iter().filter(|c| c.state == CarState::Driving).count() as f64).into()),
            ("cars_waiting", (sim.cars.iter().filter(|c| matches!(c.state, CarState::WaitingLight | CarState::Queued)).count() as f64).into()),
            ("peds_crossing", (sim.peds.iter().filter(|p| p.state == PedState::Crossing).count() as f64).into()),
            ("peds_fleeing", (sim.peds.iter().filter(|p| p.state == PedState::Fleeing).count() as f64).into()),
            ("sleeping", ((sim.cars.iter().filter(|c| c.lod >= 2).count() + sim.peds.iter().filter(|p| p.lod >= 2).count()) as f64).into()),
            (
                "events",
                Json::Array(
                    events
                        .iter()
                        .map(|(k, d)| Json::obj([("kind", k.clone().into()), ("detail", d.clone().into())]))
                        .collect(),
                ),
            ),
            ("sounds", Json::Array(sounds.iter().map(|s| Json::from(s.as_str())).collect())),
            (
                "lights",
                Json::Array(
                    sim.cfg
                        .lights
                        .iter()
                        .map(|l| Json::from(l.state_at(sim.clock)))
                        .collect(),
                ),
            ),
        ]));
    };
    match steps_json {
        Some(steps) => {
            for step in steps {
                if let Some(p) = step.get("player").and_then(|j| j.as_vec_n::<3>()) {
                    inp.player = p;
                }
                if let Some(d) = step.get("danger").and_then(|j| j.as_vec_n::<3>()) {
                    inp.danger = d;
                    inp.has_danger = true;
                }
                if let Some(h) = step.get("has_danger").and_then(Json::as_bool) {
                    inp.has_danger = h;
                }
                if let Some(w) = step.get("weather").and_then(Json::as_str) {
                    inp.weather = w.to_string();
                }
                inp.dt = step.get("dt").and_then(Json::as_f32).unwrap_or(0.1);
                run_step(&mut sim, &inp, &mut trace);
            }
        }
        None => {
            let total = script
                .get("total_steps")
                .and_then(Json::as_f64)
                .unwrap_or(120.0) as usize;
            for _ in 0..total.min(2000) {
                run_step(&mut sim, &inp, &mut trace);
            }
        }
    }
    let mut out = sim.summary_json();
    out.set("trace", Json::Array(trace));
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn presets_round_trip_and_validate() {
        let coll = TrafficCollection {
            id: "traffic".into(),
            configs: TrafficCollection::presets(),
        };
        assert!(!coll.has_errors(), "{:?}", coll.validate());
        assert_eq!(coll.configs.len(), 3);
        let j = coll.to_json();
        assert_eq!(j.get("format").and_then(Json::as_str), Some("neon.traffic.v1"));
        let back = TrafficCollection::from_json(&j).unwrap();
        assert_eq!(back.configs.len(), 3);
        let downtown = back.config("downtown").unwrap();
        assert_eq!(downtown.lights.len(), 2);
        assert_eq!(downtown.lanes.len(), 3);
        assert_eq!(downtown.crosswalks.len(), 2);
        // Bare-config shape also parses.
        let bare = traffic_config_to_json(downtown);
        let coll2 = TrafficCollection::from_json(&bare).unwrap();
        assert_eq!(coll2.configs.len(), 1);
    }

    #[test]
    fn light_cycle_green_amber_red_with_phase_offset() {
        let l = TrafficLight {
            id: "l".into(),
            name: String::new(),
            pos: [0.0; 3],
            green_secs: 10.0,
            amber_secs: 2.0,
            red_secs: 8.0,
            phase_offset: 0.0,
            group: String::new(),
            facing: [0.0, 1.0],
            horn_sound: String::new(),
            click_sound: String::new(),
        };
        assert!((l.cycle_secs() - 20.0).abs() < 1e-4);
        assert_eq!(l.state_at(0.0), "green");
        assert_eq!(l.state_at(9.9), "green");
        assert_eq!(l.state_at(10.0), "amber");
        assert_eq!(l.state_at(11.9), "amber");
        assert_eq!(l.state_at(12.0), "red");
        assert_eq!(l.state_at(19.9), "red");
        assert_eq!(l.state_at(20.0), "green"); // wraps
        assert_eq!(l.state_at(100.0), "green"); // 100 % 20 == 0
        // Phase offset shifts the whole cycle.
        let mut shifted = l.clone();
        shifted.phase_offset = 5.0;
        assert_eq!(shifted.state_at(7.0), "red"); // local 12
        assert_eq!(shifted.state_at(15.0), "green"); // local 0 (wraps)
    }

    #[test]
    fn rush_windows_wrap_and_multiply() {
        let mut cfg = TrafficCollection::preset("downtown");
        assert!(in_rush_hour(&cfg, 8.0));
        assert!(!in_rush_hour(&cfg, 12.0));
        assert!(in_rush_hour(&cfg, 17.5));
        assert!((rush_multiplier(&cfg, 17.5) - 1.8).abs() < 1e-4);
        assert!((effective_density(&cfg, 17.5) - 1.0).abs() < 1e-4); // 0.6*1.8 clamped
        // Overnight wrap window.
        cfg.rush_windows = vec![RushWindow {
            start_hour: 22.0,
            end_hour: 2.0,
            multiplier: 0.5,
            label: "night".into(),
        }];
        assert!(in_rush_hour(&cfg, 23.0));
        assert!(in_rush_hour(&cfg, 1.0));
        assert!(!in_rush_hour(&cfg, 12.0));
    }

    #[test]
    fn cars_stop_at_red_light_and_go_on_green() {
        let cfg = TrafficCollection::preset("downtown");
        let lane = cfg.lanes[0].clone(); // main_ns guarded by light_ns
        let light = &cfg.lights[0]; // green 14, amber 3, red 14, offset 0
        assert_eq!(light.state_at(20.0), "red");
        assert_eq!(light.state_at(15.0), "amber");
        assert_eq!(light.state_at(1.0), "green");
        let mut car = CarAgent {
            id: "car_1".into(),
            lane_id: lane.id.clone(),
            s: lane.length() - 8.0, // 8m before the stop line (brake distance 12)
            speed: 8.0,
            state: CarState::Driving,
            pos: lane.point_at(lane.length() - 8.0),
            horn_timer: 99.0,
            think_timer: 0.0,
            lod: 0,
        };
        // Red: must stop at the line.
        let red = CityInputs { dt: 0.1, clock: 20.0, ..Default::default() };
        tick_car(&cfg, &mut car, &lane, None, &red);
        assert_eq!(car.state, CarState::WaitingLight);
        // Amber: still stop.
        car.state = CarState::Driving;
        car.speed = 8.0;
        let amber = CityInputs { dt: 0.1, clock: 15.0, ..Default::default() };
        tick_car(&cfg, &mut car, &lane, None, &amber);
        assert_eq!(car.state, CarState::WaitingLight);
        // Queued behind a car ahead on red/amber.
        tick_car(&cfg, &mut car, &lane, Some(2.0), &amber);
        assert_eq!(car.state, CarState::Queued);
        // Green: pulls away.
        car.state = CarState::Driving;
        car.speed = 0.0;
        let green = CityInputs { dt: 0.1, clock: 1.0, ..Default::default() };
        tick_car(&cfg, &mut car, &lane, None, &green);
        assert_eq!(car.state, CarState::Driving);
        assert!(car.speed > 0.0);
    }

    #[test]
    fn pedestrians_wait_then_cross_on_green() {
        let cfg = TrafficCollection::preset("downtown");
        let xw = cfg.crosswalks[0].clone(); // light_ew: green14+amber3+red14, offset17 → green for clock in [14,28)
        let mut ped = PedAgent {
            id: "ped_1".into(),
            crosswalk_id: xw.id.clone(),
            s: 0.0,
            state: PedState::Walking,
            pos: xw.points[0],
            wait_timer: 0.0,
            flee_timer: 0.0,
            think_timer: 0.0,
            lod: 0,
            anchor: xw.points[0],
            wander_target: xw.points[0],
            jitter: 0.5,
        };
        let i0 = CityInputs { dt: 0.1, clock: 20.0, ..Default::default() };
        tick_ped(&cfg, &mut ped, Some(&xw), &i0);
        assert_eq!(ped.state, PedState::WaitingCurb);
        // Wait out the timer on green → crossing.
        ped.wait_timer = 0.05;
        tick_ped(&cfg, &mut ped, Some(&xw), &i0);
        assert_eq!(ped.state, PedState::Crossing);
        // Cross to the end.
        for _ in 0..200 {
            tick_ped(&cfg, &mut ped, Some(&xw), &CityInputs { dt: 0.2, clock: 20.0, ..Default::default() });
            if ped.state == PedState::Walking {
                break;
            }
        }
        assert_eq!(ped.state, PedState::Walking);
    }

    #[test]
    fn crowd_flees_danger_then_calms() {
        let cfg = TrafficCollection::preset("downtown");
        let mut ped = PedAgent {
            id: "crowd_1".into(),
            crosswalk_id: String::new(),
            s: 0.0,
            state: PedState::Walking,
            pos: [5.0, 0.0, 5.0],
            wait_timer: 0.0,
            flee_timer: 0.0,
            think_timer: 0.0,
            lod: 0,
            anchor: [5.0, 0.0, 5.0],
            wander_target: [5.0, 0.0, 5.0],
            jitter: 0.3,
        };
        let danger = CityInputs {
            dt: 0.5,
            danger: [6.0, 0.0, 5.0],
            has_danger: true,
            ..Default::default()
        };
        let ev = tick_ped(&cfg, &mut ped, None, &danger);
        assert_eq!(ped.state, PedState::Fleeing);
        assert!(ev.iter().any(|(k, _)| k == "flee_start"));
        assert!(ped.pos[0] < 5.0, "must run away from danger at x=6: {:?}", ped.pos);
        // Danger gone; flee memory keeps them running briefly, then calms.
        let calm = CityInputs { dt: 0.5, ..Default::default() };
        for _ in 0..40 {
            tick_ped(&cfg, &mut ped, None, &calm);
            if ped.state == PedState::Walking {
                break;
            }
        }
        assert_eq!(ped.state, PedState::Walking);
    }

    #[test]
    fn lod_sleeping_and_chunk_counts() {
        let cfg = TrafficCollection::preset("downtown");
        assert_eq!(lod_tier(10.0, &cfg), 0);
        assert_eq!(lod_tier(120.0, &cfg), 1);
        assert_eq!(lod_tier(500.0, &cfg), 2);
        let mut sim = CitySim::new(cfg.clone());
        // Player at origin: ring-road cars at (±40,±40) are ~56m → active.
        let far = CityInputs { player: [5000.0, 0.0, 5000.0], dt: 0.1, ..Default::default() };
        sim.tick(&far);
        assert!(sim.cars.iter().all(|c| c.lod == 2 && c.state == CarState::Sleeping));
        assert!(sim.peds.iter().all(|p| p.lod == 2));
        // Back near the city: agents wake.
        let near = CityInputs { player: [0.0, 0.0, 0.0], dt: 0.1, ..Default::default() };
        sim.tick(&near);
        assert!(sim.cars.iter().any(|c| c.lod < 2));
        // Chunk coords sane.
        assert_eq!(chunk_coord(&[10.0, 0.0, 70.0], 64.0), (0, 1));
        assert_eq!(chunk_coord(&[-10.0, 0.0, -70.0], 64.0), (-1, -2));
        let summary = sim.summary_json();
        assert!(!summary.get("chunk_agents").and_then(Json::as_array).unwrap().is_empty());
    }

    #[test]
    fn simulate_script_story() {
        let script = Json::parse(
            r#"{"traffic":{"id":"downtown","density":0.8,"max_cars":12,"max_pedestrians":10,"max_crowd":10,
              "lanes":[{"id":"main_ns","points":[[3,0,-80],[3,0,-14],[3,0,80]],"speed_limit":11,"light_id":"light_ns"}],
              "lights":[{"id":"light_ns","pos":[0,0,-14],"green_secs":5,"amber_secs":2,"red_secs":5,"phase_offset":0,"group":"ns","facing":[0,1]}],
              "crosswalks":[{"id":"cross_main","points":[[-2,0,-9],[8,0,-9]],"light_id":"light_ns","wait_secs":1}],
              "rush_windows":[{"start_hour":7,"end_hour":10,"multiplier":1.5,"label":"morning"}],
              "start_hour":8,"day_length_hours":3600},
              "player":[0,0,0],
              "steps":[
                {"dt":0.5},{"dt":0.5},{"dt":0.5},{"dt":0.5},{"dt":0.5},{"dt":0.5},
                {"dt":0.5,"danger":[0,0,-9],"has_danger":true},
                {"dt":0.5,"danger":[0,0,-9],"has_danger":true},
                {"dt":0.5,"has_danger":false},
                {"dt":0.5}
              ]}"#,
        )
        .unwrap();
        let out = simulate(&script);
        assert_eq!(out.get("format").and_then(Json::as_str), Some("neon.traffic.simulate.v1"));
        assert_eq!(out.get("rush_hour").and_then(Json::as_bool), Some(true));
        let trace = out.get("trace").and_then(Json::as_array).unwrap();
        assert_eq!(trace.len(), 10);
        // Somewhere in the story a ped flees from the danger drop.
        let fled = trace.iter().any(|s| {
            s.get("peds_fleeing").and_then(Json::as_f64).map(|v| v > 0.0).unwrap_or(false)
        });
        assert!(fled, "crowd/peds must flee when danger appears: {trace:?}");
        // Flags include rush hour + a light state.
        let flags = out.get("flags").and_then(Json::as_array).unwrap();
        assert!(flags.iter().any(|f| f.get("name").and_then(Json::as_str) == Some("city_rush_hour")));
        assert!(flags.iter().any(|f| {
            f.get("name").and_then(Json::as_str).map(|n| n.starts_with("city_light_")).unwrap_or(false)
        }));
    }
}
