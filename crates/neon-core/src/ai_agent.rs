//! OpenAI-compatible AI coding agent protocol, tool schemas, and safe path helpers.
//!
//! Supports any OpenAI-compatible `/chat/completions` and `/models` endpoint:
//! OpenAI, OpenRouter, Groq, DeepSeek, Together, Ollama, LM Studio, vLLM, etc.
//! Dependency-free: uses [`crate::Json`] only.

use crate::Json;
use std::path::{Component, Path, PathBuf};

/// Normalizes a user-entered Base URL so appending `/chat/completions` or `/models` works cleanly.
///
/// Examples:
/// - `"https://api.openai.com"` -> `"https://api.openai.com/v1"`
/// - `"https://api.openai.com/v1/"` -> `"https://api.openai.com/v1"`
/// - `"http://localhost:11434"` -> `"http://localhost:11434/v1"`
/// - `"https://openrouter.ai/api/v1"` -> `"https://openrouter.ai/api/v1"`
/// - `"https://generativelanguage.googleapis.com/v1beta/openai"` -> preserved verbatim
pub fn normalize_base_url(raw: &str) -> String {
    let trimmed = raw.trim().trim_end_matches('/');
    if trimmed.is_empty() {
        return "https://api.openai.com/v1".to_string();
    }
    let lower = trimmed.to_ascii_lowercase();
    let has_version_or_api = lower.ends_with("/v1")
        || lower.ends_with("/v2")
        || lower.ends_with("/v3")
        || lower.ends_with("/openai")
        || lower.contains("/v1/")
        || lower.contains("/api/v");
    if has_version_or_api {
        trimmed.to_string()
    } else {
        format!("{trimmed}/v1")
    }
}

/// Validates and joins a relative project path safely inside `root`.
/// Rejects empty paths, absolute paths, `..` traversal, and `.git` mutations.
pub fn resolve_safe_path(root: &Path, rel: &str, allow_git_read: bool) -> Result<PathBuf, String> {
    let clean = rel.trim().replace('\\', "/");
    let clean = clean.strip_prefix("./").unwrap_or(&clean);
    if clean.is_empty() {
        return Err("path must not be empty".to_string());
    }
    let p = Path::new(clean);
    if p.is_absolute() {
        return Err(format!("absolute paths are not allowed: '{rel}'"));
    }
    let mut normalized = PathBuf::new();
    for comp in p.components() {
        match comp {
            Component::CurDir => {}
            Component::Normal(seg) => {
                let s = seg.to_string_lossy();
                if !allow_git_read && s == ".git" {
                    return Err("access to .git directory is blocked".to_string());
                }
                normalized.push(seg);
            }
            Component::ParentDir => {
                return Err(format!("path traversal '..' is not allowed: '{rel}'"));
            }
            _ => return Err(format!("invalid path component in '{rel}'")),
        }
    }
    if normalized.as_os_str().is_empty() {
        return Err("path must resolve inside project root".to_string());
    }
    Ok(root.join(normalized))
}

/// Returns a curl config payload suitable for `curl -K -` so API keys never appear in argv.
pub fn build_curl_config(url: &str, api_key: &str, body_path: Option<&Path>, timeout_secs: u32) -> String {
    let esc = |s: &str| {
        s.replace('\\', "\\\\")
            .replace('"', "\\\"")
            .replace('\n', "")
            .replace('\r', "")
    };
    let mut cfg = String::new();
    cfg.push_str(&format!("url = \"{}\"\n", esc(url)));
    cfg.push_str(&format!("max-time = {}\n", timeout_secs.clamp(5, 180)));
    cfg.push_str("connect-timeout = 15\n");
    cfg.push_str("silent\n");
    cfg.push_str("show-error\n");
    cfg.push_str("location\n");
    cfg.push_str("header = \"Content-Type: application/json\"\n");
    cfg.push_str("header = \"Accept: application/json\"\n");
    let key = api_key.trim();
    if !key.is_empty() {
        cfg.push_str(&format!("header = \"Authorization: Bearer {}\"\n", esc(key)));
    }
    if let Some(path) = body_path {
        cfg.push_str("request = \"POST\"\n");
        let p = path.to_string_lossy();
        cfg.push_str(&format!("data-binary = \"@{}\"\n", esc(&p)));
    } else {
        cfg.push_str("request = \"GET\"\n");
    }
    cfg
}

