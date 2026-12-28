//! Articulated multi-part characters with procedural locomotion & idle animations.
//!
//! Instead of a single static primitive, NEON provides distinct built-in hero and
//! NPC archetypes (`Runner`, `Knight`, `Bot`, `Wisp`) plus `Custom` (any Studio
//! `.model.json` / imported `.glb`). Mesh indices are pooled once per scene so
//! animating dozens of characters adds zero allocations per frame.

use crate::mesh;
use crate::render::{self, Instance, Material};
use crate::viewport::Vec3;

/// Selectable character archetypes for the player and AI agents.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum CharacterKind {
    /// Articulated cyber-athletic hero with visor, jacket, and animated stride.
    #[default]
    Runner,
    /// Armored sentinel with plumed helm, pauldrons, shield, and sword.
    Knight,
    /// Sleek hovering sci-fi drone with glowing optic core and twin thrusters.
    Bot,
    /// Mystical guardian spirit with crystalline core and orbiting runes.
    Wisp,
    /// Uses the project's active Studio `.model.json` / `.glb` asset.
    Custom,
}

impl CharacterKind {
    /// Every archetype in UI order.
    pub const ALL: [CharacterKind; 5] = [
        CharacterKind::Runner,
        CharacterKind::Knight,
        CharacterKind::Bot,
        CharacterKind::Wisp,
        CharacterKind::Custom,
    ];

    /// Stable CLI/JSON identifier.
    pub fn as_str(self) -> &'static str {
        match self {
            CharacterKind::Runner => "runner",
            CharacterKind::Knight => "knight",
            CharacterKind::Bot => "bot",
            CharacterKind::Wisp => "wisp",
            CharacterKind::Custom => "custom",
        }
    }

    /// Display label.
    pub fn label(self) -> &'static str {
        match self {
            CharacterKind::Runner => "Runner",
            CharacterKind::Knight => "Knight",
            CharacterKind::Bot => "Bot",
            CharacterKind::Wisp => "Wisp",
            CharacterKind::Custom => "Custom Model",
        }
    }

    /// Parses an archetype identifier (case/separator insensitive).
    pub fn parse(name: &str) -> Option<Self> {
        let s: String = name
            .chars()
            .filter(|c| !matches!(c, ' ' | '-' | '_'))
            .map(|c| c.to_ascii_lowercase())
            .collect();
        match s.as_str() {
            "runner" | "hero" | "player" | "human" => Some(CharacterKind::Runner),
            "knight" | "guard" | "sentinel" => Some(CharacterKind::Knight),
            "bot" | "drone" | "mech" | "robot" => Some(CharacterKind::Bot),
            "wisp" | "spirit" | "companion" => Some(CharacterKind::Wisp),
            "custom" | "model" | "glb" => Some(CharacterKind::Custom),
            _ => None,
        }
    }

    /// Default accent colour (linear RGB).
    pub fn accent(self) -> [f32; 3] {
        match self {
            CharacterKind::Runner => [0.16, 0.90, 0.95],
            CharacterKind::Knight => [0.95, 0.72, 0.24],
            CharacterKind::Bot => [0.98, 0.34, 0.38],
            CharacterKind::Wisp => [0.58, 0.48, 1.0],
            CharacterKind::Custom => [0.95, 0.55, 0.22],
        }
    }
}

/// Shared primitive pool so characters animate without re-uploading meshes.
#[derive(Clone, Copy, Debug)]
pub struct CharacterMeshes {
    /// Unit box `[-0.5, 0.5]`.
    pub box_id: usize,
    /// Smooth sphere radius `0.5`.
    pub sphere_id: usize,
    /// Cylinder radius `0.5`, height `1.0`.
    pub cyl_id: usize,
    /// Cone radius `0.5`, height `1.0`.
    pub cone_id: usize,
    /// Torus major `0.35`, minor `0.15`.
    pub torus_id: usize,
}

impl CharacterMeshes {
    /// Registers the five lightweight shared character primitives into `scene`.
    pub fn register(scene: &mut render::Scene) -> Self {
        Self {
            box_id: scene.add_mesh(mesh::box_mesh()),
            sphere_id: scene.add_mesh(mesh::sphere(0.5, 14, 10)),
            cyl_id: scene.add_mesh(mesh::cylinder(0.5, 1.0, 12)),
            cone_id: scene.add_mesh(mesh::cone(0.5, 1.0, 10)),
            torus_id: scene.add_mesh(mesh::torus(0.35, 0.15, 18, 8)),
        }
    }
}

