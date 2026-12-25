//! The NEON Model Context Protocol server, implemented in Rust.
//!
//! The protocol layer is deliberately small and complete: JSON-RPC 2.0 over
//! stdio (or any transport the caller drives), the MCP `initialize` /
//! `tools/list` / `tools/call` handshake, and a tool surface that mirrors the
//! engine's real capabilities.
//!
//! Design rules carried over from the previous Python server:
//!
//! * every engine action goes through the real `neon` executable with an
//!   argument list — never a shell string;
//! * scene edits are validated by the engine before the file is replaced, and
//!   written atomically, so a rejected edit leaves the file untouched;
//! * entity tools only touch the scene that was explicitly opened, and return a
//!   structured error instead of panicking when they are called out of order.

use std::path::{Path, PathBuf};
use std::time::Duration;

use crate::debug;
use crate::json::Json;
use crate::mesh::PrimitiveKind;
use crate::model::ModelDocument;
use crate::render::{self, Settings};
use crate::process::{self, Output};
use crate::project::Project;
use crate::scene::{Scene, Transform};

/// MCP protocol version implemented by this server.
pub const PROTOCOL_VERSION: &str = "2025-06-18";
/// Default per-command timeout.
pub const DEFAULT_TIMEOUT: Duration = Duration::from_secs(120);

/// Anything that can execute the engine CLI.
pub trait Runner: Send + Sync {
    /// Runs the CLI with `args` and returns its output.
    fn run(&self, args: &[String]) -> Result<Output, String>;
    /// The command line used to reach the engine, for reporting.
    fn describe(&self) -> String;

    /// Whether a real engine CLI is available.
    fn available(&self) -> bool {
        self.describe() != "<unavailable>"
    }
}

/// The real engine CLI.
pub struct CliRunner {
    /// Path to the `neon` executable.
    pub program: PathBuf,
    /// Working directory for every command.
    pub cwd: PathBuf,
    /// Timeout applied to each command.
    pub timeout: Duration,
}

impl CliRunner {
    /// Creates a runner for the given executable.
    pub fn new(program: impl Into<PathBuf>, cwd: impl Into<PathBuf>) -> Self {
        Self {
            program: program.into(),
            cwd: cwd.into(),
            timeout: DEFAULT_TIMEOUT,
        }
    }

    /// Overrides the timeout.
    pub fn with_timeout(mut self, timeout: Duration) -> Self {
        self.timeout = timeout;
        self
    }
}

impl Runner for CliRunner {
    fn run(&self, args: &[String]) -> Result<Output, String> {
        process::run(&self.program, args, &self.cwd, Some(self.timeout))
            .map_err(|error| format!("could not run {}: {error}", self.program.display()))
    }

    fn describe(&self) -> String {
        self.program.display().to_string()
    }
}

/// A runner used when no CLI is available; every call reports a clear error.
struct MissingCliRunner {
    project: PathBuf,
}

impl Runner for MissingCliRunner {
    fn run(&self, args: &[String]) -> Result<Output, String> {
        Err(format!(
            "the neon CLI was not found. Build it (cmake --build --preset release) or set NEON_CLI. \
             Command: neon {} (project {})",
            args.join(" "),
            self.project.display()
        ))
    }

    fn describe(&self) -> String {
        "<unavailable>".to_string()
    }
}

/// The outcome of one tool call.
#[derive(Clone, Debug)]
pub struct ToolOutcome {
    /// Whether the tool succeeded.
    pub ok: bool,
    /// Structured payload, always a JSON object.
    pub payload: Json,
}

impl ToolOutcome {
    /// Wraps a tool payload. Tools may return `ok: false` together with a
    /// diagnosis instead of an error (for example when the engine refuses an
    /// edit and the file is deliberately left untouched); that must reach the
    /// caller as a failed call, not as a success.
    fn success(payload: Json) -> Self {
        let ok = payload
            .get("ok")
            .and_then(Json::as_bool)
            .unwrap_or(true);
        Self { ok, payload }
    }

    fn failure(message: impl Into<String>) -> Self {
        Self {
            ok: false,
            payload: Json::obj([
                ("ok", Json::Bool(false)),
                ("error", Json::String(message.into())),
            ]),
        }
    }

    /// The text representation returned to the agent.
    pub fn text(&self) -> String {
        self.payload.to_pretty_string()
    }
}

/// Server-wide instructions returned during `initialize`.
pub const INSTRUCTIONS: &str = "\
Tools for the NEON game engine (C++20) and its Rust IDE. Scene and asset paths are \
relative to the project directory and may not escape it. Strict order: call \
scene_create (new file) or scene_open (existing file) and check ok=true BEFORE calling \
scene_add_entity, scene_set_entity_transform, scene_set_entity_name or \
scene_remove_entity. Entity tools only modify the currently open scene and return \
ok=false with an error otherwise, leaving files untouched. Every scene edit is \
validated by the engine before it is written, and writes are atomic. The NEON IDE \
reloads open scenes automatically, so edits appear live in the editor. Use build_engine \
and run_tests to verify changes; both stream full logs back.";

/// The MCP server state for one project.
pub struct McpServer {
    project: Project,
    runner: Box<dyn Runner>,
    open_scene: Option<PathBuf>,
    recent: Vec<String>,
    initialized: bool,
}

impl McpServer {
    /// Creates a server bound to `project`, discovering the `neon` CLI.
    pub fn new(project: Project) -> Self {
        let runner = match project.find_cli(None) {
            Some(cli) => Box::new(CliRunner::new(cli, project.root()))
                as Box<dyn Runner>,
            None => Box::new(MissingCliRunner {
                project: project.root().to_path_buf(),
            }),
        };
        Self {
            project,
            runner,
            open_scene: None,
            recent: Vec::new(),
            initialized: false,
        }
    }

    /// Creates a server with an explicit CLI path.
    pub fn with_cli(project: Project, cli: Option<PathBuf>) -> Self {
        let mut server = Self::new(project);
        if let Some(cli) = cli {
            let cwd = server.project.root().to_path_buf();
            server.runner = Box::new(CliRunner::new(cli, cwd));
        }
        server
    }

    /// Creates a server with an arbitrary runner (used by tests and by the IDE).
    pub fn with_runner(project: Project, runner: Box<dyn Runner>) -> Self {
        Self {
            project,
            runner,
            open_scene: None,
            recent: Vec::new(),
            initialized: false,
        }
    }

    /// The project this server edits.
    pub fn project(&self) -> &Project {
        &self.project
    }

    /// The currently open scene, if any.
    pub fn open_scene(&self) -> Option<&Path> {
        self.open_scene.as_deref()
    }

    /// Names of the most recent tool calls, newest first.
    pub fn recent_calls(&self) -> &[String] {
        &self.recent
    }

    /// Description of the engine bridge, shown in the IDE agent panel.
    pub fn engine_bridge(&self) -> String {
        self.runner.describe()
    }

    // -- protocol ---------------------------------------------------------

