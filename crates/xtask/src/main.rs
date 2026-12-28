//! `xtask` — the NEON release packager.
//!
//! Produces the two release archives published for every tag:
//!
//! ```text
//! dist/neon-linux-amd64.zip
//! dist/neon-windows-amd64.zip
//! ```
//!
//! Each archive contains ready-to-run executables plus documentation, never
//! source code:
//!
//! ```text
//! neon-linux-amd64/
//!   neon-editor      the Tauri IDE
//!   neon-mcp         MCP server for AI agents
//!   neon             the C++ engine CLI
//!   EngineValidation CPU validation sample
//!   neon_tests       engine test suite (when built)
//!   README.txt       quick start
//!   README.md, LICENSE, docs/
//! ```
//!
//! Packaging is dependency-free: archives use stored entries so the tooling
//! stays auditable and builds offline.

use std::path::{Path, PathBuf};
use std::process::ExitCode;

use neon_core::zip::ZipWriter;

const USAGE: &str = "\
xtask - NEON release packaging

USAGE:
    xtask package --target <linux-amd64|windows-amd64> [OPTIONS]
    xtask list [OPTIONS]
    xtask --help

OPTIONS:
    --target <NAME>     Archive target: linux-amd64 (default on Linux) or
                        windows-amd64 (default on Windows)
    --out <DIR>         Output directory (default: dist)
    --engine-dir <DIR>  CMake build directory (default: build/release)
    --tools-dir <DIR>   Cargo target directory (default: target/release)
    --allow-partial     Package whatever exists instead of failing on missing
                        executables

EXAMPLES:
    xtask package --target linux-amd64 --engine-dir build/release \\
        --tools-dir target/release --out dist
";

fn main() -> ExitCode {
    let arguments: Vec<String> = std::env::args().skip(1).collect();
    match run(&arguments) {
        Ok(code) => code,
        Err(message) => {
            eprintln!("xtask: {message}");
            ExitCode::from(2)
        }
    }
}

#[derive(Clone, Debug)]
struct Options {
    target: String,
    out: PathBuf,
    engine_dir: PathBuf,
    tools_dir: PathBuf,
    allow_partial: bool,
}

impl Default for Options {
    fn default() -> Self {
        Self {
            target: default_target(),
            out: PathBuf::from("dist"),
            engine_dir: PathBuf::from("build/release"),
            tools_dir: PathBuf::from("target/release"),
            allow_partial: false,
        }
    }
}

fn default_target() -> String {
    if cfg!(windows) {
        "windows-amd64".to_string()
    } else {
        "linux-amd64".to_string()
    }
}

/// One file destined for the archive.
#[derive(Clone, Debug)]
struct Artifact {
    /// Path inside the archive.
    zip_name: String,
    /// Path on disk.
    source: PathBuf,
    /// Size on disk in bytes.
    size: u64,
}

fn run(arguments: &[String]) -> Result<ExitCode, String> {
    let Some(command) = arguments.first().map(String::as_str) else {
        println!("{USAGE}");
        return Ok(ExitCode::FAILURE);
    };
    if matches!(command, "-h" | "--help" | "help") {
        println!("{USAGE}");
        return Ok(ExitCode::SUCCESS);
    }

    let options = parse_options(&arguments[1..])?;
    match command {
        "list" => {
            let artifacts = discover(&options)?;
            for artifact in &artifacts {
                println!(
                    "{:<32} {:>10}  {}",
                    artifact.zip_name,
                    neon_core::human_bytes(artifact.size),
                    artifact.source.display()
                );
            }
            println!("{} files", artifacts.len());
            Ok(ExitCode::SUCCESS)
        }
        "package" => package(&options),
        other => Err(format!("unknown command '{other}' (try --help)")),
    }
}

fn parse_options(arguments: &[String]) -> Result<Options, String> {
    let mut options = Options::default();
    let mut index = 0;
    while index < arguments.len() {
        match arguments[index].as_str() {
            "--target" => options.target = take(arguments, &mut index, "--target")?,
            "--out" => options.out = PathBuf::from(take(arguments, &mut index, "--out")?),
            "--engine-dir" => {
                options.engine_dir = PathBuf::from(take(arguments, &mut index, "--engine-dir")?)
            }
            "--tools-dir" => {
                options.tools_dir = PathBuf::from(take(arguments, &mut index, "--tools-dir")?)
            }
            "--allow-partial" => options.allow_partial = true,
            other => return Err(format!("unknown option '{other}' (try --help)")),
        }
        index += 1;
    }
    if !matches!(options.target.as_str(), "linux-amd64" | "windows-amd64") {
        return Err(format!(
            "unsupported target '{}'; use linux-amd64 or windows-amd64",
            options.target
        ));
    }
    Ok(options)
}

