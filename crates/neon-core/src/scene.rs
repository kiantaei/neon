//! The `neon.scene` document model.
//!
//! The format is defined by the C++ engine (`engine/scene/scene.cpp`):
//!
//! ```json
//! {
//!   "format": "neon.scene",
//!   "version": 1,
//!   "name": "MyLevel",
//!   "entities": [
//!     {
//!       "handle": "1",
//!       "name": "Cube",
//!       "transform": {
//!         "position": [0.0, 0.0, 0.0],
//!         "rotation": [0.0, 0.0, 0.0, 1.0],
//!         "scale": [1.0, 1.0, 1.0]
//!       }
//!     }
//!   ]
//! }
//! ```
//!
//! Unknown keys are preserved verbatim so that editing a scene in the IDE never
//! silently drops data the engine or a future version understands.

use std::fs;
use std::io;
use std::path::{Path, PathBuf};

use crate::json::Json;

/// The scene format identifier written by the engine.
pub const SCENE_FORMAT: &str = "neon.scene";
/// The scene format version written by the engine.
pub const SCENE_VERSION: i64 = 1;
/// Maximum length of an entity name accepted by the editor.
pub const MAX_NAME_LEN: usize = 64;

/// Position, rotation quaternion `[x, y, z, w]` and scale of an entity.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Transform {
    /// World position.
    pub position: [f32; 3],
    /// Rotation as a unit quaternion.
    pub rotation: [f32; 4],
    /// Per-axis scale.
    pub scale: [f32; 3],
}

impl Default for Transform {
    fn default() -> Self {
        Self {
            position: [0.0, 0.0, 0.0],
            rotation: [0.0, 0.0, 0.0, 1.0],
            scale: [1.0, 1.0, 1.0],
        }
    }
}

impl Transform {
    /// Builds a transform from a translation only.
    pub fn from_position(position: [f32; 3]) -> Self {
        Self {
            position,
            ..Self::default()
        }
    }

    /// `true` when every component is finite.
    pub fn is_finite(&self) -> bool {
        self.position.iter().all(|value| value.is_finite())
            && self.rotation.iter().all(|value| value.is_finite())
            && self.scale.iter().all(|value| value.is_finite())
    }

    /// Reads a transform object, rejecting malformed vectors.
    pub fn from_json(value: &Json) -> Option<Self> {
        let position = value.get("position").and_then(Json::as_vec_n::<3>)?;
        let rotation = value.get("rotation").and_then(Json::as_vec_n::<4>)?;
        let scale = value.get("scale").and_then(Json::as_vec_n::<3>)?;
        let transform = Self {
            position,
            rotation,
            scale,
        };
        transform.is_finite().then_some(transform)
    }

    /// Converts the transform to pretty-printed JSON.
    pub fn to_json(self) -> Json {
        Json::obj([
            ("position", vector(&self.position)),
            ("rotation", vector(&self.rotation)),
            ("scale", vector(&self.scale)),
        ])
    }

    /// One-line summary used by the IDE inspector: `0.0, 1.5, -2.0`.
    pub fn position_summary(self) -> String {
        format!(
            "{:.2}, {:.2}, {:.2}",
            self.position[0], self.position[1], self.position[2]
        )
    }
}

fn vector(values: &[f32]) -> Json {
    Json::Array(
        values
            .iter()
            .map(|value| Json::number(*value as f64))
            .collect(),
    )
}

/// A single scene entity.
#[derive(Clone, Debug, PartialEq)]
pub struct Entity {
    /// Stable identifier used by tools; the engine regenerates handles on load.
    pub handle: String,
    /// Entity name, unique inside a scene.
    pub name: String,
    /// Local transform.
    pub transform: Transform,
    /// Whether the source document carried an explicit `transform` object.
    pub has_transform: bool,
    /// Keys this tooling does not model, preserved on save.
    pub extra: Vec<(String, Json)>,
}

impl Entity {
    /// Creates an entity with the default transform.
    pub fn new(handle: impl Into<String>, name: impl Into<String>) -> Self {
        Self {
            handle: handle.into(),
            name: name.into(),
            transform: Transform::default(),
            has_transform: true,
            extra: Vec::new(),
        }
    }

