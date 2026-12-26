//! The IDE entity: state, layout, input handling and command dispatch.
//!
//! Everything the C++ compiler needs (building, testing, validating, rendering)
//! is delegated to the real `neon` CLI through streaming jobs, so no engine
//! logic is duplicated in Rust. The IDE owns three surfaces:
//!
//! * a GPU-painted **code editor** with syntax highlighting,
//! * a GPU-painted **3D viewport** that projects the scene on the CPU and paints
//!   shaded polygons through GPUI,
//! * an **MCP panel** exposing the same tool surface AI agents get.

use std::cell::Cell;
use std::collections::HashSet;
use std::path::{Path, PathBuf};
use std::rc::Rc;
use std::time::{Duration, Instant};

use gpui::prelude::*;
use gpui::{
    canvas, div, font, px, rgb, AnyElement, ClickEvent, Context, Div, FocusHandle,
    IntoElement, KeyDownEvent, MouseButton, MouseDownEvent, MouseMoveEvent,
    MouseUpEvent, ParentElement, Point, Pixels, Render, ScrollDelta, ScrollEvent,
    SharedString, StatefulInteractiveElement, Styled, TextRun, Window,
};
use neon_core::buffer::{Cursor, TextBuffer};
use neon_core::commands::{self, Command};
use neon_core::highlight::{Highlighter, Language, Token, TokenKind};
use neon_core::json::Json;
use neon_core::mcp::McpServer;
use neon_core::process::{self, Job, LogLine, Stream};
use neon_core::project::{FileEntry, Project};
use neon_core::scene::{Scene, Transform};
use neon_core::theme::{Metrics, Theme, MONO_FAMILY};
use neon_core::mesh::PrimitiveKind;
use neon_core::viewport::Camera;
use neon_core::VERSION;

use crate::panels::code::{self as code_panel, CodePaint, CodeRow};
use crate::studio::Studio;
use crate::panels::viewport::{self as viewport_panel, ViewportPaint};

/// The center pane currently shown.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Pane {
    /// Source code editor.
    Code,
    /// 3D scene viewport.
    Viewport,
    /// MCP tooling panel.
    Mcp,
    /// Studio: modelling, play mode and the debug log.
    Studio,
}

/// Everything a click (or key) can trigger.
#[derive(Clone, Copy, Debug, PartialEq)]
enum Action {
    ToggleRenderQuality,
    Command(&'static str),
    SelectTab(usize),
    CloseTab(usize),
    ToggleDir(usize),
    OpenEntry(usize),
    SelectEntity(usize),
    SelectTool(usize),
    PalettePick(usize),
    SetPane(Pane),
    NudgePosition { axis: usize, delta: f32 },
    NudgeScale { axis: usize, delta: f32 },
    /// Adds a primitive kind (indexed by `PrimitiveKind::ALL`) to the model.
    StudioPrimitive(usize),
    /// Selects a model node by index.
    StudioSelect(usize),
}

/// One open editor tab.
pub struct Tab {
    /// File backing the tab, when it has been saved at least once.
    pub path: Option<PathBuf>,
    /// Label shown in the tab strip.
    pub name: String,
    /// Editable text.
    pub buffer: TextBuffer,
    /// Detected language.
    pub language: Language,
    /// Cached highlights per line.
    pub highlights: Vec<Vec<Token>>,
}

impl Tab {
    fn from_path(path: &Path) -> std::io::Result<Self> {
        let buffer = TextBuffer::load(path)?;
        let language = Language::from_path(path);
        let mut tab = Self {
            path: Some(path.to_path_buf()),
            name: path
                .file_name()
                .map(|name| name.to_string_lossy().into_owned())
                .unwrap_or_else(|| "untitled".to_string()),
            buffer,
            language,
            highlights: Vec::new(),
        };
        tab.rehighlight();
        Ok(tab)
    }

    fn rehighlight(&mut self) {
        let mut highlighter = Highlighter::new(self.language);
        self.highlights = highlighter.document(self.buffer.lines());
    }
}

/// A prepared multi-command job (configure then build, for example).
struct JobPlan {
    label: String,
    commands: Vec<(PathBuf, Vec<String>)>,
    index: usize,
    current: Option<Job>,
    finished: bool,
    started: Instant,
}

impl JobPlan {
    fn new(label: String, commands: Vec<(PathBuf, Vec<String>)>) -> Self {
        Self {
            label,
            commands,
            index: 0,
            current: None,
            finished: false,
            started: Instant::now(),
        }
    }
}

/// Command palette state.
struct Palette {
    query: String,
    selected: usize,
}

/// The IDE.
pub struct NeonIde {
    extra_high: bool,
    project: Project,
    cli: Option<PathBuf>,
    engine_version: String,
    theme: Theme,
    metrics: Metrics,
    light_theme: bool,

    files: Vec<FileEntry>,
    expanded: HashSet<String>,
    sidebar_scroll: usize,
    sidebar_visible: bool,

    tabs: Vec<Tab>,
    active_tab: Option<usize>,
    pane: Pane,

    scene: Option<Scene>,
    scene_path: Option<PathBuf>,
    scene_modified: Option<std::time::SystemTime>,
    selected_entity: Option<usize>,

    console: Vec<LogLine>,
    console_scroll: usize,
    console_visible: bool,
    plan: Option<JobPlan>,
    pending_palette_command: Option<&'static str>,

    status: String,
    palette: Option<Palette>,

    camera: Camera,
    playing: bool,
    dragging: Option<Dragging>,

    studio: Studio,

    mcp_tools: Vec<(String, String)>,
    mcp_recent: Vec<String>,
    server: McpServer,

    code_bounds: Rc<Cell<[f32; 4]>>,
    viewport_bounds: Rc<Cell<[f32; 4]>>,
    focus: FocusHandle,
    focused_once: bool,
}

#[derive(Clone, Copy)]
struct Dragging {
    last: Point<Pixels>,
    travelled: f32,
    orbit: bool,
}

/// Character advance of JetBrains Mono at size 1, used for click mapping.
const MONO_ADVANCE: f32 = 0.6009;
/// Maximum console lines kept in memory.
const CONSOLE_LIMIT: usize = 3000;

impl NeonIde {
    /// Builds the IDE for `project`.
    pub fn new(project: Project, cli: Option<PathBuf>, light: bool, cx: &mut Context<Self>) -> Self {
        let theme = if light {
            Theme::neon_light()
        } else {
            Theme::neon_dark()
        };
        let metrics = Metrics::default();
        let cli = project.find_cli(cli.as_deref());
        let engine_version = probe_engine(cli.as_deref(), project.root());

        let files = project.tree();
        let mut expanded: HashSet<String> = HashSet::new();
        for entry in &files {
            if entry.is_dir && entry.depth == 0 {
                expanded.insert(entry.relative.clone());
            }
        }

        // Open a useful file straight away.
        let mut tabs = Vec::new();
        let mut active_tab = None;
        let mut candidates = Vec::new();
        candidates.push(project.root().join("README.md"));
        candidates.extend(project.sources().into_iter().take(3));
        for candidate in candidates {
            if candidate.is_file() {
                if let Ok(tab) = Tab::from_path(&candidate) {
                    tabs.push(tab);
                    active_tab = Some(tabs.len() - 1);
                    break;
                }
            }
        }

        // Load the first scene so the viewport is useful immediately.
        let mut scene = None;
        let mut scene_path = None;
        let mut scene_modified = None;
        let mut preferred = project.scenes();
        preferred.sort_by_key(|path| {
            let text = path.display().to_string();
            (
                !text.contains("Showcase") && !text.contains("Main"),
                text,
            )
        });
        for candidate in preferred {
            if let Ok(loaded) = Scene::load(&candidate) {
                scene_modified = Project::modified(&candidate);
                scene = Some(loaded);
                scene_path = Some(candidate);
                break;
            }
        }

        let mcp_tools = McpServer::tool_definitions()
            .iter()
            .filter_map(|tool| {
                Some((
                    tool.get("name")?.as_str()?.to_string(),
                    tool.get("description")?.as_str()?.to_string(),
                ))
            })
            .collect::<Vec<_>>();
        let server = McpServer::with_cli(project.clone(), cli.clone());
        let studio = Studio::new(&project);

        let mut this = Self {
            project,
            cli,
            engine_version,
            theme,
            metrics,
            light_theme: light,
            files,
            expanded,
            sidebar_scroll: 0,
            sidebar_visible: true,
            tabs,
            active_tab,
            pane: Pane::Code,
            scene,
            scene_path,
            scene_modified,
            selected_entity: None,
            console: Vec::new(),
            console_scroll: 0,
            console_visible: true,
            plan: None,
            pending_palette_command: None,
            status: "Ready".to_string(),
            palette: None,
            camera: Camera::default(),
            playing: false,
            extra_high: true,
            dragging: None,
            studio,
            mcp_tools,
            mcp_recent: Vec::new(),
            server,
            code_bounds: Rc::new(Cell::new([0.0; 4])),
            viewport_bounds: Rc::new(Cell::new([0.0; 4])),
            focus: cx.focus_handle(),
            focused_once: false,
        };

        this.log_boot();
        this.frame_all();
        this.start_heartbeat(cx);
        this
    }

    fn log_boot(&mut self) {
        let version = self.engine_version.clone();
        self.push_line(Stream::Stdout, format!("NEON IDE {VERSION} · {}", self.project.name()));
        self.push_line(Stream::Stdout, format!("project  {}", self.project.root().display()));
        self.push_line(Stream::Stdout, format!("engine   {version}"));
        match &self.cli {
            Some(cli) => self.push_line(Stream::Stdout, format!("cli      {}", cli.display())),
            None => self.push_line(
                Stream::Stderr,
                "cli      not found — build it with `cmake --build --preset release`".to_string(),
            ),
        }
        if let Some(scene) = &self.scene {
            self.push_line(
                Stream::Stdout,
                format!("scene    {} ({} entities)", scene.name, scene.entities.len()),
            );
        }
        self.push_line(
            Stream::Stdout,
            "hint     Ctrl+P commands · Ctrl+B build · Ctrl+T tests · F5 play".to_string(),
        );
    }

    fn start_heartbeat(&mut self, cx: &mut Context<Self>) {
        let executor = cx.background_executor().clone();
        cx.spawn(async move |this, cx| {
            let mut interval = Duration::from_millis(150);
            loop {
                executor.timer(interval).await;
                let result = this.update(cx, |ide, cx| {
                    if ide.tick() {
                        cx.notify();
                    }
                    if ide.studio.is_playing() {
                        Duration::from_millis(33)
                    } else {
                        Duration::from_millis(150)
                    }
                });
                let Ok(next) = result else {
                    break;
                };
                interval = next;
            }
        })
        .detach();
    }

    // -- background work --------------------------------------------------