/// Default system prompt guiding the OpenAI-compatible agent to code games inside NEON IDE.
pub fn default_system_prompt(project_name: &str, scene_path: &str) -> String {
    format!(
        "You are the NEON IDE AI Game Coding Agent inside project '{project_name}'.\n\
         The active scene file is '{scene_path}'.\n\
         You can directly inspect, create, and edit game files (C++, headers, GLSL shaders, \
         .scene.json levels, .triggers.json logic graphs, NPC configs, and assets) using your tools.\n\
         Workflow:\n\
         1. Inspect relevant files first with list_files / read_file / search_files before editing.\n\
         2. Make clean, minimal, working edits with edit_file or write_file.\n\
         3. For NPCs, playtesting, profiling, or 8 GB / iGPU tuning, use create_npc, run_playtest, get_profiler, and run_auto_tuner.\n\
         4. Summarize exactly which files you created or changed and any next step the user can click or test.\n\
         Keep responses concise, practical, and grounded in tool output."
    )
}

fn fn_tool(name: &str, description: &str, props: Json, required: &[&str]) -> Json {
    Json::obj([
        ("type", "function".into()),
        (
            "function",
            Json::obj([
                ("name", name.into()),
                ("description", description.into()),
                (
                    "parameters",
                    Json::obj([
                        ("type", "object".into()),
                        ("properties", props),
                        (
                            "required",
                            Json::Array(required.iter().map(|s| Json::from(*s)).collect()),
                        ),
                    ]),
                ),
            ]),
        ),
    ])
}

/// OpenAI function-calling tool definitions exposed to the coding agent.
pub fn tool_definitions() -> Json {
    Json::Array(vec![
        fn_tool(
            "list_files",
            "List files and directories inside the open NEON game project.",
            Json::obj([(
                "path",
                Json::obj([
                    ("type", "string".into()),
                    ("description", "Optional relative directory path; omit for project root.".into()),
                ]),
            )]),
            &[],
        ),
        fn_tool(
            "read_file",
            "Read text contents of a project file with optional 1-indexed line range.",
            Json::obj([
                (
                    "path",
                    Json::obj([
                        ("type", "string".into()),
                        ("description", "Relative path inside project.".into()),
                    ]),
                ),
                (
                    "start_line",
                    Json::obj([("type", "integer".into()), ("description", "Optional start line (1-based).".into())]),
                ),
                (
                    "end_line",
                    Json::obj([("type", "integer".into()), ("description", "Optional end line (1-based).".into())]),
                ),
            ]),
            &["path"],
        ),
        fn_tool(
            "write_file",
            "Create or completely overwrite a text file inside the project (C++, headers, JSON scenes, triggers, shaders, docs).",
            Json::obj([
                ("path", Json::obj([("type", "string".into()), ("description", "Relative path inside project.".into())])),
                ("content", Json::obj([("type", "string".into()), ("description", "Full file content to write.".into())])),
            ]),
            &["path", "content"],
        ),
        fn_tool(
            "edit_file",
            "Replace an exact unique substring inside an existing project file.",
            Json::obj([
                ("path", Json::obj([("type", "string".into()), ("description", "Relative path inside project.".into())])),
                ("old_text", Json::obj([("type", "string".into()), ("description", "Exact existing text to replace.".into())])),
                ("new_text", Json::obj([("type", "string".into()), ("description", "Replacement text.".into())])),
            ]),
            &["path", "old_text", "new_text"],
        ),
        fn_tool(
            "search_files",
            "Search for a case-insensitive substring across text files in the project.",
            Json::obj([(
                "query",
                Json::obj([("type", "string".into()), ("description", "Search text.".into())]),
            )]),
            &["query"],
        ),
        fn_tool(
            "create_npc",
            "Generate a procedural NPC model/metadata and spawn it into the active scene.",
            Json::obj([
                ("name", Json::obj([("type", "string".into()), ("description", "NPC display name.".into())])),
                ("preset", Json::obj([("type", "string".into()), ("description", "Preset id: villager, guard, merchant, mage, robot, boss.".into())])),
                ("behavior", Json::obj([("type", "string".into()), ("description", "idle, patrol, guard, follow, or vendor.".into())])),
                ("x", Json::obj([("type", "number".into()), ("description", "Spawn X coordinate.".into())])),
                ("y", Json::obj([("type", "number".into()), ("description", "Spawn Y coordinate.".into())])),
                ("z", Json::obj([("type", "number".into()), ("description", "Spawn Z coordinate.".into())])),
                ("dialogue", Json::obj([("type", "string".into()), ("description", "Starter dialogue line.".into())])),
            ]),
            &["name"],
        ),
        fn_tool(
            "run_playtest",
            "Run the Auto Playtest & Bug-Hunter Agent on the active scene, NPCs, triggers, and frame times.",
            Json::obj([(
                "sim_ticks",
                Json::obj([("type", "integer".into()), ("description", "Simulation ticks (10..600, default 120).".into())]),
            )]),
            &[],
        ),
        fn_tool(
            "get_profiler",
            "Read the live Frame-Time & Memory Profiler snapshot (FPS, avg/p95 ms, draw calls, instanced count, render scale, RAM).",
            Json::object(),
            &[],
        ),
        fn_tool(
            "run_auto_tuner",
            "Analyze or apply Low-Spec Auto-Tuner optimizations for 8 GB / integrated-GPU laptops.",
            Json::obj([
                ("apply", Json::obj([("type", "boolean".into()), ("description", "If true, apply all safe optimizations immediately.".into())])),
                ("target_fps", Json::obj([("type", "number".into()), ("description", "Target FPS (default 60).".into())])),
            ]),
            &[],
        ),
        fn_tool(
            "run_mcp_tool",
            "Invoke one of NEON IDE's built-in MCP engine/scene tools by name.",
            Json::obj([
                ("name", Json::obj([("type", "string".into()), ("description", "MCP tool name.".into())])),
                ("arguments_json", Json::obj([("type", "string".into()), ("description", "JSON object string of arguments.".into())])),
            ]),
            &["name"],
        ),
    ])
}

