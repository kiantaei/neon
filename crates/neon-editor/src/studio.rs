//! The IDE studio: model, play and debug without leaving the editor.
//!
//! [`Studio`] owns the three things that make the IDE self-sufficient:
//!
//! * a [`ModelDocument`] the modeler edits and exports as OBJ/MTL for the
//!   engine,
//! * a playable [`Runtime`] the Play button ticks with keyboard input,
//! * a [`DebugLog`] that classifies everything the engine and the game print.
//!
//! The renderer behind the viewport is [`neon_core::render`], a deterministic
//! CPU rasteriser (shadows, specular, tone mapping, supersampling) whose output
//! the GPU canvas composites — CPU geometry and shading with GPU presentation.

use std::path::{Path, PathBuf};
use std::time::Instant;

use neon_core::debug::{self, DebugLog, Level, Stream};
use neon_core::game::{self, Input, ModelViewport, Runtime, Status};
use neon_core::mesh::PrimitiveKind;
use neon_core::model::ModelDocument;
use neon_core::render::{AtmospherePreset, Light, QualityPreset, Settings, SurfacePattern};
use neon_core::viewport::{Camera, Vec3};
use neon_core::Project;

/// The path from the directory `base` to `file`, with `/` separators.
fn relative_path(base: &Path, file: &Path) -> String {
    let base: Vec<_> = base.components().collect();
    let target: Vec<_> = file.components().collect();
    let shared = base
        .iter()
        .zip(&target)
        .take_while(|(a, b)| a == b)
        .count();
    let up = std::iter::repeat_n("..".to_string(), base.len() - shared);
    let down = target[shared..]
        .iter()
        .map(|c| c.as_os_str().to_string_lossy().into_owned());
    up.chain(down).collect::<Vec<_>>().join("/")
}

/// How many ticks a key press keeps steering (about a third of a second).
const KEY_HOLD_TICKS: u32 = 12;

/// Studio state kept next to the editor.
pub struct Studio {
    /// Project root, used for saving and exporting.
    root: PathBuf,
    /// The model being edited.
    pub model: ModelDocument,
    /// Where the model is saved, when it has a path yet.
    pub model_path: Option<PathBuf>,
    /// Selected node index.
    pub selected: usize,
    /// The playable session, once the user pressed Play.
    pub game: Option<Runtime>,
    viewport: Option<ModelViewport>,
    pub script: Option<crate::game_code::Script>,
    /// Whether the game is ticking.
    pub playing: bool,
    /// Classified output of the game and the engine.
    pub log: DebugLog,
    /// One-line status for the pane header.
    pub status: String,
    /// Last capture written to disk.
    pub capture: Option<PathBuf>,
    /// Steering held for a few ticks after a key press.
    steer_forward: f32,
    steer_strafe: f32,
    hold: u32,
    jump: bool,
    controls: Option<Input>,
    pub script_error: Option<String>,
    pub time_scale: f32,
    pub quality: QualityPreset,
    pub atmosphere: AtmospherePreset,
    pub light: Light,
    pub exposure: f32,
    pub bloom: f32,
    pub vignette: f32,
    pub contrast: f32,
    pub saturation: f32,
    pub clouds: bool,
    pub reflections: bool,
    pub fxaa: bool,
    pub anamorphic: bool,
    pub shadows: bool,
    pub sun_elevation: f32,
    pub sun_azimuth: f32,
    pub last_render_ms: f32,
    pub ema_render_ms: f32,
    pub auto_scale: f32,
    good_frames: u32,
    pub last_triangles: usize,
    last_tick: Instant,
}

impl Studio {
    /// Opens the project's model if there is one, otherwise a starter model.
    pub fn new(project: &Project) -> Self {
        let root = project.root().to_path_buf();
        let mut studio = Self {
            root: root.clone(),
            model: ModelDocument::starter("model"),
            model_path: None,
            selected: 0,
            game: None,
            viewport: None,
            script: None,
            playing: false,
            log: DebugLog::new(2000),
            status: "studio ready".to_string(),
            capture: None,
            steer_forward: 0.0,
            steer_strafe: 0.0,
            hold: 0,
            jump: false,
            controls: None,
            script_error: None,
            time_scale: 1.0,
            quality: QualityPreset::High,
            atmosphere: AtmospherePreset::GoldenHour,
            light: Light::atmosphere(AtmospherePreset::GoldenHour),
            exposure: 0.78,
            bloom: 0.36,
            vignette: 0.24,
            contrast: 1.06,
            saturation: 1.10,
            clouds: true,
            reflections: true,
            fxaa: true,
            anamorphic: true,
            shadows: true,
            sun_elevation: 25.0,
            sun_azimuth: -38.0,
            last_render_ms: 0.0,
            ema_render_ms: 16.0,
            auto_scale: 1.0,
            good_frames: 0,
            last_triangles: 0,
            last_tick: Instant::now(),
        };
        match find_model(&root) {
            Some(path) => match ModelDocument::open(&path) {
                Ok((model, problems)) => {
                    for problem in problems {
                        studio.note(Stream::Stderr, problem);
                    }
                    studio.model = model;
                    studio.model_path = Some(path);
                    studio.refresh_status();
                }
                Err(error) => studio.note(Stream::Stderr, error),
            },
            None => studio.refresh_status(),
        }
        studio
    }