    /// Reads an entity from JSON.
    pub fn from_json(value: &Json) -> Result<Self, String> {
        let object = value
            .as_object()
            .ok_or_else(|| "entity must be an object".to_string())?;

        let mut handle = None;
        let mut name = None;
        let mut transform = None;
        let mut has_transform = false;
        let mut extra = Vec::new();

        for (key, item) in object {
            match key.as_str() {
                "handle" => handle = Some(item.to_display_string()),
                "name" => {
                    let text = item
                        .as_str()
                        .ok_or_else(|| "entity name must be a string".to_string())?;
                    name = Some(text.to_string());
                }
                "transform" => {
                    has_transform = true;
                    transform = Some(
                        Transform::from_json(item)
                            .ok_or_else(|| "invalid entity transform".to_string())?,
                    );
                }
                _ => extra.push((key.clone(), item.clone())),
            }
        }

        Ok(Self {
            handle: handle.unwrap_or_else(|| "0".to_string()),
            name: name.unwrap_or_default(),
            transform: transform.unwrap_or_default(),
            has_transform,
            extra,
        })
    }

    /// Serialises the entity, preserving unmodelled keys after the known ones.
    pub fn to_json(&self) -> Json {
        let mut object = Json::obj([
            ("handle", Json::from(self.handle.as_str())),
            ("name", Json::from(self.name.as_str())),
        ]);
        if self.has_transform {
            object.set("transform", self.transform.to_json());
        }
        for (key, value) in &self.extra {
            if object.get(key).is_none() {
                object.set(key, value.clone());
            }
        }
        object
    }
}

/// Sibling temporary path used for atomic writes.
fn temporary_path(path: &Path) -> PathBuf {
    let name = path
        .file_name()
        .map(|name| name.to_string_lossy().into_owned())
        .unwrap_or_else(|| "scene.json".to_string());
    path.with_file_name(format!(".{name}.tmp"))
}

/// A complete `neon.scene` document.
#[derive(Clone, Debug, PartialEq)]
pub struct Scene {
    /// Scene name.
    pub name: String,
    /// Entities in document order.
    pub entities: Vec<Entity>,
    /// Top-level keys this tooling does not model, preserved on save.
    pub extra: Vec<(String, Json)>,
    /// Where the scene was loaded from, when known.
    pub path: Option<PathBuf>,
}

impl Scene {
    /// Creates an empty scene with the given name.
    pub fn new(name: impl Into<String>) -> Self {
        Self {
            name: name.into(),
            entities: Vec::new(),
            extra: Vec::new(),
            path: None,
        }
    }

    /// Loads a scene from disk.
    pub fn load(path: impl AsRef<Path>) -> Result<Self, String> {
        let path = path.as_ref();
        let text = fs::read_to_string(path)
            .map_err(|error| format!("could not read {}: {error}", path.display()))?;
        let mut scene = Self::parse(&text)?;
        scene.path = Some(path.to_path_buf());
        Ok(scene)
    }

    /// Parses a scene document.
    pub fn parse(text: &str) -> Result<Self, String> {
        let value = Json::parse(text).map_err(|error| format!("invalid JSON: {error}"))?;
        Self::from_json(&value)
    }

