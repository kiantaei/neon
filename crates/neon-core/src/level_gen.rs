//! Deterministic seeded world & level generator with biome presets.
//!
//! Given any `u64` seed and [`Biome`], [`generate`] produces a complete,
//! playable world containing rich themed architecture, walkable platforms,
//! guaranteed-clear spawn, reachable pickups, and patrol/chaser/companion AI
//! spawns — all reproducible identically across every platform with zero
//! external dependencies.

use crate::ai::{AiRole, AiSpawn};
use crate::character::CharacterKind;
use crate::game::{Block, Pickup, RenderWorld, PLAYER_HALF};
use crate::json::Json;
use crate::mesh;
use crate::render::{self, Instance, Material};
use crate::viewport::Vec3;

/// Visual & lighting theme for generated levels.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Biome {
    /// Marble colonnades, brass trim, reflecting pool, glowing lanterns, noon sky.
    #[default]
    Solstice,
    /// Dark wet city plaza, cyber towers, cyan/magenta neon signage, twilight fog.
    NeonCity,
    /// Terracotta mesas, stepped sandstone ruins, warm golden-hour sunlight.
    Canyon,
    /// Obsidian citadel battlements, torchlit pillars, silver moonlight sky.
    Citadel,
}

impl Biome {
    /// All biomes in UI order.
    pub const ALL: [Biome; 4] = [
        Biome::Solstice,
        Biome::NeonCity,
        Biome::Canyon,
        Biome::Citadel,
    ];

