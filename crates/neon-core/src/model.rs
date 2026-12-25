//! `.model.json` documents — the thing the in-IDE modeler edits.
//!
//! A model document is a small scene graph of procedural primitives with
//! transforms and materials. It renders live inside the IDE and exports to
//! Wavefront OBJ + MTL, which is the format the C++ engine already imports, so
//! modelling never needs a second application.

use std::io;
use std::path::{Path, PathBuf};

use crate::json::Json;
use crate::mesh::{primitive, Mesh, PrimitiveKind};
use crate::render::{self, Instance, Material, Scene};
use crate::viewport::Vec3;

/// One primitive in the model, with its transform and material.
#[derive(Clone, Debug, PartialEq)]
pub struct Node {
    /// Unique display name.
    pub name: String,
    /// Shape to generate.
    pub kind: PrimitiveKind,
    /// Translation.
    pub position: [f32; 3],
    /// Rotation quaternion `[x, y, z, w]`.
    pub rotation: [f32; 4],
    /// Per-axis scale.
    pub scale: [f32; 3],
    /// Linear base colour.
    pub color: [f32; 3],
    /// Micro-roughness `0..=1`.
    pub roughness: f32,
    /// Metallic hint `0..=1`.
    pub metallic: f32,
    /// Subdivision level for the generated mesh.
    pub detail: u32,
    /// Whether the node takes part in the render and the export.
    pub visible: bool,
}

impl Node {
    /// A visible, unit-scaled node of `kind`.
    pub fn new(name: impl Into<String>, kind: PrimitiveKind) -> Self {
        Self {
            name: name.into(),
            kind,
            position: [0.0, 0.0, 0.0],
            rotation: [0.0, 0.0, 0.0, 1.0],
            scale: [1.0, 1.0, 1.0],
            color: [0.72, 0.76, 0.82],
            roughness: 0.45,
            metallic: 0.0,
            detail: 16,
            visible: true,
        }
    }

    /// Builder: position.
    pub fn at(mut self, position: [f32; 3]) -> Self {
        self.position = position;
        self
    }

    /// Builder: uniform scale.
    pub fn sized(mut self, scale: [f32; 3]) -> Self {
        self.scale = scale;
        self
    }

    /// Builder: colour.
    pub fn coloured(mut self, color: [f32; 3]) -> Self {
        self.color = color;
        self
    }

    /// Builder: roughness.
    pub fn rough(mut self, roughness: f32) -> Self {
        self.roughness = roughness.clamp(0.02, 1.0);
        self
    }

    /// The generated, transformed mesh for this node.
    pub fn mesh(&self) -> Mesh {
        let mut mesh = primitive(self.kind, self.detail);
        mesh.name = self.name.clone();
        mesh.transformed(
            Vec3::new(self.position[0], self.position[1], self.position[2]),
            self.rotation,
            Vec3::new(self.scale[0], self.scale[1], self.scale[2]),
        )
    }

    /// The renderer material for this node.
    pub fn material(&self) -> Material {
        Material::new(self.color)
            .with_roughness(self.roughness)
            .with_metallic(self.metallic)
    }

    /// Serialises the node.
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("name", Json::from(self.name.as_str())),
            ("primitive", Json::from(self.kind.as_str())),
            ("position", numbers(&self.position)),
            ("rotation", numbers(&self.rotation)),
            ("scale", numbers(&self.scale)),
            ("color", numbers(&self.color)),
            ("roughness", Json::number(self.roughness as f64)),
            ("metallic", Json::number(self.metallic as f64)),
            ("detail", Json::number(self.detail as f64)),
            ("visible", Json::Bool(self.visible)),
        ])
    }

    /// Parses a node, filling defaults for anything missing.
    pub fn from_json(value: &Json) -> Option<Self> {
        let kind = PrimitiveKind::parse(value.get("primitive")?.as_str()?)?;
        let name = value
            .get("name")
            .and_then(Json::as_str)
            .unwrap_or(kind.as_str())
            .to_string();
        let mut node = Node::new(name, kind);
        if let Some(position) = value.get("position").and_then(Json::as_vec_n::<3>) {
            node.position = position;
        }
        if let Some(rotation) = value.get("rotation").and_then(Json::as_vec_n::<4>) {
            node.rotation = rotation;
        }
        if let Some(scale) = value.get("scale").and_then(Json::as_vec_n::<3>) {
            node.scale = scale;
        }
        if let Some(color) = value.get("color").and_then(Json::as_vec_n::<3>) {
            node.color = color;
        }
        if let Some(roughness) = value.get("roughness").and_then(Json::as_f32) {
            node.roughness = roughness.clamp(0.02, 1.0);
        }
        if let Some(metallic) = value.get("metallic").and_then(Json::as_f32) {
            node.metallic = metallic.clamp(0.0, 1.0);
        }
        if let Some(detail) = value.get("detail").and_then(Json::as_usize) {
            node.detail = detail.clamp(3, 64) as u32;
        }
        if let Some(visible) = value.get("visible").and_then(Json::as_bool) {
            node.visible = visible;
        }
        Some(node)
    }
}