    /// Builds a scene from an already parsed document.
    pub fn from_json(value: &Json) -> Result<Self, String> {
        if value.as_object().is_none() {
            return Err("scene root must be an object".to_string());
        }
        if value.get("format").and_then(Json::as_str) != Some(SCENE_FORMAT) {
            return Err(format!("not a {SCENE_FORMAT} document"));
        }
        if value.get("version").and_then(Json::as_i64) != Some(SCENE_VERSION) {
            return Err(format!("unsupported scene version (expected {SCENE_VERSION})"));
        }
        let name = value
            .get("name")
            .and_then(Json::as_str)
            .ok_or_else(|| "scene name must be a string".to_string())?;
        if name.trim().is_empty() {
            return Err("scene name cannot be empty".to_string());
        }
        let entities = match value.get("entities") {
            Some(Json::Array(items)) => items,
            Some(_) => return Err("scene entities must be an array".to_string()),
            None => return Err("scene entities must be an array".to_string()),
        };

        let mut parsed = Vec::with_capacity(entities.len());
        for item in entities {
            parsed.push(Entity::from_json(item)?);
        }

        let mut extra = Vec::new();
        if let Some(object) = value.as_object() {
            for (key, item) in object {
                if !matches!(key.as_str(), "format" | "version" | "name" | "entities") {
                    extra.push((key.clone(), item.clone()));
                }
            }
        }

        let scene = Self {
            name: name.to_string(),
            entities: parsed,
            extra,
            path: None,
        };
        let problems = scene.validate();
        if let Some(first) = problems.first() {
            return Err(first.clone());
        }
        Ok(scene)
    }

    /// Serialises the scene to a JSON value.
    pub fn to_json(&self) -> Json {
        let mut root = Json::obj([
            ("format", Json::from(SCENE_FORMAT)),
            ("version", Json::from(SCENE_VERSION)),
            ("name", Json::from(self.name.as_str())),
        ]);
        let entities = Json::Array(self.entities.iter().map(Entity::to_json).collect());
        root.set("entities", entities);
        for (key, value) in &self.extra {
            if root.get(key).is_none() {
                root.set(key, value.clone());
            }
        }
        root
    }

    /// Pretty JSON, exactly like `neon scene create` writes it.
    pub fn to_pretty_string(&self) -> String {
        format!("{}\n", self.to_json().to_pretty_string())
    }

    /// Writes the scene through a temporary file and an atomic rename.
    pub fn save_atomic(&self, path: impl AsRef<Path>) -> io::Result<()> {
        let path = path.as_ref();
        if let Some(parent) = path.parent() {
            if !parent.as_os_str().is_empty() {
                fs::create_dir_all(parent)?;
            }
        }
        let temporary = temporary_path(path);
        fs::write(&temporary, self.to_pretty_string())?;
        fs::rename(&temporary, path)?;
        Ok(())
    }

    /// Validation that mirrors the engine's loader rules.
    pub fn validate(&self) -> Vec<String> {
        let mut problems = Vec::new();
        if self.name.trim().is_empty() {
            problems.push("scene name cannot be empty".to_string());
        }
        if self.name.chars().count() > 128 {
            problems.push("scene name is longer than 128 characters".to_string());
        }
        let mut seen_names: Vec<&str> = Vec::new();
        let mut seen_handles: Vec<&str> = Vec::new();
        for (index, entity) in self.entities.iter().enumerate() {
            if entity.name.trim().is_empty() {
                problems.push(format!("entity #{index} has an empty name"));
            }
            if entity.name.chars().count() > MAX_NAME_LEN {
                problems.push(format!(
                    "entity '{}' name is longer than {MAX_NAME_LEN} characters",
                    entity.name
                ));
            }
            if entity.name.chars().any(|ch| ch.is_control()) {
                problems.push(format!(
                    "entity '{}' name contains control characters",
                    entity.name
                ));
            }
            if seen_names.contains(&entity.name.as_str()) {
                problems.push(format!("duplicate entity name: {}", entity.name));
            } else {
                seen_names.push(&entity.name);
            }
            if entity.handle.trim().is_empty() {
                problems.push(format!("entity '{}' has an empty handle", entity.name));
            }
            if seen_handles.contains(&entity.handle.as_str()) {
                problems.push(format!("duplicate entity handle: {}", entity.handle));
            } else {
                seen_handles.push(&entity.handle);
            }
            if !entity.transform.is_finite() {
                problems.push(format!(
                    "entity '{}' has a non-finite transform",
                    entity.name
                ));
            }
            if entity.transform.scale.iter().any(|value| *value == 0.0) {
                problems.push(format!(
                    "entity '{}' has a zero scale on some axis",
                    entity.name
                ));
            }
        }
        problems
    }