    /// Advances running jobs and reloads scenes changed by an agent.
    fn tick(&mut self) -> bool {
        let mut changed = self.studio.is_playing();
        if let Some(mut plan) = self.plan.take() {
            if let Some(job) = plan.current.as_ref() {
                let lines = job.drain();
                let finished = !job.is_running();
                changed |= finished || !lines.is_empty();
                let code = job.exit_code();
                for line in lines {
                    self.push_line(line.stream, line.text);
                }
                if finished {
                    let exit = code.unwrap_or(-1);
                    self.push_line(
                        if exit == 0 { Stream::Stdout } else { Stream::Stderr },
                        format!("[{}] finished with exit code {exit}", plan.label),
                    );
                    plan.current = None;
                    plan.index += 1;
                }
            }

            if plan.current.is_none() && plan.index < plan.commands.len() {
                changed = true;
                let (program, args) = plan.commands[plan.index].clone();
                match Job::spawn(&program, &args, self.project.root()) {
                    Ok(job) => {
                        self.push_line(
                            Stream::Stdout,
                            format!("$ {}", process::command_line(&program, &args)),
                        );
                        plan.current = Some(job);
                    }
                    Err(error) => {
                        self.push_line(
                            Stream::Stderr,
                            format!("could not start {}: {error}", program.display()),
                        );
                        plan.index += 1;
                    }
                }
            }

            if plan.current.is_none() && plan.index >= plan.commands.len() {
                changed = true;
                plan.finished = true;
                let elapsed = plan.started.elapsed();
                self.status = format!("{} finished in {} ms", plan.label, elapsed.as_millis());
            }

            if !plan.finished {
                self.plan = Some(plan);
            }
        }

        self.studio.advance();
        let previous = self.scene_modified;
        self.reload_scene_if_changed();
        changed || previous != self.scene_modified
    }

    fn reload_scene_if_changed(&mut self) {
        let Some(path) = self.scene_path.clone() else {
            return;
        };
        let modified = Project::modified(&path);
        if modified.is_some() && modified != self.scene_modified {
            let previous = self.scene.as_ref().map(|scene| scene.entities.len());
            match Scene::load(&path) {
                Ok(scene) => {
                    if previous != Some(scene.entities.len()) || self.scene.is_none() {
                        self.push_line(
                            Stream::Stdout,
                            format!(
                                "scene    reloaded {} · {} entities",
                                self.project.relative(&path),
                                scene.entities.len()
                            ),
                        );
                    }
                    self.scene = Some(scene);
                    self.scene_modified = modified;
                    if let Some(selected) = self.selected_entity {
                        if selected >= self.scene.as_ref().map(|scene| scene.entities.len()).unwrap_or(0) {
                            self.selected_entity = None;
                        }
                    }
                }
                Err(error) => {
                    self.push_line(Stream::Stderr, format!("scene reload failed: {error}"));
                    self.scene_modified = modified;
                }
            }
        }
    }

    fn start_plan(&mut self, label: &str, commands: Vec<(PathBuf, Vec<String>)>, cx: &mut Context<Self>) {
        if self.plan.as_ref().map(|plan| !plan.finished).unwrap_or(false) {
            self.push_line(Stream::Stderr, "a job is already running (Ctrl+. to stop)".to_string());
            return;
        }
        if commands.is_empty() {
            return;
        }
        self.plan = Some(JobPlan::new(label.to_string(), commands));
        self.status = format!("{label} started");
        self.console_visible = true;
        self.console_scroll = 0;
        self.push_line(Stream::Stdout, format!("=== {label} ==="));
        cx.notify();
    }

    fn stop_job(&mut self) {
        if let Some(plan) = self.plan.as_mut() {
            if let Some(job) = plan.current.as_ref() {
                job.kill();
            }
            plan.current = None;
            plan.finished = true;
            self.push_line(Stream::Stderr, "job stopped by user".to_string());
        }
        self.status = "Stopped".to_string();
    }

    // -- console ----------------------------------------------------------

    fn push_line(&mut self, stream: Stream, text: String) {
        self.console.push(LogLine { stream, text });
        if self.console.len() > CONSOLE_LIMIT {
            let drop = self.console.len() - CONSOLE_LIMIT;
            self.console.drain(0..drop);
        }
    }

    // -- scene ------------------------------------------------------------

    fn frame_all(&mut self) {
        if let Some(scene) = &self.scene {
            if let Some((minimum, maximum)) = scene.position_bounds() {
                self.camera.frame(
                    neon_core::viewport::Vec3::new(minimum[0] - 4.0, minimum[1], minimum[2] - 4.0),
                    neon_core::viewport::Vec3::new(maximum[0] + 4.0, maximum[1] + 3.0, maximum[2] + 4.0),
                );
                return;
            }
        }
        self.camera = Camera::default();
    }

    fn save_scene(&mut self) {
        let Some(scene) = self.scene.as_ref() else {
            self.push_line(Stream::Stderr, "no scene to save".to_string());
            return;
        };
        let path = match self.scene_path.clone() {
            Some(path) => path,
            None => self.project.default_scene_path(),
        };
        match scene.save_atomic(&path) {
            Ok(()) => {
                self.scene_modified = Project::modified(&path);
                self.scene_path = Some(path.clone());
                self.status = format!("scene saved · {}", self.project.relative(&path));
            }
            Err(error) => {
                self.push_line(Stream::Stderr, format!("could not save scene: {error}"));
            }
        }
    }

    fn new_scene(&mut self) {
        let path = self.project.default_scene_path();
        if self.project.resolve(&path).is_err() {
            self.push_line(Stream::Stderr, "refusing to write outside the project".to_string());
            return;
        }
        let scene = Scene::new("NewScene");
        match scene.save_atomic(&path) {
            Ok(()) => {
                self.push_line(
                    Stream::Stdout,
                    format!("scene    created {}", self.project.relative(&path)),
                );
                self.scene = Some(scene);
                self.scene_path = Some(path.clone());
                self.scene_modified = Project::modified(&path);
                self.selected_entity = None;
                self.pane = Pane::Viewport;
                self.files = self.project.tree();
                self.status = "New scene created".to_string();
            }
            Err(error) => self.push_line(Stream::Stderr, format!("could not create scene: {error}")),
        }
    }

    fn add_entity(&mut self) {
        let Some(scene) = self.scene.as_mut() else {
            self.push_line(Stream::Stderr, "open a scene first (Ctrl+N creates one)".to_string());
            return;
        };
        let mut index = scene.entities.len() + 1;
        let name = loop {
            let candidate = format!("Entity{index}");
            if !scene.entities.iter().any(|entity| entity.name == candidate) {
                break candidate;
            }
            index += 1;
        };
        let focus = self.camera.target;

        let handle = scene.add_entity(
            name,
            Transform::from_position([focus.x, focus.y.max(0.0), focus.z]),
        );
        if let Some(scene) = self.scene.as_ref() {
            self.selected_entity = scene.index_of(&handle);
        }
        self.save_scene();
        self.pane = Pane::Viewport;
    }

    fn delete_entity(&mut self) {
        let (Some(scene), Some(index)) = (self.scene.as_mut(), self.selected_entity) else {
            return;
        };
        if index < scene.entities.len() {
            let removed = scene.entities.remove(index);
            self.selected_entity = if scene.entities.is_empty() {
                None
            } else {
                Some(index.min(scene.entities.len() - 1))
            };
            self.push_line(Stream::Stdout, format!("scene    removed {}", removed.name));
            self.save_scene();
        }
    }

    fn nudge(&mut self, axis: usize, delta: f32, scale: bool) {
        let (Some(scene), Some(index)) = (self.scene.as_mut(), self.selected_entity) else {
            return;
        };
        let Some(entity) = scene.entities.get_mut(index) else {
            return;
        };
        if axis >= 3 {
            return;
        }
        if scale {
            entity.transform.scale[axis] = (entity.transform.scale[axis] + delta).clamp(0.05, 512.0);
        } else {
            entity.transform.position[axis] += delta;
        }
        self.save_scene();
    }

    // -- files ------------------------------------------------------------

    fn open_entry(&mut self, index: usize, cx: &mut Context<Self>) {
        let Some(entry) = self.files.get(index).cloned() else {
            return;
        };
        if entry.is_dir {
            if !self.expanded.remove(&entry.relative) {
                self.expanded.insert(entry.relative.clone());
            }
            cx.notify();
            return;
        }
        self.open_path(&entry.path, cx);
    }

    fn open_path(&mut self, path: &Path, cx: &mut Context<Self>) {
        if let Some(existing) = self.tabs.iter().position(|tab| tab.path.as_deref() == Some(path)) {
            self.active_tab = Some(existing);
            self.pane = Pane::Code;
            cx.notify();
            return;
        }
        match Tab::from_path(path) {
            Ok(tab) => {
                self.push_line(
                    Stream::Stdout,
                    format!("open     {}", self.project.relative(path)),
                );
                self.tabs.push(tab);
                self.active_tab = Some(self.tabs.len() - 1);
                self.pane = Pane::Code;
            }
            Err(error) => {
                self.push_line(Stream::Stderr, format!("cannot open {}: {error}", path.display()));
            }
        }
        cx.notify();
    }

    fn save_active(&mut self) {
        let Some(index) = self.active_tab else {
            return;
        };
        let Some(tab) = self.tabs.get_mut(index) else {
            return;
        };
        let name = tab.name.clone();
        let path = tab.path.clone();
        match tab.buffer.save(path.as_deref()) {
            Ok(()) => {
                self.status = format!("saved {name}");
                self.push_line(Stream::Stdout, format!("save     {name}"));
            }
            Err(error) => {
                self.push_line(Stream::Stderr, format!("cannot save {name}: {error}"));
            }
        }
    }

    fn save_all(&mut self) {
        let mut saved = 0;
        for tab in self.tabs.iter_mut() {
            if tab.buffer.is_dirty() && tab.buffer.save(tab.path.as_deref()).is_ok() {
                saved += 1;
            }
        }
        self.status = format!("saved {saved} file(s)");
    }

    fn reload_active(&mut self) {
        let Some(index) = self.active_tab else {
            return;
        };
        let Some(path) = self.tabs.get(index).and_then(|tab| tab.path.clone()) else {
            return;
        };
        match Tab::from_path(&path) {
            Ok(tab) => {
                self.tabs[index] = tab;
                self.status = "reloaded from disk".to_string();
            }
            Err(error) => self.push_line(Stream::Stderr, format!("reload failed: {error}")),
        }
    }

    fn close_tab(&mut self, index: usize) {
        if index >= self.tabs.len() {
            return;
        }
        self.tabs.remove(index);
        self.active_tab = match self.active_tab {
            Some(active) if active >= self.tabs.len() => self.tabs.len().checked_sub(1),
            Some(active) if active > index => Some(active - 1),
            other => other.filter(|_| !self.tabs.is_empty()),
        };
    }

    // -- commands ---------------------------------------------------------

