use crate::studio::Studio;
use crate::game_code;
use neon_core::{
    highlight::{Highlighter, Language},
    mesh::PrimitiveKind,
    process::Job,
    render::{Quality, Settings},
    viewport::{self, Camera, Vec3},
    Json, McpServer, Project, Scene, Theme, Transform,
};
use std::{fs, path::PathBuf, sync::Mutex};
use tauri::State;

struct Workspace {
    project: Project,
    cli: Option<PathBuf>,
    light: bool,
    studio: Studio,
    mcp: McpServer,
    camera: Camera,
    scene: Option<Scene>,
    watched: Option<(PathBuf, std::time::SystemTime)>,
    job: Option<Job>,
    build_pending: bool,
    game_building: bool,
    start_world: Option<String>,
}

type Editor<'a> = State<'a, Mutex<Workspace>>;

impl Workspace {
    fn path(&self, relative: &str) -> Result<PathBuf, String> {
        let path = self.project.resolve(relative)?;
        let canonical = path.canonicalize().map_err(|e| e.to_string())?;
        if !canonical.starts_with(self.project.root()) || !canonical.is_file() {
            return Err("File outside project".into());
        }
        Ok(canonical)
    }

    fn start(&mut self, program: PathBuf, args: &[&str]) -> Result<String, String> {
        if self.job.is_some() {
            return Err("A task is already running".into());
        }
        let args = args.iter().map(|s| s.to_string()).collect::<Vec<_>>();
        let job = Job::spawn(&program, &args, self.project.root()).map_err(|e| e.to_string())?;
        let command = job.command_line().to_string();
        self.job = Some(job);
        Ok(command)
    }

    fn frame(&mut self) {
        self.camera = Camera::default();
        if let Some((lo, hi)) = self.scene.as_ref().and_then(Scene::position_bounds) {
            self.camera.frame(
                Vec3::new(lo[0] - 4.0, lo[1], lo[2] - 4.0),
                Vec3::new(hi[0] + 4.0, hi[1] + 3.0, hi[2] + 4.0),
            );
        }
    }
}

#[tauri::command]
fn project(state: Editor) -> String {
    let ws = state.lock().unwrap();
    let files = ws
        .project
        .tree()
        .into_iter()
        .filter(|f| !f.is_dir)
        .map(|f| Json::from(f.relative))
        .collect();
    let tools = McpServer::tool_definitions();
    Json::obj([
        ("name", ws.project.name().into()),
        ("files", Json::Array(files)),
        ("cli", Json::Bool(ws.cli.is_some())),
        ("light", Json::Bool(ws.light)),
        ("playWorld", ws.start_world.clone().unwrap_or_default().into()),
        ("tools", Json::Array(tools)),
        (
            "primitives",
            Json::Array(
                PrimitiveKind::ALL
                    .iter()
                    .map(|k| k.as_str().into())
                    .collect(),
            ),
        ),
    ])
    .to_compact_string()
}

#[tauri::command]
fn open_file(state: Editor, path: String) -> Result<String, String> {
    let ws = state.lock().unwrap();
    let file = ws.path(&path)?;
    if fs::metadata(&file).map_err(|e| e.to_string())?.len() > 8 * 1024 * 1024 {
        return Err("File exceeds the 8 MiB editor limit".into());
    }
    let text = fs::read_to_string(&file).map_err(|e| e.to_string())?;
    if text.contains('\0') {
        return Err("Select a text file".into());
    }
    Ok(text)
}

#[tauri::command]
fn reload_scene(state: Editor, path: String) -> Result<Option<String>, String> {
    let mut ws = state.lock().unwrap();
    let file = ws.path(&path)?;
    let modified = Project::modified(&file).ok_or("Cannot read scene timestamp")?;
    if ws.watched.as_ref() == Some(&(file.clone(), modified)) {
        return Ok(None);
    }
    let text = fs::read_to_string(&file).map_err(|e| e.to_string())?;
    ws.watched = Some((file, modified));
    Ok(Some(text))
}