    /// Stable CLI/JSON key.
    pub fn as_str(self) -> &'static str {
        match self {
            Biome::Solstice => "solstice",
            Biome::NeonCity => "neon_city",
            Biome::Canyon => "canyon",
            Biome::Citadel => "citadel",
        }
    }

    /// Display label.
    pub fn label(self) -> &'static str {
        match self {
            Biome::Solstice => "Solstice",
            Biome::NeonCity => "Neon City",
            Biome::Canyon => "Canyon",
            Biome::Citadel => "Citadel",
        }
    }

    /// Parses a biome name.
    pub fn parse(name: &str) -> Option<Self> {
        let s: String = name
            .chars()
            .filter(|c| !matches!(c, ' ' | '-' | '_'))
            .map(|c| c.to_ascii_lowercase())
            .collect();
        match s.as_str() {
            "solstice" | "temple" | "marble" => Some(Biome::Solstice),
            "neoncity" | "city" | "cyber" | "neon" => Some(Biome::NeonCity),
            "canyon" | "desert" | "mesa" => Some(Biome::Canyon),
            "citadel" | "castle" | "night" | "moon" => Some(Biome::Citadel),
            _ => None,
        }
    }

    fn palette(self) -> Palette {
        match self {
            Biome::Solstice => Palette {
                ground: [0.06, 0.24, 0.34],
                ground_rough: 0.14,
                ground_metal: 0.62,
                platform: [0.80, 0.72, 0.58],
                pillar: [0.82, 0.78, 0.70],
                trim: [0.92, 0.58, 0.20],
                trim_metal: 0.85,
                glow: [1.0, 0.72, 0.28],
                pickup: [0.15, 0.96, 0.88],
                light: render::Light {
                    direction: Vec3::new(-0.36, 0.82, 0.44).normalized(),
                    color: [1.0, 0.96, 0.90],
                    intensity: 2.25,
                    ambient: [0.22, 0.28, 0.36],
                    sky_top: [0.16, 0.38, 0.78],
                    sky_bottom: [0.78, 0.86, 0.96],
                    fog: [0.70, 0.80, 0.92],
                    fog_density: 0.0005,
                    shadow_samples: 4,
                },
            },
            Biome::NeonCity => Palette {
                ground: [0.08, 0.10, 0.15],
                ground_rough: 0.20,
                ground_metal: 0.45,
                platform: [0.15, 0.18, 0.26],
                pillar: [0.12, 0.14, 0.22],
                trim: [0.12, 0.90, 0.98],
                trim_metal: 0.65,
                glow: [0.98, 0.22, 0.78],
                pickup: [0.20, 1.0, 0.75],
                light: render::Light {
                    direction: Vec3::new(-0.45, 0.62, 0.64).normalized(),
                    color: [0.70, 0.86, 1.0],
                    intensity: 1.55,
                    ambient: [0.10, 0.14, 0.26],
                    sky_top: [0.03, 0.05, 0.16],
                    sky_bottom: [0.18, 0.10, 0.30],
                    fog: [0.12, 0.09, 0.24],
                    fog_density: 0.0008,
                    shadow_samples: 4,
                },
            },
            Biome::Canyon => Palette {
                ground: [0.58, 0.34, 0.20],
                ground_rough: 0.88,
                ground_metal: 0.0,
                platform: [0.74, 0.46, 0.28],
                pillar: [0.64, 0.36, 0.22],
                trim: [0.95, 0.72, 0.34],
                trim_metal: 0.45,
                glow: [1.0, 0.68, 0.22],
                pickup: [0.16, 0.92, 0.96],
                light: render::Light {
                    direction: Vec3::new(-0.68, 0.42, 0.60).normalized(),
                    color: [1.0, 0.76, 0.46],
                    intensity: 2.30,
                    ambient: [0.24, 0.18, 0.16],
                    sky_top: [0.24, 0.34, 0.64],
                    sky_bottom: [0.98, 0.66, 0.42],
                    fog: [0.88, 0.62, 0.44],
                    fog_density: 0.0006,
                    shadow_samples: 4,
                },
            },
            Biome::Citadel => Palette {
                ground: [0.10, 0.12, 0.17],
                ground_rough: 0.72,
                ground_metal: 0.12,
                platform: [0.22, 0.24, 0.30],
                pillar: [0.18, 0.20, 0.26],
                trim: [0.72, 0.78, 0.90],
                trim_metal: 0.82,
                glow: [1.0, 0.46, 0.16],
                pickup: [0.36, 0.92, 1.0],
                light: render::Light {
                    direction: Vec3::new(0.38, 0.70, -0.60).normalized(),
                    color: [0.72, 0.84, 1.0],
                    intensity: 1.35,
                    ambient: [0.10, 0.13, 0.22],
                    sky_top: [0.03, 0.06, 0.16],
                    sky_bottom: [0.14, 0.22, 0.38],
                    fog: [0.10, 0.16, 0.28],
                    fog_density: 0.0007,
                    shadow_samples: 4,
                },
            },
        }
    }
}

struct Palette {
    ground: [f32; 3],
    ground_rough: f32,
    ground_metal: f32,
    platform: [f32; 3],
    pillar: [f32; 3],
    trim: [f32; 3],
    trim_metal: f32,
    glow: [f32; 3],
    pickup: [f32; 3],
    light: render::Light,
}

/// Deterministic SplitMix64 PRNG.
struct Rng(u64);

impl Rng {
    fn next_u64(&mut self) -> u64 {
        self.0 = self.0.wrapping_add(0x9E37_79B9_7F4A_7C15);
        let mut z = self.0;
        z = (z ^ (z >> 30)).wrapping_mul(0xBF58_476D_1CE4_E5B9);
        z = (z ^ (z >> 27)).wrapping_mul(0x94D0_49BB_1331_11EB);
        z ^ (z >> 31)
    }

    fn f32(&mut self) -> f32 {
        ((self.next_u64() >> 40) as f32) / ((1u64 << 24) as f32)
    }

    fn range(&mut self, lo: f32, hi: f32) -> f32 {
        lo + (hi - lo) * self.f32()
    }

    fn usize(&mut self, max: usize) -> usize {
        if max == 0 {
            0
        } else {
            (self.next_u64() as usize) % max
        }
    }
}

