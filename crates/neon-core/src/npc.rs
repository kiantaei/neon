//! NPC creator, role presets, spec-compliant binary GLB 2.0 generator,
//! Studio `.model.json` builder, and `.glb` importer/inspector.

use std::fs;
use std::path::{Path, PathBuf};

use crate::glb;
use crate::json::Json;
use crate::mesh::PrimitiveKind;
use crate::model::{ModelDocument, Node};
use crate::scene::{Entity, Scene, Transform};
use crate::tools::{TriggerEdge, TriggerGraph, TriggerNode};

#[derive(Debug, Clone)]
pub struct NpcAppearance {
    pub body_type: String,     // humanoid | robust | slender | robot | tiny
    pub height: f32,
    pub head_scale: f32,
    pub shoulder_width: f32,
    pub primary_color: [f32; 3],
    pub secondary_color: [f32; 3],
    pub accent_color: [f32; 3],
    pub accessory: String,     // none | helmet | hat | cloak | wings | halo | backpack | visor
    pub weapon: String,        // none | sword | staff | shield | blaster
}

#[derive(Debug, Clone)]
pub struct NpcPreset {
    pub role: String,
    pub label: String,
    pub behavior: String,
    pub health: f32,
    pub speed: f32,
    pub aggro_range: f32,
    pub dialogue: String,
    pub appearance: NpcAppearance,
}

impl NpcPreset {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("role", self.role.clone().into()),
            ("label", self.label.clone().into()),
            ("behavior", self.behavior.clone().into()),
            ("health", (self.health as f64).into()),
            ("speed", (self.speed as f64).into()),
            ("aggro_range", (self.aggro_range as f64).into()),
            ("dialogue", self.dialogue.clone().into()),
            ("appearance", appearance_to_json(&self.appearance)),
        ])
    }
}

#[derive(Debug, Clone)]
pub struct NpcSpec {
    pub id: String,
    pub name: String,
    pub role: String,
    pub behavior: String,
    pub health: f32,
    pub speed: f32,
    pub aggro_range: f32,
    pub dialogue: String,
    pub source_mode: String,   // scratch_glb | import_glb | model_only
    pub import_glb_path: String,
    pub spawn_pos: [f32; 3],
    pub add_patrol: bool,
    pub add_trigger: bool,
    pub appearance: NpcAppearance,
}

#[derive(Debug, Clone)]
pub struct GlbSummary {
    pub path: String,
    pub file_bytes: u64,
    pub mesh_count: usize,
    pub node_count: usize,
    pub skin_count: usize,
    pub animation_count: usize,
    pub vertex_count: usize,
    pub triangle_count: usize,
    pub bounds_min: [f32; 3],
    pub bounds_max: [f32; 3],
    pub generator: String,
}

impl GlbSummary {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("path", self.path.clone().into()),
            ("file_bytes", (self.file_bytes as f64).into()),
            ("mesh_count", (self.mesh_count as f64).into()),
            ("node_count", (self.node_count as f64).into()),
            ("skin_count", (self.skin_count as f64).into()),
            ("animation_count", (self.animation_count as f64).into()),
            ("vertex_count", (self.vertex_count as f64).into()),
            ("triangle_count", (self.triangle_count as f64).into()),
            ("bounds_min", vec3_json(&self.bounds_min)),
            ("bounds_max", vec3_json(&self.bounds_max)),
            ("generator", self.generator.clone().into()),
        ])
    }
}

#[derive(Debug, Clone)]
pub struct CreateNpcResult {
    pub entity_name: String,
    pub glb_rel_path: String,
    pub model_rel_path: String,
    pub triangle_count: usize,
    pub part_count: usize,
    pub trigger_added: bool,
}

impl CreateNpcResult {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("entity_name", self.entity_name.clone().into()),
            ("glb_path", self.glb_rel_path.clone().into()),
            ("model_path", self.model_rel_path.clone().into()),
            ("triangle_count", (self.triangle_count as f64).into()),
            ("part_count", (self.part_count as f64).into()),
            ("trigger_added", Json::Bool(self.trigger_added)),
        ])
    }
}

fn vec3_json(v: &[f32; 3]) -> Json {
    Json::Array(v.iter().map(|&c| (c as f64).into()).collect())
}

fn appearance_to_json(a: &NpcAppearance) -> Json {
    Json::obj([
        ("body_type", a.body_type.clone().into()),
        ("height", (a.height as f64).into()),
        ("head_scale", (a.head_scale as f64).into()),
        ("shoulder_width", (a.shoulder_width as f64).into()),
        ("primary_color", vec3_json(&a.primary_color)),
        ("secondary_color", vec3_json(&a.secondary_color)),
        ("accent_color", vec3_json(&a.accent_color)),
        ("accessory", a.accessory.clone().into()),
        ("weapon", a.weapon.clone().into()),
    ])
}