    /// Advances the running game by the time since the last tick.
    pub fn advance(&mut self) {
        let now = Instant::now();
        let dt = now.duration_since(self.last_tick).as_secs_f32();
        self.last_tick = now;
        if !self.playing {
            return;
        }
        self.tick(dt.min(0.1) * self.time_scale);
    }

    /// Simulate one 60 Hz frame without resuming the render loop.
    pub fn step_frame(&mut self) -> Result<(), String> {
        if self.playing || !self.game.as_ref().is_some_and(|g| g.status == Status::Running) {
            return Err("Pause a running game before stepping".into());
        }
        self.tick(1.0 / 60.0);
        Ok(())
    }

    fn tick(&mut self, dt: f32) {
        let input = if let Some(controls) = &mut self.controls {
            let input = *controls;
            controls.jump = false;
            input
        } else if self.hold > 0 {
            Input {
                forward: self.steer_forward,
                strafe: self.steer_strafe,
                jump: self.jump,
                sprint: false,
            }
        } else {
            Input::default()
        };
        self.hold = self.hold.saturating_sub(1);
        self.jump = false;
        let finished = {
            let Some(game) = self.game.as_mut() else {
                return;
            };
            let points = match &mut self.script {
                Some(script) => match script.tick(game, input) {
                    Ok(points) => points,
                    Err(error) => {
                        self.playing = false;
                        self.script = None;
                        self.script_error = Some(error.clone());
                        self.status = error.clone();
                        self.note(Stream::Stderr, error);
                        return;
                    }
                },
                None => 10,
            };
            let previous_score = game.score;
            game.input = input;
            // Clamp the step so a stalled UI never teleports the player.
            game.update(dt.min(0.1));
            game.score = previous_score + (game.score - previous_score) / 10 * points;
            if game.status == Status::Running {
                None
            } else {
                Some(format!("run finished: {} ({})", game.status.as_str(), game.hud()))
            }
        };
        if let Some(message) = finished {
            self.playing = false;
            self.note(Stream::Ide, message);
        }
    }

    /// `true` when the game is running.
    pub fn is_playing(&self) -> bool {
        self.playing
    }

    /// Starts (or resumes) the game.
    pub fn play(&mut self) -> Result<(), String> {
        if self.game.is_none() {
            let loaded = Runtime::from_project(&self.root)?;
            self.load_graphics_from_config(&loaded.config);
            self.game = Some(loaded);
        }
        if let Some(game) = &mut self.game {
            if game.status.is_over() {
                game.restart();
            }
        }
        if self.viewport.is_none() {
            self.viewport = self.game.as_ref().map(|game| ModelViewport::new(game, &self.model));
        }
        self.playing = true;
        self.last_tick = Instant::now();
        self.note(Stream::Ide, "play: WASD moves, Space jumps, F5 pauses".to_string());
        self.refresh_status();
        Ok(())
    }

    /// Pauses the game.
    pub fn pause(&mut self) {
        self.controls = None;
        if self.playing {
            self.playing = false;
            self.note(Stream::Ide, "play: paused".to_string());
            self.refresh_status();
        }
    }

    /// Stops and clears the session.
    pub fn stop(&mut self) {
        self.controls = None;
        self.playing = false;
        self.game = None;
        self.script_error = None;
        self.time_scale = 1.0;
        self.auto_scale = 1.0;
        self.good_frames = 0;
        self.viewport = None;
        self.script = None;
        self.hold = 0;
        self.jump = false;
        self.note(Stream::Ide, "play: stopped".to_string());
        self.refresh_status();
    }

    /// Restarts the level from the beginning.
    pub fn restart(&mut self) {
        self.controls = None;
        self.hold = 0;
        self.jump = false;
        if let Some(game) = self.game.as_mut() {
            game.restart();
            self.playing = true;
            self.last_tick = Instant::now();
            self.note(Stream::Ide, "play: restarted".to_string());
            self.refresh_status();
        }
    }

