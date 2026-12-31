//! Making and playing a game inside the IDE.
//!
//! Two pieces live here:
//!
//! * [`scaffold`] writes a ready-to-open game project (config, model, scene and
//!   a README) so a new game is one click away,
//! * [`Runtime`] is a small, deterministic character runtime — gravity, jumping,
//!   axis-resolved AABB collisions, pickups, scoring and a timer — that renders
//!   through [`crate::render`]. It is what the IDE's Play button ticks, and it
//!   is fully unit-tested, so "make a game in the IDE" does not depend on a
//!   window, a GPU driver or a second application.

use std::path::{Path, PathBuf};

use crate::json::Json;
use crate::mesh;
use crate::model::ModelDocument;
use crate::render::{self, AtmospherePreset, Frame, Instance, Light, Material, PointLight, QualityPreset, Settings, SurfacePattern};
use crate::scene::{Scene, Transform};
use crate::viewport::{Camera, Vec3};

/// Player half extents (x, y, z) in world units.
pub const PLAYER_HALF: Vec3 = Vec3 {
    x: 0.4,
    y: 0.9,
    z: 0.4,
};

/// Gameplay tuning, stored in `game.neon.json`.
#[derive(Clone, Debug, PartialEq)]
pub struct GameConfig {
    /// Game name.
    pub name: String,
    /// Downward acceleration in units/s².
    pub gravity: f32,
    /// Horizontal run speed in units/s.
    pub speed: f32,
    /// Upward velocity applied when jumping.
    pub jump: f32,
    /// Horizontal damping applied when there is no input.
    pub friction: f32,
    /// Horizontal pick-up radius.
    pub pickup_radius: f32,
    /// Session length in seconds.
    pub time_limit: f32,
    /// Deterministic world seed used for procedural props and debug telemetry.
    pub seed: u64,
    /// Starting lives before losing on hazards.
    pub lives: u32,
    /// Sprint speed multiplier when holding Shift.
    pub sprint_mult: f32,
    /// Number of jumps before landing (2 = double jump).
    pub max_jumps: u32,
    /// Points awarded per pickup before combo multiplier.
    pub pickup_value: u32,
    /// Goal portal trigger radius.
    pub goal_radius: f32,
    /// Number of procedural seeded world props (pillars & beacons).
    pub prop_count: u32,
    /// Enable procedural sound effects in exported games.
    pub sound_enabled: bool,
    /// Chase camera distance in world units.
    pub cam_distance: f32,
    /// Chase camera pitch angle in radians.
    pub cam_pitch: f32,
    /// Chase camera vertical field of view in degrees.
    pub cam_fov_deg: f32,
    /// World time-of-day atmosphere preset id.
    pub atmosphere: String,
    /// Default graphics quality preset id.
    pub quality: String,
    /// Sun elevation angle in degrees.
    pub sun_elevation: f32,
    /// Sun azimuth angle in degrees.
    pub sun_azimuth: f32,
    /// Sun/moon directional intensity.
    pub sun_intensity: f32,
    /// ACES exposure multiplier.
    pub exposure: f32,
    /// HDR bloom intensity.
    pub bloom: f32,
    /// Vignette intensity.
    pub vignette: f32,
    /// Height-aware aerial fog density.
    pub fog_density: f32,
    /// Post-process contrast multiplier.
    pub contrast: f32,
    /// Post-process saturation multiplier.
    pub saturation: f32,
    /// Procedural fBM clouds toggle.
    pub clouds: bool,
    /// Ray-traced glossy reflections toggle.
    pub reflections: bool,
    /// FXAA edge smoothing toggle.
    pub fxaa: bool,
    /// Cinema horizontal anamorphic flare streak toggle.
    pub anamorphic: bool,
}

impl Default for GameConfig {
    fn default() -> Self {
        Self {
            name: "NEON Game".to_string(),
            gravity: 22.0,
            speed: 6.0,
            jump: 8.2,
            friction: 12.0,
            pickup_radius: 0.75,
            time_limit: 90.0,
            seed: 421_337,
            lives: 3,
            sprint_mult: 1.55,
            max_jumps: 1,
            pickup_value: 10,
            goal_radius: 1.8,
            prop_count: 14,
            sound_enabled: true,
            cam_distance: 6.8,
            cam_pitch: 0.38,
            cam_fov_deg: 54.0,
            atmosphere: "golden_hour".to_string(),
            quality: "high".to_string(),
            sun_elevation: 34.0,
            sun_azimuth: -42.0,
            sun_intensity: 2.35,
            exposure: 0.78,
            bloom: 0.36,
            vignette: 0.22,
            fog_density: 0.00045,
            contrast: 1.06,
            saturation: 1.10,
            clouds: true,
            reflections: true,
            fxaa: true,
            anamorphic: true,
        }
    }
}

impl GameConfig {
    /// A configuration with a name.
    pub fn named(name: impl Into<String>) -> Self {
        Self {
            name: name.into(),
            ..Self::default()
        }
    }

    /// Builds the engine directional/sky light rig from this config.
    pub fn build_light(&self) -> Light {
        let mood = AtmospherePreset::parse(&self.atmosphere).unwrap_or(AtmospherePreset::GoldenHour);
        let mut light = Light::atmosphere(mood).with_sun_angles(self.sun_elevation, self.sun_azimuth);
        light.intensity = self.sun_intensity.clamp(0.1, 6.0);
        light.fog_density = self.fog_density.clamp(0.0, 0.02);
        light
    }

    /// Builds renderer [`Settings`] from this config.
    pub fn build_settings(&self, width: usize, height: usize, realtime: bool) -> Settings {
        let preset = QualityPreset::parse(&self.quality).unwrap_or(QualityPreset::High);
        let mut s = Settings::for_preset(preset, width, height);
        s.exposure = self.exposure.clamp(0.2, 2.5);
        s.bloom = self.bloom.clamp(0.0, 1.5);
        s.vignette = self.vignette.clamp(0.0, 0.8);
        s.contrast = self.contrast.clamp(0.75, 1.4);
        s.saturation = self.saturation.clamp(0.0, 2.0);
        s.clouds = self.clouds;
        s.reflections = self.reflections && (!realtime || !matches!(preset, QualityPreset::Low | QualityPreset::Medium));
        s.fxaa = self.fxaa;
        s.anamorphic = self.anamorphic;
        if realtime {
            s.sampling = 1;
        }
        s
    }

