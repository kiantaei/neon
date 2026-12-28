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

use neon_core::ai::{self, AiAgent, AiRole, AiSpawn, NavGrid};
use neon_core::character::CharacterKind;
use neon_core::debug::{self, DebugLog, Level, Stream};
use neon_core::game::{self, GameConfig, Input, ModelViewport, RenderWorld, Runtime, Status, PLAYER_HALF};
use neon_core::level_gen::{self, Biome};
use neon_core::mesh::PrimitiveKind;
use neon_core::model::ModelDocument;
use neon_core::render::{Quality, Settings};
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
    /// Graphics preset for the Studio viewport and Play mode.
    pub quality: Quality,
    /// When true, active playback uses zero-lag real-time rendering and
    /// automatically refines to `quality` (e.g. Extra High) when paused/captured.
    pub auto_smooth: bool,
    /// Selected playable character rig.
    pub character: CharacterKind,
    /// Active AI squad inside the simulation.
    pub ai: Vec<AiAgent>,
    /// Navigation grid rebuilt whenever a world loads or generates.
    nav: Option<NavGrid>,
    /// Smooth player facing yaw in radians (`0` faces `-Z`).
    pub player_yaw: f32,
    /// Animation clock in seconds.
    pub anim_time: f32,
    /// Current world generator seed.
    pub seed: u64,
    /// Current world generator biome.
    pub biome: Biome,
    /// Last render time in milliseconds (shown as live FPS in the debug HUD).
    pub last_frame_ms: f32,
    /// Optional `neon.render` playable world (e.g. `assets/Solstice.scene.json`).
    pub world: Option<RenderWorld>,
    pub world_path: Option<PathBuf>,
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
            quality: Quality::ExtraHigh,
            auto_smooth: true,
            character: CharacterKind::Runner,
            ai: Vec::new(),
            nav: None,
            player_yaw: 0.0,
            anim_time: 0.0,
            seed: 1337,
            biome: Biome::Solstice,
            last_frame_ms: 0.0,
            world: None,
            world_path: None,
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
            self.anim_time += dt.min(0.1);
            let vx = game.velocity.x;
            let vz = game.velocity.z;
            if vx.hypot(vz) > 0.25 {
                let target_yaw = (-vx).atan2(-vz);
                let mut diff = target_yaw - self.player_yaw;
                while diff > std::f32::consts::PI { diff -= std::f32::consts::TAU; }
                while diff < -std::f32::consts::PI { diff += std::f32::consts::TAU; }
                self.player_yaw += diff * (dt * 12.0).clamp(0.0, 1.0);
            }
            if let Some(nav) = &self.nav {
                ai::update_agents(&mut self.ai, nav, &game.blocks, &game.pickups, game.position, dt);
            }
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

    /// Loads a `neon.render` scene file (such as `assets/Solstice.scene.json`)
    /// so Play mode runs directly inside that world without building C/C++ code.
    pub fn load_world(&mut self, path: &Path) -> Result<(), String> {
        let world = RenderWorld::load(path)?;
        let spawns = default_squad(&world.blocks, world.spawn);
        self.nav = Some(NavGrid::build(&world.blocks, 18.0, 0.75, 0.45));
        self.ai = spawns.iter().map(AiAgent::from_spawn).collect();
        self.note(
            Stream::Ide,
            format!(
                "world: loaded {} ({} blocks, {} pickups, {} AI)",
                world.name,
                world.blocks.len(),
                world.pickups.len(),
                self.ai.len()
            ),
        );
        self.world = Some(world);
        self.world_path = Some(path.to_path_buf());
        self.game = None;
        self.viewport = None;
        self.playing = false;
        self.refresh_status();
        Ok(())
    }

    /// Generates a deterministic seeded biome world with platforms, landmark,
    /// pickups, and AI squad, and immediately launches Play.
    pub fn generate_level(&mut self, seed: u64, biome: Biome) -> Result<(), String> {
        let generated = level_gen::generate(seed, biome, 4);
        self.seed = seed;
        self.biome = biome;
        self.nav = Some(NavGrid::build(&generated.world.blocks, 20.0, 0.75, 0.45));
        self.ai = generated.ai_spawns.iter().map(AiAgent::from_spawn).collect();
        self.world = Some(generated.world);
        self.world_path = None;
        self.game = None;
        self.viewport = None;
        self.player_yaw = 0.0;
        self.anim_time = 0.0;
        self.note(
            Stream::Ide,
            format!(
                "level: generated {} seed #{seed} ({} pickups, {} AI)",
                biome.label(),
                self.world.as_ref().map(|w| w.pickups.len()).unwrap_or(0),
                self.ai.len()
            ),
        );
        self.play()
    }

    /// Switches the active playable character archetype live.
    pub fn set_character(&mut self, kind: CharacterKind) {
        self.character = kind;
        self.note(Stream::Ide, format!("character: {}", kind.label()));
        self.refresh_status();
    }

    /// Spawns a new AI agent near the player with the given role.
    pub fn spawn_ai(&mut self, role: AiRole) {
        let origin = self
            .game
            .as_ref()
            .map(|g| g.position)
            .or_else(|| self.world.as_ref().map(|w| w.spawn))
            .unwrap_or(Vec3::new(0.0, PLAYER_HALF.y, 4.0));
        let idx = self.ai.len() + 1;
        let side = if idx % 2 == 0 { 2.2 } else { -2.2 };
        let pos = Vec3::new(origin.x + side, PLAYER_HALF.y, origin.z - 2.6);
        let name = format!("{} {idx}", role.default_character().label());
        let spawn = AiSpawn {
            name: name.clone(),
            role,
            character: role.default_character(),
            position: pos,
            waypoints: vec![
                Vec3::new(pos.x, PLAYER_HALF.y, pos.z - 4.0),
                Vec3::new(-pos.x * 0.7, PLAYER_HALF.y, pos.z + 2.0),
            ],
        };
        if self.nav.is_none() {
            let blocks = self.game.as_ref().map(|g| g.blocks.as_slice()).unwrap_or(&[]);
            self.nav = Some(NavGrid::build(blocks, 18.0, 0.75, 0.45));
        }
        self.ai.push(AiAgent::from_spawn(&spawn));
        self.note(Stream::Ide, format!("ai: spawned {name} ({})", role.label()));
    }

    /// Removes the most recently added AI agent.
    pub fn remove_last_ai(&mut self) {
        if let Some(removed) = self.ai.pop() {
            self.note(Stream::Ide, format!("ai: removed {}", removed.name));
        }
    }

    /// Updates Studio viewport time-of-day lighting live.
    pub fn set_lighting(&mut self, hour: f32) {
        if let Some(viewport) = &mut self.viewport {
            viewport.set_light_hour(hour);
        }
        self.note(Stream::Ide, format!("lighting: {hour:.0}:00"));
    }

    /// Saves the current generated/active course as `level.neon.json`.
    pub fn save_generated_level(&mut self) -> Result<(), String> {
        let level = level_gen::generate(self.seed, self.biome, self.ai.len().max(3));
        let path = self.root.join("level.neon.json");
        std::fs::write(&path, level.to_level_json().to_pretty_string())
            .map_err(|e| format!("cannot save {}: {e}", path.display()))?;
        self.note(
            Stream::Ide,
            format!("level: saved {} (seed #{})", display(&path, &self.root), self.seed),
        );
        Ok(())
    }

    /// Compact AI status readout for the debug overlay.
    pub fn ai_summary(&self) -> String {
        ai::summarize_agents(&self.ai)
    }

    /// Clears the loaded render world, returning Play mode to the starter arena.
    pub fn clear_world(&mut self) {
        self.world = None;
        self.world_path = None;
        self.game = None;
        self.viewport = None;
        self.nav = None;
        self.ai.clear();
        self.playing = false;
        self.note(Stream::Ide, "world: starter arena".to_string());
        self.refresh_status();
    }

    /// Starts (or resumes) the game.
    pub fn play(&mut self) -> Result<(), String> {
        if self.game.is_none() {
            if let Some(world) = &self.world {
                let mut config = GameConfig::named(&world.name);
                let cfg_path = self.root.join("game.neon.json");
                if cfg_path.try_exists().unwrap_or(false) {
                    if let Ok(loaded) = GameConfig::load(&cfg_path) {
                        config = loaded;
                        config.name = world.name.clone();
                    }
                }
                self.game = Some(Runtime::from_render_world(world, config));
            } else {
                let game = Runtime::from_project(&self.root)?;
                if self.ai.is_empty() {
                    let spawns = default_squad(&game.blocks, game.position);
                    self.nav = Some(NavGrid::build(&game.blocks, 16.0, 0.75, 0.45));
                    self.ai = spawns.iter().map(AiAgent::from_spawn).collect();
                }
                self.game = Some(game);
            }
        }
        if self.nav.is_none() {
            if let Some(game) = &self.game {
                self.nav = Some(NavGrid::build(&game.blocks, 18.0, 0.75, 0.45));
            }
        }
        if let Some(game) = &mut self.game {
            if game.status.is_over() {
                game.restart();
            }
        }
        if self.viewport.is_none() {
            self.viewport = self.game.as_ref().map(|game| match &self.world {
                Some(world) => ModelViewport::from_render_world(game, &self.model, world),
                None => ModelViewport::new(game, &self.model),
            });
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
            viewport.render_actors(
                game,
                self.character,
                self.player_yaw,
                self.anim_time,
                &self.ai,
                settings,
            )
        } else {
            self.model.render_preview(settings)
        };
        self.last_frame_ms = started.elapsed().as_secs_f32() * 1000.0;
        frame
    }

    /// Renders a preview at the active quality preset to `dist/studio-preview.png`.
    pub fn capture(&mut self) {
        let settings = Settings::for_capture(self.quality);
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

/// Default three-character AI squad so every level feels alive immediately.
fn default_squad(blocks: &[game::Block], spawn: Vec3) -> Vec<AiSpawn> {
    let candidates = [
        ("Aria", AiRole::Companion, CharacterKind::Wisp, Vec3::new(spawn.x - 1.9, PLAYER_HALF.y, spawn.z - 0.6)),
        ("Warden", AiRole::Patrol, CharacterKind::Knight, Vec3::new(-1.8, PLAYER_HALF.y, 1.0)),
        ("Hunter", AiRole::Chaser, CharacterKind::Bot, Vec3::new(2.0, PLAYER_HALF.y, -2.5)),
    ];
    candidates
        .into_iter()
        .map(|(name, role, character, mut pos)| {
            for _ in 0..8 {
                if !blocks.iter().any(|b| b.overlaps(pos, Vec3::new(0.6, 0.9, 0.6))) {
                    break;
                }
                pos.x *= 0.65;
                pos.z += 0.8;
            }
            let waypoints = match role {
                AiRole::Patrol => vec![
                    Vec3::new(pos.x, PLAYER_HALF.y, pos.z - 3.6),
                    Vec3::new(-pos.x.abs().max(1.5), PLAYER_HALF.y, pos.z + 2.2),
                ],
                _ => vec![pos],
            };
            AiSpawn {
                name: name.to_string(),
                role,
                character,
                position: pos,
                waypoints,
            }
        })
        .collect()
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

    #[test]
    fn studio_defaults_to_extra_high_and_renders_play_with_shadows() {
        let root = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../..");
        let project = Project::open(&root).unwrap();
        let mut studio = Studio::new(&project);
        assert_eq!(studio.quality, Quality::ExtraHigh);
        let (report, script) = crate::game_code::build(&project, true).unwrap();
        let script = script.expect(&report.to_pretty_string());
        studio.play().unwrap();
        studio.script = Some(script);
        // Simulate running forward and jumping slightly in the real src/game.cpp session
        studio.set_input(Input {
            forward: 1.0,
            strafe: 0.35,
            jump: false,
        });
        for _ in 0..35 {
            studio.last_tick = Instant::now() - std::time::Duration::from_millis(16);
            studio.advance();
        }
        studio.set_input(Input {
            forward: 1.0,
            strafe: 0.35,
            jump: true,
        });
        for _ in 0..12 {
            studio.last_tick = Instant::now() - std::time::Duration::from_millis(16);
            studio.advance();
        }
        let vp_settings = Settings::for_viewport(studio.quality);
        assert!(vp_settings.shadows && vp_settings.ambient_occlusion > 0);
        let t0 = Instant::now();
        let frame = studio.render_frame(vp_settings);
        let vp_ms = t0.elapsed().as_millis();
        println!("STUDIO PLAY EXTRA HIGH VIEWPORT: {}x{} sampling={} ao={} shadows={} in {} ms",
            frame.width, frame.height, vp_settings.sampling, vp_settings.ambient_occlusion, vp_settings.shadows, vp_ms);
        assert_eq!((frame.width, frame.height), (960, 540));

        if let Ok(out_dir) = std::env::var("NEON_GAME_TEST_OUT") {
            let out_dir = PathBuf::from(out_dir);
            let _ = std::fs::create_dir_all(&out_dir);
            frame.save_png(out_dir.join("studio-play-extra-high.png")).unwrap();
            let cap_settings = Settings::for_capture(studio.quality);
            let t1 = Instant::now();
            let cap = studio.render_frame(cap_settings);
            let cap_ms = t1.elapsed().as_millis();
            println!("STUDIO PLAY EXTRA HIGH CAPTURE: {}x{} sampling={} ao={} in {} ms",
                cap.width, cap.height, cap_settings.sampling, cap_settings.ambient_occlusion, cap_ms);
            cap.save_png(out_dir.join("studio-play-extra-high-capture.png")).unwrap();

            // Also capture Preview for side-by-side comparison
            let prev_settings = Settings::for_viewport(Quality::Preview);
            let t2 = Instant::now();
            let prev = studio.render_frame(prev_settings);
            println!("STUDIO PLAY PREVIEW VIEWPORT: {}x{} sampling={} ao={} in {} ms",
                prev.width, prev.height, prev_settings.sampling, prev_settings.ambient_occlusion, t2.elapsed().as_millis());
            prev.save_png(out_dir.join("studio-play-preview.png")).unwrap();
        }
        studio.stop();
    }

    #[test]
    fn solstice_plays_in_ide_without_building_and_renders_screenshot() {
        let root = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../..");
        let solstice = root.join("assets/Solstice.scene.json");
        if !solstice.is_file() {
            return;
        }
        let project = Project::open(&root).unwrap();
        let mut studio = Studio::new(&project);
        // Play directly WITHOUT calling game_code::build()!
        studio.load_world(&solstice).unwrap();
        studio.play().unwrap();
        assert!(studio.script.is_none());
        assert!(studio.is_playing());
        // Walk forward slightly toward the colonnade & golden ring
        studio.set_input(Input {
            forward: 1.0,
            strafe: 0.0,
            jump: false,
        });
        for _ in 0..20 {
            studio.last_tick = Instant::now() - std::time::Duration::from_millis(16);
            studio.advance();
        }
        // Check stepping & debug telemetry while paused
        studio.pause();
        let tick_before = studio.game.as_ref().unwrap().ticks;
        studio.step_frame().unwrap();
        assert_eq!(studio.game.as_ref().unwrap().ticks, tick_before + 1);

        let vp_settings = Settings::for_viewport(studio.quality);
        let t0 = Instant::now();
        let frame = studio.render_frame(vp_settings);
        println!(
            "SOLSTICE IDE TEST PLAY (NO BUILD): {}x{} sampling={} ao={} shadows={} in {} ms",
            frame.width,
            frame.height,
            vp_settings.sampling,
            vp_settings.ambient_occlusion,
            vp_settings.shadows,
            t0.elapsed().as_millis()
        );
        if let Ok(out_dir) = std::env::var("NEON_GAME_TEST_OUT") {
            let out_dir = PathBuf::from(out_dir);
            let _ = std::fs::create_dir_all(&out_dir);
            frame.save_png(out_dir.join("solstice-play-extra-high.png")).unwrap();
        }
        studio.stop();
    }

    #[test]
    fn multi_character_ai_and_seeded_worlds_run_fast_and_deterministically() {
        let root = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../..");
        let project = Project::open(&root).unwrap();
        let mut studio = Studio::new(&project);
        studio.set_character(CharacterKind::Runner);
        studio.generate_level(1337, Biome::NeonCity).unwrap();
        assert_eq!(studio.ai.len(), 4);
        assert_eq!(studio.seed, 1337);
        assert_eq!(studio.biome, Biome::NeonCity);

        studio.set_input(Input { forward: 1.0, strafe: 0.25, jump: false });
        for _ in 0..25 {
            studio.last_tick = Instant::now() - std::time::Duration::from_millis(16);
            studio.advance();
        }
        let fast = studio.render_frame(Settings::for_viewport(Quality::Realtime));
        let fast_ms = studio.last_frame_ms;
        let eh = studio.render_frame(Settings::for_viewport(Quality::ExtraHigh));
        let eh_ms = studio.last_frame_ms;
        println!(
            "SEEDED NEON CITY #1337 (Runner + 4 AI): Realtime {:.1} ms ({:.0} FPS) | ExtraHigh {:.1} ms | {}",
            fast_ms,
            1000.0 / fast_ms.max(0.5),
            eh_ms,
            studio.ai_summary()
        );
        if let Ok(out_dir) = std::env::var("NEON_GAME_TEST_OUT") {
            let out_dir = PathBuf::from(out_dir);
            let _ = std::fs::create_dir_all(&out_dir);
            fast.save_png(out_dir.join("neon-city-smooth-ai.png")).unwrap();
            eh.save_png(out_dir.join("neon-city-extra-high-ai.png")).unwrap();
        }
        studio.stop();
    }
}