    fn dispatch(&mut self, action: Action, window: &mut Window, cx: &mut Context<Self>) {
        match action {
            Action::Command(id) => self.run_command(id, window, cx),
            Action::ToggleRenderQuality => {
                self.extra_high = !self.extra_high;
                self.status = if self.extra_high {
                    "PNG · Extra High · 1920 × 1080 · 16 samples · 4 shadow rays".into()
                } else {
                    "PNG · Preview · 1280 × 720 · 4 samples".into()
                };
            }
            Action::SelectTab(index) => {
                self.active_tab = Some(index);
                self.pane = Pane::Code;
            }
            Action::CloseTab(index) => self.close_tab(index),
            Action::ToggleDir(index) => self.open_entry(index, cx),
            Action::OpenEntry(index) => self.open_entry(index, cx),
            Action::SelectEntity(index) => {
                self.selected_entity = Some(index);
                self.pane = Pane::Viewport;
            }
            Action::SelectTool(index) => self.run_mcp_tool(index),
            Action::PalettePick(index) => self.pick_palette(index, window, cx),
            Action::SetPane(pane) => self.pane = pane,
            Action::StudioPrimitive(index) => {
                if let Some(kind) = PrimitiveKind::ALL.get(index) {
                    self.studio.add_primitive(*kind);
                    self.pane = Pane::Studio;
                }
            }
            Action::StudioSelect(index) => {
                self.studio.select(index);
                self.pane = Pane::Studio;
            }
            Action::NudgePosition { axis, delta } => self.nudge(axis, delta, false),
            Action::NudgeScale { axis, delta } => self.nudge(axis, delta, true),
        }
        cx.notify();
    }

    fn run_command(&mut self, id: &str, _window: &mut Window, cx: &mut Context<Self>) {
        match id {
            "file.save" => self.save_active(),
            "file.save_all" => self.save_all(),
            "file.reload" => self.reload_active(),
            "file.open" => self.open_palette(),
            "project.build" => self.build_engine(cx),
            "project.build_tools" => self.build_tools(cx),
            "project.test" => self.run_tests(cx),
            "project.doctor" => self.run_doctor(cx),
            "project.stop" => self.stop_job(),
            "scene.new" => self.new_scene(),
            "scene.open" => self.open_scene_from_selection(cx),
            "scene.validate" => self.validate_scene(cx),
            "scene.add_entity" => self.add_entity(),
            "scene.delete_entity" => self.delete_entity(),
            "scene.frame_all" => self.frame_all(),
            "scene.render" => self.render_scene(cx),
            "game.play" => {
                self.playing = !self.playing;
                self.pane = Pane::Viewport;
                self.status = if self.playing {
                    "Play mode: WASD to fly, F5 to pause".to_string()
                } else {
                    "Play mode paused".to_string()
                };
            }
            "view.editor" => self.pane = Pane::Code,
            "view.viewport" => self.pane = Pane::Viewport,
            "view.mcp" => self.pane = Pane::Mcp,
            "view.studio" => self.pane = Pane::Studio,
            "studio.play" => {
                self.pane = Pane::Studio;
                if self.studio.is_playing() {
                    self.studio.pause();
                } else {
                    self.studio.play();
                }
                self.status = self.studio.status.clone();
            }
            "studio.stop" => {
                self.studio.stop();
                self.status = "studio: stopped".to_string();
            }
            "studio.restart" => {
                self.studio.restart();
                self.pane = Pane::Studio;
            }
            "studio.game_new" => {
                self.studio.new_game("Neon Game");
                self.pane = Pane::Studio;
                self.status = self.studio.status.clone();
            }
            "studio.capture" => {
                self.studio.capture();
                self.pane = Pane::Studio;
                self.status = self.studio.status.clone();
            }
            "studio.export" => {
                self.studio.export_model();
                self.status = self.studio.status.clone();
            }
            "studio.model_save" => {
                self.studio.save_model();
                self.status = self.studio.status.clone();
            }
            "studio.capture_frame" => {
                self.studio.capture();
                self.push_line(
                    Stream::Stdout,
                    "capture   → dist/studio-preview.png (1280x720)".to_string(),
                );
            }
            "view.console" => self.console_visible = !self.console_visible,
            "view.sidebar" => self.sidebar_visible = !self.sidebar_visible,
            "view.palette" => self.open_palette(),
            "view.theme" => {
                self.light_theme = !self.light_theme;
                self.theme = if self.light_theme {
                    Theme::neon_light()
                } else {
                    Theme::neon_dark()
                };
            }
            "mcp.start" => {
                self.pane = Pane::Mcp;
                self.status = "MCP tool surface ready".to_string();
            }
            "mcp.stop" => {
                self.mcp_recent.clear();
                self.status = "MCP activity cleared".to_string();
            }
            "mcp.config" => self.write_agent_config(),
            "help.docs" => {
                let docs = self.project.root().join("docs").join("EDITOR.md");
                if docs.is_file() {
                    self.open_path(&docs, cx);
                } else {
                    self.push_line(Stream::Stderr, "docs/EDITOR.md is not present".to_string());
                }
            }
            other => {
                self.push_line(Stream::Stderr, format!("unknown command '{other}'"));
            }
        }
    }

    fn open_palette(&mut self) {
        self.palette = Some(Palette {
            query: String::new(),
            selected: 0,
        });
    }

    fn palette_results(&self) -> Vec<&'static Command> {
        let query = self
            .palette
            .as_ref()
            .map(|palette| palette.query.as_str())
            .unwrap_or("");
        commands::search(commands::COMMANDS, query)
            .into_iter()
            .take(10)
            .collect()
    }

    fn pick_palette(&mut self, index: usize, window: &mut Window, cx: &mut Context<Self>) {
        let results = self.palette_results();
        let Some(command) = results.get(index) else {
            return;
        };
        let id = command.id;
        self.palette = None;
        self.run_command(id, window, cx);
    }

    fn palette_key(&mut self, key: &str) -> bool {
        let count = self.palette_results().len();
        let selected = self
            .palette
            .as_ref()
            .map(|palette| palette.selected)
            .unwrap_or(0);
        match key {
            "escape" => {
                self.palette = None;
                true
            }
            "enter" => {
                if let Some(command) = self.palette_results().get(selected) {
                    self.pending_palette_command = Some(command.id);
                }
                self.palette = None;
                true
            }
            "up" => {
                if let Some(palette) = self.palette.as_mut() {
                    palette.selected = selected.saturating_sub(1);
                }
                true
            }
            "down" => {
                if let Some(palette) = self.palette.as_mut() {
                    palette.selected = (selected + 1).min(count.saturating_sub(1));
                }
                true
            }
            "backspace" => {
                if let Some(palette) = self.palette.as_mut() {
                    palette.query.pop();
                    palette.selected = 0;
                }
                true
            }
            _ => false,
        }
    }

    // -- MCP ---------------------------------------------------------------

    fn run_mcp_tool(&mut self, index: usize) {
        let Some((name, _)) = self.mcp_tools.get(index).cloned() else {
            return;
        };
        const ALLOWED: &[&str] = &[
            "engine_version",
            "doctor",
            "project_info",
            "project_files",
            "scene_list",
            "scene_current",
            "scene_inspect",
            "assets_list",
        ];
        if !ALLOWED.contains(&name.as_str()) {
            self.push_line(
                Stream::Stderr,
                format!("tool {name} needs arguments — call it from an agent or the CLI"),
            );
            return;
        }
        let arguments = if name == "scene_inspect" {
            match self.scene_path.as_ref() {
                Some(path) => Json::obj([("path", Json::from(self.project.relative(path)))]),
                None => {
                    self.push_line(Stream::Stderr, "no scene open".to_string());
                    return;
                }
            }
        } else {
            Json::object()
        };
        let outcome = self.server.call_tool(&name, &arguments);
        self.mcp_recent.insert(0, name.clone());
        self.mcp_recent.truncate(12);
        self.push_line(Stream::Stdout, format!("mcp      {name}"));
        for line in outcome.text().lines().take(40) {
            self.push_line(Stream::Stdout, format!("         {line}"));
        }
        self.console_visible = true;
        self.console_scroll = 0;
    }

    /// Writes an `.mcp.json` so agents can attach to this project.
    fn write_agent_config(&mut self) {
        let Some(cli) = self.mcp_binary() else {
            self.push_line(
                Stream::Stderr,
                "neon-mcp not found next to neon-editor; build it with cargo".to_string(),
            );
            return;
        };
        let config = Json::obj([(
            "mcpServers",
            Json::obj([(
                "neon",
                Json::obj([
                    ("command", Json::from(cli.display().to_string())),
                    (
                        "args",
                        Json::Array(vec![
                            Json::from("--project"),
                            Json::from(self.project.root().display().to_string()),
                        ]),
                    ),
                    (
                        "description",
                        Json::from("NEON engine tools: scenes, builds, tests, assets"),
                    ),
                ]),
            )]),
        )]);
        let path = self.project.root().join(".mcp.json");
        match std::fs::write(&path, config.to_pretty_string()) {
            Ok(()) => {
                self.push_line(Stream::Stdout, format!("agents   wrote {}", path.display()));
                self.push_line(
                    Stream::Stdout,
                    "         Claude Code / Codex / Cursor can now attach to this project".to_string(),
                );
                self.status = ".mcp.json written".to_string();
                self.console_visible = true;
            }
            Err(error) => self.push_line(Stream::Stderr, format!("could not write .mcp.json: {error}")),
        }
    }

    fn mcp_binary(&self) -> Option<PathBuf> {
        let name = if cfg!(windows) { "neon-mcp.exe" } else { "neon-mcp" };
        if let Ok(executable) = std::env::current_exe() {
            if let Some(directory) = executable.parent() {
                let candidate = directory.join(name);
                if candidate.is_file() {
                    return Some(candidate);
                }
            }
        }
        std::env::var_os("NEON_MCP")
            .map(PathBuf::from)
            .filter(|path| path.is_file())
    }

    // -- engine jobs -------------------------------------------------------

    fn build_engine(&mut self, cx: &mut Context<Self>) {
        let Some(cmake) = which("cmake") else {
            self.push_line(Stream::Stderr, "cmake was not found on PATH".to_string());
            return;
        };
        let configure = (
            cmake.clone(),
            vec![
                "--preset".to_string(),
                "release".to_string(),
                "-DNEON_BUILD_TESTS=ON".to_string(),
            ],
        );
        let build = (
            cmake,
            vec![
                "--build".to_string(),
                "--preset".to_string(),
                "release".to_string(),
                "--parallel".to_string(),
            ],
        );
        self.start_plan("cmake release build", vec![configure, build], cx);
    }

    fn build_tools(&mut self, cx: &mut Context<Self>) {
        let Some(cargo) = which("cargo") else {
            self.push_line(Stream::Stderr, "cargo was not found on PATH".to_string());
            return;
        };
        self.start_plan(
            "cargo build",
            vec![(
                cargo,
                vec![
                    "build".to_string(),
                    "--release".to_string(),
                    "-p".to_string(),
                    "neon-editor".to_string(),
                    "-p".to_string(),
                    "neon-mcp".to_string(),
                ],
            )],
            cx,
        );
    }

    fn run_tests(&mut self, cx: &mut Context<Self>) {
        let Some(cli) = self.cli.clone() else {
            self.push_line(Stream::Stderr, "engine CLI not found".to_string());
            return;
        };
        self.start_plan(
            "engine tests",
            vec![(cli, vec!["test".to_string(), "--all".to_string()])],
            cx,
        );
    }