    /// Serialises the configuration.
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("name", Json::from(self.name.as_str())),
            ("gravity", Json::number(self.gravity as f64)),
            ("speed", Json::number(self.speed as f64)),
            ("jump", Json::number(self.jump as f64)),
            ("friction", Json::number(self.friction as f64)),
            ("pickup_radius", Json::number(self.pickup_radius as f64)),
            ("time_limit", Json::number(self.time_limit as f64)),
            ("seed", Json::number(self.seed as f64)),
            ("lives", Json::number(self.lives as f64)),
            ("sprint_mult", Json::number(self.sprint_mult as f64)),
            ("max_jumps", Json::number(self.max_jumps as f64)),
            ("pickup_value", Json::number(self.pickup_value as f64)),
            ("goal_radius", Json::number(self.goal_radius as f64)),
            ("prop_count", Json::number(self.prop_count as f64)),
            ("sound_enabled", Json::Bool(self.sound_enabled)),
            ("cam_distance", Json::number(self.cam_distance as f64)),
            ("cam_pitch", Json::number(self.cam_pitch as f64)),
            ("cam_fov_deg", Json::number(self.cam_fov_deg as f64)),
            ("atmosphere", Json::from(self.atmosphere.as_str())),
            ("quality", Json::from(self.quality.as_str())),
            ("sun_elevation", Json::number(self.sun_elevation as f64)),
            ("sun_azimuth", Json::number(self.sun_azimuth as f64)),
            ("sun_intensity", Json::number(self.sun_intensity as f64)),
            ("exposure", Json::number(self.exposure as f64)),
            ("bloom", Json::number(self.bloom as f64)),
            ("vignette", Json::number(self.vignette as f64)),
            ("fog_density", Json::number(self.fog_density as f64)),
            ("contrast", Json::number(self.contrast as f64)),
            ("saturation", Json::number(self.saturation as f64)),
            ("clouds", Json::Bool(self.clouds)),
            ("reflections", Json::Bool(self.reflections)),
            ("fxaa", Json::Bool(self.fxaa)),
            ("anamorphic", Json::Bool(self.anamorphic)),
        ])
    }

    /// Parses a configuration, falling back to defaults per field.
    pub fn from_json(value: &Json) -> Self {
        let mut config = Self::default();
        if let Some(name) = value.get("name").and_then(Json::as_str) { config.name = name.to_string(); }
        if let Some(gravity) = value.get("gravity").and_then(Json::as_f32) { config.gravity = gravity.max(0.0); }
        if let Some(speed) = value.get("speed").and_then(Json::as_f32) { config.speed = speed.max(0.5); }
        if let Some(jump) = value.get("jump").and_then(Json::as_f32) { config.jump = jump.max(1.0); }
        if let Some(friction) = value.get("friction").and_then(Json::as_f32) { config.friction = friction.max(0.0); }
        if let Some(radius) = value.get("pickup_radius").and_then(Json::as_f32) { config.pickup_radius = radius.clamp(0.1, 5.0); }
        if let Some(limit) = value.get("time_limit").and_then(Json::as_f32) { config.time_limit = limit.clamp(5.0, 3600.0); }
        if let Some(seed) = value.get("seed").and_then(Json::as_i64) { config.seed = seed.unsigned_abs(); }
        if let Some(lives) = value.get("lives").and_then(Json::as_usize) { config.lives = lives.clamp(1, 20) as u32; }
        if let Some(mult) = value.get("sprint_mult").and_then(Json::as_f32) { config.sprint_mult = mult.clamp(1.0, 3.0); }
        if let Some(jumps) = value.get("max_jumps").and_then(Json::as_usize) { config.max_jumps = jumps.clamp(1, 5) as u32; }
        if let Some(v) = value.get("pickup_value").and_then(Json::as_usize) { config.pickup_value = v.clamp(1, 1000) as u32; }
        if let Some(v) = value.get("goal_radius").and_then(Json::as_f32) { config.goal_radius = v.clamp(0.5, 10.0); }
        if let Some(v) = value.get("prop_count").and_then(Json::as_usize) { config.prop_count = v.clamp(0, 48) as u32; }
        if let Some(v) = value.get("sound_enabled").and_then(Json::as_bool) { config.sound_enabled = v; }
        if let Some(v) = value.get("cam_distance").and_then(Json::as_f32) { config.cam_distance = v.clamp(3.0, 22.0); }
        if let Some(v) = value.get("cam_pitch").and_then(Json::as_f32) { config.cam_pitch = v.clamp(0.08, 1.25); }
        if let Some(v) = value.get("cam_fov_deg").and_then(Json::as_f32) { config.cam_fov_deg = v.clamp(35.0, 105.0); }
        if let Some(s) = value.get("atmosphere").and_then(Json::as_str) { config.atmosphere = s.to_string(); }
        if let Some(s) = value.get("quality").and_then(Json::as_str) { config.quality = s.to_string(); }
        if let Some(v) = value.get("sun_elevation").and_then(Json::as_f32) { config.sun_elevation = v.clamp(4.0, 88.0); }
        if let Some(v) = value.get("sun_azimuth").and_then(Json::as_f32) { config.sun_azimuth = v.clamp(-180.0, 180.0); }
        if let Some(v) = value.get("sun_intensity").and_then(Json::as_f32) { config.sun_intensity = v.clamp(0.1, 6.0); }
        if let Some(v) = value.get("exposure").and_then(Json::as_f32) { config.exposure = v.clamp(0.2, 2.5); }
        if let Some(v) = value.get("bloom").and_then(Json::as_f32) { config.bloom = v.clamp(0.0, 1.5); }
        if let Some(v) = value.get("vignette").and_then(Json::as_f32) { config.vignette = v.clamp(0.0, 0.8); }
        if let Some(v) = value.get("fog_density").and_then(Json::as_f32) { config.fog_density = v.clamp(0.0, 0.02); }
        if let Some(v) = value.get("contrast").and_then(Json::as_f32) { config.contrast = v.clamp(0.75, 1.4); }
        if let Some(v) = value.get("saturation").and_then(Json::as_f32) { config.saturation = v.clamp(0.0, 2.0); }
        if let Some(v) = value.get("clouds").and_then(Json::as_bool) { config.clouds = v; }
        if let Some(v) = value.get("reflections").and_then(Json::as_bool) { config.reflections = v; }
        if let Some(v) = value.get("fxaa").and_then(Json::as_bool) { config.fxaa = v; }
        if let Some(v) = value.get("anamorphic").and_then(Json::as_bool) { config.anamorphic = v; }
        config
    }

    /// Reads a configuration from `game.neon.json`.
    pub fn load(path: impl AsRef<Path>) -> Result<Self, String> {
        let path = path.as_ref();
        let text = std::fs::read_to_string(path)
            .map_err(|error| format!("cannot read {}: {error}", path.display()))?;
        let json = Json::parse(&text).map_err(|error| format!("{}: {error}", path.display()))?;
        Ok(Self::from_json(&json))
    }
}

/// Keyboard state for one tick.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Input {
    /// `-1` = backward, `1` = forward.
    pub forward: f32,
    /// `-1` = left, `1` = right.
    pub strafe: f32,
    /// Jump requested this tick.
    pub jump: bool,
    /// Sprint held this tick (Shift).
    pub sprint: bool,
}

impl Input {
    /// Clamps the axes into `-1..=1`.
    pub fn clamped(self) -> Self {
        Self {
            forward: self.forward.clamp(-1.0, 1.0),
            strafe: self.strafe.clamp(-1.0, 1.0),
            jump: self.jump,
            sprint: self.sprint,
        }
    }

    /// `true` when no axis is pressed.
    pub fn is_idle(self) -> bool {
        self.forward.abs() < 1e-3 && self.strafe.abs() < 1e-3
    }
}

/// Interactive platform behaviour type.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Default)]
pub enum BlockKind {
    /// Standard architectural platform.
    #[default]
    Solid,
    /// Oscillates along `move_axis` and carries the player on top.
    Moving,
    /// Jump pad that launches the player upward.
    Bounce,
    /// Hazard that costs a life and respawns at the last checkpoint.
    Hazard,
    /// Saves the player's respawn checkpoint on contact.
    Checkpoint,
}

impl BlockKind {
    pub fn parse(raw: &str) -> Self {
        match raw.trim().to_ascii_lowercase().as_str() {
            "moving" => Self::Moving,
            "bounce" | "jump" | "pad" => Self::Bounce,
            "hazard" | "lava" | "spike" => Self::Hazard,
            "checkpoint" | "save" => Self::Checkpoint,
            _ => Self::Solid,
        }
    }

    pub fn as_str(self) -> &'static str {
        match self {
            Self::Solid => "solid",
            Self::Moving => "moving",
            Self::Bounce => "bounce",
            Self::Hazard => "hazard",
            Self::Checkpoint => "checkpoint",
        }
    }
}

/// An axis-aligned box platform or hazard.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Block {
    /// Current world centre.
    pub center: Vec3,
    /// Rest/origin centre for moving platforms.
    pub base_center: Vec3,
    /// Half extents.
    pub half: Vec3,
    /// Behaviour kind.
    pub kind: BlockKind,
    /// Oscillation axis (`0` = X, `1` = Y, `2` = Z).
    pub move_axis: u8,
    /// Oscillation amplitude in world units.
    pub move_amp: f32,
    /// Oscillation speed in radians/second.
    pub move_speed: f32,
    /// Upward launch velocity for `Bounce` pads.
    pub bounce_force: f32,
    /// Optional designer color override (linear RGB `0..=1`).
    pub color: Option<[f32; 3]>,
    /// Optional roughness override (`0.04..=1.0`).
    pub roughness: Option<f32>,
    /// Optional metallic override (`0.0..=1.0`).
    pub metallic: Option<f32>,
    /// Optional clearcoat override (`0.0..=1.0`).
    pub clearcoat: Option<f32>,
    /// Optional HDR emissive override (`0.0..=16.0`).
    pub emissive: Option<f32>,
    /// Optional procedural PBR surface pattern override.
    pub pattern: Option<SurfacePattern>,
    /// Optional visual shader graph: index into [`Runtime::shader_graphs`]
    /// (loaded from `logic/shaders/<id>.shadergraph.json`). The level JSON
    /// key is `"shader_graph"` (a graph id string). Stored as an index so
    /// `Block` stays `Copy` for the physics loop.
    pub shader_graph: Option<u32>,
}

impl Block {
    /// A solid block from a centre and half extents.
    pub fn new(center: Vec3, half: Vec3) -> Self {
        Self {
            center,
            base_center: center,
            half,
            kind: BlockKind::Solid,
            move_axis: 0,
            move_amp: 0.0,
            move_speed: 1.4,
            bounce_force: 14.5,
            color: None,
            roughness: None,
            metallic: None,
            clearcoat: None,
            emissive: None,
            pattern: None,
            shader_graph: None,
        }
    }

    /// Builder: sets platform kind.
    pub fn with_kind(mut self, kind: BlockKind) -> Self {
        self.kind = kind;
        self
    }

    /// Overlap test against another box.
    pub fn overlaps(&self, center: Vec3, half: Vec3) -> bool {
        (self.center.x - center.x).abs() < self.half.x + half.x
            && (self.center.y - center.y).abs() < self.half.y + half.y
            && (self.center.z - center.z).abs() < self.half.z + half.z
    }

    /// Computes platform position at time `t`.
    pub fn position_at(&self, t: f32) -> Vec3 {
        if self.kind != BlockKind::Moving || self.move_amp.abs() < 1e-4 {
            return self.base_center;
        }
        let offset = (t * self.move_speed).sin() * self.move_amp;
        let mut p = self.base_center;
        match self.move_axis {
            0 => p.x += offset,
            1 => p.y += offset,
            _ => p.z += offset,
        }
        p
    }
}

/// Deterministic SplitMix64 generator used for repeatable world seeds.
pub struct SeedRng {
    state: u64,
}

impl SeedRng {
    pub fn new(seed: u64) -> Self {
        Self { state: seed ^ 0x9e37_79b9_7f4a_7c15 }
    }

