//! Built-in end-to-end protocol check (`neon-mcp --selftest`).
//!
//! The release pipeline runs this on both platforms: it exercises the JSON-RPC
//! handshake, the tool surface, the scene lifecycle and the safety rails without
//! needing an MCP client, a display or a built engine.

use std::path::PathBuf;
use std::process::ExitCode;

use neon_core::json::Json;
use neon_core::mcp::{McpServer, ToolOutcome};
use neon_core::scene::Scene;
use neon_core::Project;

/// Runs the scripted session and prints a JSON report.
pub fn run() -> ExitCode {
    let mut checks: Vec<(String, bool, String)> = Vec::new();
    let directory = match scratch_directory() {
        Ok(directory) => directory,
        Err(error) => {
            println!(
                "{}",
                Json::obj([
                    ("passed", Json::Bool(false)),
                    ("error", Json::from(error)),
                ])
                .to_pretty_string()
            );
            return ExitCode::FAILURE;
        }
    };

    let project = match create_project(&directory) {
        Ok(project) => project,
        Err(error) => {
            println!(
                "{}",
                Json::obj([
                    ("passed", Json::Bool(false)),
                    ("error", Json::from(error)),
                ])
                .to_pretty_string()
            );
            return ExitCode::FAILURE;
        }
    };

    let mut server = McpServer::with_cli(project.clone(), None);

    // 1. initialize handshake.
    let initialize = server.handle(&request(
        1,
        "initialize",
        Json::obj([
            ("protocolVersion", Json::from("2025-06-18")),
            (
                "clientInfo",
                Json::obj([("name", Json::from("neon-selftest"))]),
            ),
        ]),
    ));
    let negotiated = initialize
        .as_ref()
        .and_then(|response| response.get("result"))
        .and_then(|result| result.get("serverInfo"))
        .and_then(|info| info.get("name"))
        .and_then(Json::as_str)
        .map(|name| name == "neon-mcp")
        .unwrap_or(false);
    checks.push((
        "initialize".to_string(),
        negotiated,
        "server announces itself".to_string(),
    ));

    // 2. notifications must not produce responses.
    let notification = Json::obj([
        ("jsonrpc", Json::from("2.0")),
        ("method", Json::from("notifications/initialized")),
    ]);
    checks.push((
        "notifications".to_string(),
        server.handle(&notification).is_none(),
        "notifications stay silent".to_string(),
    ));

    // 3. tool surface.
    let tools = server
        .handle(&request(2, "tools/list", Json::object()))
        .and_then(|response| response.get("result").cloned())
        .and_then(|result| result.get("tools").cloned())
        .and_then(|tools| tools.as_array().map(|items| items.len()))
        .unwrap_or(0);
    checks.push((
        "tools/list".to_string(),
        tools >= 20,
        format!("{tools} tools published"),
    ));

    // 4. create a scene, add an entity, move it, then read the file back.
    let created = server.call_tool(
        "scene_create",
        &Json::obj([
            ("name", Json::from("SelfTest")),
            ("path", Json::from("assets/selftest.scene.json")),
        ]),
    );
    checks.push((
        "scene_create".to_string(),
        created.ok,
        describe(&created, "scene document created"),
    ));

    let added = server.call_tool(
        "scene_add_entity",
        &Json::obj([
            ("path", Json::from("assets/selftest.scene.json")),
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
    // The engine's `scene create` seeds a "root" entity, so never assume the
    // first numeric handle: use the one the tool reports.
    let handle = added
        .payload
        .get("entity")
        .and_then(|entity| entity.get("handle"))
        .and_then(Json::as_str)
        .unwrap_or("1")
        .to_string();
    checks.push((
        "scene_add_entity".to_string(),
        added.ok,
        describe(&added, "entity added to the open scene"),
    ));

    let moved = server.call_tool(
        "scene_set_entity_transform",
        &Json::obj([
            ("path", Json::from("assets/selftest.scene.json")),
            ("handle", Json::from(handle.as_str())),
            (
                "position",
                Json::Array(vec![
                    Json::Number(4.0),
                    Json::Number(0.0),
                    Json::Number(-2.0),
                ]),
            ),
        ]),
    );
    checks.push((
        "scene_set_entity_transform".to_string(),
        moved.ok,
        describe(&moved, &format!("transform updated for handle {handle}")),
    ));

    let document = project.root().join("assets/selftest.scene.json");
    let reloaded = Scene::load(&document);
    let persisted = reloaded
        .as_ref()
        .map(|scene| {
            scene
                .entities
                .iter()
                .any(|entity| {
                    entity.name == "Cube" && entity.transform.position == [4.0, 0.0, -2.0]
                })
        })
        .unwrap_or(false);
    checks.push((
        "round_trip".to_string(),
        persisted,
        "scene file matches the edits".to_string(),
    ));

    // 5. safety: entity edits against a scene that is not open must fail.
    let rejected = server.call_tool(
        "scene_add_entity",
        &Json::obj([
            ("path", Json::from("assets/other.scene.json")),
            ("name", Json::from("Nope")),
        ]),
    );
    checks.push((
        "open_scene_guard".to_string(),
        !rejected.ok,
        "edits outside the open scene are refused".to_string(),
    ));

    // 6. safety: paths outside the project must fail.
    let escaped = server.call_tool(
        "scene_open",
        &Json::obj([("path", Json::from("../../etc/passwd"))]),
    );
    checks.push((
        "path_confine".to_string(),
        !escaped.ok,
        "paths cannot escape the project".to_string(),
    ));

    // 7. validate the scene we produced.
    let validated = server.call_tool(
        "scene_validate",
        &Json::obj([("path", Json::from("assets/selftest.scene.json"))]),
    );
    checks.push((
        "scene_validate".to_string(),
        validated.ok,
        describe(&validated, "engine (or local fallback) validated the scene"),
    ));

    // 8. the tool-call envelope carries text content.
    let envelope = server
        .handle(&request(
            3,
            "tools/call",
            Json::obj([
                ("name", Json::from("project_info")),
                ("arguments", Json::object()),
            ]),
        ))
        .and_then(|response| response.get("result").cloned())
        .map(|result| {
            result
                .get("content")
                .and_then(Json::as_array)
                .map(|content| !content.is_empty())
                .unwrap_or(false)
        })
        .unwrap_or(false);
    checks.push((
        "tools/call envelope".to_string(),
        envelope,
        "results include text content".to_string(),
    ));

    let _ = std::fs::remove_dir_all(&directory);

    let passed = checks.iter().all(|(_, ok, _)| *ok);
    let report = Json::obj([
        ("passed", Json::Bool(passed)),
        ("checks", Json::from(checks.len())),
        (
            "results",
            Json::Array(
                checks
                    .iter()
                    .map(|(name, ok, detail)| {
                        Json::obj([
                            ("name", Json::from(name.as_str())),
                            ("ok", Json::Bool(*ok)),
                            ("detail", Json::from(detail.as_str())),
                        ])
                    })
                    .collect(),
            ),
        ),
    ]);
    println!("{}", report.to_pretty_string());
    if passed {
        ExitCode::SUCCESS
    } else {
        ExitCode::FAILURE
    }
}

/// Reports the tool payload when a call failed, so the CI log names the real
/// reason instead of only the check that noticed it.
fn describe(outcome: &ToolOutcome, success: &str) -> String {
    if outcome.ok {
        return success.to_string();
    }
    let mut detail = outcome
        .payload
        .get("error")
        .and_then(Json::as_str)
        .map(|text| text.to_string())
        .unwrap_or_else(|| outcome.text());
    for key in ["validation", "problems"] {
        if let Some(value) = outcome.payload.get(key) {
            detail.push_str(&format!(" | {key}: {}", value.to_pretty_string()));
        }
    }
    let mut trimmed: String = detail.chars().take(500).collect();
    if detail.chars().count() > 500 {
        trimmed.push('\u{2026}');
    }
    trimmed
}

fn request(id: i64, method: &str, params: Json) -> Json {
    Json::obj([
        ("jsonrpc", Json::from("2.0")),
        ("id", Json::Number(id as f64)),
        ("method", Json::from(method)),
        ("params", params),
    ])
}

fn scratch_directory() -> Result<PathBuf, String> {
    let directory = std::env::temp_dir().join(format!("neon-mcp-selftest-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&directory);
    std::fs::create_dir_all(&directory)
        .map_err(|error| format!("cannot create {}: {error}", directory.display()))?;
    Ok(directory)
}

fn create_project(directory: &PathBuf) -> Result<Project, String> {
    std::fs::create_dir_all(directory.join("assets"))
        .map_err(|error| format!("cannot create assets directory: {error}"))?;
    std::fs::write(directory.join("CMakeLists.txt"), "project(selftest)\n")
        .map_err(|error| format!("cannot write CMakeLists.txt: {error}"))?;
    Project::open(directory).map_err(|error| format!("cannot open project: {error}"))
}