    /// Writes a new game project into `games/<name>` and loads its model.
    pub fn new_game(&mut self, name: &str) {
        let directory = self.root.join("games").join(name.replace(' ', "_").to_lowercase());
        match game::scaffold(&directory, name) {
            Ok(scaffold) => {
                self.note(
                    Stream::Ide,
                    format!(
                        "game: created {} ({} files)",
                        display(&directory, &self.root),
                        scaffold.files.len()
                    ),
                );
                let model_path = directory.join("assets/level.model.json");
                match ModelDocument::load(&model_path) {
                    Ok(model) => {
                        self.model = model;
                        self.model_path = Some(model_path);
                        self.selected = 0;
                    }
                    Err(error) => self.note(Stream::Stderr, error),
                }
                self.game = Some(Runtime::starter(scaffold.config));
                self.viewport = Some(ModelViewport::new(self.game.as_ref().unwrap(), &self.model));
                self.playing = false;
                self.refresh_status();
            }
            Err(error) => self.note(Stream::Stderr, format!("game: {error}")),
        }
    }

    /// Adds a primitive to the model and selects it.
    pub fn add_primitive(&mut self, kind: PrimitiveKind) {
        let index = self.model.add_primitive(kind);
        self.selected = index;
        let name = self
            .model
            .nodes
            .get(index)
            .map(|node| node.name.clone())
            .unwrap_or_default();
        self.note(Stream::Ide, format!("model: added {name}"));
        self.refresh_status();
    }

    /// Adds a `.glb` file to the model and selects it.
    pub fn import_model(&mut self, file: &Path) -> Result<(), String> {
        if self.game.is_some() {
            return Err("Stop playback to edit the model".into());
        }
        let parts = neon_core::glb::load(file)?;
        // Stored relative to where the document is, or will be, saved.
        let base = self
            .model_path
            .as_deref()
            .and_then(Path::parent)
            .map(Path::to_path_buf)
            .unwrap_or_else(|| self.root.join("assets"));
        self.selected = self.model.add_import(relative_path(&base, file), parts);
        let name = self.model.nodes[self.selected].name.clone();
        self.note(Stream::Ide, format!("model: imported {name}"));
        self.refresh_status();
        Ok(())
    }

    /// Selects a node.
    pub fn select(&mut self, index: usize) {
        if index < self.model.nodes.len() {
            self.selected = index;
            self.refresh_status();
        }
    }

    /// Moves the selection by one nudge step.
    pub fn select_next(&mut self, delta: i32) {
        if self.model.nodes.is_empty() {
            return;
        }
        let count = self.model.nodes.len() as i32;
        let next = (self.selected as i32 + delta).rem_euclid(count);
        self.selected = next as usize;
        self.refresh_status();
    }

    /// Nudges the selected node along one axis.
    pub fn nudge(&mut self, axis: usize, delta: f32) {
        if self.model.nudge(self.selected, axis, delta) {
            self.refresh_status();
        }
    }

    /// Scales the selected node.
    pub fn scale(&mut self, factor: f32) {
        if self.model.scale_by(self.selected, factor) {
            self.refresh_status();
        }
    }

    /// Updates a numeric property on the selected node.
    pub fn set_node_prop(&mut self, field: &str, axis: usize, value: f32) {
        if !value.is_finite() {
            return;
        }
        let Some(node) = self.model.node_mut(self.selected) else {
            return;
        };
        match field {
            "position" if axis < 3 => node.position[axis] = value.clamp(-500.0, 500.0),
            "scale" if axis < 3 => node.scale[axis] = value.clamp(0.05, 64.0),
            "color" if axis < 3 => node.color[axis] = value.clamp(0.0, 1.0),
            "roughness" => node.roughness = value.clamp(0.02, 1.0),
            "metallic" => node.metallic = value.clamp(0.0, 1.0),
            "clearcoat" => node.clearcoat = value.clamp(0.0, 1.0),
            "pattern" => {
                let idx = (value.round() as usize).min(SurfacePattern::ALL.len() - 1);
                node.pattern = SurfacePattern::ALL[idx];
            }
            "visible" => node.visible = value > 0.5,
            "detail" => node.detail = (value.round() as i32).clamp(3, 64) as u32,
            _ => return,
        }
        self.refresh_status();
    }

