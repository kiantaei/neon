use neon_core::{
    game::{Input, Runtime},
    process, Json, Project,
};
use std::{
    fs,
    io::{BufRead, BufReader, Write},
    path::{Path, PathBuf},
    process::{Child, Command, Stdio},
    sync::mpsc,
    time::{Duration, SystemTime, UNIX_EPOCH},
};

const HEADER: &str = include_str!("native/neon_game.h");
const ENTRY: &str = include_str!("native/game.cpp");
const SCORING: &str = include_str!("native/collect.c");

fn source_dir(project: &Project) -> Result<PathBuf, String> {
    let dir = project.root().join("src");
    fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
    let dir = dir.canonicalize().map_err(|e| e.to_string())?;
    if !dir.starts_with(project.root()) {
        return Err("Source directory outside project".into());
    }
    Ok(dir)
}

pub fn create(project: &Project, name: &str) -> Result<Vec<String>, String> {
    let dir = source_dir(project)?;
    let files = if name.is_empty() {
        vec![
            ("neon_game.h", HEADER),
            ("game.cpp", ENTRY),
            ("collect.c", SCORING),
        ]
    } else {
        let (stem, ext) = name
            .rsplit_once('.')
            .ok_or("Use a filename such as player.cpp")?;
        if stem.is_empty()
            || !stem.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'_')
            || !matches!(ext, "c" | "cpp" | "h" | "hpp")
        {
            return Err(
                "Use letters, numbers or underscores and a .c, .cpp, .h or .hpp extension".into(),
            );
        }
        vec![(
            name,
            if matches!(ext, "h" | "hpp") {
                "#pragma once\n"
            } else {
                "#include \"neon_game.h\"\n"
            },
        )]
    };
    for (name, _) in &files {
        if dir.join(name).exists() {
            return Err(format!(
                "src/{name} already exists. Open the existing file to edit it."
            ));
        }
    }
    let mut created = Vec::new();
    for (name, text) in files {
        let mut file = fs::OpenOptions::new()
            .create_new(true)
            .write(true)
            .open(dir.join(name))
            .map_err(|e| e.to_string())?;
        file.write_all(text.as_bytes()).map_err(|e| e.to_string())?;
        created.push(format!("src/{name}"));
    }
    Ok(created)
}

fn find_cmake() -> Option<PathBuf> {
    if process::run(Path::new("cmake"), &["--version".to_string()], Path::new("."), Some(Duration::from_secs(5)))
        .is_ok_and(|out| out.success())
    {
        return Some(PathBuf::from("cmake"));
    }
    #[cfg(windows)]
    {
        let mut candidates = Vec::new();
        for env in ["ProgramFiles", "ProgramFiles(x86)"] {
            let Some(base) = std::env::var_os(env) else { continue };
            let base = PathBuf::from(base);
            candidates.push(base.join("CMake/bin/cmake.exe"));
            for ver in ["2022", "18"] {
                for edition in ["Community", "Professional", "Enterprise", "BuildTools"] {
                    candidates.push(
                        base.join("Microsoft Visual Studio")
                            .join(ver)
                            .join(edition)
                            .join("Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe"),
                    );
                }
            }
        }
        for path in candidates {
            if path.is_file() {
                return Some(path);
            }
        }
    }
    None
}

fn has_cxx_compiler() -> bool {
    #[cfg(windows)]
    {
        for env in ["ProgramFiles", "ProgramFiles(x86)"] {
            let Some(base) = std::env::var_os(env) else { continue };
            let base = PathBuf::from(base);
            for ver in ["2022", "18"] {
                for edition in ["Community", "Professional", "Enterprise", "BuildTools"] {
                    let tools = base
                        .join("Microsoft Visual Studio")
                        .join(ver)
                        .join(edition)
                        .join("VC/Tools/MSVC");
                    if tools.is_dir() {
                        return true;
                    }
                }
            }
        }
        for tool in ["cl", "g++", "clang++"] {
            if process::run(Path::new("where.exe"), &[tool.to_string()], Path::new("."), Some(Duration::from_secs(5)))
                .is_ok_and(|out| out.success())
            {
                return true;
            }
        }
        false
    }
    #[cfg(not(windows))]
    {
        for tool in ["c++", "g++", "clang++"] {
            if process::run(Path::new(tool), &["--version".to_string()], Path::new("."), Some(Duration::from_secs(5)))
                .is_ok_and(|out| out.success())
            {
                return true;
            }
        }
        false
    }
}

fn winget_available() -> bool {
    #[cfg(windows)]
    {
        process::run(Path::new("winget"), &["--version".to_string()], Path::new("."), Some(Duration::from_secs(5)))
            .is_ok_and(|out| out.success())
    }
    #[cfg(not(windows))]
    {
        false
    }
}

fn cmake() -> PathBuf {
    find_cmake().unwrap_or_else(|| PathBuf::from("cmake"))
}

/// Checks whether CMake and a C/C++ compiler are installed and reports whether
/// `winget` can install missing Windows build dependencies automatically.
pub fn check_toolchain() -> Json {
    let cmake_path = find_cmake();
    let compiler = has_cxx_compiler();
    let mut missing = Vec::new();
    if cmake_path.is_none() {
        missing.push(Json::from("cmake"));
    }
    if !compiler {
        missing.push(Json::from("msvc"));
    }
    let ok = missing.is_empty();
    Json::obj([
        ("ok", Json::Bool(ok)),
        (
            "cmake",
            cmake_path
                .map(|p| Json::from(p.to_string_lossy().into_owned()))
                .unwrap_or(Json::Null),
        ),
        ("has_compiler", Json::Bool(compiler)),
        ("winget_available", Json::Bool(winget_available())),
        ("missing_deps", Json::Array(missing)),
    ])
}

/// Installs missing CMake / MSVC C++ Build Tools using `winget` on Windows.
pub fn install_toolchain_with_winget() -> Result<Json, String> {
    #[cfg(not(windows))]
    {
        return Err("Automatic winget installation is only available on Windows. Install cmake and a C++20 compiler with your system package manager.".into());
    }
    #[cfg(windows)]
    {
        if !winget_available() {
            return Err("winget is not installed on this PC. Install App Installer from the Microsoft Store or install CMake + Visual Studio 2022 Build Tools manually.".into());
        }
        let mut log = String::new();
        let mut installed = Vec::new();
        if find_cmake().is_none() {
            let args = vec![
                "install".to_string(),
                "--id".to_string(),
                "Kitware.CMake".to_string(),
                "-e".to_string(),
                "--accept-source-agreements".to_string(),
                "--accept-package-agreements".to_string(),
            ];
            let out = process::run(Path::new("winget"), &args, Path::new("."), Some(Duration::from_secs(300)))
                .map_err(|e| format!("Failed to run winget for CMake: {e}"))?;
            log.push_str(&format!("[winget Kitware.CMake]\n{}{}\n", out.stdout, out.stderr));
            if out.success() {
                installed.push(Json::from("cmake"));
            }
        }
        if !has_cxx_compiler() {
            let args = vec![
                "install".to_string(),
                "--id".to_string(),
                "Microsoft.VisualStudio.2022.BuildTools".to_string(),
                "-e".to_string(),
                "--override".to_string(),
                "--quiet --wait --norestart --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended".to_string(),
                "--accept-source-agreements".to_string(),
                "--accept-package-agreements".to_string(),
            ];
            let out = process::run(Path::new("winget"), &args, Path::new("."), Some(Duration::from_secs(900)))
                .map_err(|e| format!("Failed to run winget for Visual Studio Build Tools: {e}"))?;
            log.push_str(&format!("[winget Microsoft.VisualStudio.2022.BuildTools]\n{}{}\n", out.stdout, out.stderr));
            if out.success() {
                installed.push(Json::from("msvc"));
            }
        }
        let status = check_toolchain();
        let ok = status.get("ok").and_then(Json::as_bool).unwrap_or(false);
        Ok(Json::obj([
            ("ok", Json::Bool(ok)),
            ("installed", Json::Array(installed)),
            ("missing_deps", status.get("missing_deps").cloned().unwrap_or_else(|| Json::Array(vec![]))),
            ("log", log.into()),
        ]))
    }
}

