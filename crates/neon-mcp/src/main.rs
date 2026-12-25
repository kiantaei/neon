//! `neon-mcp` — the NEON Model Context Protocol server.
//!
//! Transports:
//!
//! * `stdio` (default) — newline delimited JSON-RPC, the transport every MCP
//!   client supports (Claude Code, Claude Desktop, Codex, Cursor, Zed, …).
//! * `--call <tool>` — one-shot tool invocation for scripts and CI.
//! * `--selftest` — a scripted end-to-end protocol check that needs no client
//!   and no display, used by the release pipeline.
//!
//! The protocol implementation lives in `neon_core::mcp` so that the IDE can run
//! exactly the same tool surface in-process.

mod selftest;

use std::io::{self, BufRead, Write};
use std::path::PathBuf;
use std::process::ExitCode;

use neon_core::json::Json;
use neon_core::mcp::{McpServer, PROTOCOL_VERSION};
use neon_core::{Project, VERSION};

const USAGE: &str = "\
neon-mcp - Model Context Protocol server for the NEON engine

USAGE:
    neon-mcp [OPTIONS]
    neon-mcp --call <tool> [--arguments <json>]
    neon-mcp --selftest

OPTIONS:
    --project <DIR>     Project directory (default: $NEON_PROJECT_DIR or the
                        nearest directory containing CMakeLists.txt / engine/)
    --cli <PATH>        Path to the neon engine CLI (default: $NEON_CLI or
                        auto-detected in build/<preset>/)
    --transport <NAME>  stdio (default)
    --list-tools        Print the tool surface as JSON and exit
    --call <TOOL>       Invoke one tool and print its JSON result
    --arguments <JSON>  Arguments for --call (default: {})
    --selftest          Run the built-in end-to-end protocol check
    --version           Print the version and exit
    -h, --help          Print this help and exit

EXAMPLES:
    neon-mcp --project . --list-tools
    neon-mcp --call scene_list --arguments '{}'
    neon-mcp --selftest
";

fn main() -> ExitCode {
    let arguments: Vec<String> = std::env::args().skip(1).collect();
    match run(&arguments) {
        Ok(code) => code,
        Err(message) => {
            eprintln!("neon-mcp: {message}");
            ExitCode::from(2)
        }
    }
}

fn run(arguments: &[String]) -> Result<ExitCode, String> {
    let mut project_dir: Option<PathBuf> = std::env::var_os("NEON_PROJECT_DIR").map(PathBuf::from);
    let mut cli: Option<PathBuf> = std::env::var_os("NEON_CLI").map(PathBuf::from);
    let mut transport = "stdio".to_string();
    let mut list_tools = false;
    let mut call: Option<String> = None;
    let mut call_arguments = Json::object();
    let mut selftest = false;

    let mut index = 0;
    while index < arguments.len() {
        let argument = arguments[index].as_str();
        match argument {
            "-h" | "--help" => {
                println!("{USAGE}");
                return Ok(ExitCode::SUCCESS);
            }
            "--version" | "-V" => {
                println!("neon-mcp {VERSION} (MCP {PROTOCOL_VERSION})");
                return Ok(ExitCode::SUCCESS);
            }
            "--project" => {
                index += 1;
                project_dir = Some(PathBuf::from(required(arguments, index, "--project")?));
            }
            "--cli" => {
                index += 1;
                cli = Some(PathBuf::from(required(arguments, index, "--cli")?));
            }
            "--transport" => {
                index += 1;
                transport = required(arguments, index, "--transport")?.to_string();
            }
            "--list-tools" => list_tools = true,
            "--call" => {
                index += 1;
                call = Some(required(arguments, index, "--call")?.to_string());
            }
            "--arguments" => {
                index += 1;
                let raw = required(arguments, index, "--arguments")?;
                call_arguments = Json::parse(raw)
                    .map_err(|error| format!("--arguments is not valid JSON: {error}"))?;
            }
            "--selftest" => selftest = true,
            other => return Err(format!("unknown argument '{other}' (try --help)")),
        }
        index += 1;
    }

    if selftest {
        return Ok(selftest::run());
    }

    let project = match project_dir {
        Some(directory) => Project::open(&directory)
            .map_err(|error| format!("cannot open project {}: {error}", directory.display()))?,
        None => Project::discover(".")
            .map_err(|error| format!("cannot discover a project: {error}"))?,
    };

    if list_tools {
        let tools = McpServer::tool_definitions();
        println!(
            "{}",
            Json::Array(tools)
                .to_pretty_string()
        );
        return Ok(ExitCode::SUCCESS);
    }

    let mut server = McpServer::with_cli(project.clone(), cli);

    if let Some(tool) = call {
        let outcome = server.call_tool(&tool, &call_arguments);
        println!("{}", outcome.text());
        return Ok(if outcome.ok {
            ExitCode::SUCCESS
        } else {
            ExitCode::FAILURE
        });
    }

    if transport != "stdio" {
        return Err(format!(
            "transport '{transport}' is not supported; use stdio (the default)"
        ));
    }

    eprintln!(
        "neon-mcp {VERSION}: ready on stdio (project: {}, engine: {})",
        project.root().display(),
        server.engine_bridge()
    );
    serve(&mut server)
}

fn required<'a>(arguments: &'a [String], index: usize, flag: &str) -> Result<&'a str, String> {
    arguments
        .get(index)
        .map(String::as_str)
        .ok_or_else(|| format!("{flag} requires a value"))
}

/// Serves newline delimited JSON-RPC until stdin closes.
fn serve(server: &mut McpServer) -> Result<ExitCode, String> {
    let stdin = io::stdin();
    let mut stdout = io::stdout();
    let mut reader = io::BufReader::new(stdin.lock());

    loop {
        let mut line = String::new();
        match reader.read_line(&mut line) {
            Ok(0) => break,
            Ok(_) => {}
            Err(error) => return Err(format!("could not read stdin: {error}")),
        }
        let trimmed = line.trim();
        if trimmed.is_empty() {
            // Interactive terminals send bare newlines; never parse those.
            continue;
        }
        let response = match Json::parse(trimmed) {
            Ok(message) => server.handle(&message),
            Err(error) => Some(Json::obj([
                ("jsonrpc", Json::from("2.0")),
                ("id", Json::Null),
                (
                    "error",
                    Json::obj([
                        ("code", Json::Number(-32700.0)),
                        ("message", Json::from(format!("parse error: {error}"))),
                    ]),
                ),
            ])),
        };
        if let Some(response) = response {
            let encoded = response.to_compact_string();
            if let Err(error) = writeln!(stdout, "{encoded}").and_then(|_| stdout.flush()) {
                return Err(format!("could not write stdout: {error}"));
            }
        }
    }
    Ok(ExitCode::SUCCESS)
}
