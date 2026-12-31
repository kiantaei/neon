//! The 3D math behind the IDE's scene viewport.
//!
//! The viewport is a CPU renderer: it projects entity bounds into screen space
//! and hands sorted polygons to the IDE editor UI, which paints them.
//! HTML/CSS/JS exist ONLY in that IDE editor UI (`crates/neon-editor/web`) —
//! never in the engine runtime, exported game, or DLL package. This keeps the
//! engine untouched (no GL context, no window handle) while still giving a
//! real perspective, orbitable view of the level being edited.

use crate::scene::{Scene, Transform};

/// A 3D vector.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Vec3 {
    /// X component.
    pub x: f32,
    /// Y component.
    pub y: f32,
    /// Z component.
    pub z: f32,
}

impl Vec3 {
    /// Creates a vector.
    pub fn new(x: f32, y: f32, z: f32) -> Self {
        Self { x, y, z }
    }

    /// Vector addition.
    pub fn add(self, other: Self) -> Self {
        Self::new(self.x + other.x, self.y + other.y, self.z + other.z)
    }

    /// Vector subtraction.
    pub fn sub(self, other: Self) -> Self {
        Self::new(self.x - other.x, self.y - other.y, self.z - other.z)
    }

    /// Scalar multiplication.
    pub fn scale(self, factor: f32) -> Self {
        Self::new(self.x * factor, self.y * factor, self.z * factor)
    }

    /// Dot product.
    pub fn dot(self, other: Self) -> f32 {
        self.x * other.x + self.y * other.y + self.z * other.z
    }

    /// Cross product.
    pub fn cross(self, other: Self) -> Self {
        Self::new(
            self.y * other.z - self.z * other.y,
            self.z * other.x - self.x * other.z,
            self.x * other.y - self.y * other.x,
        )
    }

    /// Euclidean length.
    pub fn length(self) -> f32 {
        self.dot(self).sqrt()
    }

    /// Unit vector, or zero when the input is degenerate.
    pub fn normalized(self) -> Self {
        let length = self.length();
        if length <= f32::EPSILON {
            Self::default()
        } else {
            self.scale(1.0 / length)
        }
    }

    /// Rotates the vector by a quaternion `[x, y, z, w]`.
    pub fn rotate(self, quaternion: [f32; 4]) -> Self {
        let [qx, qy, qz, qw] = quaternion;
        // v' = v + 2 * w * (q x v) + 2 * (q x (q x v)) with q = (x, y, z)
        let q = Vec3::new(qx, qy, qz);
        let uv = q.cross(self);
        let uuv = q.cross(uv);
        self.add(uv.scale(2.0 * qw)).add(uuv.scale(2.0))
    }
}

/// A point projected into the viewport.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Projected {
    /// Screen X in logical pixels.
    pub x: f32,
    /// Screen Y in logical pixels.
    pub y: f32,
    /// Camera-space depth; larger is further away.
    pub depth: f32,
}

/// An orbit camera framing the scene.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Camera {
    /// Point the camera orbits and looks at.
    pub target: Vec3,
    /// Horizontal angle in radians.
    pub yaw: f32,
    /// Vertical angle in radians, clamped away from the poles.
    pub pitch: f32,
    /// Distance from the target.
    pub distance: f32,
    /// Vertical field of view in radians.
    pub fov_y: f32,
}

impl Default for Camera {
    fn default() -> Self {
        Self {
            target: Vec3::new(0.0, 1.0, 0.0),
            yaw: 0.72,
            pitch: 0.28,
            distance: 14.0,
            fov_y: 52.0_f32.to_radians(),
        }
    }
}

/// Minimum and maximum orbit distance.
const DISTANCE_RANGE: (f32, f32) = (1.2, 260.0);
/// Pitch is clamped just short of the poles to keep the up vector stable.
const PITCH_LIMIT: f32 = 1.5533; // ~89 degrees

impl Camera {
    /// Eye position derived from the orbit angles.
    pub fn eye(&self) -> Vec3 {
        let cos_pitch = self.pitch.cos();
        Vec3::new(
            self.target.x + self.distance * cos_pitch * self.yaw.sin(),
            self.target.y + self.distance * self.pitch.sin(),
            self.target.z + self.distance * cos_pitch * self.yaw.cos(),
        )
    }