    /// Finds an entity by handle.
    pub fn find(&self, handle: &str) -> Option<&Entity> {
        self.entities.iter().find(|entity| entity.handle == handle)
    }

    /// Finds an entity index by handle.
    pub fn index_of(&self, handle: &str) -> Option<usize> {
        self.entities
            .iter()
            .position(|entity| entity.handle == handle)
    }

    /// Allocates the next free handle, matching the MCP server's behaviour of
    /// `max(numeric handles) + 1`.
    pub fn next_handle(&self) -> String {
        let maximum = self
            .entities
            .iter()
            .filter_map(|entity| entity.handle.parse::<u64>().ok())
            .max()
            .unwrap_or(0);
        (maximum + 1).to_string()
    }

    /// Adds an entity and returns its handle.
    pub fn add_entity(&mut self, name: impl Into<String>, transform: Transform) -> String {
        let handle = self.next_handle();
        let mut entity = Entity::new(handle.clone(), name);
        entity.transform = transform;
        self.entities.push(entity);
        handle
    }

    /// Removes an entity by handle. Returns `true` when something was removed.
    pub fn remove_entity(&mut self, handle: &str) -> bool {
        match self.index_of(handle) {
            Some(index) => {
                self.entities.remove(index);
                true
            }
            None => false,
        }
    }

    /// Renames an entity, rejecting empty or control-character names.
    pub fn rename_entity(&mut self, handle: &str, name: &str) -> Result<(), String> {
        if name.trim().is_empty() {
            return Err("name cannot be empty".to_string());
        }
        if name.chars().count() > MAX_NAME_LEN {
            return Err(format!("name must be at most {MAX_NAME_LEN} characters"));
        }
        if name.chars().any(|ch| ch.is_control()) {
            return Err("name must not contain control characters".to_string());
        }
        if self
            .entities
            .iter()
            .any(|entity| entity.name == name && entity.handle != handle)
        {
            return Err(format!("another entity is already called '{name}'"));
        }
        match self.entities.iter_mut().find(|entity| entity.handle == handle) {
            Some(entity) => {
                entity.name = name.to_string();
                Ok(())
            }
            None => Err(format!("no entity with handle {handle}")),
        }
    }

    /// Replaces the transform of one entity.
    pub fn set_transform(&mut self, handle: &str, transform: Transform) -> Result<(), String> {
        if !transform.is_finite() {
            return Err("transform contains a non-finite number".to_string());
        }
        match self.entities.iter_mut().find(|entity| entity.handle == handle) {
            Some(entity) => {
                entity.transform = transform;
                entity.has_transform = true;
                Ok(())
            }
            None => Err(format!("no entity with handle {handle}")),
        }
    }

    /// Total number of entities.
    pub fn len(&self) -> usize {
        self.entities.len()
    }

    /// `true` when the scene has no entities.
    pub fn is_empty(&self) -> bool {
        self.entities.is_empty()
    }

    /// Axis-aligned bounds of all entity positions, used to frame the viewport.
    pub fn position_bounds(&self) -> Option<([f32; 3], [f32; 3])> {
        let mut minimum = [f32::MAX; 3];
        let mut maximum = [f32::MIN; 3];
        let mut any = false;
        for entity in &self.entities {
            any = true;
            for axis in 0..3 {
                minimum[axis] = minimum[axis].min(entity.transform.position[axis]);
                maximum[axis] = maximum[axis].max(entity.transform.position[axis]);
            }
        }
        any.then_some((minimum, maximum))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const SAMPLE: &str = r#"{
        "format": "neon.scene",
        "version": 1,
        "name": "Demo",
        "entities": [
            {
                "handle": "1",
                "name": "Cube",
                "transform": {
                    "position": [1.0, 2.0, 3.0],
                    "rotation": [0.0, 0.0, 0.0, 1.0],
                    "scale": [1.0, 1.0, 1.0]
                }
            }
        ]
    }"#;