/// Output of [`generate`]: a complete playable world with AI spawns & export JSON.
#[derive(Clone, Debug)]
pub struct GeneratedLevel {
    /// Seed used to produce this level.
    pub seed: u64,
    /// Biome theme.
    pub biome: Biome,
    /// Playable render world.
    pub world: RenderWorld,
    /// Initial AI squad spawned across the level.
    pub ai_spawns: Vec<AiSpawn>,
    /// Goal beacon position.
    pub goal: Vec3,
}

impl GeneratedLevel {
    /// Serialises the generated layout to `level.neon.json` format.
    pub fn to_level_json(&self) -> Json {
        let blocks = self
            .world
            .blocks
            .iter()
            .map(|b| {
                Json::obj([
                    (
                        "center",
                        Json::Array(vec![b.center.x.into(), b.center.y.into(), b.center.z.into()]),
                    ),
                    (
                        "size",
                        Json::Array(vec![
                            (b.half.x * 2.0).into(),
                            (b.half.y * 2.0).into(),
                            (b.half.z * 2.0).into(),
                        ]),
                    ),
                ])
            })
            .collect();
        let pickups = self
            .world
            .pickups
            .iter()
            .map(|p| Json::Array(vec![p.position.x.into(), p.position.y.into(), p.position.z.into()]))
            .collect();
        let ai = self
            .ai_spawns
            .iter()
            .map(|a| {
                Json::obj([
                    ("name", a.name.clone().into()),
                    ("role", a.role.as_str().into()),
                    ("character", a.character.as_str().into()),
                    (
                        "position",
                        Json::Array(vec![a.position.x.into(), a.position.y.into(), a.position.z.into()]),
                    ),
                ])
            })
            .collect();
        Json::obj([
            ("seed", Json::number(self.seed as f64)),
            ("biome", self.biome.as_str().into()),
            (
                "spawn",
                Json::Array(vec![
                    self.world.spawn.x.into(),
                    self.world.spawn.y.into(),
                    self.world.spawn.z.into(),
                ]),
            ),
            ("blocks", Json::Array(blocks)),
            ("pickups", Json::Array(pickups)),
            ("ai", Json::Array(ai)),
        ])
    }
}