/// A model document: named nodes the modeler can edit.
#[derive(Clone, Debug, PartialEq)]
pub struct ModelDocument {
    /// Document name; also the OBJ object prefix.
    pub name: String,
    /// Nodes in authoring order.
    pub nodes: Vec<Node>,
}

impl Default for ModelDocument {
    fn default() -> Self {
        Self::new("model")
    }
}

impl ModelDocument {
    /// An empty document.
    pub fn new(name: impl Into<String>) -> Self {
        Self {
            name: name.into(),
            nodes: Vec::new(),
        }
    }

    /// A small starter model: a plinth, a sphere and a torus.
    pub fn starter(name: impl Into<String>) -> Self {
        let mut document = Self::new(name);
        document.nodes.push(
            Node::new("plinth", PrimitiveKind::Box)
                .at([0.0, -0.5, 0.0])
                .sized([2.4, 0.4, 2.4])
                .coloured([0.30, 0.33, 0.38])
                .rough(0.8),
        );
        document.nodes.push(
            Node::new("dome", PrimitiveKind::Sphere)
                .at([0.0, 0.4, 0.0])
                .sized([1.3, 1.3, 1.3])
                .coloured([0.85, 0.55, 0.25])
                .rough(0.25),
        );
        document.nodes.push(
            Node::new("ring", PrimitiveKind::Torus)
                .at([0.0, 1.5, 0.0])
                .sized([1.7, 1.7, 1.7])
                .coloured([0.35, 0.75, 0.95])
                .rough(0.2),
        );
        document
    }

    /// Adds a node and returns its index.
    pub fn add(&mut self, node: Node) -> usize {
        self.nodes.push(node);
        self.nodes.len() - 1
    }

    /// Adds a primitive with a unique name (`Box`, `Box 2`, …).
    pub fn add_primitive(&mut self, kind: PrimitiveKind) -> usize {
        let name = self.unique_name(kind.as_str());
        let mut node = Node::new(name, kind);
        if kind == PrimitiveKind::Plane {
            node.scale = [6.0, 1.0, 6.0];
        }
        self.add(node)
    }

    /// A name based on `base` that is not used yet.
    pub fn unique_name(&self, base: &str) -> String {
        let mut candidate = base.to_string();
        let mut counter = 2;
        while self.nodes.iter().any(|node| node.name == candidate) {
            candidate = format!("{base} {counter}");
            counter += 1;
        }
        candidate
    }

    /// Removes a node, returning it when the index existed.
    pub fn remove(&mut self, index: usize) -> Option<Node> {
        if index < self.nodes.len() {
            Some(self.nodes.remove(index))
        } else {
            None
        }
    }

    /// Duplicates a node (offset slightly) and returns the new index.
    pub fn duplicate(&mut self, index: usize) -> Option<usize> {
        let source = self.nodes.get(index)?.clone();
        let name = self.unique_name(&source.name);
        let mut copy = source;
        copy.name = name;
        copy.position[0] += 0.5;
        Some(self.add(copy))
    }

    /// Mutable access to one node.
    pub fn node_mut(&mut self, index: usize) -> Option<&mut Node> {
        self.nodes.get_mut(index)
    }