    /// Applies a curated AAA PBR material preset to the selected node.
    pub fn apply_material_preset(&mut self, preset: &str) {
        let Some(node) = self.model.node_mut(self.selected) else {
            return;
        };
        match preset {
            "wet_asphalt" => {
                node.color = [0.10, 0.11, 0.13]; node.roughness = 0.72; node.metallic = 0.05;
                node.clearcoat = 0.75; node.pattern = SurfacePattern::Asphalt;
            }
            "obsidian" => {
                node.color = [0.05, 0.06, 0.09]; node.roughness = 0.10; node.metallic = 0.25;
                node.clearcoat = 1.0; node.pattern = SurfacePattern::Solid;
            }
            "titanium" => {
                node.color = [0.68, 0.72, 0.78]; node.roughness = 0.26; node.metallic = 0.96;
                node.clearcoat = 0.15; node.pattern = SurfacePattern::BrushedMetal;
            }
            "gold_24k" => {
                node.color = [1.0, 0.76, 0.28]; node.roughness = 0.16; node.metallic = 1.0;
                node.clearcoat = 0.20; node.pattern = SurfacePattern::BrushedMetal;
            }
            "carbon" => {
                node.color = [0.12, 0.13, 0.16]; node.roughness = 0.30; node.metallic = 0.35;
                node.clearcoat = 0.90; node.pattern = SurfacePattern::CarbonWeave;
            }
            "marble" => {
                node.color = [0.84, 0.85, 0.88]; node.roughness = 0.18; node.metallic = 0.0;
                node.clearcoat = 0.75; node.pattern = SurfacePattern::Marble;
            }
            "scifi_grid" => {
                node.color = [0.14, 0.18, 0.26]; node.roughness = 0.28; node.metallic = 0.50;
                node.clearcoat = 0.55; node.pattern = SurfacePattern::GridTile;
            }
            "ruby_coat" => {
                node.color = [0.82, 0.08, 0.14]; node.roughness = 0.18; node.metallic = 0.45;
                node.clearcoat = 1.0; node.pattern = SurfacePattern::Solid;
            }
            _ => return,
        }
        self.note(Stream::Ide, format!("material: applied {preset}"));
        self.refresh_status();
    }

    /// Loads world atmosphere, lighting, and post-FX values from `game.neon.json`.
    pub fn load_graphics_from_config(&mut self, cfg: &game::GameConfig) {
        if let Some(p) = QualityPreset::parse(&cfg.quality) {
            self.quality = p;
        }
        if let Some(m) = AtmospherePreset::parse(&cfg.atmosphere) {
            self.atmosphere = m;
        }
        self.light = cfg.build_light();
        self.sun_elevation = cfg.sun_elevation;
        self.sun_azimuth = cfg.sun_azimuth;
        self.exposure = cfg.exposure;
        self.bloom = cfg.bloom;
        self.vignette = cfg.vignette;
        self.contrast = cfg.contrast;
        self.saturation = cfg.saturation;
        self.clouds = cfg.clouds;
        self.reflections = cfg.reflections;
        self.fxaa = cfg.fxaa;
        self.anamorphic = cfg.anamorphic;
    }

    /// Writes the active Studio world lighting and post-FX settings into `game.neon.json`.
    pub fn save_world_to_game(&mut self) -> Result<(), String> {
        let path = self.root.join("game.neon.json");
        let mut cfg = if path.is_file() {
            game::GameConfig::load(&path)?
        } else {
            self.game.as_ref().map(|g| g.config.clone()).unwrap_or_default()
        };
        cfg.quality = self.quality.as_str().to_string();
        cfg.atmosphere = self.atmosphere.as_str().to_string();
        cfg.sun_elevation = self.sun_elevation;
        cfg.sun_azimuth = self.sun_azimuth;
        cfg.sun_intensity = self.light.intensity;
        cfg.fog_density = self.light.fog_density;
        cfg.exposure = self.exposure;
        cfg.bloom = self.bloom;
        cfg.vignette = self.vignette;
        cfg.contrast = self.contrast;
        cfg.saturation = self.saturation;
        cfg.clouds = self.clouds;
        cfg.reflections = self.reflections;
        cfg.fxaa = self.fxaa;
        cfg.anamorphic = self.anamorphic;
        if let Some(g) = self.game.as_mut() {
            cfg.speed = g.config.speed;
            cfg.sprint_mult = g.config.sprint_mult;
            cfg.jump = g.config.jump;
            cfg.gravity = g.config.gravity;
            cfg.cam_distance = g.config.cam_distance;
            cfg.cam_pitch = g.config.cam_pitch;
            cfg.cam_fov_deg = g.config.cam_fov_deg;
            g.config = cfg.clone();
        }
        let mut doc = cfg.to_json();
        doc.set("format", neon_core::Json::from("neon.game"));
        doc.set("version", neon_core::Json::number(1.0));
        doc.set("level", neon_core::Json::from("level.neon.json"));
        std::fs::write(&path, doc.to_pretty_string()).map_err(|e| e.to_string())?;
        self.note(Stream::Ide, "world: saved lighting & post-FX to game.neon.json".to_string());
        Ok(())
    }

    /// Tweaks gameplay physics or camera rig live during a Play session (UE5 Eject style).
    pub fn set_live_game_knob(&mut self, key: &str, value: f32) {
        if !value.is_finite() {
            return;
        }
        let Some(g) = self.game.as_mut() else {
            return;
        };
        match key {
            "speed" => g.config.speed = value.clamp(0.5, 35.0),
            "sprint_mult" => g.config.sprint_mult = value.clamp(1.0, 3.0),
            "jump" => g.config.jump = value.clamp(1.0, 30.0),
            "gravity" => g.config.gravity = value.clamp(0.0, 60.0),
            "cam_distance" => g.config.cam_distance = value.clamp(3.0, 22.0),
            "cam_pitch" => g.config.cam_pitch = value.clamp(0.08, 1.25),
            "cam_fov_deg" => g.config.cam_fov_deg = value.clamp(35.0, 105.0),
            _ => {}
        }
    }