    /// Camera basis: `(right, up, forward)`.
    pub fn basis(&self) -> (Vec3, Vec3, Vec3) {
        let forward = self.target.sub(self.eye()).normalized();
        let world_up = Vec3::new(0.0, 1.0, 0.0);
        let mut right = forward.cross(world_up).normalized();
        if right.length() <= f32::EPSILON {
            right = Vec3::new(1.0, 0.0, 0.0);
        }
        let up = right.cross(forward).normalized();
        (right, up, forward)
    }

    /// Orbits the camera by a mouse delta in pixels.
    pub fn orbit(&mut self, delta_x: f32, delta_y: f32) {
        self.yaw -= delta_x * 0.008;
        self.pitch = (self.pitch + delta_y * 0.008).clamp(-PITCH_LIMIT, PITCH_LIMIT);
    }

    /// Dollies towards or away from the target.
    pub fn zoom(&mut self, amount: f32) {
        self.distance = (self.distance * (1.0 - amount * 0.12))
            .clamp(DISTANCE_RANGE.0, DISTANCE_RANGE.1);
    }

    /// Slides the target in the camera plane.
    pub fn pan(&mut self, delta_x: f32, delta_y: f32) {
        let (right, up, _) = self.basis();
        let scale = self.distance * 0.0016;
        self.target = self
            .target
            .add(right.scale(-delta_x * scale))
            .add(up.scale(delta_y * scale));
    }

    /// Frames an axis-aligned box so the whole level is visible.
    pub fn frame(&mut self, minimum: Vec3, maximum: Vec3) {
        let center = minimum.add(maximum).scale(0.5);
        let size = maximum.sub(minimum);
        let radius = (size.length() * 0.5).max(1.0);
        self.target = center;
        self.distance = (radius / (self.fov_y * 0.5).tan()).max(DISTANCE_RANGE.0) * 1.35;
    }

    /// Applies simple WASD-style flying used by "Play" mode.
    pub fn fly(&mut self, forward_amount: f32, right_amount: f32) {
        let (right, _, forward) = self.basis();
        self.target = self
            .target
            .add(forward.scale(forward_amount))
            .add(right.scale(right_amount));
    }
}

/// Projects a world point into screen space.
pub fn project(camera: &Camera, width: f32, height: f32, point: Vec3) -> Option<Projected> {
    if width <= 1.0 || height <= 1.0 {
        return None;
    }
    let eye = camera.eye();
    let (right, up, forward) = camera.basis();
    let local = point.sub(eye);
    let depth = local.dot(forward);
    if depth <= 0.08 {
        return None;
    }
    let half_fov_tan = (camera.fov_y * 0.5).tan();
    let aspect = width / height;
    let x = local.dot(right) / (depth * half_fov_tan * aspect);
    let y = local.dot(up) / (depth * half_fov_tan);
    Some(Projected {
        x: width * 0.5 * (1.0 + x),
        y: height * 0.5 * (1.0 - y),
        depth,
    })
}

/// A shaded polygon handed to the painter.
#[derive(Clone, Copy, Debug)]
pub struct Face {
    /// Four screen-space corners in order.
    pub corners: [[f32; 2]; 4],
    /// Depth used for the painter's algorithm (larger draws first).
    pub depth: f32,
    /// Lambert term in `0..=1`, applied to the base colour.
    pub shade: f32,
    /// Palette index derived from the entity, so entities keep a stable tint.
    pub tint: usize,
    /// Entity index this face belongs to, used for picking.
    pub entity: usize,
}

/// A grid line on the ground plane.
#[derive(Clone, Copy, Debug)]
pub struct GridLine {
    /// Start point in screen space.
    pub start: [f32; 2],
    /// End point in screen space.
    pub end: [f32; 2],
    /// Whether this is a major (every fifth) line.
    pub major: bool,
    /// Axis marker: `0` for X, `1` for Z, `None` for plain grid lines.
    pub axis: Option<u8>,
}