    /// Handles one JSON-RPC message, returning the response for requests and
    /// `None` for notifications.
    pub fn handle(&mut self, message: &Json) -> Option<Json> {
        let method = message.get("method").and_then(Json::as_str).unwrap_or("");
        let id = message.get("id").cloned();
        let is_notification = id.is_none();
        let params = message.get("params").cloned().unwrap_or(Json::object());

        let response = match method {
            "initialize" => {
                self.initialized = true;
                Ok(Json::obj([
                    ("protocolVersion", Json::from(PROTOCOL_VERSION)),
                    (
                        "capabilities",
                        Json::obj([("tools", Json::obj([("listChanged", Json::Bool(false))]))]),
                    ),
                    (
                        "serverInfo",
                        Json::obj([
                            ("name", Json::from("neon-mcp")),
                            ("version", Json::from(crate::VERSION)),
                            ("title", Json::from("NEON Engine MCP")),
                        ]),
                    ),
                    ("instructions", Json::from(INSTRUCTIONS)),
                ]))
            }
            "ping" => Ok(Json::object()),
            "tools/list" => Ok(Json::obj([(
                "tools",
                Json::Array(Self::tool_definitions()),
            )])),
            "tools/call" => self.handle_tool_call(&params),
            "resources/list" => Ok(Json::obj([("resources", Json::array())])),
            "prompts/list" => Ok(Json::obj([("prompts", Json::array())])),
            "shutdown" => Ok(Json::object()),
            "" if message.get("result").is_some() || message.get("error").is_some() => Ok(Json::object()),
            other => Err((-32601, format!("method not found: {other}"))),
        };

        if is_notification {
            return None;
        }
        let id = id.unwrap_or(Json::Null);
        Some(match response {
            Ok(result) => Json::obj([
                ("jsonrpc", Json::from("2.0")),
                ("id", id),
                ("result", result),
            ]),
            Err((code, message)) => Json::obj([
                ("jsonrpc", Json::from("2.0")),
                ("id", id),
                (
                    "error",
                    Json::obj([
                        ("code", Json::Number(code as f64)),
                        ("message", Json::from(message)),
                    ]),
                ),
            ]),
        })
    }

    fn handle_tool_call(&mut self, params: &Json) -> Result<Json, (i32, String)> {
        let name = params
            .get("name")
            .and_then(Json::as_str)
            .ok_or((-32602, "tools/call requires a tool name".to_string()))?;
        let arguments = params
            .get("arguments")
            .cloned()
            .unwrap_or_else(Json::object);
        let outcome = self.call_tool(name, &arguments);
        let mut result = Json::object();
        result.set(
            "content",
            Json::Array(vec![Json::obj([
                ("type", Json::from("text")),
                ("text", Json::from(outcome.text())),
            ])]),
        );
        result.set("isError", Json::Bool(!outcome.ok));
        if outcome.payload.as_object().is_some() {
            result.set("structuredContent", outcome.payload.clone());
        }
        Ok(result)
    }

    /// Runs a tool by name. Unknown tools report a structured failure.
    pub fn call_tool(&mut self, name: &str, arguments: &Json) -> ToolOutcome {
        self.recent.insert(0, name.to_string());
        self.recent.truncate(32);
        let outcome = match name {
            "engine_version" => self.engine_version(),
            "doctor" => self.engine_command(&["doctor", "--json"]),
            "project_info" => Ok(self.project_info()),
            "project_files" => self.project_files(arguments),
            "scene_list" => Ok(self.scene_list()),
            "scene_create" => self.scene_create(arguments),
            "scene_open" => self.scene_open(arguments),
            "scene_current" => Ok(self.scene_current()),
            "scene_validate" => self.scene_validate(arguments),
            "scene_inspect" => self.scene_inspect(arguments),
            "scene_add_entity" => self.scene_add_entity(arguments),
            "scene_set_entity_transform" => self.scene_set_entity_transform(arguments),
            "scene_set_entity_name" => self.scene_set_entity_name(arguments),
            "scene_remove_entity" => self.scene_remove_entity(arguments),
            "scene_render" => self.scene_render(arguments),
            "profile_cpu" => self.engine_command(&["profile", "--cpu", "--json"]),
            "physics_profile" => self.engine_command(&["physics", "profile", "--json"]),
            "audio_test" => self.audio_test(arguments),
            "audio_profile" => self.engine_command(&["audio", "profile", "--json"]),
            "ai_test" => self.engine_command(&["ai", "test", "--json"]),
            "ai_profile" => self.engine_command(&["ai", "profile", "--json"]),
            "assets_list" => self.engine_command(&["assets", "list", "--json"]),
            "assets_validate" => self.asset_command("validate", arguments),
            "assets_import" => self.asset_command("import", arguments),
            "assets_cook" => self.asset_command("cook", arguments),
            "model_info" => self.model_command("info", arguments),
            "model_create" => self.model_command("create", arguments),
            "run_tests" => self.engine_command(&["test", "--all"]),
            "build_engine" => self.build_engine(arguments),
            "model_primitive" => self.model_primitive(arguments),
            "model_list" => self.model_list(arguments),
            "model_export" => self.model_export(arguments),
            "game_scaffold" => self.game_scaffold(arguments),
            "game_preview" => self.game_preview(arguments),
            "log_diagnose" => self.log_diagnose(arguments),
            other => Err(format!(
                "unknown tool '{other}'. Call tools/list to see the supported surface."
            )),
        };
        match outcome {
            Ok(payload) => ToolOutcome::success(payload),
            Err(message) => ToolOutcome::failure(message),
        }
    }

    // -- studio tools -----------------------------------------------------

    fn load_model(&self, arguments: &Json) -> Result<(PathBuf, ModelDocument), String> {
        let path = require_string(arguments, "path")?;
        let target = self.confine(&path)?;
        if !target.is_file() {
            return Err(format!("{path} does not exist; create it with game_scaffold first"));
        }
        let document = ModelDocument::load(&target)?;
        Ok((target, document))
    }

    fn model_primitive(&mut self, arguments: &Json) -> Result<Json, String> {
        let kind_name = require_string(arguments, "primitive")?;
        let kind = PrimitiveKind::parse(&kind_name)
            .ok_or_else(|| format!("unknown primitive '{kind_name}'"))?;
        let (target, mut document) = self.load_model(arguments)?;
        let mut node = model_node(kind, arguments)?;
        node.name = match arguments.get("name").and_then(Json::as_str) {
            Some(name) => document.unique_name(name),
            None => document.unique_name(kind.as_str()),
        };
        let index = document.add(node);
        document
            .save(&target)
            .map_err(|error| format!("cannot write {}: {error}", target.display()))?;
        let saved = document
            .nodes
            .get(index)
            .map(|node| node.to_json())
            .unwrap_or(Json::Null);
        Ok(Json::obj([
            ("ok", Json::Bool(true)),
            ("path", Json::from(target.display().to_string())),
            ("index", Json::number(index as f64)),
            ("nodes", Json::number(document.nodes.len() as f64)),
            ("triangles", Json::number(document.triangles() as f64)),
            ("node", saved),
        ]))
    }

    fn model_list(&mut self, arguments: &Json) -> Result<Json, String> {
        let (target, document) = self.load_model(arguments)?;
        let nodes = document
            .nodes
            .iter()
            .enumerate()
            .map(|(index, node)| {
                Json::obj([
                    ("index", Json::number(index as f64)),
                    ("name", Json::from(node.name.as_str())),
                    ("primitive", Json::from(node.kind.as_str())),
                    ("position", Json::Array(
                        node.position
                            .iter()
                            .map(|value| Json::number(*value as f64))
                            .collect(),
                    )),
                    ("scale", Json::Array(
                        node.scale
                            .iter()
                            .map(|value| Json::number(*value as f64))
                            .collect(),
                    )),
                    ("visible", Json::Bool(node.visible)),
                ])
            })
            .collect();
        Ok(Json::obj([
            ("ok", Json::Bool(true)),
            ("path", Json::from(target.display().to_string())),
            ("name", Json::from(document.name.as_str())),
            ("nodes", Json::Array(nodes)),
            ("triangles", Json::number(document.triangles() as f64)),
            ("vertices", Json::number(document.vertices() as f64)),
        ]))
    }

    fn model_export(&mut self, arguments: &Json) -> Result<Json, String> {
        let (target, document) = self.load_model(arguments)?;
        let obj = target.with_extension("obj");
        let (obj_path, mtl_path, triangles) = document
            .export_obj(&obj)
            .map_err(|error| format!("cannot export {}: {error}", obj.display()))?;
        Ok(Json::obj([
            ("ok", Json::Bool(true)),
            ("obj", Json::from(obj_path.display().to_string())),
            ("mtl", Json::from(mtl_path.display().to_string())),
            ("triangles", Json::number(triangles as f64)),
        ]))
    }

