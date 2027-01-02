use crate::studio::Studio;
use crate::game_code;
use neon_core::{
    ai_agent,
    auto_tuner,
    combat::CombatConfig,
    cutscene::Cutscene,
    destructibles::DestructiblesConfig,
    dialogue::DialogueGraph,
    highlight::{Highlighter, Language},
    inputmap::InputMap,
    inventory::InventoryConfig,
    language::LanguageSystem,
    mesh::{self, PrimitiveKind},
    music::MusicConfig,
    npc::{self, NpcAppearance, NpcSpec},
    playtest,
    plugins::PluginsConfig,
    progression::ProgressionConfig,
    process::Job,
    render::{self, AtmospherePreset, Instance, Material, PointLight, QualityPreset, RenderCache, SurfacePattern},
    shadergraph::{EvalContext, ShaderGraph},
    speech,
    streaming,
    tools::{self, HotReloadTracker, TriggerGraph},
    tracker::TrackerConfig,
    viewport::{self, Camera, Vec3},
    weather::Weather,
    worldgen::WorldGenSpec,
    Json, McpServer, Project, Scene, Theme, Transform,
};
use std::{
    collections::{HashMap, HashSet, VecDeque},
    fs,
    path::PathBuf,
    sync::Mutex,
};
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
    studio_rendering: bool,
    scene_cache: Option<RenderCache>,
    preview_cache: Option<RenderCache>,
    hot_reload: HotReloadTracker,
    frame_history: VecDeque<f32>,
    last_scene_ms: f32,
    last_scene_tris: usize,
    last_render_scale: f32,
    dynamic_res_enabled: bool,
}

impl Drop for Workspace {
    fn drop(&mut self) {
        if let Some(cache) = self.scene_cache.as_mut() {
            cache.clear_all();
        }
        if let Some(cache) = self.preview_cache.as_mut() {
            cache.clear_all();
        }
        if let Some(job) = self.job.as_ref() {
            let _ = job.kill();
        }
    }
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

