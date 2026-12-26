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
}