    fn game_scaffold(&mut self, arguments: &Json) -> Result<Json, String> {
        let name = require_string(arguments, "name")?;
        let relative = match arguments.get("path").and_then(Json::as_str) {
            Some(path) => path.to_string(),
            None => format!("games/{}", name.replace(' ', "_").to_lowercase()),
        };
        let directory = self.confine(&relative)?;
        let scaffold = crate::game::scaffold(&directory, &name)?;
        let files = scaffold
            .files
            .iter()
            .map(|path| Json::from(path.display().to_string()))
            .collect();
        Ok(Json::obj([
            ("ok", Json::Bool(true)),
            ("path", Json::from(directory.display().to_string())),
            ("files", Json::Array(files)),
            ("config", scaffold.config.to_json()),
        ]))
    }

    fn game_preview(&mut self, arguments: &Json) -> Result<Json, String> {
        let width = arguments
            .get("width")
            .and_then(Json::as_usize)
            .unwrap_or(960)
            .clamp(64, 4096);
        let height = arguments
            .get("height")
            .and_then(Json::as_usize)
            .unwrap_or(540)
            .clamp(36, 4096);
        let settings = Settings::high_quality(width, height);
        let frame = match arguments.get("path").and_then(Json::as_str) {
            Some(path) => {
                let target = self.confine(path)?;
                let document = ModelDocument::load(&target)?;
                document.render_preview(settings)
            }
            None => {
                let runtime =
                    crate::game::Runtime::starter(crate::game::GameConfig::named("preview"));
                runtime.render(&runtime.chase_camera(), settings)
            }
        };
        let out = match arguments.get("out").and_then(Json::as_str) {
            Some(path) => self.confine(path)?,
            None => self.project.root().join("dist").join("preview.png"),
        };
        if let Some(parent) = out.parent() {
            std::fs::create_dir_all(parent)
                .map_err(|error| format!("cannot create {}: {error}", parent.display()))?;
        }
        frame
            .save_png(&out)
            .map_err(|error| format!("cannot write {}: {error}", out.display()))?;
        Ok(Json::obj([
            ("ok", Json::Bool(true)),
            ("out", Json::from(out.display().to_string())),
            ("width", Json::number(frame.width as f64)),
            ("height", Json::number(frame.height as f64)),
            ("triangles", Json::number(frame.triangles as f64)),
        ]))
    }

    fn log_diagnose(&mut self, arguments: &Json) -> Result<Json, String> {
        let text = require_string(arguments, "text")?;
        let mut log = debug::DebugLog::new(4000);
        log.push_block(process::Stream::Stdout, &text);
        let report = debug::diagnose(&text, None, false);
        Ok(Json::obj([
            ("ok", Json::Bool(true)),
            ("lines", Json::number(log.len() as f64)),
            ("errors", Json::number(log.error_count() as f64)),
            ("warnings", Json::number(log.warning_count() as f64)),
            ("summary", Json::from(log.summary())),
            (
                "first_failure",
                report
                    .map(|report| Json::from(report.summary))
                    .unwrap_or(Json::Null),
            ),
        ]))
    }

    // -- tool definitions -------------------------------------------------

    /// The machine readable tool surface.
    pub fn tool_definitions() -> Vec<Json> {
        vec![
            definition(
                "engine_version",
                "Return the NEON engine version reported by the CLI.",
                Json::object(),
                &[],
            ),
            definition(
                "doctor",
                "Inspect the toolchain and host: compiler, CMake, CPU count, memory (JSON).",
                Json::object(),
                &[],
            ),
            definition(
                "project_info",
                "Describe the open project: root, name, engine checkout, scene and source counts, CLI path.",
                Json::object(),
                &[],
            ),
            definition(
                "project_files",
                "List project files. `kind` is one of scenes, sources or all (default all).",
                Json::obj([("kind", Json::obj([("type", Json::from("string"))]))]),
                &[],
            ),
            definition("scene_list", "List every *.scene.json in the project.", Json::object(), &[]),
            definition(
                "scene_create",
                "Create a new scene at `path` (relative to the project), and mark it open for entity edits. Refuses to overwrite.",
                Json::obj([
                    ("name", Json::obj([("type", Json::from("string"))])),
                    ("path", Json::obj([("type", Json::from("string"))])),
                ]),
                &["name", "path"],
            ),
            definition(
                "scene_open",
                "Open an existing scene, validating it with the engine, and mark it open for entity edits.",
                Json::obj([("path", Json::obj([("type", Json::from("string"))]))]),
                &["path"],
            ),
            definition(
                "scene_current",
                "Return the scene currently open for entity edits.",
                Json::object(),
                &[],
            ),
            definition(
                "scene_validate",
                "Validate a scene with the engine (authoritative check used before writes).",
                Json::obj([("path", Json::obj([("type", Json::from("string"))]))]),
                &["path"],
            ),
            definition(
                "scene_inspect",
                "Return the scene name and every entity as JSON.",
                Json::obj([("path", Json::obj([("type", Json::from("string"))]))]),
                &["path"],
            ),
            definition(
                "scene_add_entity",
                "Add an entity to the open scene. position [x,y,z], rotation quaternion [x,y,z,w], scale [x,y,z].",
                Json::obj([
                    ("path", Json::obj([("type", Json::from("string"))])),
                    ("name", Json::obj([("type", Json::from("string"))])),
                    ("position", vec3_schema()),
                    ("rotation", vec4_schema()),
                    ("scale", vec3_schema()),
                ]),
                &["path", "name"],
            ),
            definition(
                "scene_set_entity_transform",
                "Update position/rotation/scale of an entity in the open scene. Omitted fields are unchanged.",
                Json::obj([
                    ("path", Json::obj([("type", Json::from("string"))])),
                    ("handle", Json::obj([("type", Json::from("string"))])),
                    ("position", vec3_schema()),
                    ("rotation", vec4_schema()),
                    ("scale", vec3_schema()),
                ]),
                &["path", "handle"],
            ),
            definition(
                "scene_set_entity_name",
                "Rename an entity in the open scene (1-64 printable characters, unique).",
                Json::obj([
                    ("path", Json::obj([("type", Json::from("string"))])),
                    ("handle", Json::obj([("type", Json::from("string"))])),
                    ("name", Json::obj([("type", Json::from("string"))])),
                ]),
                &["path", "handle", "name"],
            ),
            definition(
                "scene_remove_entity",
                "Remove an entity by handle from the open scene.",
                Json::obj([
                    ("path", Json::obj([("type", Json::from("string"))])),
                    ("handle", Json::obj([("type", Json::from("string"))])),
                ]),
                &["path", "handle"],
            ),
            definition(
                "scene_render",
                "Ray-trace a scene to a PNG with the engine renderer.",
                Json::obj([
                    ("path", Json::obj([("type", Json::from("string"))])),
                    ("out", Json::obj([("type", Json::from("string"))])),
                    ("width", Json::obj([("type", Json::from("integer"))])),
                    ("height", Json::obj([("type", Json::from("integer"))])),
                    ("samples", Json::obj([("type", Json::from("integer"))])),
                ]),
                &["path"],
            ),
            definition("profile_cpu", "Run the measured CPU profile (JSON).", Json::object(), &[]),
            definition(
                "physics_profile",
                "Run the measured physics simulation (JSON).",
                Json::object(),
                &[],
            ),
            definition(
                "audio_test",
                "Synthesise a spatial test WAV into the project (seconds in (0, 30]).",
                Json::obj([("seconds", Json::obj([("type", Json::from("number"))]))]),
                &[],
            ),
            definition("audio_profile", "Benchmark the procedural audio mixer (JSON).", Json::object(), &[]),
            definition("ai_test", "Check behaviour trees and A* navigation (JSON).", Json::object(), &[]),
            definition("ai_profile", "Benchmark A* and crowd steering (JSON).", Json::object(), &[]),
            definition("assets_list", "List asset manifest records.", Json::object(), &[]),
            definition(
                "assets_validate",
                "Validate assets or an asset directory inside the project.",
                Json::obj([("path", Json::obj([("type", Json::from("string"))]))]),
                &[],
            ),
            definition(
                "assets_import",
                "Import a supported asset and its dependencies into the project.",
                Json::obj([("path", Json::obj([("type", Json::from("string"))]))]),
                &["path"],
            ),
            definition(
                "assets_cook",
                "Cook assets into NEON containers.",
                Json::obj([("path", Json::obj([("type", Json::from("string"))]))]),
                &["path"],
            ),
            definition(
                "model_info",
                "Inspect a GLB/OBJ model: vertices, triangles, submeshes and bounds (JSON).",
                Json::obj([("path", Json::obj([("type", Json::from("string"))]))]),
                &["path"],
            ),
            definition(
                "model_create",
                "Generate a procedural model (box, interceptor, runner) into the project.",
                Json::obj([
                    ("shape", Json::obj([("type", Json::from("string"))])),
                    ("path", Json::obj([("type", Json::from("string"))])),
                ]),
                &["shape", "path"],
            ),
            definition("run_tests", "Run the complete engine test suite (may take minutes).", Json::object(), &[]),
            definition(
                "build_engine",
                "Configure and build the C++ engine with CMake. `preset` defaults to release.",
                Json::obj([("preset", Json::obj([("type", Json::from("string"))]))]),
                &[],
            ),
            definition(
                "model_primitive",
                "Add a primitive to a `.model.json` document (the IDE modeler's format) and save it. `primitive` is box, sphere, cylinder, cone, torus or plane.",
                Json::obj([
                    ("path", Json::obj([("type", Json::from("string"))])),
                    ("primitive", Json::obj([("type", Json::from("string"))])),
                    ("name", Json::obj([("type", Json::from("string"))])),
                    ("position", vec3_schema()),
                    ("scale", vec3_schema()),
                    ("color", vec3_schema()),
                ]),
                &["path", "primitive"],
            ),
            definition(
                "model_list",
                "List the nodes of a `.model.json` document with transforms, materials and triangle counts.",
                Json::obj([("path", Json::obj([("type", Json::from("string"))]))]),
                &["path"],
            ),
            definition(
                "model_export",
                "Export a `.model.json` document as Wavefront OBJ + MTL, which the engine imports directly.",
                Json::obj([("path", Json::obj([("type", Json::from("string"))]))]),
                &["path"],
            ),
            definition(
                "game_scaffold",
                "Create a playable game project (config, level model, engine scene, README) that the IDE opens and plays.",
                Json::obj([
                    ("name", Json::obj([("type", Json::from("string"))])),
                    ("path", Json::obj([("type", Json::from("string"))])),
                ]),
                &["name"],
            ),
            definition(
                "game_preview",
                "Render a high-quality PNG preview of a model document or of the playable starter level.",
                Json::obj([
                    ("path", Json::obj([("type", Json::from("string"))])),
                    ("out", Json::obj([("type", Json::from("string"))])),
                    ("width", Json::obj([("type", Json::from("number"))])),
                    ("height", Json::obj([("type", Json::from("number"))])),
                ]),
                &[],
            ),
            definition(
                "log_diagnose",
                "Classify a build or run log: counts errors and warnings and names the first failure.",
                Json::obj([("text", Json::obj([("type", Json::from("string"))]))]),
                &["text"],
            ),
        ]
    }