    fn record_frame(&mut self, ms: f32) {
        if ms.is_finite() && ms >= 0.0 {
            if self.frame_history.len() >= 60 {
                self.frame_history.pop_front();
            }
            self.frame_history.push_back(ms);
        }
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

    fn project_json(&self) -> String {
        let mut files = Vec::new();
        let mut directories = Vec::new();
        for entry in self.project.tree() {
            if entry.is_dir {
                directories.push(Json::from(entry.relative));
            } else {
                files.push(Json::from(entry.relative));
            }
        }
        let tools = McpServer::tool_definitions();
        Json::obj([
            ("name", self.project.name().into()),
            ("root", self.project.root().to_string_lossy().into_owned().into()),
            ("is_engine", Json::Bool(self.project.is_engine_checkout())),
            ("files", Json::Array(files)),
            ("directories", Json::Array(directories)),
            ("cli", Json::Bool(self.cli.is_some())),
            ("light", Json::Bool(self.light)),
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
            (
                "presets",
                Json::Array(
                    QualityPreset::ALL
                        .iter()
                        .map(|p| Json::obj([("id", p.as_str().into()), ("label", p.label().into())]))
                        .collect(),
                ),
            ),
            (
                "atmospheres",
                Json::Array(
                    AtmospherePreset::ALL
                        .iter()
                        .map(|a| Json::obj([("id", a.as_str().into()), ("label", a.label().into())]))
                        .collect(),
                ),
            ),
        ])
        .to_compact_string()
    }
}

fn clean_relative_path(relative: &str) -> Result<PathBuf, String> {
    use std::path::Component;
    let trimmed = relative.trim();
    if trimmed.is_empty() || trimmed.contains('\0') {
        return Err("Enter a valid relative path".into());
    }
    let normalized = trimmed.replace('\\', "/");
    let mut out = PathBuf::new();
    for component in std::path::Path::new(&normalized).components() {
        match component {
            Component::Normal(part) => out.push(part),
            Component::CurDir => {}
            Component::ParentDir | Component::RootDir | Component::Prefix(_) => {
                return Err("Path cannot escape the project folder".into());
            }
        }
    }
    if out.as_os_str().is_empty() {
        return Err("Enter a valid relative path".into());
    }
    Ok(out)
}

fn ensure_confined_parent(project: &Project, target: &std::path::Path) -> Result<(), String> {
    let root = project.root();
    let mut probe = target.parent();
    while let Some(dir) = probe {
        if dir.exists() {
            let canonical = dir.canonicalize().map_err(|e| e.to_string())?;
            if !canonical.starts_with(root) {
                return Err("Path is outside the project folder".into());
            }
            return Ok(());
        }
        probe = dir.parent();
    }
    Err("Parent directory is outside the project folder".into())
}

fn should_skip_search_path(relative: &str) -> bool {
    let lower = relative.to_ascii_lowercase();
    if lower.split('/').any(|seg| matches!(seg, ".git" | "target" | "build" | "dist" | "node_modules" | "__pycache__")) {
        return true;
    }
    matches!(
        lower.rsplit('.').next(),
        Some("exe" | "dll" | "lib" | "a" | "obj" | "pdb" | "so" | "dylib" | "png" | "jpg" | "jpeg" | "ico" | "ttf" | "otf" | "woff" | "woff2" | "zip" | "glb" | "gltf" | "bin" | "wav" | "ogg" | "mp3")
    )
}

fn create_file_in(project: &Project, relative: &str) -> Result<String, String> {
    let rel = clean_relative_path(relative)?;
    let target = project.root().join(&rel);
    ensure_confined_parent(project, &target)?;
    if let Some(parent) = target.parent() {
        fs::create_dir_all(parent).map_err(|e| e.to_string())?;
        let canonical = parent.canonicalize().map_err(|e| e.to_string())?;
        if !canonical.starts_with(project.root()) {
            return Err("Path is outside the project folder".into());
        }
    }
    let mut file = fs::OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(&target)
        .map_err(|e| {
            if e.kind() == std::io::ErrorKind::AlreadyExists {
                "A file already exists at that path".to_string()
            } else {
                e.to_string()
            }
        })?;
    use std::io::Write;
    if let Err(error) = file.write_all(b"") {
        let _ = fs::remove_file(&target);
        return Err(error.to_string());
    }
    Ok(project.relative(&target))
}

fn create_folder_in(project: &Project, relative: &str) -> Result<String, String> {
    let rel = clean_relative_path(relative)?;
    let target = project.root().join(&rel);
    ensure_confined_parent(project, &target)?;
    if target.exists() {
        return Err("A file or folder already exists at that path".into());
    }
    fs::create_dir_all(&target).map_err(|e| e.to_string())?;
    let canonical = target.canonicalize().map_err(|e| e.to_string())?;
    if !canonical.starts_with(project.root()) {
        let _ = fs::remove_dir(&target);
        return Err("Folder is outside the project folder".into());
    }
    Ok(project.relative(&target))
}

fn rename_entry_in(project: &Project, old_relative: &str, new_relative: &str) -> Result<String, String> {
    let old_rel = clean_relative_path(old_relative)?;
    let new_rel = clean_relative_path(new_relative)?;
    let src = project.root().join(&old_rel).canonicalize().map_err(|e| e.to_string())?;
    if !src.starts_with(project.root()) || src == project.root() {
        return Err("Cannot rename outside the project folder".into());
    }
    let dst = project.root().join(&new_rel);
    ensure_confined_parent(project, &dst)?;
    if dst.exists() {
        return Err("Target path already exists".into());
    }
    if let Some(parent) = dst.parent() {
        fs::create_dir_all(parent).map_err(|e| e.to_string())?;
        if !parent.canonicalize().map_err(|e| e.to_string())?.starts_with(project.root()) {
            return Err("Target folder is outside the project folder".into());
        }
    }
    if dst.starts_with(&src) {
        return Err("Cannot move a folder into itself".into());
    }
    fs::rename(&src, &dst).map_err(|e| e.to_string())?;
    Ok(project.relative(&dst))
}

fn delete_entry_in(project: &Project, relative: &str) -> Result<(), String> {
    let rel = clean_relative_path(relative)?;
    let target = project.root().join(&rel).canonicalize().map_err(|e| e.to_string())?;
    if !target.starts_with(project.root()) || target == project.root() {
        return Err("Cannot delete outside the project folder".into());
    }
    if target.is_file() {
        fs::remove_file(&target).map_err(|e| e.to_string())
    } else if target.is_dir() {
        fs::remove_dir(&target).map_err(|_| "Folder is not empty (delete files inside first)".into())
    } else {
        Err("Entry not found".into())
    }
}

fn search_project_files(project: &Project, query: &str, case_sensitive: bool) -> String {
    const MAX_MATCHES: usize = 200;
    const MAX_FILE_BYTES: u64 = 2 * 1024 * 1024;
    let needle = if case_sensitive {
        query.to_string()
    } else {
        query.to_lowercase()
    };
    if needle.is_empty() {
        return Json::obj([
            ("matches", Json::Array(Vec::new())),
            ("truncated", Json::Bool(false)),
            ("files_searched", Json::number(0.0)),
        ])
        .to_compact_string();
    }
    let mut matches = Vec::new();
    let mut truncated = false;
    let mut files_searched = 0usize;
    for entry in project.tree() {
        if entry.is_dir || should_skip_search_path(&entry.relative) {
            continue;
        }
        let Ok(full) = project.resolve(&entry.relative) else { continue };
        let Ok(canonical) = full.canonicalize() else { continue };
        if !canonical.starts_with(project.root()) {
            continue;
        }
        let Ok(meta) = fs::metadata(&canonical) else { continue };
        if !meta.is_file() {
            continue;
        }
        if meta.len() > MAX_FILE_BYTES {
            continue;
        }
        let Ok(text) = fs::read_to_string(&canonical) else { continue };
        if text.contains('\0') {
            continue;
        }
        files_searched += 1;
        for (line_idx, line) in text.split('\n').enumerate() {
            let byte_col = if case_sensitive {
                line.find(&needle)
            } else {
                line.char_indices().find_map(|(idx, _)| {
                    line[idx..].to_lowercase().starts_with(&needle).then_some(idx)
                })
            };
            if let Some(byte_col) = byte_col {
                let col = line[..byte_col].chars().count() + 1;
                let mut preview = line.trim_end_matches('\r').to_string();
                if preview.chars().count() > 220 {
                    preview = preview.chars().take(220).collect::<String>() + "…";
                }
                matches.push(Json::obj([
                    ("path", entry.relative.clone().into()),
                    ("line", Json::number((line_idx + 1) as f64)),
                    ("column", Json::number(col as f64)),
                    ("text", preview.into()),
                ]));
                if matches.len() >= MAX_MATCHES {
                    truncated = true;
                    break;
                }
            }
        }
        if truncated {
            break;
        }
    }
    Json::obj([
        ("matches", Json::Array(matches)),
        ("truncated", Json::Bool(truncated)),
        ("files_searched", Json::number(files_searched as f64)),
    ])
    .to_compact_string()
}

#[tauri::command]
fn project(state: Editor) -> String {
    let ws = state.lock().unwrap();
    ws.project_json()
}

#[tauri::command]
fn refresh_project(state: Editor) -> String {
    let mut ws = state.lock().unwrap();
    if ws.cli.is_none() {
        ws.cli = ws.project.find_cli(None);
    }
    ws.project_json()
}

#[tauri::command]
async fn open_project_dialog(state: Editor<'_>) -> Result<Option<String>, String> {
    let folder = tauri::async_runtime::spawn_blocking(|| {
        rfd::FileDialog::new()
            .set_title("Open NEON project folder")
            .pick_folder()
    })
    .await
    .map_err(|e| e.to_string())?;
    let Some(dir) = folder else {
        return Ok(None);
    };
    let new_project = Project::open(&dir).map_err(|e| format!("Cannot open {}: {e}", dir.display()))?;
    let mut ws = state.lock().unwrap();
    if ws.game_building {
        return Err("Wait for the game build to finish before switching projects".into());
    }
    if ws.studio_rendering {
        return Err("Wait for the studio render to finish before switching projects".into());
    }
    if let Some(job) = ws.job.take() {
        let _ = job.kill();
    }
    if let Some(cache) = ws.scene_cache.as_mut() {
        cache.clear_all();
    }
    if let Some(cache) = ws.preview_cache.as_mut() {
        cache.clear_all();
    }
    let cli = new_project.find_cli(None);
    ws.studio = Studio::new(&new_project);
    ws.mcp = McpServer::with_cli(new_project.clone(), cli.clone());
    ws.project = new_project;
    ws.cli = cli;
    ws.camera = Camera::default();
    ws.scene = None;
    ws.watched = None;
    ws.build_pending = false;
    Ok(Some(ws.project_json()))
}

#[tauri::command]
fn create_file(state: Editor, path: String) -> Result<String, String> {
    let ws = state.lock().unwrap();
    create_file_in(&ws.project, &path)
}

#[tauri::command]
fn create_folder(state: Editor, path: String) -> Result<String, String> {
    let ws = state.lock().unwrap();
    create_folder_in(&ws.project, &path)
}

#[tauri::command]
fn rename_entry(state: Editor, old_path: String, new_path: String) -> Result<String, String> {
    let ws = state.lock().unwrap();
    rename_entry_in(&ws.project, &old_path, &new_path)
}

#[tauri::command]
fn delete_entry(state: Editor, path: String) -> Result<(), String> {
    let ws = state.lock().unwrap();
    delete_entry_in(&ws.project, &path)
}

#[tauri::command]
fn reveal_path(state: Editor, path: String) -> Result<(), String> {
    let ws = state.lock().unwrap();
    let target = if path.trim().is_empty() {
        ws.project.root().to_path_buf()
    } else {
        let rel = clean_relative_path(&path)?;
        let resolved = ws.project.root().join(rel).canonicalize().map_err(|e| e.to_string())?;
        if !resolved.starts_with(ws.project.root()) {
            return Err("Path is outside the project folder".into());
        }
        resolved
    };
    #[cfg(target_os = "windows")]
    {
        let mut cmd = std::process::Command::new("explorer");
        if target.is_file() {
            cmd.arg(format!("/select,{}", target.display()));
        } else {
            cmd.arg(&target);
        }
        cmd.spawn().map_err(|e| e.to_string())?;
    }
    #[cfg(target_os = "macos")]
    {
        let mut cmd = std::process::Command::new("open");
        if target.is_file() {
            cmd.arg("-R");
        }
        cmd.arg(&target);
        cmd.spawn().map_err(|e| e.to_string())?;
    }
    #[cfg(all(unix, not(target_os = "macos")))]
    {
        let dir = if target.is_file() {
            target.parent().unwrap_or(ws.project.root())
        } else {
            target.as_path()
        };
        std::process::Command::new("xdg-open")
            .arg(dir)
            .spawn()
            .map_err(|e| e.to_string())?;
    }
    Ok(())
}

#[tauri::command]
async fn search_in_files(state: Editor<'_>, query: String, case_sensitive: bool) -> Result<String, String> {
    let project = state.lock().unwrap().project.clone();
    tauri::async_runtime::spawn_blocking(move || search_project_files(&project, &query, case_sensitive))
        .await
        .map_err(|e| e.to_string())
}

#[tauri::command]
fn format_json(text: String) -> Result<String, String> {
    let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
    Ok(format!("{}\n", parsed.to_pretty_string()))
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

    #[test]
    fn file_helpers_confine_paths_and_roundtrip() {
        let root = std::env::temp_dir().join(format!("neon-app-test-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(&root).unwrap();
        let project = Project::open(&root).unwrap();

        assert!(create_file_in(&project, "../escape.txt").is_err());
        assert!(create_file_in(&project, "/abs/path.txt").is_err());
        assert!(create_folder_in(&project, "a/../../b").is_err());

        let created = create_file_in(&project, "scripts/hello.cpp").unwrap();
        assert_eq!(created, "scripts/hello.cpp");
        assert!(create_file_in(&project, "scripts/hello.cpp").is_err());
        create_folder_in(&project, "scripts/nested").unwrap();
        assert!(rename_entry_in(&project, "scripts", "scripts/nested/moved").is_err());

        fs::write(project.root().join(&created), "int main() { return 0; }\n").unwrap();
        let found = Json::parse(&search_project_files(&project, "MAIN", false)).unwrap();
        assert_eq!(found.get("matches").and_then(Json::as_array).map(|a| a.len()), Some(1));

        fs::write(project.root().join("unicode.txt"), "é MAIN\n").unwrap();
        let unicode = search_project_files(&project, "main", false);
        assert!(unicode.contains("\"column\":3"), "unexpected search result: {unicode}");

        let renamed = rename_entry_in(&project, "scripts/hello.cpp", "scripts/world.cpp").unwrap();
        assert_eq!(renamed, "scripts/world.cpp");
        delete_entry_in(&project, "scripts/world.cpp").unwrap();
        delete_entry_in(&project, "scripts/nested").unwrap();
        delete_entry_in(&project, "scripts").unwrap();

        #[cfg(unix)]
        {
            use std::os::unix::fs::symlink;
            let outside = root.with_file_name(format!("neon-app-test-outside-{}", std::process::id()));
            fs::write(&outside, "secret outside project").unwrap();
            symlink(&outside, project.root().join("outside-link.txt")).unwrap();
            let result = search_project_files(&project, "secret", false);
            assert!(!result.contains("outside-link.txt"), "symlink escaped project: {result}");
            let _ = fs::remove_file(&outside);
        }
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn format_json_pretty_prints_and_rejects_invalid() {
        assert_eq!(format_json(r#"{"a":1,"b":[2,3]}"#.into()).unwrap(), "{\n  \"a\": 1,\n  \"b\": [\n    2,\n    3\n  ]\n}\n");
        assert!(format_json("{bad".into()).is_err());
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
    if let Some(cache) = ws.scene_cache.as_mut() {
        cache.clear_meshes();
    }
    Ok(result)
}

fn compass_label(forward: Vec3) -> &'static str {
    // Standard 3D game convention: -Z is North, +X is East, +Z is South, -X is West.
    let deg = forward.x.atan2(-forward.z).to_degrees().rem_euclid(360.0);
    match deg {
        d if !(22.5..337.5).contains(&d) => "North (-Z)",
        d if d < 67.5 => "North-East (+X/-Z)",
        d if d < 112.5 => "East (+X)",
        d if d < 157.5 => "South-East (+X/+Z)",
        d if d < 202.5 => "South (+Z)",
        d if d < 247.5 => "South-West (-X/+Z)",
        d if d < 292.5 => "West (-X)",
        _ => "North-West (-X/-Z)",
    }
}

fn draw_line_rgba(pixels: &mut [u8], w: usize, h: usize, x0: f32, y0: f32, x1: f32, y1: f32, color: [u8; 4]) {
    let mut ix0 = x0.round() as i32;
    let mut iy0 = y0.round() as i32;
    let ix1 = x1.round() as i32;
    let iy1 = y1.round() as i32;
    let wi = w as i32;
    let hi = h as i32;
    if (ix0 < -wi && ix1 < -wi) || (ix0 > 2 * wi && ix1 > 2 * wi)
        || (iy0 < -hi && iy1 < -hi) || (iy0 > 2 * hi && iy1 > 2 * hi) {
        return;
    }
    let dx = (ix1 - ix0).abs();
    let dy = -(iy1 - iy0).abs();
    let sx = if ix0 < ix1 { 1 } else { -1 };
    let sy = if iy0 < iy1 { 1 } else { -1 };
    let mut err = dx + dy;
    let alpha = color[3] as f32 / 255.0;
    let keep = 1.0 - alpha;
    for _ in 0..(w + h) * 2 {
        if ix0 >= 0 && iy0 >= 0 && (ix0 as usize) < w && (iy0 as usize) < h {
            let idx = (iy0 as usize * w + ix0 as usize) * 4;
            pixels[idx] = (pixels[idx] as f32 * keep + color[0] as f32 * alpha) as u8;
            pixels[idx + 1] = (pixels[idx + 1] as f32 * keep + color[1] as f32 * alpha) as u8;
            pixels[idx + 2] = (pixels[idx + 2] as f32 * keep + color[2] as f32 * alpha) as u8;
            pixels[idx + 3] = 255;
        }
        if ix0 == ix1 && iy0 == iy1 { break; }
        let e2 = 2 * err;
        if e2 >= dy { err += dy; ix0 += sx; }
        if e2 <= dx { err += dx; iy0 += sy; }
    }
}

fn draw_box_wire(
    pixels: &mut [u8],
    w: usize,
    h: usize,
    camera: &Camera,
    center: Vec3,
    scale: Vec3,
    color: [u8; 4],
) {
    let half = scale.scale(0.5);
    let mut pts = [None; 8];
    for i in 0..8 {
        let p = Vec3::new(
            center.x + if i & 1 == 0 { -half.x } else { half.x },
            center.y + if i & 2 == 0 { -half.y } else { half.y },
            center.z + if i & 4 == 0 { -half.z } else { half.z },
        );
        pts[i] = viewport::project(camera, w as f32, h as f32, p);
    }
    const EDGES: [(usize, usize); 12] = [
        (0,1),(2,3),(4,5),(6,7),
        (0,2),(1,3),(4,6),(5,7),
        (0,4),(1,5),(2,6),(3,7),
    ];
    for (a, b) in EDGES {
        if let (Some(pa), Some(pb)) = (pts[a], pts[b]) {
            draw_line_rgba(pixels, w, h, pa.x, pa.y, pb.x, pb.y, color);
        }
    }
}

#[allow(clippy::too_many_arguments)]
#[tauri::command]
async fn viewport_render(
    state: Editor<'_>,
    text: Option<String>,
    width: u32,
    height: u32,
    motion: String,
    x: f32,
    y: f32,
    selected: usize,
    wireframe: bool,
    grid: bool,
    clouds: bool,
    interactive: Option<bool>,
) -> Result<tauri::ipc::Response, String> {
    let tw = (width.clamp(160, 960)) as usize;
    let th = (height.clamp(120, 540)) as usize;
    let (rscene, camera, settings, entity_boxes, meta_seed, sel_name, sel_pos, quality_label, atmo_label, entity_count, mut scene_cache) = {
        let mut ws = state.lock().unwrap();
        if let Some(text) = text {
            ws.scene = Some(Scene::parse(&text)?);
            if let Some(cache) = ws.scene_cache.as_mut() {
                cache.clear_meshes();
            }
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
        let camera = ws.camera;

        let mut rscene = render::Scene::new();
        rscene.light = ws.studio.light;
        let ground = rscene.add_mesh(mesh::plane(140.0));
        rscene.add_instance(
            Instance::new(ground, Vec3::new(0.0, 0.0, 0.0)).with_material(
                Material::new([0.08, 0.095, 0.13])
                    .with_roughness(0.30)
                    .with_metallic(0.30)
                    .with_clearcoat(0.42)
                    .with_pattern(SurfacePattern::GridTile),
            ),
        );
        let cube = rscene.add_mesh(mesh::box_mesh());
        let sphere = rscene.add_mesh(mesh::sphere(0.5, 18, 12));
        let mut entity_boxes = Vec::with_capacity(scene.entities.len());

        for (i, entity) in scene.entities.iter().enumerate() {
            let pos = Vec3::new(
                entity.transform.position[0],
                entity.transform.position[1],
                entity.transform.position[2],
            );
            let scale = Vec3::new(
                entity.transform.scale[0].max(0.05),
                entity.transform.scale[1].max(0.05),
                entity.transform.scale[2].max(0.05),
            );
            entity_boxes.push((pos, scale));
            let lower = entity.name.to_ascii_lowercase();
            let (mesh_id, mut mat) = if lower.contains("spawn") || lower.contains("player") {
                rscene.add_point_light(PointLight::new(pos.add(Vec3::new(0.0, 0.8, 0.0)), [1.0, 0.60, 0.18], 7.0, 11.0));
                (cube, Material::new([0.96, 0.56, 0.16]).with_roughness(0.24).with_clearcoat(0.75).with_emissive(0.65))
            } else if lower.contains("goal") || lower.contains("summit") {
                rscene.add_point_light(PointLight::new(pos.add(Vec3::new(0.0, 1.0, 0.0)), [0.14, 0.96, 0.82], 10.0, 14.0));
                (cube, Material::new([0.14, 0.96, 0.78]).with_roughness(0.16).with_metallic(0.78).with_clearcoat(0.85).with_emissive(1.05))
            } else if lower.contains("orb") || lower.contains("sphere") || lower.contains("light") {
                rscene.add_point_light(PointLight::new(pos, [0.24, 0.86, 1.0], 8.0, 12.0));
                (sphere, Material::new([0.24, 0.86, 1.0]).with_roughness(0.14).with_metallic(0.7).with_emissive(0.85))
            } else {
                let hue = ((i as f32 * 0.17) + 0.56) % 1.0;
                let tint = [
                    0.18 + 0.28 * (hue * 6.28).cos().abs(),
                    0.22 + 0.28 * (hue * 6.28 + 2.1).cos().abs(),
                    0.30 + 0.32 * (hue * 6.28 + 4.2).cos().abs(),
                ];
                (cube, Material::new(tint).with_roughness(0.32).with_metallic(0.48).with_pattern(SurfacePattern::BrushedMetal))
            };
            if i == selected {
                mat.emissive = mat.emissive.max(0.18);
            }
            rscene.add_instance(Instance::new(mesh_id, pos).with_scale(scale).with_material(mat));
        }

        let mut settings = ws.studio.build_settings(tw, th, true);
        settings.clouds = clouds;
        settings.sampling = 1;
        if interactive.unwrap_or(false) {
            settings.render_scale = settings.render_scale.min(0.62);
            settings.ambient_occlusion = 0;
            settings.reflections = false;
        }
        let sel_entity = scene.entities.get(selected);
        (
            rscene,
            camera,
            settings,
            entity_boxes,
            ws.studio.active_seed(),
            sel_entity.map(|e| e.name.clone()).unwrap_or_default(),
            sel_entity.map(|e| Json::Array(e.transform.position.iter().map(|v| (*v).into()).collect())).unwrap_or(Json::Null),
            ws.studio.quality.label().to_string(),
            ws.studio.atmosphere.label().to_string(),
            scene.entities.len(),
            ws.scene_cache.take().unwrap_or_default(),
        )
    };

    // Release the Workspace mutex before rendering so UI/input IPC stays instant.
    let (payload, scene_cache, render_ms, tris, render_scale) = tauri::async_runtime::spawn_blocking(move || {
        let started = std::time::Instant::now();
        let mut frame = if wireframe {
            render::Frame {
                width: tw,
                height: th,
                pixels: {
                    let mut p = vec![0u8; tw * th * 4];
                    for chunk in p.chunks_exact_mut(4) {
                        chunk[0] = 10; chunk[1] = 14; chunk[2] = 22; chunk[3] = 255;
                    }
                    p
                },
                triangles: 0,
            }
        } else {
            render::render_cached(&rscene, &camera, settings, &mut scene_cache)
        };
        let render_ms = started.elapsed().as_secs_f32() * 1000.0;

        if grid {
            let lines = viewport::grid_lines(&camera, tw as f32, th as f32, 24.0, 2.0);
            for line in lines {
                let col = match line.axis {
                    Some(0) => [235, 70, 82, 210],
                    Some(1) => [66, 152, 250, 210],
                    _ if line.major => [130, 155, 190, 95],
                    _ => [95, 118, 150, 48],
                };
                draw_line_rgba(&mut frame.pixels, tw, th, line.start[0], line.start[1], line.end[0], line.end[1], col);
            }
        }
        for (i, &(p, s)) in entity_boxes.iter().enumerate() {
            if wireframe || i == selected {
                let col = if i == selected { [56, 214, 255, 245] } else { [130, 165, 210, 165] };
                draw_box_wire(&mut frame.pixels, tw, th, &camera, p, s, col);
            }
            if i == selected {
                if let Some(origin) = viewport::project(&camera, tw as f32, th as f32, p) {
                    for (axis, col) in [
                        (Vec3::new(1.5, 0.0, 0.0), [255, 72, 82, 255]),
                        (Vec3::new(0.0, 1.5, 0.0), [52, 232, 118, 255]),
                        (Vec3::new(0.0, 0.0, 1.5), [68, 148, 255, 255]),
                    ] {
                        if let Some(tip) = viewport::project(&camera, tw as f32, th as f32, p.add(axis)) {
                            draw_line_rgba(&mut frame.pixels, tw, th, origin.x, origin.y, tip.x, tip.y, col);
                        }
                    }
                }
            }
        }

        let eye = camera.eye();
        let (_, _, forward) = camera.basis();
        let avail = std::thread::available_parallelism().map(|n| n.get()).unwrap_or(1);
        let threads = if avail >= 6 { avail - 1 } else { avail }.min(8);
        let meta = Json::obj([
            ("w", Json::number(tw as f64)),
            ("h", Json::number(th as f64)),
            ("backend", "neon-core::render (CPU BVH PBR)".into()),
            ("render_ms", Json::number(render_ms as f64)),
            ("triangles", Json::number(frame.triangles as f64)),
            ("entities", Json::number(entity_count as f64)),
            ("seed", Json::number(meta_seed as f64)),
            ("eye", Json::Array(vec![eye.x.into(), eye.y.into(), eye.z.into()])),
            ("target", Json::Array(vec![camera.target.x.into(), camera.target.y.into(), camera.target.z.into()])),
            ("yaw_deg", Json::number(camera.yaw.to_degrees() as f64)),
            ("pitch_deg", Json::number(camera.pitch.to_degrees() as f64)),
            ("facing", compass_label(forward).into()),
            ("quality", quality_label.into()),
            ("atmosphere", atmo_label.into()),
            ("render_scale", Json::number(settings.render_scale as f64)),
            ("threads", Json::number(threads as f64)),
            ("selected_name", sel_name.into()),
            ("selected_pos", sel_pos),
        ])
        .to_compact_string();

        let mut payload = frame.pixels;
        payload.extend_from_slice(meta.as_bytes());
        (payload, scene_cache, render_ms, frame.triangles, settings.render_scale)
    })
    .await
    .map_err(|e| e.to_string())?;

    {
        let mut ws = state.lock().unwrap();
        if ws.scene_cache.is_none() {
            ws.scene_cache = Some(scene_cache);
        }
        ws.last_scene_ms = render_ms;
        ws.last_scene_tris = tris;
        ws.last_render_scale = render_scale;
        ws.record_frame(render_ms);
    }

    Ok(tauri::ipc::Response::new(payload))
}

#[tauri::command]
fn viewport_pick(state: Editor, width: f32, height: f32, x: f32, y: f32) -> i32 {
    let ws = state.lock().unwrap();
    let Some(scene) = &ws.scene else { return -1 };
    if width <= 1.0 || height <= 1.0 { return -1; }
    let nx = (x / width) * 2.0 - 1.0;
    let ny = 1.0 - (y / height) * 2.0;
    let eye = ws.camera.eye();
    let (right, up, forward) = ws.camera.basis();
    let th = (ws.camera.fov_y * 0.5).tan();
    let aspect = width / height;
    let dir = forward
        .add(right.scale(nx * th * aspect))
        .add(up.scale(ny * th))
        .normalized();
    let mut best = -1i32;
    let mut best_t = f32::INFINITY;
    for (i, e) in scene.entities.iter().enumerate() {
        let p = e.transform.position;
        let s = e.transform.scale;
        let o = [eye.x, eye.y, eye.z];
        let d = [dir.x, dir.y, dir.z];
        let mut tmin = f32::NEG_INFINITY;
        let mut tmax = f32::INFINITY;
        for a in 0..3 {
            let half = s[a].abs().max(0.1) * 0.5;
            let inv = if d[a].abs() > 1e-6 { 1.0 / d[a] } else { 1e6 };
            let mut t1 = (p[a] - half - o[a]) * inv;
            let mut t2 = (p[a] + half - o[a]) * inv;
            if t1 > t2 { std::mem::swap(&mut t1, &mut t2); }
            tmin = tmin.max(t1);
            tmax = tmax.min(t2);
        }
        if tmax >= tmin.max(0.0) && tmin < best_t {
            best_t = tmin;
            best = i as i32;
        }
    }
    best
}

#[tauri::command]
fn check_toolchain() -> String {
    game_code::check_toolchain().to_compact_string()
}

#[tauri::command]
async fn install_toolchain(state: Editor<'_>) -> Result<String, String> {
    {
        let mut ws = state.lock().unwrap();
        if ws.game_building {
            return Err("A build, export, or install is already running".into());
        }
        ws.game_building = true;
    }
    let result = tauri::async_runtime::spawn_blocking(game_code::install_toolchain_with_winget).await;
    {
        let mut ws = state.lock().unwrap();
        ws.game_building = false;
    }
    Ok(result.map_err(|e| e.to_string())??.to_compact_string())
}

#[tauri::command]
async fn export_executable(state: Editor<'_>, systems: Option<Vec<String>>) -> Result<Option<String>, String> {
    let project = {
        let ws = state.lock().unwrap();
        if ws.game_building {
            return Err("A build or export is already running".into());
        }
        ws.project.clone()
    };
    let folder = tauri::async_runtime::spawn_blocking(move || {
        rfd::FileDialog::new()
            .set_title("Choose output folder for game executable & DLLs")
            .pick_folder()
    })
    .await
    .map_err(|e| e.to_string())?;
    let Some(target_dir) = folder else {
        return Ok(None);
    };
    {
        let mut ws = state.lock().unwrap();
        ws.game_building = true;
    }
    let result = tauri::async_runtime::spawn_blocking(move || {
        game_code::export_standalone_filtered(&project, &target_dir, systems.as_deref())
    })
    .await;
    {
        let mut ws = state.lock().unwrap();
        ws.game_building = false;
    }
    let report = result.map_err(|e| e.to_string())??;
    Ok(Some(report.to_compact_string()))
}

#[tauri::command]
fn export_systems() -> String {
    game_code::export_systems_json().to_compact_string()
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
    if let Some(cache) = ws.preview_cache.as_mut() {
        cache.clear_meshes();
    }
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
fn create_game_setup(state: Editor, name: String) -> Result<Vec<String>, String> {
    let ws = state.lock().unwrap();
    let root = ws.project.root();
    let game_name = if name.trim().is_empty() {
        ws.project.name().to_string()
    } else {
        name.trim().to_string()
    };
    let mut created = Vec::new();
    let config_path = root.join("game.neon.json");
    if !config_path.exists() {
        let mut config = neon_core::game::GameConfig::named(&game_name);
        config.max_jumps = 2;
        let mut doc = config.to_json();
        doc.set("format", Json::from("neon.game"));
        doc.set("version", Json::number(1.0));
        doc.set("level", Json::from("level.neon.json"));
        fs::write(&config_path, doc.to_pretty_string()).map_err(|e| e.to_string())?;
        created.push("game.neon.json".to_string());
    }
    let level_path = root.join("level.neon.json");
    if !level_path.exists() {
        let starter_level = r#"{
  "seed": 421337,
  "spawn": [0.0, 0.9, 7.0],
  "goal": [0.0, 3.8, -11.5],
  "lights": [
    { "position": [-5.2, 3.0, 2.0], "color": [0.18, 0.88, 1.0], "intensity": 10.0, "radius": 14.0 },
    { "position": [5.2, 3.0, -4.0], "color": [1.0, 0.36, 0.72], "intensity": 10.0, "radius": 14.0 }
  ],
  "blocks": [
    { "center": [0.0, 0.5, 2.2], "size": [3.2, 1.0, 2.2], "kind": "solid", "pattern": "marble", "clearcoat": 0.65 },
    { "center": [0.0, 0.6, -1.6], "size": [2.8, 0.8, 2.0], "kind": "moving", "move_axis": 0, "move_amp": 3.0, "move_speed": 1.6, "pattern": "carbon_weave", "clearcoat": 0.85 },
    { "center": [0.0, 0.4, -5.2], "size": [2.4, 0.6, 2.2], "kind": "checkpoint" },
    { "center": [-3.6, 0.3, -5.2], "size": [2.0, 0.4, 2.0], "kind": "bounce", "bounce_force": 15.0 },
    { "center": [3.8, 0.25, -3.5], "size": [2.4, 0.3, 2.4], "kind": "hazard" },
    { "center": [0.0, 2.6, -10.5], "size": [4.2, 1.2, 3.8], "kind": "solid", "pattern": "grid_tile", "clearcoat": 0.7 },
    { "center": [-4.2, 1.8, -8.5], "size": [2.4, 0.8, 2.8], "kind": "solid", "pattern": "brushed_metal", "metallic": 0.85 },
    { "center": [4.2, 1.4, -8.0], "size": [2.4, 0.8, 2.8], "kind": "solid", "pattern": "brushed_metal", "metallic": 0.85 }
  ],
  "pickups": [
    [0.0, 1.6, 2.2],
    [0.0, 1.7, -1.6],
    [-3.6, 3.2, -5.2],
    [-4.2, 2.9, -8.5],
    [4.2, 2.5, -8.0],
    [0.0, 3.9, -9.8]
  ]
}
"#;
        fs::write(&level_path, starter_level).map_err(|e| e.to_string())?;
        created.push("level.neon.json".to_string());
    }
    let model_path = root.join("assets/level.model.json");
    if !model_path.exists() {
        let model = neon_core::ModelDocument::starter(format!("{game_name} Hero"));
        model.save(&model_path).map_err(|e| e.to_string())?;
        created.push("assets/level.model.json".to_string());
    }
    let scene_path = root.join("assets/level.scene.json");
    if !scene_path.exists() {
        let mut scene = Scene::new(&game_name);
        scene.add_entity("SpawnBeacon", Transform::from_position([0.0, 1.0, 6.0]));
        scene.add_entity("Bridge", Transform::from_position([0.0, 0.6, 1.8]));
        scene.add_entity("ArchMid", Transform::from_position([0.0, 1.5, -2.0]));
        scene.add_entity("Summit", Transform::from_position([0.0, 2.4, -6.0]));
        scene.add_entity("WestTower", Transform::from_position([-4.2, 0.8, 0.0]));
        scene.add_entity("EastTower", Transform::from_position([4.2, 0.8, 0.0]));
        scene.save_atomic(&scene_path).map_err(|e| e.to_string())?;
        created.push("assets/level.scene.json".to_string());
    }
    if !root.join("src/neon_game.h").exists() {
        let src_files = game_code::create(&ws.project, "")?;
        created.extend(src_files);
    }
    Ok(created)
}

#[tauri::command]
fn set_graphics(state: Editor, kind: String, name: String, value: f32) -> Result<String, String> {
    let mut ws = state.lock().unwrap();
    let studio = &mut ws.studio;
    match kind.as_str() {
        "preset" => {
            let preset = QualityPreset::parse(&name).ok_or("Unknown quality preset")?;
            studio.set_quality(preset);
        }
        "atmosphere" => {
            let mood = AtmospherePreset::parse(&name).ok_or("Unknown atmosphere preset")?;
            studio.set_atmosphere(mood);
        }
        "knob" => studio.set_graphics_knob(&name, value),
        _ => return Err("Unknown graphics setting".into()),
    }
    Ok(studio_state(studio))
}

#[tauri::command]
fn edit_node(
    state: Editor,
    field: String,
    axis: usize,
    value: f32,
) -> Result<String, String> {
    let mut ws = state.lock().unwrap();
    if ws.studio.game.is_some() {
        return Err("Stop playback to edit the model".into());
    }
    ws.studio.set_node_prop(&field, axis, value);
    if let Some(cache) = ws.preview_cache.as_mut() {
        cache.clear_meshes();
    }
    Ok(studio_state(&ws.studio))
}

#[tauri::command]
fn apply_material_preset(state: Editor, preset: String) -> Result<String, String> {
    let mut ws = state.lock().unwrap();
    if ws.studio.game.is_some() {
        return Err("Stop playback to edit the model".into());
    }
    ws.studio.apply_material_preset(&preset);
    if let Some(cache) = ws.preview_cache.as_mut() {
        cache.clear_meshes();
    }
    Ok(studio_state(&ws.studio))
}

#[tauri::command]
fn set_live_game_knob(state: Editor, key: String, value: f32) -> String {
    let mut ws = state.lock().unwrap();
    ws.studio.set_live_game_knob(&key, value);
    studio_state(&ws.studio)
}

#[tauri::command]
fn save_world_to_game(state: Editor) -> Result<String, String> {
    let mut ws = state.lock().unwrap();
    ws.studio.save_world_to_game()?;
    Ok(studio_state(&ws.studio))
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
    if ws.studio.game.is_some() && !matches!(action.as_str(), "step" | "rate" | "play" | "pause" | "stop" | "restart" | "refresh" | "capture" | "input") {
        return Err("Stop playback to edit the model".into());
    }
    if matches!(action.as_str(), "play" | "step" | "restart") && ws.studio.script_error.is_some() {
        return Err("Stop the failed game and rebuild with F5".into());
    }
    let mut mutated_model = false;
    match action.as_str() {
        "play" => ws.studio.play()?,
        "step" => ws.studio.step_frame()?,
        "rate" if [0.25, 0.5, 1.0].contains(&value) => ws.studio.time_scale = value,
        "pause" => ws.studio.pause(),
        "stop" => ws.studio.stop(),
        "restart" => ws.studio.restart(),
        "select" => ws.studio.select(index),
        "duplicate" => { ws.studio.duplicate(); mutated_model = true; }
        "remove" => { ws.studio.remove(); mutated_model = true; }
        "save" => ws.studio.save_model(),
        "export" => ws.studio.export_model(),
        "capture" => ws.studio.capture(),
        "scale" => { ws.studio.scale(value); mutated_model = true; }
        "nudge" if axis < 3 => { ws.studio.nudge(axis, value); mutated_model = true; }
        "refresh" => {}
        other => {
            if let Some(kind) = PrimitiveKind::parse(other) {
                ws.studio.add_primitive(kind);
                mutated_model = true;
            } else {
                ws.studio.steer(other);
            }
        }
    }
    if mutated_model {
        if let Some(cache) = ws.preview_cache.as_mut() {
            cache.clear_meshes();
        }
    }
    Ok(studio_state(&ws.studio))
}

#[tauri::command]
fn import_model(state: Editor, path: String) -> Result<String, String> {
    let mut ws = state.lock().unwrap();
    let file = ws.path(&path)?;
    ws.studio.import_model(&file)?;
    if let Some(cache) = ws.preview_cache.as_mut() {
        cache.clear_meshes();
    }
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
    let active_node = studio.model.nodes.get(studio.selected).map(|n| {
        Json::obj([
            ("name", n.name.clone().into()),
            ("primitive", n.kind.as_str().into()),
            ("position", Json::Array(n.position.iter().map(|v| (*v).into()).collect())),
            ("scale", Json::Array(n.scale.iter().map(|v| (*v).into()).collect())),
            ("color", Json::Array(n.color.iter().map(|v| (*v).into()).collect())),
            ("roughness", Json::number(n.roughness as f64)),
            ("metallic", Json::number(n.metallic as f64)),
            ("clearcoat", Json::number(n.clearcoat as f64)),
            ("pattern", Json::from(n.pattern.as_str())),
            ("detail", Json::number(n.detail as f64)),
            ("visible", Json::Bool(n.visible)),
        ])
    });
    let graphics = Json::obj([
        ("preset", studio.quality.as_str().into()),
        ("preset_label", studio.quality.label().into()),
        ("atmosphere", studio.atmosphere.as_str().into()),
        ("atmosphere_label", studio.atmosphere.label().into()),
        ("exposure", Json::number(studio.exposure as f64)),
        ("bloom", Json::number(studio.bloom as f64)),
        ("vignette", Json::number(studio.vignette as f64)),
        ("contrast", Json::number(studio.contrast as f64)),
        ("saturation", Json::number(studio.saturation as f64)),
        ("fog", Json::number(studio.light.fog_density as f64)),
        ("intensity", Json::number(studio.light.intensity as f64)),
        ("sun_elevation", Json::number(studio.sun_elevation as f64)),
        ("sun_azimuth", Json::number(studio.sun_azimuth as f64)),
        ("clouds", Json::Bool(studio.clouds)),
        ("reflections", Json::Bool(studio.reflections)),
        ("fxaa", Json::Bool(studio.fxaa)),
        ("anamorphic", Json::Bool(studio.anamorphic)),
        ("last_render_ms", Json::number(studio.last_render_ms as f64)),
        ("last_triangles", Json::number(studio.last_triangles as f64)),
    ]);
    let live_game = studio.game.as_ref().map(|g| {
        Json::obj([
            ("speed", Json::number(g.config.speed as f64)),
            ("sprint_mult", Json::number(g.config.sprint_mult as f64)),
            ("jump", Json::number(g.config.jump as f64)),
            ("gravity", Json::number(g.config.gravity as f64)),
            ("cam_distance", Json::number(g.config.cam_distance as f64)),
            ("cam_pitch", Json::number(g.config.cam_pitch as f64)),
            ("cam_fov_deg", Json::number(g.config.cam_fov_deg as f64)),
        ])
    });
    Json::obj([
        ("nodes", Json::Array(nodes)),
        ("selected", Json::number(studio.selected as f64)),
        ("node", active_node.unwrap_or(Json::Null)),
        ("graphics", graphics),
        ("live_game", live_game.unwrap_or(Json::Null)),
        ("status", studio.status.clone().into()),
        ("rate", Json::number(studio.time_scale as f64)),
        ("playing", Json::Bool(studio.is_playing())),
        ("session", Json::Bool(studio.game.is_some())),
        ("text", studio.model.to_json().to_pretty_string().into()),
    ])
    .to_compact_string()
}

#[tauri::command]
fn game_input(state: Editor, forward: f32, strafe: f32, jump: bool, sprint: Option<bool>) {
    let mut ws = state.lock().unwrap();
    if ws.studio.game.is_some() {
        ws.studio.set_input(neon_core::game::Input {
            forward,
            strafe,
            jump,
            sprint: sprint.unwrap_or(false),
        });
    }
}

#[tauri::command]
async fn studio_frame(state: Editor<'_>) -> Result<tauri::ipc::Response, String> {
    enum Job {
        Play {
            game: neon_core::game::Runtime,
            viewport: neon_core::game::ModelViewport,
            light: render::Light,
            settings: render::Settings,
            paused_label: &'static str,
            time_scale: f32,
            script_error: Option<String>,
        },
        Preview {
            model: neon_core::ModelDocument,
            light: render::Light,
            settings: render::Settings,
            quality_label: String,
            atmo_label: String,
            seed: u64,
            node_name: String,
            roughness: f64,
            metallic: f64,
            node_count: usize,
            cache: RenderCache,
        },
    }

    let job = {
        let mut ws = state.lock().unwrap();
        if ws.studio_rendering {
            return Ok(tauri::ipc::Response::new(Vec::new()));
        }
        ws.studio_rendering = true;
        ws.studio.advance();
        let settings = ws.studio.build_settings(640, 360, true);
        if let (Some(game), Some(viewport)) = (ws.studio.game.clone(), ws.studio.take_viewport()) {
            ws.preview_cache = None;
            Job::Play {
                paused_label: if !ws.studio.playing && !game.status.is_over() { "paused · " } else { "" },
                game,
                viewport,
                light: ws.studio.light,
                settings,
                time_scale: ws.studio.time_scale,
                script_error: ws.studio.script_error.clone(),
            }
        } else {
            let preview_cache = ws.preview_cache.take().unwrap_or_default();
            let node = ws.studio.model.nodes.get(ws.studio.selected);
            Job::Preview {
                model: ws.studio.model.clone(),
                light: ws.studio.light,
                settings,
                quality_label: ws.studio.quality.label().to_string(),
                atmo_label: ws.studio.atmosphere.label().to_string(),
                seed: ws.studio.active_seed(),
                node_name: node.map(|n| n.name.clone()).unwrap_or_default(),
                roughness: node.map(|n| n.roughness as f64).unwrap_or(0.0),
                metallic: node.map(|n| n.metallic as f64).unwrap_or(0.0),
                node_count: ws.studio.model.nodes.len(),
                cache: preview_cache,
            }
        }
    };

    // Run CPU rendering completely off the Tauri UI/IPC thread so steering stays crisp.
    let rendered = tauri::async_runtime::spawn_blocking(move || match job {
        Job::Play { game, mut viewport, light, settings, paused_label, time_scale, script_error } => {
            let started = std::time::Instant::now();
            let frame = viewport.render_lit(&game, light, settings);
            let ms = started.elapsed().as_secs_f32() * 1000.0;
            let tris = frame.triangles;
            let debug = format!(
                "{paused_label}{} · tick {} · {}× · {:.0} ms ({:.0}%) · {} tris · seed {}\nXYZ {:.2} {:.2} {:.2} · velocity {:.2} {:.2} {:.2} · {}",
                game.hud(), game.ticks, time_scale, ms, settings.render_scale * 100.0, tris, game.world_seed,
                game.position.x, game.position.y, game.position.z,
                game.velocity.x, game.velocity.y, game.velocity.z,
                if game.on_ground { "grounded" } else { "airborne" }
            );
            let footer = script_error.unwrap_or(debug);
            (frame, ms, tris, footer, Some(viewport), None)
        }
        Job::Preview { model, light, settings, quality_label, atmo_label, seed, node_name, roughness, metallic, node_count, mut cache } => {
            let started = std::time::Instant::now();
            let frame = model.render_preview_lit_cached(light, settings, &mut cache);
            let ms = started.elapsed().as_secs_f32() * 1000.0;
            let tris = frame.triangles;
            let mut cam = Camera::default();
            if let Some((lo, hi)) = model.bounds() { cam.frame(lo, hi); }
            let eye = cam.eye();
            let (_, _, fwd) = cam.basis();
            let footer = Json::obj([
                ("backend", "neon-core::render (CPU BVH PBR)".into()),
                ("quality", quality_label.into()),
                ("atmosphere", atmo_label.into()),
                ("render_ms", Json::number(ms as f64)),
                ("triangles", Json::number(tris as f64)),
                ("seed", Json::number(seed as f64)),
                ("eye", Json::Array(vec![eye.x.into(), eye.y.into(), eye.z.into()])),
                ("yaw_deg", Json::number(cam.yaw.to_degrees() as f64)),
                ("pitch_deg", Json::number(cam.pitch.to_degrees() as f64)),
                ("facing", compass_label(fwd).into()),
                ("node", node_name.into()),
                ("roughness", Json::number(roughness)),
                ("metallic", Json::number(metallic)),
                ("nodes", Json::number(node_count as f64)),
            ])
            .to_compact_string();
            (frame, ms, tris, footer, None, Some(cache))
        }
    })
    .await;

    let mut ws = state.lock().unwrap();
    ws.studio_rendering = false;
    let (frame, ms, tris, footer, returned_vp, returned_cache) = rendered.map_err(|e| e.to_string())?;
    if let Some(vp) = returned_vp {
        ws.studio.restore_viewport(vp);
    }
    if ws.preview_cache.is_none() {
        ws.preview_cache = returned_cache;
    }
    ws.studio.record_render_stats(ms, tris);
    if !ws.dynamic_res_enabled {
        ws.studio.auto_scale = 1.0;
    }
    ws.record_frame(ms);
    drop(ws);

    let mut pixels = Vec::with_capacity(8 + frame.pixels.len() + footer.len());
    pixels.extend_from_slice(&(frame.width as u32).to_le_bytes());
    pixels.extend_from_slice(&(frame.height as u32).to_le_bytes());
    pixels.extend_from_slice(&frame.pixels);
    pixels.extend_from_slice(footer.as_bytes());
    Ok(tauri::ipc::Response::new(pixels))
}

#[tauri::command]
fn hot_reload_poll(state: Editor) -> Result<String, String> {
    let mut ws = state.lock().unwrap();
    let root = ws.project.root().to_path_buf();
    let events = ws.hot_reload.poll(&root);
    let arr = events
        .into_iter()
        .map(|ev| {
            Json::obj([
                ("path", Json::from(ev.path.as_str())),
                ("kind", Json::from(ev.kind.as_str())),
            ])
        })
        .collect();
    Ok(Json::obj([("events", Json::Array(arr))]).to_compact_string())
}

#[tauri::command]
fn profiler_snapshot(state: Editor) -> String {
    let ws = state.lock().unwrap();
    let (rss_bytes, total_bytes) = tools::memory_snapshot();
    let last_ms = if ws.studio.last_render_ms > 0.0 {
        ws.studio.last_render_ms
    } else {
        ws.last_scene_ms
    };
    let tris = if ws.studio.last_triangles > 0 {
        ws.studio.last_triangles
    } else {
        ws.last_scene_tris
    };
    let mut sorted: Vec<f32> = ws.frame_history.iter().copied().collect();
    sorted.sort_by(|a, b| a.partial_cmp(b).unwrap_or(std::cmp::Ordering::Equal));
    let p95_ms = if sorted.is_empty() {
        last_ms
    } else {
        sorted[((sorted.len() - 1) as f32 * 0.95).round() as usize]
    };
    let avg_ms = if ws.frame_history.is_empty() {
        last_ms
    } else {
        ws.frame_history.iter().sum::<f32>() / ws.frame_history.len() as f32
    };
    let fps = if avg_ms > 0.001 { 1000.0 / avg_ms } else { 0.0 };

    let mut entities = 0usize;
    let mut instanced_entities = 0usize;
    let mut unique_meshes: HashSet<String> = HashSet::new();
    if let Some(sc) = ws.scene.as_ref() {
        entities = sc.entities.len();
        for ent in &sc.entities {
            let is_inst = ent
                .extra
                .iter()
                .find(|(k, _)| k == "instanced")
                .and_then(|(_, v)| v.as_bool())
                .unwrap_or(false);
            if is_inst {
                instanced_entities += 1;
            }
            let mesh = ent
                .extra
                .iter()
                .find(|(k, _)| k == "mesh")
                .and_then(|(_, v)| v.as_str())
                .unwrap_or("cube");
            unique_meshes.insert(mesh.to_string());
        }
    }
    let draw_calls = if entities == 0 {
        ws.studio.model.nodes.len()
    } else {
        (entities - instanced_entities) + unique_meshes.len()
    };
    let history = ws
        .frame_history
        .iter()
        .map(|&v| Json::number(v as f64))
        .collect();
    Json::obj([
        ("last_ms", Json::number(last_ms as f64)),
        ("avg_ms", Json::number(avg_ms as f64)),
        ("ema_ms", Json::number(ws.studio.ema_render_ms as f64)),
        ("p95_ms", Json::number(p95_ms as f64)),
        ("fps", Json::number(fps as f64)),
        ("triangles", Json::number(tris as f64)),
        ("entities", Json::number(entities as f64)),
        ("instanced_entities", Json::number(instanced_entities as f64)),
        ("unique_meshes", Json::number(unique_meshes.len() as f64)),
        ("draw_calls", Json::number(draw_calls as f64)),
        ("render_scale", Json::number(ws.last_render_scale as f64)),
        ("auto_scale", Json::number(ws.studio.auto_scale as f64)),
        ("dynamic_res", Json::Bool(ws.dynamic_res_enabled)),
        ("rss_mb", Json::number((rss_bytes as f64) / (1024.0 * 1024.0))),
        ("total_ram_mb", Json::number((total_bytes as f64) / (1024.0 * 1024.0))),
        ("quality", Json::from(ws.studio.quality.label())),
        ("history", Json::Array(history)),
    ])
    .to_compact_string()
}

#[tauri::command]
fn set_dynamic_res(state: Editor, enabled: bool) -> bool {
    let mut ws = state.lock().unwrap();
    ws.dynamic_res_enabled = enabled;
    if !enabled {
        ws.studio.auto_scale = 1.0;
    }
    enabled
}

#[tauri::command]
fn prefabs_list() -> String {
    let items = tools::default_prefabs()
        .into_iter()
        .map(|p| p.to_json())
        .collect();
    Json::obj([("prefabs", Json::Array(items))]).to_compact_string()
}

#[tauri::command]
fn prefab_spawn(
    state: Editor,
    scene_text: String,
    prefab_name: String,
    count: usize,
    radius: f32,
) -> Result<String, String> {
    let mut sc = Scene::parse(&scene_text)?;
    let prefab = tools::default_prefabs()
        .into_iter()
        .find(|p| p.name == prefab_name)
        .ok_or_else(|| format!("Unknown prefab: {prefab_name}"))?;
    let clamped = count.clamp(1, 256);
    tools::spawn_prefab_into_scene(&mut sc, &prefab, clamped, radius.clamp(2.0, 200.0));
    let text = format!("{}\n", sc.to_pretty_string());
    let mut ws = state.lock().unwrap();
    ws.scene = Some(sc);
    ws.scene_cache = None;
    Ok(text)
}

#[tauri::command]
fn trigger_graph_load(state: Editor, path: Option<String>, preset: Option<String>) -> Result<String, String> {
    if let Some(name) = preset.filter(|s| !s.is_empty()) {
        return Ok(TriggerGraph::preset(&name).to_json().to_pretty_string());
    }
    let ws = state.lock().unwrap();
    let rel = path.unwrap_or_else(|| "logic/main.triggers.json".into());
    if let Ok(file) = ws.path(&rel) {
        let text = fs::read_to_string(file).map_err(|e| e.to_string())?;
        let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
        let graph = TriggerGraph::from_json(&parsed)?;
        return Ok(graph.to_json().to_pretty_string());
    }
    Ok(TriggerGraph::preset("locked_door").to_json().to_pretty_string())
}

#[tauri::command]
fn trigger_graph_save(state: Editor, path: String, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let graph = TriggerGraph::from_json(&parsed)?;
    let clean = clean_relative_path(&path)?;
    let ws = state.lock().unwrap();
    let dest = ws.project.root().join(&clean);
    if let Some(parent) = dest.parent() {
        fs::create_dir_all(parent).map_err(|e| e.to_string())?;
    }
    let canonical_parent = dest
        .parent()
        .ok_or("Invalid trigger path")?
        .canonicalize()
        .map_err(|e| e.to_string())?;
    if !canonical_parent.starts_with(ws.project.root()) {
        return Err("Trigger path escapes project folder".into());
    }
    let pretty = format!("{}\n", graph.to_json().to_pretty_string());
    fs::write(&dest, pretty).map_err(|e| e.to_string())?;
    Ok(clean.to_string_lossy().replace('\\', "/"))
}

#[tauri::command]
fn trigger_graph_test(json_text: String, event_kind: String, target: String, flags_json: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let graph = TriggerGraph::from_json(&parsed)?;
    let mut flags: HashMap<String, String> = HashMap::new();
    if !flags_json.trim().is_empty() {
        if let Ok(Json::Object(entries)) = Json::parse(&flags_json) {
            for (k, v) in entries {
                flags.insert(k, v.to_display_string());
            }
        }
    }
    let log = graph.simulate(&event_kind, &target, &flags);
    let arr = log.into_iter().map(Json::from).collect();
    Ok(Json::obj([("log", Json::Array(arr))]).to_compact_string())
}

#[tauri::command]
fn dialogue_load(state: Editor, path: Option<String>, preset: Option<String>) -> Result<String, String> {
    if let Some(name) = preset.filter(|s| !s.is_empty()) {
        return Ok(DialogueGraph::preset(&name).to_json().to_pretty_string());
    }
    let ws = state.lock().unwrap();
    let rel = path.unwrap_or_else(|| "logic/dialogue/main.dialogue.json".into());
    if let Ok(file) = ws.path(&rel) {
        let text = fs::read_to_string(file).map_err(|e| e.to_string())?;
        let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
        let graph = DialogueGraph::from_json(&parsed)?;
        return Ok(graph.to_json().to_pretty_string());
    }
    Ok(DialogueGraph::preset("quest_giver").to_json().to_pretty_string())
}


/// Lists project audio files (wav/mp3/ogg/flac/m4a) the dialogue editor can
/// attach to lines and choices, as project-relative paths sorted ascending.
#[tauri::command]
fn dialogue_list_sounds(state: Editor) -> String {
    const AUDIO_EXTS: &[&str] = &["wav", "mp3", "ogg", "flac", "m4a"];
    let ws = state.lock().unwrap();
    let mut sounds: Vec<String> = ws
        .project
        .tree()
        .into_iter()
        .filter(|e| !e.is_dir)
        .filter(|e| {
            e.path
                .extension()
                .and_then(|x| x.to_str())
                .is_some_and(|x| AUDIO_EXTS.contains(&x.to_ascii_lowercase().as_str()))
        })
        .map(|e| e.relative)
        .collect();
    sounds.sort();
    Json::obj([("sounds", Json::Array(sounds.into_iter().map(Json::from).collect()))]).to_compact_string()
}

#[tauri::command]
fn dialogue_save(state: Editor, path: String, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let graph = DialogueGraph::from_json(&parsed)?;
    let clean = clean_relative_path(&path)?;
    let ws = state.lock().unwrap();
    let dest = ws.project.root().join(&clean);
    if let Some(parent) = dest.parent() {
        fs::create_dir_all(parent).map_err(|e| e.to_string())?;
    }
    let canonical_parent = dest
        .parent()
        .ok_or("Invalid dialogue path")?
        .canonicalize()
        .map_err(|e| e.to_string())?;
    if !canonical_parent.starts_with(ws.project.root()) {
        return Err("Dialogue path escapes project folder".into());
    }
    let pretty = format!("{}\n", graph.to_json().to_pretty_string());
    fs::write(&dest, pretty).map_err(|e| e.to_string())?;
    Ok(clean.to_string_lossy().replace('\\', "/"))
}

#[tauri::command]
fn dialogue_compile_triggers(json_text: String, path: Option<String>) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let graph = DialogueGraph::from_json(&parsed)?;
    let issues = graph.validate();
    let compiled = graph.compile_to_triggers();
    Ok(Json::obj([
        ("triggers", compiled.to_json()),
        ("issues", Json::Array(issues.into_iter().map(Json::from).collect())),
        ("path", path.unwrap_or_else(|| "logic/main.triggers.json".into()).into()),
    ])
    .to_compact_string())
}

#[tauri::command]
fn dialogue_apply_to_npc(
    state: Editor,
    json_text: String,
    dialogue_path: String,
    trigger_path: Option<String>,
    npc_entity_name: Option<String>,
) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let mut graph = DialogueGraph::from_json(&parsed)?;
    let issues = graph.validate();
    if graph.has_errors() {
        return Err(format!("Dialogue has errors: {}", issues.join("; ")));
    }
    let dlg_rel = clean_relative_path(&dialogue_path)?;
    let trig_rel = clean_relative_path(
        &trigger_path.unwrap_or_else(|| "logic/main.triggers.json".to_string()),
    )?;

    let mut ws = state.lock().unwrap();
    let root = ws.project.root().to_path_buf();

    // Resolve the owning NPC entity from the live scene (NPC Creator extras).
    let scene_rel = resolve_scene_rel(&root);
    let scene_abs = root.join(&scene_rel);
    let mut sc = ws.scene.clone().or_else(|| {
        fs::read_to_string(&scene_abs).ok().and_then(|t| Scene::parse(&t).ok())
    });
    let mut matched_entity: Option<String> = None;
    let mut matched_npc_id = String::new();
    if let Some(scene) = sc.as_mut() {
        for ent in scene.entities.iter_mut() {
            let npc_meta = ent.extra.iter().find(|(k, _)| k == "npc").map(|(_, v)| v.clone());
            let Some(meta) = npc_meta else { continue };
            let ent_npc_id = meta.get("id").and_then(Json::as_str).unwrap_or("").to_string();
            let wanted_name = npc_entity_name
                .as_deref()
                .filter(|s| !s.trim().is_empty())
                .unwrap_or("");
            let matches = (!wanted_name.is_empty() && ent.name == wanted_name)
                || (!graph.npc_id.is_empty() && ent_npc_id == graph.npc_id)
                || (!graph.npc_name.is_empty() && ent.name == graph.npc_name);
            if !matches {
                continue;
            }
            let mut meta_obj = match &meta {
                Json::Object(_) => meta.clone(),
                _ => Json::object(),
            };
            meta_obj.set("dialogue_graph", dlg_rel.to_string_lossy().replace('\\', "/").into());
            meta_obj.set("dialogue_start", graph.start_node.clone().into());
            meta_obj.set(
                "quests",
                Json::Array(graph.quests.iter().map(|q| q.id.clone().into()).collect()),
            );
            if let Some(slot) = ent.extra.iter_mut().find(|(k, _)| k == "npc") {
                slot.1 = meta_obj;
            }
            matched_entity = Some(ent.name.clone());
            matched_npc_id = ent_npc_id;
            break;
        }
    }
    if matched_entity.is_none() {
        return Err(
            "No matching NPC entity in the scene. Create the NPC in the NPC Creator first, or set npc_name / npc_id to an existing NPC."
                .to_string(),
        );
    }
    if graph.npc_name.trim().is_empty() {
        graph.npc_name = matched_entity.clone().unwrap();
    }
    if graph.npc_id.trim().is_empty() {
        graph.npc_id = matched_npc_id;
    }

    // Write dialogue file (neon.dialogue.v1).
    let dlg_dest = root.join(&dlg_rel);
    if let Some(parent) = dlg_dest.parent() {
        fs::create_dir_all(parent).map_err(|e| e.to_string())?;
    }
    let dialogue_pretty = format!("{}\n", graph.to_json().to_pretty_string());
    fs::write(&dlg_dest, &dialogue_pretty).map_err(|e| e.to_string())?;

    // Merge compiled nodes into the trigger graph (replace same-prefix nodes).
    let compiled = graph.compile_to_triggers();
    let prefix = graph.trigger_prefix();
    let trig_dest = root.join(&trig_rel);
    if let Some(parent) = trig_dest.parent() {
        fs::create_dir_all(parent).map_err(|e| e.to_string())?;
    }
    let mut existing = fs::read_to_string(&trig_dest)
        .ok()
        .and_then(|txt| Json::parse(&txt).ok())
        .and_then(|j| TriggerGraph::from_json(&j).ok())
        .unwrap_or_default();
    existing.nodes.retain(|n| !n.id.starts_with(&prefix));
    existing.edges.retain(|e| !e.from.starts_with(&prefix) && !e.to.starts_with(&prefix));
    let node_count = compiled.nodes.len();
    existing.nodes.extend(compiled.nodes);
    existing.edges.extend(compiled.edges);
    let triggers_pretty = format!("{}\n", existing.to_json().to_pretty_string());
    fs::write(&trig_dest, triggers_pretty).map_err(|e| e.to_string())?;

    // Persist scene with the npc.dialogue_graph extra.
    let scene_text = if let Some(scene) = sc.as_ref() {
        let text = format!("{}\n", scene.to_pretty_string());
        if let Some(parent) = scene_abs.parent() {
            fs::create_dir_all(parent).map_err(|e| e.to_string())?;
        }
        fs::write(&scene_abs, &text).map_err(|e| e.to_string())?;
        ws.scene = Some(scene.clone());
        ws.scene_cache = None;
        text
    } else {
        String::new()
    };
    ws.preview_cache = None;

    Ok(Json::obj([
        ("dialogue_path", dlg_rel.to_string_lossy().replace('\\', "/").into()),
        ("trigger_path", trig_rel.to_string_lossy().replace('\\', "/").into()),
        ("scene_path", scene_rel.into()),
        ("scene_text", scene_text.into()),
        ("npc_entity", matched_entity.unwrap_or_default().into()),
        ("compiled_nodes", (node_count as f64).into()),
        ("issues", Json::Array(issues.into_iter().map(Json::from).collect())),
        ("message", "Dialogue compiled into trigger graph and linked to NPC".into()),
    ])
    .to_compact_string())
}

fn resolve_scene_rel(root: &std::path::Path) -> String {
    if root.join("assets/level.scene.json").exists() {
        return "assets/level.scene.json".into();
    }
    if let Ok(entries) = fs::read_dir(root.join("assets")) {
        for entry in entries.flatten() {
            let name = entry.file_name().to_string_lossy().to_string();
            if name.ends_with(".scene.json") {
                return format!("assets/{name}");
            }
        }
    }
    if let Ok(entries) = fs::read_dir(root) {
        for entry in entries.flatten() {
            let name = entry.file_name().to_string_lossy().to_string();
            if name.ends_with(".scene.json") {
                return name;
            }
        }
    }
    "assets/level.scene.json".into()
}

fn parse_npc_color(obj: Option<&Json>, key: &str, fallback: [f32; 3]) -> [f32; 3] {
    match obj.and_then(|o| o.get(key)) {
        Some(Json::String(hex)) => npc::parse_hex_color(hex, fallback),
        Some(v) => v.as_vec_n::<3>().unwrap_or(fallback),
        None => fallback,
    }
}

fn parse_npc_spec(json_text: &str) -> Result<NpcSpec, String> {
    let root = Json::parse(json_text).map_err(|e| e.to_string())?;
    let role = root.get("role").and_then(Json::as_str).unwrap_or("guard").to_string();
    let preset = npc::preset_for(&role);
    let app_json = root.get("appearance");
    let appearance = NpcAppearance {
        body_type: app_json
            .and_then(|a| a.get("body_type"))
            .and_then(Json::as_str)
            .unwrap_or(&preset.appearance.body_type)
            .to_string(),
        height: app_json
            .and_then(|a| a.get("height"))
            .and_then(Json::as_f32)
            .unwrap_or(preset.appearance.height)
            .clamp(0.7, 3.2),
        head_scale: app_json
            .and_then(|a| a.get("head_scale"))
            .and_then(Json::as_f32)
            .unwrap_or(preset.appearance.head_scale)
            .clamp(0.6, 1.8),
        shoulder_width: app_json
            .and_then(|a| a.get("shoulder_width"))
            .and_then(Json::as_f32)
            .unwrap_or(preset.appearance.shoulder_width)
            .clamp(0.6, 1.8),
        primary_color: parse_npc_color(app_json, "primary_color", preset.appearance.primary_color),
        secondary_color: parse_npc_color(app_json, "secondary_color", preset.appearance.secondary_color),
        accent_color: parse_npc_color(app_json, "accent_color", preset.appearance.accent_color),
        accessory: app_json
            .and_then(|a| a.get("accessory"))
            .and_then(Json::as_str)
            .unwrap_or(&preset.appearance.accessory)
            .to_string(),
        weapon: app_json
            .and_then(|a| a.get("weapon"))
            .and_then(Json::as_str)
            .unwrap_or(&preset.appearance.weapon)
            .to_string(),
    };
    let name = root.get("name").and_then(Json::as_str).unwrap_or(&preset.label).trim().to_string();
    let id = root
        .get("id")
        .and_then(Json::as_str)
        .map(str::trim)
        .filter(|s| !s.is_empty())
        .map(String::from)
        .unwrap_or_else(|| npc::slugify(&name));
    Ok(NpcSpec {
        id,
        name,
        role: preset.role,
        behavior: root.get("behavior").and_then(Json::as_str).unwrap_or(&preset.behavior).to_string(),
        health: root.get("health").and_then(Json::as_f32).unwrap_or(preset.health).clamp(1.0, 10000.0),
        speed: root.get("speed").and_then(Json::as_f32).unwrap_or(preset.speed).clamp(0.0, 40.0),
        aggro_range: root.get("aggro_range").and_then(Json::as_f32).unwrap_or(preset.aggro_range).clamp(0.0, 200.0),
        dialogue: root.get("dialogue").and_then(Json::as_str).unwrap_or(&preset.dialogue).to_string(),
        source_mode: root.get("source_mode").and_then(Json::as_str).unwrap_or("scratch_glb").to_string(),
        import_glb_path: root.get("import_glb_path").and_then(Json::as_str).unwrap_or("").trim().to_string(),
        spawn_pos: root.get("spawn_pos").and_then(Json::as_vec_n::<3>).unwrap_or([0.0, 0.0, 0.0]),
        add_patrol: root.get("add_patrol").and_then(Json::as_bool).unwrap_or(true),
        add_trigger: root.get("add_trigger").and_then(Json::as_bool).unwrap_or(true),
        appearance,
    })
}

#[tauri::command]
fn npcs_presets() -> String {
    let items = npc::npc_presets().into_iter().map(|p| p.to_json()).collect();
    Json::obj([("presets", Json::Array(items))]).to_compact_string()
}

#[tauri::command]
fn npc_list_glbs(state: Editor) -> String {
    let ws = state.lock().unwrap();
    let items = npc::list_project_glbs(ws.project.root())
        .into_iter()
        .map(Json::from)
        .collect();
    Json::obj([("glbs", Json::Array(items))]).to_compact_string()
}

#[tauri::command]
fn npc_inspect_glb(state: Editor, path: String) -> Result<String, String> {
    let trimmed = path.trim();
    if trimmed.is_empty() {
        return Err("Provide a .glb path to inspect".into());
    }
    let ws = state.lock().unwrap();
    let candidate = PathBuf::from(trimmed);
    let abs = if candidate.is_absolute() {
        candidate
    } else {
        ws.path(trimmed)?
    };
    let summary = npc::inspect_glb_file(&abs)?;
    Ok(summary.to_json().to_compact_string())
}

#[tauri::command]
fn npc_create_and_spawn(state: Editor, spec_json: String) -> Result<String, String> {
    let spec = parse_npc_spec(&spec_json)?;
    let mut ws = state.lock().unwrap();
    let root = ws.project.root().to_path_buf();
    let scene_rel = resolve_scene_rel(&root);
    let scene_abs = root.join(&scene_rel);
    let mut sc = if let Some(existing) = ws.scene.clone() {
        existing
    } else if scene_abs.exists() {
        let txt = fs::read_to_string(&scene_abs).map_err(|e| e.to_string())?;
        Scene::parse(&txt)?
    } else {
        Scene::new("Level")
    };
    let created = npc::create_and_spawn_npc(&root, &mut sc, &spec)?;
    if let Some(parent) = scene_abs.parent() {
        fs::create_dir_all(parent).map_err(|e| e.to_string())?;
    }
    let scene_text = format!("{}\n", sc.to_pretty_string());
    fs::write(&scene_abs, &scene_text).map_err(|e| e.to_string())?;
    ws.scene = Some(sc);
    ws.scene_cache = None;

    let mut out = created.to_json();
    out.set("scene_path", scene_rel.into());
    out.set("scene_text", scene_text.into());
    Ok(out.to_compact_string())
}

#[tauri::command]
fn playtest_run(state: Editor, sim_ticks: usize) -> Result<String, String> {
    let ws = state.lock().unwrap();
    let root = ws.project.root().to_path_buf();
    let scene_rel = resolve_scene_rel(&root);
    let scene_abs = root.join(&scene_rel);
    let sc = if let Some(existing) = ws.scene.clone() {
        existing
    } else if scene_abs.exists() {
        let txt = fs::read_to_string(&scene_abs).map_err(|e| e.to_string())?;
        Scene::parse(&txt)?
    } else {
        Scene::new("Level")
    };
    let triggers = playtest::load_project_triggers(&root);
    let samples: Vec<f32> = ws.frame_history.iter().copied().collect();
    let report = playtest::run_playtest(&sc, triggers.as_ref(), &samples, sim_ticks.clamp(10, 600));
    let mut out = report.to_json();
    out.set("scene_path", scene_rel.into());
    Ok(out.to_compact_string())
}

#[tauri::command]
fn playtest_auto_fix(state: Editor, fix_id: String) -> Result<String, String> {
    let mut ws = state.lock().unwrap();
    let root = ws.project.root().to_path_buf();
    let scene_rel = resolve_scene_rel(&root);
    let scene_abs = root.join(&scene_rel);
    let mut sc = if let Some(existing) = ws.scene.clone() {
        existing
    } else if scene_abs.exists() {
        let txt = fs::read_to_string(&scene_abs).map_err(|e| e.to_string())?;
        Scene::parse(&txt)?
    } else {
        Scene::new("Level")
    };
    let message = playtest::apply_auto_fix(&root, &mut sc, &fix_id)?;
    let mut scene_text = String::new();
    if matches!(fix_id.as_str(), "add_patrol_waypoints" | "instance_repeated_props") {
        if let Some(parent) = scene_abs.parent() {
            fs::create_dir_all(parent).map_err(|e| e.to_string())?;
        }
        scene_text = format!("{}\n", sc.to_pretty_string());
        fs::write(&scene_abs, &scene_text).map_err(|e| e.to_string())?;
        ws.scene = Some(sc.clone());
        ws.scene_cache = None;
    }
    let triggers = playtest::load_project_triggers(&root);
    let samples: Vec<f32> = ws.frame_history.iter().copied().collect();
    let report = playtest::run_playtest(&sc, triggers.as_ref(), &samples, 120);
    Ok(Json::obj([
        ("message", message.into()),
        ("scene_path", scene_rel.into()),
        ("scene_text", scene_text.into()),
        ("report", report.to_json()),
    ])
    .to_compact_string())
}

fn build_autotune_inputs(ws: &Workspace, root: &std::path::Path) -> (Scene, String, auto_tuner::AutoTuneSnapshot) {
    let scene_rel = resolve_scene_rel(root);
    let scene_abs = root.join(&scene_rel);
    let sc = if let Some(existing) = ws.scene.clone() {
        existing
    } else if scene_abs.exists() {
        fs::read_to_string(&scene_abs)
            .ok()
            .and_then(|t| Scene::parse(&t).ok())
            .unwrap_or_else(|| Scene::new("Level"))
    } else {
        Scene::new("Level")
    };
    let (rss_bytes, total_bytes) = tools::memory_snapshot();
    let last_ms = if ws.studio.last_render_ms > 0.0 {
        ws.studio.last_render_ms
    } else {
        ws.last_scene_ms
    };
    let tris = if ws.studio.last_triangles > 0 {
        ws.studio.last_triangles
    } else {
        ws.last_scene_tris
    };
    let mut sorted: Vec<f32> = ws.frame_history.iter().copied().collect();
    sorted.sort_by(|a, b| a.partial_cmp(b).unwrap_or(std::cmp::Ordering::Equal));
    let p95_ms = if sorted.is_empty() {
        last_ms
    } else {
        sorted[((sorted.len() - 1) as f32 * 0.95).round() as usize]
    };
    let avg_ms = if ws.frame_history.is_empty() {
        last_ms
    } else {
        ws.frame_history.iter().sum::<f32>() / ws.frame_history.len() as f32
    };
    let mut instanced_entities = 0usize;
    let mut unique_meshes: HashSet<String> = HashSet::new();
    for ent in &sc.entities {
        if ent.extra.iter().find(|(k, _)| k == "instanced").and_then(|(_, v)| v.as_bool()).unwrap_or(false) {
            instanced_entities += 1;
        }
        let mesh = ent.extra.iter().find(|(k, _)| k == "mesh").and_then(|(_, v)| v.as_str()).unwrap_or("cube");
        unique_meshes.insert(mesh.to_string());
    }
    let draw_calls = if sc.entities.is_empty() {
        ws.studio.model.nodes.len()
    } else {
        (sc.entities.len().saturating_sub(instanced_entities)) + unique_meshes.len()
    };
    let snap = auto_tuner::AutoTuneSnapshot {
        avg_ms,
        p95_ms,
        ema_ms: ws.studio.ema_render_ms,
        render_scale: ws.last_render_scale,
        auto_scale: ws.studio.auto_scale,
        dynamic_res: ws.dynamic_res_enabled,
        quality: ws.studio.quality,
        draw_calls,
        instanced_entities,
        unique_meshes: unique_meshes.len(),
        triangles: tris,
        rss_mb: (rss_bytes as f64) / (1024.0 * 1024.0),
        total_ram_mb: (total_bytes as f64) / (1024.0 * 1024.0),
        shadows_enabled: ws.studio.shadows,
        shadow_samples: ws.studio.light.shadow_samples,
        reflections_enabled: ws.studio.reflections,
        clouds_enabled: ws.studio.clouds,
        bloom: ws.studio.bloom,
    };
    (sc, scene_rel, snap)
}

#[tauri::command]
fn autotune_analyze(state: Editor, target_fps: Option<f32>) -> String {
    let ws = state.lock().unwrap();
    let root = ws.project.root().to_path_buf();
    let (sc, scene_rel, snap) = build_autotune_inputs(&ws, &root);
    let report = auto_tuner::analyze(&sc, &snap, target_fps.unwrap_or(60.0));
    let mut out = report.to_json();
    out.set("scene_path", scene_rel.into());
    out.set("shadows_enabled", Json::Bool(ws.studio.shadows));
    out.set("shadow_samples", (ws.studio.light.shadow_samples as f64).into());
    out.to_compact_string()
}

#[tauri::command]
fn autotune_apply(state: Editor, action_id: String, target_fps: Option<f32>) -> Result<String, String> {
    let mut ws = state.lock().unwrap();
    let root = ws.project.root().to_path_buf();
    let (mut sc, scene_rel, snap) = build_autotune_inputs(&ws, &root);
    let fps = target_fps.unwrap_or(60.0);
    let report = auto_tuner::analyze(&sc, &snap, fps);
    let mut ts = auto_tuner::TunerState {
        quality: ws.studio.quality,
        dynamic_res: ws.dynamic_res_enabled,
        auto_scale: ws.studio.auto_scale,
        shadows_enabled: ws.studio.shadows,
        shadow_samples: ws.studio.light.shadow_samples,
        reflections_enabled: ws.studio.reflections,
        clouds_enabled: ws.studio.clouds,
        bloom: ws.studio.bloom,
    };
    let (message, mutated) = auto_tuner::apply_action(&action_id, &mut sc, &mut ts, &report)?;
    if ts.quality != ws.studio.quality {
        ws.studio.set_quality(ts.quality);
    }
    ws.dynamic_res_enabled = ts.dynamic_res;
    ws.studio.auto_scale = ts.auto_scale;
    ws.studio.shadows = ts.shadows_enabled;
    ws.studio.light.shadow_samples = ts.shadow_samples;
    ws.studio.reflections = ts.reflections_enabled;
    ws.studio.clouds = ts.clouds_enabled;
    ws.studio.bloom = ts.bloom;
    ws.preview_cache = None;
    let mut scene_text = String::new();
    if mutated {
        let scene_abs = root.join(&scene_rel);
        if let Some(parent) = scene_abs.parent() {
            fs::create_dir_all(parent).map_err(|e| e.to_string())?;
        }
        scene_text = format!("{}\n", sc.to_pretty_string());
        fs::write(&scene_abs, &scene_text).map_err(|e| e.to_string())?;
        ws.scene = Some(sc.clone());
        ws.scene_cache = None;
    }
    let (_, _, post_snap) = build_autotune_inputs(&ws, &root);
    let post_report = auto_tuner::analyze(&sc, &post_snap, fps);
    Ok(Json::obj([
        ("message", message.into()),
        ("scene_path", scene_rel.into()),
        ("scene_text", scene_text.into()),
        ("report", post_report.to_json()),
    ])
    .to_compact_string())
}

struct TempBodyFile(PathBuf);
impl Drop for TempBodyFile {
    fn drop(&mut self) {
        let _ = fs::remove_file(&self.0);
    }
}

fn curl_http_json(url: &str, api_key: &str, body_json: Option<&str>, timeout_secs: u32) -> Result<String, String> {
    use std::io::Write;
    use std::process::{Command, Stdio};
    let temp = if let Some(body) = body_json {
        let stamp = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_nanos())
            .unwrap_or(0);
        let path = std::env::temp_dir().join(format!("neon_ai_{}_{}.json", std::process::id(), stamp));
        fs::write(&path, body).map_err(|e| format!("failed to write temp request body: {e}"))?;
        Some(TempBodyFile(path))
    } else {
        None
    };
    let cfg = ai_agent::build_curl_config(url, api_key, temp.as_ref().map(|t| t.0.as_path()), timeout_secs);
    let curl_bin = if cfg!(windows) { "curl.exe" } else { "curl" };
    let mut child = Command::new(curl_bin)
        .args(["-K", "-"])
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .map_err(|e| format!("failed to run {curl_bin} (is curl installed?): {e}"))?;
    if let Some(mut stdin) = child.stdin.take() {
        stdin
            .write_all(cfg.as_bytes())
            .map_err(|e| format!("failed to pass request config to curl: {e}"))?;
    }
    let output = child.wait_with_output().map_err(|e| format!("curl failed: {e}"))?;
    if !output.status.success() {
        let err = String::from_utf8_lossy(&output.stderr).trim().to_string();
        return Err(if err.is_empty() {
            format!("HTTP request failed (exit {})", output.status)
        } else {
            format!("HTTP request failed: {err}")
        });
    }
    Ok(String::from_utf8_lossy(&output.stdout).into_owned())
}

fn collect_project_files(root: &std::path::Path, dir: &std::path::Path, out: &mut Vec<String>, limit: usize) {
    if out.len() >= limit {
        return;
    }
    let Ok(rd) = fs::read_dir(dir) else {
        return;
    };
    let mut entries: Vec<_> = rd.flatten().collect();
    entries.sort_by_key(|e| e.file_name());
    for entry in entries {
        if out.len() >= limit {
            break;
        }
        let name = entry.file_name().to_string_lossy().to_string();
        if matches!(name.as_str(), ".git" | "target" | "build" | "node_modules") {
            continue;
        }
        let path = entry.path();
        if path.is_dir() {
            collect_project_files(root, &path, out, limit);
        } else if let Ok(rel) = path.strip_prefix(root) {
            out.push(rel.to_string_lossy().replace('\\', "/"));
        }
    }
}

fn execute_agent_tool(
    ws: &mut Workspace,
    name: &str,
    args: &Json,
    auto_apply: bool,
) -> (bool, String, Option<(String, String)>) {
    execute_agent_tool_ctx(ws, name, args, auto_apply, None)
}

/// Shared context for one agent run (also used by subagents).
#[derive(Clone)]
struct AgentCtx {
    base_url: String,
    api_key: String,
    model: String,
    effort: String,
    depth: usize,
}

fn refresh_scene_after_write(ws: &mut Workspace, rel: &str, content: &str) {
    if rel.ends_with(".scene.json") {
        if let Ok(sc) = Scene::parse(content) {
            ws.scene = Some(sc);
            ws.scene_cache = None;
        }
    }
    ws.preview_cache = None;
}

fn execute_agent_tool_ctx(
    ws: &mut Workspace,
    name: &str,
    args: &Json,
    auto_apply: bool,
    ctx: Option<&AgentCtx>,
) -> (bool, String, Option<(String, String)>) {
    let root = ws.project.root().to_path_buf();
    let rel_str = |k: &str| args.get(k).and_then(Json::as_str).unwrap_or("").trim().to_string();
    match name {
        "list_files" => {
            let sub = rel_str("path");
            let target = if sub.is_empty() || sub == "." {
                root.clone()
            } else {
                match ai_agent::resolve_safe_path(&root, &sub, false) {
                    Ok(p) => p,
                    Err(e) => return (false, e, None),
                }
            };
            let mut files = Vec::new();
            collect_project_files(&root, &target, &mut files, 200);
            (true, Json::obj([("files", Json::Array(files.into_iter().map(Json::from).collect()))]).to_compact_string(), None)
        }
        "read_file" => {
            let rel = rel_str("path");
            let path = match ai_agent::resolve_safe_path(&root, &rel, false) {
                Ok(p) => p,
                Err(e) => return (false, e, None),
            };
            let text = match fs::read_to_string(&path) {
                Ok(t) => t,
                Err(e) => return (false, format!("could not read '{rel}': {e}"), None),
            };
            let lines: Vec<&str> = text.lines().collect();
            let total = lines.len();
            let mut start = args.get("start_line").and_then(Json::as_usize).unwrap_or(1).max(1);
            let mut end = args.get("end_line").and_then(Json::as_usize).unwrap_or(total.min(start + 250)).min(total);
            let ctx_lines = args.get("context_lines").and_then(Json::as_usize).unwrap_or(0).min(50);
            if ctx_lines > 0 {
                start = start.saturating_sub(ctx_lines).max(1);
                end = (end + ctx_lines).min(total);
            }
            let slice = if start <= end && start <= total {
                lines[start - 1..end]
                    .iter()
                    .enumerate()
                    .map(|(i, l)| format!("{}: {l}", start + i))
                    .collect::<Vec<_>>()
                    .join("\n")
            } else {
                String::new()
            };
            let capped = if slice.chars().count() > 14000 {
                format!("{}\n...[truncated]", slice.chars().take(14000).collect::<String>())
            } else {
                slice
            };
            (
                true,
                Json::obj([
                    ("path", rel.into()),
                    ("total_lines", (total as f64).into()),
                    ("start_line", (start as f64).into()),
                    ("end_line", (end as f64).into()),
                    ("content", capped.into()),
                ])
                .to_compact_string(),
                None,
            )
        }
        "outline_file" => {
            let rel = rel_str("path");
            let path = match ai_agent::resolve_safe_path(&root, &rel, false) {
                Ok(p) => p,
                Err(e) => return (false, e, None),
            };
            let text = match fs::read_to_string(&path) {
                Ok(t) => t,
                Err(e) => return (false, format!("could not read '{rel}': {e}"), None),
            };
            let total = text.lines().count();
            let items = ai_agent::outline_source(&text, 200);
            let outline = Json::Array(
                items
                    .into_iter()
                    .map(|(line, decl)| {
                        Json::obj([("line", (line as f64).into()), ("declaration", decl.into())])
                    })
                    .collect(),
            );
            (
                true,
                Json::obj([
                    ("path", rel.into()),
                    ("total_lines", (total as f64).into()),
                    ("outline", outline),
                ])
                .to_compact_string(),
                None,
            )
        }
        "write_file" => {
            let rel = rel_str("path");
            let content = args.get("content").and_then(Json::as_str).unwrap_or("").to_string();
            let path = match ai_agent::resolve_safe_path(&root, &rel, false) {
                Ok(p) => p,
                Err(e) => return (false, e, None),
            };
            if !auto_apply {
                return (
                    true,
                    format!("PREVIEW ONLY (auto-apply is off): would write {} bytes to '{rel}'.", content.len()),
                    None,
                );
            }
            if let Some(parent) = path.parent() {
                if let Err(e) = fs::create_dir_all(parent) {
                    return (false, format!("failed creating parent dir: {e}"), None);
                }
            }
            if let Err(e) = fs::write(&path, &content) {
                return (false, format!("failed writing '{rel}': {e}"), None);
            }
            if rel.ends_with(".scene.json") {
                if let Ok(sc) = Scene::parse(&content) {
                    ws.scene = Some(sc);
                    ws.scene_cache = None;
                }
            }
            ws.preview_cache = None;
            (
                true,
                Json::obj([("status", "written".into()), ("path", rel.clone().into()), ("bytes", (content.len() as f64).into())])
                    .to_compact_string(),
                Some((rel, "write".to_string())),
            )
        }
        "edit_file" => {
            let rel = rel_str("path");
            let old_text = args.get("old_text").and_then(Json::as_str).unwrap_or("");
            let new_text = args.get("new_text").and_then(Json::as_str).unwrap_or("");
            if old_text.is_empty() {
                return (false, "old_text must not be empty".to_string(), None);
            }
            let path = match ai_agent::resolve_safe_path(&root, &rel, false) {
                Ok(p) => p,
                Err(e) => return (false, e, None),
            };
            let cur = match fs::read_to_string(&path) {
                Ok(t) => t,
                Err(e) => return (false, format!("could not read '{rel}': {e}"), None),
            };
            let count = cur.matches(old_text).count();
            if count == 0 {
                return (false, format!("old_text not found in '{rel}'"), None);
            }
            if count > 1 {
                return (false, format!("old_text matched {count} places in '{rel}'; provide more context"), None);
            }
            if !auto_apply {
                return (true, format!("PREVIEW ONLY (auto-apply is off): would edit '{rel}'."), None);
            }
            let updated = cur.replacen(old_text, new_text, 1);
            if let Err(e) = fs::write(&path, &updated) {
                return (false, format!("failed writing '{rel}': {e}"), None);
            }
            if rel.ends_with(".scene.json") {
                if let Ok(sc) = Scene::parse(&updated) {
                    ws.scene = Some(sc);
                    ws.scene_cache = None;
                }
            }
            ws.preview_cache = None;
            (
                true,
                Json::obj([("status", "edited".into()), ("path", rel.clone().into())]).to_compact_string(),
                Some((rel, "edit".to_string())),
            )
        }
        "bulk_edit" => {
            let rel = rel_str("path");
            let path = match ai_agent::resolve_safe_path(&root, &rel, false) {
                Ok(p) => p,
                Err(e) => return (false, e, None),
            };
            let edits: Vec<(String, String)> = args
                .get("edits")
                .and_then(Json::as_array)
                .map(|arr| {
                    arr.iter()
                        .filter_map(|e| {
                            let old = e.get("old_text").and_then(Json::as_str).unwrap_or("");
                            if old.is_empty() {
                                return None;
                            }
                            Some((
                                old.to_string(),
                                e.get("new_text").and_then(Json::as_str).unwrap_or("").to_string(),
                            ))
                        })
                        .collect()
                })
                .unwrap_or_default();
            if edits.is_empty() {
                return (false, "edits must contain at least one {old_text, new_text}".to_string(), None);
            }
            let cur = match fs::read_to_string(&path) {
                Ok(t) => t,
                Err(e) => return (false, format!("could not read '{rel}': {e}"), None),
            };
            // Validate every anchor against the original text first (atomic batch).
            for (i, (old, _)) in edits.iter().enumerate() {
                let count = cur.matches(old.as_str()).count();
                if count == 0 {
                    return (false, format!("edit #{i} old_text not found in '{rel}'"), None);
                }
                if count > 1 {
                    return (
                        false,
                        format!("edit #{i} old_text matched {count} places in '{rel}'; add more context"),
                        None,
                    );
                }
            }
            if !auto_apply {
                return (
                    true,
                    format!("PREVIEW ONLY (auto-apply is off): would apply {} edits to '{rel}'.", edits.len()),
                    None,
                );
            }
            let mut updated = cur.clone();
            for (old, new) in &edits {
                updated = updated.replacen(old.as_str(), new.as_str(), 1);
            }
            if let Err(e) = fs::write(&path, &updated) {
                return (false, format!("failed writing '{rel}': {e}"), None);
            }
            refresh_scene_after_write(ws, &rel, &updated);
            (
                true,
                Json::obj([
                    ("status", "bulk_edited".into()),
                    ("path", rel.clone().into()),
                    ("edits_applied", (edits.len() as f64).into()),
                ])
                .to_compact_string(),
                Some((rel, "bulk_edit".to_string())),
            )
        }
        "bulk_replace" => {
            let old_text = args.get("old_text").and_then(Json::as_str).unwrap_or("").to_string();
            let new_text = args.get("new_text").and_then(Json::as_str).unwrap_or("").to_string();
            if old_text.is_empty() {
                return (false, "old_text must not be empty".to_string(), None);
            }
            let glob = rel_str("path_glob");
            let dry_run = args.get("dry_run").and_then(Json::as_bool).unwrap_or(false) || !auto_apply;
            let mut files = Vec::new();
            collect_project_files(&root, &root, &mut files, 600);
            let mut changed: Vec<Json> = Vec::new();
            let mut first_touched: Option<(String, String)> = None;
            let mut write_failed = false;
            for rel in files {
                if !glob.is_empty() && !ai_agent::glob_matches(&glob, &rel) {
                    continue;
                }
                let full = root.join(&rel);
                let Ok(meta) = fs::metadata(&full) else { continue };
                if meta.len() > 512_000 {
                    continue;
                }
                let Ok(text) = fs::read_to_string(&full) else { continue };
                let count = text.matches(old_text.as_str()).count();
                if count == 0 {
                    continue;
                }
                changed.push(Json::obj([
                    ("path", rel.clone().into()),
                    ("replacements", (count as f64).into()),
                ]));
                if first_touched.is_none() {
                    first_touched = Some((rel.clone(), "bulk_replace".to_string()));
                }
                if !dry_run {
                    let updated = text.replace(old_text.as_str(), new_text.as_str());
                    if fs::write(&full, &updated).is_err() {
                        write_failed = true;
                    } else if rel.ends_with(".scene.json") {
                        refresh_scene_after_write(ws, &rel, &updated);
                    }
                }
            }
            if write_failed {
                return (false, "bulk_replace: some files failed to write".to_string(), None);
            }
            (
                true,
                Json::obj([
                    ("status", if dry_run { "dry_run".into() } else { "replaced".into() }),
                    ("old_text", old_text.into()),
                    ("files", Json::Array(changed)),
                ])
                .to_compact_string(),
                first_touched,
            )
        }
        "search_files" => {
            let q = rel_str("query").to_ascii_lowercase();
            if q.is_empty() {
                return (false, "query must not be empty".to_string(), None);
            }
            let mut files = Vec::new();
            collect_project_files(&root, &root, &mut files, 300);
            let mut hits = Vec::new();
            for rel in files {
                let full = root.join(&rel);
                let Ok(meta) = fs::metadata(&full) else { continue };
                if meta.len() > 256_000 {
                    continue;
                }
                let Ok(text) = fs::read_to_string(&full) else { continue };
                for (idx, line) in text.lines().enumerate() {
                    if line.to_ascii_lowercase().contains(&q) {
                        hits.push(Json::obj([
                            ("path", rel.clone().into()),
                            ("line", ((idx + 1) as f64).into()),
                            ("text", line.trim().chars().take(180).collect::<String>().into()),
                        ]));
                        if hits.len() >= 40 {
                            break;
                        }
                    }
                }
                if hits.len() >= 40 {
                    break;
                }
            }
            (true, Json::obj([("hits", Json::Array(hits))]).to_compact_string(), None)
        }
        "spawn_subagent" => {
            let task = rel_str("task");
            if task.is_empty() {
                return (false, "task must not be empty".to_string(), None);
            }
            let Some(parent) = ctx else {
                return (false, "spawn_subagent requires an active agent run".to_string(), None);
            };
            if parent.depth >= 2 {
                return (false, "subagent depth limit reached (max 2)".to_string(), None);
            }
            let sub_effort = {
                let e = rel_str("effort");
                if e.is_empty() { parent.effort.clone() } else { e }
            };
            let sub_ctx = AgentCtx {
                base_url: parent.base_url.clone(),
                api_key: parent.api_key.clone(),
                model: parent.model.clone(),
                effort: sub_effort,
                depth: parent.depth + 1,
            };
            let root_clone = root.clone();
            let summary = run_agent_loop(ws, &sub_ctx, &task, auto_apply, &root_clone);
            match summary {
                Ok((text, touched)) => {
                    let touched_path = touched.first().cloned();
                    (
                        true,
                        Json::obj([
                            ("status", "subagent_done".into()),
                            ("depth", (sub_ctx.depth as f64).into()),
                            ("summary", text.into()),
                            ("touched_files", Json::Array(touched.into_iter().map(Json::from).collect())),
                        ])
                        .to_compact_string(),
                        touched_path.map(|p| (p, "subagent".to_string())),
                    )
                }
                Err(e) => (false, format!("subagent failed: {e}"), None),
            }
        }
        "create_npc" => {
            if !auto_apply {
                return (true, "PREVIEW ONLY (auto-apply is off): would spawn NPC.".to_string(), None);
            }
            let npc_name = {
                let n = rel_str("name");
                if n.is_empty() { "Companion".to_string() } else { n }
            };
            let preset_id = {
                let p = rel_str("preset");
                if p.is_empty() { "guard".to_string() } else { p }
            };
            let x = args.get("x").and_then(Json::as_f32).unwrap_or(0.0);
            let y = args.get("y").and_then(Json::as_f32).unwrap_or(0.0);
            let z = args.get("z").and_then(Json::as_f32).unwrap_or(0.0);
            let mut spec_obj = Json::obj([
                ("name", npc_name.into()),
                ("role", preset_id.into()),
                ("source_mode", "scratch_glb".into()),
                ("spawn_pos", Json::Array(vec![(x as f64).into(), (y as f64).into(), (z as f64).into()])),
                ("add_patrol", Json::Bool(true)),
                ("add_trigger", Json::Bool(true)),
            ]);
            let beh = rel_str("behavior");
            if !beh.is_empty() {
                spec_obj.set("behavior", beh.into());
            }
            let dlg = rel_str("dialogue");
            if !dlg.is_empty() {
                spec_obj.set("dialogue", dlg.into());
            }
            let spec = match parse_npc_spec(&spec_obj.to_compact_string()) {
                Ok(s) => s,
                Err(e) => return (false, e, None),
            };
            let scene_rel = resolve_scene_rel(&root);
            let scene_abs = root.join(&scene_rel);
            let mut sc = ws.scene.clone().or_else(|| {
                fs::read_to_string(&scene_abs).ok().and_then(|t| Scene::parse(&t).ok())
            }).unwrap_or_else(|| Scene::new("Level"));
            match npc::create_and_spawn_npc(&root, &mut sc, &spec) {
                Ok(res) => {
                    if let Some(parent) = scene_abs.parent() {
                        let _ = fs::create_dir_all(parent);
                    }
                    let scene_text = format!("{}\n", sc.to_pretty_string());
                    let _ = fs::write(&scene_abs, &scene_text);
                    ws.scene = Some(sc);
                    ws.scene_cache = None;
                    ws.preview_cache = None;
                    (true, res.to_json().to_compact_string(), Some((scene_rel, "npc".to_string())))
                }
                Err(e) => (false, e, None),
            }
        }
        "run_playtest" => {
            let ticks = args.get("sim_ticks").and_then(Json::as_usize).unwrap_or(120).clamp(10, 600);
            let scene_rel = resolve_scene_rel(&root);
            let scene_abs = root.join(&scene_rel);
            let sc = ws.scene.clone().or_else(|| {
                fs::read_to_string(&scene_abs).ok().and_then(|t| Scene::parse(&t).ok())
            }).unwrap_or_else(|| Scene::new("Level"));
            let triggers = playtest::load_project_triggers(&root);
            let samples: Vec<f32> = ws.frame_history.iter().copied().collect();
            let report = playtest::run_playtest(&sc, triggers.as_ref(), &samples, ticks);
            (true, report.to_json().to_compact_string(), None)
        }
        "get_profiler" => {
            let (_, _, snap) = build_autotune_inputs(ws, &root);
            (
                true,
                Json::obj([
                    ("avg_ms", Json::number(snap.avg_ms as f64)),
                    ("p95_ms", Json::number(snap.p95_ms as f64)),
                    ("ema_ms", Json::number(snap.ema_ms as f64)),
                    ("render_scale", Json::number(snap.render_scale as f64)),
                    ("auto_scale", Json::number(snap.auto_scale as f64)),
                    ("dynamic_res", Json::Bool(snap.dynamic_res)),
                    ("draw_calls", Json::number(snap.draw_calls as f64)),
                    ("instanced_entities", Json::number(snap.instanced_entities as f64)),
                    ("triangles", Json::number(snap.triangles as f64)),
                    ("rss_mb", Json::number(snap.rss_mb)),
                    ("total_ram_mb", Json::number(snap.total_ram_mb)),
                    ("quality", snap.quality.label().into()),
                    ("shadows_enabled", Json::Bool(snap.shadows_enabled)),
                    ("shadow_samples", Json::number(snap.shadow_samples as f64)),
                ])
                .to_compact_string(),
                None,
            )
        }
        "run_auto_tuner" => {
            let apply = args.get("apply").and_then(Json::as_bool).unwrap_or(false) && auto_apply;
            let fps = args.get("target_fps").and_then(Json::as_f32).unwrap_or(60.0);
            let (mut sc, scene_rel, snap) = build_autotune_inputs(ws, &root);
            let report = auto_tuner::analyze(&sc, &snap, fps);
            if !apply {
                return (true, report.to_json().to_compact_string(), None);
            }
            let mut ts = auto_tuner::TunerState {
                quality: ws.studio.quality,
                dynamic_res: ws.dynamic_res_enabled,
                auto_scale: ws.studio.auto_scale,
                shadows_enabled: ws.studio.shadows,
                shadow_samples: ws.studio.light.shadow_samples,
                reflections_enabled: ws.studio.reflections,
                clouds_enabled: ws.studio.clouds,
                bloom: ws.studio.bloom,
            };
            match auto_tuner::apply_action("all", &mut sc, &mut ts, &report) {
                Ok((msg, mutated)) => {
                    if ts.quality != ws.studio.quality {
                        ws.studio.set_quality(ts.quality);
                    }
                    ws.dynamic_res_enabled = ts.dynamic_res;
                    ws.studio.auto_scale = ts.auto_scale;
                    ws.studio.shadows = ts.shadows_enabled;
                    ws.studio.light.shadow_samples = ts.shadow_samples;
                    ws.studio.reflections = ts.reflections_enabled;
                    ws.studio.clouds = ts.clouds_enabled;
                    ws.studio.bloom = ts.bloom;
                    ws.preview_cache = None;
                    let touched = if mutated {
                        let scene_abs = root.join(&scene_rel);
                        let _ = fs::write(&scene_abs, format!("{}\n", sc.to_pretty_string()));
                        ws.scene = Some(sc);
                        ws.scene_cache = None;
                        Some((scene_rel, "tune".to_string()))
                    } else {
                        None
                    };
                    (true, Json::obj([("message", msg.into()), ("report", report.to_json())]).to_compact_string(), touched)
                }
                Err(e) => (false, e, None),
            }
        }
        "run_mcp_tool" => {
            let tool_name = rel_str("name");
            let raw_args = rel_str("arguments_json");
            let parsed = if raw_args.is_empty() {
                Json::object()
            } else {
                Json::parse(&raw_args).unwrap_or_else(|_| Json::object())
            };
            let out = ws.mcp.call_tool(&tool_name, &parsed);
            (out.ok, out.payload.to_compact_string(), None)
        }
        _ => (false, format!("unknown tool '{name}'"), None),
    }
}

/// Runs one complete agent loop for a single task (used by subagents).
/// `ws` is already locked by the caller; HTTP calls happen with the lock held
/// only around tool execution in the top-level chat command — here the caller
/// passes its locked workspace, so tool calls reuse the same lock.
fn run_agent_loop(
    ws: &mut Workspace,
    ctx: &AgentCtx,
    task: &str,
    auto_apply: bool,
    root: &std::path::Path,
) -> Result<(String, Vec<String>), String> {
    let url = format!("{}/chat/completions", ai_agent::normalize_base_url(&ctx.base_url));
    let preset = ai_agent::Effort::parse(&ctx.effort);
    let temp = preset.temperature(0.2);
    let scene_path = resolve_scene_rel(root);
    let proj_name = root
        .file_name()
        .map(|n| n.to_string_lossy().to_string())
        .unwrap_or_else(|| "game".to_string());
    let sys = format!(
        "{}\nYou are a subagent (depth {}). Work autonomously with your tools, then reply with a concise summary of what you found or changed. Do not ask the user questions.",
        ai_agent::default_system_prompt(&proj_name, &scene_path),
        ctx.depth
    );
    let mut api_messages: Vec<Json> = vec![
        Json::obj([("role", "system".into()), ("content", sys.into())]),
        Json::obj([("role", "user".into()), ("content", task.to_string().into())]),
    ];
    let mut touched: Vec<String> = Vec::new();
    let mut final_text = String::new();
    for _round in 0..preset.max_rounds() {
        let req_body = ai_agent::build_chat_request_effort(&ctx.model, &api_messages, temp, true, &ctx.effort)
            .to_compact_string();
        let raw = curl_http_json(&url, &ctx.api_key, Some(&req_body), 90)?;
        let reply = ai_agent::parse_chat_response(&raw)?;
        if reply.tool_calls.is_empty() {
            final_text = reply.content;
            break;
        }
        let assistant_tool_calls = Json::Array(
            reply
                .tool_calls
                .iter()
                .map(|tc| {
                    Json::obj([
                        ("id", tc.id.clone().into()),
                        ("type", "function".into()),
                        (
                            "function",
                            Json::obj([
                                ("name", tc.name.clone().into()),
                                ("arguments", tc.arguments_raw.clone().into()),
                            ]),
                        ),
                    ])
                })
                .collect(),
        );
        api_messages.push(Json::obj([
            ("role", "assistant".into()),
            (
                "content",
                if reply.content.is_empty() { Json::Null } else { reply.content.clone().into() },
            ),
            ("tool_calls", assistant_tool_calls),
        ]));
        for tc in &reply.tool_calls {
            let args = tc.parsed_args();
            let (ok, result_text, touched_one) =
                execute_agent_tool_ctx(ws, &tc.name, &args, auto_apply, Some(ctx));
            if let Some((path, _action)) = touched_one {
                if !touched.contains(&path) {
                    touched.push(path);
                }
            }
            api_messages.push(Json::obj([
                ("role", "tool".into()),
                ("tool_call_id", tc.id.clone().into()),
                ("content", result_text.into()),
            ]));
            let _ = ok;
        }
        final_text = reply.content;
    }
    if final_text.trim().is_empty() {
        final_text = format!(
            "Subagent finished. Touched files: {}",
            if touched.is_empty() { "(none)".to_string() } else { touched.join(", ") }
        );
    }
    Ok((final_text, touched))
}

#[tauri::command]
fn ai_agent_models(base_url: String, api_key: String) -> Result<String, String> {
    let url = format!("{}/models", ai_agent::normalize_base_url(&base_url));
    let raw = curl_http_json(&url, &api_key, None, 25)?;
    let models = ai_agent::parse_models_response(&raw)?;
    Ok(Json::obj([
        ("base_url", ai_agent::normalize_base_url(&base_url).into()),
        ("models", Json::Array(models.into_iter().map(Json::from).collect())),
    ])
    .to_compact_string())
}

#[tauri::command]
fn ai_agent_chat(
    state: Editor,
    base_url: String,
    api_key: String,
    model: String,
    system_prompt: String,
    messages_json: String,
    temperature: Option<f32>,
    auto_apply: Option<bool>,
    effort: Option<String>,
) -> Result<String, String> {
    let model = model.trim().to_string();
    if model.is_empty() {
        return Err("Enter a model name (for example gpt-4o-mini or qwen2.5-coder).".to_string());
    }
    let url = format!("{}/chat/completions", ai_agent::normalize_base_url(&base_url));
    let apply_edits = auto_apply.unwrap_or(true);
    let temp = temperature.unwrap_or(0.2);
    let effort_str = effort.unwrap_or_default();
    let preset = ai_agent::Effort::parse(&effort_str);
    let agent_ctx = AgentCtx {
        base_url: base_url.clone(),
        api_key: api_key.clone(),
        model: model.clone(),
        effort: effort_str.clone(),
        depth: 0,
    };

    let parsed_history = Json::parse(&messages_json)
        .map_err(|e| format!("invalid messages_json: {e}"))?;
    let mut conversation: Vec<Json> = parsed_history
        .as_array()
        .map(|items| items.to_vec())
        .unwrap_or_default();

    let (proj_name, scene_path) = {
        let ws = state.lock().unwrap();
        let root = ws.project.root();
        let name = root
            .file_name()
            .map(|n| n.to_string_lossy().to_string())
            .unwrap_or_else(|| "game".to_string());
        (name, resolve_scene_rel(root))
    };
    let sys = if system_prompt.trim().is_empty() {
        ai_agent::default_system_prompt(&proj_name, &scene_path)
    } else {
        system_prompt.trim().to_string()
    };

    let mut api_messages: Vec<Json> = Vec::with_capacity(conversation.len() + 2);
    api_messages.push(Json::obj([("role", "system".into()), ("content", sys.into())]));
    for m in &conversation {
        let role = m.get("role").and_then(Json::as_str).unwrap_or("user");
        let content = m.get("content").and_then(Json::as_str).unwrap_or("");
        if matches!(role, "user" | "assistant") && !content.is_empty() {
            api_messages.push(Json::obj([("role", role.into()), ("content", content.into())]));
        }
    }

    let mut tool_events: Vec<Json> = Vec::new();
    let mut touched_files: Vec<Json> = Vec::new();
    let mut seen_touched: HashSet<String> = HashSet::new();
    let mut final_text = String::new();
    let mut final_model = model.clone();
    let mut final_reason = "stop".to_string();
    let mut rounds = 0usize;

    for round in 0..preset.max_rounds() {
        rounds = round + 1;
        let req_body = ai_agent::build_chat_request_effort(&model, &api_messages, temp, true, &effort_str).to_compact_string();
        let raw = curl_http_json(&url, &api_key, Some(&req_body), 90)?;
        let reply = ai_agent::parse_chat_response(&raw)?;
        if !reply.model.is_empty() {
            final_model = reply.model.clone();
        }
        final_reason = reply.finish_reason.clone();
        if reply.tool_calls.is_empty() {
            final_text = reply.content;
            break;
        }

        let assistant_tool_calls = Json::Array(
            reply
                .tool_calls
                .iter()
                .map(|tc| {
                    Json::obj([
                        ("id", tc.id.clone().into()),
                        ("type", "function".into()),
                        (
                            "function",
                            Json::obj([
                                ("name", tc.name.clone().into()),
                                ("arguments", tc.arguments_raw.clone().into()),
                            ]),
                        ),
                    ])
                })
                .collect(),
        );
        api_messages.push(Json::obj([
            ("role", "assistant".into()),
            ("content", if reply.content.is_empty() { Json::Null } else { reply.content.clone().into() }),
            ("tool_calls", assistant_tool_calls),
        ]));

        for tc in &reply.tool_calls {
            let args = tc.parsed_args();
            let (ok, result_text, touched) = {
                let mut ws = state.lock().unwrap();
                execute_agent_tool_ctx(&mut ws, &tc.name, &args, apply_edits, Some(&agent_ctx))
            };
            let preview: String = result_text.chars().take(280).collect();
            tool_events.push(Json::obj([
                ("name", tc.name.clone().into()),
                ("args", tc.arguments_raw.chars().take(220).collect::<String>().into()),
                ("ok", Json::Bool(ok)),
                ("preview", preview.into()),
            ]));
            if let Some((path, action)) = touched {
                if seen_touched.insert(path.clone()) {
                    touched_files.push(Json::obj([
                        ("path", path.into()),
                        ("action", action.into()),
                    ]));
                }
            }
            api_messages.push(Json::obj([
                ("role", "tool".into()),
                ("tool_call_id", tc.id.clone().into()),
                ("content", result_text.into()),
            ]));
        }
        final_text = reply.content;
    }

    conversation.push(Json::obj([("role", "assistant".into()), ("content", final_text.clone().into())]));
    Ok(Json::obj([
        ("reply", final_text.into()),
        ("messages", Json::Array(conversation)),
        ("tool_events", Json::Array(tool_events)),
        ("touched_files", Json::Array(touched_files)),
        ("model", final_model.into()),
        ("rounds", (rounds as f64).into()),
        ("finish_reason", final_reason.into()),
    ])
    .to_compact_string())
}

pub fn launch(workspace_project: Project, cli: Option<PathBuf>, light: bool) -> Result<(), String> {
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
        studio_rendering: false,
        scene_cache: None,
        preview_cache: None,
        hot_reload: HotReloadTracker::new(),
        frame_history: VecDeque::with_capacity(60),
        last_scene_ms: 0.0,
        last_scene_tris: 0,
        last_render_scale: 1.0,
        dynamic_res_enabled: true,
    };
    tauri::Builder::default()
        .manage(Mutex::new(ws))
        .invoke_handler(tauri::generate_handler![
            project,
            refresh_project,
            open_project_dialog,
            open_file,
            create_file,
            create_folder,
            rename_entry,
            delete_entry,
            reveal_path,
            search_in_files,
            format_json,
            reload_scene,
            save_file,
            save_viewport_png,
            render_image,
            new_scene,
            highlight,
            edit_scene,
            viewport_frame,
            viewport_render,
            viewport_pick,
            export_executable,
            export_systems,
            check_toolchain,
            install_toolchain,
            task,
            poll,
            mcp,
            studio,
            create_source,
            create_game_setup,
            set_graphics,
            edit_node,
            apply_material_preset,
            set_live_game_knob,
            save_world_to_game,
            build_game,
            select_model,
            create_model,
            import_model,
            game_input,
            studio_frame,
            hot_reload_poll,
            profiler_snapshot,
            set_dynamic_res,
            prefabs_list,
            prefab_spawn,
            trigger_graph_load,
            trigger_graph_save,
            trigger_graph_test,
            npcs_presets,
            npc_list_glbs,
            npc_inspect_glb,
            npc_create_and_spawn,
            playtest_run,
            playtest_auto_fix,
            autotune_analyze,
            autotune_apply,
            ai_agent_models,
            ai_agent_chat,
            dialogue_load,
            dialogue_list_sounds,
            dialogue_save,
            dialogue_compile_triggers,
            dialogue_apply_to_npc,
            cutscene_load,
            cutscene_save,
            cutscene_sample,
            weather_load,
            weather_save,
            weather_sample,
            weather_presets,
            worldgen_load,
            worldgen_save,
            worldgen_generate,
            worldgen_apply_scene,
            tracker_load,
            tracker_save,
            tracker_hud,
            language_load,
            language_save,
            language_set,
            language_subtitle,
            input_load,
            input_save,
            input_resolve,
            combat_load,
            combat_save,
            combat_simulate,
            inventory_load,
            inventory_save,
            inventory_shop_shelf,
            inventory_craft_check,
            music_load,
            music_save,
            music_resolve,
            destructibles_load,
            destructibles_save,
            destructibles_simulate_break,
            destructibles_drive_preview,
            progression_load,
            progression_save,
            progression_evaluate,
            progression_slot_browser,
            plugins_load,
            plugins_save,
            plugins_simulate,
            plugins_scan,
            shadergraph_load,
            shadergraph_save,
            shadergraph_compile,
            shadergraph_preview,
            shadergraph_list
            ,
            speech_voices,
            speech_generate,
            speech_list,
            speech_local_status,
            speech_local_generate,
            streaming_status,
            streaming_save_manifest,
            streaming_split,
            debugger_start,
            debugger_step,
            debugger_continue,
            debugger_set_breakpoints,
            debugger_set_variable,
            debugger_state,
            debugger_load_config,
            debugger_save_config,
            debugger_combat_snapshot,
            pets_presets,
            pets_load_config,
            pets_save_config,
            pets_simulate,
            pet_spawn,
            traffic_presets,
            traffic_load_config,
            traffic_save_config,
            traffic_simulate,
            traffic_apply_scene,
            characters_presets,
            characters_load_config,
            characters_save_config,
            characters_simulate,
            character_apply_scene
        ])
        .run(tauri::generate_context!())
        .map_err(|e| e.to_string())
}
// ---------------------------------------------------------------------------
// Director pane: cutscenes, weather/day-night, procedural worldgen,
// quest tracker/minimap, subtitles/languages, gamepad/touch controls.
// ---------------------------------------------------------------------------

fn director_save(state: &Editor, path: &str, pretty: &str, label: &str) -> Result<String, String> {
    let clean = clean_relative_path(path)?;
    let ws = state.lock().unwrap();
    let dest = ws.project.root().join(&clean);
    if let Some(parent) = dest.parent() {
        fs::create_dir_all(parent).map_err(|e| e.to_string())?;
    }
    let canonical_parent = dest
        .parent()
        .ok_or_else(|| format!("Invalid {label} path"))?
        .canonicalize()
        .map_err(|e| e.to_string())?;
    if !canonical_parent.starts_with(ws.project.root()) {
        return Err(format!("{label} path escapes project folder"));
    }
    fs::write(&dest, pretty).map_err(|e| e.to_string())?;
    Ok(clean.to_string_lossy().replace('\\', "/"))
}

fn director_load_file(state: &Editor, rel: &str) -> Option<String> {
    let ws = state.lock().unwrap();
    let file = ws.path(rel).ok()?;
    fs::read_to_string(file).ok()
}

#[tauri::command]
fn cutscene_load(state: Editor, path: Option<String>, preset: Option<String>) -> Result<String, String> {
    if let Some(name) = preset.filter(|s| !s.is_empty()) {
        return Ok(Cutscene::preset(&name).to_json().to_pretty_string());
    }
    let rel = path.unwrap_or_else(|| "logic/cutscene.json".into());
    if let Some(text) = director_load_file(&state, &rel) {
        let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
        let cs = Cutscene::from_json(&parsed)?;
        return Ok(cs.to_json().to_pretty_string());
    }
    Ok(Cutscene::preset("intro").to_json().to_pretty_string())
}

#[tauri::command]
fn cutscene_save(state: Editor, path: String, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let cs = Cutscene::from_json(&parsed)?;
    let pretty = format!("{}\n", cs.to_json().to_pretty_string());
    director_save(&state, &path, &pretty, "Cutscene")
}

#[tauri::command]
fn cutscene_sample(json_text: String, time: f64) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let cs = Cutscene::from_json(&parsed)?;
    Ok(cs.sample_json(time as f32).to_compact_string())
}

#[tauri::command]
fn weather_load(state: Editor, path: Option<String>, preset: Option<String>) -> Result<String, String> {
    if let Some(name) = preset.filter(|s| !s.is_empty()) {
        return Ok(Weather::preset(&name).to_json().to_pretty_string());
    }
    let rel = path.unwrap_or_else(|| "logic/weather.json".into());
    if let Some(text) = director_load_file(&state, &rel) {
        let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
        let w = Weather::from_json(&parsed)?;
        return Ok(w.to_json().to_pretty_string());
    }
    Ok(Weather::preset("clear_day").to_json().to_pretty_string())
}

#[tauri::command]
fn weather_save(state: Editor, path: String, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let w = Weather::from_json(&parsed)?;
    let pretty = format!("{}\n", w.to_json().to_pretty_string());
    director_save(&state, &path, &pretty, "Weather")
}

#[tauri::command]
fn weather_sample(json_text: String, hour: f64) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let w = Weather::from_json(&parsed)?;
    Ok(w.sample_json(hour as f32).to_compact_string())
}

#[tauri::command]
fn weather_presets() -> String {
    Json::obj([(
        "presets",
        Json::Array(Weather::preset_names().into_iter().map(Json::from).collect()),
    )])
    .to_compact_string()
}

#[tauri::command]
fn worldgen_load(state: Editor, path: Option<String>, kind: Option<String>) -> Result<String, String> {
    if let Some(k) = kind.filter(|s| !s.is_empty()) {
        return Ok(WorldGenSpec::preset(&k).to_json().to_pretty_string());
    }
    let rel = path.unwrap_or_else(|| "logic/worldgen.json".into());
    if let Some(text) = director_load_file(&state, &rel) {
        let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
        let w = WorldGenSpec::from_json(&parsed)?;
        return Ok(w.to_json().to_pretty_string());
    }
    Ok(WorldGenSpec::preset("village").to_json().to_pretty_string())
}

#[tauri::command]
fn worldgen_save(state: Editor, path: String, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let w = WorldGenSpec::from_json(&parsed)?;
    let pretty = format!("{}\n", w.to_json().to_pretty_string());
    director_save(&state, &path, &pretty, "Worldgen")
}

#[tauri::command]
fn worldgen_generate(json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let mut w = WorldGenSpec::from_json(&parsed)?;
    let issues = w.validate();
    w.generate();
    Ok(Json::obj([
        ("spec", w.to_json()),
        ("issues", Json::Array(issues.into_iter().map(Json::from).collect())),
    ])
    .to_compact_string())
}

#[tauri::command]
fn worldgen_apply_scene(state: Editor, json_text: String, scene_path: Option<String>) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let w = WorldGenSpec::from_json(&parsed)?;
    let issues = w.validate();
    if w.has_errors() {
        return Err(format!("Worldgen spec has errors: {}", issues.join("; ")));
    }
    let mut ws = state.lock().unwrap();
    let root = ws.project.root().to_path_buf();
    let rel = match scene_path.filter(|s| !s.trim().is_empty()) {
        Some(p) => clean_relative_path(&p)?.to_string_lossy().replace('\\', "/"),
        None => resolve_scene_rel(&root),
    };
    let dest = root.join(&rel);
    if let Some(parent) = dest.parent() {
        fs::create_dir_all(parent).map_err(|e| e.to_string())?;
    }
    let scene = w.to_scene();
    scene.save_atomic(&dest).map_err(|e| e.to_string())?;
    let entities = scene.entities.len();
    let scene_text = scene.to_pretty_string();
    ws.scene = Some(scene);
    ws.scene_cache = None;
    ws.preview_cache = None;
    Ok(Json::obj([
        ("scene_path", rel.into()),
        ("scene_text", scene_text.into()),
        ("entities", (entities as f64).into()),
        ("issues", Json::Array(issues.into_iter().map(Json::from).collect())),
        ("message", "Generated world applied to scene".into()),
    ])
    .to_compact_string())
}

