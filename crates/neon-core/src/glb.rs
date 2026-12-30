//! A small reader for binary glTF 2.0 (`.glb`) models.
//!
//! It reads static triangle geometry: positions, normals, the node hierarchy
//! and each material's factors and colour texture. Other textures, skins and
//! animations are ignored, so a rigged character loads in its bind pose. Files come from anywhere, so
//! every offset is checked and sizes are capped.

use std::collections::HashMap;
use std::path::Path;
use std::sync::Arc;

use crate::json::Json;
use crate::mesh::{Mesh, Vertex};
use crate::render::Material;
use crate::texture::Texture;
use crate::viewport::Vec3;

/// Largest file that will be read.
const MAX_FILE_BYTES: u64 = 256 * 1024 * 1024;
/// Largest triangle count after every node has been expanded.
pub const MAX_TRIANGLES: usize = 500_000;
const MAX_NODE_VISITS: usize = 10_000;
const MAX_DEPTH: usize = 64;

/// One material's worth of geometry, with node transforms applied.
#[derive(Clone, Debug, PartialEq)]
pub struct Part {
    /// Triangles.
    pub mesh: Mesh,
    /// Factors from the file's material.
    pub material: Material,
    /// The material's colour image, if it could be read.
    pub texture: Option<Arc<Texture>>,
}

/// Reads and parses a `.glb` file.
pub fn load(path: impl AsRef<Path>) -> Result<Vec<Part>, String> {
    let path = path.as_ref();
    let fail = |error: std::io::Error| format!("cannot read {}: {error}", path.display());
    if std::fs::metadata(path).map_err(fail)?.len() > MAX_FILE_BYTES {
        return Err(format!("{} is larger than 256 MB", path.display()));
    }
    parse(&std::fs::read(path).map_err(fail)?).map_err(|e| format!("{}: {e}", path.display()))
}

/// Parses the bytes of a `.glb` file.
pub fn parse(bytes: &[u8]) -> Result<Vec<Part>, String> {
    let word = |at: usize| -> Result<u32, String> {
        let slice = at.checked_add(4).and_then(|end| bytes.get(at..end));
        let array: [u8; 4] = slice.ok_or("file is truncated")?.try_into().unwrap();
        Ok(u32::from_le_bytes(array))
    };
    if bytes.get(..4) != Some(b"glTF".as_slice()) {
        return Err("not a binary glTF (.glb) file".into());
    }
    if word(4)? != 2 {
        return Err("only glTF 2.0 is supported".into());
    }
    let (mut json, mut binary) = (None, &[] as &[u8]);
    let mut at = 12usize;
    while at + 8 <= bytes.len() {
        let length = word(at)? as usize;
        let kind = word(at + 4)?;
        let chunk = (at + 8)
            .checked_add(length)
            .and_then(|end| bytes.get(at + 8..end))
            .ok_or("chunk runs past the end of the file")?;
        match kind {
            0x4E4F_534A => json = Some(chunk),
            0x004E_4942 => binary = chunk,
            _ => {}
        }
        at += 8 + length;
    }
    let text = std::str::from_utf8(json.ok_or("no JSON chunk")?).map_err(|e| e.to_string())?;
    let root = Json::parse(text.trim_end_matches(['\0', ' '])).map_err(|e| e.to_string())?;

    // Extensions that only refine materials are safe to ignore; anything else
    // that is required (mesh compression, say) would give garbage geometry.
    for name in list(&root, "extensionsRequired") {
        let name = name.as_str().unwrap_or("?");
        if !name.starts_with("KHR_materials_") && name != "KHR_texture_transform" {
            return Err(format!(
                "needs the unsupported extension {name}; export it without compression"
            ));
        }
    }

    let mut reader = Reader {
        root: &root,
        binary,
        parts: Vec::new(),
        triangles: 0,
        visits: 0,
        images: HashMap::new(),
    };
    let nodes = list(&root, "nodes");
    let scene = root.get("scene").and_then(Json::as_usize).unwrap_or(0);
    let roots: Vec<usize> = match list(&root, "scenes").get(scene) {
        Some(scene) => list(scene, "nodes")
            .iter()
            .filter_map(Json::as_usize)
            .collect(),
        None => (0..nodes.len()).collect(),
    };
    for node in roots {
        reader.node(node, IDENTITY, 0)?;
    }
    if reader.parts.is_empty() {
        return Err("contains no triangles".into());
    }
    Ok(reader.parts)
}