    // -- tools ------------------------------------------------------------

    fn engine_version(&mut self) -> Result<Json, String> {
        let output = self.run_cli(&["--version".to_string()])?;
        Ok(Json::obj([
            ("ok", Json::Bool(output.success())),
            ("exit_code", Json::from(output.code.unwrap_or(-1) as i64)),
            ("version", Json::from(output.stdout.trim())),
            ("stderr", Json::from(output.stderr.trim())),
            ("cli", Json::from(self.runner.describe())),
        ]))
    }

    fn project_info(&self) -> Json {
        Json::obj([
            ("ok", Json::Bool(true)),
            ("root", Json::from(self.project.root().display().to_string())),
            ("name", Json::from(self.project.name())),
            ("engine_checkout", Json::Bool(self.project.is_engine_checkout())),
            ("scene_count", Json::from(self.project.scenes().len())),
            ("source_count", Json::from(self.project.sources().len())),
            ("cli", Json::from(self.runner.describe())),
            (
                "open_scene",
                match &self.open_scene {
                    Some(path) => Json::from(self.project.relative(path)),
                    None => Json::Null,
                },
            ),
        ])
    }

    fn project_files(&self, arguments: &Json) -> Result<Json, String> {
        let kind = arguments
            .get("kind")
            .and_then(Json::as_str)
            .unwrap_or("all");
        let (scenes, sources) = match kind {
            "scenes" => (self.project.scenes(), Vec::new()),
            "sources" => (Vec::new(), self.project.sources()),
            _ => (self.project.scenes(), self.project.sources()),
        };
        Ok(Json::obj([
            ("ok", Json::Bool(true)),
            (
                "scenes",
                Json::Array(
                    scenes
                        .iter()
                        .map(|path| Json::from(self.project.relative(path)))
                        .collect(),
                ),
            ),
            (
                "sources",
                Json::Array(
                    sources
                        .iter()
                        .map(|path| Json::from(self.project.relative(path)))
                        .collect(),
                ),
            ),
        ]))
    }

    fn scene_list(&self) -> Json {
        Json::obj([
            ("ok", Json::Bool(true)),
            (
                "scenes",
                Json::Array(
                    self.project
                        .scenes()
                        .iter()
                        .map(|path| Json::from(self.project.relative(path)))
                        .collect(),
                ),
            ),
        ])
    }

    fn scene_current(&self) -> Json {
        Json::obj([
            ("ok", Json::Bool(true)),
            ("open", Json::Bool(self.open_scene.is_some())),
            (
                "open_scene",
                match &self.open_scene {
                    Some(path) => Json::from(path.display().to_string()),
                    None => Json::Null,
                },
            ),
        ])
    }

    fn scene_create(&mut self, arguments: &Json) -> Result<Json, String> {
        let name = require_string(arguments, "name")?;
        let path = require_string(arguments, "path")?;
        let target = self.confine(&path)?;
        if target.exists() {
            return Err(format!(
                "{} already exists; call scene_open to open it instead",
                target.display()
            ));
        }
        let scene = Scene::new(name.clone());
        if self.has_cli() {
            let args = vec![
                "scene".to_string(),
                "create".to_string(),
                name,
                target.display().to_string(),
                "--json".to_string(),
            ];
            let output = self.run_cli(&args)?;
            if !output.success() {
                return Err(format!("engine refused to create the scene: {}", output.failure_reason()));
            }
        } else {
            scene
                .save_atomic(&target)
                .map_err(|error| format!("could not write {}: {error}", target.display()))?;
        }
        self.open_scene = Some(target.clone());
        Ok(Json::obj([
            ("ok", Json::Bool(true)),
            ("path", Json::from(target.display().to_string())),
            ("name", Json::from(scene.name.clone())),
            ("entity_count", Json::from(scene.entities.len())),
            ("open_scene", Json::from(target.display().to_string())),
        ]))
    }

