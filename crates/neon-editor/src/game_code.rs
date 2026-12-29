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

fn cmake() -> PathBuf {
    #[cfg(windows)]
    if let Some(base) = std::env::var_os("ProgramFiles") {
        for edition in ["Community", "Professional", "Enterprise", "BuildTools"] {
            let path = PathBuf::from(&base)
                .join("Microsoft Visual Studio/2022")
                .join(edition)
                .join("Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe");
            if path.is_file() {
                return path;
            }
        }
    }
    PathBuf::from("cmake")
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
        let stamp = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map_err(|e| e.to_string())?
            .as_nanos();
        let root = std::env::temp_dir().join(format!("neon-game-{}-{stamp}", std::process::id()));
        fs::create_dir(&root).map_err(|e| e.to_string())?;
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
    request: mpsc::Sender<String>,
    response: mpsc::Receiver<String>,
    _build: BuildDir,
}

impl Drop for Script {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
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
        std::thread::spawn(move || {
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
            request,
            response,
            _build: build,
        })
    }

    pub fn tick(&mut self, game: &mut Runtime, input: Input) -> Result<usize, String> {
        let config = &mut game.config;
        self.request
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
            .recv_timeout(Duration::from_millis(500))
            .map_err(|e| format!("neon_tick stopped responding: {e}"))?;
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

fn copy_dir_recursive(src: &Path, dst: &Path, copied: &mut usize) -> Result<(), String> {
    if !src.exists() { return Ok(()); }
    fs::create_dir_all(dst).map_err(|e| e.to_string())?;
    for entry in fs::read_dir(src).map_err(|e| e.to_string())? {
        let entry = entry.map_err(|e| e.to_string())?;
        let path = entry.path();
        let target = dst.join(entry.file_name());
        if path.is_dir() {
            copy_dir_recursive(&path, &target, copied)?;
        } else if path.is_file() {
            fs::copy(&path, &target).map_err(|e| e.to_string())?;
            *copied += 1;
        }
    }
    Ok(())
}

/// Builds a standalone Release executable containing the project's C/C++ game
/// code, copies the `.exe`, every runtime `.dll`, and game data (`game.neon.json`,
/// `level.neon.json`, `assets/`) into `dest_dir`.
pub fn export_standalone(project: &Project, dest_dir: &Path) -> Result<Json, String> {
    if !project.root().join("src/neon_game.h").is_file() {
        create(project, "")?;
    }
    let build = BuildDir::prepare(project)?;
    let exe_stem = sanitize_exe_stem(&project.name());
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

    let mut assets_copied = 0usize;
    for data_file in ["game.neon.json", "level.neon.json"] {
        let src = project.root().join(data_file);
        if src.is_file() {
            fs::copy(&src, dest_dir.join(data_file)).map_err(|e| e.to_string())?;
            assets_copied += 1;
        }
    }
    copy_dir_recursive(&project.root().join("assets"), &dest_dir.join("assets"), &mut assets_copied)?;

    Ok(Json::obj([
        ("ok", Json::Bool(true)),
        ("exe", exe_name.into()),
        ("folder", dest_dir.to_string_lossy().into_owned().into()),
        ("dlls_copied", Json::number(dlls_copied as f64)),
        ("dlls", Json::Array(dll_names.into_iter().map(Json::from).collect())),
        ("assets_copied", Json::number(assets_copied as f64)),
        ("problems", Json::Array(vec![])),
        ("log", log.into()),
    ]))
}

#[cfg(test)]
mod tests {
    use super::*;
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

        let report = export_standalone(&project, &dist).unwrap();
        assert_eq!(report.get("ok").and_then(Json::as_bool), Some(true), "{}", report.to_pretty_string());
        let exe_name = report.get("exe").and_then(Json::as_str).unwrap();
        let exe_path = dist.join(exe_name);
        assert!(exe_path.is_file());
        assert!(dist.join("sample_dep.dll").is_file(), "runtime DLLs must be copied");
        assert!(dist.join("game.neon.json").is_file());
        assert!(dist.join("level.neon.json").is_file());
        assert!(dist.join("assets/note.txt").is_file());

        let out = process::run(&exe_path, &["--selftest".to_string()], &dist, Some(Duration::from_secs(10))).unwrap();
        assert!(out.success(), "stdout={} stderr={}", out.stdout, out.stderr);
        assert!(out.stdout.contains("\"passed\": true"), "{}", out.stdout);
        assert!(out.stdout.contains("\"seed\": 777"), "{}", out.stdout);

        let _ = fs::remove_dir_all(&root);
        let _ = fs::remove_dir_all(&dist);
    }
}