    /// Switches the active quality preset and syncs the post-processing knobs.
    pub fn set_quality(&mut self, preset: QualityPreset) {
        self.quality = preset;
        let s = Settings::for_preset(preset, 640, 360);
        self.exposure = s.exposure;
        self.bloom = s.bloom;
        self.vignette = s.vignette;
        self.contrast = s.contrast;
        self.saturation = s.saturation;
        self.clouds = s.clouds;
        self.reflections = s.reflections;
        self.fxaa = s.fxaa;
        self.anamorphic = s.anamorphic;
        self.shadows = s.shadows;
        self.light.shadow_samples = match preset {
            QualityPreset::Low => 1,
            QualityPreset::Medium => 3,
            _ => 6,
        };
        self.note(Stream::Ide, format!("graphics: preset set to {}", preset.label()));
    }

    /// Switches the time-of-day atmospheric lighting preset.
    pub fn set_atmosphere(&mut self, preset: AtmospherePreset) {
        self.atmosphere = preset;
        self.light = Light::atmosphere(preset);
        let dir = self.light.direction;
        self.sun_elevation = dir.y.clamp(-1.0, 1.0).asin().to_degrees().clamp(4.0, 88.0);
        self.sun_azimuth = dir.x.atan2(dir.z).to_degrees();
        self.note(Stream::Ide, format!("atmosphere: {}", preset.label()));
    }

    /// Updates a lighting or post-processing knob live.
    pub fn set_graphics_knob(&mut self, key: &str, value: f32) {
        if !value.is_finite() {
            return;
        }
        match key {
            "exposure" => self.exposure = value.clamp(0.2, 2.5),
            "bloom" => self.bloom = value.clamp(0.0, 1.5),
            "vignette" => self.vignette = value.clamp(0.0, 0.8),
            "contrast" => self.contrast = value.clamp(0.75, 1.4),
            "saturation" => self.saturation = value.clamp(0.0, 2.0),
            "fog" => self.light.fog_density = value.clamp(0.0, 0.02),
            "intensity" => self.light.intensity = value.clamp(0.1, 6.0),
            "clouds" => self.clouds = value > 0.5,
            "reflections" => self.reflections = value > 0.5,
            "fxaa" => self.fxaa = value > 0.5,
            "anamorphic" => self.anamorphic = value > 0.5,
            "shadows" => self.shadows = value > 0.5,
            "shadow_samples" => self.light.shadow_samples = value.round().clamp(0.0, 8.0) as u32,
            "sun_elevation" => {
                self.sun_elevation = value.clamp(4.0, 88.0);
                self.light = self.light.with_sun_angles(self.sun_elevation, self.sun_azimuth);
            }
            "sun_azimuth" => {
                self.sun_azimuth = value.clamp(-180.0, 180.0);
                self.light = self.light.with_sun_angles(self.sun_elevation, self.sun_azimuth);
            }
            _ => {}
        }
    }

    /// Builds [`Settings`] combining the active quality preset with live knobs.
    pub fn build_settings(&self, width: usize, height: usize, realtime: bool) -> Settings {
        let mut s = Settings::for_preset(self.quality, width, height);
        s.exposure = self.exposure;
        s.bloom = self.bloom;
        s.vignette = self.vignette;
        s.contrast = self.contrast;
        s.saturation = self.saturation;
        s.clouds = self.clouds;
        s.reflections = self.reflections && (!realtime || matches!(self.quality, QualityPreset::High | QualityPreset::VeryHigh | QualityPreset::ExtraHigh));
        s.fxaa = self.fxaa;
        s.anamorphic = self.anamorphic;
        if !self.shadows {
            s.shadows = false;
        }
        if realtime {
            s.sampling = 1;
            s.ambient_occlusion = s.ambient_occlusion.min(if self.playing { 0 } else { 2 });
            if self.playing {
                if matches!(self.quality, QualityPreset::VeryHigh | QualityPreset::ExtraHigh) {
                    s.render_scale = (0.82 * self.auto_scale).clamp(0.55, 1.0);
                    s.reflections = false;
                } else {
                    s.render_scale = (s.render_scale * self.auto_scale).clamp(0.55, 1.0);
                }
            }
        }
        s
    }

    /// Updates the adaptive resolution ladder from one finished render duration.
    pub fn record_render_stats(&mut self, ms: f32, triangles: usize) {
        self.last_render_ms = ms;
        self.last_triangles = triangles;
        if !self.playing {
            return;
        }
        self.ema_render_ms = self.ema_render_ms * 0.78 + ms * 0.22;
        if self.ema_render_ms > 28.0 {
            self.good_frames = 0;
            self.auto_scale = (self.auto_scale - 0.10).max(0.58);
        } else if self.ema_render_ms < 16.0 {
            self.good_frames += 1;
            if self.good_frames >= 24 && self.auto_scale < 1.0 {
                self.auto_scale = (self.auto_scale + 0.06).min(1.0);
                self.good_frames = 0;
            }
        } else {
            self.good_frames = 0;
        }
    }