#[tauri::command]
fn save_file(state: Editor, path: String, text: String, original: String) -> Result<(), String> {
    let ws = state.lock().unwrap();
    let file = ws.path(&path)?;
    if fs::read_to_string(&file).map_err(|e| e.to_string())? != original {
        return Err("File changed on disk. Reopen it before saving.".into());
    }
    fs::write(file, text).map_err(|e| e.to_string())
}

#[tauri::command]
async fn save_viewport_png(bytes: Vec<u8>) -> Result<Option<String>, String> {
    if bytes.len() > 32 * 1024 * 1024 || !bytes.starts_with(b"\x89PNG\r\n\x1a\n") {
        return Err("Invalid or oversized PNG image".into());
    }
    tauri::async_runtime::spawn_blocking(move || {
        let Some(path) = rfd::FileDialog::new()
            .set_title("Save viewport image")
            .set_file_name("neon-viewport.png")
            .add_filter("PNG image", &["png"])
            .save_file() else { return Ok(None) };
        fs::write(&path, bytes).map_err(|error| format!("Could not save image: {error}"))?;
        Ok(Some(path.to_string_lossy().into_owned()))
    }).await.map_err(|error| error.to_string())?
}

#[tauri::command]
fn new_scene(state: Editor) -> Result<String, String> {
    let ws = state.lock().unwrap();
    let path = ws.project.default_scene_path();
    let dir = path.parent().unwrap();
    fs::create_dir_all(dir).map_err(|e| e.to_string())?;
    if !dir
        .canonicalize()
        .map_err(|e| e.to_string())?
        .starts_with(ws.project.root())
    {
        return Err("Scene directory outside project".into());
    }
    let mut file = fs::OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(&path)
        .map_err(|e| e.to_string())?;
    use std::io::Write;
    file.write_all(Scene::new("New Scene").to_pretty_string().as_bytes())
        .map_err(|e| e.to_string())?;
    Ok(ws.project.relative(&path))
}