    fn scene_open(&mut self, arguments: &Json) -> Result<Json, String> {
        let path = require_string(arguments, "path")?;
        let target = self.confine(&path)?;
        let scene = read_scene(&target)?;
        if self.has_cli() {
            let args = vec![
                "scene".to_string(),
                "validate".to_string(),
                target.display().to_string(),
                "--json".to_string(),
            ];
            let output = self.run_cli(&args)?;
            if !output.success() {
                return Err(format!(
                    "engine rejected the scene, it was not opened: {}",
                    output.failure_reason()
                ));
            }
        }
        self.open_scene = Some(target.clone());
        Ok(Json::obj([
            ("ok", Json::Bool(true)),
            ("path", Json::from(target.display().to_string())),
            ("name", Json::from(scene.name)),
            ("entity_count", Json::from(scene.entities.len())),
            ("open_scene", Json::from(target.display().to_string())),
        ]))
    }

    fn scene_validate(&mut self, arguments: &Json) -> Result<Json, String> {
        let path = require_string(arguments, "path")?;
        let target = self.confine(&path)?;
        if !self.has_cli() {
            let scene = read_scene(&target)?;
            let problems = scene.validate();
            return Ok(Json::obj([
                ("ok", Json::Bool(problems.is_empty())),
                ("valid", Json::Bool(problems.is_empty())),
                ("problems", Json::Array(problems.into_iter().map(Json::from).collect())),
                ("engine", Json::from("local validation (neon CLI unavailable)")),
            ]));
        }
        let args = vec![
            "scene".to_string(),
            "validate".to_string(),
            target.display().to_string(),
            "--json".to_string(),
        ];
        let output = self.run_cli(&args)?;
        Ok(engine_result(&output))
    }

    fn scene_inspect(&mut self, arguments: &Json) -> Result<Json, String> {
        let path = require_string(arguments, "path")?;
        let target = self.confine(&path)?;
        let scene = read_scene(&target)?;
        Ok(Json::obj([
            ("ok", Json::Bool(true)),
            ("path", Json::from(target.display().to_string())),
            ("name", Json::from(scene.name.clone())),
            ("entity_count", Json::from(scene.entities.len())),
            (
                "entities",
                Json::Array(scene.entities.iter().map(|entity| entity.to_json()).collect()),
            ),
        ]))
    }

    fn scene_add_entity(&mut self, arguments: &Json) -> Result<Json, String> {
        let name = require_string(arguments, "name")?;
        validate_entity_name(&name)?;
        let (target, mut scene) = self.open_scene_for_edit(arguments)?;
        let mut transform = Transform::default();
        if let Some(position) = optional_vec::<3>(arguments, "position")? {
            transform.position = position;
        }
        if let Some(rotation) = optional_vec::<4>(arguments, "rotation")? {
            transform.rotation = rotation;
        }
        if let Some(scale) = optional_vec::<3>(arguments, "scale")? {
            transform.scale = scale;
        }
        if !transform.is_finite() {
            return Err("transform contains a non-finite number".to_string());
        }
        if scene.entities.iter().any(|entity| entity.name == name) {
            return Err(format!("an entity named '{name}' already exists"));
        }
        let handle = scene.add_entity(name.clone(), transform);
        let entity = scene
            .find(&handle)
            .map(|entity| entity.to_json())
            .unwrap_or(Json::Null);
        let mut result = self.write_scene_validated(&target, &scene)?;
        result.set("entity", entity);
        Ok(result)
    }

    fn scene_set_entity_transform(&mut self, arguments: &Json) -> Result<Json, String> {
        let handle = require_string(arguments, "handle")?;
        let (target, mut scene) = self.open_scene_for_edit(arguments)?;
        let mut transform = scene
            .find(&handle)
            .map(|entity| entity.transform)
            .ok_or_else(|| format!("no entity with handle {handle}"))?;
        if let Some(position) = optional_vec::<3>(arguments, "position")? {
            transform.position = position;
        }
        if let Some(rotation) = optional_vec::<4>(arguments, "rotation")? {
            transform.rotation = rotation;
        }
        if let Some(scale) = optional_vec::<3>(arguments, "scale")? {
            transform.scale = scale;
        }
        scene.set_transform(&handle, transform)?;
        let entity = scene
            .find(&handle)
            .map(|entity| entity.to_json())
            .unwrap_or(Json::Null);
        let mut result = self.write_scene_validated(&target, &scene)?;
        result.set("entity", entity);
        Ok(result)
    }

    fn scene_set_entity_name(&mut self, arguments: &Json) -> Result<Json, String> {
        let handle = require_string(arguments, "handle")?;
        let name = require_string(arguments, "name")?;
        let (target, mut scene) = self.open_scene_for_edit(arguments)?;
        scene.rename_entity(&handle, &name)?;
        let entity = scene
            .find(&handle)
            .map(|entity| entity.to_json())
            .unwrap_or(Json::Null);
        let mut result = self.write_scene_validated(&target, &scene)?;
        result.set("entity", entity);
        Ok(result)
    }

    fn scene_remove_entity(&mut self, arguments: &Json) -> Result<Json, String> {
        let handle = require_string(arguments, "handle")?;
        let (target, mut scene) = self.open_scene_for_edit(arguments)?;
        if !scene.remove_entity(&handle) {
            return Err(format!("no entity with handle {handle}"));
        }
        self.write_scene_validated(&target, &scene)
    }

    fn scene_render(&mut self, arguments: &Json) -> Result<Json, String> {
        let path = require_string(arguments, "path")?;
        let target = self.confine(&path)?;
        let out = match arguments.get("out").and_then(Json::as_str) {
            Some(value) => self.confine(value)?,
            None => target.with_extension("png"),
        };
        let mut args = vec![
            "render".to_string(),
            target.display().to_string(),
            "--out".to_string(),
            out.display().to_string(),
            "--json".to_string(),
        ];
        for (key, flag) in [("width", "--width"), ("height", "--height"), ("samples", "--samples")] {
            if let Some(value) = arguments.get(key).and_then(Json::as_i64) {
                args.push(flag.to_string());
                args.push(value.to_string());
            }
        }
        let output = self.run_cli(&args)?;
        let mut result = engine_result(&output);
        result.set("output_png", Json::from(out.display().to_string()));
        Ok(result)
    }

    fn audio_test(&mut self, arguments: &Json) -> Result<Json, String> {
        let seconds = arguments
            .get("seconds")
            .and_then(Json::as_f64)
            .unwrap_or(0.5);
        if !(0.0 < seconds && seconds <= 30.0) {
            return Err("seconds must be in (0, 30]".to_string());
        }
        let output = self.confine("neon-mcp-audio.wav")?;
        let args = vec![
            "audio".to_string(),
            "test".to_string(),
            "--output".to_string(),
            output.display().to_string(),
            "--seconds".to_string(),
            seconds.to_string(),
            "--json".to_string(),
        ];
        let result = self.run_cli(&args)?;
        Ok(engine_result(&result))
    }

    fn asset_command(&mut self, operation: &str, arguments: &Json) -> Result<Json, String> {
        let path = arguments.get("path").and_then(Json::as_str).unwrap_or(".");
        let target = self.confine(path)?;
        let mut args = vec![
            "assets".to_string(),
            operation.to_string(),
            target.display().to_string(),
            "--json".to_string(),
        ];
        if operation == "cook" {
            args.push("--manifest".to_string());
            args.push(self.project.root().join("assets.manifest.json").display().to_string());
        }
        let output = self.run_cli(&args)?;
        Ok(engine_result(&output))
    }

    fn model_command(&mut self, operation: &str, arguments: &Json) -> Result<Json, String> {
        let path = require_string(arguments, "path")?;
        let target = self.confine(&path)?;
        let mut args = vec!["model".to_string(), operation.to_string()];
        if operation == "create" {
            let shape = require_string(arguments, "shape")?;
            args.push(shape);
            args.push(target.display().to_string());
        } else {
            args.push(target.display().to_string());
        }
        args.push("--json".to_string());
        let output = self.run_cli(&args)?;
        Ok(engine_result(&output))
    }