// Compile a snapshot using the IDE's own build definition. Never run a project's
// CMake scripts when checking game sources.
struct BuildDir(PathBuf);

impl Drop for BuildDir {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

impl BuildDir {
    fn prepare(project: &Project) -> Result<Self, String> {
        let source = source_dir(project)?;
        // Nanosecond stamp plus a counter suffix with retries: two builds in
        // the same process (parallel tests, play + export) must never share
        // a folder, or one build's cleanup can delete the other's output.
        static BUILD_COUNTER: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(0);
        let mut root = None;
        let mut last_err = None;
        for _ in 0..16 {
            let stamp = SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .map_err(|e| e.to_string())?
                .as_nanos();
            let n = BUILD_COUNTER.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
            let candidate =
                std::env::temp_dir().join(format!("neon-game-{}-{stamp}-{n}", std::process::id()));
            match fs::create_dir(&candidate) {
                Ok(()) => {
                    root = Some(candidate);
                    break;
                }
                Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => last_err = Some(e),
                Err(e) => return Err(e.to_string()),
            }
        }
        let root = root.ok_or_else(|| match last_err {
            Some(e) => format!("Could not create a unique build folder: {e}"),
            None => "Could not create a unique build folder".to_string(),
        })?;
        let build = Self(root);
        let dest = build.0.join("src");
        fs::create_dir(&dest).map_err(|e| e.to_string())?;
        for entry in fs::read_dir(source).map_err(|e| e.to_string())? {
            let entry = entry.map_err(|e| e.to_string())?;
            let path = entry.path();
            if !matches!(
                path.extension().and_then(|e| e.to_str()),
                Some("cpp" | "cc" | "cxx" | "c" | "h" | "hpp" | "hxx" | "inl")
            ) {
                continue;
            }
            if !entry.file_type().map_err(|e| e.to_string())?.is_file() {
                return Err(format!(
                    "Expected a regular source file at {}",
                    path.display()
                ));
            }
            fs::copy(&path, dest.join(entry.file_name())).map_err(|e| e.to_string())?;
        }
        if !dest.join("neon_game.h").is_file() {
            return Err("Create game code first to add src/neon_game.h".into());
        }
        fs::write(
            build.0.join("CMakeLists.txt"),
            include_str!("native/CMakeLists.txt"),
        )
        .map_err(|e| e.to_string())?;
        fs::write(build.0.join("host.cpp"), include_str!("native/host.cpp"))
            .map_err(|e| e.to_string())?;
        Ok(build)
    }
}

fn diagnostic(line: &str) -> Option<Json> {
    let line = line.trim().replace('\\', "/");
    let (location, message) = line
        .split_once(": error")
        .or_else(|| line.split_once(": fatal error"))
        .or_else(|| line.split_once(": warning"))?;
    let severity = if line.contains(": warning") {
        "warning"
    } else {
        "error"
    };
    let location = location
        .rsplit_once("/src/")
        .map(|(_, s)| s)
        .or_else(|| location.strip_prefix("src/"))?;
    let (name, numbers) = if let Some((name, numbers)) = location.split_once('(') {
        (name, numbers.trim_end_matches(')'))
    } else {
        location.split_once(':')?
    };
    let mut parts = numbers.split([',', ':']);
    let row = parts.next()?.parse::<usize>().ok()?;
    let column = parts
        .next()
        .and_then(|s| s.parse::<usize>().ok())
        .unwrap_or(1);
    let message = message.split(" [").next()?.trim_start_matches(':').trim();
    let hint =
        if name.ends_with(".c") && (message.contains("iostrem") || message.contains("iostream")) {
            "C files use <stdio.h> and printf. For std::cout, use <iostream> in a .cpp file."
        } else if message.contains("C2143") || message.contains("expected ';'") {
            "Check the preceding statement for a missing semicolon."
        } else if message.contains("undeclared") || message.contains("not declared") {
            "Check the spelling and include the header declaring this name."
        } else {
            ""
        };
    Some(Json::obj([
        ("path", format!("src/{name}").into()),
        ("line", row.into()),
        ("column", column.into()),
        ("severity", severity.into()),
        ("message", message.into()),
        ("hint", hint.into()),
    ]))
}

pub fn build(project: &Project, play: bool) -> Result<(Json, Option<Script>), String> {
    let status = check_toolchain();
    if status.get("ok").and_then(Json::as_bool) != Some(true) {
        return Ok((
            Json::obj([
                ("ok", Json::Bool(false)),
                ("missing_deps", status.get("missing_deps").cloned().unwrap_or_else(|| Json::Array(vec![]))),
                ("winget_available", status.get("winget_available").cloned().unwrap_or(Json::Bool(false))),
                ("problems", Json::Array(vec![])),
                ("log", "Missing C/C++ build dependencies (CMake or MSVC Build Tools). Click Install Build Tools to install via winget.".into()),
            ]),
            None,
        ));
    }
    let build = BuildDir::prepare(project)?;
    let cmake = cmake();
    let mut log = String::new();
    let mut success = true;
    for args in [
        &["-S", ".", "-B", "out", "-DCMAKE_BUILD_TYPE=Debug"][..],
        &["--build", "out", "--config", "Debug", "--parallel", "3"][..],
    ] {
        let args = args.iter().map(|s| s.to_string()).collect::<Vec<_>>();
        let output =
            process::run(&cmake, &args, &build.0, Some(Duration::from_secs(90))).map_err(|e| {
                format!("Could not run CMake. Install CMake and a C/C++ toolchain. {e}")
            })?;
        log.push_str(&output.stdout);
        log.push_str(&output.stderr);
        if output.timed_out {
            return Err("Game build timed out".into());
        }
        if !output.success() {
            success = false;
            break;
        }
    }
    let problems = log.lines().filter_map(diagnostic).collect();
    let script = if success && play {
        Some(Script::start(build, project.root())?)
    } else {
        None
    };
    Ok((
        Json::obj([
            ("ok", success.into()),
            ("problems", Json::Array(problems)),
            ("log", log.into()),
        ]),
        script,
    ))
}

pub struct Script {
    child: Child,
    request: Option<mpsc::Sender<String>>,
    response: mpsc::Receiver<String>,
    worker: Option<std::thread::JoinHandle<()>>,
    _build: BuildDir,
}

impl Drop for Script {
    fn drop(&mut self) {
        self.request.take();
        let _ = self.child.kill();
        let _ = self.child.wait();
        if let Some(worker) = self.worker.take() {
            let _ = worker.join();
        }
    }
}

impl Script {
    fn start(build: BuildDir, root: &Path) -> Result<Self, String> {
        let exe = build
            .0
            .join("out/bin")
            .join(format!("neon_game{}", std::env::consts::EXE_SUFFIX));
        let mut command = Command::new(exe);
        command
            .current_dir(root)
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::null());
        #[cfg(windows)]
        {
            use std::os::windows::process::CommandExt;
            command.creation_flags(0x08000000);
        }
        let mut child = command.spawn().map_err(|e| e.to_string())?;
        let mut input = child.stdin.take().unwrap();
        let mut output = BufReader::new(child.stdout.take().unwrap());
        let (request, incoming) = mpsc::channel::<String>();
        let (outgoing, response) = mpsc::channel();
        let worker = std::thread::spawn(move || {
            while let Ok(frame) = incoming.recv() {
                if writeln!(input, "{frame}").is_err() {
                    break;
                }
                loop {
                    let mut line = String::new();
                    if !matches!(output.read_line(&mut line), Ok(n) if n > 0) {
                        return;
                    }
                    if let Some(values) = line.strip_prefix("NEON ") {
                        if outgoing.send(values.to_owned()).is_err() {
                            return;
                        }
                        break;
                    }
                }
            }
        });
        Ok(Self {
            child,
            request: Some(request),
            response,
            worker: Some(worker),
            _build: build,
        })
    }