/// Runtime pose passed to [`emit_character`].
#[derive(Clone, Copy, Debug)]
pub struct Pose {
    /// Body centre in world space (feet sit at `position.y - 0.9`).
    pub position: Vec3,
    /// Facing yaw in radians (`0` faces `-Z`, matching the chase camera).
    pub yaw: f32,
    /// Elapsed animation clock in seconds.
    pub time: f32,
    /// Normalised horizontal speed in `0..=1.5`.
    pub speed_ratio: f32,
    /// Whether the actor is grounded (drives jump/air pose).
    pub on_ground: bool,
    /// Primary accent tint override (e.g. alert red for enemies, cyan for allies).
    pub accent: [f32; 3],
    /// Optional uniform scale multiplier.
    pub scale: f32,
}

impl Pose {
    /// Default grounded idle pose.
    pub fn new(position: Vec3, accent: [f32; 3]) -> Self {
        Self {
            position,
            yaw: 0.0,
            time: 0.0,
            speed_ratio: 0.0,
            on_ground: true,
            accent,
            scale: 1.0,
        }
    }
}

fn quat_y(yaw: f32) -> [f32; 4] {
    let h = yaw * 0.5;
    [0.0, h.sin(), 0.0, h.cos()]
}

fn quat_yx(yaw: f32, pitch: f32) -> [f32; 4] {
    let (hy, hp) = (yaw * 0.5, pitch * 0.5);
    let (sy, cy) = hy.sin_cos();
    let (sx, cx) = hp.sin_cos();
    [cy * sx, sy * cx, -sy * sx, cy * cx]
}

fn place(
    scene: &mut render::Scene,
    mesh_id: usize,
    pose: Pose,
    local: Vec3,
    size: Vec3,
    pitch: f32,
    material: Material,
) {
    let s = pose.scale;
    let rot_y = quat_y(pose.yaw);
    let world = pose.position.add(local.scale(s).rotate(rot_y));
    let rot = if pitch.abs() > 1e-4 {
        quat_yx(pose.yaw, pitch)
    } else {
        rot_y
    };
    scene.add_instance(
        Instance::new(mesh_id, world)
            .with_scale(size.scale(s))
            .with_rotation(rot)
            .with_material(material),
    );
}