    fn run_doctor(&mut self, cx: &mut Context<Self>) {
        let Some(cli) = self.cli.clone() else {
            self.push_line(Stream::Stderr, "engine CLI not found".to_string());
            return;
        };
        self.start_plan(
            "engine doctor",
            vec![(cli, vec!["doctor".to_string(), "--json".to_string()])],
            cx,
        );
    }

    fn validate_scene(&mut self, cx: &mut Context<Self>) {
        let (Some(cli), Some(path)) = (self.cli.clone(), self.scene_path.clone()) else {
            self.push_line(Stream::Stderr, "no scene or CLI available".to_string());
            return;
        };
        self.start_plan(
            "scene validation",
            vec![(
                cli,
                vec![
                    "scene".to_string(),
                    "validate".to_string(),
                    path.display().to_string(),
                    "--json".to_string(),
                ],
            )],
            cx,
        );
    }

    fn render_scene(&mut self, cx: &mut Context<Self>) {
        let (Some(cli), Some(path)) = (self.cli.clone(), self.scene_path.clone()) else {
            self.push_line(Stream::Stderr, "no scene or CLI available".to_string());
            return;
        };
        let output = path.with_extension("png");
        let (width, height, samples) = if self.extra_high {
            ("1920", "1080", "16")
        } else {
            ("1280", "720", "4")
        };
        let mut args = vec![
            "render".to_string(),
            path.display().to_string(),
            "--out".to_string(),
            output.display().to_string(),
            "--width".to_string(),
            width.to_string(),
            "--height".to_string(),
            height.to_string(),
            "--samples".to_string(),
            samples.to_string(),
        ];
        if self.extra_high {
            args.extend(["--shadow-rays".to_string(), "4".to_string()]);
        }
        args.push("--json".to_string());
        self.start_plan(
            "scene render",
            vec![(cli, args)],
            cx,
        );
        self.push_line(Stream::Stdout, format!("render   → {}", output.display()));
    }

    fn open_scene_from_selection(&mut self, cx: &mut Context<Self>) {
        let candidate = self
            .scene_path
            .clone()
            .or_else(|| self.project.scenes().into_iter().next());
        match candidate {
            Some(path) => match Scene::load(&path) {
                Ok(scene) => {
                    self.push_line(
                        Stream::Stdout,
                        format!("scene    opened {}", self.project.relative(&path)),
                    );
                    self.scene = Some(scene);
                    self.scene_modified = Project::modified(&path);
                    self.scene_path = Some(path);
                    self.selected_entity = None;
                    self.pane = Pane::Viewport;
                    self.frame_all();
                }
                Err(error) => self.push_line(Stream::Stderr, format!("cannot open scene: {error}")),
            },
            None => self.push_line(Stream::Stderr, "no scenes in this project".to_string()),
        }
        cx.notify();
    }

    // -- keyboard ----------------------------------------------------------

    fn on_key_down(&mut self, event: &KeyDownEvent, window: &mut Window, cx: &mut Context<Self>) {
        let keystroke = event.keystroke.clone();
        let modifiers = keystroke.modifiers;
        let control = modifiers.control || modifiers.platform;
        let key = keystroke.key.to_ascii_lowercase();
        let key = key.as_str();

        if self.palette.is_some() {
            if self.palette_key(key) {
                if let Some(id) = self.pending_palette_command.take() {
                    self.run_command(id, window, cx);
                }
                cx.notify();
                return;
            }
            if !control {
                if let Some(text) = keystroke.key_char.as_deref() {
                    if let Some(palette) = self.palette.as_mut() {
                        palette.query.push_str(text);
                        palette.selected = 0;
                    }
                    cx.notify();
                }
            }
            return;
        }

        if control {
            let command = match (key, modifiers.shift) {
                ("s", false) => Some("file.save"),
                ("s", true) => Some("file.save_all"),
                ("b", false) => Some("project.build"),
                ("b", true) => Some("project.build_tools"),
                ("t", false) => Some("project.test"),
                ("r", true) => Some("scene.render"),
                ("v", true) => Some("scene.validate"),
                ("o", true) => Some("scene.open"),
                ("o", false) => Some("file.open"),
                ("n", _) => Some("scene.new"),
                ("p", _) => Some("view.palette"),
                ("j", _) => Some("view.console"),
                ("k", _) => Some("view.sidebar"),
                ("1", _) => Some("view.editor"),
                ("2", _) => Some("view.viewport"),
                ("3", _) => Some("view.mcp"),
                ("4", _) => Some("view.studio"),
                ("5", _) => Some("studio.model_save"),
                ("t", true) => Some("view.theme"),
                (".", _) => Some("project.stop"),
                _ => None,
            };
            if let Some(command) = command {
                self.run_command(command, window, cx);
                cx.notify();
                return;
            }
        }

        match key {
            "f5" => {
                self.run_command("game.play", window, cx);
                cx.notify();
                return;
            }
            "f1" => {
                self.run_command("help.docs", window, cx);
                cx.notify();
                return;
            }
            "escape" => {
                self.playing = false;
                cx.notify();
                return;
            }
            _ => {}
        }

        match self.pane {
            Pane::Code => {
                if self.editor_key(&keystroke) {
                    cx.notify();
                }
            }
            Pane::Viewport | Pane::Studio => {
                if self.studio.steer(key) {
                    cx.notify();
                    return;
                }
                let step = if modifiers.shift { 2.5 } else { 0.9 };
                match key {
                    "w" => self.camera.fly(step, 0.0),
                    "s" => self.camera.fly(-step, 0.0),
                    "a" => self.camera.fly(0.0, -step),
                    "d" => self.camera.fly(0.0, step),
                    "q" => self.camera.zoom(0.6),
                    "e" => self.camera.zoom(-0.6),
                    "f" => self.frame_all(),
                    _ => return,
                }
                cx.notify();
            }
            Pane::Mcp => {}
        }
    }

    fn editor_key(&mut self, keystroke: &gpui::Keystroke) -> bool {
        let Some(index) = self.active_tab else {
            return false;
        };
        let key = keystroke.key.to_ascii_lowercase();
        let key = key.as_str();
        let capacity = self.code_capacity();
        let Some(tab) = self.tabs.get_mut(index) else {
            return false;
        };
        match key {
            "up" => tab.buffer.move_up(),
            "down" => tab.buffer.move_down(),
            "left" => tab.buffer.move_left(),
            "right" => tab.buffer.move_right(),
            "home" => tab.buffer.move_home(),
            "end" => tab.buffer.move_end(),
            "backspace" => tab.buffer.backspace(),
            "delete" => tab.buffer.delete_forward(),
            "enter" => tab.buffer.newline(),
            "tab" => tab.buffer.insert_text("    "),
            "pageup" => tab.buffer.page_up(20),
            "pagedown" => tab.buffer.page_down(20),
            _ => {
                if keystroke.modifiers.control || keystroke.modifiers.alt || keystroke.modifiers.platform
                {
                    return false;
                }
                let Some(text) = keystroke.key_char.as_deref() else {
                    return false;
                };
                if text.is_empty() || text == "\r" {
                    return false;
                }
                tab.buffer.insert_text(text);
            }
        }
        tab.buffer.ensure_cursor_visible(capacity);
        tab.rehighlight();
        true
    }

    // -- geometry helpers --------------------------------------------------

    fn code_capacity(&self) -> usize {
        let bounds = self.code_bounds.get();
        let height = if bounds[3] > 1.0 { bounds[3] } else { 620.0 };
        (height / self.metrics.line_height).floor().max(1.0) as usize
    }

    fn char_width(&self) -> f32 {
        self.metrics.code_font_size * MONO_ADVANCE
    }

    fn gutter_width(&self) -> f32 {
        58.0
    }

    fn viewport_size(&self) -> (f32, f32) {
        let bounds = self.viewport_bounds.get();
        if bounds[2] > 1.0 && bounds[3] > 1.0 {
            (bounds[2], bounds[3])
        } else {
            (1024.0, 640.0)
        }
    }

    // -- mouse handlers ----------------------------------------------------

    fn on_code_click(&mut self, event: &MouseDownEvent, _window: &mut Window, cx: &mut Context<Self>) {
        let bounds = self.code_bounds.get();
        let scale = self.metrics.line_height;
        let char_width = self.char_width();
        let x = f32::from(event.position.x) - bounds[0] - self.gutter_width();
        let y = f32::from(event.position.y) - bounds[1];
        if y < 0.0 || x < 0.0 {
            return;
        }
        let row = (y / scale).floor() as usize;
        let col = (x / char_width).round() as usize;
        let Some(index) = self.active_tab else {
            return;
        };
        if let Some(tab) = self.tabs.get_mut(index) {
            let scroll = tab.buffer.scroll();
            tab.buffer
                .set_cursor(Cursor::new(scroll + row, col));
        }
        self.pane = Pane::Code;
        cx.notify();
    }

    fn on_code_scroll(&mut self, event: &ScrollEvent, _window: &mut Window, cx: &mut Context<Self>) {
        let lines = match event.delta {
            ScrollDelta::Lines(delta) => -delta.y as f32,
            ScrollDelta::Pixels(delta) => -f32::from(delta.y) / self.metrics.line_height,
        };
        let Some(index) = self.active_tab else {
            return;
        };
        if let Some(tab) = self.tabs.get_mut(index) {
            let scroll = tab.buffer.scroll() as f32 + lines;
            tab.buffer.set_scroll(scroll.max(0.0) as usize);
        }
        cx.notify();
    }

    fn on_viewport_down(&mut self, event: &MouseDownEvent, _window: &mut Window, cx: &mut Context<Self>) {
        self.dragging = Some(Dragging {
            last: event.position,
            travelled: 0.0,
            orbit: !event.modifiers.shift,
        });
        self.pane = Pane::Viewport;
        cx.notify();
    }

    fn on_viewport_move(&mut self, event: &MouseMoveEvent, _window: &mut Window, cx: &mut Context<Self>) {
        let Some(mut dragging) = self.dragging else {
            return;
        };
        let dx = f32::from(event.position.x) - f32::from(dragging.last.x);
        let dy = f32::from(event.position.y) - f32::from(dragging.last.y);
        if dragging.orbit {
            self.camera.orbit(dx, dy);
        } else {
            self.camera.pan(dx, dy);
        }
        dragging.last = event.position;
        dragging.travelled += dx.abs() + dy.abs();
        self.dragging = Some(dragging);
        cx.notify();
    }

    fn on_viewport_up(&mut self, event: &MouseUpEvent, _window: &mut Window, cx: &mut Context<Self>) {
        let Some(dragging) = self.dragging.take() else {
            return;
        };
        if dragging.travelled < 4.0 {
            let (width, height) = self.viewport_size();
            let bounds = self.viewport_bounds.get();
            let local_x = f32::from(event.position.x) - bounds[0];
            let local_y = f32::from(event.position.y) - bounds[1];
            if let Some(scene) = self.scene.as_ref() {
                let picked = neon_core::viewport::pick_entity(
                    scene,
                    &self.camera,
                    width,
                    height,
                    [local_x, local_y],
                );
                self.selected_entity = picked;
                if let Some(index) = picked {
                    let name = scene
                        .entities
                        .get(index)
                        .map(|entity| entity.name.clone())
                        .unwrap_or_default();
                    self.status = format!("selected {name}");
                }
            }
        }
        cx.notify();
    }