    /// Moves one node along `axis` (0 = x, 1 = y, 2 = z).
    pub fn nudge(&mut self, index: usize, axis: usize, delta: f32) -> bool {
        let Some(node) = self.nodes.get_mut(index) else {
            return false;
        };
        if axis > 2 {
            return false;
        }
        node.position[axis] += delta;
        true
    }

    /// Scales one node uniformly by `factor`, clamped to a sane range.
    pub fn scale_by(&mut self, index: usize, factor: f32) -> bool {
        let Some(node) = self.nodes.get_mut(index) else {
            return false;
        };
        for axis in 0..3 {
            node.scale[axis] = (node.scale[axis] * factor).clamp(0.05, 64.0);
        }
        true
    }

    /// Combined bounds of the visible nodes.
    pub fn bounds(&self) -> Option<(Vec3, Vec3)> {
        let mut minimum: Option<Vec3> = None;
        let mut maximum: Option<Vec3> = None;
        for node in self.nodes.iter().filter(|node| node.visible) {
            let Some((local_minimum, local_maximum)) = node.mesh().bounds() else {
                continue;
            };
            minimum = Some(match minimum {
                None => local_minimum,
                Some(value) => Vec3::new(
                    value.x.min(local_minimum.x),
                    value.y.min(local_minimum.y),
                    value.z.min(local_minimum.z),
                ),
            });
            maximum = Some(match maximum {
                None => local_maximum,
                Some(value) => Vec3::new(
                    value.x.max(local_maximum.x),
                    value.y.max(local_maximum.y),
                    value.z.max(local_maximum.z),
                ),
            });
        }
        Some((minimum?, maximum?))
    }

    /// Triangles across every visible node.
    pub fn triangles(&self) -> usize {
        self.nodes
            .iter()
            .filter(|node| node.visible)
            .map(|node| node.mesh().triangles())
            .sum()
    }

    /// Vertices across every visible node.
    pub fn vertices(&self) -> usize {
        self.nodes
            .iter()
            .filter(|node| node.visible)
            .map(|node| node.mesh().vertices.len())
            .sum()
    }

    /// Builds the renderer scene for this document.
    pub fn render_scene(&self) -> Scene {
        let mut scene = Scene::new();
        for node in self.nodes.iter().filter(|node| node.visible) {
            let index = scene.add_mesh(primitive(node.kind, node.detail));
            let instance = Instance::new(
                index,
                Vec3::new(node.position[0], node.position[1], node.position[2]),
            )
            .with_rotation(node.rotation)
            .with_scale(Vec3::new(node.scale[0], node.scale[1], node.scale[2]))
            .with_material(node.material());
            scene.add_instance(instance);
        }
        scene
    }