/// Builds the shaded box faces for every entity in the scene.
pub fn scene_faces(scene: &Scene, camera: &Camera, width: f32, height: f32) -> Vec<Face> {
    let light = Vec3::new(-0.42, 0.82, 0.39).normalized();
    let mut faces = Vec::new();
    for (index, entity) in scene.entities.iter().enumerate() {
        faces.extend(entity_faces(
            entity.transform,
            index,
            camera,
            width,
            height,
            light,
        ));
    }
    // Painter's algorithm: far faces first.
    faces.sort_by(|left, right| {
        right
            .depth
            .partial_cmp(&left.depth)
            .unwrap_or(std::cmp::Ordering::Equal)
    });
    faces
}

fn entity_faces(
    transform: Transform,
    entity: usize,
    camera: &Camera,
    width: f32,
    height: f32,
    light: Vec3,
) -> Vec<Face> {
    let size = [
        transform.scale[0].abs().max(0.05),
        transform.scale[1].abs().max(0.05),
        transform.scale[2].abs().max(0.05),
    ];
    let half = Vec3::new(size[0] * 0.5, size[1] * 0.5, size[2] * 0.5);
    let center = Vec3::new(
        transform.position[0],
        transform.position[1],
        transform.position[2],
    );
    let mut corners = [Vec3::default(); 8];
    let mut slot = 0;
    for x in [-1.0_f32, 1.0] {
        for y in [-1.0_f32, 1.0] {
            for z in [-1.0_f32, 1.0] {
                let local = Vec3::new(half.x * x, half.y * y, half.z * z);
                corners[slot] = center.add(local.rotate(transform.rotation));
                slot += 1;
            }
        }
    }
    // Corner order: index = x*4 + y*2 + z with -1 before +1.
    const QUADS: [[usize; 4]; 6] = [
        [4, 5, 7, 6], // +X
        [0, 2, 3, 1], // -X
        [2, 6, 7, 3], // +Y
        [0, 1, 5, 4], // -Y
        [1, 3, 7, 5], // +Z
        [0, 4, 6, 2], // -Z
    ];
    const NORMALS: [Vec3; 6] = [
        Vec3 {
            x: 1.0,
            y: 0.0,
            z: 0.0,
        },
        Vec3 {
            x: -1.0,
            y: 0.0,
            z: 0.0,
        },
        Vec3 {
            x: 0.0,
            y: 1.0,
            z: 0.0,
        },
        Vec3 {
            x: 0.0,
            y: -1.0,
            z: 0.0,
        },
        Vec3 {
            x: 0.0,
            y: 0.0,
            z: 1.0,
        },
        Vec3 {
            x: 0.0,
            y: 0.0,
            z: -1.0,
        },
    ];

    let eye = camera.eye();
    let mut faces = Vec::new();
    for (quad, normal) in QUADS.iter().zip(NORMALS.iter()) {
        let projected: Vec<Projected> = quad
            .iter()
            .filter_map(|index| project(camera, width, height, corners[*index]))
            .collect();
        if projected.len() != 4 {
            continue;
        }
        let world_normal = normal.rotate(transform.rotation);
        let face_center = corners[quad[0]]
            .add(corners[quad[1]])
            .add(corners[quad[2]])
            .add(corners[quad[3]])
            .scale(0.25);
        // Back-face culling using the view direction.
        if world_normal.dot(face_center.sub(eye)) >= 0.0 {
            continue;
        }
        let shade = (0.32 + 0.75 * world_normal.dot(light).max(0.0)).clamp(0.15, 1.15);
        let depth = projected.iter().map(|point| point.depth).sum::<f32>() / 4.0;
        faces.push(Face {
            corners: [
                [projected[0].x, projected[0].y],
                [projected[1].x, projected[1].y],
                [projected[2].x, projected[2].y],
                [projected[3].x, projected[3].y],
            ],
            depth,
            shade,
            tint: entity,
            entity,
        });
    }
    faces
}