fn take(arguments: &[String], index: &mut usize, flag: &str) -> Result<String, String> {
    *index += 1;
    arguments
        .get(*index)
        .cloned()
        .ok_or_else(|| format!("{flag} requires a value"))
}

fn binary_name(base: &str, target: &str) -> String {
    if target.starts_with("windows") {
        format!("{base}.exe")
    } else {
        base.to_string()
    }
}

/// Files that must be present for a complete archive.
const REQUIRED: &[&str] = &["neon-editor", "neon-mcp", "neon"];

fn discover(options: &Options) -> Result<Vec<Artifact>, String> {
    let mut artifacts = Vec::new();

    // Tools built by cargo.
    for base in ["neon-editor", "neon-mcp"] {
        let name = binary_name(base, &options.target);
        let candidate = options.tools_dir.join(&name);
        if candidate.is_file() {
            artifacts.push(artifact(&name, &candidate));
        } else if REQUIRED.contains(&base) && !options.allow_partial {
            return Err(format!(
                "missing {base} at {} — run `cargo build --release -p {base}` first",
                candidate.display()
            ));
        }
    }

    // The shared renderer library. Optional: a partial package may omit it, but a
    // real release ships it so the engine, tools and plugins can load one copy of
    // the renderer instead of linking their own.
    let library = if options.target.starts_with("windows") {
        "neon_render.dll"
    } else {
        "libneon_render.so"
    };
    let candidate = options.tools_dir.join(library);
    if candidate.is_file() {
        artifacts.push(artifact(library, &candidate));
    }

    // Engine binaries built by CMake (multi-config generators nest them).
    let engine_candidates = [
        options.engine_dir.clone(),
        options.engine_dir.join("Release"),
        options.engine_dir.join("RelWithDebInfo"),
        options.engine_dir.join("Debug"),
    ];
    for (base, required) in [
        ("neon", true),
        ("EngineValidation", false),
        ("neon_tests", false),
        ("neon_night_run", false),
        ("neon_grand_city", false),
    ] {
        let name = binary_name(base, &options.target);
        let found = engine_candidates
            .iter()
            .map(|directory| directory.join(&name))
            .find(|candidate| candidate.is_file());
        match found {
            Some(path) => artifacts.push(artifact(&name, &path)),
            None if required && !options.allow_partial => {
                return Err(format!(
                    "missing the engine CLI '{name}' under {} — run `cmake --build --preset release` first",
                    options.engine_dir.display()
                ))
            }
            None => {}
        }
    }

    // Documentation.
    for document in ["README.md", "LICENSE"] {
        let path = PathBuf::from(document);
        if path.is_file() {
            artifacts.push(artifact(document, &path));
        }
    }
    let docs_directory = PathBuf::from("docs");
    if docs_directory.is_dir() {
        let mut documents: Vec<PathBuf> = std::fs::read_dir(&docs_directory)
            .map_err(|error| format!("cannot read docs/: {error}"))?
            .flatten()
            .map(|entry| entry.path())
            .filter(|path| {
                path.is_file()
                    && path
                        .extension()
                        .map(|extension| extension == "md")
                        .unwrap_or(false)
            })
            .collect();
        documents.sort();
        for path in documents {
            let name = path
                .file_name()
                .map(|name| name.to_string_lossy().into_owned())
                .unwrap_or_default();
            artifacts.push(artifact(&format!("docs/{name}"), &path));
        }
    }

    artifacts.sort_by(|left, right| left.zip_name.cmp(&right.zip_name));
    Ok(artifacts)
}

fn artifact(zip_name: &str, source: &Path) -> Artifact {
    Artifact {
        zip_name: zip_name.to_string(),
        source: source.to_path_buf(),
        size: std::fs::metadata(source).map(|meta| meta.len()).unwrap_or(0),
    }
}

fn package(options: &Options) -> Result<ExitCode, String> {
    let artifacts = discover(options)?;
    if artifacts.is_empty() {
        return Err("nothing to package".to_string());
    }
    let prefix = format!("neon-{}", options.target);
    let mut zip = ZipWriter::new();
    let mut total: u64 = 0;

    for item in &artifacts {
        zip.add_file(&format!("{prefix}/{}", item.zip_name), &item.source)
            .map_err(|error| format!("cannot add {}: {error}", item.source.display()))?;
        total += item.size;
    }

    zip.add_text(
        &format!("{prefix}/README.txt"),
        &quick_start(&options.target, &artifacts),
    );
    zip.sort();

    let archive = options.out.join(format!("{prefix}.zip"));
    std::fs::create_dir_all(&options.out)
        .map_err(|error| format!("cannot create {}: {error}", options.out.display()))?;
    zip.write_to(&archive)
        .map_err(|error| format!("cannot write {}: {error}", archive.display()))?;

    let archive_size = std::fs::metadata(&archive)
        .map(|meta| meta.len())
        .unwrap_or_default();
    println!("packaged {} files ({} payload)", artifacts.len(), neon_core::human_bytes(total));
    println!(
        "{} ({} archive)",
        archive.display(),
        neon_core::human_bytes(archive_size)
    );
    Ok(ExitCode::SUCCESS)
}