#[tauri::command]
fn tracker_load(state: Editor, path: Option<String>, preset: Option<String>) -> Result<String, String> {
    if let Some(name) = preset.filter(|s| !s.is_empty()) {
        return Ok(TrackerConfig::preset(&name).to_json().to_pretty_string());
    }
    let rel = path.unwrap_or_else(|| "logic/tracker.json".into());
    if let Some(text) = director_load_file(&state, &rel) {
        let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
        let t = TrackerConfig::from_json(&parsed)?;
        return Ok(t.to_json().to_pretty_string());
    }
    Ok(TrackerConfig::preset("full").to_json().to_pretty_string())
}

#[tauri::command]
fn tracker_save(state: Editor, path: String, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let t = TrackerConfig::from_json(&parsed)?;
    let pretty = format!("{}\n", t.to_json().to_pretty_string());
    director_save(&state, &path, &pretty, "Tracker")
}

#[tauri::command]
fn tracker_hud(json_text: String, flags_json: String, player_x: f64, player_z: f64) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let t = TrackerConfig::from_json(&parsed)?;
    let mut flags: HashMap<String, String> = HashMap::new();
    if !flags_json.trim().is_empty() {
        if let Ok(Json::Object(entries)) = Json::parse(&flags_json) {
            for (k, v) in entries {
                flags.insert(k, v.to_display_string());
            }
        }
    }
    Ok(t.hud_state(&flags, [player_x as f32, 0.0, player_z as f32]).to_compact_string())
}