    /// Temporarily takes the cached play viewport so rendering can run off the UI lock.
    pub fn take_viewport(&mut self) -> Option<ModelViewport> {
        self.viewport.take()
    }

    /// Restores the cached play viewport if the same play session is still active.
    pub fn restore_viewport(&mut self, viewport: ModelViewport) {
        if self.game.is_some() && self.viewport.is_none() {
            self.viewport = Some(viewport);
        }
    }

    /// World seed from the active play session, or default starter seed.
    pub fn active_seed(&self) -> u64 {
        self.game.as_ref().map(|g| g.world_seed).unwrap_or(421_337)
    }

    /// Duplicates the selected node.
    pub fn duplicate(&mut self) {
        if let Some(index) = self.model.duplicate(self.selected) {
            self.selected = index;
            self.note(Stream::Ide, "model: duplicated node".to_string());
            self.refresh_status();
        }
    }

    /// Deletes the selected node.
    pub fn remove(&mut self) {
        if self.model.remove(self.selected).is_some() {
            self.selected = self.selected.saturating_sub(1);
            self.note(Stream::Ide, "model: deleted node".to_string());
            self.refresh_status();
        }
    }

    /// Saves the model, defaulting to `assets/level.model.json`.
    pub fn save_model(&mut self) {
        let path = self
            .model_path
            .clone()
            .unwrap_or_else(|| self.root.join("assets").join("level.model.json"));
        match self.model.save(&path) {
            Ok(()) => {
                self.note(
                    Stream::Ide,
                    format!("model: saved {}", display(&path, &self.root)),
                );
                self.model_path = Some(path);
            }
            Err(error) => self.note(Stream::Stderr, format!("model: {error}")),
        }
        self.refresh_status();
    }

    /// Exports the model as OBJ + MTL for the C++ engine.
    pub fn export_model(&mut self) {
        let stem = self.export_target();
        match self.model.export_obj(&stem) {
            Ok((obj, mtl, triangles)) => self.note(
                Stream::Ide,
                format!(
                    "model: exported {} + {} ({triangles} triangles)",
                    display(&obj, &self.root),
                    display(&mtl, &self.root)
                ),
            ),
            Err(error) => self.note(Stream::Stderr, format!("model: {error}")),
        }
        self.refresh_status();
    }

    pub fn set_input(&mut self, mut input: Input) {
        input.jump |= self.controls.is_some_and(|previous| previous.jump);
        self.controls = Some(input);
    }

    pub fn render_frame(&mut self, settings: Settings) -> neon_core::render::Frame {
        let started = Instant::now();
        let frame = if let (Some(game), Some(viewport)) = (&self.game, &mut self.viewport) {
            viewport.render_lit(game, self.light, settings)
        } else {
            self.model.render_preview_lit(self.light, settings)
        };
        self.last_render_ms = started.elapsed().as_secs_f32() * 1000.0;
        self.last_triangles = frame.triangles;
        frame
    }

    /// Renders a high-quality preview to `dist/studio-preview.png`.
    pub fn capture(&mut self) {
        let settings = self.build_settings(1280, 720, false);
        let started = Instant::now();
        let frame = self.render_frame(settings);
        let path = self.root.join("dist").join("studio-preview.png");
        if let Some(parent) = path.parent() {
            let _ = std::fs::create_dir_all(parent);
        }
        match frame.save_png(&path) {
            Ok(()) => {
                self.note(
                    Stream::Ide,
                    format!(
                        "capture: {} ({}x{}, {} triangles, {} ms)",
                        display(&path, &self.root),
                        frame.width,
                        frame.height,
                        frame.triangles,
                        started.elapsed().as_millis()
                    ),
                );
                self.capture = Some(path);
            }
            Err(error) => self.note(Stream::Stderr, format!("capture: {error}")),
        }
        self.refresh_status();
    }

    /// Steers the game from a key press. Returns `true` when the key was used.
    pub fn steer(&mut self, key: &str) -> bool {
        if !self.playing {
            return false;
        }
        match key {
            "w" | "up" => {
                self.steer_forward = 1.0;
                self.steer_strafe = 0.0;
            }
            "s" | "down" => {
                self.steer_forward = -1.0;
                self.steer_strafe = 0.0;
            }
            "a" | "left" => {
                self.steer_forward = 0.0;
                self.steer_strafe = -1.0;
            }
            "d" | "right" => {
                self.steer_forward = 0.0;
                self.steer_strafe = 1.0;
            }
            "space" => {
                self.jump = true;
                self.hold = KEY_HOLD_TICKS;
                return true;
            }
            _ => return false,
        }
        self.hold = KEY_HOLD_TICKS;
        true
    }