    pub fn next_u64(&mut self) -> u64 {
        self.state = self.state.wrapping_add(0x9e37_79b9_7f4a_7c15);
        let mut z = self.state;
        z = (z ^ (z >> 30)).wrapping_mul(0xbf58_476d_1ce4_e5b9);
        z = (z ^ (z >> 27)).wrapping_mul(0x94d0_49bb_1331_11eb);
        z ^ (z >> 31)
    }

    pub fn next_f32(&mut self) -> f32 {
        ((self.next_u64() >> 40) as f32) / ((1u32 << 24) as f32)
    }
}

/// Generates deterministic surrounding pillars/monoliths from a world seed.
pub fn seed_props(seed: u64, count: usize) -> Vec<(Vec3, Vec3, bool)> {
    let mut rng = SeedRng::new(seed);
    let mut out = Vec::with_capacity(count);
    for i in 0..count {
        let angle = (i as f32 / count.max(1) as f32) * std::f32::consts::TAU
            + (rng.next_f32() - 0.5) * 0.35;
        let radius = 14.0 + rng.next_f32() * 14.0;
        let height = 2.0 + rng.next_f32() * 9.5;
        let width = 0.8 + rng.next_f32() * 1.4;
        let beacon = rng.next_f32() > 0.65;
        out.push((
            Vec3::new(angle.cos() * radius, height * 0.5, angle.sin() * radius),
            Vec3::new(width, height, width),
            beacon,
        ));
    }
    out
}

/// A collectible.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Pickup {
    /// World position.
    pub position: Vec3,
    /// Whether it has been collected.
    pub taken: bool,
}

/// Session state.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Status {
    /// Still playing.
    Running,
    /// Every pick-up collected (or goal reached).
    Won,
    /// The time limit expired.
    TimedOut,
    /// Ran out of lives on hazards.
    Lost,
}

impl Status {
    /// Lower-case label for the HUD.
    pub fn as_str(self) -> &'static str {
        match self {
            Status::Running => "running",
            Status::Won => "won",
            Status::TimedOut => "timed out",
            Status::Lost => "lost",
        }
    }

    /// `true` when the session is over.
    pub fn is_over(self) -> bool {
        !matches!(self, Status::Running)
    }
}

/// A glowing HDR particle spark emitted on pickups, bounces, checkpoints, hazards, and win.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Particle {
    pub position: Vec3,
    pub velocity: Vec3,
    pub color: [f32; 3],
    pub life: f32,
    pub max_life: f32,
    pub size: f32,
}

/// A playable session.
#[derive(Clone, Debug)]
pub struct Runtime {
    /// Tuning.
    pub config: GameConfig,
    /// Player body centre.
    pub position: Vec3,
    /// Player velocity.
    pub velocity: Vec3,
    /// Whether the player stands on something.
    pub on_ground: bool,
    /// Platforms and hazards.
    pub blocks: Vec<Block>,
    /// Collectibles.
    pub pickups: Vec<Pickup>,
    /// Designer-placed colored local point lights from `level.neon.json`.
    pub custom_lights: Vec<PointLight>,
    /// Active HDR particle sparks.
    pub particles: Vec<Particle>,
    /// Optional finish gate position.
    pub goal: Option<Vec3>,
    /// Active deterministic seed driving props and debug overlay.
    pub world_seed: u64,
    /// Collected score.
    pub score: usize,
    /// Remaining lives.
    pub lives_left: u32,
    /// Current combo multiplier (`1..=4`).
    pub combo: u32,
    /// Remaining jumps before touching ground.
    pub jumps_left: u32,
    /// Active checkpoint respawn point.
    pub checkpoint: Vec3,
    /// Simulated seconds.
    pub elapsed: f32,
    /// Session state.
    pub status: Status,
    /// Input applied by the IDE for the next tick.
    pub input: Input,
    /// Ticks simulated so far.
    pub ticks: u32,
    /// Visual shader graphs loaded from `logic/shaders/`; blocks reference
    /// them by index via [`Block::shader_graph`].
    pub shader_graphs: Vec<crate::shadergraph::ShaderGraph>,
    spawn: Vec3,
    jump_buffer: f32,
    grace: f32,
    combo_timer: f32,
    invuln_timer: f32,
}

impl Runtime {
    /// A starter level: a lap of platforms, six pick-ups and three pillars.
    pub fn starter(config: GameConfig) -> Self {
        let blocks = vec![
            Block::new(Vec3::new(4.0, 0.5, -4.0), Vec3::new(2.0, 0.5, 2.0)),
            Block::new(Vec3::new(-4.0, 1.0, -3.0), Vec3::new(1.5, 1.0, 1.5)),
            Block::new(Vec3::new(0.0, 1.5, -6.0), Vec3::new(1.2, 1.5, 1.2)),
            Block::new(Vec3::new(5.0, 1.0, 3.0), Vec3::new(1.0, 1.0, 1.0)),
        ];
        let mut pickups = Vec::new();
        for index in 0..6 {
            let angle = std::f32::consts::TAU * index as f32 / 6.0;
            pickups.push(Pickup {
                position: Vec3::new(angle.cos() * 5.0, 1.1, angle.sin() * 5.0),
                taken: false,
            });
        }
        pickups.push(Pickup {
            position: Vec3::new(0.0, 3.4, -6.0),
            taken: false,
        });
        let world_seed = config.seed;
        let lives_left = config.lives;
        let max_jumps = config.max_jumps;
        Self {
            config,
            position: Vec3::new(0.0, PLAYER_HALF.y, 5.0),
            velocity: Vec3::new(0.0, 0.0, 0.0),
            on_ground: true,
            blocks,
            pickups,
            custom_lights: Vec::new(),
            particles: Vec::new(),
            goal: None,
            world_seed,
            score: 0,
            lives_left,
            combo: 1,
            jumps_left: max_jumps,
            checkpoint: Vec3::new(0.0, PLAYER_HALF.y, 5.0),
            elapsed: 0.0,
            status: Status::Running,
            input: Input::default(),
            ticks: 0,
            shader_graphs: Vec::new(),
            spawn: Vec3::new(0.0, PLAYER_HALF.y, 5.0),
            jump_buffer: 0.0,
            grace: 0.0,
            combo_timer: 0.0,
            invuln_timer: 0.0,
        }
    }

    /// Load the optional project course. Coordinates refer to body centres.
    pub fn from_project(root: &Path) -> Result<Self, String> {
        let config = root.join("game.neon.json");
        let mut game = Self::starter(if config.try_exists().map_err(|e| e.to_string())? {
            GameConfig::load(config)?
        } else {
            GameConfig::default()
        });
        game.load_shader_graphs(root);
        let path = root.join("level.neon.json");
        if path.try_exists().map_err(|e| e.to_string())? {
            let text = std::fs::read_to_string(&path).map_err(|e| e.to_string())?;
            Json::parse(&text).map_err(|e| e.to_string())
                .and_then(|level| game.load_course(&level))
                .map_err(|e| format!("level.neon.json: {e}"))?;
        }
        Ok(game)
    }

    /// Loads every `logic/shaders/*.shadergraph.json` graph in the project.
    /// Broken files are skipped (the block falls back to its flat material)
    /// so a bad graph can never stop the game from starting.
    fn load_shader_graphs(&mut self, root: &Path) {
        let dir = root.join("logic").join("shaders");
        let Ok(entries) = std::fs::read_dir(&dir) else { return };
        let mut paths: Vec<PathBuf> = entries
            .filter_map(|e| e.ok().map(|e| e.path()))
            .filter(|p| p.extension().map(|x| x == "json").unwrap_or(false)
                && p.file_name().map(|n| n.to_string_lossy().ends_with(".shadergraph.json")).unwrap_or(false))
            .collect();
        paths.sort();
        for path in paths {
            let Ok(text) = std::fs::read_to_string(&path) else { continue };
            let Ok(json) = Json::parse(&text) else { continue };
            if let Ok(graph) = crate::shadergraph::ShaderGraph::from_json(&json) {
                self.shader_graphs.push(graph);
            }
        }
    }

    /// Index of a loaded shader graph by id, if present.
    pub fn shader_graph_index(&self, id: &str) -> Option<u32> {
        self.shader_graphs
            .iter()
            .position(|g| g.id == id)
            .map(|i| i as u32)
    }