#[tauri::command]
fn language_load(state: Editor, path: Option<String>) -> Result<String, String> {
    let rel = path.unwrap_or_else(|| "assets/lang/language.json".into());
    if let Some(text) = director_load_file(&state, &rel) {
        let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
        let sys = LanguageSystem::from_json(&parsed)?;
        return Ok(sys.to_json().to_pretty_string());
    }
    Ok(LanguageSystem::preset().to_json().to_pretty_string())
}

#[tauri::command]
fn language_save(state: Editor, path: String, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let sys = LanguageSystem::from_json(&parsed)?;
    let pretty = format!("{}\n", sys.to_json().to_pretty_string());
    director_save(&state, &path, &pretty, "Language")
}

#[tauri::command]
fn language_set(json_text: String, code: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let mut sys = LanguageSystem::from_json(&parsed)?;
    let ok = sys.set_language(&code);
    Ok(Json::obj([("ok", ok.into()), ("system", sys.to_json())]).to_compact_string())
}

#[tauri::command]
fn language_subtitle(json_text: String, key: String, fallback_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let sys = LanguageSystem::from_json(&parsed)?;
    Ok(Json::obj([("subtitle", sys.subtitle_for(&key, &fallback_text).unwrap_or(Json::Null))]).to_compact_string())
}