    /// The camera to draw: the chase camera while playing, otherwise a framed
    /// view of the model.
    pub fn camera(&self) -> Camera {
        if let Some(game) = self.game.as_ref() {
            return game.chase_camera();
        }
        let mut camera = Camera::default();
        if let Some((minimum, maximum)) = self.model.bounds() {
            camera.frame(minimum, maximum);
        }
        camera
    }

    /// The camera target, for the viewport overlay.
    pub fn target(&self) -> Vec3 {
        self.camera().target
    }

    /// HUD line: game state while playing, model stats otherwise.
    pub fn hud(&self) -> String {
        if let Some(game) = self.game.as_ref() {
            return game.hud();
        }
        format!(
            "model · {} nodes · {} triangles · {} vertices",
            self.model.nodes.len(),
            self.model.triangles(),
            self.model.vertices()
        )
    }

    /// Title shown on the viewport overlay.
    pub fn viewport_title(&self) -> String {
        if let Some(game) = self.game.as_ref() {
            return format!("PLAY · {}", game.config.name);
        }
        self.model.name.clone()
    }

    /// The last `count` log lines, formatted for the pane.
    pub fn log_tail(&self, count: usize) -> Vec<String> {
        self.log
            .tail(count)
            .into_iter()
            .map(|entry| {
                let marker = match entry.level {
                    Level::Error => "!",
                    Level::Warning => "~",
                    _ => " ",
                };
                format!("{marker} {}", entry.render())
            })
            .collect()
    }

    /// Number of captured errors, for the pane badge.
    pub fn errors(&self) -> usize {
        self.log.error_count()
    }

    /// Records one line of engine or IDE output.
    pub fn note(&mut self, stream: Stream, text: impl Into<String>) {
        self.log.push(stream, text);
    }

    /// Classifies a finished command's output and reports a crash, if any.
    pub fn report_run(&mut self, label: &str, output: &str, success: bool, code: Option<i32>) {
        self.log.push_block(Stream::Stdout, output);
        match debug::diagnose(output, code, success) {
            Some(report) => {
                self.note(Stream::Stderr, format!("{label}: {}", report.summary));
                for detail in report.details {
                    self.note(Stream::Stderr, format!("  {detail}"));
                }
            }
            None => self.note(
                Stream::Ide,
                format!("{label}: finished cleanly (exit {})", code.unwrap_or(0)),
            ),
        }
        self.refresh_status();
    }

    /// Where [`Self::export_model`] writes the OBJ.
    fn export_target(&self) -> PathBuf {
        if let Some(path) = self.model_path.as_ref() {
            let parent = path.parent().unwrap_or(Path::new("")).to_path_buf();
            let name = path
                .file_name()
                .map(|name| name.to_string_lossy().into_owned())
                .unwrap_or_default();
            let stem = name
                .trim_end_matches(".model.json")
                .trim_end_matches(".json")
                .to_string();
            return parent.join(format!("{stem}.obj"));
        }
        let slug: String = self
            .model
            .name
            .chars()
            .map(|character| {
                if character.is_ascii_alphanumeric() {
                    character.to_ascii_lowercase()
                } else {
                    '_'
                }
            })
            .collect();
        self.root.join("assets").join(format!("{slug}.obj"))
    }

    fn refresh_status(&mut self) {
        self.status = self.hud();
    }
}

/// Finds the first `*.model.json` under `assets/` of the project.
fn find_model(root: &Path) -> Option<PathBuf> {
    let directory = root.join("assets");
    let entries = std::fs::read_dir(&directory).ok()?;
    let mut candidates: Vec<PathBuf> = entries
        .flatten()
        .map(|entry| entry.path())
        .filter(|path| {
            path.file_name()
                .map(|name| name.to_string_lossy().ends_with(".model.json"))
                .unwrap_or(false)
        })
        .collect();
    candidates.sort();
    candidates.into_iter().next()
}