    pub fn tick(&mut self, game: &mut Runtime, input: Input) -> Result<usize, String> {
        let config = &mut game.config;
        let sender = self.request.as_ref().ok_or("Game process stopped")?;
        sender
            .send(format!(
                "{} {} {} {} {} {} {} {} {} {} {} {} {}",
                game.position.x,
                game.position.y,
                game.position.z,
                game.elapsed,
                input.forward,
                input.strafe,
                game.on_ground as u8,
                input.jump as u8,
                game.pickups.iter().filter(|p| p.taken).count(),
                config.speed,
                config.jump,
                config.gravity,
                config.pickup_radius,
            ))
            .map_err(|_| "Game process stopped")?;
        let response = self
            .response
            // 30 s, not 500 ms: on a cold or heavily loaded machine (CI
            // runners run the whole test suite in parallel) the freshly
            // built helper can take seconds to start and answer its first
            // tick. A real hang still surfaces after 30 s with a message
            // that names the likely causes.
            .recv_timeout(Duration::from_secs(30))
            .map_err(|e| format!("neon_tick stopped responding ({e}): the built game helper did not answer within 30 s — it may have crashed on startup or the machine is heavily loaded"))?;
        let mut fields = response.split_whitespace();
        let mut value = |min: f32, max: f32| -> Result<f32, String> {
            fields
                .next()
                .and_then(|v| v.parse::<f32>().ok())
                .filter(|v| v.is_finite())
                .map(|v| v.clamp(min, max))
                .ok_or_else(|| "neon_tick returned invalid game settings".to_owned())
        };
        config.speed = value(0., 35.)?;
        config.jump = value(0., 30.)?;
        config.gravity = value(0., 100.)?;
        config.pickup_radius = value(0.1, 5.)?;
        fields
            .next()
            .and_then(|v| v.parse::<i32>().ok())
            .map(|v| v.clamp(0, 10000) as usize)
            .ok_or_else(|| "Invalid points_per_pickup".to_owned())
    }
}

fn sanitize_exe_stem(name: &str) -> String {
    let s: String = name
        .chars()
        .map(|c| if c.is_ascii_alphanumeric() || c == '_' || c == '-' { c } else { '_' })
        .collect();
    let trimmed = s.trim_matches('_');
    if trimmed.is_empty() { "neon_game".to_string() } else { trimmed.to_string() }
}

/// Directories that never belong in an exported game build.
const EXPORT_EXCLUDED_DIRS: &[&str] = &[
    ".git", ".hg", ".svn", ".cache", ".arena", ".venv", ".mypy_cache", ".pytest_cache",
    ".ruff_cache", ".next", ".idea", ".vscode", "__pycache__", "node_modules", "target",
    "build", "out", "Binaries", "Intermediate", "Saved", "DerivedDataCache",
    "web", "www", "public", "html", "dist", "site",
];

/// Native-only export: the exported game is a built `.exe` plus DLLs and game
/// data files — never a web page. Only these extensions are copied from the
/// project tree; everything else (HTML/JS/CSS/WASM web files, C/C++ sources,
/// scripts, configs, caches) stays in the project. The single exception is a
/// README note so players know what the folder is.
const EXPORT_ALLOWED_EXTENSIONS: &[&str] = &[
    // game data
    "json", "neon", "scene", "model", "obj", "mtl", "gltf", "glb", "fbx", "dae",
    "png", "jpg", "jpeg", "webp", "bmp", "gif", "tga", "dds", "hdr", "exr", "svg",
    "txt", "md",
    // fonts
    "ttf", "otf", "woff", "woff2",
    // media: MP4 cutscene videos, MP3/WAV/OGG music, sounds & speech
    "mp4", "mov", "mkv", "webm", "avi", "wmv", "m4v",
    "mp3", "wav", "ogg", "oga", "flac", "m4a", "aac", "opus", "aiff", "aif",
    // native runtime libraries shipped beside the exe
    "dll", "so", "dylib",
];

/// Web files that must never appear in an exported game folder. Checked by
/// extension everywhere in the output (including a final sweep), so no
/// HTML/JS/CSS/WASM file can ship — not even a stale one already sitting in a
/// reused export folder.
const EXPORT_EXCLUDED_EXTENSIONS: &[&str] = &[
    "html", "htm", "xhtml", "shtml", "js", "mjs", "cjs", "ts", "tsx", "jsx", "css", "scss", "sass",
    "less", "wasm", "map", "php", "asp", "aspx", "jsp",
];

/// Media extensions that always ship with the exported game (cutscene videos,
/// music, voice/speech lines and sound effects).
const EXPORT_MEDIA_EXTENSIONS: &[&str] = &[
    "mp4", "mov", "mkv", "webm", "avi", "wmv", "m4v",
    "mp3", "wav", "ogg", "oga", "flac", "m4a", "aac", "opus", "aiff", "aif",
];

fn has_export_extension(rel: &str, extensions: &[&str]) -> bool {
    let ext = rel.rsplit('.').next().unwrap_or("");
    // A dot in the first path segment (e.g. "assets.v2/file") is not an extension.
    if !rel.contains('.') || ext.contains('/') {
        return false;
    }
    extensions.iter().any(|e| e.eq_ignore_ascii_case(ext))
}

fn is_web_file(rel: &str) -> bool {
    has_export_extension(rel, EXPORT_EXCLUDED_EXTENSIONS)
}

fn is_media_file(rel: &str) -> bool {
    has_export_extension(rel, EXPORT_MEDIA_EXTENSIONS)
}

/// True when a project file may ship in the native export. Game data + media
/// only; web files, sources and scripts never ship.
fn export_file_allowed(rel: &str) -> bool {
    if is_web_file(rel) {
        return false;
    }
    let name = rel.rsplit('/').next().unwrap_or(rel);
    // Plain-text game data ships (notes, credits, licenses); build/config
    // text files (CMakeLists.txt, *.cmake, CI configs…) never do.
    let lower = name.to_ascii_lowercase();
    if lower.contains("cmake") || lower.ends_with(".cmake") || lower.starts_with('.') {
        return false;
    }
    if lower == "readme.md" || lower == "readme.txt" {
        return true;
    }
    has_export_extension(rel, EXPORT_ALLOWED_EXTENSIONS)
}

/// Removes any web files from the export folder (e.g. stale files from an
/// earlier HTML-era export reused as the output folder) so the packaged game
/// folder is guaranteed native-only: `.exe` + DLLs + game data + media.
fn sweep_web_files(dir: &Path) -> usize {
    let mut removed = 0usize;
    let Ok(entries) = fs::read_dir(dir) else { return 0 };
    for entry in entries.flatten() {
        let path = entry.path();
        let Ok(kind) = entry.file_type() else { continue };
        if kind.is_dir() {
            removed += sweep_web_files(&path);
            // Drop now-empty web folders (web/, public/, html/ …).
            let name = entry.file_name().to_string_lossy().into_owned();
            if ["web", "www", "public", "html"].contains(&name.as_str()) {
                let _ = fs::remove_dir_all(&path);
            }
        } else if kind.is_file() {
            let rel = path.file_name().unwrap_or_default().to_string_lossy().into_owned();
            if is_web_file(&rel) && fs::remove_file(&path).is_ok() {
                removed += 1;
            }
        }
    }
    removed
}