#[tauri::command]
fn input_load(state: Editor, path: Option<String>) -> Result<String, String> {
    let rel = path.unwrap_or_else(|| "logic/controls.json".into());
    if let Some(text) = director_load_file(&state, &rel) {
        let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
        let m = InputMap::from_json(&parsed)?;
        return Ok(m.to_json().to_pretty_string());
    }
    Ok(InputMap::preset().to_json().to_pretty_string())
}

#[tauri::command]
fn input_save(state: Editor, path: String, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let m = InputMap::from_json(&parsed)?;
    let pretty = format!("{}\n", m.to_json().to_pretty_string());
    director_save(&state, &path, &pretty, "Controls")
}

#[tauri::command]
fn input_resolve(json_text: String, device: String, control: String, axis_value: f64) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let m = InputMap::from_json(&parsed)?;
    let action = m.resolve(&device, &control, axis_value as f32);
    Ok(Json::obj([
        ("action", action.map(Json::from).unwrap_or(Json::Null)),
        ("touch_controls", Json::Array(m.touch_controls())),
    ])
    .to_compact_string())
}

// ---------------------------------------------------------------------------
// Game Systems pane: combat/bosses, inventory/shops/crafting, adaptive
// music, destructible props & vehicles, achievements/profiles/save slots.
// ---------------------------------------------------------------------------
fn flags_from_json(text: &str) -> Result<HashMap<String, String>, String> {
    let parsed = Json::parse(text).map_err(|e| e.to_string())?;
    let mut out = HashMap::new();
    if let Some(obj) = parsed.as_object() {
        for (k, v) in obj {
            out.insert(k.clone(), v.to_display_string());
        }
    }
    Ok(out)
}
fn counts_from_json(text: &str) -> Result<HashMap<String, f64>, String> {
    let parsed = Json::parse(text).map_err(|e| e.to_string())?;
    let mut out = HashMap::new();
    if let Some(obj) = parsed.as_object() {
        for (k, v) in obj {
            if let Some(n) = v.as_f64() {
                out.insert(k.clone(), n);
            }
        }
    }
    Ok(out)
}
#[tauri::command]
fn combat_load(state: Editor, path: Option<String>, preset: Option<String>) -> Result<String, String> {
    if let Some(name) = preset.filter(|s| !s.is_empty()) {
        return Ok(CombatConfig::preset(&name).to_json().to_pretty_string());
    }
    let rel = path.unwrap_or_else(|| "logic/combat.json".into());
    if let Some(text) = director_load_file(&state, &rel) {
        let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
        let c = CombatConfig::from_json(&parsed)?;
        return Ok(c.to_json().to_pretty_string());
    }
    Ok(CombatConfig::preset("boss").to_json().to_pretty_string())
}
#[tauri::command]
fn combat_save(state: Editor, path: String, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let c = CombatConfig::from_json(&parsed)?;
    let pretty = format!("{}\n", c.to_json().to_pretty_string());
    director_save(&state, &path, &pretty, "Combat")
}
#[tauri::command]
fn combat_simulate(json_text: String, fighter_id: String, hp_fraction: f64, flags_json: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let c = CombatConfig::from_json(&parsed)?;
    let flags = flags_from_json(&flags_json)?;
    Ok(c.simulate(&fighter_id, hp_fraction as f32, &flags).to_compact_string())
}
#[tauri::command]
fn inventory_load(state: Editor, path: Option<String>, preset: Option<String>) -> Result<String, String> {
    if let Some(name) = preset.filter(|s| !s.is_empty()) {
        return Ok(InventoryConfig::preset(&name).to_json().to_pretty_string());
    }
    let rel = path.unwrap_or_else(|| "logic/inventory.json".into());
    if let Some(text) = director_load_file(&state, &rel) {
        let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
        let c = InventoryConfig::from_json(&parsed)?;
        return Ok(c.to_json().to_pretty_string());
    }
    Ok(InventoryConfig::preset("default").to_json().to_pretty_string())
}
#[tauri::command]
fn inventory_save(state: Editor, path: String, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let c = InventoryConfig::from_json(&parsed)?;
    let pretty = format!("{}\n", c.to_json().to_pretty_string());
    director_save(&state, &path, &pretty, "Inventory")
}
#[tauri::command]
fn inventory_shop_shelf(json_text: String, shop_id: String, flags_json: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let c = InventoryConfig::from_json(&parsed)?;
    let flags = flags_from_json(&flags_json)?;
    Ok(c.shop_shelf(&shop_id, &flags).to_compact_string())
}
#[tauri::command]
fn inventory_craft_check(json_text: String, recipe_id: String, inventory_json: String, flags_json: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let c = InventoryConfig::from_json(&parsed)?;
    let inv = counts_from_json(&inventory_json)?;
    let flags = flags_from_json(&flags_json)?;
    Ok(c.craft_check(&recipe_id, &inv, &flags).to_compact_string())
}
#[tauri::command]
fn music_load(state: Editor, path: Option<String>, preset: Option<String>) -> Result<String, String> {
    if let Some(name) = preset.filter(|s| !s.is_empty()) {
        return Ok(MusicConfig::preset(&name).to_json().to_pretty_string());
    }
    let rel = path.unwrap_or_else(|| "logic/music.json".into());
    if let Some(text) = director_load_file(&state, &rel) {
        let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
        let c = MusicConfig::from_json(&parsed)?;
        return Ok(c.to_json().to_pretty_string());
    }
    Ok(MusicConfig::preset("default").to_json().to_pretty_string())
}
#[tauri::command]
fn music_save(state: Editor, path: String, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let c = MusicConfig::from_json(&parsed)?;
    let pretty = format!("{}\n", c.to_json().to_pretty_string());
    director_save(&state, &path, &pretty, "Music")
}
#[tauri::command]
fn music_resolve(json_text: String, music_state: String, scene: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let c = MusicConfig::from_json(&parsed)?;
    Ok(c.resolve(&music_state, &scene).to_compact_string())
}
#[tauri::command]
fn destructibles_load(state: Editor, path: Option<String>, preset: Option<String>) -> Result<String, String> {
    if let Some(name) = preset.filter(|s| !s.is_empty()) {
        return Ok(DestructiblesConfig::preset(&name).to_json().to_pretty_string());
    }
    let rel = path.unwrap_or_else(|| "logic/destructibles.json".into());
    if let Some(text) = director_load_file(&state, &rel) {
        let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
        let c = DestructiblesConfig::from_json(&parsed)?;
        return Ok(c.to_json().to_pretty_string());
    }
    Ok(DestructiblesConfig::preset("default").to_json().to_pretty_string())
}
#[tauri::command]
fn destructibles_save(state: Editor, path: String, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let c = DestructiblesConfig::from_json(&parsed)?;
    let pretty = format!("{}\n", c.to_json().to_pretty_string());
    director_save(&state, &path, &pretty, "Destructibles")
}
#[tauri::command]
fn destructibles_simulate_break(json_text: String, prop_id: String, damage: f64) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let c = DestructiblesConfig::from_json(&parsed)?;
    Ok(c.simulate_break(&prop_id, damage).to_compact_string())
}
#[tauri::command]
fn destructibles_drive_preview(json_text: String, vehicle_id: String, seconds: f64) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let c = DestructiblesConfig::from_json(&parsed)?;
    Ok(c.drive_preview(&vehicle_id, seconds).to_compact_string())
}
#[tauri::command]
fn progression_load(state: Editor, path: Option<String>, preset: Option<String>) -> Result<String, String> {
    if let Some(name) = preset.filter(|s| !s.is_empty()) {
        return Ok(ProgressionConfig::preset(&name).to_json().to_pretty_string());
    }
    let rel = path.unwrap_or_else(|| "logic/progression.json".into());
    if let Some(text) = director_load_file(&state, &rel) {
        let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
        let c = ProgressionConfig::from_json(&parsed)?;
        return Ok(c.to_json().to_pretty_string());
    }
    Ok(ProgressionConfig::preset("default").to_json().to_pretty_string())
}
#[tauri::command]
fn progression_save(state: Editor, path: String, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let c = ProgressionConfig::from_json(&parsed)?;
    let pretty = format!("{}\n", c.to_json().to_pretty_string());
    director_save(&state, &path, &pretty, "Progression")
}
#[tauri::command]
fn progression_evaluate(json_text: String, flags_json: String, active_quests_json: String, already_json: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let c = ProgressionConfig::from_json(&parsed)?;
    let flags = flags_from_json(&flags_json)?;
    let parse_set = |t: &str| -> Result<HashSet<String>, String> {
        let p = Json::parse(t).map_err(|e| e.to_string())?;
        let mut set = HashSet::new();
        if let Some(items) = p.as_array() {
            for it in items {
                if let Some(v) = it.as_str() {
                    set.insert(v.to_string());
                }
            }
        }
        Ok(set)
    };
    let quests = parse_set(&active_quests_json)?;
    let already = parse_set(&already_json)?;
    Ok(c.evaluate(&flags, &quests, &already).to_compact_string())
}
#[tauri::command]
fn progression_slot_browser(json_text: String, profile_id: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let c = ProgressionConfig::from_json(&parsed)?;
    Ok(c.slot_browser(&profile_id).to_compact_string())
}
// ---------------------------------------------------------------------------
// Plugins pane: native C++ plugin DLLs (plugins/ folder + logic/plugins.json)
// ---------------------------------------------------------------------------
#[tauri::command]
fn plugins_load(state: Editor, path: Option<String>, preset: Option<String>) -> Result<String, String> {
    if let Some(name) = preset.filter(|s| !s.is_empty()) {
        return Ok(PluginsConfig::preset(&name).to_json().to_pretty_string());
    }
    let rel = path.unwrap_or_else(|| "logic/plugins.json".into());
    if let Some(text) = director_load_file(&state, &rel) {
        let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
        let c = PluginsConfig::from_json(&parsed)?;
        return Ok(c.to_json().to_pretty_string());
    }
    Ok(PluginsConfig::preset("examples").to_json().to_pretty_string())
}
#[tauri::command]
fn plugins_save(state: Editor, path: String, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let c = PluginsConfig::from_json(&parsed)?;
    let pretty = format!("{}\n", c.to_json().to_pretty_string());
    director_save(&state, &path, &pretty, "Plugins")
}
#[tauri::command]
fn plugins_simulate(json_text: String, frame_json: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let c = PluginsConfig::from_json(&parsed)?;
    let frame = Json::parse(&frame_json).map_err(|e| e.to_string())?;
    Ok(c.simulate(&frame).to_compact_string())
}
/// Lists the plugin libraries actually present in the project's plugins/
/// folder (name + size), so the pane can show which configured entries have
/// a built DLL and which are still missing.
#[tauri::command]
fn plugins_scan(state: Editor) -> Result<String, String> {
    let ws = state.lock().unwrap();
    let dir = ws.project.root().join("plugins");
    let mut files = Vec::new();
    if let Ok(entries) = fs::read_dir(&dir) {
        for entry in entries.flatten() {
            let path = entry.path();
            if !path.is_file() {
                continue;
            }
            let name = entry.file_name().to_string_lossy().into_owned();
            if !neon_core::plugins::is_plugin_library_file(&name) {
                continue;
            }
            let size = fs::metadata(&path).map(|m| m.len()).unwrap_or(0);
            files.push(Json::obj([
                ("file", name.clone().into()),
                ("size", Json::number(size as f64)),
                ("path", format!("plugins/{name}").into()),
            ]));
        }
    }
    files.sort_by(|a, b| {
        let an = a.get("file").and_then(Json::as_str).unwrap_or("");
        let bn = b.get("file").and_then(Json::as_str).unwrap_or("");
        an.cmp(bn)
    });
    let count = files.len();
    Ok(Json::obj([
        ("folder", "plugins".into()),
        ("count", Json::number(count as f64)),
        ("files", Json::Array(files)),
    ])
    .to_compact_string())
}