    /// Serialises the document.
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", Json::from("neon.model")),
            ("version", Json::number(1.0)),
            ("name", Json::from(self.name.as_str())),
            (
                "nodes",
                Json::Array(self.nodes.iter().map(Node::to_json).collect()),
            ),
        ])
    }

    /// Parses a document.
    pub fn from_json(value: &Json) -> Result<Self, String> {
        let format = value.get("format").and_then(Json::as_str).unwrap_or("");
        if !format.is_empty() && format != "neon.model" {
            return Err(format!("unsupported model format '{format}'"));
        }
        let version = value.get("version").and_then(Json::as_i64).unwrap_or(1);
        if version != 1 {
            return Err(format!("unsupported model version {version}"));
        }
        let name = value
            .get("name")
            .and_then(Json::as_str)
            .unwrap_or("model")
            .to_string();
        let mut document = Self::new(name);
        let nodes = value
            .get("nodes")
            .and_then(Json::as_array)
            .ok_or_else(|| "model has no nodes array".to_string())?;
        for value in nodes {
            let node = Node::from_json(value)
                .ok_or_else(|| "model node is missing a valid 'primitive'".to_string())?;
            document.add(node);
        }
        Ok(document)
    }

    /// Reads a document from disk.
    pub fn load(path: impl AsRef<Path>) -> Result<Self, String> {
        let path = path.as_ref();
        let text = std::fs::read_to_string(path)
            .map_err(|error| format!("cannot read {}: {error}", path.display()))?;
        let json = Json::parse(&text).map_err(|error| format!("{}: {error}", path.display()))?;
        Self::from_json(&json)
    }

    /// Writes the document atomically.
    pub fn save(&self, path: impl AsRef<Path>) -> io::Result<()> {
        let path = path.as_ref();
        if let Some(parent) = path.parent() {
            if !parent.as_os_str().is_empty() {
                std::fs::create_dir_all(parent)?;
            }
        }
        let temporary = path.with_extension("model.json.tmp");
        std::fs::write(&temporary, self.to_json().to_pretty_string())?;
        std::fs::rename(&temporary, path)
    }

    /// Object name of the exported mesh.
    fn object_name(&self) -> String {
        sanitize(&self.name)
    }

    /// Exports the visible nodes as Wavefront OBJ plus a sibling MTL file.
    ///
    /// Returns `(obj_path, mtl_path, triangles)`.
    pub fn export_obj(&self, path: impl AsRef<Path>) -> io::Result<(PathBuf, PathBuf, usize)> {
        let path = path.as_ref().to_path_buf();
        if let Some(parent) = path.parent() {
            if !parent.as_os_str().is_empty() {
                std::fs::create_dir_all(parent)?;
            }
        }
        let material_path = path.with_extension("mtl");
        let material_name = material_path
            .file_name()
            .map(|name| name.to_string_lossy().into_owned())
            .unwrap_or_else(|| "model.mtl".to_string());

        let mut obj = String::new();
        obj.push_str("# NEON model export\n");
        obj.push_str(&format!("mtllib {material_name}\n"));
        obj.push_str(&format!("o {}\n", self.object_name()));

        let mut vertices: usize = 0;
        let mut triangles = 0usize;
        for (index, node) in self.nodes.iter().enumerate() {
            if !node.visible {
                continue;
            }
            let mesh = node.mesh();
            obj.push_str(&format!("g {}_node{}\n", sanitize(&node.name), index));
            for vertex in &mesh.vertices {
                obj.push_str(&format!(
                    "v {:.4} {:.4} {:.4}\n",
                    vertex.position.x, vertex.position.y, vertex.position.z
                ));
            }
            for vertex in &mesh.vertices {
                obj.push_str(&format!(
                    "vn {:.4} {:.4} {:.4}\n",
                    vertex.normal.x, vertex.normal.y, vertex.normal.z
                ));
            }
            obj.push_str(&format!("usemtl {}\n", sanitize(&node.name)));
            for face in mesh.indices.chunks(3) {
                if face.len() < 3 {
                    break;
                }
                let a = vertices + face[0] as usize + 1;
                let b = vertices + face[1] as usize + 1;
                let c = vertices + face[2] as usize + 1;
                obj.push_str(&format!("f {a}//{a} {b}//{b} {c}//{c}\n"));
                triangles += 1;
            }
            vertices += mesh.vertices.len();
        }

        let mut mtl = String::new();
        mtl.push_str("# NEON model materials\n");
        for node in self.nodes.iter().filter(|node| node.visible) {
            mtl.push_str(&format!("newmtl {}\n", sanitize(&node.name)));
            mtl.push_str(&format!(
                "Kd {:.4} {:.4} {:.4}\n",
                node.color[0], node.color[1], node.color[2]
            ));
            mtl.push_str(&format!(
                "Ks {:.4} {:.4} {:.4}\n",
                1.0 - node.roughness,
                1.0 - node.roughness,
                1.0 - node.roughness
            ));
            mtl.push_str(&format!("Ns {:.2}\n", (1.0 - node.roughness) * 200.0));
            mtl.push_str("illum 2\n\n");
        }

        std::fs::write(&path, obj)?;
        std::fs::write(&material_path, mtl)?;
        Ok((path, material_path, triangles))
    }

    /// Renders a preview frame of the whole model.
    pub fn render_preview(&self, settings: render::Settings) -> render::Frame {
        let scene = self.render_scene();
        let mut camera = crate::viewport::Camera::default();
        if let Some((minimum, maximum)) = self.bounds() {
            camera.frame(minimum, maximum);
        }
        render::render(&scene, &camera, settings)
    }
}

fn numbers<const N: usize>(values: &[f32; N]) -> Json {
    Json::Array(
        values
            .iter()
            .map(|value| Json::number(*value as f64))
            .collect(),
    )
}

