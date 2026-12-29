//! Procedural meshes for the in-IDE modeler and the software renderer.
//!
//! Everything here is plain arithmetic: primitives are generated, transformed
//! and exported to Wavefront OBJ (which the C++ engine already imports) without
//! needing a mesh library, a GPU or a file dialog.

use std::fmt::Write as _;

use crate::viewport::Vec3;

/// One mesh vertex: position in object space plus its normal.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Vertex {
    /// Object-space position.
    pub position: Vec3,
    /// Object-space normal.
    pub normal: Vec3,
}

/// An indexed triangle mesh.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Mesh {
    /// Mesh name, used as the OBJ object name.
    pub name: String,
    /// Vertices.
    pub vertices: Vec<Vertex>,
    /// Triangle indices into `vertices`, three per face.
    pub indices: Vec<u32>,
    /// Texture coordinates, one per vertex, or empty.
    pub uvs: Vec<[f32; 2]>,
}

impl Mesh {
    /// An empty mesh with a name.
    pub fn new(name: impl Into<String>) -> Self {
        Self {
            name: name.into(),
            vertices: Vec::new(),
            indices: Vec::new(),
            uvs: Vec::new(),
        }
    }

    /// Number of triangles.
    pub fn triangles(&self) -> usize {
        self.indices.len() / 3
    }

    /// `true` when the mesh has no triangles.
    pub fn is_empty(&self) -> bool {
        self.indices.is_empty()
    }

    /// Object-space bounds, or `None` for an empty mesh.
    pub fn bounds(&self) -> Option<(Vec3, Vec3)> {
        let mut iterator = self.vertices.iter();
        let first = iterator.next()?.position;
        let mut minimum = first;
        let mut maximum = first;
        for vertex in iterator {
            let p = vertex.position;
            minimum = Vec3::new(minimum.x.min(p.x), minimum.y.min(p.y), minimum.z.min(p.z));
            maximum = Vec3::new(maximum.x.max(p.x), maximum.y.max(p.y), maximum.z.max(p.z));
        }
        Some((minimum, maximum))
    }

    /// Appends one triangle.
    fn push_triangle(&mut self, a: Vertex, b: Vertex, c: Vertex) {
        let base = self.vertices.len() as u32;
        self.vertices.extend_from_slice(&[a, b, c]);
        self.indices.extend_from_slice(&[base, base + 1, base + 2]);
    }

    /// Appends a quad as two triangles.
    fn push_quad(&mut self, a: Vertex, b: Vertex, c: Vertex, d: Vertex) {
        self.push_triangle(a, b, c);
        self.push_triangle(a, c, d);
    }

    /// Bakes a transform into a copy of the mesh.
    pub fn transformed(&self, position: Vec3, rotation: [f32; 4], scale: Vec3) -> Mesh {
        let mut result = self.clone();
        for vertex in &mut result.vertices {
            let scaled = Vec3::new(
                vertex.position.x * scale.x,
                vertex.position.y * scale.y,
                vertex.position.z * scale.z,
            );
            let rotated = scaled.rotate(rotation);
            vertex.position = rotated.add(position);
            vertex.normal = vertex.normal.rotate(rotation);
        }
        result
    }

    /// Serialises the mesh as Wavefront OBJ text (`v`, `vn` and `f v//vn`).
    pub fn to_obj(&self) -> String {
        let mut text = String::new();
        let _ = writeln!(text, "# NEON model export: {}", self.name);
        let _ = writeln!(text, "o {}", self.name.replace(' ', "_"));
        for vertex in &self.vertices {
            let _ = writeln!(
                text,
                "v {:.4} {:.4} {:.4}",
                vertex.position.x, vertex.position.y, vertex.position.z
            );
        }
        for vertex in &self.vertices {
            let _ = writeln!(
                text,
                "vn {:.4} {:.4} {:.4}",
                vertex.normal.x, vertex.normal.y, vertex.normal.z
            );
        }
        for face in self.indices.chunks(3) {
            if face.len() < 3 {
                break;
            }
            let a = face[0] + 1;
            let b = face[1] + 1;
            let c = face[2] + 1;
            let _ = writeln!(text, "f {a}//{a} {b}//{b} {c}//{c}");
        }
        text
    }
}

