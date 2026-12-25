//! Project discovery, the file browser model and `neon` CLI lookup.

use std::fs;
use std::path::{Component, Path, PathBuf};
use std::time::{Duration, SystemTime};

/// Maximum depth of the project browser.
const MAX_DEPTH: usize = 8;
/// Maximum number of entries shown in the project browser.
const MAX_ENTRIES: usize = 6000;

/// Directory names that never belong in the project browser.
const IGNORED_DIRECTORIES: &[&str] = &[
    ".git",
    ".hg",
    ".svn",
    ".cache",
    ".arena",
    ".venv",
    ".mypy_cache",
    ".pytest_cache",
    ".ruff_cache",
    ".next",
    ".idea",
    ".vscode",
    "__pycache__",
    "node_modules",
    "target",
    "build",
    "dist",
    "out",
    "Binaries",
    "Intermediate",
    "Saved",
    "DerivedDataCache",
];

/// Extensions the code editor can highlight.
const CODE_EXTENSIONS: &[&str] = &[
    "c", "h", "cc", "cpp", "cxx", "hpp", "hxx", "inl", "rs", "json", "toml", "yaml", "yml", "glsl",
    "vert", "frag", "comp", "hlsl", "md", "txt", "cmake", "py", "sh", "bat", "ps1", "proto",
];

/// A node in the project browser.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct FileEntry {
    /// Absolute path on disk.
    pub path: PathBuf,
    /// Path relative to the project root, with `/` separators.
    pub relative: String,
    /// Display name (the final path component).
    pub name: String,
    /// Nesting depth below the project root.
    pub depth: usize,
    /// Whether the entry is a directory.
    pub is_dir: bool,
}

impl FileEntry {
    /// Icon-ish glyph for the browser, using plain ASCII for font safety.
    pub fn glyph(&self) -> &'static str {
        if self.is_dir {
            ">>"
        } else if self.name.ends_with(".scene.json") {
            "@"
        } else if self.name.ends_with(".rs") || self.name.ends_with(".cpp") || self.name.ends_with(".h")
        {
            "#"
        } else {
            "-"
        }
    }
}

/// A NEON project rooted at a directory on disk.
#[derive(Clone, Debug)]
pub struct Project {
    root: PathBuf,
}

impl Project {
    /// Opens an existing directory as a project.
    pub fn open(root: impl AsRef<Path>) -> std::io::Result<Self> {
        let root = root.as_ref();
        let canonical = fs::canonicalize(root)?;
        if !canonical.is_dir() {
            return Err(std::io::Error::new(
                std::io::ErrorKind::NotADirectory,
                format!("{} is not a directory", canonical.display()),
            ));
        }
        Ok(Self { root: canonical })
    }

    /// Walks upwards from `start` looking for an engine checkout or the
    /// current directory when nothing better is found.
    pub fn discover(start: impl AsRef<Path>) -> std::io::Result<Self> {
        let start = start.as_ref();
        let mut current = if start.is_absolute() {
            start.to_path_buf()
        } else {
            std::env::current_dir()?.join(start)
        };
        if let Ok(canonical) = fs::canonicalize(&current) {
            current = canonical;
        }
        let mut candidate = Some(current.as_path());
        while let Some(directory) = candidate {
            if Self::looks_like_project(directory) {
                return Self::open(directory);
            }
            candidate = directory.parent();
        }
        Self::open(current)
    }

    fn looks_like_project(directory: &Path) -> bool {
        directory.join("CMakeLists.txt").is_file()
            || directory.join("engine").is_dir()
            || directory.join("assets").is_dir()
            || directory.join(".neonproject").is_file()
    }

    /// The canonical project root.
    pub fn root(&self) -> &Path {
        &self.root
    }

    /// Directory name used in window titles and the status bar.
    pub fn name(&self) -> String {
        self.root
            .file_name()
            .map(|name| name.to_string_lossy().into_owned())
            .unwrap_or_else(|| "neon".to_string())
    }

    /// `true` when the project looks like the NEON engine checkout itself.
    pub fn is_engine_checkout(&self) -> bool {
        self.root.join("engine").is_dir() && self.root.join("CMakeLists.txt").is_file()
    }

    /// Resolves a user supplied path, refusing anything outside the project.
    pub fn resolve(&self, path: impl AsRef<Path>) -> Result<PathBuf, String> {
        let path = path.as_ref();
        let joined = if path.is_absolute() {
            path.to_path_buf()
        } else {
            self.root.join(path)
        };
        let mut normalized = PathBuf::new();
        for component in joined.components() {
            match component {
                Component::ParentDir => {
                    normalized.pop();
                }
                Component::CurDir => {}
                other => normalized.push(other.as_os_str()),
            }
        }
        if normalized.starts_with(&self.root) {
            Ok(normalized)
        } else {
            Err(format!(
                "path {} is outside the project root {}",
                normalized.display(),
                self.root.display()
            ))
        }
    }