/// One requested tool invocation parsed from an OpenAI-compatible response.
#[derive(Debug, Clone)]
pub struct ToolCall {
    pub id: String,
    pub name: String,
    pub arguments_raw: String,
}

impl ToolCall {
    pub fn parsed_args(&self) -> Json {
        if self.arguments_raw.trim().is_empty() {
            return Json::object();
        }
        Json::parse(&self.arguments_raw).unwrap_or_else(|_| Json::object())
    }
}

/// Parsed assistant reply from `/chat/completions`.
#[derive(Debug, Clone)]
pub struct AssistantReply {
    pub content: String,
    pub tool_calls: Vec<ToolCall>,
    pub finish_reason: String,
    pub model: String,
}

/// Builds an OpenAI-compatible `/chat/completions` JSON request body.
pub fn build_chat_request(
    model: &str,
    messages: &[Json],
    temperature: f32,
    use_tools: bool,
) -> Json {
    let mut body = Json::obj([
        ("model", model.trim().into()),
        ("messages", Json::Array(messages.to_vec())),
        ("temperature", Json::number(temperature.clamp(0.0, 2.0) as f64)),
    ]);
    if use_tools {
        body.set("tools", tool_definitions());
        body.set("tool_choice", "auto".into());
    }
    body
}

/// Extracts a clean sorted list of model IDs from `GET {base_url}/models`.
pub fn parse_models_response(raw_json: &str) -> Result<Vec<String>, String> {
    let root = Json::parse(raw_json).map_err(|e| format!("Invalid JSON from /models: {e}"))?;
    if let Some(err) = extract_api_error(&root) {
        return Err(err);
    }
    let mut ids = Vec::new();
    if let Some(arr) = root.get("data").and_then(Json::as_array) {
        for item in arr {
            if let Some(id) = item.get("id").and_then(Json::as_str) {
                let s = id.trim();
                if !s.is_empty() {
                    ids.push(s.to_string());
                }
            }
        }
    } else if let Some(arr) = root.get("models").and_then(Json::as_array) {
        for item in arr {
            if let Some(id) = item.get("id").or_else(|| item.get("name")).and_then(Json::as_str) {
                let s = id.trim();
                if !s.is_empty() {
                    ids.push(s.to_string());
                }
            }
        }
    }
    ids.sort();
    ids.dedup();
    Ok(ids)
}