/// Column-major 4x4, as glTF stores it.
type Matrix = [f32; 16];

const IDENTITY: Matrix = [
    1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0,
];

fn multiply(a: &Matrix, b: &Matrix) -> Matrix {
    let mut out = [0.0; 16];
    for column in 0..4 {
        for row in 0..4 {
            out[column * 4 + row] = (0..4).map(|k| a[k * 4 + row] * b[column * 4 + k]).sum();
        }
    }
    out
}

fn local_matrix(node: &Json) -> Matrix {
    if let Some(matrix) = node.get("matrix").and_then(Json::as_vec_n::<16>) {
        return matrix;
    }
    let t = node
        .get("translation")
        .and_then(Json::as_vec_n::<3>)
        .unwrap_or([0.0; 3]);
    let r = node
        .get("rotation")
        .and_then(Json::as_vec_n::<4>)
        .unwrap_or([0.0, 0.0, 0.0, 1.0]);
    let s = node
        .get("scale")
        .and_then(Json::as_vec_n::<3>)
        .unwrap_or([1.0; 3]);
    let x = Vec3::new(s[0], 0.0, 0.0).rotate(r);
    let y = Vec3::new(0.0, s[1], 0.0).rotate(r);
    let z = Vec3::new(0.0, 0.0, s[2]).rotate(r);
    [
        x.x, x.y, x.z, 0.0, y.x, y.y, y.z, 0.0, z.x, z.y, z.z, 0.0, t[0], t[1], t[2], 1.0,
    ]
}

fn list<'a>(value: &'a Json, key: &str) -> &'a [Json] {
    value.get(key).and_then(Json::as_array).unwrap_or(&[])
}

fn index(value: &Json, key: &str) -> Option<usize> {
    value.get(key).and_then(Json::as_usize)
}

/// A checked view of one accessor's elements.
struct Elements<'a> {
    bytes: &'a [u8],
    stride: usize,
    count: usize,
    component: usize,
}

impl Elements<'_> {
    fn float(&self, element: usize, part: usize) -> f32 {
        let at = element * self.stride + part * 4;
        f32::from_le_bytes(self.bytes[at..at + 4].try_into().unwrap())
    }

    fn unsigned(&self, element: usize) -> usize {
        let at = element * self.stride;
        let raw = &self.bytes[at..at + self.component];
        raw.iter()
            .rev()
            .fold(0, |value, &b| (value << 8) | b as usize)
    }
}

struct Reader<'a> {
    root: &'a Json,
    binary: &'a [u8],
    parts: Vec<Part>,
    triangles: usize,
    visits: usize,
    /// Decoded once per image; `None` marks one that could not be read.
    images: HashMap<usize, Option<Arc<Texture>>>,
}