    /// Converts an absolute path to a project-relative `/` separated string.
    ///
    /// Paths are compared both as given and canonicalised, so a caller that
    /// built the path from a non-canonical root (a Windows 8.3 short path, a
    /// symlinked temporary directory) still gets a relative result.
    pub fn relative(&self, path: impl AsRef<Path>) -> String {
        let path = path.as_ref();
        if let Ok(rest) = path.strip_prefix(&self.root) {
            return Self::slash_path(rest);
        }
        if let (Ok(root), Ok(full)) = (fs::canonicalize(&self.root), fs::canonicalize(path)) {
            if let Ok(rest) = full.strip_prefix(&root) {
                return Self::slash_path(rest);
            }
        }
        Self::slash_path(path)
    }

    /// Path of the default new-scene file.
    pub fn default_scene_path(&self) -> PathBuf {
        self.root.join("assets").join("NewScene.scene.json")
    }

    /// Every `*.scene.json` file in the project, sorted, skipping build output.
    pub fn scenes(&self) -> Vec<PathBuf> {
        let mut scenes = Vec::new();
        self.walk(&self.root, 0, &mut |entry| {
            if !entry.is_dir && entry.name.ends_with(".scene.json") {
                scenes.push(entry.path);
            }
        });
        scenes.sort();
        scenes
    }

    /// Every source file the editor can open, sorted.
    pub fn sources(&self) -> Vec<PathBuf> {
        let mut sources = Vec::new();
        self.walk(&self.root, 0, &mut |entry| {
            if !entry.is_dir {
                let extension = Path::new(&entry.name)
                    .extension()
                    .map(|value| value.to_string_lossy().to_ascii_lowercase())
                    .unwrap_or_default();
                if CODE_EXTENSIONS.contains(&extension.as_str()) {
                    sources.push(entry.path);
                }
            }
        });
        sources.sort();
        sources
    }

    /// Flattened, sorted project tree, directories first.
    pub fn tree(&self) -> Vec<FileEntry> {
        let mut entries = Vec::new();
        self.walk(&self.root, 0, &mut |entry| entries.push(entry));
        entries
    }

    fn walk(&self, directory: &Path, depth: usize, visit: &mut dyn FnMut(FileEntry)) {
        let mut budget = MAX_ENTRIES;
        self.walk_inner(directory, depth, visit, &mut budget);
    }

    fn walk_inner(
        &self,
        directory: &Path,
        depth: usize,
        visit: &mut dyn FnMut(FileEntry),
        budget: &mut usize,
    ) {
        if depth > MAX_DEPTH || *budget == 0 {
            return;
        }
        let read = match fs::read_dir(directory) {
            Ok(read) => read,
            Err(_) => return,
        };
        let mut collected: Vec<FileEntry> = Vec::new();
        for item in read.flatten() {
            let path = item.path();
            let name = item.file_name().to_string_lossy().into_owned();
            let is_dir = item.file_type().map(|kind| kind.is_dir()).unwrap_or(false);
            if is_dir && IGNORED_DIRECTORIES.contains(&name.as_str()) {
                continue;
            }
            if name.starts_with('.') && is_dir {
                continue;
            }
            if name.ends_with(".tmp") || name.ends_with(".wal") {
                continue;
            }
            collected.push(FileEntry {
                relative: self.relative(&path),
                name,
                depth,
                is_dir,
                path,
            });
        }
        collected.sort_by(|left, right| {
            right
                .is_dir
                .cmp(&left.is_dir)
                .then_with(|| left.name.to_lowercase().cmp(&right.name.to_lowercase()))
        });
        for entry in collected {
            if *budget == 0 {
                return;
            }
            *budget -= 1;
            let is_dir = entry.is_dir;
            let path = entry.path.clone();
            visit(entry);
            if is_dir {
                self.walk_inner(&path, depth + 1, visit, budget);
            }
        }
    }

    /// Renders `path` with `/` separators on every platform.
    fn slash_path(path: &Path) -> String {
        path.to_string_lossy().replace('\\', "/")
    }