/// Builds ground grid lines and the two coloured axes.
pub fn grid_lines(camera: &Camera, width: f32, height: f32, extent: f32, step: f32) -> Vec<GridLine> {
    let mut lines = Vec::new();
    if step <= 0.0 || width <= 1.0 || height <= 1.0 {
        return lines;
    }
    let count = (extent / step).ceil() as i32;
    let extent_snapped = count as f32 * step;
    for index in -count..=count {
        let coordinate = index as f32 * step;
        let major = index % 5 == 0;

        // Line parallel to Z, drawn red on the world Z axis.
        if let Some((start, end)) = project_segment(
            camera,
            width,
            height,
            Vec3::new(coordinate, 0.0, -extent_snapped),
            Vec3::new(coordinate, 0.0, extent_snapped),
        ) {
            lines.push(GridLine {
                start,
                end,
                major,
                axis: if index == 0 { Some(0) } else { None },
            });
        }
        // Line parallel to X, drawn blue-ish on the world X axis.
        if let Some((start, end)) = project_segment(
            camera,
            width,
            height,
            Vec3::new(-extent_snapped, 0.0, coordinate),
            Vec3::new(extent_snapped, 0.0, coordinate),
        ) {
            lines.push(GridLine {
                start,
                end,
                major,
                axis: if index == 0 { Some(1) } else { None },
            });
        }
    }
    lines
}

/// Projects a world-space segment, clipping it against the near plane first.
///
/// Grid lines are long, so one of their endpoints is routinely behind the
/// camera. Dropping those lines would make the floor vanish exactly where the
/// user is looking.
pub fn project_segment(
    camera: &Camera,
    width: f32,
    height: f32,
    from: Vec3,
    to: Vec3,
) -> Option<([f32; 2], [f32; 2])> {
    const NEAR: f32 = 0.08;
    let eye = camera.eye();
    let (_, _, forward) = camera.basis();
    let depth_from = from.sub(eye).dot(forward);
    let depth_to = to.sub(eye).dot(forward);
    if depth_from <= NEAR && depth_to <= NEAR {
        return None;
    }
    let (mut start, mut end) = (from, to);
    if depth_from <= NEAR {
        let t = (NEAR - depth_from) / (depth_to - depth_from);
        start = lerp(from, to, t);
    } else if depth_to <= NEAR {
        let t = (NEAR - depth_to) / (depth_from - depth_to);
        end = lerp(to, from, t);
    }
    let projected_start = project(camera, width, height, start)?;
    let projected_end = project(camera, width, height, end)?;
    Some((
        [projected_start.x, projected_start.y],
        [projected_end.x, projected_end.y],
    ))
}

/// Linear interpolation between two points.
fn lerp(from: Vec3, to: Vec3, t: f32) -> Vec3 {
    from.add(to.sub(from).scale(t))
}

/// Picks the entity whose projected box contains the screen point, preferring
/// the closest one.
pub fn pick_entity(
    scene: &Scene,
    camera: &Camera,
    width: f32,
    height: f32,
    position: [f32; 2],
) -> Option<usize> {
    let faces = scene_faces(scene, camera, width, height);
    let mut best: Option<(usize, f32)> = None;
    for face in faces.iter().rev() {
        if point_in_quad(position, &face.corners) {
            match best {
                Some((_, depth)) if depth <= face.depth => {}
                _ => best = Some((face.entity, face.depth)),
            }
        }
    }
    best.map(|(entity, _)| entity)
}