fn extract_api_error(root: &Json) -> Option<String> {
    if let Some(err) = root.get("error") {
        if let Some(msg) = err.get("message").and_then(Json::as_str) {
            return Some(format!("API error: {msg}"));
        }
        if let Some(msg) = err.as_str() {
            return Some(format!("API error: {msg}"));
        }
        return Some(format!("API error: {}", err.to_compact_string()));
    }
    if let Some(msg) = root.get("detail").and_then(Json::as_str) {
        return Some(format!("API error: {msg}"));
    }
    None
}

/// Fallback extractor for local models that print a ```json {"tool": "...", "arguments": {...}} ``` block.
fn extract_fallback_tool_calls(content: &str) -> Vec<ToolCall> {
    let mut calls = Vec::new();
    let mut rest = content;
    let mut idx = 0usize;
    while let Some(start) = rest.find("```json") {
        let after = &rest[start + 7..];
        let Some(end) = after.find("```") else {
            break;
        };
        let snippet = after[..end].trim();
        if let Ok(val) = Json::parse(snippet) {
            let name = val
                .get("tool")
                .or_else(|| val.get("name"))
                .and_then(Json::as_str);
            if let Some(name) = name {
                let args = val
                    .get("arguments")
                    .or_else(|| val.get("parameters"))
                    .cloned()
                    .unwrap_or_else(Json::object);
                idx += 1;
                calls.push(ToolCall {
                    id: format!("fallback_call_{idx}"),
                    name: name.to_string(),
                    arguments_raw: args.to_compact_string(),
                });
            }
        }
        rest = &after[end + 3..];
    }
    calls
}