/// The primitive shapes the modeler can spawn.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PrimitiveKind {
    /// Axis-aligned box (unit size, scaled by the node).
    Box,
    /// UV sphere of radius 0.5.
    Sphere,
    /// Cylinder of radius 0.5 and height 1.
    Cylinder,
    /// Cone of radius 0.5 and height 1.
    Cone,
    /// Torus with a 0.35 major radius and a 0.15 minor radius.
    Torus,
    /// Unit ground plane facing +Y.
    Plane,
}

impl PrimitiveKind {
    /// Every kind, in menu order.
    pub const ALL: [PrimitiveKind; 6] = [
        PrimitiveKind::Box,
        PrimitiveKind::Sphere,
        PrimitiveKind::Cylinder,
        PrimitiveKind::Cone,
        PrimitiveKind::Torus,
        PrimitiveKind::Plane,
    ];

    /// Lower-case name used in documents and on the command line.
    pub fn as_str(self) -> &'static str {
        match self {
            PrimitiveKind::Box => "box",
            PrimitiveKind::Sphere => "sphere",
            PrimitiveKind::Cylinder => "cylinder",
            PrimitiveKind::Cone => "cone",
            PrimitiveKind::Torus => "torus",
            PrimitiveKind::Plane => "plane",
        }
    }

    /// Parses a name produced by [`Self::as_str`].
    pub fn parse(text: &str) -> Option<Self> {
        Self::ALL
            .into_iter()
            .find(|kind| kind.as_str().eq_ignore_ascii_case(text.trim()))
    }
}

/// Builds the mesh for `kind` with `detail` subdivisions (clamped to a sane range).
pub fn primitive(kind: PrimitiveKind, detail: u32) -> Mesh {
    let detail = detail.clamp(3, 64);
    match kind {
        PrimitiveKind::Box => box_mesh(),
        PrimitiveKind::Sphere => sphere(0.5, detail, (detail / 2).max(3)),
        PrimitiveKind::Cylinder => cylinder(0.5, 1.0, detail),
        PrimitiveKind::Cone => cone(0.5, 1.0, detail),
        PrimitiveKind::Torus => torus(0.35, 0.15, detail, (detail / 2).max(6)),
        PrimitiveKind::Plane => plane(1.0),
    }
}

/// Unit cube centred on the origin with flat per-face normals.
pub fn box_mesh() -> Mesh {
    let mut mesh = Mesh::new("box");
    let h = 0.5;
    let corners = [
        Vec3::new(-h, -h, -h),
        Vec3::new(h, -h, -h),
        Vec3::new(h, -h, h),
        Vec3::new(-h, -h, h),
        Vec3::new(-h, h, -h),
        Vec3::new(h, h, -h),
        Vec3::new(h, h, h),
        Vec3::new(-h, h, h),
    ];
    let faces: [([usize; 4], Vec3); 6] = [
        ([4, 5, 6, 7], Vec3::new(0.0, 1.0, 0.0)),
        ([0, 3, 2, 1], Vec3::new(0.0, -1.0, 0.0)),
        ([3, 7, 6, 2], Vec3::new(0.0, 0.0, 1.0)),
        ([1, 5, 4, 0], Vec3::new(0.0, 0.0, -1.0)),
        ([2, 6, 5, 1], Vec3::new(1.0, 0.0, 0.0)),
        ([0, 4, 7, 3], Vec3::new(-1.0, 0.0, 0.0)),
    ];
    for (indices, normal) in faces {
        let vertex = |index: usize| Vertex {
            position: corners[index],
            normal,
        };
        mesh.push_quad(
            vertex(indices[0]),
            vertex(indices[1]),
            vertex(indices[2]),
            vertex(indices[3]),
        );
    }
    mesh
}