fn point_in_quad(point: [f32; 2], quad: &[[f32; 2]; 4]) -> bool {
    let mut inside = false;
    let mut previous = 3;
    for current in 0..4 {
        let start = quad[current];
        let end = quad[previous];
        let intersects = (start[1] > point[1]) != (end[1] > point[1])
            && point[0]
                < (end[0] - start[0]) * (point[1] - start[1]) / (end[1] - start[1]) + start[0];
        if intersects {
            inside = !inside;
        }
        previous = current;
    }
    inside
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::scene::Scene;

    #[test]
    fn projects_and_culls() {
        let camera = Camera::default();
        let front = project(&camera, 800.0, 600.0, camera.target);
        assert!(front.is_some(), "target must be visible");
        let behind = project(
            &camera,
            800.0,
            600.0,
            camera.eye().add(camera.target.sub(camera.eye()).scale(-2.0)),
        );
        assert!(behind.is_none(), "points behind the camera are culled");
    }

    #[test]
    fn orbit_clamps_pitch() {
        let mut camera = Camera::default();
        camera.orbit(0.0, 10000.0);
        assert!(camera.pitch <= PITCH_LIMIT);
        camera.orbit(0.0, -100000.0);
        assert!(camera.pitch >= -PITCH_LIMIT);
    }

    #[test]
    fn zoom_respects_limits() {
        let mut camera = Camera::default();
        for _ in 0..200 {
            camera.zoom(1.0);
        }
        assert!(camera.distance >= DISTANCE_RANGE.0);
        for _ in 0..400 {
            camera.zoom(-1.0);
        }
        assert!(camera.distance <= DISTANCE_RANGE.1);
    }

    #[test]
    fn generates_one_box_of_faces_per_entity() {
        let mut scene = Scene::new("Boxes");
        scene.add_entity("Cube", crate::scene::Transform::default());
        let camera = Camera {
            target: Vec3::new(0.0, 0.0, 0.0),
            distance: 8.0,
            ..Camera::default()
        };
        let faces = scene_faces(&scene, &camera, 800.0, 600.0);
        assert!(!faces.is_empty(), "expected visible faces");
        assert!(faces.len() <= 6, "a box has at most six faces");
        // Faces are sorted far to near.
        for pair in faces.windows(2) {
            assert!(pair[0].depth >= pair[1].depth);
        }
    }

    #[test]
    fn grid_contains_coloured_axes() {
        let camera = Camera::default();
        let lines = grid_lines(&camera, 800.0, 600.0, 20.0, 2.0);
        assert!(!lines.is_empty());
        assert!(lines.iter().any(|line| line.axis == Some(0)));
        assert!(lines.iter().any(|line| line.axis == Some(1)));
        assert!(lines.iter().any(|line| line.major));
    }

    #[test]
    fn frames_scene_bounds() {
        let mut camera = Camera::default();
        camera.frame(Vec3::new(-10.0, 0.0, -10.0), Vec3::new(10.0, 4.0, 10.0));
        assert!(camera.distance > 10.0);
        assert_eq!(camera.target, Vec3::new(0.0, 2.0, 0.0));
    }

    #[test]
    fn yaw_rotation_maps_x_onto_negative_z() {
        // A 90 degree right-handed rotation about +Y sends +X to -Z and keeps
        // every length intact.
        let quaternion = [
            0.0,
            (std::f32::consts::FRAC_PI_4).sin(),
            0.0,
            (std::f32::consts::FRAC_PI_4).cos(),
        ];
        let axis = Vec3::new(1.0, 0.0, 0.0).rotate(quaternion);
        assert!(axis.x.abs() < 1e-4, "x should collapse: {axis:?}");
        assert!(axis.z < -0.99, "+X should point towards -Z: {axis:?}");

        let vector = Vec3::new(1.0, 2.0, 3.0);
        let rotated = vector.rotate(quaternion);
        assert!((rotated.length() - vector.length()).abs() < 1e-4);
        assert!((rotated.x - vector.z).abs() < 1e-4);
        assert!((rotated.z + vector.x).abs() < 1e-4);
        assert_eq!(rotated.y, vector.y);
    }

    #[test]
    fn picks_the_entity_under_the_cursor() {
        let mut scene = Scene::new("Pick");
        scene.add_entity(
            "Cube",
            crate::scene::Transform::from_position([0.0, 0.0, 0.0]),
        );
        let camera = Camera {
            target: Vec3::new(0.0, 0.0, 0.0),
            distance: 8.0,
            ..Camera::default()
        };
        let center = project(&camera, 800.0, 600.0, Vec3::new(0.0, 0.0, 0.0)).unwrap();
        let picked = pick_entity(&scene, &camera, 800.0, 600.0, [center.x, center.y]);
        assert_eq!(picked, Some(0));
        assert_eq!(pick_entity(&scene, &camera, 800.0, 600.0, [2.0, 2.0]), None);
    }
}
