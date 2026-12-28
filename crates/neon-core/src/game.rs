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

use crate::ai::AiAgent;
use crate::character::{self, CharacterKind, CharacterMeshes, Pose};
use crate::json::Json;
use crate::mesh;
use crate::model::ModelDocument;
use crate::render::{self, Frame, Instance, Material, Settings};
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
        ])
    }

    /// Parses a configuration, falling back to defaults per field.
    pub fn from_json(value: &Json) -> Self {
        let mut config = Self::default();
        if let Some(name) = value.get("name").and_then(Json::as_str) {
            config.name = name.to_string();
        }
        if let Some(gravity) = value.get("gravity").and_then(Json::as_f32) {
            config.gravity = gravity.max(0.0);
        }
        if let Some(speed) = value.get("speed").and_then(Json::as_f32) {
            config.speed = speed.max(0.5);
        }
        if let Some(jump) = value.get("jump").and_then(Json::as_f32) {
            config.jump = jump.max(1.0);
        }
        if let Some(friction) = value.get("friction").and_then(Json::as_f32) {
            config.friction = friction.max(0.0);
        }
        if let Some(radius) = value.get("pickup_radius").and_then(Json::as_f32) {
            config.pickup_radius = radius.clamp(0.1, 5.0);
        }
        if let Some(limit) = value.get("time_limit").and_then(Json::as_f32) {
            config.time_limit = limit.clamp(5.0, 3600.0);
        }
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
}

impl Input {
    /// Clamps the axes into `-1..=1`.
    pub fn clamped(self) -> Self {
        Self {
            forward: self.forward.clamp(-1.0, 1.0),
            strafe: self.strafe.clamp(-1.0, 1.0),
            jump: self.jump,
        }
    }

    /// `true` when no axis is pressed.
    pub fn is_idle(self) -> bool {
        self.forward.abs() < 1e-3 && self.strafe.abs() < 1e-3
    }
}

/// An axis-aligned box obstacle.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Block {
    /// Centre.
    pub center: Vec3,
    /// Half extents.
    pub half: Vec3,
}

impl Block {
    /// A block from a centre and half extents.
    pub fn new(center: Vec3, half: Vec3) -> Self {
        Self { center, half }
    }

    /// Overlap test against another box.
    pub fn overlaps(&self, center: Vec3, half: Vec3) -> bool {
        (self.center.x - center.x).abs() < self.half.x + half.x
            && (self.center.y - center.y).abs() < self.half.y + half.y
            && (self.center.z - center.z).abs() < self.half.z + half.z
    }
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
    /// Every pick-up collected.
    Won,
    /// The time limit expired.
    TimedOut,
}