/// UV sphere with smooth normals.
pub fn sphere(radius: f32, segments: u32, rings: u32) -> Mesh {
    let segments = segments.max(3);
    let rings = rings.max(2);
    let mut mesh = Mesh::new("sphere");
    for ring in 0..=rings {
        let v = ring as f32 / rings as f32;
        let phi = std::f32::consts::PI * v;
        for segment in 0..=segments {
            let u = segment as f32 / segments as f32;
            let theta = std::f32::consts::TAU * u;
            let normal = Vec3::new(phi.sin() * theta.cos(), phi.cos(), phi.sin() * theta.sin());
            mesh.vertices.push(Vertex {
                position: normal.scale(radius),
                normal,
            });
        }
    }
    let stride = segments + 1;
    for ring in 0..rings {
        for segment in 0..segments {
            let a = ring * stride + segment;
            let b = a + stride;
            let c = b + 1;
            let d = a + 1;
            mesh.indices.extend_from_slice(&[a, b, c]);
            mesh.indices.extend_from_slice(&[a, c, d]);
        }
    }
    mesh
}

/// Cylinder centred on the origin along +Y with flat caps.
pub fn cylinder(radius: f32, height: f32, segments: u32) -> Mesh {
    let segments = segments.max(3);
    let mut mesh = Mesh::new("cylinder");
    let half = height * 0.5;
    for segment in 0..segments {
        let a0 = std::f32::consts::TAU * segment as f32 / segments as f32;
        let a1 = std::f32::consts::TAU * (segment + 1) as f32 / segments as f32;
        let p0 = Vec3::new(radius * a0.cos(), half, radius * a0.sin());
        let p1 = Vec3::new(radius * a1.cos(), half, radius * a1.sin());
        let b0 = Vec3::new(p0.x, -half, p0.z);
        let b1 = Vec3::new(p1.x, -half, p1.z);
        let n0 = Vec3::new(a0.cos(), 0.0, a0.sin());
        let n1 = Vec3::new(a1.cos(), 0.0, a1.sin());
        mesh.push_quad(
            Vertex {
                position: p0,
                normal: n0,
            },
            Vertex {
                position: b0,
                normal: n0,
            },
            Vertex {
                position: b1,
                normal: n1,
            },
            Vertex {
                position: p1,
                normal: n1,
            },
        );
        let up = Vec3::new(0.0, 1.0, 0.0);
        mesh.push_triangle(
            Vertex {
                position: Vec3::new(0.0, half, 0.0),
                normal: up,
            },
            Vertex {
                position: p1,
                normal: up,
            },
            Vertex {
                position: p0,
                normal: up,
            },
        );
        let down = Vec3::new(0.0, -1.0, 0.0);
        mesh.push_triangle(
            Vertex {
                position: Vec3::new(0.0, -half, 0.0),
                normal: down,
            },
            Vertex {
                position: b0,
                normal: down,
            },
            Vertex {
                position: b1,
                normal: down,
            },
        );
    }
    mesh
}

/// Cone with its base at `-height/2` and its apex at `+height/2`.
pub fn cone(radius: f32, height: f32, segments: u32) -> Mesh {
    let segments = segments.max(3);
    let mut mesh = Mesh::new("cone");
    let half = height * 0.5;
    let apex = Vec3::new(0.0, half, 0.0);
    for segment in 0..segments {
        let a0 = std::f32::consts::TAU * segment as f32 / segments as f32;
        let a1 = std::f32::consts::TAU * (segment + 1) as f32 / segments as f32;
        let p0 = Vec3::new(radius * a0.cos(), -half, radius * a0.sin());
        let p1 = Vec3::new(radius * a1.cos(), -half, radius * a1.sin());
        let normal = Vec3::new(
            ((a0 + a1) * 0.5).cos(),
            radius / height,
            ((a0 + a1) * 0.5).sin(),
        )
        .normalized();
        mesh.push_triangle(
            Vertex {
                position: apex,
                normal,
            },
            Vertex {
                position: p0,
                normal,
            },
            Vertex {
                position: p1,
                normal,
            },
        );
        let down = Vec3::new(0.0, -1.0, 0.0);
        mesh.push_triangle(
            Vertex {
                position: Vec3::new(0.0, -half, 0.0),
                normal: down,
            },
            Vertex {
                position: p1,
                normal: down,
            },
            Vertex {
                position: p0,
                normal: down,
            },
        );
    }
    mesh
}