/// Project-relative path when possible.
fn display(path: &Path, root: &Path) -> String {
    path.strip_prefix(root)
        .unwrap_or(path)
        .display()
        .to_string()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn scratch_project(label: &str) -> Project {
        let directory = std::env::temp_dir().join(format!(
            "neon-studio-{label}-{}",
            std::process::id()
        ));
        let _ = std::fs::remove_dir_all(&directory);
        std::fs::create_dir_all(directory.join("assets")).unwrap();
        std::fs::write(directory.join("CMakeLists.txt"), "project(studio)\n").unwrap();
        Project::open(&directory).unwrap()
    }

    #[test]
    fn a_fresh_studio_starts_from_the_starter_model() {
        let project = scratch_project("fresh");
        let studio = Studio::new(&project);
        assert_eq!(studio.model.nodes.len(), 3);
        assert!(studio.model_path.is_none());
        assert!(!studio.is_playing());
        assert!(studio.hud().contains("triangles"));
        assert_eq!(studio.errors(), 0);
    }

    #[test]
    fn primitives_can_be_added_selected_and_removed() {
        let project = scratch_project("primitives");
        let mut studio = Studio::new(&project);
        studio.add_primitive(PrimitiveKind::Cone);
        assert_eq!(studio.model.nodes.len(), 4);
        assert_eq!(studio.selected, 3);
        studio.nudge(1, 0.5);
        assert_eq!(studio.model.nodes[3].position[1], 0.5);
        studio.scale(2.0);
        assert_eq!(studio.model.nodes[3].scale[0], 2.0);
        studio.duplicate();
        assert_eq!(studio.model.nodes.len(), 5);
        studio.remove();
        assert_eq!(studio.model.nodes.len(), 4);
        studio.select_next(1);
        assert_eq!(studio.selected, 0);
    }

    #[test]
    fn the_model_saves_and_exports_into_the_project() {
        let project = scratch_project("save");
        let mut studio = Studio::new(&project);
        studio.save_model();
        let path = studio.model_path.clone().unwrap();
        assert!(path.exists());
        studio.export_model();
        assert!(project.root().join("assets").join("level.obj").exists());
        let text = std::fs::read_to_string(project.root().join("assets/level.obj")).unwrap();
        assert!(text.contains("f "));
        assert!(studio.status.contains("triangles") || studio.status.contains("nodes"));
        let _ = std::fs::remove_dir_all(project.root());
    }

    #[test]
    fn capture_writes_a_png() {
        let project = scratch_project("capture");
        let mut studio = Studio::new(&project);
        studio.capture();
        let path = studio.capture.clone().expect("capture path");
        assert!(path.exists());
        let bytes = std::fs::read(&path).unwrap();
        assert_eq!(&bytes[1..4], b"PNG");
        assert!(bytes.len() > 1000);
        let _ = std::fs::remove_dir_all(project.root());
    }

    #[test]
    fn paused_steps_are_exact_and_restart_keeps_the_course() {
        let project = scratch_project("step");
        std::fs::write(project.root().join("level.neon.json"),
            r#"{"spawn":[2,0.9,1],"blocks":[],"pickups":[]}"#).unwrap();
        let mut studio = Studio::new(&project);
        studio.play().unwrap();
        assert!(studio.step_frame().is_err());
        studio.pause();
        studio.time_scale = 0.25;
        studio.set_input(Input { forward: 1.0, ..Input::default() });
        studio.step_frame().unwrap();
        studio.advance();
        let game = studio.game.as_ref().unwrap();
        assert_eq!(game.ticks, 1);
        assert_eq!(game.elapsed, 1.0 / 60.0);
        assert!(game.position.z < 1.0);
        assert!(!studio.playing);
        studio.restart();
        assert_eq!(studio.game.unwrap().position.z, 1.0);
        std::fs::remove_dir_all(project.root()).unwrap();
    }

    #[test]
    fn playing_advances_the_game_and_steering_moves_the_player() {
        let project = scratch_project("play");
        let mut studio = Studio::new(&project);
        studio.play().unwrap();
        assert!(studio.is_playing());
        let start = studio.game.as_ref().unwrap().position.z;
        assert!(studio.steer("w"));
        for _ in 0..20 {
            studio.last_tick = Instant::now() - std::time::Duration::from_millis(16);
            studio.advance();
        }
        let end = studio.game.as_ref().unwrap().position.z;
        assert!(end < start, "forward must reduce z: {start} -> {end}");
        studio.pause();
        assert!(!studio.is_playing());
        studio.restart();
        assert!(studio.is_playing());
        studio.stop();
        assert!(studio.game.is_none());
    }

    #[test]
    fn a_new_game_scaffolds_and_loads() {
        let project = scratch_project("newgame");
        let mut studio = Studio::new(&project);
        studio.new_game("Studio Demo");
        assert!(project.root().join("games/studio_demo/game.neon.json").exists());
        assert_eq!(studio.model.nodes.len(), 3);
        assert!(studio.game.is_some());
        assert!(studio.log_tail(5).iter().any(|line| line.contains("created")));
        let _ = std::fs::remove_dir_all(project.root());
    }

    #[test]
    fn diagnosis_is_surfaced_in_the_log() {
        let project = scratch_project("report");
        let mut studio = Studio::new(&project);
        studio.report_run("engine build", "error: CMake failed\n", false, Some(1));
        assert!(studio.errors() >= 1);
        assert!(studio.log_tail(8).iter().any(|line| line.contains("CMake failed")));
        studio.report_run("engine build", "done\n", true, Some(0));
        assert!(studio
            .log_tail(4)
            .iter()
            .any(|line| line.contains("finished cleanly")));
        let _ = std::fs::remove_dir_all(project.root());
    }
}