    fn build_engine(&mut self, arguments: &Json) -> Result<Json, String> {
        let preset = arguments
            .get("preset")
            .and_then(Json::as_str)
            .unwrap_or("release")
            .to_string();
        if !matches!(preset.as_str(), "release" | "dev" | "debug" | "relwithdebinfo") {
            return Err(format!("unknown CMake preset '{preset}'"));
        }
        let cmake = which_cmake()
            .ok_or_else(|| "cmake was not found on PATH; install CMake 3.20 or newer".to_string())?;
        let root = self.project.root().to_path_buf();
        let configure = process::run(
            &cmake,
            &[
                "--preset".to_string(),
                preset.clone(),
                "-DNEON_BUILD_TESTS=ON".to_string(),
            ],
            &root,
            Some(Duration::from_secs(600)),
        )
        .map_err(|error| format!("could not run cmake: {error}"))?;
        if !configure.success() {
            return Err(format!(
                "cmake configure failed: {}",
                first_meaningful_line(&configure)
            ));
        }
        let build = process::run(
            &cmake,
            &[
                "--build".to_string(),
                "--preset".to_string(),
                preset.clone(),
                "--parallel".to_string(),
            ],
            &root,
            Some(Duration::from_secs(1800)),
        )
        .map_err(|error| format!("could not run cmake: {error}"))?;
        Ok(Json::obj([
            ("ok", Json::Bool(build.success())),
            ("preset", Json::from(preset)),
            ("exit_code", Json::from(build.code.unwrap_or(-1) as i64)),
            ("duration_ms", Json::from(build.duration.as_millis() as u64)),
            ("stdout_tail", Json::from(tail(&build.stdout, 40))),
            ("stderr_tail", Json::from(tail(&build.stderr, 40))),
        ]))
    }

    fn engine_command(&mut self, args: &[&str]) -> Result<Json, String> {
        let args: Vec<String> = args.iter().map(|value| value.to_string()).collect();
        let output = self.run_cli(&args)?;
        Ok(engine_result(&output))
    }

    // -- helpers ----------------------------------------------------------

    fn has_cli(&self) -> bool {
        self.runner.available()
    }

    fn run_cli(&self, args: &[String]) -> Result<Output, String> {
        self.runner.run(args)
    }

    fn confine(&self, path: &str) -> Result<PathBuf, String> {
        self.project.resolve(path)
    }

    fn open_scene_for_edit(&mut self, arguments: &Json) -> Result<(PathBuf, Scene), String> {
        let path = require_string(arguments, "path")?;
        let target = self.confine(&path)?;
        let open = self
            .open_scene
            .clone()
            .ok_or_else(|| {
                "no scene is open; call scene_create or scene_open first, verify ok=true, then edit"
                    .to_string()
            })?;
        if open != target {
            return Err(format!(
                "requested scene {} is not the open scene {}; call scene_open first",
                target.display(),
                open.display()
            ));
        }
        let scene = read_scene(&target)?;
        Ok((target, scene))
    }

    fn write_scene_validated(&mut self, target: &Path, scene: &Scene) -> Result<Json, String> {
        let problems = scene.validate();
        if !problems.is_empty() {
            return Ok(Json::obj([
                ("ok", Json::Bool(false)),
                ("error", Json::from("scene failed local validation; file left unchanged")),
                (
                    "problems",
                    Json::Array(problems.into_iter().map(Json::from).collect()),
                ),
            ]));
        }
        let temporary = temporary_scene_path(target);
        let temporary_for_write = temporary.clone();
        {
            let text = scene.to_pretty_string();
            std::fs::write(&temporary_for_write, text)
                .map_err(|error| format!("could not write temporary scene: {error}"))?;
        }
        if self.has_cli() {
            let args = vec![
                "scene".to_string(),
                "validate".to_string(),
                temporary.display().to_string(),
                "--json".to_string(),
            ];
            let output = self.run_cli(&args)?;
            if !output.success() {
                let _ = std::fs::remove_file(&temporary);
                return Ok(Json::obj([
                    ("ok", Json::Bool(false)),
                    (
                        "error",
                        Json::from("engine rejected the edited scene; file left unchanged"),
                    ),
                    ("validation", engine_result(&output)),
                ]));
            }
        }
        std::fs::rename(&temporary, target)
            .map_err(|error| format!("could not replace {}: {error}", target.display()))?;
        Ok(Json::obj([
            ("ok", Json::Bool(true)),
            ("path", Json::from(target.display().to_string())),
            ("entity_count", Json::from(scene.entities.len())),
        ]))
    }
}

fn definition(name: &str, description: &str, properties: Json, required: &[&str]) -> Json {
    let mut schema = Json::obj([("type", Json::from("object"))]);
    schema.set("properties", properties);
    if !required.is_empty() {
        schema.set(
            "required",
            Json::Array(required.iter().map(|value| Json::from(*value)).collect()),
        );
    }
    schema.set("additionalProperties", Json::Bool(false));
    Json::obj([
        ("name", Json::from(name)),
        ("description", Json::from(description)),
        ("inputSchema", schema),
    ])
}

fn vec3_schema() -> Json {
    Json::obj([
        ("type", Json::from("array")),
        ("items", Json::obj([("type", Json::from("number"))])),
        ("minItems", Json::Number(3.0)),
        ("maxItems", Json::Number(3.0)),
        ("description", Json::from("three numbers [x, y, z]")),
    ])
}

fn vec4_schema() -> Json {
    Json::obj([
        ("type", Json::from("array")),
        ("items", Json::obj([("type", Json::from("number"))])),
        ("minItems", Json::Number(4.0)),
        ("maxItems", Json::Number(4.0)),
        ("description", Json::from("quaternion [x, y, z, w]")),
    ])
}

/// Builds a modeler node from tool arguments.
fn model_node(kind: PrimitiveKind, arguments: &Json) -> Result<crate::model::Node, String> {
    let mut node = crate::model::Node::new(kind.as_str(), kind);
    if let Some(position) = optional_vec::<3>(arguments, "position")? {
        node.position = position;
    }
    if let Some(scale) = optional_vec::<3>(arguments, "scale")? {
        node.scale = scale;
    }
    if let Some(color) = optional_vec::<3>(arguments, "color")? {
        node.color = color;
    }
    Ok(node)
}

fn require_string(arguments: &Json, key: &str) -> Result<String, String> {
    arguments
        .get(key)
        .and_then(Json::as_str)
        .map(|value| value.to_string())
        .ok_or_else(|| format!("missing required string argument '{key}'"))
}

fn optional_vec<const N: usize>(arguments: &Json, key: &str) -> Result<Option<[f32; N]>, String> {
    match arguments.get(key) {
        None | Some(Json::Null) => Ok(None),
        Some(value) => value
            .as_vec_n::<N>()
            .map(Some)
            .ok_or_else(|| format!("'{key}' must be an array of {N} finite numbers")),
    }
}

fn validate_entity_name(name: &str) -> Result<(), String> {
    if name.trim().is_empty() {
        return Err("name must not be empty".to_string());
    }
    if name.chars().count() > 64 {
        return Err("name must be at most 64 characters".to_string());
    }
    if name.chars().any(char::is_control) {
        return Err("name must not contain control characters".to_string());
    }
    Ok(())
}

fn read_scene(path: &Path) -> Result<Scene, String> {
    if !path.is_file() {
        return Err(format!("scene not found: {}", path.display()));
    }
    Scene::load(path).map_err(|error| format!("cannot read {}: {error}", path.display()))
}

