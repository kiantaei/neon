//! `.model.json` documents — the thing the in-IDE modeler edits.
//!
//! A model document is a small scene graph of procedural primitives with
//! transforms and materials. It renders live inside the IDE and exports to
//! Wavefront OBJ + MTL, which is the format the C++ engine already imports, so
//! modelling never needs a second application.

use std::io;
use std::path::{Path, PathBuf};
use std::sync::Arc;

use crate::glb;
use crate::texture::Texture;
use crate::json::Json;
use crate::mesh::{primitive, Mesh, PrimitiveKind};
use crate::render::{self, Instance, Material, Scene, SurfacePattern};
use crate::viewport::Vec3;

/// Size, in world units, that an imported model is fitted to.
const IMPORT_SIZE: f32 = 3.0;

/// A `.glb` file used as a node's geometry.
#[derive(Clone, Debug, PartialEq)]
pub struct Import {
    /// Path of the file, relative to the model document.
    pub file: String,
    /// Loaded geometry; empty until resolved or when loading failed.
    pub parts: Arc<Vec<glb::Part>>,
}

/// One primitive or imported file in the model, with its transform.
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
    /// Glossy clearcoat lacquer layer `0..=1`.
    pub clearcoat: f32,
    /// Procedural world-space surface pattern.
    pub pattern: SurfacePattern,
    /// Subdivision level for the generated mesh.
    pub detail: u32,
    /// Whether the node takes part in the render and the export.
    pub visible: bool,
    /// Set for imported models; their materials come from the file, tinted by
    /// `color`, and `kind`, `roughness`, `metallic` and `detail` are unused.
    pub import: Option<Import>,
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
            clearcoat: 0.0,
            pattern: SurfacePattern::Solid,
            detail: 16,
            visible: true,
            import: None,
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
        let mut merged = Mesh::new(self.name.clone());
        for (mesh, _, _) in self.parts() {
            let base = merged.vertices.len() as u32;
            merged.vertices.extend(mesh.vertices);
            merged.indices.extend(mesh.indices.iter().map(|i| i + base));
        }
        self.place(&merged)
    }

    /// Untransformed meshes with their materials: one for a primitive, one per
    /// material for an import. A file that failed to load shows a magenta box.
    pub fn parts(&self) -> Vec<(Mesh, Material, Option<Arc<Texture>>)> {
        let Some(import) = &self.import else {
            return vec![(primitive(self.kind, self.detail), self.material(), None)];
        };
        if import.parts.is_empty() {
            let missing = Material::new([1.0, 0.0, 1.0]);
            return vec![(primitive(PrimitiveKind::Box, 3), missing, None)];
        }
        import
            .parts
            .iter()
            .map(|part| {
                let mut material = part.material;
                for channel in 0..3 {
                    material.color[channel] *= self.color[channel];
                }
                (part.mesh.clone(), material, part.texture.clone())
            })
            .collect()
    }

    /// Applies this node's transform to a copy of `mesh`.
    pub fn place(&self, mesh: &Mesh) -> Mesh {
        let mut placed = mesh.transformed(
            Vec3::new(self.position[0], self.position[1], self.position[2]),
            self.rotation,
            Vec3::new(self.scale[0], self.scale[1], self.scale[2]),
        );
        placed.name = self.name.clone();
        placed
    }

    /// The renderer material for this node.
    pub fn material(&self) -> Material {
        Material::new(self.color)
            .with_roughness(self.roughness)
            .with_metallic(self.metallic)
            .with_clearcoat(self.clearcoat)
            .with_pattern(self.pattern)
    }

    /// Serialises the node.
    pub fn to_json(&self) -> Json {
        let source = match &self.import {
            Some(import) => ("file", Json::from(import.file.as_str())),
            None => ("primitive", Json::from(self.kind.as_str())),
        };
        Json::obj([
            ("name", Json::from(self.name.as_str())),
            source,
            ("position", numbers(&self.position)),
            ("rotation", numbers(&self.rotation)),
            ("scale", numbers(&self.scale)),
            ("color", numbers(&self.color)),
            ("roughness", Json::number(self.roughness as f64)),
            ("metallic", Json::number(self.metallic as f64)),
            ("clearcoat", Json::number(self.clearcoat as f64)),
            ("pattern", Json::from(self.pattern.as_str())),
            ("detail", Json::number(self.detail as f64)),
            ("visible", Json::Bool(self.visible)),
        ])
    }

    /// Parses a node, filling defaults for anything missing.
    pub fn from_json(value: &Json) -> Option<Self> {
        let file = value.get("file").and_then(Json::as_str);
        let kind = match file {
            Some(_) => PrimitiveKind::Box,
            None => PrimitiveKind::parse(value.get("primitive")?.as_str()?)?,
        };
        let name = value
            .get("name")
            .and_then(Json::as_str)
            .unwrap_or(kind.as_str())
            .to_string();
        let mut node = Node::new(name, kind);
        if let Some(file) = file {
            node.color = [1.0; 3];
            node.import = Some(Import {
                file: file.to_string(),
                parts: Arc::default(),
            });
        }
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
        if let Some(clearcoat) = value.get("clearcoat").and_then(Json::as_f32) {
            node.clearcoat = clearcoat.clamp(0.0, 1.0);
        }
        if let Some(pattern) = value.get("pattern").and_then(Json::as_str).and_then(SurfacePattern::parse) {
            node.pattern = pattern;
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
            let (low, high) = if node.import.is_some() {
                (1e-6, 1e6)
            } else {
                (0.05, 64.0)
            };
            node.scale[axis] = (node.scale[axis] * factor).clamp(low, high);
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
            for (mesh, mut material, texture) in node.parts() {
                material.texture = texture.map(|t| scene.add_texture(t));
                let index = scene.add_mesh(mesh);
                let instance = Instance::new(
                    index,
                    Vec3::new(node.position[0], node.position[1], node.position[2]),
                )
                .with_rotation(node.rotation)
                .with_scale(Vec3::new(node.scale[0], node.scale[1], node.scale[2]))
                .with_material(material);
                scene.add_instance(instance);
            }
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

    /// Reads a document from disk, including the files it imports.
    pub fn load(path: impl AsRef<Path>) -> Result<Self, String> {
        let (document, problems) = Self::open(path)?;
        match problems.into_iter().next() {
            Some(problem) => Err(problem),
            None => Ok(document),
        }
    }

    /// Like [`load`](Self::load), but keeps a document whose imports are missing
    /// or broken and returns what went wrong, so it can still be edited.
    pub fn open(path: impl AsRef<Path>) -> Result<(Self, Vec<String>), String> {
        let path = path.as_ref();
        let text = std::fs::read_to_string(path)
            .map_err(|error| format!("cannot read {}: {error}", path.display()))?;
        let json = Json::parse(&text).map_err(|error| format!("{}: {error}", path.display()))?;
        let mut document = Self::from_json(&json)?;
        let problems = document.resolve(path.parent().unwrap_or(Path::new(".")));
        Ok((document, problems))
    }

    /// Loads imported files, relative to the directory `base`.
    pub fn resolve(&mut self, base: &Path) -> Vec<String> {
        let mut loaded: Vec<(String, Arc<Vec<glb::Part>>)> = Vec::new();
        let mut problems = Vec::new();
        for import in self.nodes.iter_mut().filter_map(|n| n.import.as_mut()) {
            if let Some((_, parts)) = loaded.iter().find(|(file, _)| *file == import.file) {
                import.parts = parts.clone();
                continue;
            }
            let relative = Path::new(&import.file);
            let glb_name = relative
                .extension()
                .is_some_and(|e| e.eq_ignore_ascii_case("glb"));
            if relative.has_root() || !glb_name {
                problems.push(format!("{}: not a relative .glb path", import.file));
                continue;
            }
            match glb::load(base.join(relative)) {
                Ok(parts) => {
                    import.parts = Arc::new(parts);
                    loaded.push((import.file.clone(), import.parts.clone()));
                }
                Err(error) => problems.push(error),
            }
        }
        problems
    }

    /// Adds loaded geometry as a node, fitted to a few units and standing on
    /// the ground, because files use anything from millimetres to kilometres.
    pub fn add_import(&mut self, file: String, parts: Vec<glb::Part>) -> usize {
        let stem = Path::new(&file)
            .file_stem()
            .map(|s| s.to_string_lossy().into_owned())
            .unwrap_or_else(|| "model".to_string());
        let mut node = Node::new(self.unique_name(&stem), PrimitiveKind::Box);
        node.color = [1.0; 3];
        let mut low = Vec3::new(f32::MAX, f32::MAX, f32::MAX);
        let mut high = Vec3::new(f32::MIN, f32::MIN, f32::MIN);
        for (minimum, maximum) in parts.iter().filter_map(|p| p.mesh.bounds()) {
            low = Vec3::new(low.x.min(minimum.x), low.y.min(minimum.y), low.z.min(minimum.z));
            high = Vec3::new(high.x.max(maximum.x), high.y.max(maximum.y), high.z.max(maximum.z));
        }
        let size = high.sub(low);
        let largest = size.x.max(size.y).max(size.z);
        if largest > 0.0 && largest.is_finite() {
            let fit = IMPORT_SIZE / largest;
            node.scale = [fit; 3];
            node.position = [
                -(low.x + high.x) * 0.5 * fit,
                -low.y * fit,
                -(low.z + high.z) * 0.5 * fit,
            ];
        }
        node.import = Some(Import {
            file,
            parts: Arc::new(parts),
        });
        self.add(node)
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
        let mut mtl = String::from("# NEON model materials\n");
        for (index, node) in self.nodes.iter().enumerate() {
            if !node.visible {
                continue;
            }
            obj.push_str(&format!("g {}_node{}\n", sanitize(&node.name), index));
            let parts = node.parts();
            let count = parts.len();
            for (number, (local, material, _)) in parts.into_iter().enumerate() {
                let mesh = node.place(&local);
                let name = if count == 1 {
                    sanitize(&node.name)
                } else {
                    format!("{}_{number}", sanitize(&node.name))
                };
                for vertex in &mesh.vertices {
                    obj.push_str(&format!(
                        "v {:.6} {:.6} {:.6}\n",
                        vertex.position.x, vertex.position.y, vertex.position.z
                    ));
                }
                for vertex in &mesh.vertices {
                    obj.push_str(&format!(
                        "vn {:.4} {:.4} {:.4}\n",
                        vertex.normal.x, vertex.normal.y, vertex.normal.z
                    ));
                }
                obj.push_str(&format!("usemtl {name}\n"));
                for face in mesh.indices.chunks_exact(3) {
                    let a = vertices + face[0] as usize + 1;
                    let b = vertices + face[1] as usize + 1;
                    let c = vertices + face[2] as usize + 1;
                    obj.push_str(&format!("f {a}//{a} {b}//{b} {c}//{c}\n"));
                    triangles += 1;
                }
                vertices += mesh.vertices.len();

                let [r, g, b] = material.color;
                let shine = 1.0 - material.roughness;
                mtl.push_str(&format!("newmtl {name}\n"));
                mtl.push_str(&format!("Kd {r:.4} {g:.4} {b:.4}\n"));
                mtl.push_str(&format!("Ks {shine:.4} {shine:.4} {shine:.4}\n"));
                mtl.push_str(&format!("Ns {:.2}\n", shine * 200.0));
                mtl.push_str("illum 2\n\n");
            }
        }

        std::fs::write(&path, obj)?;
        std::fs::write(&material_path, mtl)?;
        Ok((path, material_path, triangles))
    }

    /// Renders a preview frame of the whole model.
    pub fn render_preview(&self, settings: render::Settings) -> render::Frame {
        self.render_preview_lit(render::Light::default(), settings)
    }

    /// Renders a studio preview frame with the given atmospheric light rig and
    /// a subtle reflective stage floor so shadows and reflections read cleanly.
    pub fn render_preview_lit(
        &self,
        light: render::Light,
        settings: render::Settings,
    ) -> render::Frame {
        let mut cache = render::RenderCache::new();
        self.render_preview_lit_cached(light, settings, &mut cache)
    }

    /// Renders a studio preview frame reusing BVHs and framebuffers stored in `cache`.
    pub fn render_preview_lit_cached(
        &self,
        light: render::Light,
        settings: render::Settings,
        cache: &mut render::RenderCache,
    ) -> render::Frame {
        let mut scene = self.render_scene();
        scene.light = light;
        let mut camera = crate::viewport::Camera::default();
        if let Some((minimum, maximum)) = self.bounds() {
            let floor_y = minimum.y - 0.004;
            let floor = scene.add_mesh(crate::mesh::plane(140.0));
            scene.add_instance(
                Instance::new(floor, Vec3::new(0.0, floor_y, 0.0)).with_material(
                    Material::new([0.075, 0.085, 0.115])
                        .with_roughness(0.28)
                        .with_metallic(0.38)
                        .with_clearcoat(0.45)
                        .with_pattern(render::SurfacePattern::GridTile),
                ),
            );
            camera.frame(minimum, maximum);
        }
        render::render_cached(&scene, &camera, settings, cache)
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
    fn imports_are_fitted_saved_and_reloaded() {
        let folder = std::env::temp_dir().join(format!("neon-import-{}", std::process::id()));
        std::fs::create_dir_all(&folder).unwrap();
        std::fs::write(folder.join("tri.glb"), glb::sample_triangle()).unwrap();

        let mut document = ModelDocument::new("scene");
        let parts = glb::load(folder.join("tri.glb")).unwrap();
        let id = document.add_import("tri.glb".into(), parts);
        let (low, high) = document.bounds().unwrap();
        assert!((high.sub(low).x - IMPORT_SIZE).abs() < 1e-4);
        assert!(low.y.abs() < 1e-4 && (low.x + high.x).abs() < 1e-4);

        document.save(folder.join("scene.model.json")).unwrap();
        let loaded = ModelDocument::load(folder.join("scene.model.json")).unwrap();
        assert_eq!(loaded, document);
        assert_eq!(loaded.render_scene().instances.len(), 1);
        assert_eq!(loaded.nodes[id].parts()[0].1.color, [1.0, 0.0, 0.0]);

        std::fs::remove_file(folder.join("tri.glb")).unwrap();
        assert!(ModelDocument::load(folder.join("scene.model.json")).is_err());
        let (kept, problems) = ModelDocument::open(folder.join("scene.model.json")).unwrap();
        assert_eq!((kept.nodes.len(), problems.len()), (1, 1));
        assert_eq!(kept.triangles(), 12, "a placeholder box is shown");
        let _ = std::fs::remove_dir_all(&folder);
    }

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