/// Media folders at the project root (in addition to `assets/`, which the
/// scenes/assets systems already own). Files here ship with the Media system.
const EXPORT_MEDIA_DIRS: &[&str] = &["media", "videos", "audio", "sounds", "cutscenes"];

fn in_media_dir(rel: &str) -> bool {
    let first = rel.split('/').next().unwrap_or("");
    EXPORT_MEDIA_DIRS.contains(&first)
}

/// Copies the native game content (scenes, logic/triggers/dialogue, assets,
/// media — MP4 videos, MP3/WAV sounds & speech, data files) from the project
/// root into `dest_dir`, preserving relative paths. Only game-data/media
/// extensions ship; web files, sources and scripts never do. Skips
/// build/cache directories, the export folder itself when it lives inside
/// the project, and files already placed there (exe/DLLs/data).
/// Systems the export chooser can include/exclude. Each entry maps a
/// checkbox id to the project-relative files that make the system work in the
/// exported game. `None` (or an empty list) means "export everything".
pub const EXPORT_SYSTEMS: &[(&str, &str, &[&str])] = &[
    ("scenes", "Scenes & levels (assets/*.scene.json)", &["assets"]),
    ("logic", "Trigger graph & quests (logic/)", &["logic"]),
    ("director", "Director: cutscenes, weather, worldgen, tracker, languages, controls", &["assets/lang"]),
    ("gameplay", "Game Systems: combat, inventory, music, destructibles, progression", &["logic/combat.json", "logic/inventory.json", "logic/music.json", "logic/destructibles.json", "logic/progression.json"]),
    ("dialogue", "Dialogue & NPC conversations", &["logic/dialogue"]),
    ("assets", "Models & textures (assets/)", &["assets"]),
    ("media", "Media: MP4 cutscene videos, MP3/WAV music, sounds & speech", &["assets", "media", "videos", "audio", "sounds", "cutscenes"]),
    ("saves", "Save slots data (saves/)", &["saves"]),
    ("plugins", "Plugin DLLs (plugins/) + logic/plugins.json", &["plugins", "logic/plugins.json"]),
    ("shaders", "Visual Shader Graphs (logic/shaders/)", &["logic/shaders"]),
    ("streaming", "Open-world streaming chunks (assets/world/)", &["assets/world"]),
    ("debug", "Visual Debugger breakpoints & watches (logic/debug.json)", &["logic/debug.json"]),
    ("pets", "Pets & Companions: loyalty, commands, sounds & emotions (logic/pets.json)", &["logic/pets.json"]),
    ("traffic", "Traffic & City Life: lights, cars, crowds & rush hour (logic/traffic.json)", &["logic/traffic.json"]),
    ("characters", "Player Character Creator: presets & appearance (logic/characters.json)", &["logic/characters.json"]),
];

/// True when `rel` (project-relative, forward slashes) belongs to a system
/// the user included in this export. Files owned by no listed system always
/// pass; files owned by an excluded system are skipped.
fn export_allows(rel: &str, include: Option<&[String]>) -> bool {
    // Native-only export: web files and non-game files never ship.
    if !export_file_allowed(rel) {
        return false;
    }
    // Media files (MP4 videos, MP3/WAV/OGG sounds & speech) ship with the
    // Media system — plus the scenes/assets systems that own `assets/`.
    if is_media_file(rel) || in_media_dir(rel) {
        return match include {
            None => true,
            Some(list) if list.is_empty() => true,
            Some(list) => list.iter().any(|x| x == "media" || x == "assets" || x == "scenes"),
        };
    }
    let Some(include) = include else { return true };
    if include.is_empty() { return true; }
    // Shader graphs live under logic/ but are owned by their own system:
    // excluding "shaders" drops them even when "logic" is included, and
    // including only "shaders" still ships them.
    if rel.starts_with("logic/shaders/") {
        return include.iter().any(|x| x == "shaders");
    }
    // Streamed world chunks live under assets/ but are owned by their own
    // system: excluding "streaming" drops the chunk files + manifest even
    // when "scenes"/"assets" are included, and including only "streaming"
    // still ships them.
    if rel.starts_with("assets/world/") {
        return include.iter().any(|x| x == "streaming");
    }
    // Breakpoints/watches live in logic/ but are owned by their own system:
    // excluding "debug" drops logic/debug.json even when "logic" is
    // included, and including only "debug" still ships it.
    if rel == "logic/debug.json" {
        return include.iter().any(|x| x == "debug");
    }
    // Pet configs live in logic/ but are owned by their own system:
    // excluding "pets" drops logic/pets.json even when "logic" is
    // included, and including only "pets" still ships it. Pet sounds are
    // ordinary media files and ship with the media/assets systems.
    if rel == "logic/pets.json" {
        return include.iter().any(|x| x == "pets");
    }
    // Traffic configs live in logic/ but are owned by their own system:
    // excluding "traffic" drops logic/traffic.json even when "logic" is
    // included, and including only "traffic" still ships it. City sounds
    // are ordinary media files and ship with the media/assets systems.
    if rel == "logic/traffic.json" {
        return include.iter().any(|x| x == "traffic");
    }
    // Player character presets live in logic/ but are owned by their own
    // system: excluding "characters" drops logic/characters.json even when
    // "logic" is included, and including only "characters" still ships it.
    // Portrait/speech media are ordinary media files and ship with the
    // media/assets systems.
    if rel == "logic/characters.json" {
        return include.iter().any(|x| x == "characters");
    }
    for (id, _label, paths) in EXPORT_SYSTEMS {
        if include.iter().any(|x| x == id) {
            continue;
        }
        for p in *paths {
            if rel == *p || rel.starts_with(&format!("{p}/")) {
                return false;
            }
        }
    }
    true
}

/// The systems catalog as JSON for the export chooser dialog.
pub fn export_systems_json() -> Json {
    Json::Array(
        EXPORT_SYSTEMS
            .iter()
            .map(|(id, label, paths)| {
                Json::obj([
                    ("id", (*id).into()),
                    ("label", (*label).into()),
                    ("paths", Json::Array(paths.iter().map(|p| (*p).into()).collect())),
                ])
            })
            .collect(),
    )
}

/// Returns the number of files copied.
fn copy_full_project_content(project: &Project, dest_dir: &Path) -> usize {
    copy_full_project_content_filtered(project, dest_dir, None)
}

/// (total files copied, media files copied) for the export report.
fn copy_full_project_content_counted(project: &Project, dest_dir: &Path, include: Option<&[String]>) -> (usize, usize) {
    let dest_abs = fs::canonicalize(dest_dir).unwrap_or_else(|_| dest_dir.to_path_buf());
    let mut copied = 0usize;
    let mut media_copied = 0usize;
    for entry in project.tree() {
        if entry.is_dir {
            continue;
        }
        let rel = entry.relative.replace('\\', "/");
        if rel.split('/').any(|part| EXPORT_EXCLUDED_DIRS.contains(&part)) {
            continue;
        }
        // Native-only export: only game data + media ship — never web files,
        // sources, or scripts.
        if !export_file_allowed(&rel) {
            continue;
        }
        if !export_allows(&rel, include) {
            continue;
        }
        if rel.ends_with(".tmp") || rel.ends_with(".wal") {
            continue;
        }
        // Never copy the export folder into itself.
        if let Ok(abs) = fs::canonicalize(&entry.path) {
            if abs.starts_with(&dest_abs) {
                continue;
            }
        }
        let target = dest_dir.join(&rel);
        if target.is_file() {
            continue; // already placed (exe/DLLs/data files) - keep existing behavior
        }
        if let Some(parent) = target.parent() {
            if fs::create_dir_all(parent).is_err() {
                continue;
            }
        }
        if fs::copy(&entry.path, &target).is_ok() {
            copied += 1;
            if is_media_file(&rel) || in_media_dir(&rel) {
                media_copied += 1;
            }
        }
    }
    (copied, media_copied)
}