// ---------------------------------------------------------------------------
// Shader Graph pane: visual node editor compiling to native PBR materials.
// Graphs live at logic/shaders/<id>.shadergraph.json and ship with the game.
// ---------------------------------------------------------------------------
#[tauri::command]
fn shadergraph_load(state: Editor, path: Option<String>, preset: Option<String>) -> Result<String, String> {
    if let Some(name) = preset.filter(|s| !s.is_empty()) {
        return Ok(ShaderGraph::preset(&name).to_json().to_pretty_string());
    }
    let rel = path.unwrap_or_else(|| "logic/shaders/water.shadergraph.json".into());
    if let Some(text) = director_load_file(&state, &rel) {
        let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
        let g = ShaderGraph::from_json(&parsed)?;
        return Ok(g.to_json().to_pretty_string());
    }
    Ok(ShaderGraph::preset("water").to_json().to_pretty_string())
}
#[tauri::command]
fn shadergraph_save(state: Editor, path: String, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let g = ShaderGraph::from_json(&parsed)?;
    let pretty = format!("{}\n", g.to_json().to_pretty_string());
    director_save(&state, &path, &pretty, "Shader graph")
}
fn shader_ctx(ctx_json: &str) -> Result<EvalContext, String> {
    let v = Json::parse(ctx_json).map_err(|e| e.to_string())?;
    let pos = v.get("position").and_then(Json::as_vec_n::<3>).unwrap_or([0.0, 0.0, 0.0]);
    let nrm = v.get("normal").and_then(Json::as_vec_n::<3>).unwrap_or([0.0, 1.0, 0.0]);
    let uv = v.get("uv").and_then(Json::as_vec_n::<2>).unwrap_or([0.0, 0.0]);
    let time = v.get("time").and_then(Json::as_f32).unwrap_or(0.0);
    let view = v.get("view_dir").and_then(Json::as_vec_n::<3>);
    Ok(EvalContext {
        position: [pos[0], pos[1], pos[2]],
        normal: [nrm[0], nrm[1], nrm[2]],
        uv: [uv[0], uv[1]],
        time,
        view_dir: view.map(|a| [a[0], a[1], a[2]]),
    })
}
/// Compiles the graph at one sample point: native PBR values + validation
/// issues, so the pane can show the live preview and problems together.
#[tauri::command]
fn shadergraph_compile(json_text: String, ctx_json: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let g = ShaderGraph::from_json(&parsed)?;
    let ctx = shader_ctx(&ctx_json)?;
    let compiled = g.compiled_json(&ctx);
    let issues = g.validate();
    Ok(Json::obj([
        ("compiled", compiled),
        ("issues", Json::Array(issues.into_iter().map(Json::from).collect())),
        ("has_errors", Json::Bool(g.has_errors())),
    ])
    .to_compact_string())
}
/// Live viewport preview data: a small grid of compiled base colours over a
/// ground plane (plus emissive/roughness samples) the pane paints on a
/// canvas. Cheap: at most 32x32 graph evaluations per refresh.
#[tauri::command]
fn shadergraph_preview(json_text: String, ctx_json: String, size: Option<f64>) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let g = ShaderGraph::from_json(&parsed)?;
    let base = shader_ctx(&ctx_json)?;
    let n = size.unwrap_or(24.0).clamp(4.0, 32.0) as usize;
    let span = 6.0f32;
    let mut colors: Vec<Json> = Vec::with_capacity(n * n);
    let mut rough: Vec<Json> = Vec::with_capacity(n * n);
    let mut emis: Vec<Json> = Vec::with_capacity(n * n);
    for iy in 0..n {
        for ix in 0..n {
            let fx = ix as f32 / (n - 1).max(1) as f32;
            let fy = iy as f32 / (n - 1).max(1) as f32;
            let mut ctx = base;
            ctx.position = [fx * span, 0.0, fy * span];
            ctx.normal = [0.0, 1.0, 0.0];
            ctx.uv = [fx, fy];
            let m = g.compile(&ctx);
            colors.push(Json::Array(vec![
                Json::number(m.color[0] as f64),
                Json::number(m.color[1] as f64),
                Json::number(m.color[2] as f64),
            ]));
            rough.push(Json::number(m.roughness as f64));
            emis.push(Json::number(m.emissive as f64));
        }
    }
    Ok(Json::obj([
        ("size", Json::number(n as f64)),
        ("colors", Json::Array(colors)),
        ("roughness", Json::Array(rough)),
        ("emissive", Json::Array(emis)),
        ("issues", Json::Array(g.validate().into_iter().map(Json::from).collect())),
    ])
    .to_compact_string())
}
/// Lists saved shader graphs in logic/shaders/ (id, name, path, node count).
#[tauri::command]
fn shadergraph_list(state: Editor) -> Result<String, String> {
    let ws = state.lock().unwrap();
    let dir = ws.project.root().join("logic").join("shaders");
    let mut files = Vec::new();
    if let Ok(entries) = fs::read_dir(&dir) {
        for entry in entries.flatten() {
            let path = entry.path();
            if !path.is_file() {
                continue;
            }
            let name = entry.file_name().to_string_lossy().into_owned();
            if !name.ends_with(".shadergraph.json") {
                continue;
            }
            let (mut id, mut label, mut nodes) = (String::new(), String::new(), 0usize);
            if let Ok(text) = fs::read_to_string(&path) {
                if let Ok(parsed) = Json::parse(&text) {
                    if let Ok(g) = ShaderGraph::from_json(&parsed) {
                        id = g.id.clone();
                        label = g.name.clone();
                        nodes = g.nodes.len();
                    }
                }
            }
            files.push(Json::obj([
                ("file", name.clone().into()),
                ("id", id.into()),
                ("name", label.into()),
                ("nodes", Json::number(nodes as f64)),
                ("path", format!("logic/shaders/{name}").into()),
            ]));
        }
    }
    files.sort_by(|a, b| {
        let an = a.get("file").and_then(Json::as_str).unwrap_or("");
        let bn = b.get("file").and_then(Json::as_str).unwrap_or("");
        an.cmp(bn)
    });
    let count = files.len();
    Ok(Json::obj([
        ("folder", "logic/shaders".into()),
        ("count", Json::number(count as f64)),
        ("files", Json::Array(files)),
    ])
    .to_compact_string())
}

// ---------------------------------------------------------------------------
// Speech Creator pane: ElevenLabs text-to-speech. The user's ElevenLabs API
// key is entered in the pane and passed in per call (kept only in the IDE's
// local storage, like the AI agent key); it is never written into the
// project or the exported game. Generated audio is saved as a native MP3 in
// the project (default assets/audio/voice/<stem>.mp3) so the Dialogue
// editor can attach it to lines and the native export ships it as media.
// ---------------------------------------------------------------------------

fn speech_check_key(api_key: &str) -> Result<String, String> {
    let key = api_key.trim();
    if key.is_empty() {
        return Err(
            "Paste your ElevenLabs API key in the Speech Creator pane first (it stays only in this IDE)."
                .to_string(),
        );
    }
    Ok(key.to_string())
}

/// Runs curl with a config read from stdin. `extra_cfg` carries the request
/// lines (headers, method, body file, output file). Returns stdout.
fn run_curl_config(extra_cfg: &str, timeout_secs: u32) -> Result<String, String> {
    use std::io::Write;
    use std::process::{Command, Stdio};
    let cfg = format!(
        "max-time = {}\nconnect-timeout = 15\nsilent\nshow-error\nlocation\n{extra_cfg}",
        timeout_secs.clamp(5, 300)
    );
    let curl_bin = if cfg!(windows) { "curl.exe" } else { "curl" };
    let mut child = Command::new(curl_bin)
        .args(["-K", "-"])
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .map_err(|e| format!("failed to run {curl_bin} (is curl installed?): {e}"))?;
    if let Some(mut stdin) = child.stdin.take() {
        stdin
            .write_all(cfg.as_bytes())
            .map_err(|e| format!("failed to pass request config to curl: {e}"))?;
    }
    let output = child.wait_with_output().map_err(|e| format!("curl failed: {e}"))?;
    if !output.status.success() {
        let err = String::from_utf8_lossy(&output.stderr).trim().to_string();
        return Err(if err.is_empty() {
            format!("HTTP request failed (exit {})", output.status)
        } else {
            format!("HTTP request failed: {err}")
        });
    }
    Ok(String::from_utf8_lossy(&output.stdout).into_owned())
}

fn curl_cfg_escape(s: &str) -> String {
    s.replace('\\', "\\\\")
        .replace('"', "\\\"")
        .replace('\n', "")
        .replace('\r', "")
}

/// Fetches the user's ElevenLabs voice library (`GET /v1/voices`) so the
/// pane can offer their own voices alongside the built-in presets.
#[tauri::command]
fn speech_voices(api_key: String, base_url: Option<String>) -> Result<String, String> {
    let key = speech_check_key(&api_key)?;
    let base = base_url
        .filter(|s| !s.trim().is_empty())
        .unwrap_or_else(|| speech::ELEVENLABS_BASE_URL.to_string());
    let url = speech::voices_url(&base);
    let cfg = format!(
        "url = \"{}\"\nheader = \"xi-api-key: {}\"\nrequest = \"GET\"\n",
        curl_cfg_escape(&url),
        curl_cfg_escape(&key)
    );
    let raw = run_curl_config(&cfg, 25)?;
    let voices = speech::parse_voices_response(&raw);
    if voices.is_empty() && !raw.contains("voice_id") {
        let detail: String = raw.chars().take(300).collect();
        if !detail.trim().is_empty() {
            return Err(format!("ElevenLabs voices request failed: {detail}"));
        }
    }
    Ok(Json::obj([
        (
            "voices",
            Json::Array(
                voices
                    .iter()
                    .map(|v| {
                        Json::obj([
                            ("id", v.id.clone().into()),
                            ("name", v.name.clone().into()),
                            ("category", v.category.clone().into()),
                        ])
                    })
                    .collect(),
            ),
        ),
        ("count", Json::number(voices.len() as f64)),
    ])
    .to_compact_string())
}