/// Appends the articulated instances for `kind` into `scene`.
///
/// Feet sit cleanly at `pose.position.y - 0.9 * pose.scale` so characters rest
/// flush on the ground plane and platforms.
pub fn emit_character(
    scene: &mut render::Scene,
    meshes: CharacterMeshes,
    kind: CharacterKind,
    pose: Pose,
) {
    let run = pose.speed_ratio.clamp(0.0, 1.5);
    let phase = pose.time * (3.0 + run * 9.5);
    let swing = if pose.on_ground {
        phase.sin() * 0.65 * run.min(1.0)
    } else {
        0.48
    };
    let bob = if pose.on_ground {
        (phase * 2.0).sin().abs() * 0.05 * run.min(1.0) + (pose.time * 2.2).sin() * 0.015
    } else {
        0.04
    };
    let glow = Material::new(pose.accent)
        .with_roughness(0.18)
        .with_metallic(0.45)
        .with_emissive(0.75);

    match kind {
        CharacterKind::Runner | CharacterKind::Custom => {
            let jacket = Material::new([0.14, 0.18, 0.25])
                .with_roughness(0.48)
                .with_metallic(0.25);
            let pants = Material::new([0.10, 0.12, 0.17]).with_roughness(0.72);
            let skin = Material::new([0.90, 0.72, 0.58]).with_roughness(0.62);
            let boots = Material::new([0.22, 0.25, 0.30])
                .with_roughness(0.40)
                .with_metallic(0.35);

            // Legs + boots
            for side in [-1.0_f32, 1.0] {
                let s = swing * side;
                let lx = side * 0.14;
                place(
                    scene,
                    meshes.box_id,
                    pose,
                    Vec3::new(lx, -0.45 + bob + s * 0.08, -s * 0.20),
                    Vec3::new(0.18, 0.56, 0.19),
                    s,
                    pants,
                );
                place(
                    scene,
                    meshes.box_id,
                    pose,
                    Vec3::new(lx, -0.79 + bob + s.abs() * 0.06, -s * 0.34 - 0.05),
                    Vec3::new(0.20, 0.19, 0.30),
                    s * 0.5,
                    boots,
                );
            }
            // Torso + chest accent core + backpack
            place(
                scene,
                meshes.box_id,
                pose,
                Vec3::new(0.0, 0.10 + bob, 0.0),
                Vec3::new(0.48, 0.62, 0.28),
                run * 0.10,
                jacket,
            );
            place(
                scene,
                meshes.box_id,
                pose,
                Vec3::new(0.0, 0.16 + bob, -0.15),
                Vec3::new(0.26, 0.12, 0.06),
                run * 0.10,
                glow,
            );
            place(
                scene,
                meshes.box_id,
                pose,
                Vec3::new(0.0, 0.16 + bob, 0.20),
                Vec3::new(0.32, 0.42, 0.14),
                run * 0.10,
                Material::new([0.22, 0.26, 0.34]).with_metallic(0.45).with_roughness(0.35),
            );
            // Glowing pack strip (clearly visible from the chase camera!)
            place(
                scene,
                meshes.box_id,
                pose,
                Vec3::new(0.0, 0.18 + bob, 0.28),
                Vec3::new(0.16, 0.26, 0.04),
                run * 0.10,
                glow,
            );
            // Arms
            for side in [-1.0_f32, 1.0] {
                let s = -swing * side;
                place(
                    scene,
                    meshes.box_id,
                    pose,
                    Vec3::new(side * 0.34, 0.08 + bob, -s * 0.16),
                    Vec3::new(0.16, 0.54, 0.16),
                    s,
                    jacket,
                );
                place(
                    scene,
                    meshes.sphere_id,
                    pose,
                    Vec3::new(side * 0.34, -0.18 + bob + s.abs() * 0.06, -s * 0.32),
                    Vec3::new(0.16, 0.16, 0.16),
                    0.0,
                    skin,
                );
            }
            // Head + helmet visor
            place(
                scene,
                meshes.sphere_id,
                pose,
                Vec3::new(0.0, 0.62 + bob, 0.0),
                Vec3::new(0.40, 0.42, 0.40),
                0.0,
                skin,
            );
            place(
                scene,
                meshes.box_id,
                pose,
                Vec3::new(0.0, 0.72 + bob, 0.02),
                Vec3::new(0.42, 0.22, 0.42),
                0.0,
                jacket,
            );
            place(
                scene,
                meshes.box_id,
                pose,
                Vec3::new(0.0, 0.64 + bob, -0.20),
                Vec3::new(0.32, 0.11, 0.07),
                0.0,
                glow,
            );
        }
        CharacterKind::Knight => {
            let steel = Material::new([0.62, 0.67, 0.74])
                .with_roughness(0.28)
                .with_metallic(0.82);
            let dark = Material::new([0.16, 0.18, 0.24])
                .with_roughness(0.55)
                .with_metallic(0.40);
            let trim = Material::new(pose.accent)
                .with_roughness(0.24)
                .with_metallic(0.85);
            let cape = Material::new([0.52, 0.12, 0.16]).with_roughness(0.82);

            // Greaves
            for side in [-1.0_f32, 1.0] {
                let s = swing * 0.8 * side;
                place(
                    scene,
                    meshes.cyl_id,
                    pose,
                    Vec3::new(side * 0.16, -0.48 + bob, -s * 0.16),
                    Vec3::new(0.22, 0.76, 0.22),
                    s,
                    steel,
                );
            }
            // Cuirass + tabard trim + cape
            place(
                scene,
                meshes.box_id,
                pose,
                Vec3::new(0.0, 0.14 + bob, 0.0),
                Vec3::new(0.58, 0.68, 0.36),
                0.0,
                steel,
            );
            place(
                scene,
                meshes.box_id,
                pose,
                Vec3::new(0.0, 0.12 + bob, 0.24),
                Vec3::new(0.50, 0.78, 0.07),
                0.18 + run * 0.35 + (pose.time * 4.0).sin() * 0.05,
                cape,
            );
            // Pauldrons
            for side in [-1.0_f32, 1.0] {
                place(
                    scene,
                    meshes.sphere_id,
                    pose,
                    Vec3::new(side * 0.40, 0.34 + bob, 0.0),
                    Vec3::new(0.30, 0.26, 0.30),
                    0.0,
                    trim,
                );
            }
            // Shield (left) + Sword (right)
            place(
                scene,
                meshes.box_id,
                pose,
                Vec3::new(-0.48, 0.06 + bob, -0.14),
                Vec3::new(0.10, 0.56, 0.44),
                swing * 0.25,
                dark,
            );
            place(
                scene,
                meshes.box_id,
                pose,
                Vec3::new(-0.54, 0.06 + bob, -0.14),
                Vec3::new(0.04, 0.36, 0.24),
                swing * 0.25,
                glow,
            );
            place(
                scene,
                meshes.box_id,
                pose,
                Vec3::new(0.46, 0.08 + bob, -0.22),
                Vec3::new(0.07, 0.72, 0.09),
                -0.65 - swing * 0.5,
                Material::new([0.85, 0.90, 0.96]).with_roughness(0.16).with_metallic(0.95),
            );
            // Helm + visor + plume
            place(
                scene,
                meshes.box_id,
                pose,
                Vec3::new(0.0, 0.66 + bob, 0.0),
                Vec3::new(0.38, 0.40, 0.40),
                0.0,
                steel,
            );
            place(
                scene,
                meshes.box_id,
                pose,
                Vec3::new(0.0, 0.64 + bob, -0.21),
                Vec3::new(0.28, 0.08, 0.04),
                0.0,
                glow,
            );
            place(
                scene,
                meshes.cone_id,
                pose,
                Vec3::new(0.0, 0.94 + bob, 0.08),
                Vec3::new(0.16, 0.28, 0.28),
                0.35,
                trim,
            );
        }
        CharacterKind::Bot => {
            let hover = (pose.time * 3.6).sin() * 0.10 + if pose.on_ground { 0.0 } else { 0.14 };
            let hull = Material::new([0.24, 0.27, 0.33])
                .with_roughness(0.28)
                .with_metallic(0.75);
            let plate = Material::new([0.78, 0.82, 0.88])
                .with_roughness(0.24)
                .with_metallic(0.60);

            // Chassis + glowing optic core + back thruster ring
            place(
                scene,
                meshes.sphere_id,
                pose,
                Vec3::new(0.0, 0.18 + hover, 0.0),
                Vec3::new(0.78, 0.72, 0.74),
                run * 0.22,
                plate,
            );
            place(
                scene,
                meshes.sphere_id,
                pose,
                Vec3::new(0.0, 0.20 + hover, -0.34),
                Vec3::new(0.30, 0.24, 0.18),
                0.0,
                glow,
            );
            place(
                scene,
                meshes.torus_id,
                pose,
                Vec3::new(0.0, -0.26 + hover, 0.0),
                Vec3::new(0.86, 0.40, 0.86),
                0.0,
                glow,
            );
            // Floating shoulder pods + manipulator arms
            for side in [-1.0_f32, 1.0] {
                let b = (pose.time * 4.5 + side).sin() * 0.05;
                place(
                    scene,
                    meshes.box_id,
                    pose,
                    Vec3::new(side * 0.56, 0.28 + hover + b, 0.06),
                    Vec3::new(0.22, 0.32, 0.44),
                    run * 0.35,
                    hull,
                );
                place(
                    scene,
                    meshes.cyl_id,
                    pose,
                    Vec3::new(side * 0.56, -0.02 + hover + b, -0.18),
                    Vec3::new(0.12, 0.36, 0.12),
                    -0.4 + swing * 0.25 * side,
                    hull,
                );
            }
            // Hover stabilizers
            place(
                scene,
                meshes.cone_id,
                pose,
                Vec3::new(0.0, -0.46 + hover, 0.0),
                Vec3::new(0.38, 0.42, 0.38),
                std::f32::consts::PI,
                hull,
            );
        }
        CharacterKind::Wisp => {
            let hover = (pose.time * 2.8).sin() * 0.14;
            let robe = Material::new([0.16, 0.18, 0.32])
                .with_roughness(0.35)
                .with_metallic(0.25);
            // Flowing mantle + luminous core + outer ring + 3 orbiting runes
            place(
                scene,
                meshes.cone_id,
                pose,
                Vec3::new(0.0, -0.16 + hover, 0.0),
                Vec3::new(0.76, 1.15, 0.76),
                run * 0.18,
                robe,
            );
            place(
                scene,
                meshes.sphere_id,
                pose,
                Vec3::new(0.0, 0.48 + hover, 0.0),
                Vec3::new(0.50, 0.50, 0.50),
                0.0,
                glow,
            );
            place(
                scene,
                meshes.torus_id,
                pose,
                Vec3::new(0.0, 0.48 + hover, 0.0),
                Vec3::new(1.12, 0.34, 1.12),
                0.45 + pose.time * 0.8,
                Material::new([0.92, 0.88, 1.0])
                    .with_roughness(0.18)
                    .with_metallic(0.70)
                    .with_emissive(0.40),
            );
            for i in 0..3 {
                let a = pose.time * 2.2 + i as f32 * std::f32::consts::TAU / 3.0;
                place(
                    scene,
                    meshes.sphere_id,
                    pose,
                    Vec3::new(a.cos() * 0.58, 0.30 + hover + (a * 2.0).sin() * 0.12, a.sin() * 0.58),
                    Vec3::new(0.16, 0.16, 0.16),
                    0.0,
                    glow,
                );
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn every_character_archetype_emits_multi_part_geometry() {
        for kind in CharacterKind::ALL {
            let mut scene = render::Scene::new();
            let pool = CharacterMeshes::register(&mut scene);
            emit_character(
                &mut scene,
                pool,
                kind,
                Pose::new(Vec3::new(0.0, 0.9, 0.0), kind.accent()),
            );
            assert!(
                scene.instances.len() >= 5,
                "{} should have multiple articulated parts",
                kind.label()
            );
        }
    }
}
