//! Headless self-check for the IDE (`neon-editor --smoke-test`).
//!
//! Runs without a window server so the release pipeline can prove that the
//! editor's model layer — project discovery, the text buffer, syntax
//! highlighting, the viewport projection, the MCP tool surface and the
//! packager — all work on Linux and Windows before an archive is published.

use std::path::PathBuf;
use std::process::ExitCode;
use std::time::Duration;

use neon_core::buffer::{Cursor, TextBuffer};
use neon_core::commands;
use neon_core::highlight::{Highlighter, Language, TokenKind};
use neon_core::json::Json;
use neon_core::mcp::McpServer;
use neon_core::project::Project;
use neon_core::scene::{Scene, Transform};
use neon_core::viewport::{self, Camera, Vec3};
use neon_core::zip::ZipWriter;
use neon_core::{human_bytes, VERSION};

use crate::present::{self, RenderCore};

/// Runs every check and prints a JSON report.
pub fn run(project: &Project, cli: Option<PathBuf>) -> ExitCode {
    let mut checks: Vec<Check> = Vec::new();

    checks.push(Check::info(
        "version",
        format!("neon-editor {VERSION}"),
    ));

    // Project model -------------------------------------------------------
    let files = project.tree();
    checks.push(Check::new(
        "project tree",
        !files.is_empty(),
        format!(
            "{} entries, {} scenes, {} sources",
            files.len(),
            project.scenes().len(),
            project.sources().len()
        ),
    ));

    let escaped = project.resolve("../outside");
    checks.push(Check::new(
        "path confinement",
        escaped.is_err(),
        "paths cannot escape the project root".to_string(),
    ));

    // Editor buffer -------------------------------------------------------
    let mut buffer = TextBuffer::from_text("int main() {\n    return 0;\n}");
    buffer.set_cursor(Cursor::new(1, 0));
    buffer.insert_text("    neon::log(\"hello\");\n");
    let buffer_ok = buffer.text().contains("neon::log(\"hello\")");
    let undo_ok = buffer.undo() && !buffer.text().contains("neon::log");
    checks.push(Check::new(
        "text buffer",
        buffer_ok && undo_ok,
        "insert indentation and undo".to_string(),
    ));

    let temporary = std::env::temp_dir().join(format!("neon-editor-selftest-{}.cpp", std::process::id()));
    let save_ok = buffer.save(Some(&temporary)).is_ok() && temporary.is_file();
    let reload_ok = TextBuffer::load(&temporary)
        .map(|loaded| loaded.text() == buffer.text())
        .unwrap_or(false);
    let _ = std::fs::remove_file(&temporary);
    checks.push(Check::new(
        "file round trip",
        save_ok && reload_ok,
        "save and reload a source file".to_string(),
    ));

    // Syntax highlighting ------------------------------------------------
    let source = "#include <vector>\n// entities\nstruct Entity { int id; };\nint spawn(int n) { return n; }\n";
    let lines: Vec<String> = source.lines().map(|line| line.to_string()).collect();
    let mut highlighter = Highlighter::new(Language::Cpp);
    let highlighted = highlighter.document(&lines);
    let keywords = highlighted
        .iter()
        .flatten()
        .filter(|token| token.kind == TokenKind::Keyword)
        .count();
    let comments = highlighted
        .iter()
        .flatten()
        .filter(|token| token.kind == TokenKind::Comment)
        .count();
    checks.push(Check::new(
        "syntax highlighting",
        keywords >= 1 && comments >= 1 && highlighted.len() == lines.len(),
        format!("{keywords} keywords, {comments} comment runs"),
    ));

    // Viewport projection -------------------------------------------------
    let mut scene = Scene::new("SelfTest");
    scene.add_entity("Cube", Transform::from_position([1.0, 0.0, -2.0]));
    scene.add_entity("Light", Transform::from_position([0.0, 3.0, 0.0]));
    let mut camera = Camera {
        target: Vec3::new(0.0, 0.0, 0.0),
        distance: 9.0,
        ..Camera::default()
    };
    camera.frame(Vec3::new(-4.0, 0.0, -4.0), Vec3::new(4.0, 4.0, 4.0));
    let faces = viewport::scene_faces(&scene, &camera, 1280.0, 720.0);
    let grid = viewport::grid_lines(&camera, 1280.0, 720.0, 20.0, 1.0);
    checks.push(Check::new(
        "3D viewport",
        !faces.is_empty() && !grid.is_empty(),
        format!("{} shaded faces, {} grid lines", faces.len(), grid.len()),
    ));

    // Presentation seam ---------------------------------------------------
    // The frame policy is pure data, so the same code that decides when the
    // IDE paints can be proven headlessly: damage merges, the viewport ring
    // hands frames over without queueing, and an idle editor schedules nothing.
    let mut damage = present::DamageTracker::new(present::Rect::new(0, 0, 1280, 720));
    damage.add(present::Rect::new(10, 10, 100, 20));
    damage.add(present::Rect::new(20, 20, 100, 20));
    let mut ring = present::ViewportRing::new();
    ring.publish(0.0);
    let handed_over = ring.acquire().is_some();
    let mut planner = present::turi::TuriCore::new(present::turi::DetachedSurface::new((1280, 720)));
    let batches = present::batches(&[
        present::Quad {
            layer: present::Layer::Chrome,
            atlas: 0,
        },
        present::Quad {
            layer: present::Layer::Chrome,
            atlas: 0,
        },
        present::Quad {
            layer: present::Layer::Viewport,
            atlas: 0,
        },
    ]);
    let mut scheduler = present::RepaintScheduler::new();
    let idle = scheduler.hint(std::time::Instant::now()) == present::RepaintHint::Idle;
    let mut plan = present::FramePlan {
        size: (1280, 720),
        damage: damage.rects().to_vec(),
        full_redraw: false,
        quads: Vec::new(),
        viewport: ring.latest(),
        viewport_stale: false,
    };
    plan.quads.push(present::Quad {
        layer: present::Layer::Chrome,
        atlas: 0,
    });
    let stats = planner.submit(&plan);
    checks.push(Check::new(
        "present seam",
        handed_over && damage.rects().len() == 1 && batches.len() == 2 && idle && stats.draw_calls == 1,
        format!(
            "{} damage rects, {} batches, {} draw calls, ring {} slots",
            damage.rects().len(),
            batches.len(),
            stats.draw_calls,
            present::RING_SLOTS
        ),
    ));

    // MCP tool surface ----------------------------------------------------
    let mut server = McpServer::with_cli(project.clone(), cli.clone());
    let info = server.call_tool("project_info", &Json::object());
    let tools = McpServer::tool_definitions().len();
    checks.push(Check::new(
        "MCP server",
        info.ok && tools >= 20,
        format!("{tools} tools, bridge {}", server.engine_bridge()),
    ));

    // Command palette ------------------------------------------------------
    let matches = commands::search(commands::COMMANDS, "build");
    checks.push(Check::new(
        "command palette",
        !matches.is_empty() && commands::find("project.build").is_some(),
        format!("{} commands, {} match 'build'", commands::COMMANDS.len(), matches.len()),
    ));

    // Packager -------------------------------------------------------------
    let mut zip = ZipWriter::new();
    zip.add_text("neon-linux-amd64/README.txt", "NEON self-test archive\n");
    let bytes = zip.to_bytes();
    let eocd = bytes.len() >= 22
        && &bytes[bytes.len() - 22..bytes.len() - 18] == &[0x50, 0x4b, 0x05, 0x06];
    checks.push(Check::new(
        "packager",
        eocd,
        format!("archive with {} entry", zip.len()),
    ));

    // Engine CLI -----------------------------------------------------------
    match project.find_cli(cli.as_deref()) {
        Some(path) => {
            let output = neon_core::process::run(
                &path,
                &["--version".to_string()],
                project.root(),
                Some(Duration::from_secs(10)),
            );
            match output {
                Ok(output) if output.success() => checks.push(Check::new(
                    "engine CLI",
                    true,
                    format!("{} → {}", path.display(), output.stdout.trim()),
                )),
                Ok(output) => checks.push(Check::warn(
                    "engine CLI",
                    format!("{} exited with {:?}", path.display(), output.code),
                )),
                Err(error) => checks.push(Check::warn(
                    "engine CLI",
                    format!("cannot run {}: {error}", path.display()),
                )),
            }
        }
        None => checks.push(Check::warn(
            "engine CLI",
            "neon binary not found; build it with cmake and reopen the IDE".to_string(),
        )),
    }

    let failures = checks.iter().filter(|check| !check.ok && !check.warning).count();
    let passed = failures == 0;
    let report = Json::obj([
        ("passed", Json::Bool(passed)),
        ("checks", Json::from(checks.len())),
        ("failures", Json::from(failures)),
        (
            "results",
            Json::Array(
                checks
                    .iter()
                    .map(|check| {
                        Json::obj([
                            ("name", Json::from(check.name.as_str())),
                            ("ok", Json::Bool(check.ok)),
                            ("warning", Json::Bool(check.warning)),
                            ("detail", Json::from(check.detail.as_str())),
                        ])
                    })
                    .collect(),
            ),
        ),
    ]);
    println!("{}", report.to_pretty_string());
    let _ = human_bytes(bytes.len() as u64);
    if passed {
        ExitCode::SUCCESS
    } else {
        ExitCode::FAILURE
    }
}

struct Check {
    name: String,
    ok: bool,
    warning: bool,
    detail: String,
}

impl Check {
    fn new(name: &str, ok: bool, detail: String) -> Self {
        Self {
            name: name.to_string(),
            ok,
            warning: false,
            detail,
        }
    }

    fn warn(name: &str, detail: String) -> Self {
        Self {
            name: name.to_string(),
            ok: true,
            warning: true,
            detail,
        }
    }

    fn info(name: &str, detail: String) -> Self {
        Self::new(name, true, detail)
    }
}