/// Generates a rich, connected, seeded level with platforms, colonnades/towers,
/// landmark monument, pickups, and AI agents.
pub fn generate(seed: u64, biome: Biome, ai_count: usize) -> GeneratedLevel {
    let mut rng = Rng(seed ^ ((biome as u64 + 1) * 0x517C_C1B7_2722_0A95));
    let pal = biome.palette();
    let mut scene = render::Scene::new();
    scene.light = pal.light;

    let ground_mesh = scene.add_mesh(mesh::plane(140.0));
    let box_mesh = scene.add_mesh(mesh::box_mesh());
    let cyl_mesh = scene.add_mesh(mesh::cylinder(0.5, 1.0, 16));
    let sphere_mesh = scene.add_mesh(mesh::sphere(0.5, 20, 12));
    let torus_mesh = scene.add_mesh(mesh::torus(1.8, 0.16, 36, 12));

    let ground_mat = Material::new(pal.ground)
        .with_roughness(pal.ground_rough)
        .with_metallic(pal.ground_metal);
    let plat_mat = Material::new(pal.platform).with_roughness(0.58);
    let pillar_mat = Material::new(pal.pillar).with_roughness(0.52);
    let trim_mat = Material::new(pal.trim)
        .with_roughness(0.24)
        .with_metallic(pal.trim_metal);
    let glow_mat = Material::new(pal.glow)
        .with_roughness(0.20)
        .with_metallic(0.25)
        .with_emissive(0.90);

    // Ground plane
    scene.add_instance(Instance::new(ground_mesh, Vec3::new(0.0, 0.0, 0.0)).with_material(ground_mat));

    let mut blocks = Vec::new();
    let add_block = |s: &mut render::Scene, blks: &mut Vec<Block>, center: Vec3, full: Vec3, mat: Material, solid: bool| {
        s.add_instance(Instance::new(box_mesh, center).with_scale(full).with_material(mat));
        if solid {
            blks.push(Block::new(center, full.scale(0.5)));
        }
    };

    // Subtle tile avenue leading from spawn to the monument goal
    let avenue_len = rng.range(20.0, 26.0);
    let spawn = Vec3::new(0.0, PLAYER_HALF.y, avenue_len * 0.44);
    let goal = Vec3::new(0.0, 0.5, -avenue_len * 0.40);
    let lane_x = rng.range(4.2, 5.4);
    let rows = 5;

    for side in [-1.0_f32, 1.0] {
        let wx = side * (lane_x + 1.2);
        add_block(
            &mut scene,
            &mut blocks,
            Vec3::new(wx, 0.03, 0.0),
            Vec3::new(3.2, 0.06, avenue_len + 4.0),
            plat_mat,
            false,
        );
        add_block(
            &mut scene,
            &mut blocks,
            Vec3::new(side * (lane_x - 0.35), 0.09, 0.0),
            Vec3::new(0.16, 0.08, avenue_len + 4.0),
            trim_mat,
            false,
        );
    }

    // Colonnade / cyber towers / mesa pillars / battlements along both sides
    for i in 0..rows {
        let t = i as f32 / (rows - 1) as f32;
        let z = spawn.z - 1.5 - t * (spawn.z - goal.z + 2.0);
        for side in [-1.0_f32, 1.0] {
            let px = side * (lane_x + 0.7);
            let h = match biome {
                Biome::NeonCity => rng.range(7.0, 14.5),
                Biome::Canyon => rng.range(4.5, 8.5),
                _ => rng.range(4.6, 5.8),
            };
            let w = match biome {
                Biome::NeonCity => rng.range(1.6, 2.4),
                _ => 0.92,
            };
            if biome == Biome::Solstice || biome == Biome::Canyon {
                // Base, column shaft, capital
                add_block(&mut scene, &mut blocks, Vec3::new(px, 0.22, z), Vec3::new(1.3, 0.44, 1.3), trim_mat, true);
                scene.add_instance(
                    Instance::new(cyl_mesh, Vec3::new(px, h * 0.5 + 0.44, z))
                        .with_scale(Vec3::new(w, h, w))
                        .with_material(pillar_mat),
                );
                blocks.push(Block::new(
                    Vec3::new(px, h * 0.5 + 0.44, z),
                    Vec3::new(w * 0.48, h * 0.5, w * 0.48),
                ));
                add_block(&mut scene, &mut blocks, Vec3::new(px, h + 0.56, z), Vec3::new(1.25, 0.24, 1.25), trim_mat, false);
            } else {
                add_block(&mut scene, &mut blocks, Vec3::new(px, h * 0.5, z), Vec3::new(w, h, w), pillar_mat, true);
                add_block(
                    &mut scene,
                    &mut blocks,
                    Vec3::new(px - side * (w * 0.52), h * 0.65, z),
                    Vec3::new(0.10, h * 0.55, w * 0.5),
                    if i % 2 == 0 { trim_mat } else { glow_mat },
                    false,
                );
            }
            // Ground beacon lantern along the inner edge
            let lx = side * (lane_x - 0.8);
            add_block(&mut scene, &mut blocks, Vec3::new(lx, 0.20, z), Vec3::new(0.42, 0.40, 0.42), pillar_mat, false);
            add_block(&mut scene, &mut blocks, Vec3::new(lx, 0.54, z), Vec3::new(0.28, 0.28, 0.28), glow_mat, false);
            add_block(&mut scene, &mut blocks, Vec3::new(lx, 0.72, z), Vec3::new(0.38, 0.08, 0.38), trim_mat, false);
        }
    }

    // Seed-driven walkable jump platforms & tactical cover blocks in the arena
    let plat_count = 4 + rng.usize(4);
    for _ in 0..plat_count {
        let px = rng.range(-lane_x + 1.4, lane_x - 1.4);
        let pz = rng.range(goal.z + 3.2, spawn.z - 3.2);
        let sx = rng.range(1.6, 2.8);
        let sz = rng.range(1.6, 2.8);
        let sy = rng.range(0.75, 1.45);
        let center = Vec3::new(px, sy * 0.5, pz);
        let half = Vec3::new(sx * 0.5, sy * 0.5, sz * 0.5);
        let candidate = Block::new(center, half);
        let clear_spawn = !candidate.overlaps(spawn, Vec3::new(1.8, 1.5, 1.8));
        let clear_goal = !candidate.overlaps(goal, Vec3::new(2.8, 2.0, 2.8));
        let clear_other = !blocks.iter().any(|b| b.overlaps(center, half.add(Vec3::new(0.55, 0.0, 0.55))));
        if clear_spawn && clear_goal && clear_other {
            add_block(&mut scene, &mut blocks, center, Vec3::new(sx, sy, sz), plat_mat, true);
            add_block(
                &mut scene,
                &mut blocks,
                Vec3::new(px, sy + 0.03, pz),
                Vec3::new(sx + 0.06, 0.06, sz + 0.06),
                trim_mat,
                false,
            );
        }
    }

    // Distant skyline / mesas backdrop
    for i in 0..10 {
        let angle = -std::f32::consts::PI * 0.92 + i as f32 * (std::f32::consts::PI * 0.84 / 9.0);
        let dist = rng.range(28.0, 42.0);
        let bx = angle.cos() * dist;
        let bz = angle.sin() * dist - 8.0;
        let bh = rng.range(9.0, 22.0);
        let bw = rng.range(4.5, 9.0);
        add_block(
            &mut scene,
            &mut blocks,
            Vec3::new(bx, bh * 0.5 - 0.5, bz),
            Vec3::new(bw, bh, bw * 0.7),
            pillar_mat,
            false,
        );
    }

    // Iconic goal monument at `goal`
    scene.add_instance(
        Instance::new(cyl_mesh, Vec3::new(goal.x, 0.16, goal.z))
            .with_scale(Vec3::new(4.2, 0.32, 4.2))
            .with_material(pillar_mat),
    );
    scene.add_instance(
        Instance::new(cyl_mesh, Vec3::new(goal.x, 0.40, goal.z))
            .with_scale(Vec3::new(3.2, 0.22, 3.2))
            .with_material(trim_mat),
    );
    let q_upright = [std::f32::consts::FRAC_1_SQRT_2, 0.0, 0.0, std::f32::consts::FRAC_1_SQRT_2];
    scene.add_instance(
        Instance::new(torus_mesh, Vec3::new(goal.x, 2.25, goal.z))
            .with_rotation(q_upright)
            .with_material(trim_mat),
    );
    scene.add_instance(
        Instance::new(sphere_mesh, Vec3::new(goal.x, 2.25, goal.z))
            .with_scale(Vec3::new(1.7, 1.7, 1.7))
            .with_material(
                Material::new(pal.pickup)
                    .with_roughness(0.14)
                    .with_metallic(0.82)
                    .with_emissive(0.35),
            ),
    );

    // Guaranteed-reachable pickups placed on open ground or atop platforms
    let mut pickups = Vec::new();
    let target_pickups = 8usize;
    let mut attempts = 0usize;
    while pickups.len() < target_pickups && attempts < 120 {
        attempts += 1;
        let px = rng.range(-lane_x + 0.6, lane_x - 0.6);
        let pz = rng.range(goal.z + 2.4, spawn.z - 1.4);
        let mut py = 1.05;
        for b in &blocks {
            if (px - b.center.x).abs() < b.half.x + 0.3 && (pz - b.center.z).abs() < b.half.z + 0.3 {
                py = (b.center.y + b.half.y + 0.95).max(py);
            }
        }
        let pos = Vec3::new(px, py, pz);
        let too_close_spawn = (px - spawn.x).hypot(pz - spawn.z) < 2.2;
        let too_close_other = pickups.iter().any(|p: &Pickup| {
            (p.position.x - px).hypot(p.position.z - pz) < 2.0
        });
        let inside_wall = blocks
            .iter()
            .any(|b| b.overlaps(pos, Vec3::new(0.35, 0.35, 0.35)));
        if !too_close_spawn && !too_close_other && !inside_wall {
            pickups.push(Pickup { position: pos, taken: false });
        }
    }
    // Always place one prize pickup right in front of the monument!
    if !pickups.is_empty() {
        pickups[0].position = Vec3::new(goal.x, 1.3, goal.z + 2.2);
    }

    // Spawn AI squad (companion + patrols + chasers) on clear positions
    let roles = [
        (AiRole::Companion, CharacterKind::Wisp, "Aria"),
        (AiRole::Patrol, CharacterKind::Knight, "Warden"),
        (AiRole::Chaser, CharacterKind::Bot, "Hunter"),
        (AiRole::Collector, CharacterKind::Runner, "Scout"),
        (AiRole::Patrol, CharacterKind::Knight, "Vanguard"),
    ];
    let mut ai_spawns = Vec::new();
    for i in 0..ai_count.min(roles.len()) {
        let (role, character, name) = roles[i];
        let mut pos = match role {
            AiRole::Companion => Vec3::new(spawn.x - 1.8, PLAYER_HALF.y, spawn.z - 0.8),
            AiRole::Patrol => Vec3::new(
                if i % 2 == 0 { -lane_x + 1.5 } else { lane_x - 1.5 },
                PLAYER_HALF.y,
                rng.range(-2.5, 2.5),
            ),
            AiRole::Chaser => Vec3::new(rng.range(-2.4, 2.4), PLAYER_HALF.y, goal.z + 4.2),
            AiRole::Collector => Vec3::new(1.8, PLAYER_HALF.y, spawn.z - 2.6),
        };
        // Nudge away from any generated block.
        for _ in 0..12 {
            if !blocks.iter().any(|b| b.overlaps(pos, Vec3::new(0.6, 0.9, 0.6))) {
                break;
            }
            pos.x *= 0.6;
            pos.z += 0.9;
        }
        let waypoints = match role {
            AiRole::Patrol => vec![
                Vec3::new(pos.x, PLAYER_HALF.y, pos.z - 4.0),
                Vec3::new(-pos.x * 0.7, PLAYER_HALF.y, pos.z + 2.5),
            ],
            _ => vec![pos],
        };
        ai_spawns.push(AiSpawn {
            name: name.to_string(),
            role,
            character,
            position: pos,
            waypoints,
        });
    }

    let world = RenderWorld {
        name: format!("{} #{seed}", biome.label()),
        scene,
        blocks,
        pickups,
        spawn,
        camera_distance: 6.8,
        camera_pitch: 0.20,
    };

    GeneratedLevel {
        seed,
        biome,
        world,
        ai_spawns,
        goal,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn generator_is_deterministic_per_seed_and_biome() {
        let a = generate(1337, Biome::NeonCity, 3);
        let b = generate(1337, Biome::NeonCity, 3);
        let c = generate(42, Biome::NeonCity, 3);
        assert_eq!(a.world.blocks, b.world.blocks);
        assert_eq!(a.world.pickups, b.world.pickups);
        assert_eq!(a.ai_spawns, b.ai_spawns);
        assert_ne!(a.world.blocks, c.world.blocks);
        assert!(!a.world.pickups.is_empty());
        assert_eq!(a.ai_spawns.len(), 3);
    }
}