pub fn npc_presets() -> Vec<NpcPreset> {
    vec![
        NpcPreset {
            role: "guard".into(),
            label: "Guard".into(),
            behavior: "patrol".into(),
            health: 140.0,
            speed: 3.2,
            aggro_range: 10.0,
            dialogue: "Move along, citizen. Keep the road clear.".into(),
            appearance: NpcAppearance {
                body_type: "robust".into(),
                height: 1.88,
                head_scale: 0.95,
                shoulder_width: 1.18,
                primary_color: [0.26, 0.40, 0.64],
                secondary_color: [0.22, 0.24, 0.28],
                accent_color: [0.90, 0.74, 0.28],
                accessory: "helmet".into(),
                weapon: "shield".into(),
            },
        },
        NpcPreset {
            role: "merchant".into(),
            label: "Merchant".into(),
            behavior: "trade".into(),
            health: 90.0,
            speed: 2.0,
            aggro_range: 0.0,
            dialogue: "Looking for gear, potions, or rare relics?".into(),
            appearance: NpcAppearance {
                body_type: "humanoid".into(),
                height: 1.72,
                head_scale: 1.05,
                shoulder_width: 1.02,
                primary_color: [0.62, 0.36, 0.20],
                secondary_color: [0.28, 0.22, 0.16],
                accent_color: [0.95, 0.78, 0.30],
                accessory: "backpack".into(),
                weapon: "none".into(),
            },
        },
        NpcPreset {
            role: "quest_giver".into(),
            label: "Quest Giver".into(),
            behavior: "quest".into(),
            health: 100.0,
            speed: 2.2,
            aggro_range: 0.0,
            dialogue: "Find the lost gate key beyond the ridge.".into(),
            appearance: NpcAppearance {
                body_type: "slender".into(),
                height: 1.78,
                head_scale: 1.02,
                shoulder_width: 0.92,
                primary_color: [0.20, 0.56, 0.74],
                secondary_color: [0.16, 0.22, 0.34],
                accent_color: [0.42, 0.92, 1.00],
                accessory: "halo".into(),
                weapon: "staff".into(),
            },
        },
        NpcPreset {
            role: "villager".into(),
            label: "Villager".into(),
            behavior: "idle".into(),
            health: 70.0,
            speed: 2.5,
            aggro_range: 0.0,
            dialogue: "Quiet day in the district.".into(),
            appearance: NpcAppearance {
                body_type: "humanoid".into(),
                height: 1.70,
                head_scale: 1.0,
                shoulder_width: 0.96,
                primary_color: [0.34, 0.62, 0.42],
                secondary_color: [0.30, 0.28, 0.24],
                accent_color: [0.86, 0.80, 0.64],
                accessory: "hat".into(),
                weapon: "none".into(),
            },
        },
        NpcPreset {
            role: "enemy_raider".into(),
            label: "Enemy Raider".into(),
            behavior: "chase_attack".into(),
            health: 120.0,
            speed: 4.4,
            aggro_range: 14.0,
            dialogue: "Halt! Hand over what you carry!".into(),
            appearance: NpcAppearance {
                body_type: "robust".into(),
                height: 1.92,
                head_scale: 0.96,
                shoulder_width: 1.24,
                primary_color: [0.68, 0.20, 0.22],
                secondary_color: [0.16, 0.14, 0.16],
                accent_color: [1.00, 0.44, 0.18],
                accessory: "visor".into(),
                weapon: "sword".into(),
            },
        },
        NpcPreset {
            role: "companion".into(),
            label: "Companion Bot".into(),
            behavior: "follow".into(),
            health: 110.0,
            speed: 4.8,
            aggro_range: 8.0,
            dialogue: "Right behind you — ready when you are.".into(),
            appearance: NpcAppearance {
                body_type: "robot".into(),
                height: 1.48,
                head_scale: 1.18,
                shoulder_width: 0.90,
                primary_color: [0.22, 0.72, 0.82],
                secondary_color: [0.16, 0.20, 0.26],
                accent_color: [0.38, 0.98, 0.72],
                accessory: "wings".into(),
                weapon: "blaster".into(),
            },
        },
    ]
}

pub fn preset_for(role: &str) -> NpcPreset {
    let key = role.trim().to_ascii_lowercase();
    npc_presets()
        .into_iter()
        .find(|p| p.role == key)
        .unwrap_or_else(|| npc_presets().into_iter().nth(3).unwrap())
}

pub fn slugify(raw: &str) -> String {
    let mut out = String::new();
    let mut prev_us = false;
    for ch in raw.chars() {
        if ch.is_ascii_alphanumeric() {
            out.push(ch.to_ascii_lowercase());
            prev_us = false;
        } else if !prev_us && !out.is_empty() {
            out.push('_');
            prev_us = true;
        }
    }
    let trimmed = out.trim_matches('_').to_string();
    if trimmed.is_empty() {
        "npc".into()
    } else {
        trimmed
    }
}

pub fn parse_hex_color(s: &str, fallback: [f32; 3]) -> [f32; 3] {
    let h = s.trim().trim_start_matches('#');
    if h.len() != 6 {
        return fallback;
    }
    let r = u8::from_str_radix(&h[0..2], 16).ok();
    let g = u8::from_str_radix(&h[2..4], 16).ok();
    let b = u8::from_str_radix(&h[4..6], 16).ok();
    match (r, g, b) {
        (Some(r), Some(g), Some(b)) => [r as f32 / 255.0, g as f32 / 255.0, b as f32 / 255.0],
        _ => fallback,
    }
}