/// Generates speech for one prompt line with ElevenLabs TTS and saves the
/// MP3 into the project (default `assets/audio/voice/<stem>.mp3`, or a
/// custom project-relative `out_path`). Returns the saved project-relative
/// path so the Dialogue editor can attach it to a line.
#[tauri::command]
fn speech_generate(
    state: Editor,
    api_key: String,
    base_url: Option<String>,
    voice_id: String,
    model_id: Option<String>,
    text: String,
    settings_json: Option<String>,
    file_name: Option<String>,
    out_path: Option<String>,
) -> Result<String, String> {
    let key = speech_check_key(&api_key)?;
    let voice = voice_id.trim();
    if voice.is_empty() {
        return Err("Choose a voice (or paste a voice id from your ElevenLabs library).".to_string());
    }
    let prompt = text.trim();
    if prompt.is_empty() {
        return Err("Write the line of dialogue to speak first.".to_string());
    }
    let settings = match &settings_json {
        Some(raw) if !raw.trim().is_empty() => {
            let parsed = Json::parse(raw).map_err(|e| format!("invalid voice settings: {e}"))?;
            let num = |k: &str, d: f32| {
                parsed
                    .get(k)
                    .and_then(Json::as_f64)
                    .map(|v| v as f32)
                    .unwrap_or(d)
            };
            speech::VoiceSettings {
                stability: num("stability", 0.5),
                similarity_boost: num("similarity_boost", 0.75),
                style: num("style", 0.0),
                use_speaker_boost: parsed
                    .get("use_speaker_boost")
                    .and_then(Json::as_bool)
                    .unwrap_or(true),
                speed: num("speed", 1.0),
            }
            .clamped()
        }
        _ => speech::VoiceSettings::default(),
    };
    let base = base_url
        .filter(|s| !s.trim().is_empty())
        .unwrap_or_else(|| speech::ELEVENLABS_BASE_URL.to_string());
    let url = speech::tts_url(&base, voice);
    let model = model_id.unwrap_or_default();
    let body = speech::build_tts_request(prompt, &model, &settings).to_compact_string();

    let rel = match out_path.filter(|s| !s.trim().is_empty()) {
        Some(p) => {
            let clean = clean_relative_path(&p)?;
            if !clean.to_string_lossy().to_ascii_lowercase().ends_with(".mp3") {
                return Err("Speech output path must end in .mp3".to_string());
            }
            clean
        }
        None => {
            let stem = match file_name.filter(|s| !s.trim().is_empty()) {
                Some(n) => speech::audio_file_stem(&n),
                None => speech::audio_file_stem(prompt),
            };
            PathBuf::from(format!("assets/audio/voice/{stem}.mp3"))
        }
    };

    let (dest, rel_string) = {
        let ws = state.lock().unwrap();
        let dest = ws.project.root().join(&rel);
        if let Some(parent) = dest.parent() {
            fs::create_dir_all(parent).map_err(|e| e.to_string())?;
        }
        let canonical_parent = dest
            .parent()
            .ok_or("Invalid speech output path")?
            .canonicalize()
            .map_err(|e| e.to_string())?;
        if !canonical_parent.starts_with(ws.project.root()) {
            return Err("Speech output path escapes the project folder".into());
        }
        (dest, rel.to_string_lossy().replace('\\', "/"))
    };

    let stamp = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_nanos())
        .unwrap_or(0);
    let tmp_body = std::env::temp_dir().join(format!(
        "neon_speech_{}_{}.json",
        std::process::id(),
        stamp
    ));
    fs::write(&tmp_body, &body).map_err(|e| format!("failed to write temp request body: {e}"))?;
    let cfg = format!(
        "url = \"{}\"\nheader = \"Content-Type: application/json\"\nheader = \"xi-api-key: {}\"\nrequest = \"POST\"\ndata-binary = \"@{}\"\noutput = \"{}\"\nwrite-out = \"%{{http_code}}\"\n",
        curl_cfg_escape(&url),
        curl_cfg_escape(&key),
        curl_cfg_escape(&tmp_body.to_string_lossy()),
        curl_cfg_escape(&dest.to_string_lossy())
    );
    let outcome = run_curl_config(&cfg, 180);
    let _ = fs::remove_file(&tmp_body);
    let stdout = outcome?;
    let code = stdout.trim().to_string();
    if code != "200" {
        let detail = fs::read_to_string(&dest).unwrap_or_default();
        let detail: String = detail.chars().take(400).collect();
        let _ = fs::remove_file(&dest);
        return Err(format!(
            "ElevenLabs returned HTTP {code}{}",
            if detail.is_empty() {
                String::new()
            } else {
                format!(": {detail}")
            }
        ));
    }

    let bytes = fs::metadata(&dest).map(|m| m.len()).unwrap_or(0);
    if bytes == 0 {
        return Err("ElevenLabs returned no audio data".to_string());
    }
    Ok(Json::obj([
        ("path", rel_string.clone().into()),
        ("voice_id", voice.to_string().into()),
        ("model_id", Json::from(model.trim())),
        ("bytes", Json::number(bytes as f64)),
        ("chars", Json::number(prompt.chars().count() as f64)),
    ])
    .to_compact_string())
}

/// Lists generated speech files in the project (mp3/wav/ogg/flac/m4a) so the
/// pane can show what already exists.
#[tauri::command]
fn speech_list(state: Editor) -> Result<String, String> {
    const AUDIO_EXTS: &[&str] = &["mp3", "wav", "ogg", "flac", "m4a"];
    let ws = state.lock().unwrap();
    let mut files: Vec<Json> = Vec::new();
    for entry in ws.project.tree() {
        if entry.is_dir {
            continue;
        }
        let ext = entry
            .path
            .extension()
            .and_then(|x| x.to_str())
            .unwrap_or("")
            .to_ascii_lowercase();
        if !AUDIO_EXTS.contains(&ext.as_str()) {
            continue;
        }
        let size = fs::metadata(ws.project.root().join(&entry.relative))
            .map(|m| m.len())
            .unwrap_or(0);
        files.push(Json::obj([
            ("path", entry.relative.clone().into()),
            ("bytes", Json::number(size as f64)),
        ]));
    }
    files.sort_by(|a, b| {
        let an = a.get("path").and_then(Json::as_str).unwrap_or("");
        let bn = b.get("path").and_then(Json::as_str).unwrap_or("");
        an.cmp(bn)
    });
    let count = files.len();
    Ok(Json::obj([
        ("folder", "assets/audio/voice".into()),
        ("count", Json::number(count as f64)),
        ("files", Json::Array(files)),
    ])
    .to_compact_string())
}

// ---------------------------------------------------------------------------
// Speech Creator pane — local OmniVoice provider. The user installs and runs
// the demo themselves on their own machine:
//   1. `pip install omnivoice`
//   2. `omnivoice-demo --share`
// The IDE drives that local Gradio demo over its queue API (Voice Design
// tab) and saves the generated WAV into the project exactly like ElevenLabs
// audio, so dialogue attachment and the native export work unchanged. The
// model runs only in the user's own demo process — never inside the IDE or
// the exported game.
// ---------------------------------------------------------------------------

fn omni_unreachable_hint(base_url: &str) -> String {
    format!(
        "Could not reach the local OmniVoice demo at {base_url}. Start it yourself with:\n1) {}\n2) {}\nthen click Check connection again. (Default demo address: {})",
        speech::OMNIVOICE_INSTALL_CMD,
        speech::OMNIVOICE_LAUNCH_CMD,
        speech::OMNIVOICE_DEFAULT_URL
    )
}

/// Checks that the user's local OmniVoice demo is reachable and reports
/// which Gradio endpoints it exposes (the Voice Design handler index is
/// discovered from `/gradio_api/info`, never hard-coded).
#[tauri::command]
fn speech_local_status(base_url: Option<String>) -> Result<String, String> {
    let base = speech::omni_base_url(&base_url.unwrap_or_default());
    let url = speech::omni_info_url(&base);
    let cfg = format!("url = \"{}\"\nrequest = \"GET\"\n", curl_cfg_escape(&url));
    let raw = run_curl_config(&cfg, 25).map_err(|_| omni_unreachable_hint(&base))?;
    let endpoints = speech::parse_omni_info(&raw);
    let design_fn = speech::find_omni_design_endpoint(&endpoints);
    Ok(Json::obj([
        ("ok", Json::Bool(design_fn.is_some())),
        ("base_url", Json::from(base.clone())),
        (
            "design_fn_index",
            design_fn.map(|i| Json::number(i as f64)).unwrap_or(Json::Null),
        ),
        ("endpoint_count", Json::number(endpoints.len() as f64)),
        (
            "warning",
            Json::from(speech::OMNIVOICE_WARNING.to_string()),
        ),
        ("install_cmd", Json::from(speech::OMNIVOICE_INSTALL_CMD.to_string())),
        ("launch_cmd", Json::from(speech::OMNIVOICE_LAUNCH_CMD.to_string())),
    ])
    .to_compact_string())
}

/// Generates one line with the user's local OmniVoice demo (Voice Design)
/// and saves the WAV into the project (default `assets/audio/voice/
/// <stem>.wav`, or a custom project-relative `out_path` ending in `.wav`).
/// Returns the saved project-relative path for the Dialogue editor.
#[tauri::command]
fn speech_local_generate(
    state: Editor,
    base_url: Option<String>,
    text: String,
    language: Option<String>,
    settings_json: Option<String>,
    attrs_json: Option<String>,
    file_name: Option<String>,
    out_path: Option<String>,
) -> Result<String, String> {
    let prompt = text.trim();
    if prompt.is_empty() {
        return Err("Write the line of dialogue to speak first.".to_string());
    }
    let base = speech::omni_base_url(&base_url.unwrap_or_default());
    let settings = match &settings_json {
        Some(raw) if !raw.trim().is_empty() => {
            let parsed = Json::parse(raw).map_err(|e| format!("invalid OmniVoice settings: {e}"))?;
            let num = |k: &str, d: f64| {
                parsed
                    .get(k)
                    .and_then(Json::as_f64)
                    .unwrap_or(d)
            };
            let flag = |k: &str, d: bool| {
                parsed.get(k).and_then(Json::as_bool).unwrap_or(d)
            };
            speech::OmniVoiceSettings {
                num_step: num("num_step", 32.0),
                guidance_scale: num("guidance_scale", 2.0),
                denoise: flag("denoise", true),
                speed: num("speed", 1.0),
                duration: num("duration", 0.0),
                preprocess_prompt: flag("preprocess_prompt", true),
                postprocess_output: flag("postprocess_output", true),
            }
            .clamped()
        }
        _ => speech::OmniVoiceSettings::default(),
    };
    let mut attrs: Vec<String> = Vec::new();
    if let Some(raw) = &attrs_json {
        if !raw.trim().is_empty() {
            let parsed = Json::parse(raw).map_err(|e| format!("invalid voice attributes: {e}"))?;
            if let Some(items) = parsed.as_array() {
                attrs = items
                    .iter()
                    .map(|v| v.as_str().unwrap_or("").to_string())
                    .collect();
            }
        }
    }
    let attr_refs: Vec<&str> = attrs.iter().map(|s| s.as_str()).collect();

    // Resolve the output path inside the project (same confinement rule as
    // the ElevenLabs path) before spending time generating on the demo.
    let rel = match out_path.filter(|s| !s.trim().is_empty()) {
        Some(p) => {
            let clean = clean_relative_path(&p)?;
            if !clean.to_string_lossy().to_ascii_lowercase().ends_with(".wav") {
                return Err("Local OmniVoice output path must end in .wav".to_string());
            }
            clean
        }
        None => {
            let stem = match file_name.filter(|s| !s.trim().is_empty()) {
                Some(n) => speech::audio_file_stem(&n),
                None => speech::audio_file_stem(prompt),
            };
            PathBuf::from(format!("assets/audio/voice/{stem}.wav"))
        }
    };
    let (dest, rel_string) = {
        let ws = state.lock().unwrap();
        let dest = ws.project.root().join(&rel);
        if let Some(parent) = dest.parent() {
            fs::create_dir_all(parent).map_err(|e| e.to_string())?;
        }
        let canonical_parent = dest
            .parent()
            .ok_or("Invalid speech output path")?
            .canonicalize()
            .map_err(|e| e.to_string())?;
        if !canonical_parent.starts_with(ws.project.root()) {
            return Err("Speech output path escapes the project folder".into());
        }
        (dest, rel.to_string_lossy().replace('\\', "/"))
    };

    // 1) Discover the Voice Design endpoint on the running demo.
    let info_url = speech::omni_info_url(&base);
    let info_cfg = format!("url = \"{}\"\nrequest = \"GET\"\n", curl_cfg_escape(&info_url));
    let info_raw = run_curl_config(&info_cfg, 25).map_err(|_| omni_unreachable_hint(&base))?;
    let endpoints = speech::parse_omni_info(&info_raw);
    let fn_index = speech::find_omni_design_endpoint(&endpoints).ok_or_else(|| {
        format!(
            "The demo at {base} is reachable but has no Voice Design endpoint. Make sure it is the OmniVoice demo ({}), then try again.",
            speech::OMNIVOICE_LAUNCH_CMD
        )
    })?;

    // 2) Enqueue the job.
    let stamp = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_nanos())
        .unwrap_or(0);
    let session_hash = format!("neon_{}_{}", std::process::id(), stamp);
    let data = speech::build_omni_design_data(
        prompt,
        &language.unwrap_or_default(),
        &settings,
        &attr_refs,
    );
    let body = speech::build_omni_join_body(fn_index, data, &session_hash).to_compact_string();
    let tmp_body = std::env::temp_dir().join(format!(
        "neon_omni_{}_{}.json",
        std::process::id(),
        stamp
    ));
    fs::write(&tmp_body, &body)
        .map_err(|e| format!("failed to write temp request body: {e}"))?;
    let join_url = speech::omni_queue_join_url(&base);
    let join_cfg = format!(
        "url = \"{}\"\nheader = \"Content-Type: application/json\"\nrequest = \"POST\"\ndata-binary = \"@{}\"\n",
        curl_cfg_escape(&join_url),
        curl_cfg_escape(&tmp_body.to_string_lossy())
    );
    let join_outcome = run_curl_config(&join_cfg, 60);
    let _ = fs::remove_file(&tmp_body);
    let join_raw = join_outcome.map_err(|e| format!("OmniVoice queue join failed: {e}"))?;
    let event_id = speech::parse_omni_event_id(&join_raw).ok_or_else(|| {
        let detail: String = join_raw.chars().take(300).collect();
        format!("OmniVoice demo refused the job: {detail}")
    })?;

    // 3) Wait for the result on the SSE stream (written to a temp file so a
    //    slow CPU/GPU generation is not cut off by an output-size limit).
    let tmp_stream = std::env::temp_dir().join(format!(
        "neon_omni_stream_{}_{}.sse",
        std::process::id(),
        stamp
    ));
    let data_url = speech::omni_queue_data_url(&base, &session_hash);
    let stream_cfg = format!(
        "url = \"{}\"\nrequest = \"GET\"\nheader = \"Accept: text/event-stream\"\noutput = \"{}\"\n",
        curl_cfg_escape(&data_url),
        curl_cfg_escape(&tmp_stream.to_string_lossy())
    );
    let stream_outcome = run_curl_config(&stream_cfg, 300);
    let stream_text = match stream_outcome {
        Ok(_) => fs::read_to_string(&tmp_stream).unwrap_or_default(),
        Err(e) => {
            let _ = fs::remove_file(&tmp_stream);
            return Err(format!(
                "Waiting for the local OmniVoice demo failed ({e}). Is the demo window still open?"
            ));
        }
    };
    let _ = fs::remove_file(&tmp_stream);
    let (audio_url, demo_status) =
        match speech::parse_omni_queue_stream(&stream_text, &base) {
            Ok(Some(pair)) => pair,
            Ok(None) => {
                return Err(format!(
                    "The local OmniVoice demo did not finish in time (event {event_id}). Generating locally can be slow — try fewer inference steps, then generate again."
                ))
            }
            Err(msg) => return Err(format!("Local OmniVoice generation failed: {msg}")),
        };

    // 4) Download the generated WAV straight into the project file.
    let dl_cfg = format!(
        "url = \"{}\"\nrequest = \"GET\"\noutput = \"{}\"\nwrite-out = \"%{{http_code}}\"\n",
        curl_cfg_escape(&audio_url),
        curl_cfg_escape(&dest.to_string_lossy())
    );
    let dl_outcome = run_curl_config(&dl_cfg, 120);
    let stdout = dl_outcome.map_err(|e| format!("Downloading generated speech failed: {e}"))?;
    let code = stdout.trim().to_string();
    if code != "200" {
        let _ = fs::remove_file(&dest);
        return Err(format!(
            "Downloading the generated audio returned HTTP {code}"
        ));
    }
    let bytes = fs::metadata(&dest).map(|m| m.len()).unwrap_or(0);
    if bytes == 0 {
        let _ = fs::remove_file(&dest);
        return Err("The local OmniVoice demo returned no audio data".to_string());
    }
    Ok(Json::obj([
        ("path", rel_string.into()),
        ("provider", Json::from("local-omnivoice")),
        ("bytes", Json::number(bytes as f64)),
        ("chars", Json::number(prompt.chars().count() as f64)),
        ("demo_status", Json::from(demo_status)),
    ])
    .to_compact_string())
}

// ---------------------------------------------------------------------------
// Open-world streaming pane: manifest preview + split a big scene into
// chunk files that load around the player (see neon_core::streaming).
// ---------------------------------------------------------------------------
fn streaming_load_manifest(ws: &Workspace) -> Result<streaming::WorldManifest, String> {
    let rel = clean_relative_path(&format!(
        "{}/{}",
        streaming::WORLD_DIR,
        streaming::MANIFEST_NAME
    ))?;
    let path = ws.project.root().join(&rel);
    if !path.is_file() {
        return Ok(streaming::WorldManifest::empty());
    }
    let text = fs::read_to_string(&path)
        .map_err(|e| format!("could not read {}: {e}", path.display()))?;
    streaming::WorldManifest::parse_str(&text)
}

#[tauri::command]
fn streaming_status(
    state: Editor,
    player_x: f64,
    player_z: f64,
    config_json: Option<String>,
) -> Result<String, String> {
    let ws = state.lock().unwrap();
    let mut manifest = streaming_load_manifest(&ws)?;
    // Pane-local tunables (from the IDE pane, kept in localStorage there)
    // override the manifest values for the preview when provided.
    if let Some(raw) = config_json.as_deref().filter(|s| !s.trim().is_empty()) {
        if let Ok(value) = Json::parse(raw) {
            manifest.config = streaming::StreamingConfig::from_json(&value);
        }
    }
    let wanted = streaming::wanted_chunks(&manifest, player_x, player_z);
    let preview = streaming::preview_update(&manifest, &[], player_x, player_z);
    let chunk_json = |coord: &streaming::ChunkCoord| {
        Json::obj([
            ("x", Json::number(coord.x as f64)),
            ("z", Json::number(coord.z as f64)),
        ])
    };
    let chunks: Vec<Json> = manifest
        .chunks
        .iter()
        .map(|c| {
            let mut obj = Json::obj([
                ("x", Json::number(c.coord.x as f64)),
                ("z", Json::number(c.coord.z as f64)),
                ("scene", Json::from(c.scene.as_str())),
                ("name", Json::from(c.name.as_str())),
                (
                    "placements",
                    Json::number(c.placements.len() as f64),
                ),
                (
                    "distance",
                    Json::number(streaming::distance_to_chunk(
                        &manifest.config,
                        c.coord,
                        player_x,
                        player_z,
                    )),
                ),
                (
                    "wanted",
                    Json::from(wanted.contains(&c.coord)),
                ),
            ]);
            obj.set("load_now", Json::from(preview.loaded_now.contains(&c.coord)));
            obj.set("pending", Json::from(preview.pending.contains(&c.coord)));
            obj
        })
        .collect();
    Ok(Json::obj([
        ("manifest", Json::from(format!("{}/{}", streaming::WORLD_DIR, streaming::MANIFEST_NAME))),
        ("chunk_count", Json::number(manifest.chunks.len() as f64)),
        ("config", manifest.config.to_json()),
        ("wanted_count", Json::number(wanted.len() as f64)),
        (
            "load_now",
            Json::Array(preview.loaded_now.iter().map(chunk_json).collect()),
        ),
        (
            "pending",
            Json::Array(preview.pending.iter().map(chunk_json).collect()),
        ),
        ("chunks", Json::Array(chunks)),
        ("player_chunk", {
            let c = streaming::chunk_at(&manifest.config, player_x, player_z);
            Json::obj([
                ("x", Json::number(c.x as f64)),
                ("z", Json::number(c.z as f64)),
            ])
        }),
    ])
    .to_compact_string())
}

#[tauri::command]
fn streaming_save_manifest(state: Editor, config_json: String) -> Result<String, String> {
    let value = Json::parse(&config_json).map_err(|e| format!("invalid streaming config: {e}"))?;
    let config = streaming::StreamingConfig::from_json(&value);
    let ws = state.lock().unwrap();
    let mut manifest = streaming_load_manifest(&ws)?;
    manifest.config = config;
    let dir_rel = clean_relative_path(streaming::WORLD_DIR)?;
    let dir = ws.project.root().join(&dir_rel);
    fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
    let path = dir.join(streaming::MANIFEST_NAME);
    ensure_confined_parent(&ws.project, &path)?;
    fs::write(&path, format!("{}\n", manifest.to_json().to_pretty_string()))
        .map_err(|e| e.to_string())?;
    Ok(Json::obj([
        ("manifest", Json::from(format!("{}/{}", streaming::WORLD_DIR, streaming::MANIFEST_NAME))),
        ("chunk_count", Json::number(manifest.chunks.len() as f64)),
        ("config", manifest.config.to_json()),
    ])
    .to_compact_string())
}

#[tauri::command]
fn streaming_split(
    state: Editor,
    scene_path: String,
    config_json: Option<String>,
) -> Result<String, String> {
    let rel = clean_relative_path(&scene_path)?;
    let ws = state.lock().unwrap();
    let scene_file = ws.project.root().join(&rel);
    let scene = Scene::load(&scene_file)?;
    let config = match config_json.as_deref().filter(|s| !s.trim().is_empty()) {
        Some(raw) => {
            let value = Json::parse(raw).map_err(|e| format!("invalid streaming config: {e}"))?;
            streaming::StreamingConfig::from_json(&value)
        }
        None => streaming::StreamingConfig::default(),
    };

    // Assign every entity with a transform to its chunk; entities without
    // one are skipped and reported (same rule as the engine splitter).
    let (assignment, skipped) = streaming::assign_to_chunks(
        &config,
        scene
            .entities
            .iter()
            .map(|e| {
                if e.has_transform {
                    Some((
                        e.transform.position[0] as f64,
                        e.transform.position[2] as f64,
                    ))
                } else {
                    None
                }
            }),
    );
    if assignment.is_empty() {
        return Err(
            "No entities with transforms to place into chunks. Add transforms to your scene entities, then split again."
                .to_string(),
        );
    }

    let dir_rel = clean_relative_path(streaming::WORLD_DIR)?;
    let dir = ws.project.root().join(&dir_rel);
    fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
    ensure_confined_parent(&ws.project, &dir.join(streaming::MANIFEST_NAME))?;

    let mut manifest_chunks: Vec<streaming::WorldChunk> = Vec::new();
    let mut placed = 0usize;
    for (coord, indices) in &assignment {
        let mut chunk_scene = Scene::new(format!("chunk_{}_{}", coord.x, coord.z));
        chunk_scene.extra = scene.extra.clone();
        for &i in indices {
            chunk_scene.entities.push(scene.entities[i].clone());
        }
        placed += indices.len();
        let file_name = streaming::chunk_scene_filename(*coord);
        let file_path = dir.join(&file_name);
        chunk_scene
            .save_atomic(&file_path)
            .map_err(|e| format!("could not write {file_name}: {e}"))?;
        manifest_chunks.push(streaming::WorldChunk {
            coord: *coord,
            scene: format!("{}/{}", streaming::WORLD_DIR, file_name),
            name: format!("chunk_{}_{}", coord.x, coord.z),
            placements: Vec::new(),
            entity_count: indices.len(),
        });
    }
    manifest_chunks.sort_by_key(|c| c.coord);

    let manifest = streaming::WorldManifest {
        config: config.clone(),
        chunks: manifest_chunks,
    };
    let manifest_path = dir.join(streaming::MANIFEST_NAME);
    fs::write(
        &manifest_path,
        format!("{}\n", manifest.to_json().to_pretty_string()),
    )
    .map_err(|e| e.to_string())?;

    Ok(Json::obj([
        ("chunks_written", Json::number(manifest.chunks.len() as f64)),
        ("entities_placed", Json::number(placed as f64)),
        ("entities_skipped", Json::number(skipped as f64)),
        ("manifest", Json::from(format!("{}/{}", streaming::WORLD_DIR, streaming::MANIFEST_NAME))),
        ("config", config.to_json()),
        (
            "chunks",
            Json::Array(
                manifest
                    .chunks
                    .iter()
                    .map(|c| {
                        Json::obj([
                            ("x", Json::number(c.coord.x as f64)),
                            ("z", Json::number(c.coord.z as f64)),
                            ("scene", Json::from(c.scene.as_str())),
                            ("entities", Json::number(c.entity_count as f64)),
                        ])
                    })
                    .collect(),
            ),
        ),
    ])
    .to_compact_string())
}