    fn load_course(&mut self, level: &Json) -> Result<(), String> {
        fn point(value: Option<&Json>, label: &str) -> Result<Vec3, String> {
            let error = || format!("{label} needs [x, y, z] within ±1000");
            let xyz = value.and_then(Json::as_array).filter(|a| a.len() == 3).ok_or_else(error)?;
            let component = |i: usize| xyz[i].as_f32().filter(|n| n.abs() <= 1000.0).ok_or_else(error);
            Ok(Vec3::new(component(0)?, component(1)?, component(2)?))
        }
        let list = |key: &str| level.get(key).and_then(Json::as_array)
            .filter(|a| a.len() <= 256).ok_or_else(|| format!("{key} needs an array of up to 256 items"));
        let spawn = point(level.get("spawn"), "spawn")?;
        if spawn.y < PLAYER_HALF.y {
            return Err("spawn height must be at least 0.9".into());
        }
        let mut blocks = Vec::new();
        for (i, item) in list("blocks")?.iter().enumerate() {
            let center = point(item.get("center"), &format!("blocks[{i}].center"))?;
            let size = point(item.get("size"), &format!("blocks[{i}].size"))?;
            if size.x.min(size.y).min(size.z) <= 0.0 {
                return Err(format!("blocks[{i}].size must be positive"));
            }
            let mut block = Block::new(center, Vec3::new(size.x * 0.5, size.y * 0.5, size.z * 0.5));
            if let Some(kind) = item.get("kind").and_then(Json::as_str) {
                block.kind = BlockKind::parse(kind);
            }
            if let Some(axis) = item.get("move_axis").and_then(Json::as_usize) {
                block.move_axis = axis.min(2) as u8;
            }
            if let Some(amp) = item.get("move_amp").and_then(Json::as_f32) {
                block.move_amp = amp.clamp(-40.0, 40.0);
            }
            if let Some(spd) = item.get("move_speed").and_then(Json::as_f32) {
                block.move_speed = spd.clamp(0.1, 12.0);
            }
            if let Some(bf) = item.get("bounce_force").and_then(Json::as_f32) {
                block.bounce_force = bf.clamp(4.0, 40.0);
            }
            if let Some(col) = item.get("color").and_then(Json::as_vec_n::<3>) {
                block.color = Some([col[0].clamp(0.0, 1.0), col[1].clamp(0.0, 1.0), col[2].clamp(0.0, 1.0)]);
            }
            if let Some(v) = item.get("roughness").and_then(Json::as_f32) {
                block.roughness = Some(v.clamp(0.04, 1.0));
            }
            if let Some(v) = item.get("metallic").and_then(Json::as_f32) {
                block.metallic = Some(v.clamp(0.0, 1.0));
            }
            if let Some(v) = item.get("clearcoat").and_then(Json::as_f32) {
                block.clearcoat = Some(v.clamp(0.0, 1.0));
            }
            if let Some(v) = item.get("emissive").and_then(Json::as_f32) {
                block.emissive = Some(v.clamp(0.0, 16.0));
            }
            if let Some(p) = item.get("pattern").and_then(Json::as_str).and_then(SurfacePattern::parse) {
                block.pattern = Some(p);
            }
            if let Some(id) = item.get("shader_graph").and_then(Json::as_str) {
                block.shader_graph = self.shader_graph_index(id);
            }
            if block.overlaps(spawn, PLAYER_HALF) {
                return Err(format!("spawn intersects blocks[{i}]"));
            }
            blocks.push(block);
        }
        let mut custom_lights = Vec::new();
        if let Some(lights_arr) = level.get("lights").and_then(Json::as_array) {
            for item in lights_arr.iter().take(12) {
                if let Ok(pos) = point(item.get("position"), "light.position") {
                    let col = item.get("color").and_then(Json::as_vec_n::<3>).unwrap_or([0.25, 0.85, 1.0]);
                    let intensity = item.get("intensity").and_then(Json::as_f32).unwrap_or(10.0).clamp(0.0, 60.0);
                    let radius = item.get("radius").and_then(Json::as_f32).unwrap_or(12.0).clamp(1.0, 60.0);
                    custom_lights.push(PointLight::new(pos, [col[0].clamp(0.0, 1.0), col[1].clamp(0.0, 1.0), col[2].clamp(0.0, 1.0)], intensity, radius));
                }
            }
        }
        if let Some(seed) = level.get("seed").and_then(Json::as_i64) {
            self.world_seed = seed.unsigned_abs();
        }
        self.goal = level.get("goal").and_then(|g| point(Some(g), "goal").ok());
        let mut pickups = Vec::new();
        for (i, item) in list("pickups")?.iter().enumerate() {
            let position = point(Some(item), &format!("pickups[{i}]"))?;
            pickups.push(Pickup { position, taken: false });
        }
        self.blocks = blocks;
        self.pickups = pickups;
        self.custom_lights = custom_lights;
        self.spawn = spawn;
        self.restart();
        Ok(())
    }

    /// Total number of collectibles.
    pub fn pickup_total(&self) -> usize {
        self.pickups.len()
    }

    /// Advances the simulation by `dt` seconds (clamped and sub-stepped).
    pub fn update(&mut self, dt: f32) {
        if self.status.is_over() {
            return;
        }
        let dt = if dt.is_finite() { dt.clamp(0.0, 0.1) } else { 0.0 };
        if dt <= 0.0 {
            return;
        }
        let input = self.input.clamped();
        self.input.jump = false;
        if input.jump {
            self.jump_buffer = 0.12;
        }

        let steps = ((dt / (1.0 / 120.0)).ceil() as u32).clamp(1, 24);
        let step = dt / steps as f32;
        for s in 0..steps {
            let sub_time = self.elapsed + (s as f32 + 1.0) * step;
            self.step(input, step, sub_time);
            if self.status.is_over() { break; }
        }
        self.elapsed += dt;
        self.ticks += 1;
        if self.status == Status::Running && self.elapsed >= self.config.time_limit {
            self.status = Status::TimedOut;
        }
    }

    fn emit_burst(&mut self, origin: Vec3, color: [f32; 3], count: usize, speed: f32) {
        let mut rng = SeedRng::new(self.world_seed.wrapping_add(self.ticks as u64 * 997 + self.particles.len() as u64));
        for _ in 0..count {
            if self.particles.len() >= 96 {
                break;
            }
            let angle = rng.next_f32() * std::f32::consts::TAU;
            let elev = 0.25 + rng.next_f32() * 0.9;
            let spd = speed * (0.55 + rng.next_f32() * 0.75);
            self.particles.push(Particle {
                position: origin,
                velocity: Vec3::new(angle.cos() * spd, elev * spd, angle.sin() * spd),
                color,
                life: 0.55 + rng.next_f32() * 0.35,
                max_life: 0.85,
                size: 0.08 + rng.next_f32() * 0.07,
            });
        }
    }

    fn step(&mut self, input: Input, dt: f32, world_time: f32) {
        for p in &mut self.particles {
            p.life -= dt;
            p.velocity.y -= 14.0 * dt;
            p.position = p.position.add(p.velocity.scale(dt));
        }
        self.particles.retain(|p| p.life > 0.0);

        self.invuln_timer = (self.invuln_timer - dt).max(0.0);
        if self.combo_timer > 0.0 {
            self.combo_timer = (self.combo_timer - dt).max(0.0);
            if self.combo_timer == 0.0 {
                self.combo = 1;
            }
        }

        // Advance moving platforms before collision resolution.
        for block in &mut self.blocks {
            if block.kind == BlockKind::Moving {
                let prev = block.center;
                let next = block.position_at(world_time);
                let delta = next.sub(prev);
                block.center = next;
                let feet_on = self.position.y - PLAYER_HALF.y >= prev.y + block.half.y - 0.16
                    && self.position.y - PLAYER_HALF.y <= prev.y + block.half.y + 0.18
                    && (self.position.x - prev.x).abs() < block.half.x + PLAYER_HALF.x
                    && (self.position.z - prev.z).abs() < block.half.z + PLAYER_HALF.z;
                if feet_on {
                    self.position = self.position.add(delta);
                }
            }
        }

        // Horizontal control: direct velocity (with sprint), damped by friction when idle.
        if input.is_idle() {
            let damping = (1.0 - self.config.friction * dt).clamp(0.0, 1.0);
            self.velocity.x *= damping;
            self.velocity.z *= damping;
        } else {
            let mult = if input.sprint { self.config.sprint_mult } else { 1.0 };
            let speed = (self.config.speed * mult) / input.strafe.hypot(input.forward).max(1.0);
            self.velocity.x = input.strafe * speed;
            self.velocity.z = -input.forward * speed;
        }

        if self.on_ground {
            self.grace = 0.09;
            self.jumps_left = self.config.max_jumps;
        }
        if self.jump_buffer > 0.0 && (self.grace > 0.0 || self.jumps_left > 0) {
            let boost = if self.grace > 0.0 { 1.0 } else { 0.94 };
            self.jump_buffer = 0.0;
            self.grace = 0.0;
            self.jumps_left = self.jumps_left.saturating_sub(1);
            self.velocity.y = self.config.jump * boost;
            self.on_ground = false;
        }
        self.grace = (self.grace - dt).max(0.0);
        self.jump_buffer = (self.jump_buffer - dt).max(0.0);
        self.velocity.y -= self.config.gravity * dt;

        // Move and resolve one axis at a time so sliding along a wall works.
        self.move_axis(0, self.velocity.x * dt);
        self.move_axis(2, self.velocity.z * dt);
        self.on_ground = false;
        self.move_axis(1, self.velocity.y * dt);

        // Ground plane.
        if self.position.y - PLAYER_HALF.y <= 0.0 {
            self.position.y = PLAYER_HALF.y;
            if self.velocity.y < 0.0 {
                self.velocity.y = 0.0;
            }
            self.on_ground = true;
            self.jumps_left = self.config.max_jumps;
        }

        self.check_special_blocks();
        self.collect();
        let r = self.config.goal_radius.max(0.5);
        if let Some(goal) = self.goal {
            let dx = goal.x - self.position.x;
            let dz = goal.z - self.position.z;
            let dy = goal.y - self.position.y;
            if dx * dx + dz * dz <= r * r && dy.abs() <= 2.4 {
                self.status = Status::Won;
            }
        }
    }