fn engine_result(output: &Output) -> Json {
    let mut result = Json::obj([
        ("ok", Json::Bool(output.success())),
        ("exit_code", Json::from(output.code.unwrap_or(-1) as i64)),
        ("duration_ms", Json::from(output.duration.as_millis() as u64)),
        ("command", Json::from(output.command_line.clone())),
    ]);
    if let Some(data) = output.json() {
        result.set("data", data);
    } else {
        result.set("stdout", Json::from(output.stdout.trim()));
    }
    if !output.stderr.trim().is_empty() {
        result.set("stderr", Json::from(output.stderr.trim()));
    }
    if !output.success() {
        result.set("error", Json::from(output.failure_reason()));
    }
    result
}

fn temporary_scene_path(target: &Path) -> PathBuf {
    let name = target
        .file_name()
        .map(|name| name.to_string_lossy().into_owned())
        .unwrap_or_else(|| "scene.json".to_string());
    target.with_file_name(format!(".{name}.tmp"))
}

fn tail(text: &str, lines: usize) -> String {
    let all: Vec<&str> = text.lines().collect();
    let start = all.len().saturating_sub(lines);
    all[start..].join("\n")
}

fn first_meaningful_line(output: &Output) -> String {
    output
        .stderr
        .lines()
        .chain(output.stdout.lines())
        .map(str::trim)
        .find(|line| !line.is_empty())
        .unwrap_or("no output")
        .to_string()
}