/// Parses an OpenAI-compatible `/chat/completions` JSON response.
pub fn parse_chat_response(raw_json: &str) -> Result<AssistantReply, String> {
    let root = Json::parse(raw_json)
        .map_err(|e| format!("Invalid JSON from /chat/completions: {e}"))?;
    if let Some(err) = extract_api_error(&root) {
        return Err(err);
    }
    let model = root
        .get("model")
        .and_then(Json::as_str)
        .unwrap_or("")
        .to_string();
    let choice = root
        .get("choices")
        .and_then(Json::as_array)
        .and_then(|c| c.first())
        .ok_or_else(|| "Response missing choices[0]".to_string())?;
    let finish_reason = choice
        .get("finish_reason")
        .and_then(Json::as_str)
        .unwrap_or("stop")
        .to_string();
    let msg = choice
        .get("message")
        .ok_or_else(|| "Response choice missing message".to_string())?;

    let content = match msg.get("content") {
        Some(Json::String(s)) => s.clone(),
        Some(Json::Array(parts)) => parts
            .iter()
            .filter_map(|p| p.get("text").and_then(Json::as_str))
            .collect::<Vec<_>>()
            .join("\n"),
        _ => String::new(),
    };

    let mut tool_calls = Vec::new();
    if let Some(arr) = msg.get("tool_calls").and_then(Json::as_array) {
        for (i, tc) in arr.iter().enumerate() {
            let id = tc
                .get("id")
                .and_then(Json::as_str)
                .map(|s| s.to_string())
                .unwrap_or_else(|| format!("call_{}", i + 1));
            if let Some(fun) = tc.get("function") {
                if let Some(name) = fun.get("name").and_then(Json::as_str) {
                    let arguments_raw = match fun.get("arguments") {
                        Some(Json::String(s)) => s.clone(),
                        Some(other) => other.to_compact_string(),
                        None => "{}".to_string(),
                    };
                    tool_calls.push(ToolCall {
                        id,
                        name: name.to_string(),
                        arguments_raw,
                    });
                }
            }
        }
    }
    if tool_calls.is_empty() && !content.is_empty() {
        tool_calls = extract_fallback_tool_calls(&content);
    }

    Ok(AssistantReply {
        content,
        tool_calls,
        finish_reason,
        model,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn normalizes_openai_compatible_base_urls() {
        assert_eq!(normalize_base_url(""), "https://api.openai.com/v1");
        assert_eq!(normalize_base_url("https://api.openai.com"), "https://api.openai.com/v1");
        assert_eq!(normalize_base_url("https://api.openai.com/v1/"), "https://api.openai.com/v1");
        assert_eq!(normalize_base_url("http://localhost:11434"), "http://localhost:11434/v1");
        assert_eq!(normalize_base_url("https://openrouter.ai/api/v1/"), "https://openrouter.ai/api/v1");
        assert_eq!(
            normalize_base_url("https://generativelanguage.googleapis.com/v1beta/openai/"),
            "https://generativelanguage.googleapis.com/v1beta/openai"
        );
    }

    #[test]
    fn rejects_unsafe_paths_and_allows_project_files() {
        let root = Path::new("/tmp/neon_proj");
        assert_eq!(resolve_safe_path(root, "src/main.cpp", false).unwrap(), root.join("src/main.cpp"));
        assert!(resolve_safe_path(root, "../secret.txt", false).is_err());
        assert!(resolve_safe_path(root, "/etc/passwd", false).is_err());
        assert!(resolve_safe_path(root, ".git/config", false).is_err());
        assert!(resolve_safe_path(root, "", false).is_err());
    }

    #[test]
    fn parses_native_openai_tool_calls() {
        let raw = r#"{
            "model": "gpt-4o-mini",
            "choices": [{
                "finish_reason": "tool_calls",
                "message": {
                    "role": "assistant",
                    "content": "",
                    "tool_calls": [{
                        "id": "call_123",
                        "type": "function",
                        "function": {
                            "name": "write_file",
                            "arguments": "{\"path\":\"src/hero.cpp\",\"content\":\"int hp=100;\"}"
                        }
                    }]
                }
            }]
        }"#;
        let reply = parse_chat_response(raw).unwrap();
        assert_eq!(reply.model, "gpt-4o-mini");
        assert_eq!(reply.tool_calls.len(), 1);
        assert_eq!(reply.tool_calls[0].id, "call_123");
        assert_eq!(reply.tool_calls[0].name, "write_file");
        let args = reply.tool_calls[0].parsed_args();
        assert_eq!(args.get("path").and_then(Json::as_str), Some("src/hero.cpp"));
    }

    #[test]
    fn parses_fallback_json_tool_blocks_for_local_models() {
        let raw = r#"{
            "model": "qwen2.5-coder",
            "choices": [{
                "finish_reason": "stop",
                "message": {
                    "role": "assistant",
                    "content": "Let me inspect the project:\n```json\n{\"tool\":\"list_files\",\"arguments\":{\"path\":\"src\"}}\n```"
                }
            }]
        }"#;
        let reply = parse_chat_response(raw).unwrap();
        assert_eq!(reply.tool_calls.len(), 1);
        assert_eq!(reply.tool_calls[0].name, "list_files");
        assert_eq!(reply.tool_calls[0].parsed_args().get("path").and_then(Json::as_str), Some("src"));
    }

    #[test]
    fn parses_models_list_and_api_errors() {
        let ok = r#"{"data":[{"id":"gpt-4o"},{"id":"deepseek-coder"},{"id":"gpt-4o"}]}"#;
        assert_eq!(parse_models_response(ok).unwrap(), vec!["deepseek-coder", "gpt-4o"]);

        let err = r#"{"error":{"message":"Incorrect API key provided"}}"#;
        assert!(parse_chat_response(err).unwrap_err().contains("Incorrect API key"));
    }

    #[test]
    fn builds_curl_config_without_exposing_key_in_argv() {
        let cfg = build_curl_config("https://api.openai.com/v1/chat/completions", "sk-test-123", Some(Path::new("/tmp/body.json")), 60);
        assert!(cfg.contains("Authorization: Bearer sk-test-123"));
        assert!(cfg.contains("request = \"POST\""));
        assert!(cfg.contains("data-binary = \"@/tmp/body.json\""));
    }
}