    fn check_special_blocks(&mut self) {
        let feet = Vec3::new(self.position.x, self.position.y - 0.08, self.position.z);
        for i in 0..self.blocks.len() {
            let block = self.blocks[i];
            if !block.overlaps(feet, Vec3::new(PLAYER_HALF.x * 1.05, PLAYER_HALF.y + 0.08, PLAYER_HALF.z * 1.05)) {
                continue;
            }
            match block.kind {
                BlockKind::Bounce => {
                    self.velocity.y = block.bounce_force;
                    self.on_ground = false;
                    self.jumps_left = self.config.max_jumps.saturating_sub(1);
                    self.emit_burst(self.position, [0.16, 0.98, 0.52], 12, 5.2);
                }
                BlockKind::Checkpoint => {
                    let next = Vec3::new(
                        block.center.x,
                        block.center.y + block.half.y + PLAYER_HALF.y + 0.05,
                        block.center.z,
                    );
                    if self.checkpoint.sub(next).length() > 0.2 {
                        self.checkpoint = next;
                        self.emit_burst(next, [1.0, 0.78, 0.20], 14, 4.4);
                    }
                }
                BlockKind::Hazard if self.invuln_timer <= 0.0 => {
                    self.emit_burst(self.position, [1.0, 0.18, 0.25], 16, 6.0);
                    self.lives_left = self.lives_left.saturating_sub(1);
                    self.combo = 1;
                    self.combo_timer = 0.0;
                    if self.lives_left == 0 {
                        self.status = Status::Lost;
                    } else {
                        self.position = self.checkpoint;
                        self.velocity = Vec3::default();
                        self.invuln_timer = 1.2;
                    }
                    return;
                }
                _ => {}
            }
        }
    }

    fn move_axis(&mut self, axis: usize, delta: f32) {
        if delta == 0.0 {
            return;
        }
        let mut next = self.position;
        match axis {
            0 => next.x += delta,
            1 => next.y += delta,
            _ => next.z += delta,
        }
        for block in &self.blocks {
            if block.overlaps(next, PLAYER_HALF) {
                // Step onto low blocks instead of bumping into them.
                let top = block.center.y + block.half.y;
                if axis == 1 && self.velocity.y <= 0.0 && self.position.y - PLAYER_HALF.y >= top - 0.15
                {
                    next.y = top + PLAYER_HALF.y;
                    self.velocity.y = 0.0;
                    self.on_ground = true;
                    continue;
                }
                // Otherwise stop against the face we came from.
                match axis {
                    0 => {
                        next.x = self.position.x;
                        self.velocity.x = 0.0;
                    }
                    1 => {
                        next.y = self.position.y;
                        self.velocity.y = 0.0;
                        if delta > 0.0 {
                            self.on_ground = false;
                        }
                    }
                    _ => {
                        next.z = self.position.z;
                        self.velocity.z = 0.0;
                    }
                }
            }
        }
        self.position = next;
    }

    fn collect(&mut self) {
        let mut collected = 0;
        let mut collected_positions = Vec::new();
        for pickup in &mut self.pickups {
            if pickup.taken {
                continue;
            }
            let dx = pickup.position.x - self.position.x;
            let dz = pickup.position.z - self.position.z;
            let dy = pickup.position.y - self.position.y;
            if dx * dx + dz * dz <= self.config.pickup_radius * self.config.pickup_radius
                && dy.abs() <= 1.6
            {
                pickup.taken = true;
                collected_positions.push(pickup.position);
                collected += 1;
            }
        }
        if collected > 0 {
            for pos in collected_positions {
                self.emit_burst(pos, [0.18, 0.96, 0.92], 12, 4.8);
            }
            for _ in 0..collected {
                self.score += self.config.pickup_value.max(1) as usize * self.combo as usize;
                self.combo = (self.combo + 1).min(4);
                self.combo_timer = 3.5;
            }
            if self.goal.is_none() && self.pickups.iter().all(|pickup| pickup.taken) {
                self.status = Status::Won;
            }
        }
    }

    /// Restarts the level.
    pub fn restart(&mut self) {
        self.position = self.spawn;
        self.checkpoint = self.spawn;
        self.velocity = Vec3::new(0.0, 0.0, 0.0);
        self.on_ground = self.position.y == PLAYER_HALF.y;
        for block in &mut self.blocks {
            block.center = block.base_center;
        }
        for pickup in &mut self.pickups {
            pickup.taken = false;
        }
        self.score = 0;
        self.particles.clear();
        self.lives_left = self.config.lives;
        self.combo = 1;
        self.jumps_left = self.config.max_jumps;
        self.elapsed = 0.0;
        self.status = Status::Running;
        self.input = Input::default();
        self.ticks = 0;
        self.jump_buffer = 0.0;
        self.grace = 0.0;
        self.combo_timer = 0.0;
        self.invuln_timer = 0.0;
    }

    /// One-line HUD text for the IDE status bar.
    pub fn hud(&self) -> String {
        format!(
            "{} · score {} (×{}) · lives {} · {}/{} pick-ups · {:.1}s / {:.0}s",
            self.status.as_str(),
            self.score,
            self.combo,
            self.lives_left,
            self.pickups.iter().filter(|pickup| pickup.taken).count(),
            self.pickup_total(),
            self.elapsed,
            self.config.time_limit
        )
    }

    /// Builds the renderer scene for the current state.
    pub fn scene(&self) -> render::Scene {
        let mut scene = self.level_scene(false);
        let cube = scene.add_mesh(mesh::box_mesh());
        scene.add_instance(
            Instance::new(cube, self.position)
                .with_scale(PLAYER_HALF.scale(2.0))
                .with_material(
                    Material::new([0.95, 0.55, 0.18])
                        .with_roughness(0.3)
                        .with_emissive(0.25),
                ),
        );
        scene
    }

    fn level_scene(&self, include_collected: bool) -> render::Scene {
        let mut scene = render::Scene::new();
        let ground = scene.add_mesh(mesh::plane(120.0));
        let cube = scene.add_mesh(mesh::box_mesh());
        let ball = scene.add_mesh(mesh::sphere(0.28, 16, 10));

        scene.add_instance(
            Instance::new(ground, Vec3::new(0.0, 0.0, 0.0)).with_material(
                Material::new([0.085, 0.10, 0.14])
                    .with_roughness(0.32)
                    .with_metallic(0.28)
                    .with_clearcoat(0.35)
                    .with_pattern(SurfacePattern::GridTile),
            ),
        );
        for block in &self.blocks {
            let mut material = match block.kind {
                BlockKind::Solid => Material::new([0.16, 0.19, 0.27])
                    .with_roughness(0.36)
                    .with_metallic(0.55)
                    .with_pattern(SurfacePattern::BrushedMetal),
                BlockKind::Moving => Material::new([0.16, 0.44, 0.78])
                    .with_roughness(0.24)
                    .with_metallic(0.68)
                    .with_clearcoat(0.65)
                    .with_pattern(SurfacePattern::CarbonWeave),
                BlockKind::Bounce => Material::new([0.12, 0.94, 0.50])
                    .with_roughness(0.18)
                    .with_metallic(0.35)
                    .with_clearcoat(0.75)
                    .with_emissive(0.85),
                BlockKind::Hazard => Material::new([0.98, 0.16, 0.24])
                    .with_roughness(0.22)
                    .with_metallic(0.20)
                    .with_clearcoat(0.55)
                    .with_emissive(1.05),
                BlockKind::Checkpoint => Material::new([0.98, 0.74, 0.16])
                    .with_roughness(0.16)
                    .with_metallic(0.75)
                    .with_clearcoat(0.65)
                    .with_emissive(0.65),
            };
            if let Some(gid) = block.shader_graph {
                if let Some(graph) = self.shader_graphs.get(gid as usize) {
                    let compiled = graph.compile(&crate::shadergraph::EvalContext {
                        position: [block.center.x, block.center.y, block.center.z],
                        normal: [0.0, 1.0, 0.0],
                        uv: [0.0, 0.0],
                        time: self.elapsed,
                        view_dir: None,
                    });
                    material = compiled;
                    material.shader_graph = Some(scene.add_shader_graph(graph.clone()));
                }
            }
            if let Some(c) = block.color { material.color = c; }
            if let Some(r) = block.roughness { material.roughness = r; }
            if let Some(m) = block.metallic { material.metallic = m; }
            if let Some(cc) = block.clearcoat { material.clearcoat = cc; }
            if let Some(e) = block.emissive { material.emissive = e; }
            if let Some(p) = block.pattern { material.pattern = p; }
            scene.add_instance(
                Instance::new(cube, block.center)
                    .with_scale(Vec3::new(
                        block.half.x * 2.0,
                        block.half.y * 2.0,
                        block.half.z * 2.0,
                    ))
                    .with_material(material),
            );
            match block.kind {
                BlockKind::Bounce => scene.add_point_light(PointLight::new(
                    block.center.add(Vec3::new(0.0, block.half.y + 0.5, 0.0)),
                    [0.14, 0.98, 0.56],
                    5.5,
                    9.0,
                )),
                BlockKind::Hazard => scene.add_point_light(PointLight::new(
                    block.center.add(Vec3::new(0.0, block.half.y + 0.6, 0.0)),
                    [1.0, 0.16, 0.24],
                    6.0,
                    9.5,
                )),
                BlockKind::Checkpoint => scene.add_point_light(PointLight::new(
                    block.center.add(Vec3::new(0.0, block.half.y + 0.9, 0.0)),
                    [1.0, 0.76, 0.20],
                    5.5,
                    10.0,
                )),
                _ => {}
            }
        }
        for &pl in &self.custom_lights {
            scene.add_point_light(pl);
        }
        for (pos, size, beacon) in seed_props(self.world_seed, self.config.prop_count as usize) {
            scene.add_instance(
                Instance::new(cube, pos).with_scale(size).with_material(
                    Material::new(if beacon { [0.16, 0.24, 0.34] } else { [0.10, 0.12, 0.16] })
                        .with_roughness(if beacon { 0.28 } else { 0.66 })
                        .with_metallic(if beacon { 0.65 } else { 0.18 })
                        .with_pattern(if beacon { SurfacePattern::BrushedMetal } else { SurfacePattern::Asphalt }),
                ),
            );
            if beacon {
                scene.add_instance(
                    Instance::new(ball, Vec3::new(pos.x, pos.y * 2.0 + 0.35, pos.z)).with_material(
                        Material::new([0.22, 0.86, 1.0])
                            .with_roughness(0.12)
                            .with_emissive(1.25),
                    ),
                );
            }
        }
        if let Some(goal) = self.goal {
            scene.add_instance(
                Instance::new(cube, Vec3::new(goal.x, goal.y + 0.5, goal.z))
                    .with_scale(Vec3::new(2.2, 3.0, 0.35))
                    .with_material(
                        Material::new([0.14, 0.96, 0.78])
                            .with_roughness(0.10)
                            .with_metallic(0.8)
                            .with_clearcoat(0.9)
                            .with_emissive(1.25),
                    ),
            );
            scene.add_point_light(PointLight::new(
                Vec3::new(goal.x, goal.y + 1.2, goal.z + 0.6),
                [0.14, 0.96, 0.82],
                12.0,
                16.0,
            ));
        }
        for pickup in &self.pickups {
            if pickup.taken && !include_collected {
                continue;
            }
            scene.add_instance(
                Instance::new(ball, pickup.position)
                    .with_material(
                        Material::new([0.15, 0.95, 0.85])
                            .with_roughness(0.15)
                            .with_metallic(0.6)
                            .with_emissive(0.85),
                    ),
            );
        }
        scene
    }