struct PartSpec {
    name: &'static str,
    center: [f32; 3],
    half: [f32; 3],
    color: [f32; 3],
    roughness: f32,
    metallic: f32,
    emissive: [f32; 3],
}

fn build_parts(a: &NpcAppearance) -> Vec<PartSpec> {
    let h = a.height.clamp(0.6, 3.5);
    let mut body_w = 0.22 * a.shoulder_width.clamp(0.6, 1.8);
    let mut body_d = 0.13;
    let mut head_s = 0.16 * a.head_scale.clamp(0.6, 1.8);
    match a.body_type.as_str() {
        "robust" => {
            body_w *= 1.28;
            body_d *= 1.22;
        }
        "slender" => {
            body_w *= 0.82;
            body_d *= 0.86;
        }
        "tiny" => {
            body_w *= 0.72;
            head_s *= 1.32;
        }
        _ => {}
    }

    let leg_h = h * 0.42;
    let torso_h = h * 0.34;
    let arm_h = h * 0.32;
    let head_y = leg_h + torso_h + head_s + 0.03;
    let torso_y = leg_h + torso_h * 0.5;
    let is_robot = a.body_type == "robot";
    let metallic = if is_robot { 0.78 } else { 0.18 };
    let rough = if is_robot { 0.28 } else { 0.56 };
    let skin = if is_robot { a.secondary_color } else { [0.88, 0.72, 0.60] };
    let ac = a.accent_color;

    let mut parts = vec![
        PartSpec { name: "leg_l", center: [-body_w * 0.48, leg_h * 0.5, 0.0], half: [0.08, leg_h * 0.5, 0.09], color: a.secondary_color, roughness: 0.65, metallic, emissive: [0.0; 3] },
        PartSpec { name: "leg_r", center: [ body_w * 0.48, leg_h * 0.5, 0.0], half: [0.08, leg_h * 0.5, 0.09], color: a.secondary_color, roughness: 0.65, metallic, emissive: [0.0; 3] },
        PartSpec { name: "torso", center: [0.0, torso_y, 0.0], half: [body_w, torso_h * 0.5, body_d], color: a.primary_color, roughness: rough, metallic, emissive: [0.0; 3] },
        PartSpec { name: "arm_l", center: [-(body_w + 0.085), torso_y + 0.02, 0.0], half: [0.068, arm_h * 0.5, 0.07], color: a.primary_color, roughness: rough, metallic, emissive: [0.0; 3] },
        PartSpec { name: "arm_r", center: [ (body_w + 0.085), torso_y + 0.02, 0.0], half: [0.068, arm_h * 0.5, 0.07], color: a.primary_color, roughness: rough, metallic, emissive: [0.0; 3] },
        PartSpec { name: "head", center: [0.0, head_y, 0.0], half: [head_s, head_s, head_s], color: skin, roughness: 0.55, metallic: metallic * 0.5, emissive: [0.0; 3] },
        PartSpec { name: "eyes", center: [0.0, head_y + head_s * 0.10, head_s + 0.01], half: [head_s * 0.65, head_s * 0.16, 0.015], color: ac, roughness: 0.2, metallic: 0.1, emissive: [ac[0] * 0.45, ac[1] * 0.45, ac[2] * 0.45] },
    ];

    match a.accessory.as_str() {
        "helmet" => parts.push(PartSpec { name: "helmet", center: [0.0, head_y + head_s * 0.55, 0.0], half: [head_s * 1.12, head_s * 0.52, head_s * 1.12], color: ac, roughness: 0.30, metallic: 0.72, emissive: [0.0; 3] }),
        "hat" => {
            parts.push(PartSpec { name: "hat_brim", center: [0.0, head_y + head_s * 0.96, 0.0], half: [head_s * 1.65, 0.03, head_s * 1.65], color: ac, roughness: 0.72, metallic: 0.05, emissive: [0.0; 3] });
            parts.push(PartSpec { name: "hat_crown", center: [0.0, head_y + head_s * 1.32, 0.0], half: [head_s * 0.92, head_s * 0.45, head_s * 0.92], color: ac, roughness: 0.70, metallic: 0.05, emissive: [0.0; 3] });
        }
        "cloak" => parts.push(PartSpec { name: "cloak", center: [0.0, torso_y - 0.10, -(body_d + 0.045)], half: [body_w * 1.08, torso_h * 0.85, 0.03], color: ac, roughness: 0.78, metallic: 0.0, emissive: [0.0; 3] }),
        "wings" => {
            let em = [ac[0] * 0.25, ac[1] * 0.25, ac[2] * 0.25];
            parts.push(PartSpec { name: "wing_l", center: [-(body_w + 0.26), torso_y + 0.10, -(body_d + 0.05)], half: [0.22, 0.16, 0.025], color: ac, roughness: 0.25, metallic: 0.55, emissive: em });
            parts.push(PartSpec { name: "wing_r", center: [ (body_w + 0.26), torso_y + 0.10, -(body_d + 0.05)], half: [0.22, 0.16, 0.025], color: ac, roughness: 0.25, metallic: 0.55, emissive: em });
        }
        "halo" => {
            let em = [ac[0] * 0.8, ac[1] * 0.8, ac[2] * 0.8];
            parts.push(PartSpec { name: "halo", center: [0.0, head_y + head_s + 0.16, 0.0], half: [head_s * 1.15, 0.026, head_s * 1.15], color: ac, roughness: 0.18, metallic: 0.20, emissive: em });
        }
        "backpack" => parts.push(PartSpec { name: "backpack", center: [0.0, torso_y + 0.02, -(body_d + 0.11)], half: [body_w * 0.78, torso_h * 0.48, 0.11], color: a.secondary_color, roughness: 0.68, metallic: 0.12, emissive: [0.0; 3] }),
        "visor" => {
            let em = [ac[0] * 0.6, ac[1] * 0.6, ac[2] * 0.6];
            parts.push(PartSpec { name: "visor", center: [0.0, head_y + head_s * 0.10, head_s + 0.03], half: [head_s * 1.04, head_s * 0.24, 0.03], color: ac, roughness: 0.15, metallic: 0.65, emissive: em });
        }
        _ => {}
    }

    match a.weapon.as_str() {
        "sword" => parts.push(PartSpec { name: "sword_blade", center: [body_w + 0.15, torso_y + 0.16, 0.26], half: [0.025, 0.36, 0.045], color: [0.82, 0.86, 0.92], roughness: 0.20, metallic: 0.90, emissive: [0.0; 3] }),
        "staff" => {
            parts.push(PartSpec { name: "staff", center: [body_w + 0.16, h * 0.48, 0.16], half: [0.028, h * 0.46, 0.028], color: a.secondary_color, roughness: 0.45, metallic: 0.35, emissive: [0.0; 3] });
            let em = [ac[0] * 0.85, ac[1] * 0.85, ac[2] * 0.85];
            parts.push(PartSpec { name: "staff_orb", center: [body_w + 0.16, h * 0.96, 0.16], half: [0.08, 0.08, 0.08], color: ac, roughness: 0.16, metallic: 0.10, emissive: em });
        }
        "shield" => parts.push(PartSpec { name: "shield", center: [-(body_w + 0.18), torso_y, 0.12], half: [0.035, 0.32, 0.22], color: ac, roughness: 0.32, metallic: 0.68, emissive: [0.0; 3] }),
        "blaster" => parts.push(PartSpec { name: "blaster", center: [body_w + 0.14, torso_y + 0.02, 0.24], half: [0.045, 0.065, 0.18], color: [0.20, 0.24, 0.30], roughness: 0.28, metallic: 0.80, emissive: [0.0; 3] }),
        _ => {}
    }

    parts
}