impl<'a> Reader<'a> {
    fn elements(&self, id: usize, shape: &str, allowed: &[usize]) -> Result<Elements<'a>, String> {
        let accessor = list(self.root, "accessors")
            .get(id)
            .ok_or("missing accessor")?;
        if accessor.get("sparse").is_some() {
            return Err("sparse accessors are not supported".into());
        }
        if accessor.get("type").and_then(Json::as_str) != Some(shape) {
            return Err(format!("accessor {id} is not {shape}"));
        }
        let code = index(accessor, "componentType").unwrap_or(0);
        if !allowed.contains(&code) {
            return Err(format!("unsupported component type {code}"));
        }
        let component = match code {
            5121 => 1,
            5123 => 2,
            _ => 4,
        };
        let size = component
            * match shape {
                "VEC3" => 3,
                "VEC2" => 2,
                _ => 1,
            };
        let view = index(accessor, "bufferView")
            .and_then(|v| list(self.root, "bufferViews").get(v))
            .ok_or("missing buffer view")?;
        if index(view, "buffer").unwrap_or(0) != 0 {
            return Err("external buffers are not supported".into());
        }
        let count = index(accessor, "count").ok_or("accessor has no count")?;
        let stride = index(view, "byteStride").unwrap_or(size);
        let offset = index(view, "byteOffset").unwrap_or(0);
        let length = index(view, "byteLength").ok_or("buffer view has no length")?;
        let skip = index(accessor, "byteOffset").unwrap_or(0);
        if count == 0 || count > MAX_TRIANGLES * 3 || stride < size || stride > 252 {
            return Err("accessor size is out of range".into());
        }
        let needed = (count - 1) * stride + size;
        let inside = skip.checked_add(needed).is_some_and(|end| end <= length);
        let bytes = offset
            .checked_add(length)
            .and_then(|end| self.binary.get(offset..end))
            .filter(|_| inside)
            .ok_or("accessor runs past the binary data")?;
        Ok(Elements {
            bytes: &bytes[skip..],
            stride,
            count,
            component,
        })
    }

    fn node(&mut self, id: usize, parent: Matrix, depth: usize) -> Result<(), String> {
        self.visits += 1;
        // The limits also stop a file whose nodes form a loop.
        if depth > MAX_DEPTH || self.visits > MAX_NODE_VISITS {
            return Err("node tree is too deep or too large".into());
        }
        let node = list(self.root, "nodes").get(id).ok_or("missing node")?;
        let world = multiply(&parent, &local_matrix(node));
        if let Some(mesh) = index(node, "mesh") {
            let mesh = list(self.root, "meshes").get(mesh).ok_or("missing mesh")?;
            for primitive in list(mesh, "primitives") {
                // Points and lines have no surface to shade.
                if index(primitive, "mode").unwrap_or(4) == 4 {
                    self.primitive(primitive, &world)?;
                }
            }
        }
        for child in list(node, "children") {
            let child = child.as_usize().ok_or("bad child index")?;
            self.node(child, world, depth + 1)?;
        }
        Ok(())
    }

    fn primitive(&mut self, primitive: &Json, world: &Matrix) -> Result<(), String> {
        let attributes = primitive
            .get("attributes")
            .ok_or("primitive has no attributes")?;
        let positions = self.elements(
            index(attributes, "POSITION").ok_or("primitive has no positions")?,
            "VEC3",
            &[5126],
        )?;
        let normals = match index(attributes, "NORMAL") {
            Some(id) => Some(self.elements(id, "VEC3", &[5126])?),
            None => None,
        };
        if normals.as_ref().is_some_and(|n| n.count < positions.count) {
            return Err("fewer normals than positions".into());
        }
        let indices: Vec<usize> = match index(primitive, "indices") {
            Some(id) => {
                let view = self.elements(id, "SCALAR", &[5121, 5123, 5125])?;
                (0..view.count).map(|i| view.unsigned(i)).collect()
            }
            None => (0..positions.count).collect(),
        };
        if indices.iter().any(|&i| i >= positions.count) {
            return Err("vertex index out of range".into());
        }
        self.triangles += indices.len() / 3;
        if self.triangles > MAX_TRIANGLES {
            return Err(format!("more than {MAX_TRIANGLES} triangles"));
        }

        let axis = |c: usize| Vec3::new(world[c * 4], world[c * 4 + 1], world[c * 4 + 2]);
        let (x, y, z, t) = (axis(0), axis(1), axis(2), axis(3));
        let place = |p: Vec3| x.scale(p.x).add(y.scale(p.y)).add(z.scale(p.z)).add(t);
        // Normals use the cofactor matrix, which survives uneven scaling.
        let mirrored = if x.dot(y.cross(z)) < 0.0 { -1.0 } else { 1.0 };
        let (cx, cy, cz) = (y.cross(z), z.cross(x), x.cross(y));
        let turn = |n: Vec3| {
            cx.scale(n.x)
                .add(cy.scale(n.y))
                .add(cz.scale(n.z))
                .scale(mirrored)
                .normalized()
        };
        let read = |e: &Elements, i: usize| Vec3::new(e.float(i, 0), e.float(i, 1), e.float(i, 2));

        let texture = self.texture(index(primitive, "material"));
        // Coordinates are floats, or integers that span 0..1.
        let uvs: Vec<[f32; 2]> = match (&texture, index(attributes, "TEXCOORD_0")) {
            (Some(_), Some(id)) => {
                let view = self.elements(id, "VEC2", &[5121, 5123, 5126])?;
                if view.count < positions.count {
                    return Err("fewer texture coordinates than positions".into());
                }
                let code = view.component;
                (0..positions.count)
                    .map(|i| match code {
                        4 => [view.float(i, 0), view.float(i, 1)],
                        _ => {
                            let at = i * view.stride;
                            let read = |k: usize| {
                                let raw = &view.bytes[at + k * code..at + (k + 1) * code];
                                let value = raw.iter().rev().fold(0u32, |v, &b| v << 8 | b as u32);
                                value as f32 / if code == 1 { 255.0 } else { 65535.0 }
                            };
                            [read(0), read(1)]
                        }
                    })
                    .collect()
            }
            _ => Vec::new(),
        };
        let texture = texture.filter(|_| !uvs.is_empty());

        let mut mesh = Mesh::new("import");
        match &normals {
            Some(normals) => {
                for i in 0..positions.count {
                    mesh.vertices.push(Vertex {
                        position: place(read(&positions, i)),
                        normal: turn(read(normals, i)),
                    });
                }
                for face in indices.chunks_exact(3) {
                    mesh.indices.extend(face.iter().map(|&i| i as u32));
                }
                mesh.uvs = uvs.clone();
            }
            // Without normals the format asks for flat shading.
            None => {
                for face in indices.chunks_exact(3) {
                    let [a, b, c] = [0, 1, 2].map(|k| place(read(&positions, face[k])));
                    let normal = b.sub(a).cross(c.sub(a)).scale(mirrored).normalized();
                    mesh.uvs
                        .extend(face.iter().filter_map(|&i| uvs.get(i)));
                    for position in [a, b, c] {
                        mesh.indices.push(mesh.vertices.len() as u32);
                        mesh.vertices.push(Vertex { position, normal });
                    }
                }
            }
        }
        let finite = |v: Vec3| v.x.is_finite() && v.y.is_finite() && v.z.is_finite();
        if mesh.vertices.iter().any(|v| !finite(v.position)) {
            return Err("contains positions that are not finite numbers".into());
        }
        if !mesh.is_empty() {
            let material = self.material(index(primitive, "material"));
            // Keep one part per material so large scenes stay cheap to draw.
            let same_image = |p: &Part| match (&p.texture, &texture) {
                (Some(a), Some(b)) => Arc::ptr_eq(a, b),
                (a, b) => a.is_none() && b.is_none(),
            };
            match self
                .parts
                .iter_mut()
                .find(|p| p.material == material && same_image(p))
            {
                Some(part) => {
                    let base = part.mesh.vertices.len() as u32;
                    part.mesh.vertices.extend(mesh.vertices);
                    part.mesh.uvs.extend(mesh.uvs);
                    part.mesh
                        .indices
                        .extend(mesh.indices.iter().map(|i| i + base));
                }
                None => self.parts.push(Part {
                    mesh,
                    material,
                    texture,
                }),
            }
        }
        Ok(())
    }

    /// The colour image of material `id`. A missing or unreadable image leaves
    /// the model with its plain colour rather than failing the import.
    fn texture(&mut self, id: Option<usize>) -> Option<Arc<Texture>> {
        let info = list(self.root, "materials")
            .get(id?)?
            .get("pbrMetallicRoughness")?
            .get("baseColorTexture")?;
        if index(info, "texCoord").unwrap_or(0) != 0 {
            return None;
        }
        let source = index(list(self.root, "textures").get(index(info, "index")?)?, "source")?;
        if let Some(found) = self.images.get(&source) {
            return found.clone();
        }
        // The cap keeps a file full of huge images from exhausting memory.
        let held = self.images.values().filter(|i| i.is_some()).count();
        if held >= 64 {
            self.images.insert(source, None);
            return None;
        }
        let decoded = (|| {
            let image = list(self.root, "images").get(source)?;
            let view = list(self.root, "bufferViews").get(index(image, "bufferView")?)?;
            let offset = index(view, "byteOffset").unwrap_or(0);
            let end = offset.checked_add(index(view, "byteLength")?)?;
            Texture::decode(self.binary.get(offset..end)?).ok()
        })()
        .map(Arc::new);
        self.images.insert(source, decoded.clone());
        decoded
    }

    fn material(&self, id: Option<usize>) -> Material {
        let Some(source) = id.and_then(|i| list(self.root, "materials").get(i)) else {
            return Material::new([0.6, 0.6, 0.6]).with_roughness(0.6);
        };
        let pbr = source.get("pbrMetallicRoughness");
        let color = pbr
            .and_then(|p| p.get("baseColorFactor"))
            .and_then(Json::as_vec_n::<4>)
            .unwrap_or([1.0; 4]);
        let factor = |key: &str| pbr.and_then(|p| p.get(key)).and_then(Json::as_f32);
        // With a metal/roughness texture the factors only scale it, and since
        // textures are not read yet a plain non-metal is the closer guess.
        let textured = pbr.is_some_and(|p| p.get("metallicRoughnessTexture").is_some());
        let (metallic, roughness) = if textured {
            (0.0, 0.6)
        } else {
            (
                factor("metallicFactor").unwrap_or(1.0),
                factor("roughnessFactor").unwrap_or(1.0),
            )
        };
        let mut material = Material::new([color[0], color[1], color[2]])
            .with_roughness(roughness)
            .with_metallic(metallic);
        let glow = source
            .get("emissiveFactor")
            .and_then(Json::as_vec_n::<3>)
            .unwrap_or([0.0; 3]);
        let strength = glow.iter().copied().fold(0.0, f32::max);
        // An emissive texture says where the glow goes; without reading it the
        // factor alone would light up the whole model.
        if strength > 0.0 && source.get("emissiveTexture").is_none() {
            material = Material::new(glow.map(|c| c / strength))
                .with_roughness(roughness)
                .with_emissive(strength);
        }
        material
    }
}