    fn on_viewport_scroll(&mut self, event: &ScrollEvent, _window: &mut Window, cx: &mut Context<Self>) {
        let delta = match event.delta {
            ScrollDelta::Lines(delta) => delta.y as f32,
            ScrollDelta::Pixels(delta) => f32::from(delta.y) / 40.0,
        };
        self.camera.zoom(delta * 0.6);
        cx.notify();
    }

    fn on_console_scroll(&mut self, event: &ScrollEvent, _window: &mut Window, cx: &mut Context<Self>) {
        let lines = match event.delta {
            ScrollDelta::Lines(delta) => delta.y as f32,
            ScrollDelta::Pixels(delta) => f32::from(delta.y) / 16.0,
        };
        self.console_scroll = (self.console_scroll as f32 + lines).max(0.0) as usize;
        cx.notify();
    }

    // -- rendering helpers -------------------------------------------------

    fn chip(
        &self,
        id: &str,
        label: &str,
        action: Action,
        primary: bool,
        cx: &mut Context<Self>,
    ) -> AnyElement {
        let theme = self.theme;
        let (background, colour) = if primary {
            (theme.accent, theme.bg_root)
        } else {
            (theme.bg_panel_alt, theme.text_muted)
        };
        div()
            .id(SharedString::from(id.to_string()))
            .flex()
            .items_center()
            .justify_center()
            .h(px(26.0))
            .px(px(10.0))
            .rounded(px(6.0))
            .bg(rgb(background))
            .text_size(px(12.0))
            .text_color(rgb(colour))
            .cursor_pointer()
            .hover(move |style| style.opacity(0.82))
            .child(label.to_string())
            .on_click(cx.listener(move |ide, _event: &ClickEvent, window, cx| {
                ide.dispatch(action, window, cx);
            }))
            .into_any_element()
    }

    fn section_label(&self, text: &str) -> Div {
        div()
            .px(px(12.0))
            .py(px(6.0))
            .text_size(px(10.0))
            .text_color(rgb(self.theme.text_faint))
            .child(text.to_uppercase())
    }

    fn panel_title(&self, text: &str, right: Option<AnyElement>) -> Div {
        let mut row = div()
            .flex()
            .items_center()
            .justify_between()
            .h(px(28.0))
            .px(px(12.0))
            .border_b_1()
            .border_color(rgb(self.theme.border_soft))
            .text_size(px(10.5))
            .text_color(rgb(self.theme.text_faint))
            .child(text.to_uppercase());
        if let Some(right) = right {
            row = row.child(right);
        }
        row
    }

    fn visible_files(&self) -> Vec<usize> {
        let mut visible = Vec::new();
        for (index, entry) in self.files.iter().enumerate() {
            if self.is_entry_visible(entry) {
                visible.push(index);
            }
        }
        visible
    }

    fn is_entry_visible(&self, entry: &FileEntry) -> bool {
        entry_visible(&entry.relative, &self.expanded)
    }

    // -- render ------------------------------------------------------------

    fn render_title_bar(&mut self, cx: &mut Context<Self>) -> Div {
        let theme = self.theme;
        let engine = self.engine_version.clone();
        let ready = self.cli.is_some();
        let mut left = div().flex().items_center().gap(px(10.0)).child(
            div()
                .flex()
                .items_center()
                .gap(px(6.0))
                .child(
                    div()
                        .text_size(px(14.0))
                        .text_color(rgb(theme.accent))
                        .child("NEON"),
                )
                .child(
                    div()
                        .text_size(px(11.0))
                        .text_color(rgb(theme.text_faint))
                        .child("IDE"),
                ),
        );
        left = left.child(
            div()
                .text_size(px(11.5))
                .text_color(rgb(theme.text_muted))
                .child(format!("{}", self.project.name())),
        );
        left = left.child(
            div()
                .text_size(px(10.5))
                .text_color(rgb(if ready { theme.success } else { theme.warning }))
                .child(if ready { engine } else { "engine CLI missing".to_string() }),
        );

        let mut actions = div().flex().items_center().gap(px(6.0));
        actions = actions
            .child(self.chip("chip-build", "Build", Action::Command("project.build"), true, cx))
            .child(self.chip("chip-test", "Test", Action::Command("project.test"), false, cx))
            .child(self.chip("chip-play", "Play", Action::Command("game.play"), false, cx))
            .child(self.chip(
                "chip-quality",
                if self.extra_high { "Extra High" } else { "Preview" },
                Action::ToggleRenderQuality,
                false,
                cx,
            ))
            .child(self.chip("chip-render", "Render PNG", Action::Command("scene.render"), true, cx))
            .child(self.chip("chip-validate", "Validate", Action::Command("scene.validate"), false, cx))
            .child(self.chip("chip-mcp", "MCP", Action::Command("view.mcp"), false, cx))
            .child(self.chip("chip-theme", "Theme", Action::Command("view.theme"), false, cx));

        div()
            .flex()
            .items_center()
            .justify_between()
            .h(px(self.metrics.title_bar_height))
            .px(px(14.0))
            .bg(rgb(theme.bg_panel))
            .border_b_1()
            .border_color(rgb(theme.border))
            .child(left)
            .child(actions)
    }

    fn render_tabs(&mut self, cx: &mut Context<Self>) -> Div {
        let theme = self.theme;
        let mut strip = div()
            .flex()
            .items_center()
            .h(px(self.metrics.tab_height))
            .bg(rgb(theme.bg_panel_alt))
            .border_b_1()
            .border_color(rgb(theme.border));

        if self.tabs.is_empty() {
            strip = strip.child(
                div()
                    .px(px(14.0))
                    .text_size(px(11.0))
                    .text_color(rgb(theme.text_faint))
                    .child("no file open · Ctrl+P for commands"),
            );
        }

        for index in 0..self.tabs.len() {
            let active = self.active_tab == Some(index);
            let dirty = self.tabs[index].buffer.is_dirty();
            let label = self.tabs[index].name.clone();
            let background = if active { theme.bg_editor } else { theme.bg_panel_alt };
            let colour = if active { theme.text } else { theme.text_muted };
            let marker = if dirty { "*" } else { "" };
            strip = strip.child(
                div()
                    .id(format!("tab-{index}"))
                    .flex()
                    .items_center()
                    .gap(px(6.0))
                    .h(px(self.metrics.tab_height))
                    .px(px(12.0))
                    .bg(rgb(background))
                    .border_r_1()
                    .border_color(rgb(theme.border_soft))
                    .cursor_pointer()
                    .text_size(px(11.5))
                    .text_color(rgb(colour))
                    .on_click(cx.listener(move |ide, _event: &ClickEvent, window, cx| {
                        ide.dispatch(Action::SelectTab(index), window, cx);
                    }))
                    .child(format!("{label}{marker}"))
                    .child(
                        div()
                            .id(format!("tab-close-{index}"))
                            .px(px(4.0))
                            .rounded(px(3.0))
                            .text_color(rgb(theme.text_faint))
                            .hover(move |style| style.text_color(rgb(theme.danger)))
                            .child("x")
                            .on_click(cx.listener(move |ide, _event: &ClickEvent, window, cx| {
                                ide.dispatch(Action::CloseTab(index), window, cx);
                            })),
                    ),
            );
        }

        let mut panes = div().flex().items_center().gap(px(4.0)).pr(px(8.0));
        for (pane, label) in [
            (Pane::Code, "Code"),
            (Pane::Viewport, "Viewport"),
            (Pane::Studio, "Studio"),
            (Pane::Mcp, "MCP"),
        ] {
            let active = self.pane == pane;
            panes = panes.child(self.chip(
                match pane {
                    Pane::Code => "pane-code",
                    Pane::Viewport => "pane-viewport",
                    Pane::Studio => "pane-studio",
                    Pane::Mcp => "pane-mcp",
                },
                label,
                Action::SetPane(pane),
                active,
                cx,
            ));
        }

        div().flex().items_center().justify_between().bg(rgb(theme.bg_panel_alt))
            .child(strip.flex_1().overflow_hidden())
            .child(panes)
    }

    fn render_sidebar(&mut self, cx: &mut Context<Self>) -> Div {
        let theme = self.theme;
        let width = px(self.metrics.sidebar_width);
        let visible = self.visible_files();
        let capacity = 26;
        self.sidebar_scroll = self.sidebar_scroll.min(visible.len().saturating_sub(1));

        let mut rows = div().flex().flex_col();
        for index in visible.iter().skip(self.sidebar_scroll).take(capacity) {
            let Some(entry) = self.files.get(*index) else {
                continue;
            };
            let indent = px(10.0 + entry.depth as f32 * 10.0);
            let expanded = self.expanded.contains(&entry.relative);
            let glyph = if entry.is_dir {
                if expanded {
                    "v"
                } else {
                    ">"
                }
            } else {
                entry.glyph()
            };
            let colour = if entry.is_dir { theme.text } else { theme.text_muted };
            let name = entry.name.clone();
            let action = if entry.is_dir {
                Action::ToggleDir(*index)
            } else {
                Action::OpenEntry(*index)
            };
            rows = rows.child(
                div()
                    .id(format!("file-{index}"))
                    .flex()
                    .items_center()
                    .gap(px(6.0))
                    .h(px(20.0))
                    .pl(indent)
                    .pr(px(8.0))
                    .cursor_pointer()
                    .text_size(px(11.0))
                    .text_color(rgb(colour))
                    .hover(move |style| style.bg(rgb(theme.bg_hover)))
                    .child(
                        div()
                            .w(px(8.0))
                            .text_color(rgb(theme.accent))
                            .child(glyph.to_string()),
                    )
                    .child(div().truncate().child(name))
                    .on_click(cx.listener(move |ide, _event: &ClickEvent, window, cx| {
                        ide.dispatch(action, window, cx);
                    })),
            );
        }

        let file_count = self.files.len();
        let mut scene_rows = div().flex().flex_col();
        if let Some(scene) = &self.scene {
            for index in 0..scene.entities.len().min(18) {
                let entity = &scene.entities[index];
                let selected = self.selected_entity == Some(index);
                let colour = if selected { theme.accent } else { theme.text_muted };
                let background = if selected {
                    theme.bg_selected
                } else {
                    theme.bg_panel
                };
                let label = format!("{} {}", entity.handle, entity.name);
                scene_rows = scene_rows.child(
                    div()
                        .id(format!("entity-{index}"))
                        .flex()
                        .items_center()
                        .h(px(19.0))
                        .px(px(10.0))
                        .bg(rgb(background))
                        .cursor_pointer()
                        .text_size(px(10.5))
                        .text_color(rgb(colour))
                        .hover(move |style| style.bg(rgb(theme.bg_hover)))
                        .child(div().truncate().child(label))
                        .on_click(cx.listener(move |ide, _event: &ClickEvent, window, cx| {
                            ide.dispatch(Action::SelectEntity(index), window, cx);
                        })),
                );
            }
        } else {
            scene_rows = scene_rows.child(
                div()
                    .px(px(10.0))
                    .py(px(6.0))
                    .text_size(px(10.5))
                    .text_color(rgb(theme.text_faint))
                    .child("no scene loaded"),
            );
        }

        let scene_title = self
            .scene
            .as_ref()
            .map(|scene| format!("Scene · {}", scene.name))
            .unwrap_or_else(|| "Scene".to_string());

        div()
            .flex()
            .flex_col()
            .w(width)
            .h_full()
            .bg(rgb(theme.bg_panel))
            .border_r_1()
            .border_color(rgb(theme.border))
            .child(self.panel_title(
                &format!("Project · {file_count}"),
                Some(self.chip("chip-refresh", "Refresh", Action::Command("scene.open"), false, cx)),
            ))
            .child(div().flex().flex_col().py(px(4.0)).child(rows))
            .child(self.section_label(&scene_title))
            .child(scene_rows)
            .child(div().flex().items_center().gap(px(4.0)).p(px(8.0)).child(self.chip(
                "chip-add",
                "+ Entity",
                Action::Command("scene.add_entity"),
                false,
                cx,
            )))
    }