    /// Renders the current state.
    pub fn render(&self, camera: &Camera, settings: Settings) -> Frame {
        let mut settings = settings;
        if settings.time == 0.0 {
            settings.time = self.elapsed;
        }
        render::render(&self.scene(), camera, settings)
    }

    /// A camera that follows the player from behind.
    pub fn chase_camera(&self) -> Camera {
        let mut camera = Camera::default();
        camera.target = Vec3::new(self.position.x, self.position.y + 0.6, self.position.z);
        camera.yaw = 0.0;
        camera.pitch = self.config.cam_pitch.clamp(0.08, 1.25);
        camera.distance = self.config.cam_distance.clamp(3.0, 22.0);
        camera.fov_y = self.config.cam_fov_deg.clamp(35.0, 105.0).to_radians();
        camera
    }

    /// State summary for tooling and the MCP surface.
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("status", Json::from(self.status.as_str())),
            ("score", Json::number(self.score as f64)),
            ("ticks", Json::number(self.ticks as f64)),
            ("elapsed", Json::number(self.elapsed as f64)),
            (
                "position",
                Json::Array(
                    [self.position.x, self.position.y, self.position.z]
                        .iter()
                        .map(|value| Json::number(*value as f64))
                        .collect(),
                ),
            ),
            ("on_ground", Json::Bool(self.on_ground)),
            (
                "pickups",
                Json::obj([
                    (
                        "total",
                        Json::number(self.pickup_total() as f64),
                    ),
                    (
                        "taken",
                        Json::number(
                            self.pickups.iter().filter(|pickup| pickup.taken).count() as f64,
                        ),
                    ),
                ]),
            ),
            ("hud", Json::from(self.hud().as_str())),
        ])
    }
}

/// A play session keeps its model geometry separate from the editable document.
/// Only instance positions and collected items change during a frame.
pub struct ModelViewport {
    scene: render::Scene,
    player_start: usize,
    player_count: usize,
    spark_mesh: usize,
    pickups: Vec<Instance>,
    cache: render::RenderCache,
}

impl ModelViewport {
    pub fn new(game: &Runtime, model: &ModelDocument) -> Self {
        let mut scene = game.level_scene(true);
        let pickup_start = scene.instances.len().saturating_sub(game.pickups.len());
        let pickups = scene.instances.split_off(pickup_start);
        let spark_mesh = scene.add_mesh(mesh::sphere(1.0, 8, 6));
        let player_start = scene.instances.len();
        if let Some((lo, hi)) = model.bounds() {
            let size = hi.sub(lo);
            let center = lo.add(hi).scale(0.5);
            let scale = (PLAYER_HALF.y * 2.0 / size.y.max(0.001))
                .min(PLAYER_HALF.x * 2.0 / size.x.max(size.z).max(0.001));
            for node in model.nodes.iter().filter(|n| n.visible) {
                for (local, mut material, texture) in node.parts() {
                    material.texture = texture.map(|t| scene.add_texture(t));
                    let mut mesh = node.place(&local);
                    for vertex in &mut mesh.vertices {
                        vertex.position = vertex.position.sub(center).scale(scale);
                    }
                    let id = scene.add_mesh(mesh);
                    scene.add_instance(Instance::new(id, game.position).with_material(material));
                }
            }
        }
        if scene.instances.len() == player_start {
            let id = scene.add_mesh(mesh::box_mesh());
            scene.add_instance(Instance::new(id, game.position).with_scale(PLAYER_HALF.scale(2.0)));
        }
        let player_count = scene.instances.len() - player_start;
        Self {
            scene,
            player_start,
            player_count,
            spark_mesh,
            pickups,
            cache: render::RenderCache::new(),
        }
    }

    pub fn render(&mut self, game: &Runtime, settings: Settings) -> Frame {
        let light = self.scene.light;
        self.render_lit(game, light, settings)
    }

    /// Renders the live game session with an arbitrary atmospheric light rig.
    pub fn render_lit(
        &mut self,
        game: &Runtime,
        light: render::Light,
        settings: Settings,
    ) -> Frame {
        let mut camera = game.chase_camera();
        camera.distance = 6.5;
        camera.pitch = 0.38;
        self.render_lit_with_camera(game, &camera, light, settings)
    }

    /// Renders the live game session through a caller-controlled camera (used
    /// by both Studio Play and the exported standalone game via `neon_render.dll`).
    pub fn render_lit_with_camera(
        &mut self,
        game: &Runtime,
        camera: &Camera,
        light: render::Light,
        settings: Settings,
    ) -> Frame {
        self.scene.light = light;
        for (i, block) in game.blocks.iter().enumerate() {
            if let Some(inst) = self.scene.instances.get_mut(1 + i) {
                inst.position = block.center;
            }
        }
        self.scene.instances.truncate(self.player_start + self.player_count);
        for instance in &mut self.scene.instances[self.player_start..] {
            instance.position = game.position;
        }
        self.scene.point_lights.clear();
        let pulse = 0.88 + 0.14 * (game.elapsed * 3.8).sin();
        for &pl in &game.custom_lights {
            self.scene.add_point_light(pl);
        }
        if let Some(goal) = game.goal {
            self.scene.add_point_light(PointLight::new(
                Vec3::new(goal.x, goal.y + 1.2, goal.z + 0.6),
                [0.14, 0.96, 0.82],
                12.0 * pulse,
                16.0,
            ));
        }
        for block in &game.blocks {
            match block.kind {
                BlockKind::Bounce => self.scene.add_point_light(PointLight::new(
                    block.center.add(Vec3::new(0.0, block.half.y + 0.5, 0.0)),
                    [0.14, 0.98, 0.56],
                    5.2,
                    8.5,
                )),
                BlockKind::Hazard => self.scene.add_point_light(PointLight::new(
                    block.center.add(Vec3::new(0.0, block.half.y + 0.6, 0.0)),
                    [1.0, 0.16, 0.24],
                    6.0 * pulse,
                    9.5,
                )),
                BlockKind::Checkpoint => self.scene.add_point_light(PointLight::new(
                    block.center.add(Vec3::new(0.0, block.half.y + 0.9, 0.0)),
                    [1.0, 0.76, 0.20],
                    5.2,
                    9.5,
                )),
                _ => {}
            }
        }
        for (i, (pickup, instance)) in game.pickups.iter().zip(&self.pickups).enumerate() {
            if !pickup.taken {
                let mut animated = *instance;
                animated.position.y += (game.elapsed * 3.0 + i as f32 * 0.9).sin() * 0.14;
                self.scene.instances.push(animated);
                if self.scene.point_lights.len() < 11 {
                    self.scene.add_point_light(PointLight::new(
                        animated.position,
                        [0.18, 0.95, 0.92],
                        3.6,
                        6.8,
                    ));
                }
            }
        }
        if let Some(spark) = game.particles.last() {
            let fade = (spark.life / spark.max_life.max(0.01)).clamp(0.0, 1.0);
            self.scene.add_point_light(PointLight::new(spark.position, spark.color, 9.0 * fade, 9.0));
        }
        for spark in &game.particles {
            let fade = (spark.life / spark.max_life.max(0.01)).clamp(0.0, 1.0);
            self.scene.instances.push(
                Instance::new(self.spark_mesh, spark.position)
                    .with_scale(Vec3::new(spark.size * fade, spark.size * fade, spark.size * fade))
                    .with_material(Material::new(spark.color).with_emissive(1.95 * fade)),
            );
        }
        // Subtle dynamic sprint FOV punch for AAA game feel.
        let mut dyn_cam = *camera;
        let horiz_speed = (game.velocity.x * game.velocity.x + game.velocity.z * game.velocity.z).sqrt();
        if horiz_speed > 7.5 {
            dyn_cam.fov_y = (dyn_cam.fov_y + ((horiz_speed - 7.5) * 0.012).min(0.14)).min(1.22);
        }
        let mut settings = settings;
        if settings.time == 0.0 {
            settings.time = game.elapsed;
        }
        render::render_cached(&self.scene, &dyn_cam, settings, &mut self.cache)
    }
}