fn which_cmake() -> Option<PathBuf> {
    let name = if cfg!(windows) { "cmake.exe" } else { "cmake" };
    if let Some(paths) = std::env::var_os("PATH") {
        for directory in std::env::split_paths(&paths) {
            let candidate = directory.join(name);
            if candidate.is_file() {
                return Some(candidate);
            }
        }
    }
    None
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::process::Stream;
    use std::sync::{Arc, Mutex};

    /// A runner that records commands and returns canned output.
    struct MockRunner {
        calls: Arc<Mutex<Vec<Vec<String>>>>,
        version: String,
    }

    impl MockRunner {
        fn new() -> (Self, Arc<Mutex<Vec<Vec<String>>>>) {
            let calls = Arc::new(Mutex::new(Vec::new()));
            (
                Self {
                    calls: Arc::clone(&calls),
                    version: "NEON Engine 0.1.0".to_string(),
                },
                calls,
            )
        }
    }

    impl Runner for MockRunner {
        fn run(&self, args: &[String]) -> Result<Output, String> {
            self.calls.lock().unwrap().push(args.to_vec());
            let stdout = if args.first().map(String::as_str) == Some("--version") {
                self.version.clone()
            } else if args.len() > 1 && args[0] == "doctor" {
                "{\"engine_version\":\"0.1.0\",\"cpus\":8}".to_string()
            } else {
                "{\"valid\": true}".to_string()
            };
            Ok(Output {
                code: Some(0),
                stdout: stdout.clone(),
                stderr: String::new(),
                timed_out: false,
                duration: Duration::from_millis(4),
                command_line: format!("neon {}", args.join(" ")),
            })
        }

        fn describe(&self) -> String {
            "mock-neon".to_string()
        }
    }

    fn scratch_project(label: &str) -> Project {
        let root = std::env::temp_dir().join(format!(
            "neon-mcp-{label}-{}-{:?}",
            std::process::id(),
            std::thread::current().id()
        ));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("assets")).unwrap();
        std::fs::write(root.join("CMakeLists.txt"), "project(demo)\n").unwrap();
        Project::open(root).unwrap()
    }

    fn server(label: &str) -> (McpServer, Arc<Mutex<Vec<Vec<String>>>>, Project) {
        let project = scratch_project(label);
        let (runner, calls) = MockRunner::new();
        (McpServer::with_runner(project.clone(), Box::new(runner)), calls, project)
    }

    fn request(id: i64, method: &str, params: Json) -> Json {
        Json::obj([
            ("jsonrpc", Json::from("2.0")),
            ("id", Json::Number(id as f64)),
            ("method", Json::from(method)),
            ("params", params),
        ])
    }

    #[test]
    fn studio_tools_build_and_export_a_model() {
        let (mut server, _, project) = server("studio-model");

        let scaffold = server.call_tool(
            "game_scaffold",
            &Json::obj([
                ("name", Json::from("Studio Test")),
                ("path", Json::from("games/studio_test")),
            ]),
        );
        assert!(scaffold.ok, "{}", scaffold.text());
        assert!(project
            .root()
            .join("games/studio_test/assets/level.model.json")
            .is_file());

        let added = server.call_tool(
            "model_primitive",
            &Json::obj([
                ("path", Json::from("games/studio_test/assets/level.model.json")),
                ("primitive", Json::from("cone")),
                (
                    "position",
                    Json::Array(vec![
                        Json::number(1.0),
                        Json::number(2.0),
                        Json::number(0.0),
                    ]),
                ),
            ]),
        );
        assert!(added.ok, "{}", added.text());
        assert_eq!(added.payload.get("nodes").and_then(Json::as_usize), Some(4));

        let listed = server.call_tool(
            "model_list",
            &Json::obj([(
                "path",
                Json::from("games/studio_test/assets/level.model.json"),
            )]),
        );
        assert!(listed.ok, "{}", listed.text());
        let nodes = listed
            .payload
            .get("nodes")
            .and_then(Json::as_array)
            .expect("nodes array");
        assert_eq!(nodes.len(), 4);
        assert!(listed
            .payload
            .get("triangles")
            .and_then(Json::as_usize)
            .unwrap_or(0)
            > 0);

        let exported = server.call_tool(
            "model_export",
            &Json::obj([(
                "path",
                Json::from("games/studio_test/assets/level.model.json"),
            )]),
        );
        assert!(exported.ok, "{}", exported.text());
        let obj = exported
            .payload
            .get("obj")
            .and_then(Json::as_str)
            .unwrap_or_default()
            .to_string();
        assert!(std::path::Path::new(&obj).is_file());

        let preview = server.call_tool(
            "game_preview",
            &Json::obj([
                ("width", Json::number(64.0)),
                ("height", Json::number(40.0)),
                ("out", Json::from("dist/preview.png")),
            ]),
        );
        assert!(preview.ok, "{}", preview.text());
        assert!(project.root().join("dist/preview.png").is_file());
    }

    #[test]
    fn unknown_primitives_and_missing_files_are_refused() {
        let (mut server, _, _) = server("studio-refuse");
        let bad = server.call_tool(
            "model_primitive",
            &Json::obj([
                ("path", Json::from("assets/nope.model.json")),
                ("primitive", Json::from("blob")),
            ]),
        );
        assert!(!bad.ok);
        let missing = server.call_tool(
            "model_list",
            &Json::obj([("path", Json::from("assets/nope.model.json"))]),
        );
        assert!(!missing.ok);
    }

    #[test]
    fn log_diagnose_explains_a_failure() {
        let (mut server, _, _) = server("studio-log");
        let outcome = server.call_tool(
            "log_diagnose",
            &Json::obj([(
                "text",
                Json::from("building\nwarning: slow\nerror: link failed\n"),
            )]),
        );
        assert!(outcome.ok);
        assert_eq!(outcome.payload.get("errors").and_then(Json::as_usize), Some(1));
        assert_eq!(
            outcome.payload.get("warnings").and_then(Json::as_usize),
            Some(1)
        );
        assert_eq!(
            outcome.payload.get("first_failure").and_then(Json::as_str),
            Some("error: link failed")
        );
    }

    #[test]
    fn answers_initialize() {
        let (mut server, _, _) = server("init");
        let response = server
            .handle(&request(1, "initialize", Json::object()))
            .expect("initialize must answer");
        let result = response.get("result").unwrap();
        assert_eq!(
            result.get("protocolVersion").and_then(Json::as_str),
            Some(PROTOCOL_VERSION)
        );
        assert_eq!(
            result
                .get("serverInfo")
                .and_then(|info| info.get("name"))
                .and_then(Json::as_str),
            Some("neon-mcp")
        );
        assert!(result.get("capabilities").and_then(|c| c.get("tools")).is_some());
    }

    #[test]
    fn ignores_notifications() {
        let (mut server, _, _) = server("notify");
        let notification = Json::obj([
            ("jsonrpc", Json::from("2.0")),
            ("method", Json::from("notifications/initialized")),
        ]);
        assert!(server.handle(&notification).is_none());
    }

    #[test]
    fn lists_tools_with_schemas() {
        let (mut server, _, _) = server("list");
        let response = server
            .handle(&request(2, "tools/list", Json::object()))
            .unwrap();
        let tools = response
            .get("result")
            .and_then(|result| result.get("tools"))
            .and_then(Json::as_array)
            .unwrap();
        assert!(tools.len() > 20, "expected a full tool surface");
        for tool in tools {
            assert!(tool.get("name").and_then(Json::as_str).is_some());
            assert!(tool.get("description").and_then(Json::as_str).is_some());
            assert_eq!(
                tool.get("inputSchema")
                    .and_then(|schema| schema.get("type"))
                    .and_then(Json::as_str),
                Some("object")
            );
        }
        let names: Vec<&str> = tools
            .iter()
            .filter_map(|tool| tool.get("name").and_then(Json::as_str))
            .collect();
        for expected in [
            "engine_version",
            "scene_create",
            "scene_add_entity",
            "run_tests",
            "build_engine",
            "model_primitive",
            "game_scaffold",
            "game_preview",
        ] {
            assert!(names.contains(&expected), "missing tool {expected}");
        }
    }

    #[test]
    fn rejects_unknown_methods() {
        let (mut server, _, _) = server("unknown");
        let response = server.handle(&request(3, "nope/nope", Json::object())).unwrap();
        let error = response.get("error").unwrap();
        assert_eq!(error.get("code").and_then(Json::as_i64), Some(-32601));
    }

    #[test]
    fn calls_engine_version_through_the_runner() {
        let (mut server, calls, _) = server("version");
        let params = Json::obj([
            ("name", Json::from("engine_version")),
            ("arguments", Json::object()),
        ]);
        let response = server.handle(&request(4, "tools/call", params)).unwrap();
        let result = response.get("result").unwrap();
        assert_eq!(result.get("isError").and_then(Json::as_bool), Some(false));
        let calls = calls.lock().unwrap();
        assert_eq!(calls.len(), 1);
        assert_eq!(calls[0], vec!["--version".to_string()]);
    }

    #[test]
    fn scene_lifecycle_is_strict() {
        let (mut server, _, project) = server("lifecycle");
        // Editing before opening must fail, and must not touch the disk.
        let outcome = server.call_tool(
            "scene_add_entity",
            &Json::obj([
                ("path", Json::from("assets/level.scene.json")),
                ("name", Json::from("Cube")),
            ]),
        );
        assert!(!outcome.ok);
        assert!(!project.root().join("assets/level.scene.json").exists());

        let created = server.call_tool(
            "scene_create",
            &Json::obj([
                ("name", Json::from("Level")),
                ("path", Json::from("assets/level.scene.json")),
            ]),
        );
        // The mock engine does not write files, so create the document here.
        if !created.ok {
            panic!("scene_create failed: {}", created.text());
        }
        let target = project.root().join("assets/level.scene.json");
        if !target.exists() {
            Scene::new("Level").save_atomic(&target).unwrap();
        }

        let added = server.call_tool(
            "scene_add_entity",
            &Json::obj([
                ("path", Json::from("assets/level.scene.json")),
                ("name", Json::from("Cube")),
                (
                    "position",
                    Json::Array(vec![
                        Json::Number(1.0),
                        Json::Number(2.0),
                        Json::Number(3.0),
                    ]),
                ),
            ]),
        );
        assert!(added.ok, "{}", added.text());

        let loaded = Scene::load(&target).unwrap();
        assert_eq!(loaded.entities.len(), 1);
        assert_eq!(loaded.entities[0].name, "Cube");
        assert_eq!(loaded.entities[0].transform.position, [1.0, 2.0, 3.0]);

        // A different scene than the open one is refused.
        let other = server.call_tool(
            "scene_add_entity",
            &Json::obj([
                ("path", Json::from("assets/other.scene.json")),
                ("name", Json::from("Cube")),
            ]),
        );
        assert!(!other.ok);
        assert!(other.text().contains("not the open scene"));
    }

    #[test]
    fn rejects_paths_outside_the_project() {
        let (mut server, _, _) = server("confine");
        let outcome = server.call_tool(
            "scene_open",
            &Json::obj([("path", Json::from("../escape.scene.json"))]),
        );
        assert!(!outcome.ok);
        assert!(outcome.text().contains("outside the project"));
    }

    #[test]
    fn reports_project_information() {
        let (mut server, _, _) = server("info");
        let outcome = server.call_tool("project_info", &Json::object());
        assert!(outcome.ok);
        assert_eq!(
            outcome.payload.get("ok").and_then(Json::as_bool),
            Some(true)
        );
        assert_eq!(
            outcome.payload.get("name").and_then(Json::as_str),
            Some(server.project().name().as_str())
        );
    }

    #[test]
    fn unknown_tool_is_a_structured_failure() {
        let (mut server, _, _) = server("unknown-tool");
        let outcome = server.call_tool("teleport", &Json::object());
        assert!(!outcome.ok);
        assert!(outcome.text().contains("unknown tool"));
    }

    #[test]
    fn validates_arguments() {
        let (mut server, _, _) = server("args");
        let outcome = server.call_tool("scene_create", &Json::object());
        assert!(!outcome.ok);
        assert!(outcome.text().contains("missing required string argument"));
    }

    #[test]
    fn engine_results_include_parsed_json() {
        let (mut server, _, _) = server("doctor");
        let outcome = server.call_tool("doctor", &Json::object());
        assert!(outcome.ok);
        assert_eq!(
            outcome
                .payload
                .get("data")
                .and_then(|data| data.get("cpus"))
                .and_then(Json::as_i64),
            Some(8)
        );
    }

    #[test]
    fn tracks_recent_calls() {
        let (mut server, _, _) = server("recent");
        server.call_tool("engine_version", &Json::object());
        server.call_tool("project_info", &Json::object());
        assert_eq!(server.recent_calls()[0], "project_info");
    }

    #[test]
    fn missing_cli_is_reported_cleanly() {
        struct Failing;
        impl Runner for Failing {
            fn run(&self, _args: &[String]) -> Result<Output, String> {
                Err("neon CLI not found".to_string())
            }
            fn describe(&self) -> String {
                "<unavailable>".to_string()
            }
        }
        let project = scratch_project("no-cli");
        let mut server = McpServer::with_runner(project, Box::new(Failing));
        let outcome = server.call_tool("engine_version", &Json::object());
        assert!(!outcome.ok);
        assert!(outcome.text().contains("neon CLI not found"));
        assert_eq!(
            outcome.payload.get("ok").and_then(Json::as_bool),
            Some(false)
        );
    }

    #[test]
    fn out_of_range_audio_duration_is_rejected() {
        let (mut server, calls, _) = server("audio");
        let outcome = server.call_tool("audio_test", &Json::obj([("seconds", Json::Number(45.0))]));
        assert!(!outcome.ok);
        assert!(calls.lock().unwrap().is_empty(), "no CLI call should happen");
    }

    #[test]
    fn stream_enum_is_used_by_output_helpers() {
        // Guard against accidental removal of the public Stream enum.
        let line = crate::process::LogLine {
            stream: Stream::Stderr,
            text: "boom".to_string(),
        };
        assert_eq!(line.stream, Stream::Stderr);
    }
}