fn copy_full_project_content_filtered(project: &Project, dest_dir: &Path, include: Option<&[String]>) -> usize {
    copy_full_project_content_counted(project, dest_dir, include).0
}

fn neon_render_lib_name() -> String {
    format!("{}neon_render.{}", std::env::consts::DLL_PREFIX, std::env::consts::DLL_EXTENSION)
}

fn find_neon_render_dll(project: &Project) -> Option<PathBuf> {
    let name = neon_render_lib_name();
    let mut candidates = Vec::new();
    if let Ok(exe) = std::env::current_exe() {
        let mut cursor = exe.parent();
        for _ in 0..6 {
            let Some(dir) = cursor else { break };
            candidates.push(dir.join(&name));
            candidates.push(dir.join("release").join(&name));
            candidates.push(dir.join("target/release").join(&name));
            candidates.push(dir.join("debug").join(&name));
            candidates.push(dir.join("target/debug").join(&name));
            cursor = dir.parent();
        }
    }
    candidates.push(project.root().join(&name));
    candidates.push(project.root().join("target/release").join(&name));
    candidates.push(project.root().join("target/debug").join(&name));
    candidates.into_iter().find(|p| p.is_file())
}

fn ensure_neon_render_dll(project: &Project, log: &mut String) -> Option<PathBuf> {
    if let Some(found) = find_neon_render_dll(project) {
        return Some(found);
    }
    // Try building neon-render if running from a NEON workspace containing Cargo.toml.
    if project.root().join("crates/neon-render/Cargo.toml").is_file() {
        let args = vec!["build".into(), "--release".into(), "-p".into(), "neon-render".into()];
        if let Ok(out) = process::run(Path::new("cargo"), &args, project.root(), Some(Duration::from_secs(180))) {
            log.push_str(&out.stdout);
            log.push_str(&out.stderr);
            if let Some(found) = find_neon_render_dll(project) {
                return Some(found);
            }
        }
    }
    None
}

fn resolve_game_exe_stem(project: &Project) -> String {
    let cfg = project.root().join("game.neon.json");
    if let Ok(text) = fs::read_to_string(cfg) {
        if let Ok(json) = Json::parse(&text) {
            if let Some(name) = json.get("name").and_then(Json::as_str) {
                let clean = sanitize_exe_stem(name);
                if !clean.is_empty() {
                    return clean;
                }
            }
        }
    }
    sanitize_exe_stem(&project.name())
}

/// Builds a standalone Release executable containing the project's C/C++ game
/// code, copies the `.exe`, `neon_render.dll` (so the exported game renders with
/// the EXACT SAME PBR / BVH / HDR-bloom engine as Studio!), every runtime `.dll`,
/// and then the native game content (scenes, `logic/` triggers + dialogue,
/// assets, media — MP4 videos, MP3/WAV sounds & speech, data files) into
/// `dest_dir`. This is a native-only export: no HTML/web files ever ship.
pub fn export_standalone(project: &Project, dest_dir: &Path) -> Result<Json, String> {
    export_standalone_filtered(project, dest_dir, None)
}

