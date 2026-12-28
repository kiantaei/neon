mod app;
mod game_code;
mod present;
mod selftest;
mod studio;

use std::path::PathBuf;
use std::process::ExitCode;

use neon_core::Project;

const USAGE: &str = "\
neon-editor - the NEON IDE (Tauri)

USAGE:
    neon-editor [OPTIONS]

OPTIONS:
    --project <DIR>   Project directory (default: $NEON_PROJECT_DIR or discovered
                      from the current directory)
    --cli <PATH>      Path to the neon engine CLI (default: $NEON_CLI or detected)
    --theme <NAME>    dark (default) or light
    --play-world <P>  Open directly into Play mode for a render scene (no build)
    --smoke-test      Run headless checks: project model, editor buffer, syntax
                      highlighting, viewport projection, MCP tools, packager
    --version         Print the version and exit
    -h, --help        Print this help and exit

KEY BINDINGS:
    Ctrl+S save      Ctrl+B build engine      Ctrl+T run tests
    Ctrl+Shift+P palette   Ctrl+P print       Ctrl+J console   Ctrl+1/2/3 panes
    Ctrl+N new scene Ctrl+Shift+V validate    F5 play / pause viewport
    F7 build C/C++ game code
";

fn main() -> ExitCode {
    let arguments: Vec<String> = std::env::args().skip(1).collect();
    match run(&arguments) {
        Ok(code) => code,
        Err(message) => {
            eprintln!("neon-editor: {message}");
            ExitCode::from(2)
        }
    }
}

fn run(arguments: &[String]) -> Result<ExitCode, String> {
    let mut project_dir: Option<PathBuf> = std::env::var_os("NEON_PROJECT_DIR").map(PathBuf::from);
    let mut cli: Option<PathBuf> = std::env::var_os("NEON_CLI").map(PathBuf::from);
    let mut light = false;
    let mut smoke_test = false;
    let mut play_world: Option<String> = None;

    let mut index = 0;
    while index < arguments.len() {
        match arguments[index].as_str() {
            "-h" | "--help" => {
                println!("{USAGE}");
                return Ok(ExitCode::SUCCESS);
            }
            "--version" | "-V" => {
                println!(
                    "neon-editor {} (NEON {})",
                    neon_core::VERSION,
                    neon_core::ENGINE_SERIES
                );
                return Ok(ExitCode::SUCCESS);
            }
            "--project" => {
                index += 1;
                project_dir = Some(PathBuf::from(value(arguments, index, "--project")?));
            }
            "--cli" => {
                index += 1;
                cli = Some(PathBuf::from(value(arguments, index, "--cli")?));
            }
            "--theme" => {
                index += 1;
                light = match value(arguments, index, "--theme")? {
                    "dark" | "neon" => false,
                    "light" | "daylight" => true,
                    other => return Err(format!("unknown theme '{other}' (dark or light)")),
                };
            }
            "--play-world" => {
                index += 1;
                play_world = Some(value(arguments, index, "--play-world")?.to_string());
            }
            "--smoke-test" => smoke_test = true,
            other => return Err(format!("unknown argument '{other}' (try --help)")),
        }
        index += 1;
    }

    let project = match project_dir {
        Some(directory) => Project::open(&directory)
            .map_err(|error| format!("cannot open {}: {error}", directory.display()))?,
        None => {
            Project::discover(".").map_err(|error| format!("cannot discover a project: {error}"))?
        }
    };

    if smoke_test {
        return Ok(selftest::run(&project, cli));
    }

    app::launch(project, cli, light, play_world)?;
    Ok(ExitCode::SUCCESS)
}

fn value<'a>(arguments: &'a [String], index: usize, flag: &str) -> Result<&'a str, String> {
    arguments
        .get(index)
        .map(String::as_str)
        .ok_or_else(|| format!("{flag} requires a value"))
}