/// Torus in the XZ plane.
pub fn torus(major: f32, minor: f32, major_segments: u32, minor_segments: u32) -> Mesh {
    let major_segments = major_segments.max(3);
    let minor_segments = minor_segments.max(3);
    let mut mesh = Mesh::new("torus");
    let stride = minor_segments + 1;
    for i in 0..=major_segments {
        let u = std::f32::consts::TAU * i as f32 / major_segments as f32;
        for j in 0..=minor_segments {
            let v = std::f32::consts::TAU * j as f32 / minor_segments as f32;
            let center = Vec3::new(major * u.cos(), 0.0, major * u.sin());
            let normal = Vec3::new(v.cos() * u.cos(), v.sin(), v.cos() * u.sin());
            mesh.vertices.push(Vertex {
                position: center.add(normal.scale(minor)),
                normal,
            });
        }
    }
    for i in 0..major_segments {
        for j in 0..minor_segments {
            let a = i * stride + j;
            let b = a + stride;
            mesh.indices.extend_from_slice(&[a, b, b + 1]);
            mesh.indices.extend_from_slice(&[a, b + 1, a + 1]);
        }
    }
    mesh
}

/// Unit ground plane in the XZ plane facing +Y.
pub fn plane(size: f32) -> Mesh {
    let mut mesh = Mesh::new("plane");
    let h = size * 0.5;
    let up = Vec3::new(0.0, 1.0, 0.0);
    mesh.push_quad(
        Vertex {
            position: Vec3::new(-h, 0.0, h),
            normal: up,
        },
        Vertex {
            position: Vec3::new(h, 0.0, h),
            normal: up,
        },
        Vertex {
            position: Vec3::new(h, 0.0, -h),
            normal: up,
        },
        Vertex {
            position: Vec3::new(-h, 0.0, -h),
            normal: up,
        },
    );
    mesh
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::viewport::Vec3;

    #[test]
    fn box_has_twelve_triangles_and_unit_bounds() {
        let mesh = box_mesh();
        assert_eq!(mesh.triangles(), 12);
        let (minimum, maximum) = mesh.bounds().unwrap();
        assert!((minimum.x + 0.5).abs() < 1e-6);
        assert!((maximum.y - 0.5).abs() < 1e-6);
        assert!(mesh.vertices.iter().all(|v| (v.normal.length() - 1.0).abs() < 1e-5));
    }

    #[test]
    fn every_primitive_produces_triangles_and_normals() {
        for kind in PrimitiveKind::ALL {
            let mesh = primitive(kind, 8);
            assert!(mesh.triangles() > 0, "{} is empty", kind.as_str());
            assert_eq!(mesh.indices.len() % 3, 0);
            assert!(mesh.vertices.len() > 2);
            for index in &mesh.indices {
                assert!((*index as usize) < mesh.vertices.len());
            }
        }
    }

    #[test]
    fn sphere_indices_are_shared_vertices() {
        let sphere = primitive(PrimitiveKind::Sphere, 12);
        assert!(sphere.vertices.len() < sphere.triangles() * 3);
        let (minimum, maximum) = sphere.bounds().unwrap();
        assert!((minimum.y + 0.5).abs() < 1e-4);
        assert!((maximum.y - 0.5).abs() < 1e-4);
    }

    #[test]
    fn baking_a_transform_moves_vertices_only() {
        let mesh = box_mesh();
        let baked = mesh.transformed(Vec3::new(2.0, 0.0, 0.0), [0.0, 0.0, 0.0, 1.0], Vec3::new(1.0, 1.0, 1.0));
        assert_eq!(baked.triangles(), mesh.triangles());
        let (minimum, _) = baked.bounds().unwrap();
        assert!((minimum.x - 1.5).abs() < 1e-6);
    }

    #[test]
    fn obj_export_has_faces_and_normals() {
        let text = box_mesh().to_obj();
        assert_eq!(text.lines().filter(|line| line.starts_with("v ")).count(), 36);
        assert_eq!(text.lines().filter(|line| line.starts_with("vn ")).count(), 36);
        assert_eq!(text.lines().filter(|line| line.starts_with("f ")).count(), 12);
        assert!(text.contains("//"));
    }

    #[test]
    fn primitive_names_round_trip() {
        for kind in PrimitiveKind::ALL {
            assert_eq!(PrimitiveKind::parse(kind.as_str()), Some(kind));
        }
        assert_eq!(PrimitiveKind::parse("nope"), None);
    }
}