#[tauri::command]
fn highlight(path: String, text: String, light: bool) -> Vec<Vec<(String, u32)>> {
    let theme = if light {
        Theme::neon_light()
    } else {
        Theme::neon_dark()
    };
    let mut lexer = Highlighter::new(Language::from_path(path));
    text.split('\n')
        .map(|line| {
            // The lexer only returns styled ranges. Preserve the intervening
            // identifiers and whitespace so the overlay matches the textarea.
            let mut runs = Vec::new();
            let mut offset = 0;
            for token in lexer.line(line) {
                if token.start < offset || !line.is_char_boundary(token.start)
                    || !line.is_char_boundary(token.end) {
                    continue;
                }
                if offset < token.start {
                    runs.push((line[offset..token.start].to_string(), theme.text));
                }
                runs.push((line[token.start..token.end].to_string(), theme.syntax(token.kind)));
                offset = token.end;
            }
            if offset < line.len() {
                runs.push((line[offset..].to_string(), theme.text));
            }
            runs
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn highlighted_text_preserves_identifiers_whitespace_and_unicode() {
        let text = "\tconst float walk_speed = 6.0f;\n\nplayer->speed = walk_speed; // café\n名前";
        for path in ["game.cpp", "collect.c", "notes.txt"] {
            let rows = highlight(path.into(), text.into(), false);
            let plain = rows.into_iter().map(|row| row.into_iter().map(|(word, _)| word).collect::<String>())
                .collect::<Vec<_>>().join("\n");
            assert_eq!(plain, text);
        }
    }
}

#[tauri::command]
fn edit_scene(
    state: Editor,
    text: String,
    action: String,
    index: usize,
    axis: usize,
    value: f32,
) -> Result<String, String> {
    let mut ws = state.lock().unwrap();
    let mut scene = Scene::parse(&text)?;
    if action == "add" {
        scene.add_entity(format!("Entity {}", scene.len() + 1), Transform::default());
    } else {
        let entity = scene.entities.get(index).ok_or("Select an entity")?;
        let handle = entity.handle.clone();
        let mut transform = entity.transform;
        match action.as_str() {
            "remove" => {
                scene.remove_entity(&handle);
            }
            "position" | "scale" if axis < 3 && value.is_finite() => {
                if action == "position" {
                    transform.position[axis] = value;
                } else {
                    transform.scale[axis] = value;
                }
                scene.set_transform(&handle, transform)?;
            }
            _ => return Err("Invalid scene edit".into()),
        }
    }
    let result = scene.to_pretty_string();
    ws.scene = Some(scene);
    Ok(result)
}

#[tauri::command]
fn viewport_frame(
    state: Editor,
    text: Option<String>,
    width: f32,
    height: f32,
    motion: String,
    x: f32,
    y: f32,
) -> Result<String, String> {
    let mut ws = state.lock().unwrap();
    if let Some(text) = text {
        ws.scene = Some(Scene::parse(&text)?);
    }
    match motion.as_str() {
        "orbit" => ws.camera.orbit(x, y),
        "pan" => ws.camera.pan(x, y),
        "zoom" => ws.camera.zoom(x),
        "fly" => ws.camera.fly(x, y),
        "frame" => ws.frame(),
        _ => {}
    }
    let scene = ws
        .scene
        .as_ref()
        .ok_or("Open a NEON scene to inspect its entities")?;
    let camera = &ws.camera;
    let grid = viewport::grid_lines(camera, width, height, 24.0, 2.0);
    let faces = viewport::scene_faces(scene, camera, width, height);
    let grid = grid
        .into_iter()
        .map(|line| {
            Json::Array(vec![
                line.start[0].into(),
                line.start[1].into(),
                line.end[0].into(),
                line.end[1].into(),
                Json::Bool(line.major),
            ])
        })
        .collect();
    let faces = faces
        .into_iter()
        .map(|face| {
            let mut data = vec![
                Json::number(face.entity as f64),
                Json::number(face.tint as f64),
                face.shade.into(),
            ];
            data.extend(face.corners.into_iter().flatten().map(Json::from));
            Json::Array(data)
        })
        .collect();
    Ok(Json::obj([("grid", Json::Array(grid)), ("faces", Json::Array(faces))]).to_compact_string())
}

#[tauri::command]
fn task(state: Editor, action: String, path: String, quality: String, hour: Option<u8>,
        use_gpu: bool) -> Result<String, String> {
    let mut ws = state.lock().unwrap();
    if action == "stop" {
        ws.build_pending = false;
        if let Some(job) = &ws.job {
            job.kill();
        }
        return Ok("Stopping task".into());
    }
    if action == "build" {
        let command = ws.start(
            "cmake".into(),
            &["--preset", "release", "-DNEON_BUILD_TESTS=ON"],
        )?;
        ws.build_pending = true;
        return Ok(command);
    }
    let cli = ws.cli.clone().ok_or("Build the engine or set NEON_CLI")?;
    match action.as_str() {
        "test" => ws.start(cli, &["test", "--all"]),
        "doctor" => ws.start(cli, &["doctor", "--json"]),
        "validate" | "render" => {
            let path = ws.path(&path)?;
            let input = path.to_str().ok_or("Invalid path")?;
            if action == "validate" {
                ws.start(cli, &["scene", "validate", input, "--json"])
            } else {
                if !matches!(quality.as_str(), "preview" | "extra_high" | "ultra") {
                    return Err("Invalid render quality".into());
                }
                let mut args = vec!["render", input, "--quality", quality.as_str(), "--json"];
                if use_gpu {
                    args.push("--vulkan");
                }
                let time;
                if let Some(value) = hour {
                    if value > 23 {
                        return Err("Hour must be between 0 and 23".into());
                    }
                    time = value.to_string();
                    args.extend(["--time", time.as_str()]);
                }
                ws.start(cli, &args)
            }
        }
        _ => Err("Unknown task".into()),
    }
}

#[tauri::command]
fn render_image(state: Editor, path: String) -> Result<tauri::ipc::Response, String> {
    let output = PathBuf::from(path).with_extension("png");
    let file = state.lock().unwrap().path(output.to_str().ok_or("Invalid image path")?)?;
    if fs::metadata(&file).map_err(|e| e.to_string())?.len() > 40 * 1024 * 1024 {
        return Err("Open the full resolution PNG in the project folder".into());
    }
    let bytes = fs::read(file).map_err(|e| e.to_string())?;
    if !bytes.starts_with(b"\x89PNG\r\n\x1a\n") {
        return Err("Invalid rendered PNG".into());
    }
    Ok(tauri::ipc::Response::new(bytes))
}

#[tauri::command]
fn poll(state: Editor) -> (bool, Vec<String>) {
    let mut ws = state.lock().unwrap();
    let Some(job) = &ws.job else {
        return (false, vec![]);
    };
    let mut lines = job
        .drain()
        .into_iter()
        .map(|line| line.text)
        .collect::<Vec<_>>();
    if !job.is_running() {
        let code = job.exit_code().unwrap_or(-1);
        lines.push(format!("Exit code {code}"));
        ws.job = None;
        if std::mem::take(&mut ws.build_pending) && code == 0 {
            lines.push(
                ws.start(
                    "cmake".into(),
                    &["--build", "--preset", "release", "--parallel"],
                )
                .unwrap_or_else(|error| error),
            );
        } else if code == 0 && ws.cli.is_none() {
            ws.cli = ws.project.find_cli(None);
        }
    }
    (ws.job.is_some(), lines)
}

#[tauri::command]
async fn mcp(state: Editor<'_>, name: String, args: String) -> Result<String, String> {
    let arguments = Json::parse(&args).map_err(|e| e.to_string())?;
    let mut ws = state.lock().unwrap();
    let result = ws.mcp.call_tool(&name, &arguments);
    Ok(result.payload.to_pretty_string())
}

#[tauri::command]
fn select_model(state: Editor, path: String, text: String) -> Result<(), String> {
    let mut ws = state.lock().unwrap();
    let file = ws.path(&path)?;
    if !path.ends_with(".model.json") {
        return Err("Choose a NEON model".into());
    }
    let mut document = neon_core::ModelDocument::from_json(&Json::parse(&text).map_err(|e| e.to_string())?)?;
    let problems = document.resolve(file.parent().ok_or("Model has no directory")?);
    ws.studio.stop();
    for problem in problems {
        ws.studio.log.push(neon_core::debug::Stream::Stderr, problem);
    }
    ws.studio.model = document;
    ws.studio.model_path = Some(file);
    ws.studio.select(0);
    Ok(())
}

#[tauri::command]
fn create_model(state: Editor, name: String) -> Result<String, String> {
    let ws = state.lock().unwrap();
    let name = name.trim();
    if name.is_empty() || !name.chars().all(|c| c.is_alphanumeric() || matches!(c, '-' | '_')) {
        return Err("Use letters, numbers, hyphens or underscores".into());
    }
    let assets = ws.project.root().join("assets");
    fs::create_dir_all(&assets).map_err(|e| e.to_string())?;
    if !assets.canonicalize().map_err(|e| e.to_string())?.starts_with(ws.project.root()) {
        return Err("Assets directory outside project".into());
    }
    let path = assets.join(format!("{name}.model.json"));
    let mut file = fs::OpenOptions::new().create_new(true).write(true).open(&path)
        .map_err(|e| e.to_string())?;
    use std::io::Write;
    file.write_all(neon_core::ModelDocument::new(name).to_json().to_pretty_string().as_bytes())
        .map_err(|e| e.to_string())?;
    Ok(ws.project.relative(&path))
}

#[tauri::command]
fn create_source(state: Editor, name: String) -> Result<Vec<String>, String> {
    let ws = state.lock().unwrap();
    game_code::create(&ws.project, &name)
}

#[tauri::command]
async fn build_game(state: Editor<'_>, play: bool) -> Result<String, String> {
    let project = {
        let mut ws = state.lock().unwrap();
        if ws.game_building {
            return Err("A game build is already running".into());
        }
        ws.game_building = true;
        ws.project.clone()
    };
    let result = tauri::async_runtime::spawn_blocking(move || game_code::build(&project, play)).await;
    let mut ws = state.lock().unwrap();
    ws.game_building = false;
    let (report, script) = result.map_err(|e| e.to_string())??;
    if let Some(script) = script {
        ws.studio.stop();
        ws.studio.play()?;
        ws.studio.script = Some(script);
    }
    Ok(report.to_compact_string())
}

#[tauri::command]
fn studio(
    state: Editor,
    action: String,
    index: usize,
    axis: usize,
    value: f32,
) -> Result<String, String> {
    let mut ws = state.lock().unwrap();
    let studio = &mut ws.studio;
    if studio.game.is_some() && !matches!(action.as_str(), "step" | "rate" | "quality" | "play" | "pause" | "stop" | "restart" | "refresh" | "capture" | "input") {
        return Err("Stop playback to edit the model".into());
    }
    if matches!(action.as_str(), "play" | "step" | "restart") && studio.script_error.is_some() {
        return Err("Stop the failed game and rebuild with F5".into());
    }
    match action.as_str() {
        "play" => studio.play()?,
        "step" => studio.step_frame()?,
        "rate" if [0.25, 0.5, 1.0].contains(&value) => studio.time_scale = value,
        "quality" => {
            if let Some(&quality) = Quality::ALL.get(index) {
                studio.quality = quality;
                studio.note(
                    neon_core::debug::Stream::Ide,
                    format!("graphics: {}", quality.label()),
                );
            } else {
                return Err("Invalid graphics quality preset".into());
            }
        }
        "pause" => studio.pause(),
        "stop" => studio.stop(),
        "restart" => studio.restart(),
        "select" => studio.select(index),
        "duplicate" => studio.duplicate(),
        "remove" => studio.remove(),
        "save" => studio.save_model(),
        "export" => studio.export_model(),
        "capture" => studio.capture(),
        "scale" => studio.scale(value),
        "nudge" if axis < 3 => studio.nudge(axis, value),
        "refresh" => {}
        other => {
            if let Some(kind) = PrimitiveKind::parse(other) {
                studio.add_primitive(kind);
            } else {
                studio.steer(other);
            }
        }
    }
    Ok(studio_state(studio))
}

#[tauri::command]
fn play_world(state: Editor, path: String) -> Result<String, String> {
    let mut ws = state.lock().unwrap();
    if path.is_empty() {
        ws.studio.clear_world();
    } else {
        let file = ws.path(&path)?;
        ws.studio.load_world(&file)?;
    }
    ws.studio.play()?;
    Ok(studio_state(&ws.studio))
}

#[tauri::command]
fn studio_world(
    state: Editor,
    action: String,
    seed: u64,
    biome: String,
    character: String,
    role: String,
    hour: f32,
) -> Result<String, String> {
    let mut ws = state.lock().unwrap();
    match action.as_str() {
        "character" => {
            let kind = neon_core::character::CharacterKind::parse(&character)
                .ok_or("Unknown character")?;
            ws.studio.set_character(kind);
        }
        "add_ai" => {
            let r = neon_core::ai::AiRole::parse(&role).ok_or("Unknown AI role")?;
            ws.studio.spawn_ai(r);
        }
        "remove_ai" => ws.studio.remove_last_ai(),
        "generate" => {
            let b = neon_core::level_gen::Biome::parse(&biome).ok_or("Unknown biome")?;
            ws.studio.generate_level(seed, b)?;
        }
        "save_level" => ws.studio.save_generated_level()?,
        "lighting" => ws.studio.set_lighting(hour),
        "auto_smooth" => ws.studio.auto_smooth = !ws.studio.auto_smooth,
        _ => return Err("Unknown studio world action".into()),
    }
    Ok(studio_state(&ws.studio))
}

#[tauri::command]
fn import_model(state: Editor, path: String) -> Result<String, String> {
    let mut ws = state.lock().unwrap();
    let file = ws.path(&path)?;
    ws.studio.import_model(&file)?;
    Ok(studio_state(&ws.studio))
}

/// What the studio pane needs to redraw itself.
fn studio_state(studio: &Studio) -> String {
    let nodes = studio
        .model
        .nodes
        .iter()
        .map(|node| Json::from(node.name.clone()))
        .collect();
    Json::obj([
        ("nodes", Json::Array(nodes)),
        ("selected", Json::number(studio.selected as f64)),
        ("status", studio.status.clone().into()),
        ("rate", Json::number(studio.time_scale as f64)),
        ("quality", studio.quality.as_str().into()),
        ("autoSmooth", Json::Bool(studio.auto_smooth)),
        ("character", studio.character.as_str().into()),
        ("seed", Json::number(studio.seed as f64)),
        ("biome", studio.biome.as_str().into()),
        ("aiCount", Json::number(studio.ai.len() as f64)),
        ("aiSummary", studio.ai_summary().into()),
        ("world", studio.world.as_ref().map(|w| w.name.clone()).unwrap_or_default().into()),
        ("scripted", Json::Bool(studio.script.is_some())),
        ("playing", Json::Bool(studio.is_playing())),
        ("session", Json::Bool(studio.game.is_some())),
        ("text", studio.model.to_json().to_pretty_string().into()),
    ])
    .to_compact_string()
}

#[tauri::command]
fn game_input(state: Editor, forward: f32, strafe: f32, jump: bool) {
    let mut ws = state.lock().unwrap();
    if ws.studio.game.is_some() {
        ws.studio.set_input(neon_core::game::Input { forward, strafe, jump });
    }
}

#[tauri::command]
async fn studio_frame(state: Editor<'_>) -> Result<tauri::ipc::Response, String> {
    let mut ws = state.lock().unwrap();
    let studio = &mut ws.studio;
    studio.advance();
    let effective_quality = if studio.playing && studio.auto_smooth {
        Quality::Realtime
    } else {
        studio.quality
    };
    let settings = Settings::for_viewport(effective_quality);
    let frame = studio.render_frame(settings);
    let fps = 1000.0 / studio.last_frame_ms.max(0.5);
    let mut pixels = Vec::with_capacity(8 + frame.pixels.len() + 384);
    pixels.extend_from_slice(&(frame.width as u32).to_le_bytes());
    pixels.extend_from_slice(&(frame.height as u32).to_le_bytes());
    pixels.extend_from_slice(&frame.pixels);
    if let Some(game) = &studio.game {
        let state = if !studio.playing && !game.status.is_over() { "paused · " } else { "" };
        let mode = if studio.script.is_some() { "built C/C++" } else { "test (no build)" };
        let debug = format!(
            "{state}{} · {mode} · {} · {:.0} FPS ({:.0} ms) · {} ({}×{})\nXYZ {:.2} {:.2} {:.2} · {} · {}",
            game.hud(),
            studio.character.label(),
            fps,
            studio.last_frame_ms,
            effective_quality.label(),
            frame.width,
            frame.height,
            game.position.x,
            game.position.y,
            game.position.z,
            if game.on_ground { "grounded" } else { "airborne" },
            studio.ai_summary(),
        );
        pixels.extend_from_slice(studio.script_error.as_deref().unwrap_or(&debug).as_bytes());
    }
    Ok(tauri::ipc::Response::new(pixels))
}

pub fn launch(
    workspace_project: Project,
    cli: Option<PathBuf>,
    light: bool,
    start_world: Option<String>,
) -> Result<(), String> {
    let cli = workspace_project.find_cli(cli.as_deref());
    let ws = Workspace {
        studio: Studio::new(&workspace_project),
        mcp: McpServer::with_cli(workspace_project.clone(), cli.clone()),
        project: workspace_project,
        cli,
        light,
        camera: Camera::default(),
        scene: None,
        watched: None,
        job: None,
        build_pending: false,
        game_building: false,
        start_world,
    };
    tauri::Builder::default()
        .manage(Mutex::new(ws))
        .invoke_handler(tauri::generate_handler![
            project,
            open_file,
            reload_scene,
            save_file,
            save_viewport_png,
            render_image,
            new_scene,
            highlight,
            edit_scene,
            viewport_frame,
            task,
            poll,
            mcp,
            studio,
            play_world,
            studio_world,
            create_source,
            build_game,
            select_model,
            create_model,
            import_model,
            game_input,
            studio_frame
        ])
        .run(tauri::generate_context!())
        .map_err(|e| e.to_string())
}