    fn render_code(&mut self, cx: &mut Context<Self>) -> AnyElement {
        let Some(index) = self.active_tab else {
            return self.render_empty(
                "No file open",
                "Pick a file in the project tree, or press Ctrl+P",
                cx,
            );
        };
        let capacity = self.code_capacity();
        let theme = self.theme;
        let font_size = self.metrics.code_font_size;
        let line_height = self.metrics.line_height;
        let gutter = self.gutter_width();

        let (scroll, cursor_row, cursor_col, rows) = {
            let tab = &self.tabs[index];
            let buffer = &tab.buffer;
            let scroll = buffer.scroll();
            let cursor = buffer.cursor();
            let end = (scroll + capacity).min(buffer.len());
            let rows: Vec<CodeRow> = (scroll..end)
                .map(|line_index| {
                    let text = buffer.line(line_index);
                    let tokens: &[Token] = tab
                        .highlights
                        .get(line_index)
                        .map(|tokens| tokens.as_slice())
                        .unwrap_or(&[]);
                    CodeRow {
                        number: SharedString::from((line_index + 1).to_string()),
                        text: SharedString::from(text.to_string()),
                        runs: build_runs(text, tokens, theme),
                    }
                })
                .collect();
            (scroll, cursor.row, cursor.col, rows)
        };

        let cursor_byte = self
            .tabs
            .get(index)
            .map(|tab| char_to_byte(tab.buffer.line(cursor_row), cursor_col))
            .unwrap_or(0);

        let paint = CodePaint {
            first_line: scroll,
            rows,
            cursor_row,
            cursor_byte,
            gutter,
            font_size,
            line_height,
            theme,
            focused: true,
        };

        let bounds_cell = Rc::clone(&self.code_bounds);
        div()
            .id("code-surface")
            .flex()
            .flex_1()
            .min_w_0()
            .min_h_0()
            .bg(rgb(theme.bg_editor))
            .child(
                canvas(
                    move |bounds, _window, _cx| {
                        bounds_cell.set([
                            f32::from(bounds.left()),
                            f32::from(bounds.top()),
                            f32::from(bounds.size.width),
                            f32::from(bounds.size.height),
                        ]);
                        bounds
                    },
                    move |_bounds, prepaint: gpui::Bounds<Pixels>, window, cx| {
                        code_panel::paint(prepaint, paint, window, cx);
                    },
                )
                .size_full(),
            )
            .on_mouse_down(
                MouseButton::Left,
                cx.listener(|ide, event: &MouseDownEvent, window, cx| {
                    ide.on_code_click(event, window, cx);
                }),
            )
            .on_scroll(cx.listener(|ide, event: &ScrollEvent, window, cx| {
                ide.on_code_scroll(event, window, cx);
            }))
            .into_any_element()
    }

    fn render_viewport(&mut self, cx: &mut Context<Self>) -> AnyElement {
        let theme = self.theme;
        let (width, height) = self.viewport_size();
        let camera = self.camera;
        let (faces, grid) = match self.scene.as_ref() {
            Some(scene) => (
                neon_core::viewport::scene_faces(scene, &camera, width, height),
                neon_core::viewport::grid_lines(&camera, width, height, 24.0, 2.0),
            ),
            None => (
                Vec::new(),
                neon_core::viewport::grid_lines(&camera, width, height, 24.0, 2.0),
            ),
        };
        let entity_count = self.scene.as_ref().map(|scene| scene.entities.len()).unwrap_or(0);
        let scene_name = self
            .scene
            .as_ref()
            .map(|scene| scene.name.clone())
            .unwrap_or_else(|| "no scene".to_string());
        let selected = self.selected_entity;
        let playing = self.playing;
        let hint = if playing {
            "PLAY · WASD fly · Q/E dolly · F frame · F5 pause"
        } else {
            "LMB orbit · Shift+LMB pan · Wheel zoom · Click to select · F5 play"
        };
        let paint = ViewportPaint {
            faces,
            grid,
            theme,
            selected,
            title: SharedString::from(format!("{scene_name} · {entity_count} entities")),
            subtitle: SharedString::from(format!(
                "distance {:.1} · yaw {:.0}° · pitch {:.0}°",
                camera.distance,
                camera.yaw.to_degrees(),
                camera.pitch.to_degrees()
            )),
            hint: SharedString::from(hint),
            playing,
        };
        let bounds_cell = Rc::clone(&self.viewport_bounds);
        div()
            .id("viewport-surface")
            .relative()
            .flex()
            .flex_1()
            .min_w_0()
            .min_h_0()
            .bg(rgb(theme.bg_root))
            .child(
                canvas(
                    move |bounds, _window, _cx| {
                        bounds_cell.set([
                            f32::from(bounds.left()),
                            f32::from(bounds.top()),
                            f32::from(bounds.size.width),
                            f32::from(bounds.size.height),
                        ]);
                        bounds
                    },
                    move |_bounds, prepaint: gpui::Bounds<Pixels>, window, cx| {
                        viewport_panel::paint(prepaint, paint, window, cx);
                    },
                )
                .size_full(),
            )
            .on_mouse_down(
                MouseButton::Left,
                cx.listener(|ide, event: &MouseDownEvent, window, cx| {
                    ide.on_viewport_down(event, window, cx);
                }),
            )
            .on_mouse_move(cx.listener(|ide, event: &MouseMoveEvent, window, cx| {
                ide.on_viewport_move(event, window, cx);
            }))
            .on_mouse_up(
                MouseButton::Left,
                cx.listener(|ide, event: &MouseUpEvent, window, cx| {
                    ide.on_viewport_up(event, window, cx);
                }),
            )
            .on_scroll(cx.listener(|ide, event: &ScrollEvent, window, cx| {
                ide.on_viewport_scroll(event, window, cx);
            }))
            .into_any_element()
    }

    fn render_studio(&mut self, cx: &mut Context<Self>) -> AnyElement {
        let theme = self.theme;
        let playing = self.studio.is_playing();
        let hud = self.studio.hud();
        let errors = self.studio.errors();
        let capture = self
            .studio
            .capture
            .as_ref()
            .map(|path| path.display().to_string())
            .unwrap_or_else(|| "dist/studio-preview.png".to_string());
        let nodes: Vec<(usize, String, String)> = self
            .studio
            .model
            .nodes
            .iter()
            .enumerate()
            .take(18)
            .map(|(index, node)| {
                (
                    index,
                    node.name.clone(),
                    format!(
                        "{} · {:.1}, {:.1}, {:.1}",
                        node.kind.as_str(),
                        node.position[0],
                        node.position[1],
                        node.position[2]
                    ),
                )
            })
            .collect();
        let selected = self.studio.selected;
        let log = self.studio.log_tail(12);
        let node_count = self.studio.model.nodes.len();

        let mut header = div()
            .flex()
            .flex_col()
            .gap(px(6.0))
            .p(px(14.0))
            .border_b_1()
            .border_color(rgb(theme.border_soft))
            .child(
                div()
                    .text_size(px(13.0))
                    .text_color(rgb(theme.accent))
                    .child("NEON Studio"),
            )
            .child(
                div()
                    .text_size(px(11.0))
                    .text_color(rgb(theme.text_muted))
                    .child(hud),
            )
            .child(
                div()
                    .flex()
                    .items_center()
                    .gap(px(6.0))
                    .child(self.chip(
                        "chip-play",
                        if playing { "Pause" } else { "Play" },
                        Action::Command("studio.play"),
                        true,
                        cx,
                    ))
                    .child(self.chip(
                        "chip-restart",
                        "Restart",
                        Action::Command("studio.restart"),
                        false,
                        cx,
                    ))
                    .child(self.chip(
                        "chip-stop",
                        "Stop",
                        Action::Command("studio.stop"),
                        false,
                        cx,
                    ))
                    .child(self.chip(
                        "chip-capture",
                        "Capture 1280x720",
                        Action::Command("studio.capture"),
                        false,
                        cx,
                    )),
            )
            .child(
                div()
                    .flex()
                    .items_center()
                    .gap(px(6.0))
                    .child(self.chip(
                        "chip-game",
                        "New game",
                        Action::Command("studio.game_new"),
                        false,
                        cx,
                    ))
                    .child(self.chip(
                        "chip-save-model",
                        "Save model",
                        Action::Command("studio.model_save"),
                        false,
                        cx,
                    ))
                    .child(self.chip(
                        "chip-export",
                        "Export OBJ",
                        Action::Command("studio.export"),
                        false,
                        cx,
                    )),
            )
            .child(
                div()
                    .text_size(px(10.0))
                    .text_color(rgb(theme.text_faint))
                    .child(format!("capture → {capture} · {errors} errors in the debug log")),
            );

        let mut primitives = div().flex().items_center().gap(px(4.0)).px(px(14.0)).py(px(8.0));
        for (index, kind) in PrimitiveKind::ALL.into_iter().enumerate() {
            primitives = primitives.child(self.chip(
                &format!("primitive-{index}"),
                kind.as_str(),
                Action::StudioPrimitive(index),
                false,
                cx,
            ));
        }

        let mut list = div().flex().flex_col().px(px(8.0)).py(px(4.0));
        if nodes.is_empty() {
            list = list.child(
                div()
                    .px(px(10.0))
                    .py(px(6.0))
                    .text_size(px(11.0))
                    .text_color(rgb(theme.text_faint))
                    .child("No nodes yet — add a primitive above."),
            );
        }
        for (index, name, detail) in nodes {
            let active = index == selected;
            let background = if active {
                theme.bg_hover
            } else {
                theme.bg_panel
            };
            let colour = if active { theme.accent } else { theme.text };
            list = list.child(
                div()
                    .id(format!("studio-node-{index}"))
                    .flex()
                    .flex_col()
                    .gap(px(1.0))
                    .px(px(10.0))
                    .py(px(5.0))
                    .rounded(px(6.0))
                    .bg(rgb(background))
                    .cursor_pointer()
                    .hover(move |style| style.bg(rgb(theme.bg_hover)))
                    .child(
                        div()
                            .text_size(px(11.5))
                            .text_color(rgb(colour))
                            .child(name),
                    )
                    .child(
                        div()
                            .text_size(px(10.0))
                            .text_color(rgb(theme.text_faint))
                            .child(detail),
                    )
                    .on_click(cx.listener(move |ide, _event: &ClickEvent, window, cx| {
                        ide.dispatch(Action::StudioSelect(index), window, cx);
                    })),
            );
        }

        let mut tools = div().flex().items_center().gap(px(4.0)).px(px(14.0)).py(px(6.0));
        for (label, action) in [
            ("X−", Action::NudgePosition { axis: 0, delta: -0.5 }),
            ("X+", Action::NudgePosition { axis: 0, delta: 0.5 }),
            ("Y−", Action::NudgePosition { axis: 1, delta: -0.5 }),
            ("Y+", Action::NudgePosition { axis: 1, delta: 0.5 }),
            ("Z−", Action::NudgePosition { axis: 2, delta: -0.5 }),
            ("Z+", Action::NudgePosition { axis: 2, delta: 0.5 }),
        ] {
            tools = tools.child(self.chip(&format!("studio-{label}"), label, action, false, cx));
        }

        let mut log_rows = div().flex().flex_col().gap(px(1.0)).px(px(14.0)).py(px(6.0));
        for line in &log {
            let colour = if line.starts_with('!') {
                theme.danger
            } else if line.starts_with('~') {
                theme.warning
            } else {
                theme.text_muted
            };
            log_rows = log_rows.child(
                div()
                    .text_size(px(10.5))
                    .text_color(rgb(colour))
                    .child(line.clone()),
            );
        }

        div()
            .flex()
            .flex_col()
            .flex_1()
            .min_h_0()
            .bg(rgb(theme.bg_panel))
            .child(header)
            .child(primitives)
            .child(
                div()
                    .text_size(px(10.0))
                    .text_color(rgb(theme.text_faint))
                    .px(px(14.0))
                    .child(format!("model · {node_count} nodes")),
            )
            .child(div().flex().flex_col().flex_1().min_h_0().child(list))
            .child(tools)
            .child(
                div()
                    .text_size(px(10.0))
                    .text_color(rgb(theme.text_faint))
                    .px(px(14.0))
                    .child("debug"),
            )
            .child(log_rows)
            .into_any_element()
    }