    #[test]
    fn parses_engine_documents() {
        let scene = Scene::parse(SAMPLE).unwrap();
        assert_eq!(scene.name, "Demo");
        assert_eq!(scene.entities.len(), 1);
        assert_eq!(scene.entities[0].name, "Cube");
        assert_eq!(scene.entities[0].transform.position, [1.0, 2.0, 3.0]);
    }

    #[test]
    fn round_trips_without_losing_fields() {
        let scene = Scene::parse(SAMPLE).unwrap();
        let text = scene.to_pretty_string();
        let again = Scene::parse(&text).unwrap();
        assert_eq!(scene, again);
    }

    #[test]
    fn preserves_unknown_keys() {
        let source = r#"{"format":"neon.scene","version":1,"name":"X","entities":[{"handle":"7","name":"A","transform":{"position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]},"tint":[1,0,0]}],"skybox":"night"}"#;
        let scene = Scene::parse(source).unwrap();
        let text = scene.to_pretty_string();
        assert!(text.contains("\"tint\""));
        assert!(text.contains("\"skybox\""));
        let again = Scene::parse(&text).unwrap();
        assert_eq!(again.extra.len(), 1);
        assert_eq!(again.entities[0].extra.len(), 1);
    }

    #[test]
    fn rejects_wrong_format() {
        let error = Scene::parse(r#"{"format":"neon.render","version":1,"name":"X","entities":[]}"#)
            .unwrap_err();
        assert!(error.contains("neon.scene"));
    }

    #[test]
    fn allocates_and_removes_handles() {
        let mut scene = Scene::new("Test");
        let first = scene.add_entity("A", Transform::default());
        let second = scene.add_entity("B", Transform::from_position([1.0, 0.0, 0.0]));
        assert_eq!(first, "1");
        assert_eq!(second, "2");
        assert!(scene.remove_entity(&first));
        assert!(!scene.remove_entity(&first));
        assert_eq!(scene.next_handle(), "3");
    }

    #[test]
    fn validates_duplicates_and_names() {
        let mut scene = Scene::new("Test");
        scene.add_entity("A", Transform::default());
        scene.add_entity("A", Transform::default());
        let problems = scene.validate();
        assert!(problems.iter().any(|p| p.contains("duplicate entity name")));
        assert!(scene.rename_entity("1", "B").is_ok());
        assert!(scene.rename_entity("1", "A").is_err());
        assert!(scene.rename_entity("1", "").is_err());
        assert!(scene.rename_entity("nope", "C").is_err());
    }

    #[test]
    fn transforms_must_be_finite() {
        let mut scene = Scene::new("Test");
        scene.add_entity("A", Transform::default());
        let mut transform = Transform::default();
        transform.position[0] = f32::INFINITY;
        assert!(scene.set_transform("1", transform).is_err());
        assert!(scene.set_transform("1", Transform::from_position([1.0, 2.0, 3.0])).is_ok());
    }

    #[test]
    fn saves_and_loads_atomically() {
        let directory = std::env::temp_dir().join(format!(
            "neon-scene-test-{}-{:?}",
            std::process::id(),
            std::thread::current().id()
        ));
        std::fs::create_dir_all(&directory).unwrap();
        let path = directory.join("level.scene.json");
        let mut scene = Scene::new("Level");
        scene.add_entity("Cube", Transform::default());
        scene.save_atomic(&path).unwrap();
        let loaded = Scene::load(&path).unwrap();
        assert_eq!(loaded.name, "Level");
        assert_eq!(loaded.entities.len(), 1);
        assert_eq!(loaded.path.as_deref(), Some(path.as_path()));
        std::fs::remove_dir_all(&directory).unwrap();
    }

    #[test]
    fn computes_bounds() {
        let mut scene = Scene::new("Bounds");
        scene.add_entity("A", Transform::from_position([-1.0, 0.0, 2.0]));
        scene.add_entity("B", Transform::from_position([3.0, 4.0, -5.0]));
        let (minimum, maximum) = scene.position_bounds().unwrap();
        assert_eq!(minimum, [-1.0, 0.0, -5.0]);
        assert_eq!(maximum, [3.0, 4.0, 2.0]);
    }
}
