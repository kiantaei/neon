//! The NEON IDE.
//!
//! A GPU-accelerated IDE built on [GPUI] for C and C++ game development on the
//! NEON engine. The engine itself is untouched C++: the IDE drives the real
//! `neon` CLI for builds, tests, validation, rendering and asset work, and hosts
//! the same MCP tool surface that AI agents use.
//!
//! ```text
//! neon-editor                       open the current directory
//! neon-editor --project ./my_game   open a specific project
//! neon-editor --smoke-test          headless self-check (used by CI)
//! ```
//!
//! [GPUI]: https://gpui.rs

mod app;
mod panels;
mod present;
mod selftest;
mod studio;

use std::borrow::Cow;
use std::path::PathBuf;
use std::process::ExitCode;

use gpui::{
    px, size, App, AppContext as _, Bounds, TaskExt, TitlebarOptions, WindowBackgroundAppearance,
    WindowBounds, WindowOptions,
};
use neon_core::Project;

const USAGE: &str = "\
neon-editor - the NEON IDE (GPUI)

USAGE:
    neon-editor [OPTIONS]

OPTIONS:
    --project <DIR>   Project directory (default: $NEON_PROJECT_DIR or discovered
                      from the current directory)
    --cli <PATH>      Path to the neon engine CLI (default: $NEON_CLI or detected)
    --theme <NAME>    dark (default) or light
    --smoke-test      Run headless checks: project model, editor buffer, syntax
                      highlighting, viewport projection, MCP tools, packager
    --version         Print the version and exit
    -h, --help        Print this help and exit

KEY BINDINGS:
    Ctrl+S save      Ctrl+B build engine      Ctrl+T run tests
    Ctrl+P palette   Ctrl+J console           Ctrl+1/2/3 panes
    Ctrl+N new scene Ctrl+Shift+V validate    F5 play / pause viewport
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

    let mut index = 0;
    while index < arguments.len() {
        match arguments[index].as_str() {
            "-h" | "--help" => {
                println!("{USAGE}");
                return Ok(ExitCode::SUCCESS);
            }
            "--version" | "-V" => {
                println!("neon-editor {} (NEON {})", neon_core::VERSION, neon_core::ENGINE_SERIES);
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
            "--smoke-test" => smoke_test = true,
            other => return Err(format!("unknown argument '{other}' (try --help)")),
        }
        index += 1;
    }

    let project = match project_dir {
        Some(directory) => Project::open(&directory)
            .map_err(|error| format!("cannot open {}: {error}", directory.display()))?,
        None => Project::discover(".").map_err(|error| format!("cannot discover a project: {error}"))?,
    };

    if smoke_test {
        return Ok(selftest::run(&project, cli));
    }

    launch(project, cli, light);
    Ok(ExitCode::SUCCESS)
}

fn value<'a>(arguments: &'a [String], index: usize, flag: &str) -> Result<&'a str, String> {
    arguments
        .get(index)
        .map(String::as_str)
        .ok_or_else(|| format!("{flag} requires a value"))
}

/// Opens the IDE window and runs the GPUI event loop until the window closes.
fn launch(project: Project, cli: Option<PathBuf>, light: bool) {
    let fonts: Vec<Cow<'static, [u8]>> = vec![
        Cow::Borrowed(include_bytes!("../assets/fonts/JetBrainsMono-Regular.ttf")),
        Cow::Borrowed(include_bytes!("../assets/fonts/JetBrainsMono-Bold.ttf")),
    ];

    gpui_platform::application().run(move |cx: &mut App| {
        if let Err(error) = cx.text_system().add_fonts(fonts.clone()) {
            eprintln!("neon-editor: could not load the bundled font: {error}");
        }

        let bounds = Bounds::centered(None, size(px(1480.0), px(920.0)), cx);
        let options = WindowOptions {
            window_bounds: Some(WindowBounds::Windowed(bounds)),
            titlebar: Some(TitlebarOptions {
                title: Some("NEON IDE".into()),
                appears_transparent: false,
                traffic_light_position: None,
            }),
            window_min_size: Some(size(px(960.0), px(600.0))),
            window_background: WindowBackgroundAppearance::Opaque,
            ..Default::default()
        };

        let project = project.clone();
        let cli = cli.clone();
        cx.open_window(options, move |_window, cx| {
            let project = project.clone();
            let cli = cli.clone();
            cx.new(move |cx| app::NeonIde::new(project, cli, light, cx))
        })
        .detach_and_log_err(cx);

        cx.activate(true);
    });
}