/// Makes a string safe for OBJ group and material names.
fn sanitize(name: &str) -> String {
    let mut result: String = name
        .chars()
        .map(|character| {
            if character.is_ascii_alphanumeric() || character == '_' {
                character
            } else {
                '_'
            }
        })
        .collect();
    if result.is_empty() {
        result.push_str("node");
    }
    result
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn starter_document_has_geometry() {
        let document = ModelDocument::starter("demo");
        assert_eq!(document.nodes.len(), 3);
        assert!(document.triangles() > 100);
        assert!(document.vertices() > 100);
        let (minimum, maximum) = document.bounds().unwrap();
        assert!(minimum.y < maximum.y);
    }

    #[test]
    fn adding_primitives_keeps_names_unique() {
        let mut document = ModelDocument::new("draft");
        let first = document.add_primitive(PrimitiveKind::Box);
        let second = document.add_primitive(PrimitiveKind::Box);
        assert_eq!(document.nodes[first].name, "box");
        assert_eq!(document.nodes[second].name, "box 2");
    }

    #[test]
    fn duplicate_and_remove_track_the_node_list() {
        let mut document = ModelDocument::starter("demo");
        let copy = document.duplicate(0).unwrap();
        assert_eq!(document.nodes.len(), 4);
        assert_ne!(document.nodes[copy].name, document.nodes[0].name);
        assert!(document.remove(0).is_some());
        assert_eq!(document.nodes.len(), 3);
        assert!(document.remove(99).is_none());
    }

    #[test]
    fn nudging_moves_one_axis() {
        let mut document = ModelDocument::new("nudge");
        let index = document.add_primitive(PrimitiveKind::Sphere);
        assert!(document.nudge(index, 1, 2.5));
        assert_eq!(document.nodes[index].position[1], 2.5);
        assert!(!document.nudge(index, 9, 1.0));
        assert!(!document.nudge(99, 0, 1.0));
    }

    #[test]
    fn documents_round_trip_through_json() {
        let document = ModelDocument::starter("round trip");
        let text = document.to_json().to_pretty_string();
        let parsed = Json::parse(&text).unwrap();
        let restored = ModelDocument::from_json(&parsed).unwrap();
        assert_eq!(restored.name, document.name);
        assert_eq!(restored.nodes.len(), document.nodes.len());
        assert_eq!(restored.nodes[1].kind, PrimitiveKind::Sphere);
        assert_eq!(restored.nodes[2].roughness, document.nodes[2].roughness);
    }

    #[test]
    fn unknown_formats_are_rejected() {
        let json = Json::obj([
            ("format", Json::from("something.else")),
            ("version", Json::number(1.0)),
            ("nodes", Json::array()),
        ]);
        assert!(ModelDocument::from_json(&json).is_err());
    }

    #[test]
    fn save_and_load_round_trip_on_disk() {
        let directory = std::env::temp_dir().join(format!("neon-model-{}", std::process::id()));
        let path = directory.join("assets").join("thing.model.json");
        let document = ModelDocument::starter("disk");
        document.save(&path).unwrap();
        let restored = ModelDocument::load(&path).unwrap();
        assert_eq!(restored.nodes.len(), document.nodes.len());
        assert!(!path.with_extension("model.json.tmp").exists());

        let (obj, mtl, triangles) = document.export_obj(&directory.join("assets/thing.obj")).unwrap();
        assert!(triangles > 0);
        let obj_text = std::fs::read_to_string(&obj).unwrap();
        assert!(obj_text.contains("mtllib thing.mtl"));
        assert!(obj_text.contains("usemtl"));
        assert_eq!(
            obj_text.lines().filter(|line| line.starts_with("f ")).count(),
            triangles
        );
        let mtl_text = std::fs::read_to_string(&mtl).unwrap();
        assert_eq!(
            mtl_text.lines().filter(|line| line.starts_with("newmtl ")).count(),
            3
        );
        let _ = std::fs::remove_dir_all(&directory);
    }

    #[test]
    fn render_scene_matches_the_document() {
        let document = ModelDocument::starter("render");
        let scene = document.render_scene();
        assert_eq!(scene.instances.len(), 3);
        assert_eq!(scene.meshes.len(), 3);
        assert!(scene.triangle_count() > 0);
    }
}