impl Status {
    /// Lower-case label for the HUD.
    pub fn as_str(self) -> &'static str {
        match self {
            Status::Running => "running",
            Status::Won => "won",
            Status::TimedOut => "timed out",
        }
    }

    /// `true` when the session is over.
    pub fn is_over(self) -> bool {
        !matches!(self, Status::Running)
    }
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
    /// Static obstacles.
    pub blocks: Vec<Block>,
    /// Collectibles.
    pub pickups: Vec<Pickup>,
    /// Collected count.
    pub score: usize,
    /// Simulated seconds.
    pub elapsed: f32,
    /// Session state.
    pub status: Status,
    /// Input applied by the IDE for the next tick.
    pub input: Input,
    /// Ticks simulated so far.
    pub ticks: u32,
    spawn: Vec3,
    jump_buffer: f32,
    grace: f32,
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
        Self {
            config,
            position: Vec3::new(0.0, PLAYER_HALF.y, 5.0),
            velocity: Vec3::new(0.0, 0.0, 0.0),
            on_ground: true,
            blocks,
            pickups,
            score: 0,
            elapsed: 0.0,
            status: Status::Running,
            input: Input::default(),
            ticks: 0,
            spawn: Vec3::new(0.0, PLAYER_HALF.y, 5.0),
            jump_buffer: 0.0,
            grace: 0.0,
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
        let path = root.join("level.neon.json");
        if path.try_exists().map_err(|e| e.to_string())? {
            let text = std::fs::read_to_string(&path).map_err(|e| e.to_string())?;
            Json::parse(&text).map_err(|e| e.to_string())
                .and_then(|level| game.load_course(&level))
                .map_err(|e| format!("level.neon.json: {e}"))?;
        }
        Ok(game)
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
            let block = Block::new(center, Vec3::new(size.x * 0.5, size.y * 0.5, size.z * 0.5));
            if block.overlaps(spawn, PLAYER_HALF) {
                return Err(format!("spawn intersects blocks[{i}]"));
            }
            blocks.push(block);
        }
        let mut pickups = Vec::new();
        for (i, item) in list("pickups")?.iter().enumerate() {
            let position = point(Some(item), &format!("pickups[{i}]"))?;
            pickups.push(Pickup { position, taken: false });
        }
        self.blocks = blocks;
        self.pickups = pickups;
        self.spawn = spawn;
        self.restart();
        Ok(())
    }

    /// Loads a `neon.render` scene (such as `assets/Solstice.scene.json`) as a
    /// playable course using [`RenderWorld`].
    pub fn from_render_world(world: &RenderWorld, config: GameConfig) -> Self {
        let mut runtime = Self::starter(config);
        runtime.blocks = world.blocks.clone();
        runtime.pickups = world.pickups.clone();
        runtime.spawn = world.spawn;
        runtime.restart();
        runtime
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
        for _ in 0..steps {
            self.step(input, step);
            if self.status.is_over() { break; }
        }
        self.elapsed += dt;
        self.ticks += 1;
        if self.status == Status::Running && self.elapsed >= self.config.time_limit {
            self.status = Status::TimedOut;
        }
    }

    fn step(&mut self, input: Input, dt: f32) {
        // Horizontal control: direct velocity, damped by friction when idle.
        if input.is_idle() {
            let damping = (1.0 - self.config.friction * dt).clamp(0.0, 1.0);
            self.velocity.x *= damping;
            self.velocity.z *= damping;
        } else {
            let speed = self.config.speed / input.strafe.hypot(input.forward).max(1.0);
            self.velocity.x = input.strafe * speed;
            self.velocity.z = -input.forward * speed;
        }

        if self.on_ground {
            self.grace = 0.09;
        }
        if self.jump_buffer > 0.0 && self.grace > 0.0 {
            self.jump_buffer = 0.0;
            self.grace = 0.0;
            self.velocity.y = self.config.jump;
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
        }

        self.collect();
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
                collected += 1;
            }
        }
        if collected > 0 {
            for _ in 0..collected {
                self.score += 10;
            }
            if self.pickups.iter().all(|pickup| pickup.taken) {
                self.status = Status::Won;
            }
        }
    }

    /// Restarts the level.
    pub fn restart(&mut self) {
        self.position = self.spawn;
        self.velocity = Vec3::new(0.0, 0.0, 0.0);
        self.on_ground = self.position.y == PLAYER_HALF.y;
        for pickup in &mut self.pickups {
            pickup.taken = false;
        }
        self.score = 0;
        self.elapsed = 0.0;
        self.status = Status::Running;
        self.input = Input::default();
        self.ticks = 0;
        self.jump_buffer = 0.0;
        self.grace = 0.0;
    }

    /// One-line HUD text for the IDE status bar.
    pub fn hud(&self) -> String {
        format!(
            "{} · score {} · {}/{} pick-ups · {:.1}s / {:.0}s",
            self.status.as_str(),
            self.score,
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
        let ground = scene.add_mesh(mesh::plane(60.0));
        let cube = scene.add_mesh(mesh::box_mesh());
        let ball = scene.add_mesh(mesh::sphere(0.28, 16, 10));

        scene.add_instance(
            Instance::new(ground, Vec3::new(0.0, 0.0, 0.0)).with_material(
                Material::new([0.20, 0.23, 0.27])
                    .with_roughness(0.92)
                    .with_metallic(0.0),
            ),
        );
        for block in &self.blocks {
            scene.add_instance(
                Instance::new(cube, block.center)
                    .with_scale(Vec3::new(
                        block.half.x * 2.0,
                        block.half.y * 2.0,
                        block.half.z * 2.0,
                    ))
                    .with_material(
                        Material::new([0.32, 0.36, 0.44])
                            .with_roughness(0.55)
                            .with_metallic(0.35),
                    ),
            );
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
        render::render(&self.scene(), camera, settings)
    }

    /// A camera that follows the player from behind.
    pub fn chase_camera(&self) -> Camera {
        let mut camera = Camera::default();
        camera.target = Vec3::new(self.position.x, self.position.y + 0.6, self.position.z);
        camera.yaw = 0.0;
        camera.pitch = 0.42;
        camera.distance = 9.0;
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

/// A playable world built directly from a `neon.render` scene file (such as
/// `assets/Solstice.scene.json`) so it can be tested inside the IDE without
/// compiling C/C++ game code.
#[derive(Clone, Debug)]
pub struct RenderWorld {
    /// Display name derived from the scene file.
    pub name: String,
    /// Renderable scene geometry, materials, and lighting.
    pub scene: render::Scene,
    /// Solid collision blocks derived from scene geometry.
    pub blocks: Vec<Block>,
    /// Collectibles placed along open paths.
    pub pickups: Vec<Pickup>,
    /// Player spawn position (body centre).
    pub spawn: Vec3,
    /// Chase camera distance tuned for the scene framing.
    pub camera_distance: f32,
    /// Chase camera pitch tuned for the scene framing.
    pub camera_pitch: f32,
}

impl RenderWorld {
    /// Parses a `neon.render` scene JSON file into a playable [`RenderWorld`].
    pub fn load(path: impl AsRef<Path>) -> Result<Self, String> {
        let path = path.as_ref();
        let text = std::fs::read_to_string(path)
            .map_err(|error| format!("cannot read {}: {error}", path.display()))?;
        let json = Json::parse(&text).map_err(|error| format!("{}: {error}", path.display()))?;
        let name = path
            .file_name()
            .and_then(|n| n.to_str())
            .unwrap_or("Scene")
            .trim_end_matches(".scene.json")
            .trim_end_matches(".json")
            .to_string();
        Self::from_json(&name, &json)
    }

    /// Builds a playable [`RenderWorld`] from parsed `neon.render` JSON.
    pub fn from_json(name: &str, json: &Json) -> Result<Self, String> {
        let items = json
            .get("meshes")
            .and_then(Json::as_array)
            .ok_or_else(|| format!("{name} has no meshes array"))?;

        let mut scene = render::Scene::new();
        let hour = json
            .get("settings")
            .and_then(|s| s.get("time_of_day"))
            .and_then(Json::as_f32)
            .unwrap_or(12.0);
        scene.light = light_for_hour(hour);

        let mut blocks = Vec::new();
        let mut has_orb_landmark = false;

        for item in items {
            let shape = item.get("shape").and_then(Json::as_str).unwrap_or("");
            if shape.is_empty() {
                continue;
            }
            let transform = item.get("transform");
            let position = parse_vec3(transform.and_then(|t| t.get("position")), Vec3::new(0.0, 0.0, 0.0));
            let scale = parse_vec3(transform.and_then(|t| t.get("scale")), Vec3::new(1.0, 1.0, 1.0));
            let rot_deg = parse_vec3(transform.and_then(|t| t.get("rotation_deg")), Vec3::new(0.0, 0.0, 0.0));
            let rotation = euler_deg_to_quat(rot_deg);
            let material = parse_material(item.get("material"));

            let mut effective_scale = scale;
            let mesh = match shape {
                "box" => {
                    let size = item.get("size").and_then(Json::as_f32).unwrap_or(1.0).max(0.01);
                    // C++ create_box uses `size` as half-extent, while Rust box_mesh is unit [-0.5, 0.5].
                    effective_scale = scale.scale(size * 2.0);
                    mesh::box_mesh()
                }
                "plane" => {
                    let size = item.get("size").and_then(Json::as_f32).unwrap_or(40.0).clamp(1.0, 200.0);
                    mesh::plane(size * 2.0)
                }
                "cylinder" => {
                    let radius = item.get("size").and_then(Json::as_f32).unwrap_or(0.5).max(0.02);
                    // C++ create_cylinder uses `height` as half-height.
                    let half_height = item.get("height").and_then(Json::as_f32).unwrap_or(1.0).max(0.02);
                    let segments = item.get("segments").and_then(Json::as_usize).unwrap_or(20).clamp(8, 32) as u32;
                    mesh::cylinder(radius, half_height * 2.0, segments)
                }
                "sphere" => {
                    let radius = item.get("size").and_then(Json::as_f32).unwrap_or(0.5).max(0.02);
                    let segments = item.get("segments").and_then(Json::as_usize).unwrap_or(24).clamp(10, 32) as u32;
                    let rings = item.get("rings").and_then(Json::as_usize).unwrap_or(16).clamp(6, 20) as u32;
                    if radius >= 0.8 && position.y > 1.2 {
                        has_orb_landmark = true;
                    }
                    mesh::sphere(radius, segments, rings)
                }
                "torus" => {
                    // C++ create_torus uses `size * 0.25` as tube radius.
                    let minor = (item.get("size").and_then(Json::as_f32).unwrap_or(0.15) * 0.25).max(0.02);
                    let major = item.get("inner_radius").and_then(Json::as_f32).unwrap_or(0.5).max(minor + 0.05);
                    let major_seg = item.get("rings").and_then(Json::as_usize).unwrap_or(36).clamp(12, 48) as u32;
                    let minor_seg = item.get("segments").and_then(Json::as_usize).unwrap_or(12).clamp(6, 16) as u32;
                    mesh::torus(major, minor, major_seg, minor_seg)
                }
                "terrain" => {
                    let size = item.get("size").and_then(Json::as_f32).unwrap_or(60.0).clamp(4.0, 200.0);
                    let amp = item.get("terrain_amplitude").and_then(Json::as_f32).unwrap_or(8.0).clamp(0.0, 40.0);
                    let seed = item.get("seed").and_then(Json::as_f32).unwrap_or(1.0);
                    let gx = item.get("grid_x").and_then(Json::as_usize).unwrap_or(32).clamp(8, 48);
                    let gz = item.get("grid_z").and_then(Json::as_usize).unwrap_or(10).clamp(4, 18);
                    terrain_mesh(size, amp, seed, gx, gz)
                }
                _ => continue,
            };

            let id = scene.add_mesh(mesh);
            scene.add_instance(
                Instance::new(id, position)
                    .with_scale(effective_scale)
                    .with_rotation(rotation)
                    .with_material(material),
            );

            // Solid obstacle blocks for grounded pillars and lantern bases (using true half-extents).
            match shape {
                "cylinder" => {
                    let radius = item.get("size").and_then(Json::as_f32).unwrap_or(0.5);
                    let half_height = item.get("height").and_then(Json::as_f32).unwrap_or(1.0);
                    let bottom = position.y - half_height;
                    if half_height > 0.75 && radius < 1.0 && bottom <= 2.2 {
                        let r = radius * 0.9;
                        blocks.push(Block::new(
                            Vec3::new(position.x, position.y, position.z),
                            Vec3::new(r, half_height, r),
                        ));
                    }
                }
                "box" => {
                    let half = effective_scale.scale(0.5);
                    let bottom = position.y - half.y;
                    let top = position.y + half.y;
                    if bottom <= 0.4 && top > 0.15 && half.x < 1.0 && half.z < 1.0 && half.y < 1.0 {
                        blocks.push(Block::new(position, half));
                    }
                }
                _ => {}
            }
        }

        let spawn = Vec3::new(0.0, PLAYER_HALF.y, if has_orb_landmark { 6.2 } else { 5.0 });
        let candidate_pickups = if has_orb_landmark {
            vec![
                Vec3::new(0.0, 1.05, 3.8),
                Vec3::new(-1.45, 1.05, 2.2),
                Vec3::new(1.45, 1.05, 2.2),
                Vec3::new(-1.45, 1.05, -0.4),
                Vec3::new(1.45, 1.05, -0.4),
                Vec3::new(0.0, 1.35, -1.0),
                Vec3::new(-5.45, 1.05, 2.2),
                Vec3::new(5.45, 1.05, 2.2),
            ]
        } else {
            (0..6)
                .map(|i| {
                    let a = std::f32::consts::TAU * i as f32 / 6.0;
                    Vec3::new(a.cos() * 4.5, 1.1, a.sin() * 4.5)
                })
                .collect()
        };
        let pickups = candidate_pickups
            .into_iter()
            .filter(|&p| !blocks.iter().any(|b| b.overlaps(p, Vec3::new(0.25, 0.25, 0.25))))
            .map(|position| Pickup { position, taken: false })
            .collect();

        Ok(Self {
            name: name.to_string(),
            scene,
            blocks,
            pickups,
            spawn,
            camera_distance: if has_orb_landmark { 6.8 } else { 7.5 },
            camera_pitch: if has_orb_landmark { 0.14 } else { 0.34 },
        })
    }
}

fn parse_vec3(value: Option<&Json>, fallback: Vec3) -> Vec3 {
    let Some(arr) = value.and_then(Json::as_array) else {
        return fallback;
    };
    if arr.len() != 3 {
        return fallback;
    }
    Vec3::new(
        arr[0].as_f32().unwrap_or(fallback.x),
        arr[1].as_f32().unwrap_or(fallback.y),
        arr[2].as_f32().unwrap_or(fallback.z),
    )
}

fn euler_deg_to_quat(deg: Vec3) -> [f32; 4] {
    let (rx, ry, rz) = (
        deg.x.to_radians() * 0.5,
        deg.y.to_radians() * 0.5,
        deg.z.to_radians() * 0.5,
    );
    let (sx, cx) = rx.sin_cos();
    let (sy, cy) = ry.sin_cos();
    let (sz, cz) = rz.sin_cos();
    // Intrinsic Z * Y * X matching typical model_io rotation_deg order.
    [
        sx * cy * cz - cx * sy * sz,
        cx * sy * cz + sx * cy * sz,
        cx * cy * sz - sx * sy * cz,
        cx * cy * cz + sx * sy * sz,
    ]
}

fn parse_material(value: Option<&Json>) -> Material {
    let Some(obj) = value else {
        return Material::default();
    };
    let albedo = parse_vec3(obj.get("albedo"), Vec3::new(0.72, 0.76, 0.82));
    let roughness = obj.get("roughness").and_then(Json::as_f32).unwrap_or(0.42);
    let metallic = obj.get("metallic").and_then(Json::as_f32).unwrap_or(0.0);
    let emission = obj
        .get("emission")
        .and_then(Json::as_array)
        .map(|a| {
            let r = a.first().and_then(Json::as_f32).unwrap_or(0.0);
            let g = a.get(1).and_then(Json::as_f32).unwrap_or(0.0);
            let b = a.get(2).and_then(Json::as_f32).unwrap_or(0.0);
            (0.2126 * r + 0.7152 * g + 0.0722 * b).clamp(0.0, 1.0)
        })
        .unwrap_or(0.0);
    Material::new([albedo.x, albedo.y, albedo.z])
        .with_roughness(roughness)
        .with_metallic(metallic)
        .with_emissive(emission)
}

fn light_for_hour(hour: f32) -> render::Light {
    let h = hour.rem_euclid(24.0);
    if (9.0..=15.5).contains(&h) {
        render::Light {
            direction: Vec3::new(-0.34, 0.82, 0.46).normalized(),
            color: [1.0, 0.96, 0.90],
            intensity: 2.25,
            ambient: [0.22, 0.27, 0.34],
            sky_top: [0.18, 0.40, 0.78],
            sky_bottom: [0.78, 0.86, 0.96],
            fog: [0.70, 0.80, 0.92],
            fog_density: 0.00055,
            shadow_samples: 4,
        }
    } else if (5.5..9.0).contains(&h) || (15.5..19.5).contains(&h) {
        render::Light {
            direction: Vec3::new(-0.68, 0.36, 0.64).normalized(),
            color: [1.0, 0.72, 0.44],
            intensity: 2.1,
            ambient: [0.20, 0.16, 0.22],
            sky_top: [0.18, 0.24, 0.50],
            sky_bottom: [0.95, 0.62, 0.40],
            fog: [0.85, 0.62, 0.48],
            fog_density: 0.0008,
            shadow_samples: 4,
        }
    } else {
        render::Light {
            direction: Vec3::new(0.32, 0.72, -0.62).normalized(),
            color: [0.62, 0.76, 1.0],
            intensity: 1.05,
            ambient: [0.06, 0.09, 0.18],
            sky_top: [0.02, 0.04, 0.12],
            sky_bottom: [0.10, 0.18, 0.34],
            fog: [0.08, 0.14, 0.26],
            fog_density: 0.0009,
            shadow_samples: 4,
        }
    }
}

fn terrain_mesh(size: f32, amp: f32, seed: f32, gx: usize, gz: usize) -> mesh::Mesh {
    let mut m = mesh::Mesh::new("terrain");
    let half = size * 0.5;
    let mut heights = vec![0.0f32; (gx + 1) * (gz + 1)];
    for iz in 0..=gz {
        let vz = iz as f32 / gz as f32;
        let ridge = (vz * std::f32::consts::PI).sin();
        for ix in 0..=gx {
            let vx = ix as f32 / gx as f32;
            let n = (vx * 9.0 + seed * 0.31).sin() * 0.45
                + (vx * 21.0 - vz * 7.0 + seed * 0.17).cos() * 0.30
                + (vx * 41.0 + vz * 13.0 + seed * 0.53).sin() * 0.15;
            heights[iz * (gx + 1) + ix] = (0.45 + 0.55 * n).max(0.0) * amp * ridge;
        }
    }
    let stride = gx + 1;
    for iz in 0..=gz {
        let z = -half + size * (iz as f32 / gz as f32);
        for ix in 0..=gx {
            let x = -half + size * (ix as f32 / gx as f32);
            let h = heights[iz * stride + ix];
            let hl = heights[iz * stride + ix.saturating_sub(1)];
            let hr = heights[iz * stride + (ix + 1).min(gx)];
            let hd = heights[iz.saturating_sub(1) * stride + ix];
            let hu = heights[(iz + 1).min(gz) * stride + ix];
            let normal = Vec3::new(hl - hr, 2.0 * (size / gx as f32), hd - hu).normalized();
            m.vertices.push(mesh::Vertex {
                position: Vec3::new(x, h, z),
                normal,
            });
        }
    }
    for iz in 0..gz {
        for ix in 0..gx {
            let a = (iz * stride + ix) as u32;
            let b = a + stride as u32;
            m.indices.extend_from_slice(&[a, b, b + 1, a, b + 1, a + 1]);
        }
    }
    m
}

/// A play session keeps its model geometry separate from the editable document.
/// Only instance positions and collected items change during a frame.
pub struct ModelViewport {
    scene: render::Scene,
    player_start: usize,
    player_count: usize,
    pickups: Vec<Instance>,
    char_meshes: CharacterMeshes,
    shadow_disc: usize,
    camera_distance: f32,
    camera_pitch: f32,
}

impl ModelViewport {
    pub fn new(game: &Runtime, model: &ModelDocument) -> Self {
        let mut scene = game.level_scene(true);
        let pickups = scene.instances.split_off(1 + game.blocks.len());
        let tile = scene.add_mesh(mesh::plane(2.0));
        for x in -5..=5 {
            for z in -5..=5 {
                let color = if (x + z) % 2 == 0 { [0.09, 0.15, 0.22] } else { [0.12, 0.19, 0.27] };
                scene.add_instance(
                    Instance::new(tile, Vec3::new(x as f32 * 2.0, 0.002, z as f32 * 2.0))
                        .with_material(Material::new(color).with_roughness(0.9)),
                );
            }
        }
        Self::finish(scene, pickups, game, model, 6.5, 0.38)
    }

    /// Creates a playable viewport inside a loaded [`RenderWorld`] (e.g. Solstice).
    pub fn from_render_world(game: &Runtime, model: &ModelDocument, world: &RenderWorld) -> Self {
        let mut scene = world.scene.clone();
        let ball = scene.add_mesh(mesh::sphere(0.28, 16, 10));
        let pickups = world
            .pickups
            .iter()
            .map(|p| {
                Instance::new(ball, p.position).with_material(
                    Material::new([0.15, 0.95, 0.85])
                        .with_roughness(0.15)
                        .with_metallic(0.6)
                        .with_emissive(0.9),
                )
            })
            .collect();
        Self::finish(
            scene,
            pickups,
            game,
            model,
            world.camera_distance,
            world.camera_pitch,
        )
    }

    fn finish(
        mut scene: render::Scene,
        pickups: Vec<Instance>,
        game: &Runtime,
        model: &ModelDocument,
        camera_distance: f32,
        camera_pitch: f32,
    ) -> Self {
        let char_meshes = CharacterMeshes::register(&mut scene);
        let shadow_disc = scene.add_mesh(mesh::cylinder(0.5, 0.01, 14));
        let player_start = scene.instances.len();
        if let Some((lo, hi)) = model.bounds() {
            let size = hi.sub(lo);
            let center = lo.add(hi).scale(0.5);
            let scale = (PLAYER_HALF.y * 2.0 / size.y.max(0.001))
                .min(PLAYER_HALF.x * 2.0 / size.x.max(size.z).max(0.001));
            for node in model.nodes.iter().filter(|n| n.visible) {
                for (local, material) in node.parts() {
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
            pickups,
            char_meshes,
            shadow_disc,
            camera_distance,
            camera_pitch,
        }
    }

    /// Updates environment lighting live (time-of-day switching in Studio).
    pub fn set_light_hour(&mut self, hour: f32) {
        self.scene.light = light_for_hour(hour);
    }

    /// Renders with the custom Studio model as player.
    pub fn render(&mut self, game: &Runtime, settings: Settings) -> Frame {
        self.render_actors(
            game,
            CharacterKind::Custom,
            0.0,
            game.elapsed,
            &[],
            settings,
        )
    }

    /// Renders the world with an articulated animated player character, AI squad,
    /// and grounded contact shadow discs during zero-lag real-time playback.
    pub fn render_actors(
        &mut self,
        game: &Runtime,
        player_character: CharacterKind,
        player_yaw: f32,
        anim_time: f32,
        agents: &[AiAgent],
        settings: Settings,
    ) -> Frame {
        self.scene.instances.truncate(self.player_start + self.player_count);
        if player_character == CharacterKind::Custom {
            for instance in &mut self.scene.instances[self.player_start..] {
                instance.position = game.position;
            }
        } else {
            // Hide custom model parts below ground without shifting instance slice indices.
            for instance in &mut self.scene.instances[self.player_start..] {
                instance.position = Vec3::new(0.0, -500.0, 0.0);
            }
            let speed_ratio =
                (game.velocity.x.hypot(game.velocity.z) / game.config.speed.max(0.1)).clamp(0.0, 1.5);
            character::emit_character(
                &mut self.scene,
                self.char_meshes,
                player_character,
                Pose {
                    position: game.position,
                    yaw: player_yaw,
                    time: anim_time,
                    speed_ratio,
                    on_ground: game.on_ground,
                    accent: player_character.accent(),
                    scale: 1.0,
                },
            );
        }

        // Articulated animated AI agents.
        for agent in agents {
            character::emit_character(
                &mut self.scene,
                self.char_meshes,
                agent.character,
                Pose {
                    position: agent.position,
                    yaw: agent.yaw,
                    time: agent.anim_time,
                    speed_ratio: agent.speed_ratio(),
                    on_ground: true,
                    accent: agent.alert.tint(agent.role),
                    scale: 1.0,
                },
            );
        }

        // Fast analytic contact shadow discs when BVH ray-traced shadows are off (60 FPS path).
        if !settings.shadows {
            let shadow_mat = Material::new([0.04, 0.06, 0.09]).with_roughness(1.0);
            let mut add_shadow = |pos: Vec3, radius: f32| {
                self.scene.add_instance(
                    Instance::new(self.shadow_disc, Vec3::new(pos.x, 0.015, pos.z))
                        .with_scale(Vec3::new(radius, 1.0, radius))
                        .with_material(shadow_mat),
                );
            };
            add_shadow(game.position, 1.05);
            for agent in agents {
                add_shadow(agent.position, 0.95);
            }
            for (pickup, _) in game.pickups.iter().zip(&self.pickups) {
                if !pickup.taken {
                    add_shadow(pickup.position, 0.52);
                }
            }
        }

        // Remaining collectibles.
        for (pickup, instance) in game.pickups.iter().zip(&self.pickups) {
            if !pickup.taken {
                self.scene.instances.push(*instance);
            }
        }

        let mut camera = game.chase_camera();
        camera.distance = self.camera_distance;
        camera.pitch = self.camera_pitch;
        render::render(&self.scene, &camera, settings)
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
        assert_eq!(runtime.score, runtime.pickup_total() * 10);
        assert!(runtime.hud().contains("won"));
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
        let config = GameConfig::named("tuned");
        let json = Json::parse(&config.to_json().to_pretty_string()).unwrap();
        let restored = GameConfig::from_json(&json);
        assert_eq!(restored, config);
    }
}