    fn render_mcp(&mut self, cx: &mut Context<Self>) -> AnyElement {
        let theme = self.theme;
        let bridge = self.server.engine_bridge();
        let recent = self.mcp_recent.clone();
        let tools = self.mcp_tools.clone();

        let mut header = div()
            .flex()
            .flex_col()
            .gap(px(6.0))
            .p(px(14.0))
            .border_b_1()
            .border_color(rgb(theme.border_soft))
            .child(
                div()
                    .text_size(px(13.0))
                    .text_color(rgb(theme.accent))
                    .child("Agent surface (MCP)"),
            )
            .child(
                div()
                    .text_size(px(11.0))
                    .text_color(rgb(theme.text_muted))
                    .child(format!(
                        "{} tools · engine bridge {bridge}",
                        tools.len()
                    )),
            )
            .child(
                div()
                    .text_size(px(11.0))
                    .text_color(rgb(theme.text_faint))
                    .child("Agents edit this project through the same neon CLI the IDE uses."),
            )
            .child(div().flex().items_center().gap(px(6.0)).child(self.chip(
                "chip-mcp-config",
                "Write .mcp.json",
                Action::Command("mcp.config"),
                true,
                cx,
            )));

        let mut list = div().flex().flex_col().p(px(8.0));
        for (index, (name, description)) in tools.iter().enumerate() {
            list = list.child(
                div()
                    .id(format!("tool-{index}"))
                    .flex()
                    .flex_col()
                    .gap(px(2.0))
                    .px(px(10.0))
                    .py(px(6.0))
                    .rounded(px(6.0))
                    .cursor_pointer()
                    .hover(move |style| style.bg(rgb(theme.bg_hover)))
                    .child(
                        div()
                            .text_size(px(11.5))
                            .text_color(rgb(theme.text))
                            .child(name.clone()),
                    )
                    .child(
                        div()
                            .text_size(px(10.0))
                            .text_color(rgb(theme.text_faint))
                            .child(description.clone()),
                    )
                    .on_click(cx.listener(move |ide, _event: &ClickEvent, window, cx| {
                        ide.dispatch(Action::SelectTool(index), window, cx);
                    })),
            );
        }

        if !recent.is_empty() {
            header = header.child(
                div()
                    .text_size(px(10.0))
                    .text_color(rgb(theme.text_faint))
                    .child(format!("recent: {}", recent.join(" · "))),
            );
        }

        div()
            .flex()
            .flex_col()
            .flex_1()
            .min_h_0()
            .bg(rgb(theme.bg_panel))
            .child(header)
            .child(div().flex().flex_col().flex_1().min_h_0().child(list))
            .into_any_element()
    }

    fn render_empty(&self, title: &str, hint: &str, _cx: &mut Context<Self>) -> AnyElement {
        let theme = self.theme;
        div()
            .flex()
            .flex_col()
            .flex_1()
            .items_center()
            .justify_center()
            .gap(px(8.0))
            .bg(rgb(theme.bg_editor))
            .child(div().text_size(px(18.0)).text_color(rgb(theme.accent)).child(title.to_string()))
            .child(
                div()
                    .text_size(px(11.5))
                    .text_color(rgb(theme.text_faint))
                    .child(hint.to_string()),
            )
            .into_any_element()
    }

    fn render_console(&mut self, cx: &mut Context<Self>) -> AnyElement {
        let theme = self.theme;
        let height = px(self.metrics.console_height);
        let capacity = (self.metrics.console_height / 16.0).floor() as usize;
        let total = self.console.len();
        let end = total.saturating_sub(self.console_scroll);
        let start = end.saturating_sub(capacity);

        let mut lines = div().flex().flex_col().px(px(12.0)).py(px(6.0));
        for line in &self.console[start..end] {
            let colour = match line.stream {
                Stream::Stdout => theme.text_muted,
                Stream::Stderr => theme.danger,
            };
            lines = lines.child(
                div()
                    .text_size(px(10.5))
                    .text_color(rgb(colour))
                    .child(line.text.clone()),
            );
        }

        let status = match &self.plan {
            Some(plan) if !plan.finished => format!(
                "{} · {} ms",
                plan.label,
                plan.started.elapsed().as_millis()
            ),
            _ => "idle".to_string(),
        };

        let mut header = div().flex().items_center().gap(px(8.0));
        header = header
            .child(self.chip("chip-stop", "Stop", Action::Command("project.stop"), false, cx))
            .child(self.chip("chip-doctor", "Doctor", Action::Command("project.doctor"), false, cx))
            .child(
                div()
                    .text_size(px(10.0))
                    .text_color(rgb(theme.text_faint))
                    .child(status),
            );

        div()
            .id("console-panel")
            .flex()
            .flex_col()
            .h(height)
            .bg(rgb(theme.bg_console))
            .border_t_1()
            .border_color(rgb(theme.border))
            .child(self.panel_title("Console", Some(header.into_any_element())))
            .child(div().flex_1().min_h_0().child(lines))
            .on_scroll(cx.listener(|ide, event: &ScrollEvent, window, cx| {
                ide.on_console_scroll(event, window, cx);
            }))
            .into_any_element()
    }

    fn render_inspector(&mut self, cx: &mut Context<Self>) -> Div {
        let theme = self.theme;
        let width = px(self.metrics.inspector_width);
        let mut body = div().flex().flex_col().gap(px(4.0)).p(px(10.0));

        let Some(scene) = self.scene.as_ref() else {
            body = body.child(
                div()
                    .text_size(px(11.0))
                    .text_color(rgb(theme.text_faint))
                    .child("No scene loaded. Ctrl+N creates one."),
            );
            return div()
                .flex()
                .flex_col()
                .w(width)
                .h_full()
                .bg(rgb(theme.bg_panel))
                .border_l_1()
                .border_color(rgb(theme.border))
                .child(self.panel_title("Inspector", None))
                .child(body);
        };

        body = body
            .child(self.field("Scene", &scene.name))
            .child(self.field(
                "File",
                &self
                    .scene_path
                    .as_ref()
                    .map(|path| self.project.relative(path))
                    .unwrap_or_else(|| "unsaved".to_string()),
            ))
            .child(self.field("Entities", &scene.entities.len().to_string()));

        if let Some(index) = self.selected_entity {
            if let Some(entity) = scene.entities.get(index) {
                let position = entity.transform.position;
                let scale = entity.transform.scale;
                body = body
                    .child(self.section_label("Selected entity"))
                    .child(self.field("Name", &entity.name))
                    .child(self.field("Handle", &entity.handle))
                    .child(self.section_label("Position"));
                for axis in 0..3 {
                    body = body.child(self.stepper(
                        ["X", "Y", "Z"][axis],
                        axis,
                        position[axis],
                        Action::NudgePosition {
                            axis,
                            delta: -0.5,
                        },
                        Action::NudgePosition { axis, delta: 0.5 },
                        cx,
                    ));
                }
                body = body.child(self.section_label("Scale"));
                for axis in 0..3 {
                    body = body.child(self.stepper(
                        ["X", "Y", "Z"][axis],
                        axis,
                        scale[axis],
                        Action::NudgeScale {
                            axis,
                            delta: -0.25,
                        },
                        Action::NudgeScale { axis, delta: 0.25 },
                        cx,
                    ));
                }
                body = body
                    .child(self.chip(
                        "chip-delete",
                        "Delete entity",
                        Action::Command("scene.delete_entity"),
                        false,
                        cx,
                    ))
                    .child(self.chip(
                        "chip-frame",
                        "Frame all",
                        Action::Command("scene.frame_all"),
                        false,
                        cx,
                    ));
            }
        } else {
            body = body.child(
                div()
                    .py(px(6.0))
                    .text_size(px(10.5))
                    .text_color(rgb(theme.text_faint))
                    .child("Click an entity in the viewport or the outliner to edit it."),
            );
        }

        body = body
            .child(self.section_label("Engine"))
            .child(self.field("Version", &self.engine_version))
            .child(self.field(
                "CLI",
                &self
                    .cli
                    .as_ref()
                    .map(|path| path.display().to_string())
                    .unwrap_or_else(|| "not found".to_string()),
            ))
            .child(self.field("MCP tools", &self.mcp_tools.len().to_string()));

        div()
            .flex()
            .flex_col()
            .w(width)
            .h_full()
            .bg(rgb(theme.bg_panel))
            .border_l_1()
            .border_color(rgb(theme.border))
            .child(self.panel_title("Inspector", None))
            .child(body)
    }

    fn field(&self, label: &str, value: &str) -> Div {
        div()
            .flex()
            .items_center()
            .justify_between()
            .gap(px(8.0))
            .child(
                div()
                    .text_size(px(10.5))
                    .text_color(rgb(self.theme.text_faint))
                    .child(label.to_string()),
            )
            .child(
                div()
                    .flex_1()
                    .text_right()
                    .truncate()
                    .text_size(px(10.5))
                    .text_color(rgb(self.theme.text_muted))
                    .child(value.to_string()),
            )
    }