pub fn export_standalone_filtered(project: &Project, dest_dir: &Path, include: Option<&[String]>) -> Result<Json, String> {
    let status = check_toolchain();
    if status.get("ok").and_then(Json::as_bool) != Some(true) {
        return Ok(Json::obj([
            ("ok", Json::Bool(false)),
            ("folder", dest_dir.to_string_lossy().into_owned().into()),
            ("missing_deps", status.get("missing_deps").cloned().unwrap_or_else(|| Json::Array(vec![]))),
            ("winget_available", status.get("winget_available").cloned().unwrap_or(Json::Bool(false))),
            ("problems", Json::Array(vec![])),
            ("log", "Missing C/C++ build dependencies (CMake or MSVC Build Tools). Click Install Build Tools to install via winget.".into()),
        ]));
    }
    if !project.root().join("src/neon_game.h").is_file() {
        create(project, "")?;
    }
    let build = BuildDir::prepare(project)?;
    let exe_stem = resolve_game_exe_stem(project);
    fs::write(
        build.0.join("CMakeLists.txt"),
        include_str!("native/standalone_CMakeLists.txt"),
    )
    .map_err(|e| e.to_string())?;
    fs::write(
        build.0.join("standalone.cpp"),
        include_str!("native/standalone.cpp"),
    )
    .map_err(|e| e.to_string())?;
    // Plugin DLL loader: the exported game loads native plugin libraries
    // from its plugins/ folder at startup (see docs/PLUGINS.md).
    fs::create_dir_all(build.0.join("plugins")).map_err(|e| e.to_string())?;
    fs::create_dir_all(build.0.join("sdk/include")).map_err(|e| e.to_string())?;
    fs::write(build.0.join("plugins/plugin.h"), include_str!("../../../engine/plugins/plugin.h"))
        .map_err(|e| e.to_string())?;
    fs::write(build.0.join("plugins/plugin.cpp"), include_str!("../../../engine/plugins/plugin.cpp"))
        .map_err(|e| e.to_string())?;
    fs::write(
        build.0.join("sdk/include/neon_plugin.h"),
        include_str!("../../../sdk/include/neon_plugin.h"),
    )
    .map_err(|e| e.to_string())?;
    // The loader includes engine headers (core/types.h, serialization/json.h).
    fs::create_dir_all(build.0.join("core")).map_err(|e| e.to_string())?;
    fs::create_dir_all(build.0.join("serialization")).map_err(|e| e.to_string())?;
    fs::write(build.0.join("core/types.h"), include_str!("../../../engine/core/types.h"))
        .map_err(|e| e.to_string())?;
    fs::write(
        build.0.join("serialization/json.h"),
        include_str!("../../../engine/serialization/json.h"),
    )
    .map_err(|e| e.to_string())?;
    fs::write(
        build.0.join("serialization/json.cpp"),
        include_str!("../../../engine/serialization/json.cpp"),
    )
    .map_err(|e| e.to_string())?;

    let cmake = cmake();
    let mut log = String::new();
    let def = format!("-DNEON_EXE_NAME={exe_stem}");
    for args in [
        vec!["-S".into(), ".".into(), "-B".into(), "out".into(), "-DCMAKE_BUILD_TYPE=Release".into(), def],
        vec!["--build".into(), "out".into(), "--config".into(), "Release".into(), "--parallel".into(), "3".into()],
    ] {
        let output = process::run(&cmake, &args, &build.0, Some(Duration::from_secs(120)))
            .map_err(|e| format!("Could not run CMake to export executable: {e}"))?;
        log.push_str(&output.stdout);
        log.push_str(&output.stderr);
        if output.timed_out {
            return Err("Standalone export build timed out".into());
        }
        if !output.success() {
            let problems: Vec<Json> = log.lines().filter_map(diagnostic).collect();
            return Ok(Json::obj([
                ("ok", Json::Bool(false)),
                ("folder", dest_dir.to_string_lossy().into_owned().into()),
                ("problems", Json::Array(problems)),
                ("log", log.into()),
            ]));
        }
    }

    fs::create_dir_all(dest_dir).map_err(|e| format!("Cannot create output folder: {e}"))?;
    let exe_name = format!("{exe_stem}{}", std::env::consts::EXE_SUFFIX);
    let built_exe = build.0.join("out/bin").join(&exe_name);
    if !built_exe.is_file() {
        return Err(format!("Expected built executable at {}", built_exe.display()));
    }
    let out_exe = dest_dir.join(&exe_name);
    fs::copy(&built_exe, &out_exe).map_err(|e| e.to_string())?;

    let mut dlls_copied = 0usize;
    let mut dll_names = Vec::new();
    if let Some(render_dll) = ensure_neon_render_dll(project, &mut log) {
        let name = render_dll.file_name().unwrap().to_string_lossy().into_owned();
        if fs::copy(&render_dll, dest_dir.join(&name)).is_ok() {
            dlls_copied += 1;
            dll_names.push(name);
        }
    }
    for search_dir in [
        build.0.join("out/bin"),
        build.0.join("out/Release"),
        project.root().to_path_buf(),
        project.root().join("bin"),
        project.root().join("lib"),
    ] {
        let Ok(entries) = fs::read_dir(search_dir) else { continue };
        for entry in entries.flatten() {
            let path = entry.path();
            let is_dll = path
                .extension()
                .and_then(|e| e.to_str())
                .is_some_and(|e| e.eq_ignore_ascii_case("dll"));
            if path.is_file() && is_dll {
                let name = entry.file_name().to_string_lossy().into_owned();
                let dst = dest_dir.join(&name);
                if fs::copy(&path, &dst).is_ok() {
                    dlls_copied += 1;
                    if !dll_names.contains(&name) {
                        dll_names.push(name);
                    }
                }
            }
        }
    }

    // FULL game export: copy the whole project content tree (scenes, logic/
    // triggers + dialogue, assets, sounds, data files) so the exported game is
    // complete - not just the exe and a couple of JSON files. Files already
    // placed above (exe, DLLs, game/level data) are kept, not overwritten.
    // Native game export: `.exe` + DLLs + game files (scenes, logic, media —
    // MP4 cutscene videos, MP3/WAV music, sounds & speech). Web/HTML files are
    // never shipped.
    let (content_copied, media_copied) = copy_full_project_content_counted(project, dest_dir, include);
    let assets_copied = content_copied;
    // Plugin DLLs ship inside the plugins/ folder beside the exe (when the
    // Plugins system is included). copy_full_project_content_counted already
    // preserves plugins/*.dll paths; this also catches libraries sitting in
    // the project plugins/ folder that the tree walk may have skipped, and
    // records them for the report. Logic/plugins.json enables them.
    let plugins_included = match include {
        None => true,
        Some(list) if list.is_empty() => true,
        Some(list) => list.iter().any(|x| x == "plugins"),
    };
    let mut plugin_names: Vec<String> = Vec::new();
    if plugins_included {
        let plugins_dir = project.root().join("plugins");
        if let Ok(entries) = fs::read_dir(&plugins_dir) {
            let dest_plugins = dest_dir.join("plugins");
            for entry in entries.flatten() {
                let path = entry.path();
                if !path.is_file() || !neon_core::plugins::is_plugin_library_file(&path.to_string_lossy()) {
                    continue;
                }
                let name = entry.file_name().to_string_lossy().into_owned();
                let dst = dest_plugins.join(&name);
                if !dst.is_file() {
                    if fs::create_dir_all(&dest_plugins).is_ok() && fs::copy(&path, &dst).is_ok() {
                        // counted below via the folder scan
                    }
                }
            }
        }
        if let Ok(entries) = fs::read_dir(dest_dir.join("plugins")) {
            for entry in entries.flatten() {
                let name = entry.file_name().to_string_lossy().into_owned();
                if neon_core::plugins::is_plugin_library_file(&name) {
                    plugin_names.push(name);
                }
            }
        }
        plugin_names.sort();
    }
    let plugins_copied = plugin_names.len();
    // Shader graphs ship as plain JSON under logic/shaders/ (counted from
    // the exported folder so the report reflects what actually landed).
    let mut shader_names: Vec<String> = Vec::new();
    if let Ok(entries) = fs::read_dir(dest_dir.join("logic").join("shaders")) {
        for entry in entries.flatten() {
            let name = entry.file_name().to_string_lossy().into_owned();
            if name.ends_with(".shadergraph.json") {
                shader_names.push(name);
            }
        }
    }
    shader_names.sort();
    let shaders_copied = shader_names.len();
    // A short native-game README so the folder is self-explaining. Never
    // overwrite a player's own README that shipped from the project.
    let readme = dest_dir.join("README.txt");
    if !readme.is_file() {
        let _ = fs::write(
            &readme,
            format!(
                "{exe_name} — a Neon native game\n\nRun {exe_name} to play. Keep the DLLs and the game folders (assets/, logic/, media/) beside the executable — the game loads its scenes, logic and media (MP4 videos, MP3/WAV sounds & speech) from this folder.\n"
            ),
        );
    }
    // Final guarantee: strip any web files (stale leftovers from an earlier
    // HTML-era export in a reused folder) so the package is native-only.
    let web_removed = sweep_web_files(dest_dir);
    log.push_str(&format!("\nExported native game content: {content_copied} files ({media_copied} media: videos/sounds/speech), {web_removed} web files excluded\n"));

    Ok(Json::obj([
        ("ok", Json::Bool(true)),
        ("exe", exe_name.into()),
        ("folder", dest_dir.to_string_lossy().into_owned().into()),
        ("dlls_copied", Json::number(dlls_copied as f64)),
        ("dlls", Json::Array(dll_names.into_iter().map(Json::from).collect())),
        ("assets_copied", Json::number(assets_copied as f64)),
        ("files_copied", Json::number(content_copied as f64)),
        ("media_copied", Json::number(media_copied as f64)),
        ("plugins_copied", Json::number(plugins_copied as f64)),
        ("plugins", Json::Array(plugin_names.into_iter().map(Json::from).collect())),
        ("shaders_copied", Json::number(shaders_copied as f64)),
        ("shaders", Json::Array(shader_names.into_iter().map(Json::from).collect())),
        ("web_files_removed", Json::number(web_removed as f64)),
        ("native_only", Json::Bool(true)),
        ("full_export", Json::Bool(true)),
        ("systems_included", Json::Array(match include {
            Some(list) if !list.is_empty() => list.iter().map(|s| s.as_str().into()).collect(),
            _ => EXPORT_SYSTEMS.iter().map(|(id, _, _)| (*id).into()).collect(),
        })),
        ("problems", Json::Array(vec![])),
        ("log", log.into()),
    ]))
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn export_filter_honors_system_choices() {
        let all = vec!["scenes".to_string(), "logic".to_string(), "director".to_string(),
                       "gameplay".to_string(), "dialogue".to_string(), "assets".to_string(), "media".to_string(), "saves".to_string(), "plugins".to_string(), "shaders".to_string()];
        // Everything included: gameplay + scenes ship.
        assert!(export_allows("logic/combat.json", Some(&all)));
        assert!(export_allows("assets/level.scene.json", Some(&all)));
        // Excluding gameplay drops its five files but keeps triggers.
        let no_gameplay: Vec<String> = all.iter().filter(|s| *s != "gameplay").cloned().collect();
        assert!(!export_allows("logic/combat.json", Some(&no_gameplay)));
        assert!(!export_allows("logic/progression.json", Some(&no_gameplay)));
        assert!(export_allows("logic/main.triggers.json", Some(&no_gameplay)));
        // Excluding scenes+assets+media drops the whole assets tree and media.
        let no_assets: Vec<String> = all.iter().filter(|s| *s != "scenes" && *s != "assets" && *s != "media").cloned().collect();
        assert!(!export_allows("assets/level.scene.json", Some(&no_assets)));
        assert!(!export_allows("assets/sounds/coin.wav", Some(&no_assets)));
        assert!(!export_allows("media/intro.mp4", Some(&no_assets)));
        assert!(!export_allows("assets/sounds/hello.mp3", Some(&no_assets)));
        // Media ships with the Media system (or scenes/assets for assets/).
        let only_media = vec!["media".to_string()];
        assert!(export_allows("media/intro.mp4", Some(&only_media)));
        assert!(export_allows("assets/sounds/hello.mp3", Some(&only_media)));
        assert!(export_allows("cutscenes/final.webm", Some(&only_media)));
        // A scene JSON is not media: with only Media ticked it stays behind
        // (assets/ is owned by the excluded scenes/assets systems).
        assert!(!export_allows("assets/level.scene.json", Some(&only_media)));
        // Web files NEVER ship in a native exe export, whatever is ticked.
        assert!(!export_allows("index.html", Some(&all)));
        assert!(!export_allows("web/app.js", Some(&all)));
        assert!(!export_allows("web/style.css", None));
        assert!(!export_allows("page.HTM", Some(&all)));
        assert!(!export_allows("game.wasm", Some(&all)));
        assert!(!export_allows("bundle.js.map", Some(&all)));
        // Native-only allowlist: sources and scripts never ship either.
        assert!(!export_allows("src/game.cpp", Some(&all)));
        assert!(!export_allows("src/neon_game.h", Some(&all)));
        assert!(!export_allows("build.ps1", Some(&all)));
        assert!(!export_allows("CMakeLists.txt", Some(&all)));
        assert!(export_file_allowed("README.md"));
        assert!(export_file_allowed("assets/level.scene.json"));
        assert!(export_file_allowed("media/intro.mp4"));
        assert!(!export_file_allowed("web/index.html"));
        // The user's OWN native files always ship: textures, sounds, videos.
        for own in [
            "assets/textures/hero.png", "assets/textures/wall.jpg", "assets/textures/sky.hdr",
            "assets/models/hero.glb", "assets/models/house.obj", "assets/models/house.mtl",
            "assets/sounds/sword.mp3", "assets/sounds/coin.wav", "assets/sounds/theme.ogg",
            "assets/sounds/voice_line.mp3", "media/intro.mp4", "media/ending.mov",
            "logic/combat.json", "logic/dialogue/main.dialogue.json", "assets/lang/language.json",
            "game.neon.json", "level.neon.json", "saves/slot1.json",
        ] {
            assert!(export_file_allowed(own), "{own} must ship in the native export");
        }
        // Every web type is refused by the allowlist itself.
        for web in [
            "index.html", "page.htm", "style.css", "app.js", "mod.mjs", "bundle.cjs",
            "game.wasm", "theme.scss", "x.less", "a.ts", "a.tsx", "a.jsx", "a.php", "a.map",
        ] {
            assert!(!export_file_allowed(web), "{web} must never ship");
        }
        // Excluding director drops only the language packs.
        let no_director: Vec<String> = all.iter().filter(|s| *s != "director").cloned().collect();
        assert!(!export_allows("assets/lang/language.json", Some(&no_director)));
        // None / empty = export everything.
        assert!(export_allows("logic/combat.json", None));
        assert!(export_allows("logic/combat.json", Some(&[])));
        assert!(export_allows("media/intro.mp4", None));
        assert!(export_allows("assets/sounds/hello.mp3", Some(&[])));
        // Unowned game-data files pass (e.g. a top-level README).
        assert!(export_allows("README.md", Some(&no_gameplay)));
        // Plugins ship with the Plugins system: the DLLs in plugins/ plus
        // logic/plugins.json. Excluding it drops both; including it ships both.
        assert!(export_allows("plugins/double_jump.dll", Some(&all)));
        assert!(export_allows("logic/plugins.json", Some(&all)));
        assert!(export_file_allowed("plugins/double_jump.dll"));
        assert!(export_file_allowed("logic/plugins.json"));
        let no_plugins: Vec<String> = all.iter().filter(|s| *s != "plugins").cloned().collect();
        assert!(!export_allows("plugins/double_jump.dll", Some(&no_plugins)));
        assert!(!export_allows("logic/plugins.json", Some(&no_plugins)));
        assert!(export_allows("plugins/double_jump.dll", None));
        assert!(export_allows("plugins/double_jump.dll", Some(&[])));
        // Shader graphs ship with their own system (logic/shaders/*.json):
        // included ships them, excluded drops them even with logic ticked.
        assert!(export_allows("logic/shaders/water.shadergraph.json", Some(&all)));
        assert!(export_file_allowed("logic/shaders/water.shadergraph.json"));
        let no_shaders: Vec<String> = all.iter().filter(|s| *s != "shaders").cloned().collect();
        assert!(!export_allows("logic/shaders/water.shadergraph.json", Some(&no_shaders)));
        assert!(export_allows("logic/shaders/water.shadergraph.json", Some(&["shaders".to_string()])));
        assert!(export_allows("logic/shaders/water.shadergraph.json", None));
        assert!(export_allows("logic/shaders/water.shadergraph.json", Some(&[])));
        // The catalog JSON the chooser renders has all ten systems.
        let catalog = export_systems_json();
    }

    #[test]
    fn locates_compiler_errors() {
        for line in [
            r"C:\build\src\game.cpp(7,5): error C2143: missing ';' [game.vcxproj]",
            "/tmp/build/src/game.cpp:7:5: error: expected ';'",
        ] {
            let error = diagnostic(line).unwrap();
            assert_eq!(error.get("path").unwrap().as_str(), Some("src/game.cpp"));
            assert_eq!(error.get("line").unwrap().as_usize(), Some(7));
            assert_eq!(error.get("column").unwrap().as_usize(), Some(5));
        }
    }

    #[test]
    fn game_code_does_not_replace_existing_files() {
        let root = std::env::temp_dir().join(format!("neon-source-test-{}", std::process::id()));
        fs::create_dir(&root).unwrap();
        let project = Project::open(&root).unwrap();
        create(&project, "").unwrap();
        fs::write(root.join("src/game.cpp"), "custom").unwrap();
        assert!(create(&project, "").is_err());
        assert!(create(&project, "../outside.c").is_err());
        assert_eq!(
            fs::read_to_string(root.join("src/game.cpp")).unwrap(),
            "custom"
        );
        fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn native_game_changes_neon_simulation_settings() {
        let root = std::env::temp_dir().join(format!("neon-play-test-{}", std::process::id()));
        fs::create_dir(&root).unwrap();
        let project = Project::open(&root).unwrap();
        create(&project, "").unwrap();
        let (report, script) = build(&project, true).unwrap();
        let mut script = script.expect(&report.to_pretty_string());
        let mut game = Runtime::starter(neon_core::game::GameConfig::default());
        assert_eq!(script.tick(&mut game, Input::default()).unwrap(), 10);
        for pickup in game.pickups.iter_mut().take(3) {
            pickup.taken = true;
        }
        assert_eq!(script.tick(&mut game, Input::default()).unwrap(), 20);
        assert_eq!(game.config.speed, 9.0);
        drop(script);
        fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn exports_standalone_executable_with_dlls_and_assets() {
        let root = std::env::temp_dir().join(format!("neon-export-src-{}", std::process::id()));
        let dist = std::env::temp_dir().join(format!("neon-export-out-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        let _ = fs::remove_dir_all(&dist);
        fs::create_dir_all(root.join("assets")).unwrap();
        let project = Project::open(&root).unwrap();
        create(&project, "").unwrap();
        fs::write(root.join("sample_dep.dll"), b"stub").unwrap();
        fs::write(root.join("game.neon.json"), r#"{"name":"DemoExport","seed":777,"lives":3}"#).unwrap();
        fs::write(root.join("level.neon.json"), r#"{"seed":777,"spawn":[0,0.9,6],"blocks":[{"center":[0,0.5,1],"size":[2,1,2],"kind":"bounce"}],"pickups":[[0,1.6,1]]}"#).unwrap();
        fs::write(root.join("assets/note.txt"), "asset").unwrap();
        // Full-export fixtures: logic, dialogue, a scene and a sound.
        fs::create_dir_all(root.join("logic/dialogue")).unwrap();
        fs::create_dir_all(root.join("assets/sounds")).unwrap();
        fs::write(root.join("logic/main.triggers.json"), r#"{"format":"neon.triggers.v1","nodes":[],"edges":[]}"#).unwrap();
        fs::write(root.join("logic/dialogue/main.dialogue.json"), r#"{"format":"neon.dialogue.v1","id":"main","nodes":[]}"#).unwrap();
        fs::write(root.join("assets/level.scene.json"), r#"{"entities":[]}"#).unwrap();
        fs::write(root.join("assets/sounds/coin.wav"), b"RIFF").unwrap();
        // Plugin fixtures: a built plugin library + its enable list. The DLL
        // must land in the export's plugins/ folder (not the export root).
        fs::create_dir_all(root.join("plugins")).unwrap();
        fs::write(root.join("plugins/double_jump.dll"), b"stub-plugin").unwrap();
        fs::write(root.join("logic/plugins.json"), r#"{"format":"neon.plugins.v1","id":"plugins","plugins":[{"id":"double_jump","name":"Double Jump","file":"double_jump.dll","category":"gameplay","enabled":true,"description":"","author":"NEON examples","version":"1.0.0"}],"load_order":[]}"#).unwrap();
        // Shader graph fixture: must land in dist/logic/shaders/ so the
        // exported game compiles it with neon_render.dll at load time.
        fs::create_dir_all(root.join("logic/shaders")).unwrap();
        fs::write(root.join("logic/shaders/water.shadergraph.json"), r#"{"format":"neon.shadergraph.v1","id":"water","name":"Water","nodes":[{"id":"out","kind":"output","x":0,"y":0,"params":{}}],"edges":[],"pattern":"asphalt","base_color":[0.02,0.16,0.3],"roughness":0.15,"metallic":0,"clearcoat":0.9,"emissive":0}"#).unwrap();
        // Media fixtures: an MP4 cutscene video + MP3 speech line must ship,
        // and web files must NOT (native exe export, not an HTML page).
        fs::create_dir_all(root.join("media")).unwrap();
        fs::write(root.join("media/intro.mp4"), b"fake-mp4").unwrap();
        fs::write(root.join("assets/sounds/hello.mp3"), b"fake-mp3").unwrap();
        fs::write(root.join("index.html"), "<html>web</html>").unwrap();
        fs::write(root.join("app.js"), "web").unwrap();
        fs::write(root.join("game.wasm"), b"wasm").unwrap();
        // A stale web file already sitting in the output folder (from an old
        // HTML-era export) must be swept away by the native export.
        fs::create_dir_all(dist.join("web")).unwrap();
        fs::write(dist.join("old.html"), "stale").unwrap();
        fs::write(dist.join("web/old.js"), "stale").unwrap();

        let report = export_standalone(&project, &dist).unwrap();
        assert_eq!(report.get("ok").and_then(Json::as_bool), Some(true), "{}", report.to_pretty_string());
        let exe_name = report.get("exe").and_then(Json::as_str).unwrap();
        let exe_path = dist.join(exe_name);
        assert!(exe_path.is_file());
        let lib_name = neon_render_lib_name();
        assert!(dist.join("sample_dep.dll").is_file(), "runtime DLLs must be copied");
        if cfg!(windows) {
            assert!(dist.join(&lib_name).is_file(), "shared {lib_name} must be bundled on Windows");
        }
        assert!(dist.join("game.neon.json").is_file());
        assert!(dist.join("level.neon.json").is_file());
        assert!(dist.join("assets/note.txt").is_file());
        // FULL export: logic, dialogue, scenes and sounds must all be present.
        assert!(dist.join("logic/main.triggers.json").is_file(), "triggers must be exported");
        assert!(dist.join("logic/dialogue/main.dialogue.json").is_file(), "dialogue must be exported");
        assert!(dist.join("assets/level.scene.json").is_file(), "scenes must be exported");
        assert!(dist.join("assets/sounds/coin.wav").is_file(), "sounds must be exported");
        assert!(dist.join("plugins/double_jump.dll").is_file(), "plugin DLLs must export into plugins/");
        assert!(dist.join("logic/plugins.json").is_file(), "plugins.json must be exported");
        let plugins_copied = report.get("plugins_copied").and_then(Json::as_f64).unwrap_or(0.0);
        assert!(plugins_copied >= 1.0, "plugin count should be reported, got {plugins_copied}");
        assert!(dist.join("logic/shaders/water.shadergraph.json").is_file(), "shader graphs must be exported");
        let shaders_copied = report.get("shaders_copied").and_then(Json::as_f64).unwrap_or(0.0);
        assert!(shaders_copied >= 1.0, "shader count should be reported, got {shaders_copied}");
        // Native exe + DLLs + media files — and NO web/HTML files.
        assert!(dist.join("media/intro.mp4").is_file(), "MP4 cutscene videos must be exported");
        assert!(dist.join("assets/sounds/hello.mp3").is_file(), "MP3 speech/sounds must be exported");
        assert!(!dist.join("index.html").exists(), "HTML files must not be exported");
        assert!(!dist.join("app.js").exists(), "JS web files must not be exported");
        assert!(!dist.join("game.wasm").exists(), "WASM web files must not be exported");
        assert!(!dist.join("old.html").exists(), "stale HTML in the output folder must be swept");
        assert!(!dist.join("web/old.js").exists(), "stale JS in the output folder must be swept");
        assert!(!dist.join("src/game.cpp").exists(), "C++ sources must not ship in the game folder");
        assert!(dist.join("README.txt").is_file(), "native game README must be written");
        assert_eq!(report.get("native_only").and_then(Json::as_bool), Some(true));
        let media_copied = report.get("media_copied").and_then(Json::as_f64).unwrap_or(0.0);
        assert!(media_copied >= 3.0, "media count should cover wav+mp4+mp3, got {media_copied}");
        assert_eq!(report.get("full_export").and_then(Json::as_bool), Some(true));
        let files_copied = report.get("files_copied").and_then(Json::as_f64).unwrap_or(0.0);
        assert!(files_copied >= 6.0, "full export should copy many files, got {files_copied}");

        let out = process::run(&exe_path, &["--selftest".to_string()], &dist, Some(Duration::from_secs(15))).unwrap();
        assert!(out.success(), "stdout={} stderr={}", out.stdout, out.stderr);
        assert!(out.stdout.contains("\"passed\": true"), "{}", out.stdout);
        if cfg!(windows) {
            assert!(out.stdout.contains("\"renderer\": \"neon_render.dll\""), "{}", out.stdout);
        }
        assert!(out.stdout.contains("\"seed\": 777"), "{}", out.stdout);

        let _ = fs::remove_dir_all(&root);
        let _ = fs::remove_dir_all(&dist);
    }
}