/// Build an editable `.model.json` document matching this NPC's parts and materials.
pub fn build_npc_model(name: &str, a: &NpcAppearance) -> ModelDocument {
    let mut doc = ModelDocument::new(name);
    for p in build_parts(a) {
        let mut node = Node::new(p.name, PrimitiveKind::Box)
            .at(p.center)
            .sized([p.half[0] * 2.0, p.half[1] * 2.0, p.half[2] * 2.0])
            .coloured(p.color)
            .rough(p.roughness);
        node.metallic = p.metallic;
        doc.add(node);
    }
    doc
}

/// Encode a spec-compliant binary glTF 2.0 (`.glb`) for this NPC's parts.
pub fn build_npc_glb_bytes(a: &NpcAppearance) -> (Vec<u8>, usize, usize) {
    let parts = build_parts(a);
    let mut bin: Vec<u8> = Vec::new();
    let mut buffer_views = Vec::new();
    let mut accessors = Vec::new();
    let mut materials = Vec::new();
    let mut meshes = Vec::new();
    let mut nodes = Vec::new();
    let mut root_indices = Vec::new();
    let mut total_tris = 0usize;

    let align4 = |buf: &mut Vec<u8>| {
        while buf.len() % 4 != 0 {
            buf.push(0);
        }
    };

    for (idx, p) in parts.iter().enumerate() {
        let [hx, hy, hz] = p.half;
        let [cx, cy, cz] = p.center;
        let faces: [([f32; 3], [[f32; 3]; 4]); 6] = [
            ([0.0, 0.0, 1.0], [[-hx, -hy, hz], [hx, -hy, hz], [hx, hy, hz], [-hx, hy, hz]]),
            ([0.0, 0.0, -1.0], [[hx, -hy, -hz], [-hx, -hy, -hz], [-hx, hy, -hz], [hx, hy, -hz]]),
            ([1.0, 0.0, 0.0], [[hx, -hy, hz], [hx, -hy, -hz], [hx, hy, -hz], [hx, hy, hz]]),
            ([-1.0, 0.0, 0.0], [[-hx, -hy, -hz], [-hx, -hy, hz], [-hx, hy, hz], [-hx, hy, -hz]]),
            ([0.0, 1.0, 0.0], [[-hx, hy, hz], [hx, hy, hz], [hx, hy, -hz], [-hx, hy, -hz]]),
            ([0.0, -1.0, 0.0], [[-hx, -hy, -hz], [hx, -hy, -hz], [hx, -hy, hz], [-hx, -hy, hz]]),
        ];
        let mut positions: Vec<[f32; 3]> = Vec::with_capacity(24);
        let mut normals: Vec<[f32; 3]> = Vec::with_capacity(24);
        let mut uvs: Vec<[f32; 2]> = Vec::with_capacity(24);
        let mut indices: Vec<u16> = Vec::with_capacity(36);
        let mut min_p = [f32::INFINITY; 3];
        let mut max_p = [f32::NEG_INFINITY; 3];
        let uv_quad = [[0.0, 0.0], [1.0, 0.0], [1.0, 1.0], [0.0, 1.0]];

        for (n, quad) in faces {
            let base = positions.len() as u16;
            for (vi, v) in quad.iter().enumerate() {
                let pt = [cx + v[0], cy + v[1], cz + v[2]];
                for k in 0..3 {
                    min_p[k] = min_p[k].min(pt[k]);
                    max_p[k] = max_p[k].max(pt[k]);
                }
                positions.push(pt);
                normals.push(n);
                uvs.push(uv_quad[vi]);
            }
            indices.extend_from_slice(&[base, base + 1, base + 2, base, base + 2, base + 3]);
        }
        total_tris += indices.len() / 3;

        // POSITION
        align4(&mut bin);
        let pos_off = bin.len();
        for pt in &positions {
            for &c in pt { bin.extend_from_slice(&c.to_le_bytes()); }
        }
        let pos_len = bin.len() - pos_off;
        let pos_bv = buffer_views.len();
        buffer_views.push(Json::obj([
            ("buffer", 0.0.into()),
            ("byteOffset", (pos_off as f64).into()),
            ("byteLength", (pos_len as f64).into()),
            ("target", 34962.0.into()),
        ]));
        let pos_acc = accessors.len();
        accessors.push(Json::obj([
            ("bufferView", (pos_bv as f64).into()),
            ("componentType", 5126.0.into()),
            ("count", (positions.len() as f64).into()),
            ("type", "VEC3".into()),
            ("min", vec3_json(&min_p)),
            ("max", vec3_json(&max_p)),
        ]));

        // NORMAL
        align4(&mut bin);
        let nrm_off = bin.len();
        for n in &normals {
            for &c in n { bin.extend_from_slice(&c.to_le_bytes()); }
        }
        let nrm_len = bin.len() - nrm_off;
        let nrm_bv = buffer_views.len();
        buffer_views.push(Json::obj([
            ("buffer", 0.0.into()),
            ("byteOffset", (nrm_off as f64).into()),
            ("byteLength", (nrm_len as f64).into()),
            ("target", 34962.0.into()),
        ]));
        let nrm_acc = accessors.len();
        accessors.push(Json::obj([
            ("bufferView", (nrm_bv as f64).into()),
            ("componentType", 5126.0.into()),
            ("count", (normals.len() as f64).into()),
            ("type", "VEC3".into()),
        ]));

        // TEXCOORD_0
        align4(&mut bin);
        let uv_off = bin.len();
        for uv in &uvs {
            for &c in uv { bin.extend_from_slice(&c.to_le_bytes()); }
        }
        let uv_len = bin.len() - uv_off;
        let uv_bv = buffer_views.len();
        buffer_views.push(Json::obj([
            ("buffer", 0.0.into()),
            ("byteOffset", (uv_off as f64).into()),
            ("byteLength", (uv_len as f64).into()),
            ("target", 34962.0.into()),
        ]));
        let uv_acc = accessors.len();
        accessors.push(Json::obj([
            ("bufferView", (uv_bv as f64).into()),
            ("componentType", 5126.0.into()),
            ("count", (uvs.len() as f64).into()),
            ("type", "VEC2".into()),
        ]));

        // INDICES
        align4(&mut bin);
        let idx_off = bin.len();
        for &i in &indices { bin.extend_from_slice(&i.to_le_bytes()); }
        let idx_len = bin.len() - idx_off;
        let idx_bv = buffer_views.len();
        buffer_views.push(Json::obj([
            ("buffer", 0.0.into()),
            ("byteOffset", (idx_off as f64).into()),
            ("byteLength", (idx_len as f64).into()),
            ("target", 34963.0.into()),
        ]));
        let idx_acc = accessors.len();
        accessors.push(Json::obj([
            ("bufferView", (idx_bv as f64).into()),
            ("componentType", 5123.0.into()),
            ("count", (indices.len() as f64).into()),
            ("type", "SCALAR".into()),
        ]));

        let mat_idx = materials.len();
        materials.push(Json::obj([
            ("name", format!("mat_{}", p.name).into()),
            ("pbrMetallicRoughness", Json::obj([
                ("baseColorFactor", Json::Array(vec![
                    (p.color[0] as f64).into(),
                    (p.color[1] as f64).into(),
                    (p.color[2] as f64).into(),
                    1.0.into(),
                ])),
                ("metallicFactor", (p.metallic as f64).into()),
                ("roughnessFactor", (p.roughness as f64).into()),
            ])),
            ("emissiveFactor", vec3_json(&p.emissive)),
        ]));

        let mesh_idx = meshes.len();
        meshes.push(Json::obj([
            ("name", p.name.into()),
            ("primitives", Json::Array(vec![Json::obj([
                ("attributes", Json::obj([
                    ("POSITION", (pos_acc as f64).into()),
                    ("NORMAL", (nrm_acc as f64).into()),
                    ("TEXCOORD_0", (uv_acc as f64).into()),
                ])),
                ("indices", (idx_acc as f64).into()),
                ("material", (mat_idx as f64).into()),
            ])])),
        ]));

        nodes.push(Json::obj([
            ("name", p.name.into()),
            ("mesh", (mesh_idx as f64).into()),
        ]));
        root_indices.push((idx as f64).into());
    }

    align4(&mut bin);
    let gltf = Json::obj([
        ("asset", Json::obj([
            ("version", "2.0".into()),
            ("generator", "NEON IDE NPC Builder".into()),
        ])),
        ("scene", 0.0.into()),
        ("scenes", Json::Array(vec![Json::obj([
            ("name", "NPC".into()),
            ("nodes", Json::Array(root_indices)),
        ])])),
        ("nodes", Json::Array(nodes)),
        ("meshes", Json::Array(meshes)),
        ("materials", Json::Array(materials)),
        ("bufferViews", Json::Array(buffer_views)),
        ("accessors", Json::Array(accessors)),
        ("buffers", Json::Array(vec![Json::obj([
            ("byteLength", (bin.len() as f64).into()),
        ])])),
    ]);

    let mut json_bytes = gltf.to_compact_string().into_bytes();
    while json_bytes.len() % 4 != 0 {
        json_bytes.push(b' ');
    }

    let total_len = 12 + 8 + json_bytes.len() + 8 + bin.len();
    let mut out = Vec::with_capacity(total_len);
    out.extend_from_slice(b"glTF");
    out.extend_from_slice(&2u32.to_le_bytes());
    out.extend_from_slice(&(total_len as u32).to_le_bytes());
    out.extend_from_slice(&(json_bytes.len() as u32).to_le_bytes());
    out.extend_from_slice(&0x4E4F_534Au32.to_le_bytes());
    out.extend_from_slice(&json_bytes);
    out.extend_from_slice(&(bin.len() as u32).to_le_bytes());
    out.extend_from_slice(&0x004E_4942u32.to_le_bytes());
    out.extend_from_slice(&bin);

    (out, parts.len(), total_tris)
}