#[cfg(test)]
mod model_viewport_tests {
    use super::*;

    #[test]
    fn play_uses_model_parts_and_restores_pickups_after_restart() {
        let mut game = Runtime::starter(GameConfig::default());
        let model = ModelDocument::starter("Scout");
        let mut viewport = ModelViewport::new(&game, &model);
        assert_eq!(viewport.player_count, model.nodes.len());
        let settings = Settings::realtime(80, 45);
        let initial = viewport.render(&game, settings);
        game.pickups[0].taken = true;
        game.position.x += 1.0;
        let moved = viewport.render(&game, settings);
        assert_ne!(initial.pixels, moved.pixels);
        assert_eq!(viewport.scene.instances[viewport.player_start].position, game.position);
        game.restart();
        assert_eq!(viewport.render(&game, settings).pixels, initial.pixels);
    }

    #[test]
    fn landing_on_a_platform_allows_another_jump() {
        let mut game = Runtime::starter(GameConfig::default());
        let block = game.blocks[0];
        game.position = block.center;
        game.position.y += block.half.y + PLAYER_HALF.y + 0.02;
        game.update(0.1);
        assert!(game.on_ground);
        game.input.jump = true;
        game.update(0.02);
        assert!(game.velocity.y > 0.0);
    }
}

/// Files created by [`scaffold`].
pub struct Scaffold {
    /// Absolute paths of every file written.
    pub files: Vec<PathBuf>,
    /// The player mesh, ready to be referenced by other tools.
    pub config: GameConfig,
}

/// Writes a complete, openable game project into `directory`.
pub fn scaffold(directory: impl AsRef<Path>, name: &str) -> Result<Scaffold, String> {
    let directory = directory.as_ref();
    let name = name.trim();
    if name.is_empty() {
        return Err("the game needs a name".to_string());
    }
    std::fs::create_dir_all(directory.join("assets")).map_err(|error| {
        format!("cannot create {}: {error}", directory.display())
    })?;
    let mut files = Vec::new();

    // 1. game.neon.json — tuning plus a pointer to the level.
    let config = GameConfig::named(name);
    let config_path = directory.join("game.neon.json");
    let mut document = config.to_json();
    document.set("format", Json::from("neon.game"));
    document.set("version", Json::number(1.0));
    document.set("level", Json::from("assets/level.model.json"));
    std::fs::write(&config_path, document.to_pretty_string())
        .map_err(|error| format!("cannot write {}: {error}", config_path.display()))?;
    files.push(config_path);

    // 2. assets/level.model.json — the level the modeler edits.
    let model = crate::model::ModelDocument::starter(format!("{name} level"));
    let model_path = directory.join("assets").join("level.model.json");
    model
        .save(&model_path)
        .map_err(|error| format!("cannot write {}: {error}", model_path.display()))?;
    files.push(model_path);

    // 3. assets/level.scene.json — the same level as an engine scene.
    let mut scene = Scene::new(name);
    for node in &model.nodes {
        scene.add_entity(
            node.name.clone(),
            Transform::from_position(node.position),
        );
    }
    let scene_path = directory.join("assets").join("level.scene.json");
    scene
        .save_atomic(&scene_path)
        .map_err(|error| format!("cannot write {}: {error}", scene_path.display()))?;
    files.push(scene_path);

    // 4. README.md — how to play it.
    let readme = directory.join("README.md");
    let text = format!(
        "# {name}\n\nCreated by the NEON IDE.\n\n\
         * `game.neon.json` — gameplay tuning (gravity, speed, jump, timer).\n\
         * `assets/level.model.json` — the level, editable in the IDE modeler.\n\
         * `assets/level.scene.json` — the same layout as an engine scene.\n\n\
         Press **Play** in the IDE to run the level: `WASD` moves, `Space` jumps,\n\
         collect every pick-up before the timer runs out.\n\n\
         Build the engine with `cmake --preset release` to run the C++ side of the\n\
         project; the IDE and the MCP server do not need it.\n"
    );
    std::fs::write(&readme, text)
        .map_err(|error| format!("cannot write {}: {error}", readme.display()))?;
    files.push(readme);

    Ok(Scaffold { files, config })
}