/// Test helper: a GLB holding one triangle under a translated node.
#[cfg(test)]
pub(crate) fn sample_triangle() -> Vec<u8> {
    let mut binary = Vec::new();
    for value in [0.0f32, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0] {
        binary.extend_from_slice(&value.to_le_bytes());
    }
    for i in [0u16, 1, 2, 0] {
        binary.extend_from_slice(&i.to_le_bytes());
    }
    let json = r#"{"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
      "nodes":[{"translation":[0,0,5],"children":[1]},{"mesh":0,"scale":[2,2,2]}],
      "meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0}]}],
      "materials":[{"pbrMetallicRoughness":{"baseColorFactor":[1,0,0,1],
        "metallicFactor":0,"roughnessFactor":0.5}}],
      "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},
        {"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}],
      "bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":6}],
      "buffers":[{"byteLength":44}]}"#;
    container(json, &binary)
}

#[cfg(test)]
fn container(json: &str, binary: &[u8]) -> Vec<u8> {
    let mut json = json.as_bytes().to_vec();
    while json.len() % 4 != 0 {
        json.push(b' ');
    }
    let mut out = b"glTF".to_vec();
    out.extend_from_slice(&2u32.to_le_bytes());
    out.extend_from_slice(&((28 + json.len() + binary.len()) as u32).to_le_bytes());
    for (kind, chunk) in [(0x4E4F_534Au32, json.as_slice()), (0x004E_4942, binary)] {
        out.extend_from_slice(&(chunk.len() as u32).to_le_bytes());
        out.extend_from_slice(&kind.to_le_bytes());
        out.extend_from_slice(chunk);
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reads_geometry_through_the_node_tree() {
        let parts = parse(&sample_triangle()).unwrap();
        assert_eq!(parts.len(), 1);
        let mesh = &parts[0].mesh;
        assert_eq!(mesh.triangles(), 1);
        assert_eq!(mesh.vertices[1].position, Vec3::new(2.0, 0.0, 5.0));
        assert_eq!(mesh.vertices[0].normal, Vec3::new(0.0, 0.0, 1.0));
        assert_eq!(parts[0].material.color, [1.0, 0.0, 0.0]);
        assert_eq!(parts[0].material.roughness, 0.5);
    }

    #[test]
    fn damaged_files_are_errors_not_panics() {
        let good = sample_triangle();
        for length in 0..good.len() {
            assert!(parse(&good[..length]).is_err(), "cut at {length}");
        }
        for at in 0..good.len() {
            let mut bad = good.clone();
            bad[at] ^= 0xff;
            let _ = parse(&bad);
        }
    }

    #[test]
    fn a_colour_texture_reaches_the_rendered_pixels() {
        let mut png_bytes = Vec::new();
        {
            let mut encoder = png::Encoder::new(&mut png_bytes, 1, 1);
            encoder.set_color(png::ColorType::Rgb);
            encoder.set_depth(png::BitDepth::Eight);
            let mut writer = encoder.write_header().unwrap();
            writer.write_image_data(&[0, 255, 0]).unwrap();
        }
        let mut binary = Vec::new();
        for value in [-1.0f32, -1.0, 0.0, 1.0, -1.0, 0.0, 0.0, 1.0, 0.0] {
            binary.extend_from_slice(&value.to_le_bytes());
        }
        for value in [0.0f32, 0.0, 1.0, 0.0, 0.5, 1.0] {
            binary.extend_from_slice(&value.to_le_bytes());
        }
        binary.extend_from_slice(&png_bytes);
        while binary.len() % 4 != 0 {
            binary.push(0);
        }
        let json = format!(
            r#"{{"asset":{{"version":"2.0"}},"nodes":[{{"mesh":0}}],
            "meshes":[{{"primitives":[{{"attributes":{{"POSITION":0,"TEXCOORD_0":1}},"material":0}}]}}],
            "materials":[{{"pbrMetallicRoughness":{{"baseColorTexture":{{"index":0}},"metallicFactor":0}}}}],
            "textures":[{{"source":0}}],"images":[{{"bufferView":2,"mimeType":"image/png"}}],
            "accessors":[{{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}},
              {{"bufferView":1,"componentType":5126,"count":3,"type":"VEC2"}}],
            "bufferViews":[{{"buffer":0,"byteLength":36}},{{"buffer":0,"byteOffset":36,"byteLength":24}},
              {{"buffer":0,"byteOffset":60,"byteLength":{}}}]}}"#,
            png_bytes.len()
        );
        let parts = parse(&container(&json, &binary)).unwrap();
        assert!(parts[0].texture.is_some());
        assert_eq!(parts[0].mesh.uvs.len(), 3);

        let mut document = crate::model::ModelDocument::new("t");
        document.add_import("t.glb".into(), parts);
        let frame = document.render_preview(crate::render::Settings::realtime(96, 54));
        let at = (27 * 96 + 48) * 4;
        let [r, g, b] = [0, 1, 2].map(|c| frame.pixels[at + c]);
        assert!(g > r.saturating_add(60) && g > b.saturating_add(60), "{r} {g} {b}");
    }

    #[test]
    fn rejects_loops_bad_indices_and_compression() {
        let looped = r#"{"scenes":[{"nodes":[0]}],"nodes":[{"children":[0]}]}"#;
        assert!(parse(&container(looped, &[])).unwrap_err().contains("deep"));
        let packed = r#"{"extensionsRequired":["KHR_draco_mesh_compression"]}"#;
        assert!(parse(&container(packed, &[]))
            .unwrap_err()
            .contains("compression"));
        let mut bad = sample_triangle();
        let end = bad.len();
        bad[end - 8..end - 6].copy_from_slice(&9u16.to_le_bytes());
        assert!(parse(&bad).unwrap_err().contains("out of range"));
    }
}