/// List all `.glb` files under `project_root` (up to depth 6, skipping build dirs).
pub fn list_project_glbs(project_root: &Path) -> Vec<String> {
    let mut out = Vec::new();
    collect_glbs(project_root, project_root, 0, &mut out);
    out.sort();
    out
}

fn collect_glbs(root: &Path, dir: &Path, depth: usize, out: &mut Vec<String>) {
    if depth > 6 {
        return;
    }
    let Ok(entries) = fs::read_dir(dir) else { return };
    for entry in entries.flatten() {
        let path = entry.path();
        let name = entry.file_name().to_string_lossy().to_string();
        if name.starts_with('.') || matches!(name.as_str(), "target" | "build" | "node_modules" | "dist") {
            continue;
        }
        let Ok(meta) = entry.metadata() else { continue };
        if meta.is_dir() {
            collect_glbs(root, &path, depth + 1, out);
        } else if meta.is_file() && path.extension().is_some_and(|e| e.eq_ignore_ascii_case("glb")) {
            let rel = path.strip_prefix(root).unwrap_or(&path);
            out.push(rel.to_string_lossy().replace('\\', "/"));
        }
    }
}

/// Inspect a `.glb` file by reading its real binary header, JSON chunk, and parsed geometry.
pub fn inspect_glb_file(path: &Path) -> Result<GlbSummary, String> {
    let bytes = fs::read(path).map_err(|e| format!("cannot read {}: {e}", path.display()))?;
    let file_bytes = bytes.len() as u64;
    if bytes.get(..4) != Some(b"glTF".as_slice()) || bytes.len() < 20 {
        return Err("not a valid binary glTF 2.0 (.glb) file".into());
    }
    let read_u32 = |off: usize| -> Result<u32, String> {
        let s = bytes.get(off..off + 4).ok_or("truncated GLB header")?;
        Ok(u32::from_le_bytes([s[0], s[1], s[2], s[3]]))
    };
    if read_u32(4)? != 2 {
        return Err("only glTF 2.0 is supported".into());
    }
    let json_len = read_u32(12)? as usize;
    let json_kind = read_u32(16)?;
    if json_kind != 0x4E4F_534A {
        return Err("GLB missing leading JSON chunk".into());
    }
    let json_end = 20usize.checked_add(json_len).ok_or("invalid JSON chunk length")?;
    let json_slice = bytes.get(20..json_end).ok_or("GLB JSON chunk truncated")?;
    let text = std::str::from_utf8(json_slice).map_err(|e| e.to_string())?;
    let root = Json::parse(text.trim_end_matches(['\0', ' '])).map_err(|e| e.to_string())?;

    let mesh_count = root.get("meshes").and_then(Json::as_array).map(|a| a.len()).unwrap_or(0);
    let node_count = root.get("nodes").and_then(Json::as_array).map(|a| a.len()).unwrap_or(0);
    let skin_count = root.get("skins").and_then(Json::as_array).map(|a| a.len()).unwrap_or(0);
    let animation_count = root.get("animations").and_then(Json::as_array).map(|a| a.len()).unwrap_or(0);
    let generator = root
        .get("asset")
        .and_then(|a| a.get("generator"))
        .and_then(Json::as_str)
        .unwrap_or("")
        .to_string();

    let parts = glb::parse(&bytes)?;
    let mut vertex_count = 0usize;
    let mut triangle_count = 0usize;
    let mut min_p = [f32::INFINITY; 3];
    let mut max_p = [f32::NEG_INFINITY; 3];
    for p in &parts {
        vertex_count += p.mesh.vertices.len();
        triangle_count += p.mesh.triangles();
        for v in &p.mesh.vertices {
            let arr = [v.position.x, v.position.y, v.position.z];
            for k in 0..3 {
                min_p[k] = min_p[k].min(arr[k]);
                max_p[k] = max_p[k].max(arr[k]);
            }
        }
    }
    if !min_p[0].is_finite() {
        min_p = [0.0; 3];
        max_p = [0.0; 3];
    }

    Ok(GlbSummary {
        path: path.to_string_lossy().replace('\\', "/"),
        file_bytes,
        mesh_count,
        node_count,
        skin_count,
        animation_count,
        vertex_count,
        triangle_count,
        bounds_min: min_p,
        bounds_max: max_p,
        generator,
    })
}