    fn stepper(
        &self,
        label: &'static str,
        axis: usize,
        value: f32,
        decrease: Action,
        increase: Action,
        cx: &mut Context<Self>,
    ) -> Div {
        let theme = self.theme;
        div()
            .flex()
            .items_center()
            .gap(px(6.0))
            .child(
                div()
                    .w(px(12.0))
                    .text_size(px(10.5))
                    .text_color(rgb(theme.text_faint))
                    .child(label),
            )
            .child(self.chip(
                &format!("nudge-{axis}-minus"),
                "-",
                decrease,
                false,
                cx,
            ))
            .child(
                div()
                    .flex_1()
                    .text_right()
                    .text_size(px(11.0))
                    .text_color(rgb(theme.text))
                    .child(format!("{value:+.2}")),
            )
            .child(self.chip(
                &format!("nudge-{axis}-plus"),
                "+",
                increase,
                false,
                cx,
            ))
    }

    fn render_status_bar(&self) -> Div {
        let theme = self.theme;
        let cursor = self
            .active_tab
            .and_then(|index| self.tabs.get(index))
            .map(|tab| {
                let position = tab.buffer.position_label();
                format!("{} · {} · {}", tab.language.label(), position, tab.name)
            })
            .unwrap_or_else(|| "no file".to_string());
        let job = match &self.plan {
            Some(plan) if !plan.finished => format!("> {} · {} ms", plan.label, plan.started.elapsed().as_millis()),
            _ => self.status.clone(),
        };
        let scene = self
            .scene
            .as_ref()
            .map(|scene| format!("scene {} · {} entities", scene.name, scene.entities.len()))
            .unwrap_or_else(|| "no scene".to_string());

        div()
            .flex()
            .items_center()
            .justify_between()
            .h(px(self.metrics.status_bar_height))
            .px(px(12.0))
            .bg(rgb(theme.bg_panel_alt))
            .border_t_1()
            .border_color(rgb(theme.border))
            .text_size(px(10.0))
            .text_color(rgb(theme.text_faint))
            .child(
                div()
                    .flex()
                    .items_center()
                    .gap(px(12.0))
                    .child(div().text_color(rgb(theme.accent)).child(format!("NEON {VERSION}")))
                    .child(div().child(job))
                    .child(div().child(scene)),
            )
            .child(
                div()
                    .flex()
                    .items_center()
                    .gap(px(12.0))
                    .child(div().child(cursor))
                    .child(div().child(format!(
                        "mcp {} tools",
                        self.mcp_tools.len()
                    ))),
            )
    }

    fn render_palette(&mut self, cx: &mut Context<Self>) -> Option<AnyElement> {
        let palette = self.palette.as_ref()?;
        let theme = self.theme;
        let query = palette.query.clone();
        let selected = palette.selected;
        let results = self.palette_results();

        let mut rows = div().flex().flex_col().p(px(6.0));
        for (index, command) in results.iter().enumerate() {
            let active = index == selected;
            let background = if active { theme.bg_selected } else { theme.bg_panel };
            rows = rows.child(
                div()
                    .id(format!("palette-{index}"))
                    .flex()
                    .items_center()
                    .justify_between()
                    .px(px(10.0))
                    .py(px(6.0))
                    .rounded(px(6.0))
                    .bg(rgb(background))
                    .cursor_pointer()
                    .child(
                        div()
                            .flex()
                            .flex_col()
                            .gap(px(2.0))
                            .child(
                                div()
                                    .text_size(px(12.0))
                                    .text_color(rgb(if active { theme.accent } else { theme.text }))
                                    .child(command.title.to_string()),
                            )
                            .child(
                                div()
                                    .text_size(px(10.0))
                                    .text_color(rgb(theme.text_faint))
                                    .child(format!("{} · {}", command.group, command.description)),
                            ),
                    )
                    .child(
                        div()
                            .text_size(px(10.0))
                            .text_color(rgb(theme.text_muted))
                            .child(command.shortcut.to_string()),
                    )
                    .on_click(cx.listener(move |ide, _event: &ClickEvent, window, cx| {
                        ide.pick_palette(index, window, cx);
                    })),
            );
        }

        let panel = div()
            .flex()
            .flex_col()
            .w(px(620.0))
            .rounded(px(10.0))
            .bg(rgb(theme.bg_panel))
            .border_1()
            .border_color(rgb(theme.border))
            .overflow_hidden()
            .child(
                div()
                    .flex()
                    .items_center()
                    .gap(px(8.0))
                    .px(px(14.0))
                    .h(px(42.0))
                    .border_b_1()
                    .border_color(rgb(theme.border))
                    .child(div().text_color(rgb(theme.accent)).child(">"))
                    .child(
                        div()
                            .text_size(px(12.5))
                            .text_color(rgb(if query.is_empty() {
                                theme.text_faint
                            } else {
                                theme.text
                            }))
                            .child(if query.is_empty() {
                                "type a command".to_string()
                            } else {
                                query.clone()
                            }),
                    ),
            )
            .child(rows);

        Some(
            div()
                .absolute()
                .top(px(0.0))
                .left(px(0.0))
                .size_full()
                .flex()
                .items_start()
                .justify_center()
                .pt(px(90.0))
                .bg(rgb(0x000000).alpha(0.45))
                .child(panel)
                .into_any_element(),
        )
    }
}

impl Render for NeonIde {
    fn render(&mut self, window: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        if !self.focused_once {
            self.focus.focus(window, cx);
            self.focused_once = true;
        }

        let mut body = div().flex().flex_1().min_h_0();
        if self.sidebar_visible {
            body = body.child(self.render_sidebar(cx));
        }

        let mut center = div().flex().flex_col().flex_1().min_w_0().min_h_0();
        center = center.child(self.render_tabs(cx));
        center = center.child(match self.pane {
            Pane::Code => self.render_code(cx),
            Pane::Viewport => self.render_viewport(cx),
            Pane::Studio => self.render_studio(cx),
            Pane::Mcp => self.render_mcp(cx),
        });
        if self.console_visible {
            center = center.child(self.render_console(cx));
        }
        body = body.child(center).child(self.render_inspector(cx));

        let palette = self.render_palette(cx);

        div()
            .relative()
            .flex()
            .flex_col()
            .size_full()
            .bg(rgb(self.theme.bg_root))
            .text_color(rgb(self.theme.text))
            .font_family(MONO_FAMILY)
            .track_focus(&self.focus)
            .on_key_down(cx.listener(|ide, event: &KeyDownEvent, window, cx| {
                ide.on_key_down(event, window, cx);
            }))
            .child(self.render_title_bar(cx))
            .child(body)
            .child(self.render_status_bar())
            .children(palette)
    }
}

// -- free helpers ---------------------------------------------------------

fn probe_engine(cli: Option<&Path>, root: &Path) -> String {
    let Some(cli) = cli else {
        return "engine CLI not found".to_string();
    };
    match process::run(
        cli,
        &["--version".to_string()],
        root,
        Some(Duration::from_secs(10)),
    ) {
        Ok(output) if output.success() => output.stdout.trim().to_string(),
        Ok(output) => format!("neon exited with {:?}", output.code),
        Err(error) => format!("{error}"),
    }
}

fn which(program: &str) -> Option<PathBuf> {
    let name = if cfg!(windows) {
        format!("{program}.exe")
    } else {
        program.to_string()
    };
    let paths = std::env::var_os("PATH")?;
    for directory in std::env::split_paths(&paths) {
        let candidate = directory.join(&name);
        if candidate.is_file() {
            return Some(candidate);
        }
    }
    None
}

/// True when every parent directory of `relative` is expanded in the tree.
fn entry_visible(relative: &str, expanded: &HashSet<String>) -> bool {
    let mut prefix = String::new();
    let mut parts: Vec<&str> = relative.split('/').collect();
    parts.pop();
    for part in parts {
        if !prefix.is_empty() {
            prefix.push('/');
        }
        prefix.push_str(part);
        if !expanded.contains(&prefix) {
            return false;
        }
    }
    true
}

fn char_to_byte(line: &str, col: usize) -> usize {
    line.char_indices()
        .nth(col)
        .map(|(index, _)| index)
        .unwrap_or(line.len())
}

/// Converts a line plus its syntax tokens into shaped runs covering the line.
fn build_runs(line: &str, tokens: &[Token], theme: Theme) -> Vec<TextRun> {
    let mono = font(MONO_FAMILY);
    let mut runs = Vec::new();
    let mut offset = 0;
    let push = |start: usize, end: usize, colour: u32, runs: &mut Vec<TextRun>| {
        if end <= start {
            return;
        }
        runs.push(TextRun {
            len: end - start,
            font: mono.clone(),
            color: rgb(colour).into(),
            background_color: None,
            underline: None,
            strikethrough: None,
        });
    };
    for token in tokens {
        let start = token.start.min(line.len());
        let end = token.end.min(line.len());
        if start > offset {
            push(offset, start, theme.syntax(TokenKind::Plain), &mut runs);
        }
        push(start, end, theme.syntax(token.kind), &mut runs);
        offset = end.max(offset);
    }
    if offset < line.len() {
        push(offset, line.len(), theme.syntax(TokenKind::Plain), &mut runs);
    }
    runs
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn runs_cover_the_whole_line() {
        let theme = Theme::neon_dark();
        let line = "int value = 42; // note";
        let mut highlighter = Highlighter::new(Language::Cpp);
        let tokens = highlighter.line(line);
        let runs = build_runs(line, &tokens, theme);
        let total: usize = runs.iter().map(|run| run.len).sum();
        assert_eq!(total, line.len());
        assert!(!runs.is_empty());
    }

    #[test]
    fn runs_handle_empty_lines() {
        let theme = Theme::neon_dark();
        assert!(build_runs("", &[], theme).is_empty());
    }

    #[test]
    fn converts_columns_to_bytes() {
        assert_eq!(char_to_byte("abc", 0), 0);
        assert_eq!(char_to_byte("abc", 3), 3);
        assert_eq!(char_to_byte("héllo", 2), 3);
        assert_eq!(char_to_byte("abc", 99), 3);
    }

    #[test]
    fn entry_visibility_follows_expansion() {
        let mut expanded = HashSet::new();
        expanded.insert("assets".to_string());
        assert!(!entry_visible("assets/scenes/level.scene.json", &expanded));
        expanded.insert("assets/scenes".to_string());
        assert!(entry_visible("assets/scenes/level.scene.json", &expanded));
        assert!(entry_visible("README.md", &expanded));
    }

    #[test]
    fn palette_pairs_match_shortcut_commands() {
        assert!(commands::COMMANDS.len() >= 12);
        assert!(commands::search(commands::COMMANDS, "build").iter().any(|command| command.id == "project.build"));
        assert!(commands::search(commands::COMMANDS, "viewport").iter().any(|command| command.id == "view.viewport"));
    }
}