fn quick_start(target: &str, artifacts: &[Artifact]) -> String {
    let mut text = String::new();
    text.push_str("NEON Engine + NEON IDE\n");
    text.push_str("====================\n\n");
    text.push_str(&format!(
        "This archive targets {target}. The engine is C++20; the IDE and the MCP\n\
         server use Rust. The IDE uses Tauri.\n\n"
    ));
    text.push_str("Contents\n--------\n");
    for item in artifacts {
        let label = match item.zip_name.as_str() {
            "neon-editor" | "neon-editor.exe" => "Tauri IDE (editor, scene viewport, build console)",
            "neon-mcp" | "neon-mcp.exe" => "MCP server for Claude Code / Codex / Cursor / Zed",
            "neon" | "neon.exe" => "engine command line tool",
            "EngineValidation" | "EngineValidation.exe" => "CPU validation sample",
            "neon_tests" | "neon_tests.exe" => "engine test suite (Catch2)",
            "neon_night_run" | "neon_night_run.exe" => "sample game: NEON Night Run (OpenGL)",
            "neon_grand_city" | "neon_grand_city.exe" => "sample game: NEON Grand City (OpenGL)",
            other => other,
        };
        text.push_str(&format!("  {:<28} {}\n", item.zip_name, label));
    }
    text.push_str(
        "\nQuick start\n-----------\n\
         1. Run `./neon-editor` (Windows: `neon-editor.exe`) in this folder.\n\
         2. Open a folder with File > Open Folder, or start the IDE from a project:\n\
            `./neon-editor --project /path/to/project`\n\
         3. Press Ctrl+B to build the engine, Ctrl+T to run the test suite.\n\
         4. `./neon --help` documents every headless engine command.\n\n\
         Connecting an AI agent\n----------------------\n\
         Start the MCP server (the IDE can do this for you from the Agents panel):\n\
            `./neon-mcp --project /path/to/project`\n\
         then register it with your client, for example Claude Code:\n\
            claude mcp add neon -- /path/to/neon-mcp --project /path/to/project\n\
         `./neon-mcp --list-tools` prints the complete tool surface, and\n\
         `./neon-mcp --selftest` verifies the protocol without a client.\n\n\
         Notes\n-----\n\
         * The IDE renders the scene viewport on the CPU and paints it with GPU\n\
           rendering through a Tauri webview.\n\
         * On Linux the IDE needs a Vulkan driver, X11 or Wayland, and a font\n\
           supporting your locale (JetBrains Mono is bundled in the GUI).\n\
         * Archives are stored uncompressed for reproducible packaging.\n\n\
         Documentation\n-------------\n\
         See docs/EDITOR.md (IDE), docs/AGENTS.md (MCP), docs/CLI.md (engine\n\
         commands) and LICENSE for the dual personal/commercial license terms.\n",
    );
    text
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn defaults_match_the_host() {
        let options = Options::default();
        assert!(matches!(
            options.target.as_str(),
            "linux-amd64" | "windows-amd64"
        ));
        assert!(!options.allow_partial);
    }

    #[test]
    fn parses_options() {
        let options = parse_options(&[
            "--target".to_string(),
            "windows-amd64".to_string(),
            "--out".to_string(),
            "artifacts".to_string(),
            "--allow-partial".to_string(),
        ])
        .unwrap();
        assert_eq!(options.target, "windows-amd64");
        assert_eq!(options.out, PathBuf::from("artifacts"));
        assert!(options.allow_partial);
    }

    #[test]
    fn rejects_unknown_targets() {
        let error = parse_options(&["--target".to_string(), "beos".to_string()]).unwrap_err();
        assert!(error.contains("unsupported target"));
    }

    #[test]
    fn names_binaries_per_platform() {
        assert_eq!(binary_name("neon", "linux-amd64"), "neon");
        assert_eq!(binary_name("neon", "windows-amd64"), "neon.exe");
    }

    #[test]
    fn quick_start_lists_contents() {
        let artifacts = vec![artifact("neon-editor", Path::new("Cargo.toml"))];
        let text = quick_start("linux-amd64", &artifacts);
        assert!(text.contains("linux-amd64"));
        assert!(text.contains("neon-editor"));
        assert!(text.contains("neon-mcp --selftest"));
    }
}