/// Create NPC assets (GLB and/or `.model.json`), spawn the entity into `scene`,
/// and optionally add a starter `on_interact` trigger node in `logic/main.triggers.json`.
pub fn create_and_spawn_npc(
    project_root: &Path,
    scene: &mut Scene,
    spec: &NpcSpec,
) -> Result<CreateNpcResult, String> {
    let npc_dir = project_root.join("assets").join("npcs");
    let slug = slugify(if spec.id.is_empty() { &spec.name } else { &spec.id });
    let mut glb_rel_path = String::new();
    let mut model_rel_path = String::new();
    let triangle_count;
    let part_count;

    match spec.source_mode.as_str() {
        "import_glb" => {
            if spec.import_glb_path.trim().is_empty() {
                return Err("Select or enter a .glb path to import".into());
            }
            let src = PathBuf::from(&spec.import_glb_path);
            let abs = if src.is_absolute() {
                src
            } else {
                project_root.join(&src)
            };
            let info = inspect_glb_file(&abs)?;
            triangle_count = info.triangle_count;
            part_count = info.mesh_count;
            if let Ok(rel) = abs.strip_prefix(project_root) {
                glb_rel_path = rel.to_string_lossy().replace('\\', "/");
            } else {
                // Copy external GLB inside project assets/npcs so scenes stay portable.
                fs::create_dir_all(&npc_dir).map_err(|e| format!("cannot create {}: {e}", npc_dir.display()))?;
                let file_name = abs.file_name().unwrap_or_default();
                let dst = npc_dir.join(file_name);
                fs::copy(&abs, &dst).map_err(|e| format!("cannot copy GLB: {e}"))?;
                glb_rel_path = format!("assets/npcs/{}", file_name.to_string_lossy());
            }
        }
        "model_only" => {
            fs::create_dir_all(&npc_dir).map_err(|e| format!("cannot create {}: {e}", npc_dir.display()))?;
            let model_doc = build_npc_model(&slug, &spec.appearance);
            part_count = model_doc.nodes.len();
            triangle_count = model_doc.triangles();
            let model_path = npc_dir.join(format!("{slug}.model.json"));
            fs::write(&model_path, model_doc.to_json().to_pretty_string())
                .map_err(|e| format!("cannot write {}: {e}", model_path.display()))?;
            model_rel_path = format!("assets/npcs/{slug}.model.json");
        }
        _ => {
            // scratch_glb: generate both a real binary GLB 2.0 and an editable Studio .model.json.
            fs::create_dir_all(&npc_dir).map_err(|e| format!("cannot create {}: {e}", npc_dir.display()))?;
            let (glb_bytes, parts, tris) = build_npc_glb_bytes(&spec.appearance);
            let glb_path = npc_dir.join(format!("{slug}.glb"));
            fs::write(&glb_path, &glb_bytes)
                .map_err(|e| format!("cannot write {}: {e}", glb_path.display()))?;
            let model_doc = build_npc_model(&slug, &spec.appearance);
            let model_path = npc_dir.join(format!("{slug}.model.json"));
            fs::write(&model_path, model_doc.to_json().to_pretty_string())
                .map_err(|e| format!("cannot write {}: {e}", model_path.display()))?;
            glb_rel_path = format!("assets/npcs/{slug}.glb");
            model_rel_path = format!("assets/npcs/{slug}.model.json");
            part_count = parts;
            triangle_count = tris;
        }
    }

    // Spawn entity with NPC metadata into the open scene.
    let mut name = if spec.name.trim().is_empty() { slug.clone() } else { spec.name.trim().to_string() };
    let base_name = name.clone();
    let mut suffix = 2usize;
    while scene.entities.iter().any(|e| e.name == name) {
        name = format!("{base_name}_{suffix}");
        suffix += 1;
    }

    let waypoints = if spec.add_patrol || spec.behavior == "patrol" || spec.role == "guard" {
        vec![
            vec3_json(&spec.spawn_pos),
            vec3_json(&[spec.spawn_pos[0] + 6.0, spec.spawn_pos[1], spec.spawn_pos[2]]),
        ]
    } else {
        Vec::new()
    };

    let npc_meta = Json::obj([
        ("id", slug.clone().into()),
        ("role", spec.role.clone().into()),
        ("behavior", spec.behavior.clone().into()),
        ("health", (spec.health as f64).into()),
        ("speed", (spec.speed as f64).into()),
        ("aggro_range", (spec.aggro_range as f64).into()),
        ("dialogue", spec.dialogue.clone().into()),
        ("glb_path", glb_rel_path.clone().into()),
        ("model_path", model_rel_path.clone().into()),
        ("trigger_id", name.clone().into()),
        ("waypoints", Json::Array(waypoints)),
        ("appearance", appearance_to_json(&spec.appearance)),
    ]);

    let entity = Entity {
        handle: format!("npc_{}_{}", slug, scene.entities.len() + 1),
        name: name.clone(),
        transform: Transform {
            position: spec.spawn_pos,
            rotation: [0.0, 0.0, 0.0, 1.0],
            scale: [1.0, 1.0, 1.0],
        },
        has_transform: true,
        extra: vec![
            ("npc".into(), npc_meta),
            ("mesh".into(), if glb_rel_path.is_empty() { "box".into() } else { glb_rel_path.clone().into() }),
            ("color".into(), vec3_json(&spec.appearance.primary_color)),
        ],
    };
    scene.entities.push(entity);

    // Optional starter dialogue/interact trigger in logic/main.triggers.json.
    let mut trigger_added = false;
    if spec.add_trigger {
        let logic_dir = project_root.join("logic");
        let _ = fs::create_dir_all(&logic_dir);
        let tpath = logic_dir.join("main.triggers.json");
        let mut graph = fs::read_to_string(&tpath)
            .ok()
            .and_then(|txt| Json::parse(&txt).ok())
            .and_then(|j| TriggerGraph::from_json(&j).ok())
            .unwrap_or_else(|| TriggerGraph::preset("locked_door"));
        let ev_id = format!("npc_talk_{slug}");
        if !graph.nodes.iter().any(|n| n.id == ev_id) {
            let y = 40.0 + (graph.nodes.len() as f32) * 34.0;
            let act_id = format!("npc_say_{slug}");
            graph.nodes.push(TriggerNode {
                id: ev_id.clone(),
                kind: "on_interact".into(),
                target: name.clone(),
                op: "==".into(),
                value: String::new(),
                x: 24.0,
                y,
            });
            graph.nodes.push(TriggerNode {
                id: act_id.clone(),
                kind: "set_dialogue".into(),
                target: name.clone(),
                op: "==".into(),
                value: spec.dialogue.clone(),
                x: 240.0,
                y,
            });
            graph.edges.push(TriggerEdge {
                from: ev_id,
                to: act_id,
                branch: String::new(),
            });
            let _ = fs::write(&tpath, graph.to_json().to_pretty_string());
            trigger_added = true;
        }
    }

    Ok(CreateNpcResult {
        entity_name: name,
        glb_rel_path,
        model_rel_path,
        triangle_count,
        part_count,
        trigger_added,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn scratch_npc_glb_roundtrips_through_neon_glb_parser() {
        for preset in npc_presets() {
            let (bytes, parts, tris) = build_npc_glb_bytes(&preset.appearance);
            assert!(parts >= 7);
            assert!(tris >= 84);
            let parsed = glb::parse(&bytes).expect("generated GLB must parse cleanly");
            assert!(!parsed.is_empty() && parsed.len() <= parts);
            let parsed_tris: usize = parsed.iter().map(|p| p.mesh.triangles()).sum();
            assert_eq!(parsed_tris, tris);
        }
    }

    #[test]
    fn create_npc_writes_glb_model_scene_and_trigger() {
        let dir = std::env::temp_dir().join(format!("neon_npc_rust_{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let mut scene = Scene::new("Plaza");
        let p = preset_for("guard");
        let spec = NpcSpec {
            id: "captain_aria".into(),
            name: "Captain Aria".into(),
            role: p.role,
            behavior: p.behavior,
            health: p.health,
            speed: p.speed,
            aggro_range: p.aggro_range,
            dialogue: "Papers, please.".into(),
            source_mode: "scratch_glb".into(),
            import_glb_path: String::new(),
            spawn_pos: [2.0, 0.0, 3.0],
            add_patrol: true,
            add_trigger: true,
            appearance: p.appearance,
        };
        let res = create_and_spawn_npc(&dir, &mut scene, &spec).unwrap();
        assert!(dir.join(&res.glb_rel_path).exists());
        assert!(dir.join(&res.model_rel_path).exists());
        let info = inspect_glb_file(&dir.join(&res.glb_rel_path)).unwrap();
        assert_eq!(info.mesh_count, res.part_count);
        assert_eq!(info.triangle_count, res.triangle_count);
        assert!(res.trigger_added);
        assert_eq!(scene.entities.len(), 1);
        let model = ModelDocument::load(dir.join(&res.model_rel_path)).unwrap();
        assert_eq!(model.nodes.len(), res.part_count);
        let _ = fs::remove_dir_all(&dir);
    }
}