    /// Locates the `neon` CLI binary.
    ///
    /// Search order: `--cli`, `NEON_CLI`, next to this executable (packaged
    /// releases ship the CLI beside the tools), then the usual CMake outputs.
    pub fn find_cli(&self, explicit: Option<&Path>) -> Option<PathBuf> {
        let binary = if cfg!(windows) { "neon.exe" } else { "neon" };
        let mut candidates: Vec<PathBuf> = Vec::new();
        if let Some(path) = explicit {
            candidates.push(path.to_path_buf());
        } else if let Some(from_env) = std::env::var_os("NEON_CLI") {
            candidates.push(PathBuf::from(from_env));
        }
        if let Ok(executable) = std::env::current_exe() {
            if let Some(directory) = executable.parent() {
                candidates.push(directory.join(binary));
            }
        }
        let mut roots = vec![self.root.clone()];
        if let Ok(cwd) = std::env::current_dir() {
            if cwd != self.root {
                roots.push(cwd);
            }
        }
        for root in roots {
            for preset in ["release", "dev", "debug", "relwithdebinfo"] {
                let base = root.join("build").join(preset);
                candidates.push(base.join(binary));
                for configuration in ["Release", "RelWithDebInfo", "Debug"] {
                    candidates.push(base.join(configuration).join(binary));
                }
            }
        }
        candidates
            .into_iter()
            .find(|candidate| candidate.is_file())
            .and_then(|candidate| fs::canonicalize(candidate).ok())
    }

    /// Modification time of a file, used for live reload of scenes edited by
    /// an agent through MCP.
    pub fn modified(path: &Path) -> Option<SystemTime> {
        fs::metadata(path).ok().and_then(|meta| meta.modified().ok())
    }
}

/// How long the IDE waits for `neon --version` before giving up.
pub const CLI_PROBE_TIMEOUT: Duration = Duration::from_secs(10);

#[cfg(test)]
mod tests {
    use super::*;

    /// Name of the CLI binary the tests plant in a scratch build directory.
    fn cli_file_name() -> &'static str {
        if cfg!(windows) {
            "neon.exe"
        } else {
            "neon"
        }
    }

    fn scratch_project(label: &str) -> PathBuf {
        let directory = std::env::temp_dir().join(format!(
            "neon-project-{label}-{}-{:?}",
            std::process::id(),
            std::thread::current().id()
        ));
        let _ = fs::remove_dir_all(&directory);
        fs::create_dir_all(directory.join("assets")).unwrap();
        fs::create_dir_all(directory.join("src")).unwrap();
        fs::create_dir_all(directory.join("build").join("release")).unwrap();
        fs::write(directory.join("CMakeLists.txt"), "project(demo)\n").unwrap();
        fs::write(directory.join("src").join("main.cpp"), "int main(){}\n").unwrap();
        fs::write(directory.join("assets").join("level.scene.json"), "{}").unwrap();
        fs::write(
            directory.join("build").join("release").join(cli_file_name()),
            "not really a binary",
        )
        .unwrap();
        directory
    }

    #[test]
    fn opens_and_lists_projects() {
        let root = scratch_project("list");
        let project = Project::open(&root).unwrap();
        assert_eq!(project.name(), root.file_name().unwrap().to_string_lossy());

        let tree = project.tree();
        let names: Vec<&str> = tree.iter().map(|entry| entry.name.as_str()).collect();
        assert!(names.contains(&"src"));
        assert!(names.contains(&"main.cpp"));
        assert!(names.contains(&"level.scene.json"));
        // Build output is hidden from the browser.
        assert!(!names.contains(&"release"));

        let scenes = project.scenes();
        assert_eq!(scenes.len(), 1);
        assert!(scenes[0].ends_with("level.scene.json"));

        let sources = project.sources();
        assert!(sources.iter().any(|path| path.ends_with("main.cpp")));
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn confines_paths_to_the_project() {
        let root = scratch_project("confine");
        let project = Project::open(&root).unwrap();
        assert!(project.resolve("assets/level.scene.json").is_ok());
        assert!(project.resolve("../outside.json").is_err());
        let absolute_outside = std::env::temp_dir().join("neon-outside.json");
        assert!(project.resolve(&absolute_outside).is_err());
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn finds_the_cli_in_build_directories() {
        let root = scratch_project("cli");
        let project = Project::open(&root).unwrap();
        let found = project.find_cli(None);
        assert!(
            found.is_some(),
            "expected to find build/release/{}",
            cli_file_name()
        );
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn discovers_the_project_root_from_a_subdirectory() {
        let root = scratch_project("discover");
        let project = Project::discover(root.join("src")).unwrap();
        assert_eq!(project.root(), fs::canonicalize(&root).unwrap());
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn renders_relative_paths() {
        let root = scratch_project("relative");
        let project = Project::open(&root).unwrap();
        let relative = project.relative(root.join("src").join("main.cpp"));
        assert_eq!(relative, "src/main.cpp");
        fs::remove_dir_all(&root).unwrap();
    }
}