/// Loads a game project's configuration from `directory`.
pub fn load_config(directory: impl AsRef<Path>) -> Result<GameConfig, String> {
    let path = directory.as_ref().join("game.neon.json");
    GameConfig::load(path)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sky_steps_can_be_completed_with_the_default_controller() {
        let mut game = Runtime::starter(GameConfig::default());
        let level = Json::parse(include_str!("../../../samples/SkySteps/level.neon.json")).unwrap();
        game.load_course(&level).unwrap();
        game.input.forward = 1.0;
        for frame in 0..130 {
            game.input.jump = matches!(frame, 8 | 48 | 88);
            game.update(1.0 / 60.0);
        }
        assert_eq!(game.status, Status::Won);
        game.restart();
        assert_eq!(game.position.z, 6.0);
        assert!(game.pickups.iter().all(|p| !p.taken));
    }

    #[test]
    fn course_checks_dimensions_and_spawn() {
        let mut game = Runtime::starter(GameConfig::default());
        let course = r#"{"spawn":[0,0.9,0],"blocks":[{"center":[0,1,0],"size":[2,2,2]}],"pickups":[]}"#;
        assert!(game.load_course(&Json::parse(course).unwrap()).unwrap_err().contains("intersects"));
        let invalid = course.replace("[2,2,2]", "[2,0,2]");
        assert!(game.load_course(&Json::parse(&invalid).unwrap()).unwrap_err().contains("size"));
    }

    #[test]
    fn diagonal_movement_and_jump_buffer() {
        let mut game = Runtime::starter(GameConfig::default());
        game.input.forward = 1.0;
        game.input.strafe = 1.0;
        game.update(0.02);
        assert!((game.velocity.x.hypot(game.velocity.z) - game.config.speed).abs() < 0.001);
        game.position.y = 1.0;
        game.on_ground = false;
        game.grace = 0.0;
        game.velocity.y = -4.0;
        game.input.jump = true;
        game.update(0.06);
        assert!(game.velocity.y > 0.0);
        game.input.jump = true;
        let before = game.velocity.y;
        game.update(0.02);
        assert!(game.velocity.y < before);
    }

    #[test]
    fn jump_just_after_walking_off_a_platform() {
        let mut game = Runtime::starter(GameConfig::default());
        game.position = Vec3::new(0.0, 3.9, -6.0);
        game.update(0.02);
        game.position.x = 2.0;
        game.update(0.04);
        assert!(!game.on_ground);
        game.input.jump = true;
        game.update(0.02);
        assert!(game.velocity.y > 0.0);
    }

    #[test]
    fn gravity_pulls_the_player_to_the_ground() {
        let mut runtime = Runtime::starter(GameConfig::default());
        runtime.position = Vec3::new(0.0, 6.0, 0.0);
        for _ in 0..240 {
            runtime.update(1.0 / 60.0);
        }
        assert!((runtime.position.y - PLAYER_HALF.y).abs() < 1e-3);
        assert!(runtime.on_ground);
    }

    #[test]
    fn jumping_leaves_the_ground_and_comes_back() {
        let mut runtime = Runtime::starter(GameConfig::default());
        runtime.update(1.0 / 60.0);
        runtime.input.jump = true;
        runtime.update(1.0 / 60.0);
        assert!(!runtime.on_ground, "jump must lift the player");
        let mut peak = runtime.position.y;
        for _ in 0..30 {
            runtime.update(1.0 / 60.0);
            peak = peak.max(runtime.position.y);
        }
        assert!(peak > PLAYER_HALF.y + 0.5, "jump height {peak}");
        for _ in 0..300 {
            runtime.update(1.0 / 60.0);
        }
        assert!(runtime.on_ground);
    }

    #[test]
    fn walls_stop_horizontal_movement() {
        let mut config = GameConfig::default();
        config.speed = 8.0;
        let mut runtime = Runtime::starter(config);
        // A pillar right in front of the player.
        runtime.blocks = vec![Block::new(Vec3::new(0.0, 1.0, 3.0), Vec3::new(1.5, 1.0, 1.5))];
        runtime.position = Vec3::new(0.0, PLAYER_HALF.y, 5.0);
        runtime.input.forward = 1.0;
        for _ in 0..180 {
            runtime.update(1.0 / 60.0);
            runtime.input.forward = 1.0;
        }
        assert!(
            runtime.position.z > 3.0,
            "player pushed through the pillar: z = {}",
            runtime.position.z
        );
    }

    #[test]
    fn collecting_every_pickup_wins_the_level() {
        let mut runtime = Runtime::starter(GameConfig::default());
        for index in 0..runtime.pickups.len() {
            let position = runtime.pickups[index].position;
            runtime.position = Vec3::new(position.x, position.y, position.z);
            runtime.update(1.0 / 60.0);
        }
        assert!(runtime.pickups.iter().all(|pickup| pickup.taken));
        assert_eq!(runtime.status, Status::Won);
        assert!(runtime.score >= runtime.pickup_total() * 10);
        assert!(runtime.hud().contains("won"));
    }

    #[test]
    fn moving_bounce_hazard_checkpoint_and_seed_props_work() {
        assert_eq!(seed_props(12345, 8), seed_props(12345, 8));
        assert_ne!(seed_props(12345, 8), seed_props(67890, 8));

        let mut cfg = GameConfig::default();
        cfg.lives = 2;
        let mut rt = Runtime::starter(cfg);
        rt.goal = Some(Vec3::new(0.0, 1.0, -12.0));
        let mut mover = Block::new(Vec3::new(0.0, 0.5, 0.0), Vec3::new(1.5, 0.5, 1.5))
            .with_kind(BlockKind::Moving);
        mover.move_axis = 0;
        mover.move_amp = 3.0;
        mover.move_speed = 2.0;
        let bounce = Block::new(Vec3::new(0.0, 0.25, 3.0), Vec3::new(1.0, 0.25, 1.0))
            .with_kind(BlockKind::Bounce);
        let cp = Block::new(Vec3::new(5.0, 0.25, 5.0), Vec3::new(1.0, 0.25, 1.0))
            .with_kind(BlockKind::Checkpoint);
        let hazard = Block::new(Vec3::new(-5.0, 0.25, 5.0), Vec3::new(1.0, 0.25, 1.0))
            .with_kind(BlockKind::Hazard);
        rt.blocks = vec![mover, bounce, cp, hazard];

        rt.update(0.1);
        assert!(rt.blocks[0].center.x.abs() > 0.1, "moving platform must shift");

        rt.position = Vec3::new(5.0, 1.2, 5.0);
        rt.update(0.02);
        assert_eq!(rt.checkpoint.x, 5.0);

        rt.position = Vec3::new(0.0, 1.2, 3.0);
        rt.update(0.02);
        assert!(rt.velocity.y > 10.0, "bounce pad must launch upward");

        rt.position = Vec3::new(-5.0, 1.2, 5.0);
        rt.update(0.02);
        assert_eq!(rt.lives_left, 1);
        assert_eq!(rt.position.x, 5.0, "hazard respawns at active checkpoint");

        rt.position = Vec3::new(0.0, 1.0, -12.0);
        rt.update(0.02);
        assert_eq!(rt.status, Status::Won);
    }

    #[test]
    fn the_timer_ends_the_session() {
        let mut config = GameConfig::default();
        config.time_limit = 5.0;
        let mut runtime = Runtime::starter(config);
        for _ in 0..400 {
            runtime.update(1.0 / 60.0);
        }
        assert_eq!(runtime.status, Status::TimedOut);
        let ticks = runtime.ticks;
        runtime.update(1.0 / 60.0);
        assert_eq!(runtime.ticks, ticks, "a finished session must not tick");
    }

    #[test]
    fn absurd_delta_times_are_clamped() {
        let mut runtime = Runtime::starter(GameConfig::default());
        runtime.update(f32::NAN);
        assert_eq!(runtime.elapsed, 0.0);
        runtime.update(10.0);
        assert!(runtime.elapsed <= 0.100_001);
        assert!(runtime.position.y.is_finite());
    }

    #[test]
    fn rendering_the_game_produces_a_frame() {
        let runtime = Runtime::starter(GameConfig::default());
        let frame = runtime.render(
            &runtime.chase_camera(),
            Settings {
                width: 64,
                height: 40,
                sampling: 1,
                threads: 2,
                shadows: true,
                exposure: 1.1,
                ambient_occlusion: 0,
                bloom: 0.0,
                ..Settings::default()
            },
        );
        assert_eq!(frame.pixels.len(), 64 * 40 * 4);
        assert!(frame.triangles > 0);
        let coverage = frame.coverage(&runtime.scene().light, 1.1);
        assert!(coverage > 0.2, "coverage {coverage} too low");
    }

    #[test]
    fn state_summary_is_json() {
        let runtime = Runtime::starter(GameConfig::named("demo"));
        let json = runtime.to_json();
        assert_eq!(json.get("status").and_then(Json::as_str), Some("running"));
        assert_eq!(
            json.get("pickups")
                .and_then(|value| value.get("total"))
                .and_then(Json::as_usize),
            Some(7)
        );
    }

    #[test]
    fn scaffolding_writes_an_openable_project() {
        let directory = std::env::temp_dir().join(format!("neon-game-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&directory);
        let written = scaffold(&directory, "Rooftop Run").unwrap();
        assert_eq!(written.files.len(), 4);
        for file in &written.files {
            assert!(file.exists(), "{} was not written", file.display());
        }
        let config = load_config(&directory).unwrap();
        assert_eq!(config.name, "Rooftop Run");
        let model = crate::model::ModelDocument::load(directory.join("assets/level.model.json")).unwrap();
        assert_eq!(model.nodes.len(), 3);
        let scene = Scene::load(directory.join("assets/level.scene.json")).unwrap();
        assert_eq!(scene.entities.len(), 3);
        assert!(scaffold(directory.clone(), "  ").is_err());
        let _ = std::fs::remove_dir_all(&directory);
    }

    #[test]
    fn config_round_trips() {
        let mut config = GameConfig::named("tuned");
        config.atmosphere = "midnight".to_string();
        config.cam_fov_deg = 68.0;
        config.anamorphic = false;
        config.prop_count = 20;
        config.pickup_value = 25;
        config.goal_radius = 2.5;
        let json = Json::parse(&config.to_json().to_pretty_string()).unwrap();
        let restored = GameConfig::from_json(&json);
        assert_eq!(restored, config);
    }

    #[test]
    fn world_lights_and_block_pbr_overrides_load() {
        let doc = Json::parse(r#"{
            "seed": 9001,
            "spawn": [0, 0.9, 6],
            "lights": [{"position":[2,3,1],"color":[1,0.2,0.5],"intensity":14,"radius":15}],
            "blocks": [{"center":[0,0.5,0],"size":[3,1,3],"kind":"solid","pattern":"marble","clearcoat":0.9,"color":[0.9,0.85,0.8],"emissive":0.2}],
            "pickups": [[0,1.8,0]]
        }"#).unwrap();
        let mut rt = Runtime::starter(GameConfig::default());
        rt.load_course(&doc).unwrap();
        assert_eq!(rt.custom_lights.len(), 1);
        assert_eq!(rt.blocks[0].pattern, Some(SurfacePattern::Marble));
        assert_eq!(rt.blocks[0].clearcoat, Some(0.9));
        let scene = rt.level_scene(false);
        assert!(!scene.point_lights.is_empty());
        assert_eq!(scene.instances[1].material.pattern, SurfacePattern::Marble);
    }

    #[test]
    fn block_shader_graph_compiles_into_scene_material() {
        let mut rt = Runtime::starter(GameConfig::default());
        rt.shader_graphs.push(crate::shadergraph::ShaderGraph::preset("water"));
        let doc = Json::parse(r#"{
            "spawn": [0, 0.9, 6],
            "blocks": [{"center":[0,0.5,0],"size":[3,1,3],"kind":"solid","shader_graph":"water"}],
            "pickups": []
        }"#).unwrap();
        rt.load_course(&doc).unwrap();
        assert_eq!(rt.blocks[0].shader_graph, Some(0));
        let scene = rt.level_scene(false);
        let material = scene.instances[1].material;
        assert_eq!(material.pattern, SurfacePattern::Asphalt);
        assert!(material.shader_graph.is_some());
        assert!(!scene.shader_graphs.is_empty());
        // Explicit block overrides still win over the compiled graph.
        let mut rt2 = Runtime::starter(GameConfig::default());
        rt2.shader_graphs.push(crate::shadergraph::ShaderGraph::preset("water"));
        let doc2 = Json::parse(r#"{
            "spawn": [0, 0.9, 6],
            "blocks": [{"center":[0,0.5,0],"size":[3,1,3],"kind":"solid","shader_graph":"water","roughness":0.99}],
            "pickups": []
        }"#).unwrap();
        rt2.load_course(&doc2).unwrap();
        let scene2 = rt2.level_scene(false);
        assert_eq!(scene2.instances[1].material.roughness, 0.99);
    }
}