// ---------------------------------------------------------------------------
// Visual Debugger with Breakpoints: pause TriggerGraph / dialogue / quest
// logic, step node-by-node, watch flags/gold/NPC state change live, edit
// variables while paused — no debug-print logs. Sessions are stateless JSON
// (neon.debug.session.v1) so every command is a pure round-trip.
// ---------------------------------------------------------------------------

fn debugger_flags_from_json(flags_json: &str) -> HashMap<String, String> {
    let mut flags: HashMap<String, String> = HashMap::new();
    if !flags_json.trim().is_empty() {
        if let Ok(Json::Object(entries)) = Json::parse(flags_json) {
            for (k, v) in entries {
                flags.insert(k, v.to_display_string());
            }
        }
    }
    flags
}

fn debugger_reply(session: &neon_core::visual_debugger::DebugSession, step: &neon_core::visual_debugger::DebugStep) -> String {
    let mut out = session.state_json(step);
    out.set("session", session.to_json());
    out.to_compact_string()
}

#[tauri::command]
fn debugger_start(
    json_text: String,
    event_kind: String,
    target: String,
    flags_json: String,
    breakpoints_json: String,
    watches_json: String,
) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let graph = TriggerGraph::from_json(&parsed)?;
    let flags = debugger_flags_from_json(&flags_json);
    let mut session = neon_core::visual_debugger::DebugSession::start(graph, &event_kind, &target, flags, 64)?;
    if !breakpoints_json.trim().is_empty() {
        if let Ok(Json::Array(items)) = Json::parse(&breakpoints_json) {
            for b in &items {
                let node_id = b.get("node_id").and_then(Json::as_str).unwrap_or("");
                if node_id.is_empty() {
                    continue;
                }
                let enabled = b.get("enabled").and_then(Json::as_bool).unwrap_or(true);
                let condition = b.get("condition").and_then(Json::as_str).unwrap_or("");
                session.set_breakpoint(node_id, enabled, condition);
            }
        }
    }
    if !watches_json.trim().is_empty() {
        if let Ok(Json::Array(items)) = Json::parse(&watches_json) {
            for w in &items {
                let key = w.to_display_string();
                if !key.is_empty() {
                    session.add_watch(&key);
                }
            }
        }
    }
    let step = session.initial_step();
    Ok(debugger_reply(&session, &step))
}

#[tauri::command]
fn debugger_step(session_json: String) -> Result<String, String> {
    let parsed = Json::parse(&session_json).map_err(|e| e.to_string())?;
    let mut session = neon_core::visual_debugger::DebugSession::from_json(&parsed)?;
    let step = session.step();
    Ok(debugger_reply(&session, &step))
}

#[tauri::command]
fn debugger_continue(session_json: String) -> Result<String, String> {
    let parsed = Json::parse(&session_json).map_err(|e| e.to_string())?;
    let mut session = neon_core::visual_debugger::DebugSession::from_json(&parsed)?;
    let step = session.continue_run();
    Ok(debugger_reply(&session, &step))
}

#[tauri::command]
fn debugger_set_breakpoints(session_json: String, breakpoints_json: String) -> Result<String, String> {
    let parsed = Json::parse(&session_json).map_err(|e| e.to_string())?;
    let mut session = neon_core::visual_debugger::DebugSession::from_json(&parsed)?;
    let items = match Json::parse(&breakpoints_json) {
        Ok(Json::Array(items)) => items,
        _ => Vec::new(),
    };
    let wanted: Vec<(String, bool, String)> = items
        .iter()
        .map(|b| {
            (
                b.get("node_id").and_then(Json::as_str).unwrap_or("").to_string(),
                b.get("enabled").and_then(Json::as_bool).unwrap_or(true),
                b.get("condition").and_then(Json::as_str).unwrap_or("").to_string(),
            )
        })
        .filter(|(id, _, _)| !id.is_empty())
        .collect();
    for bp in session.breakpoints().to_vec() {
        if !wanted.iter().any(|(id, _, _)| *id == bp.node_id) {
            session.remove_breakpoint(&bp.node_id);
        }
    }
    for (node_id, enabled, condition) in &wanted {
        session.set_breakpoint(node_id, *enabled, condition);
    }
    let step = session.initial_step();
    Ok(debugger_reply(&session, &step))
}

#[tauri::command]
fn debugger_set_variable(session_json: String, key: String, value: String) -> Result<String, String> {
    let parsed = Json::parse(&session_json).map_err(|e| e.to_string())?;
    let mut session = neon_core::visual_debugger::DebugSession::from_json(&parsed)?;
    if !session.set_variable(&key, &value) {
        return Err("variable key must not be empty".into());
    }
    let step = session.initial_step();
    Ok(debugger_reply(&session, &step))
}

#[tauri::command]
fn debugger_state(session_json: String) -> Result<String, String> {
    let parsed = Json::parse(&session_json).map_err(|e| e.to_string())?;
    let session = neon_core::visual_debugger::DebugSession::from_json(&parsed)?;
    let step = session.initial_step();
    Ok(debugger_reply(&session, &step))
}

#[tauri::command]
fn debugger_load_config(state: Editor, path: Option<String>) -> Result<String, String> {
    let rel = path.unwrap_or_else(|| "logic/debug.json".into());
    if let Some(text) = director_load_file(&state, &rel) {
        let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
        let cfg = neon_core::visual_debugger::DebugConfig::from_json(&parsed);
        return Ok(cfg.to_json().to_pretty_string());
    }
    Ok(neon_core::visual_debugger::DebugConfig::default().to_json().to_pretty_string())
}

#[tauri::command]
fn debugger_save_config(state: Editor, path: String, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let cfg = neon_core::visual_debugger::DebugConfig::from_json(&parsed);
    let pretty = format!("{}\n", cfg.to_json().to_pretty_string());
    director_save(&state, &path, &pretty, "debug config")
}

#[tauri::command]
fn debugger_combat_snapshot(state: Editor, fighter_id: String, hp_fraction: f64, flags_json: String) -> Result<String, String> {
    let rel = "logic/combat.json";
    let cfg = match director_load_file(&state, rel) {
        Some(text) => {
            let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
            CombatConfig::from_json(&parsed)?
        }
        None => CombatConfig::preset("boss"),
    };
    let flags = debugger_flags_from_json(&flags_json);
    let frac = if hp_fraction.is_finite() { hp_fraction.clamp(0.0, 1.0) as f32 } else { 1.0 };
    Ok(neon_core::visual_debugger::combat_snapshot(&cfg, &fighter_id, frac, &flags).to_compact_string())
}

// ---------------------------------------------------------------------------
// Pet & Companion AI pane: presets, project config (logic/pets.json),
// command simulation preview, and spawning a pet as a real NPC entity.
// ---------------------------------------------------------------------------
#[tauri::command]
fn pets_presets() -> String {
    let items = neon_core::pets::PetCollection::presets()
        .iter()
        .map(|p| p.to_json())
        .collect();
    Json::obj([("presets", Json::Array(items))]).to_compact_string()
}
#[tauri::command]
fn pets_load_config(state: Editor) -> Result<String, String> {
    let rel = "logic/pets.json";
    match director_load_file(&state, rel) {
        Some(text) => {
            let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
            let cfg = neon_core::pets::PetCollection::from_json(&parsed)?;
            Ok(cfg.to_json().to_pretty_string())
        }
        None => Ok(neon_core::pets::PetCollection {
            id: "pets".into(),
            pets: neon_core::pets::PetCollection::presets(),
        }
        .to_json()
        .to_pretty_string()),
    }
}
#[tauri::command]
fn pets_save_config(state: Editor, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let cfg = neon_core::pets::PetCollection::from_json(&parsed)?;
    if cfg.has_errors() {
        return Err(cfg.validate().join("; "));
    }
    let pretty = format!("{}\n", cfg.to_json().to_pretty_string());
    director_save(&state, "logic/pets.json", &pretty, "pet config")
}
#[tauri::command]
fn pets_simulate(script_json: String) -> Result<String, String> {
    let parsed = Json::parse(&script_json).map_err(|e| e.to_string())?;
    Ok(neon_core::pets::simulate(&parsed).to_compact_string())
}
/// Spawn a pet into the open scene as a real NPC entity (so it gets a GLB,
/// model, dialogue and triggers like every other NPC) and record its full
/// pet config in logic/pets.json plus `pet` metadata on the entity.
#[tauri::command]
fn pet_spawn(state: Editor, spec_json: String) -> Result<String, String> {
    let parsed = Json::parse(&spec_json).map_err(|e| e.to_string())?;
    let pet_cfg = neon_core::pets::PetConfig::from_json(&parsed);
    if pet_cfg.id.trim().is_empty() {
        return Err("Pet needs an id".into());
    }
    let coll = neon_core::pets::PetCollection {
        id: "pets".into(),
        pets: vec![pet_cfg.clone()],
    };
    if coll.has_errors() {
        return Err(coll.validate().join("; "));
    }
    // Build an NPC spec from the pet preset appearance so the pet spawns with
    // a real model in the scene, using the same dialogue/quest flags.
    let preset = npc::preset_for("companion");
    let mut appearance = preset.appearance.clone();
    appearance.body_type = match pet_cfg.species.as_str() {
        "cat" => "tiny".into(),
        "wolf" | "dragon" => "robust".into(),
        "robot" => "robot".into(),
        _ => "humanoid".into(),
    };
    if pet_cfg.species == "dragon" {
        appearance.accessory = "wings".into();
    }
    let spec = NpcSpec {
        id: pet_cfg.id.clone(),
        name: if pet_cfg.name.trim().is_empty() {
            pet_cfg.id.clone()
        } else {
            pet_cfg.name.clone()
        },
        role: "pet".into(),
        behavior: "follow".into(),
        health: 100.0,
        speed: pet_cfg.speed,
        aggro_range: pet_cfg.attack_range,
        dialogue: format!("{} looks at you expectantly.", pet_cfg.name),
        source_mode: "scratch_glb".into(),
        import_glb_path: String::new(),
        spawn_pos: [0.0, 0.0, 0.0],
        add_patrol: false,
        add_trigger: true,
        appearance,
    };
    let mut ws = state.lock().unwrap();
    let root = ws.project.root().to_path_buf();
    let scene_rel = resolve_scene_rel(&root);
    let scene_abs = root.join(&scene_rel);
    let mut sc = if let Some(existing) = ws.scene.clone() {
        existing
    } else if scene_abs.exists() {
        let txt = fs::read_to_string(&scene_abs).map_err(|e| e.to_string())?;
        Scene::parse(&txt)?
    } else {
        Scene::new("Level")
    };
    let created = npc::create_and_spawn_npc(&root, &mut sc, &spec)?;
    // Attach the full pet config to the spawned entity.
    if let Some(entity) = sc.entities.last_mut() {
        entity.extra.push(("pet".into(), pet_cfg.to_json()));
    }
    if let Some(parent) = scene_abs.parent() {
        fs::create_dir_all(parent).map_err(|e| e.to_string())?;
    }
    let scene_text = format!("{}\n", sc.to_pretty_string());
    fs::write(&scene_abs, &scene_text).map_err(|e| e.to_string())?;
    ws.scene = Some(sc);
    ws.scene_cache = None;
    drop(ws);
    // Merge into logic/pets.json (replace same-id pet, keep the others).
    let mut collection = match director_load_file(&state, "logic/pets.json") {
        Some(text) => {
            let p = Json::parse(&text).map_err(|e| e.to_string())?;
            neon_core::pets::PetCollection::from_json(&p)
                .unwrap_or_else(|_| neon_core::pets::PetCollection::default())
        }
        None => neon_core::pets::PetCollection::default(),
    };
    if let Some(existing) = collection.pets.iter_mut().find(|p| p.id == pet_cfg.id) {
        *existing = pet_cfg.clone();
    } else {
        collection.pets.push(pet_cfg.clone());
    }
    let pretty = format!("{}\n", collection.to_json().to_pretty_string());
    let saved = director_save(&state, "logic/pets.json", &pretty, "pet config")?;
    let mut out = created.to_json();
    out.set("scene_path", scene_rel.into());
    out.set("scene_text", scene_text.into());
    out.set("pets_path", "logic/pets.json".into());
    out.set("pets_saved", saved.into());
    out.set("pet", pet_cfg.to_json());
    Ok(out.to_compact_string())
}

/// Traffic & City Life (`logic/traffic.json`, format `neon.traffic.v1`):
/// cars that stop at traffic lights, pedestrians crossing streets, and
/// crowds that flee danger — fully data-driven, previewed with the exact
/// rules the native engine runs.
#[tauri::command]
fn traffic_presets() -> String {
    let items = neon_core::traffic::TrafficCollection::presets()
        .iter()
        .map(|c| traffic_config_json_pub(c))
        .collect();
    Json::obj([("presets", Json::Array(items))]).to_compact_string()
}

fn traffic_config_json_pub(c: &neon_core::traffic::TrafficConfig) -> Json {
    // Serialize one config through the collection shape so the editor and
    // engine agree byte-for-byte on the JSON field names.
    let coll = neon_core::traffic::TrafficCollection {
        id: "traffic".into(),
        configs: vec![c.clone()],
    };
    let j = coll.to_json();
    j.get("traffic")
        .and_then(Json::as_array)
        .and_then(|a| a.first().cloned())
        .unwrap_or(Json::Null)
}

#[tauri::command]
fn traffic_load_config(state: Editor) -> Result<String, String> {
    let rel = "logic/traffic.json";
    match director_load_file(&state, rel) {
        Some(text) => {
            let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
            let cfg = neon_core::traffic::TrafficCollection::from_json(&parsed)?;
            Ok(cfg.to_json().to_pretty_string())
        }
        None => Ok(neon_core::traffic::TrafficCollection {
            id: "traffic".into(),
            configs: neon_core::traffic::TrafficCollection::presets(),
        }
        .to_json()
        .to_pretty_string()),
    }
}

#[tauri::command]
fn traffic_save_config(state: Editor, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let cfg = neon_core::traffic::TrafficCollection::from_json(&parsed)?;
    if cfg.has_errors() {
        return Err(cfg.validate().join("; "));
    }
    let pretty = format!("{}\n", cfg.to_json().to_pretty_string());
    director_save(&state, "logic/traffic.json", &pretty, "traffic config")
}

#[tauri::command]
fn traffic_simulate(script_json: String) -> Result<String, String> {
    let parsed = Json::parse(&script_json).map_err(|e| e.to_string())?;
    Ok(neon_core::traffic::simulate(&parsed).to_compact_string())
}

/// Spawn traffic-light / lane / crosswalk marker entities into the open scene
/// (so the city layout lives in the level like everything else) and merge the
/// full traffic config into logic/traffic.json.
#[tauri::command]
fn traffic_apply_scene(state: Editor, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let collection = neon_core::traffic::TrafficCollection::from_json(&parsed)?;
    if collection.has_errors() {
        return Err(collection.validate().join("; "));
    }
    if collection.configs.is_empty() {
        return Err("Traffic config has no city to apply".into());
    }
    let mut ws = state.lock().unwrap();
    let root = ws.project.root().to_path_buf();
    let scene_rel = resolve_scene_rel(&root);
    let scene_abs = root.join(&scene_rel);
    let mut sc = if let Some(existing) = ws.scene.clone() {
        existing
    } else if scene_abs.exists() {
        let txt = fs::read_to_string(&scene_abs).map_err(|e| e.to_string())?;
        Scene::parse(&txt)?
    } else {
        Scene::new("Level")
    };
    let mut created: Vec<Json> = Vec::new();
    let mut n_lights = 0usize;
    let mut n_lanes = 0usize;
    let mut n_crosswalks = 0usize;
    for cfg in &collection.configs {
        for light in &cfg.lights {
            let name = format!("traffic_light_{}", light.id);
            let pos = light.pos;
            sc.entities.push(neon_core::scene::Entity {
                handle: format!("traffic_light_{}", light.id),
                name: name.clone(),
                transform: neon_core::scene::Transform {
                    position: pos,
                    rotation: [0.0, 0.0, 0.0, 1.0],
                    scale: [1.0, 1.0, 1.0],
                },
                has_transform: true,
                extra: vec![
                    ("traffic_light".into(), light.to_json()),
                    ("traffic_config".into(), cfg.id.clone().into()),
                ],
            });
            created.push(Json::obj([
                ("kind", "traffic_light".into()),
                ("name", name.into()),
                ("id", light.id.clone().into()),
            ]));
            n_lights += 1;
        }
        for lane in &cfg.lanes {
            let name = format!("traffic_lane_{}", lane.id);
            let pos = lane.points.first().copied().unwrap_or([0.0; 3]);
            sc.entities.push(neon_core::scene::Entity {
                handle: format!("traffic_lane_{}", lane.id),
                name: name.clone(),
                transform: neon_core::scene::Transform {
                    position: pos,
                    rotation: [0.0, 0.0, 0.0, 1.0],
                    scale: [1.0, 1.0, 1.0],
                },
                has_transform: true,
                extra: vec![
                    ("traffic_lane".into(), lane.to_json()),
                    ("traffic_config".into(), cfg.id.clone().into()),
                ],
            });
            created.push(Json::obj([
                ("kind", "traffic_lane".into()),
                ("name", name.into()),
                ("id", lane.id.clone().into()),
            ]));
            n_lanes += 1;
        }
        for xw in &cfg.crosswalks {
            let name = format!("traffic_crosswalk_{}", xw.id);
            let pos = xw.points.first().copied().unwrap_or([0.0; 3]);
            sc.entities.push(neon_core::scene::Entity {
                handle: format!("traffic_crosswalk_{}", xw.id),
                name: name.clone(),
                transform: neon_core::scene::Transform {
                    position: pos,
                    rotation: [0.0, 0.0, 0.0, 1.0],
                    scale: [1.0, 1.0, 1.0],
                },
                has_transform: true,
                extra: vec![
                    ("traffic_crosswalk".into(), xw.to_json()),
                    ("traffic_config".into(), cfg.id.clone().into()),
                ],
            });
            created.push(Json::obj([
                ("kind", "traffic_crosswalk".into()),
                ("name", name.into()),
                ("id", xw.id.clone().into()),
            ]));
            n_crosswalks += 1;
        }
    }
    if let Some(parent) = scene_abs.parent() {
        fs::create_dir_all(parent).map_err(|e| e.to_string())?;
    }
    let scene_text = format!("{}\n", sc.to_pretty_string());
    fs::write(&scene_abs, &scene_text).map_err(|e| e.to_string())?;
    ws.scene = Some(sc);
    ws.scene_cache = None;
    drop(ws);
    let pretty = format!("{}\n", collection.to_json().to_pretty_string());
    let saved = director_save(&state, "logic/traffic.json", &pretty, "traffic config")?;
    let mut out = Json::obj([
        ("scene_path", scene_rel.into()),
        ("scene_text", scene_text.into()),
        ("traffic_path", "logic/traffic.json".into()),
        ("traffic_saved", saved.into()),
        ("lights", (n_lights as f64).into()),
        ("lanes", (n_lanes as f64).into()),
        ("crosswalks", (n_crosswalks as f64).into()),
        ("created", Json::Array(created)),
    ]);
    out.set("traffic", collection.to_json());
    Ok(out.to_compact_string())
}

/// Player Character Creator (`logic/characters.json`, format
/// `neon.characters.v1`): sliders for body, face, hair, skin, outfit,
/// tattoos, scars, and accessories. Characters save as presets, switch
/// instantly, and the same active character drives gameplay appearance,
/// dialogue speaker/portrait resolution, and cutscene close-ups.
#[tauri::command]
fn characters_presets() -> String {
    let items = neon_core::characters::CharacterCollection::presets()
        .iter()
        .map(|c| c.to_json())
        .collect();
    Json::obj([("presets", Json::Array(items))]).to_compact_string()
}

#[tauri::command]
fn characters_load_config(state: Editor) -> Result<String, String> {
    let rel = "logic/characters.json";
    match director_load_file(&state, rel) {
        Some(text) => {
            let parsed = Json::parse(&text).map_err(|e| e.to_string())?;
            let cfg = neon_core::characters::CharacterCollection::from_json(&parsed)?;
            Ok(cfg.to_json().to_pretty_string())
        }
        None => Ok(neon_core::characters::CharacterCollection {
            id: "characters".into(),
            active_id: "knight".into(),
            characters: neon_core::characters::CharacterCollection::presets(),
        }
        .to_json()
        .to_pretty_string()),
    }
}

#[tauri::command]
fn characters_save_config(state: Editor, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let cfg = neon_core::characters::CharacterCollection::from_json(&parsed)?;
    if cfg.has_errors() {
        return Err(cfg.validate().join("; "));
    }
    let pretty = format!("{}\n", cfg.to_json().to_pretty_string());
    director_save(&state, "logic/characters.json", &pretty, "characters config")
}

#[tauri::command]
fn characters_simulate(script_json: String) -> Result<String, String> {
    let parsed = Json::parse(&script_json).map_err(|e| e.to_string())?;
    Ok(neon_core::characters::simulate(&parsed).to_compact_string())
}

/// Spawn (or update) the player entity in the open scene with the active
/// character's appearance + full config as metadata, and merge the whole
/// collection into logic/characters.json — so the same character shows up
/// in gameplay, dialogue, and cutscene close-ups with zero extra wiring.
#[tauri::command]
fn character_apply_scene(state: Editor, json_text: String) -> Result<String, String> {
    let parsed = Json::parse(&json_text).map_err(|e| e.to_string())?;
    let collection = neon_core::characters::CharacterCollection::from_json(&parsed)?;
    if collection.has_errors() {
        return Err(collection.validate().join("; "));
    }
    let Some(active) = collection.active().cloned() else {
        return Err("Characters config has no character to apply".into());
    };
    let mut ws = state.lock().unwrap();
    let root = ws.project.root().to_path_buf();
    let scene_rel = resolve_scene_rel(&root);
    let scene_abs = root.join(&scene_rel);
    let mut sc = if let Some(existing) = ws.scene.clone() {
        existing
    } else if scene_abs.exists() {
        let txt = fs::read_to_string(&scene_abs).map_err(|e| e.to_string())?;
        Scene::parse(&txt)?
    } else {
        Scene::new("Level")
    };
    let name = format!("player_{}", active.id);
    let handle = name.clone();
    let meta = active.to_json();
    let appearance = active.appearance_json();
    let morph = active.morph_params();
    let extra = vec![
        ("character".into(), meta),
        ("appearance".into(), appearance),
        ("morph_params".into(), morph),
        (
            "portrait_prompt".into(),
            Json::from(active.portrait_prompt()),
        ),
    ];
    if let Some(entity) = sc.entities.iter_mut().find(|e| e.handle == handle) {
        entity.name = name.clone();
        entity.extra = extra;
    } else {
        sc.entities.push(neon_core::scene::Entity {
            handle,
            name: name.clone(),
            transform: neon_core::scene::Transform {
                position: [0.0, 0.0, 0.0],
                rotation: [0.0, 0.0, 0.0, 1.0],
                scale: [1.0, 1.0, 1.0],
            },
            has_transform: true,
            extra,
        });
    }
    if let Some(parent) = scene_abs.parent() {
        fs::create_dir_all(parent).map_err(|e| e.to_string())?;
    }
    let scene_text = format!("{}\n", sc.to_pretty_string());
    fs::write(&scene_abs, &scene_text).map_err(|e| e.to_string())?;
    ws.scene = Some(sc);
    ws.scene_cache = None;
    drop(ws);
    let pretty = format!("{}\n", collection.to_json().to_pretty_string());
    let saved = director_save(&state, "logic/characters.json", &pretty, "characters config")?;
    let mut out = Json::obj([
        ("scene_path", scene_rel.into()),
        ("scene_text", scene_text.into()),
        ("characters_path", "logic/characters.json".into()),
        ("characters_saved", saved.into()),
        ("entity", name.into()),
        ("active_id", active.id.clone().into()),
        ("display_name", active.display_name().to_string().into()),
        ("description", active.describe().into()),
        ("portrait_prompt", active.portrait_prompt().into()),
        ("appearance", active.appearance_json()),
    ]);
    out.set("characters", collection.to_json());
    Ok(out.to_compact_string())
}
