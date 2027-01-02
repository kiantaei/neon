//! Player Character Creator model (`neon.characters.v1`) — mirror of the
//! C++ engine in `engine/characters/character_creator.h`.
//!
//! Sliders for body, face, hair, skin, outfit, tattoos, scars, and
//! accessories. Characters save as presets in `logic/characters.json`,
//! you switch the active character instantly, and the SAME character is
//! used everywhere: gameplay appearance, dialogue speaker/portrait, and
//! cutscene close-ups (the `actor`/`speaker` names resolve through
//! [`CharacterCollection::resolve_speaker`]).
//!
//! Everything is plain data and cheap: the Creator itself does no per-frame
//! work — it produces an appearance/morph description the renderer consumes.
//! Deterministic: [`simulate`] runs the exact rules the native engine runs.

use crate::Json;
use std::collections::HashMap;

pub type FlagMap = HashMap<String, String>;

fn clamp(v: f32, lo: f32, hi: f32) -> f32 {
    if v < lo {
        lo
    } else if v > hi {
        hi
    } else {
        v
    }
}
fn clamp01(v: f32) -> f32 {
    clamp(v, 0.0, 1.0)
}

fn num(v: &Json, def: f64) -> f64 {
    v.as_f64().unwrap_or(def)
}
fn text(v: &Json, def: &str) -> String {
    v.as_str().unwrap_or(def).to_string()
}
fn color(v: &Json, def: [f32; 3]) -> [f32; 3] {
    match v.as_array() {
        Some(a) if a.len() >= 3 => [
            clamp01(num(&a[0], def[0] as f64) as f32),
            clamp01(num(&a[1], def[1] as f64) as f32),
            clamp01(num(&a[2], def[2] as f64) as f32),
        ],
        _ => def,
    }
}
fn color_json(c: [f32; 3]) -> Json {
    Json::Array(vec![
        (clamp01(c[0]) as f64).into(),
        (clamp01(c[1]) as f64).into(),
        (clamp01(c[2]) as f64).into(),
    ])
}

/// One player character: every slider in the Creator, grouped by section.
#[derive(Debug, Clone)]
pub struct CharacterConfig {
    pub id: String,
    pub name: String,
    /// Display name used in dialogue when this character speaks (empty = name).
    pub dialogue_name: String,
    /// Optional portrait image path shown in dialogue/cutscene close-ups.
    pub portrait_asset: String,
    /// Voice pitch multiplier for speech (0.5..2.0).
    pub voice_pitch: f32,
    /// Camera framing offset for cutscene close-ups `[x, y, z]`.
    pub closeup_offset: [f32; 3],
    // -- Body ---------------------------------------------------------------
    /// slender | average | athletic | robust | tiny
    pub body_type: String,
    /// Height multiplier 0.7..1.4.
    pub height: f32,
    /// Overall build 0..1 (slim .. heavy).
    pub build: f32,
    /// Shoulder width 0.5..1.6.
    pub shoulder_width: f32,
    /// Hip width 0.5..1.6.
    pub hip_width: f32,
    /// Muscle definition 0..1.
    pub muscle: f32,
    /// Posture 0..1 (slouched .. upright).
    pub posture: f32,
    // -- Face ---------------------------------------------------------------
    /// oval | square | round | heart | long
    pub face_shape: String,
    /// Head size 0.7..1.4.
    pub head_scale: f32,
    pub jaw_width: f32,    // 0..1
    pub cheekbones: f32,   // 0..1
    pub brow: f32,         // 0..1
    pub nose_size: f32,    // 0..1
    pub eye_size: f32,     // 0..1
    pub eye_spacing: f32,  // 0..1
    pub chin: f32,         // 0..1
    pub ears: f32,         // 0..1
    pub forehead: f32,     // 0..1
    // -- Skin ---------------------------------------------------------------
    pub skin_tone: [f32; 3],
    pub skin_roughness: f32, // 0..1
    pub freckles: f32,       // 0..1
    pub blush: f32,          // 0..1
    pub wrinkles: f32,       // 0..1
    pub dirt: f32,           // 0..1
    pub tan: f32,            // 0..1
    // -- Hair ---------------------------------------------------------------
    /// bald | short | buzz | long | ponytail | bun | mohawk | bob | spiky | curly | braids
    pub hair_style: String,
    pub hair_color: [f32; 3],
    pub hair_length: f32,    // 0..1
    pub hair_thickness: f32, // 0..1
    /// none | stubble | beard | mustache | goatee
    pub facial_hair: String,
    pub facial_hair_color: [f32; 3],
    // -- Outfit -------------------------------------------------------------
    /// casual | armor | robe | uniform | suit | sporty | fantasy | scifi | custom
    pub outfit_style: String,
    pub primary_color: [f32; 3],
    pub secondary_color: [f32; 3],
    pub accent_color: [f32; 3],
    /// solid | striped | checked | camo | trim
    pub outfit_pattern: String,
    // -- Tattoos ------------------------------------------------------------
    /// none | tribal | flame | dragon | symbol | band
    pub tattoo_style: String,
    pub tattoo_color: [f32; 3],
    pub tattoo_opacity: f32, // 0..1
    /// left | right | both
    pub tattoo_side: String,
    // -- Scars --------------------------------------------------------------
    /// none | cheek | brow | chin | multiple
    pub scar_style: String,
    pub scar_opacity: f32, // 0..1
    // -- Accessories --------------------------------------------------------
    /// none | glasses | hat | cap | helmet | earrings | necklace | scarf | hood | backpack | visor | halo | crown
    pub accessory: String,
    pub accessory_color: [f32; 3],
}

impl Default for CharacterConfig {
    fn default() -> Self {
        Self {
            id: "hero".into(),
            name: "Hero".into(),
            dialogue_name: String::new(),
            portrait_asset: String::new(),
            voice_pitch: 1.0,
            closeup_offset: [0.0, 0.1, 1.6],
            body_type: "average".into(),
            height: 1.0,
            build: 0.5,
            shoulder_width: 1.0,
            hip_width: 1.0,
            muscle: 0.4,
            posture: 0.7,
            face_shape: "oval".into(),
            head_scale: 1.0,
            jaw_width: 0.5,
            cheekbones: 0.5,
            brow: 0.5,
            nose_size: 0.5,
            eye_size: 0.5,
            eye_spacing: 0.5,
            chin: 0.5,
            ears: 0.5,
            forehead: 0.5,
            skin_tone: [0.85, 0.65, 0.5],
            skin_roughness: 0.6,
            freckles: 0.0,
            blush: 0.1,
            wrinkles: 0.0,
            dirt: 0.0,
            tan: 0.0,
            hair_style: "short".into(),
            hair_color: [0.25, 0.15, 0.08],
            hair_length: 0.4,
            hair_thickness: 0.6,
            facial_hair: "none".into(),
            facial_hair_color: [0.25, 0.15, 0.08],
            outfit_style: "casual".into(),
            primary_color: [0.3, 0.45, 0.8],
            secondary_color: [0.2, 0.2, 0.25],
            accent_color: [0.9, 0.8, 0.3],
            outfit_pattern: "solid".into(),
            tattoo_style: "none".into(),
            tattoo_color: [0.1, 0.1, 0.1],
            tattoo_opacity: 0.8,
            tattoo_side: "both".into(),
            scar_style: "none".into(),
            scar_opacity: 0.7,
            accessory: "none".into(),
            accessory_color: [0.6, 0.5, 0.3],
        }
    }
}

impl CharacterConfig {
    pub fn new(id: &str, name: &str) -> Self {
        Self {
            id: id.into(),
            name: name.into(),
            ..Default::default()
        }
    }

    /// Name shown in dialogue (dialogue_name override, else name).
    pub fn display_name(&self) -> &str {
        if self.dialogue_name.trim().is_empty() {
            &self.name
        } else {
            &self.dialogue_name
        }
    }

    /// Does this dialogue/cutscene speaker name refer to the player?
    pub fn is_player_speaker(&self, speaker: &str) -> bool {
        let s = speaker.trim().to_lowercase();
        if s.is_empty() {
            return false;
        }
        s == "player"
            || s == "you"
            || s == self.id.trim().to_lowercase()
            || s == self.name.trim().to_lowercase()
            || s == self.display_name().trim().to_lowercase()
    }

    /// Appearance in the shared NPC shape (`NpcAppearance` fields) so the
    /// player renders exactly like an NPC with the same look.
    pub fn appearance_json(&self) -> Json {
        Json::obj([
            ("body_type", self.body_type.clone().into()),
            ("height", (self.height as f64).into()),
            ("head_scale", (self.head_scale as f64).into()),
            ("shoulder_width", (self.shoulder_width as f64).into()),
            ("primary_color", color_json(self.primary_color)),
            ("secondary_color", color_json(self.secondary_color)),
            ("accent_color", color_json(self.accent_color)),
            ("accessory", self.accessory.clone().into()),
            ("weapon", "none".into()),
        ])
    }

    /// Named morph/sliders for a skinned-mesh renderer or material builder:
    /// every 0..1 slider under its Creator name.
    pub fn morph_params(&self) -> Json {
        Json::obj([
            ("build", (self.build as f64).into()),
            ("hip_width", (self.hip_width as f64).into()),
            ("muscle", (self.muscle as f64).into()),
            ("posture", (self.posture as f64).into()),
            ("jaw_width", (self.jaw_width as f64).into()),
            ("cheekbones", (self.cheekbones as f64).into()),
            ("brow", (self.brow as f64).into()),
            ("nose_size", (self.nose_size as f64).into()),
            ("eye_size", (self.eye_size as f64).into()),
            ("eye_spacing", (self.eye_spacing as f64).into()),
            ("chin", (self.chin as f64).into()),
            ("ears", (self.ears as f64).into()),
            ("forehead", (self.forehead as f64).into()),
            ("skin_roughness", (self.skin_roughness as f64).into()),
            ("freckles", (self.freckles as f64).into()),
            ("blush", (self.blush as f64).into()),
            ("wrinkles", (self.wrinkles as f64).into()),
            ("dirt", (self.dirt as f64).into()),
            ("tan", (self.tan as f64).into()),
            ("hair_length", (self.hair_length as f64).into()),
            ("hair_thickness", (self.hair_thickness as f64).into()),
            ("tattoo_opacity", (self.tattoo_opacity as f64).into()),
            ("scar_opacity", (self.scar_opacity as f64).into()),
            ("voice_pitch", (self.voice_pitch as f64).into()),
        ])
    }

    /// One-line human description ("athletic knight in blue armor, short
    /// brown hair, scar on left cheek") for previews and close-up captions.
    pub fn describe(&self) -> String {
        let mut parts: Vec<String> = Vec::new();
        parts.push(format!(
            "{} {} {}",
            self.body_type, self.outfit_style, self.name
        ));
        if self.hair_style != "bald" && self.hair_style != "none" {
            parts.push(format!("{} hair", self.hair_style));
        }
        if self.facial_hair != "none" {
            parts.push(format!("{} facial hair", self.facial_hair));
        }
        if self.tattoo_style != "none" {
            parts.push(format!("{} tattoo", self.tattoo_style));
        }
        if self.scar_style != "none" {
            parts.push(format!("scar ({})", self.scar_style));
        }
        if self.accessory != "none" {
            parts.push(format!("wearing {}", self.accessory));
        }
        parts.join(", ")
    }

    /// Text prompt describing this exact character for cutscene close-ups /
    /// portrait rendering. Same character in dialogue, cutscenes, gameplay.
    pub fn portrait_prompt(&self) -> String {
        format!(
            "portrait of {}, {} body, {} face, {} hair, {} outfit, skin tone ({:.2},{:.2},{:.2}){}",
            self.display_name(),
            self.body_type,
            self.face_shape,
            self.hair_style,
            self.outfit_style,
            self.skin_tone[0],
            self.skin_tone[1],
            self.skin_tone[2],
            if self.accessory == "none" {
                String::new()
            } else {
                format!(", wearing {}", self.accessory)
            }
        )
    }

    /// Flags this character writes for TriggerGraph/dialogue:
    /// `player_name`, `player_character_<id>`, `player_body_type`, …
    pub fn write_flags(&self, flags: &mut FlagMap) {
        flags.insert("player_name".into(), self.display_name().to_string());
        flags.insert(
            format!("player_character_{}", self.id),
            "true".into(),
        );
        flags.insert("player_body_type".into(), self.body_type.clone());
        flags.insert("player_outfit".into(), self.outfit_style.clone());
        flags.insert("player_hair".into(), self.hair_style.clone());
        flags.insert("player_accessory".into(), self.accessory.clone());
    }

    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("name", self.name.clone().into()),
            ("dialogue_name", self.dialogue_name.clone().into()),
            ("portrait_asset", self.portrait_asset.clone().into()),
            ("voice_pitch", (self.voice_pitch as f64).into()),
            (
                "closeup_offset",
                Json::Array(vec![
                    (self.closeup_offset[0] as f64).into(),
                    (self.closeup_offset[1] as f64).into(),
                    (self.closeup_offset[2] as f64).into(),
                ]),
            ),
            ("body_type", self.body_type.clone().into()),
            ("height", (self.height as f64).into()),
            ("build", (self.build as f64).into()),
            ("shoulder_width", (self.shoulder_width as f64).into()),
            ("hip_width", (self.hip_width as f64).into()),
            ("muscle", (self.muscle as f64).into()),
            ("posture", (self.posture as f64).into()),
            ("face_shape", self.face_shape.clone().into()),
            ("head_scale", (self.head_scale as f64).into()),
            ("jaw_width", (self.jaw_width as f64).into()),
            ("cheekbones", (self.cheekbones as f64).into()),
            ("brow", (self.brow as f64).into()),
            ("nose_size", (self.nose_size as f64).into()),
            ("eye_size", (self.eye_size as f64).into()),
            ("eye_spacing", (self.eye_spacing as f64).into()),
            ("chin", (self.chin as f64).into()),
            ("ears", (self.ears as f64).into()),
            ("forehead", (self.forehead as f64).into()),
            ("skin_tone", color_json(self.skin_tone)),
            ("skin_roughness", (self.skin_roughness as f64).into()),
            ("freckles", (self.freckles as f64).into()),
            ("blush", (self.blush as f64).into()),
            ("wrinkles", (self.wrinkles as f64).into()),
            ("dirt", (self.dirt as f64).into()),
            ("tan", (self.tan as f64).into()),
            ("hair_style", self.hair_style.clone().into()),
            ("hair_color", color_json(self.hair_color)),
            ("hair_length", (self.hair_length as f64).into()),
            ("hair_thickness", (self.hair_thickness as f64).into()),
            ("facial_hair", self.facial_hair.clone().into()),
            ("facial_hair_color", color_json(self.facial_hair_color)),
            ("outfit_style", self.outfit_style.clone().into()),
            ("primary_color", color_json(self.primary_color)),
            ("secondary_color", color_json(self.secondary_color)),
            ("accent_color", color_json(self.accent_color)),
            ("outfit_pattern", self.outfit_pattern.clone().into()),
            ("tattoo_style", self.tattoo_style.clone().into()),
            ("tattoo_color", color_json(self.tattoo_color)),
            ("tattoo_opacity", (self.tattoo_opacity as f64).into()),
            ("tattoo_side", self.tattoo_side.clone().into()),
            ("scar_style", self.scar_style.clone().into()),
            ("scar_opacity", (self.scar_opacity as f64).into()),
            ("accessory", self.accessory.clone().into()),
            ("accessory_color", color_json(self.accessory_color)),
        ])
    }

    /// Tolerant parse: missing fields keep defaults, every slider is
    /// clamped into its legal range.
    pub fn from_json(v: &Json) -> Self {
        let d = Self::default();
        let get = |k: &str| v.get(k).cloned().unwrap_or(Json::Null);
        let s01 = |k: &str, def: f32| clamp01(num(&get(k), def as f64) as f32);
        let mut c = Self {
            id: text(&get("id"), &d.id),
            name: text(&get("name"), &d.name),
            dialogue_name: text(&get("dialogue_name"), ""),
            portrait_asset: text(&get("portrait_asset"), ""),
            voice_pitch: clamp(num(&get("voice_pitch"), 1.0) as f32, 0.5, 2.0),
            closeup_offset: match get("closeup_offset").as_array() {
                Some(a) if a.len() >= 3 => [
                    num(&a[0], 0.0) as f32,
                    num(&a[1], 0.1) as f32,
                    num(&a[2], 1.6) as f32,
                ],
                _ => d.closeup_offset,
            },
            body_type: text(&get("body_type"), &d.body_type),
            height: clamp(num(&get("height"), 1.0) as f32, 0.7, 1.4),
            build: s01("build", d.build),
            shoulder_width: clamp(num(&get("shoulder_width"), 1.0) as f32, 0.5, 1.6),
            hip_width: clamp(num(&get("hip_width"), 1.0) as f32, 0.5, 1.6),
            muscle: s01("muscle", d.muscle),
            posture: s01("posture", d.posture),
            face_shape: text(&get("face_shape"), &d.face_shape),
            head_scale: clamp(num(&get("head_scale"), 1.0) as f32, 0.7, 1.4),
            jaw_width: s01("jaw_width", d.jaw_width),
            cheekbones: s01("cheekbones", d.cheekbones),
            brow: s01("brow", d.brow),
            nose_size: s01("nose_size", d.nose_size),
            eye_size: s01("eye_size", d.eye_size),
            eye_spacing: s01("eye_spacing", d.eye_spacing),
            chin: s01("chin", d.chin),
            ears: s01("ears", d.ears),
            forehead: s01("forehead", d.forehead),
            skin_tone: color(&get("skin_tone"), d.skin_tone),
            skin_roughness: s01("skin_roughness", d.skin_roughness),
            freckles: s01("freckles", d.freckles),
            blush: s01("blush", d.blush),
            wrinkles: s01("wrinkles", d.wrinkles),
            dirt: s01("dirt", d.dirt),
            tan: s01("tan", d.tan),
            hair_style: text(&get("hair_style"), &d.hair_style),
            hair_color: color(&get("hair_color"), d.hair_color),
            hair_length: s01("hair_length", d.hair_length),
            hair_thickness: s01("hair_thickness", d.hair_thickness),
            facial_hair: text(&get("facial_hair"), &d.facial_hair),
            facial_hair_color: color(&get("facial_hair_color"), d.facial_hair_color),
            outfit_style: text(&get("outfit_style"), &d.outfit_style),
            primary_color: color(&get("primary_color"), d.primary_color),
            secondary_color: color(&get("secondary_color"), d.secondary_color),
            accent_color: color(&get("accent_color"), d.accent_color),
            outfit_pattern: text(&get("outfit_pattern"), &d.outfit_pattern),
            tattoo_style: text(&get("tattoo_style"), &d.tattoo_style),
            tattoo_color: color(&get("tattoo_color"), d.tattoo_color),
            tattoo_opacity: s01("tattoo_opacity", d.tattoo_opacity),
            tattoo_side: text(&get("tattoo_side"), &d.tattoo_side),
            scar_style: text(&get("scar_style"), &d.scar_style),
            scar_opacity: s01("scar_opacity", d.scar_opacity),
            accessory: text(&get("accessory"), &d.accessory),
            accessory_color: color(&get("accessory_color"), d.accessory_color),
        };
        if c.id.trim().is_empty() {
            c.id = d.id;
        }
        if c.name.trim().is_empty() {
            c.name = d.name;
        }
        c
    }

    /// Apply a partial slider update (the `set` block of a simulate step):
    /// unknown keys ignored, everything clamped.
    pub fn apply_patch(&mut self, patch: &Json) {
        let mut merged = self.to_json();
        if let Some(src) = patch.as_object() {
            for (k, v) in src {
                match merged.get_mut(k) {
                    Some(slot) => *slot = v.clone(),
                    None => {
                        if let Json::Object(items) = &mut merged {
                            items.push((k.clone(), v.clone()));
                        }
                    }
                }
            }
        }
        *self = Self::from_json(&merged);
    }

    pub fn make_preset(name: &str) -> Self {
        Self::new(name, name)
    }

    pub fn presets() -> Vec<Self> {
        vec![
            Self::preset("knight"),
            Self::preset("mage"),
            Self::preset("rogue"),
            Self::preset("captain"),
            Self::preset("android"),
        ]
    }

    pub fn preset(id: &str) -> Self {
        let c = match id {
            "mage" => {
                let mut c = Self::new("mage", "Mage");
                c.body_type = "slender".into();
                c.face_shape = "heart".into();
                c.hair_style = "bun".into();
                c.hair_color = [0.1, 0.08, 0.2];
                c.outfit_style = "robe".into();
                c.primary_color = [0.35, 0.2, 0.6];
                c.secondary_color = [0.2, 0.15, 0.35];
                c.accent_color = [0.9, 0.85, 0.4];
                c.tattoo_style = "symbol".into();
                c.tattoo_color = [0.6, 0.5, 0.9];
                c.accessory = "necklace".into();
                c.skin_tone = [0.92, 0.75, 0.62];
                c
            }
            "rogue" => {
                let mut c = Self::new("rogue", "Rogue");
                c.body_type = "average".into();
                c.hair_style = "mohawk".into();
                c.hair_color = [0.7, 0.15, 0.1];
                c.outfit_style = "casual".into();
                c.outfit_pattern = "camo".into();
                c.primary_color = [0.15, 0.18, 0.12];
                c.secondary_color = [0.1, 0.1, 0.1];
                c.accent_color = [0.8, 0.6, 0.2];
                c.accessory = "hood".into();
                c.scar_style = "brow".into();
                c.tattoo_style = "band".into();
                c.tattoo_side = "left".into();
                c
            }
            "captain" => {
                let mut c = Self::new("captain", "Captain");
                c.body_type = "robust".into();
                c.height = 1.08;
                c.build = 0.75;
                c.muscle = 0.65;
                c.face_shape = "square".into();
                c.hair_style = "buzz".into();
                c.hair_color = [0.45, 0.45, 0.45];
                c.facial_hair = "beard".into();
                c.facial_hair_color = [0.4, 0.4, 0.4];
                c.outfit_style = "uniform".into();
                c.primary_color = [0.15, 0.25, 0.5];
                c.secondary_color = [0.12, 0.12, 0.18];
                c.accent_color = [0.9, 0.75, 0.25];
                c.accessory = "cap".into();
                c.wrinkles = 0.25;
                c
            }
            "android" => {
                let mut c = Self::new("android", "Android");
                c.body_type = "athletic".into();
                c.face_shape = "oval".into();
                c.hair_style = "bald".into();
                c.skin_tone = [0.75, 0.78, 0.82];
                c.skin_roughness = 0.35;
                c.outfit_style = "scifi".into();
                c.primary_color = [0.55, 0.6, 0.65];
                c.secondary_color = [0.2, 0.22, 0.28];
                c.accent_color = [0.3, 0.9, 1.0];
                c.accessory = "visor".into();
                c.accessory_color = [0.3, 0.9, 1.0];
                c.muscle = 0.55;
                c
            }
            _ => {
                // knight (default)
                let mut c = Self::new("knight", "Knight");
                c.body_type = "athletic".into();
                c.height = 1.05;
                c.muscle = 0.7;
                c.build = 0.6;
                c.face_shape = "square".into();
                c.jaw_width = 0.65;
                c.hair_style = "short".into();
                c.hair_color = [0.35, 0.2, 0.1];
                c.outfit_style = "armor".into();
                c.primary_color = [0.55, 0.58, 0.62];
                c.secondary_color = [0.3, 0.32, 0.38];
                c.accent_color = [0.85, 0.7, 0.3];
                c.outfit_pattern = "trim".into();
                c.scar_style = "cheek".into();
                c.accessory = "none".into();
                c
            }
        };
        c
    }
}

/// Saved character presets + which one is the active player.
#[derive(Debug, Clone)]
pub struct CharacterCollection {
    pub id: String,
    pub active_id: String,
    pub characters: Vec<CharacterConfig>,
}

impl CharacterCollection {
    pub fn character(&self, cid: &str) -> Option<&CharacterConfig> {
        self.characters.iter().find(|c| c.id == cid)
    }

    /// The active player character (active_id, else the first saved one).
    pub fn active(&self) -> Option<&CharacterConfig> {
        self.character(&self.active_id)
            .or_else(|| self.characters.first())
    }

    /// Instant switch: make `cid` the active player. Returns success.
    pub fn set_active(&mut self, cid: &str) -> bool {
        if self.character(cid).is_some() {
            self.active_id = cid.to_string();
            true
        } else {
            false
        }
    }

    /// Resolve a dialogue/cutscene speaker to the player character when the
    /// name refers to the player ("player", "you", the character's id or
    /// name). Returns the active character when it matches, else None so
    /// callers keep the original speaker (an NPC).
    pub fn resolve_speaker(&self, speaker: &str) -> Option<&CharacterConfig> {
        let active = self.active()?;
        if active.is_player_speaker(speaker) {
            Some(active)
        } else {
            None
        }
    }

    pub fn validate(&self) -> Vec<String> {
        let mut errors = Vec::new();
        let mut seen: Vec<&str> = Vec::new();
        for c in &self.characters {
            if c.id.trim().is_empty() {
                errors.push("character with empty id".into());
            }
            if seen.contains(&c.id.as_str()) {
                errors.push(format!("duplicate character id '{}'", c.id));
            }
            seen.push(&c.id);
        }
        if !self.active_id.trim().is_empty() && self.character(&self.active_id).is_none() {
            errors.push(format!("active_id '{}' is not a saved character", self.active_id));
        }
        errors
    }
    pub fn has_errors(&self) -> bool {
        !self.validate().is_empty()
    }

    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.characters.v1".into()),
            ("id", self.id.clone().into()),
            ("active_id", self.active_id.clone().into()),
            (
                "characters",
                Json::Array(self.characters.iter().map(|c| c.to_json()).collect()),
            ),
        ])
    }

    pub fn from_json(v: &Json) -> Result<Self, String> {
        let coll = Self {
            id: text(&v.get("id").cloned().unwrap_or(Json::Null), "characters"),
            active_id: text(&v.get("active_id").cloned().unwrap_or(Json::Null), ""),
            characters: match v.get("characters") {
                Some(Json::Array(items)) => items.iter().map(CharacterConfig::from_json).collect(),
                _ => Vec::new(),
            },
        };
        Ok(coll)
    }

    pub fn presets() -> Vec<CharacterConfig> {
        CharacterConfig::presets()
    }
    pub fn preset(id: &str) -> CharacterConfig {
        CharacterConfig::preset(id)
    }
}

// ---------------------------------------------------------------------------
// Deterministic simulate (IDE preview == native engine rules)
// ---------------------------------------------------------------------------

/// Script: `{characters:[...], active_id, character:{...}, steps:[...]}`.
/// Each step may carry `dt`, a partial `set` patch, `switch_to` (instant
/// preset switch), and `say` (a speaker name to resolve). Output trace rows
/// carry the active character, its appearance, resolved speaker/portrait,
/// description, and flags.
pub fn simulate(script: &Json) -> Json {
    let mut collection = CharacterCollection::from_json(script)
        .unwrap_or(CharacterCollection {
            id: "characters".into(),
            active_id: String::new(),
            characters: Vec::new(),
        });
    if collection.characters.is_empty() {
        if let Some(c) = script.get("character") {
            collection.characters.push(CharacterConfig::from_json(c));
        }
    }
    if collection.characters.is_empty() {
        collection.characters = CharacterConfig::presets();
    }
    if collection.active().is_none() {
        collection.active_id = collection.characters[0].id.clone();
    }

    let steps = match script.get("steps") {
        Some(Json::Array(a)) => a.clone(),
        _ => Vec::new(),
    };
    let mut trace: Vec<Json> = Vec::new();
    let mut flags: FlagMap = HashMap::new();
    let mut time = 0.0f32;

    for step in &steps {
        let dt = num(&step.get("dt").cloned().unwrap_or(Json::Null), 0.0) as f32;
        time += dt.max(0.0);
        let mut switched = false;
        if let Some(target) = step.get("switch_to").and_then(|v| v.as_str()) {
            switched = collection.set_active(target);
        }
        if let Some(patch) = step.get("set") {
            let active_id = collection.active().map(|c| c.id.clone()).unwrap_or_default();
            if let Some(c) = collection.characters.iter_mut().find(|c| c.id == active_id) {
                c.apply_patch(patch);
            }
        }
        let active = match collection.active() {
            Some(c) => c.clone(),
            None => CharacterConfig::default(),
        };
        active.write_flags(&mut flags);
        let say = text(&step.get("say").cloned().unwrap_or(Json::Null), "");
        let resolved = collection.resolve_speaker(&say);
        trace.push(Json::obj([
            ("t", (time as f64).into()),
            ("character_id", active.id.clone().into()),
            ("display_name", active.display_name().to_string().into()),
            ("switched", Json::Bool(switched)),
            ("description", active.describe().into()),
            ("portrait_prompt", active.portrait_prompt().into()),
            ("appearance", active.appearance_json()),
            ("speaker_input", say.clone().into()),
            (
                "speaker_resolved",
                resolved.map(|c| c.display_name().to_string()).unwrap_or(say.clone()).into(),
            ),
            (
                "portrait_asset",
                resolved
                    .map(|c| c.portrait_asset.clone())
                    .unwrap_or_default()
                    .into(),
            ),
            (
                "is_player",
                Json::Bool(resolved.is_some()),
            ),
        ]));
    }

    let active = collection
        .active()
        .cloned()
        .unwrap_or_else(CharacterConfig::default);
    let flag_items: Vec<Json> = {
        let mut pairs: Vec<(&String, &String)> = flags.iter().collect();
        pairs.sort();
        pairs
            .iter()
            .map(|(k, v)| {
                Json::obj([("name", (*k).clone().into()), ("value", (*v).clone().into())])
            })
            .collect()
    };
    Json::obj([
        ("time", (time as f64).into()),
        ("active_id", active.id.clone().into()),
        ("display_name", active.display_name().to_string().into()),
        ("description", active.describe().into()),
        ("portrait_prompt", active.portrait_prompt().into()),
        ("appearance", active.appearance_json()),
        ("morph_params", active.morph_params()),
        ("trace", Json::Array(trace)),
        ("flags", Json::Array(flag_items)),
    ])
}

#[cfg(test)]
mod tests {
    use super::*;

    fn coll() -> CharacterCollection {
        let mut c = CharacterCollection {
            id: "characters".into(),
            active_id: "knight".into(),
            characters: CharacterConfig::presets(),
        };
        c.characters.push(CharacterConfig::new("custom_hero", "Ava"));
        c
    }

    #[test]
    fn presets_cover_all_sections() {
        let p = CharacterConfig::presets();
        assert_eq!(p.len(), 5);
        let knight = CharacterConfig::preset("knight");
        assert_eq!(knight.outfit_style, "armor");
        assert_eq!(knight.scar_style, "cheek");
        let mage = CharacterConfig::preset("mage");
        assert_eq!(mage.tattoo_style, "symbol");
        let rogue = CharacterConfig::preset("rogue");
        assert_eq!(rogue.accessory, "hood");
        let android = CharacterConfig::preset("android");
        assert_eq!(android.accessory, "visor");
    }

    #[test]
    fn round_trip_and_clamping() {
        let c = coll();
        let back = CharacterCollection::from_json(&c.to_json()).unwrap();
        assert_eq!(back.characters.len(), 6);
        assert_eq!(back.active_id, "knight");
        assert!(!back.has_errors());
        // Out-of-range sliders clamp on parse.
        let wild = CharacterConfig::from_json(&Json::obj([
            ("id", "x".into()),
            ("height", 9.0.into()),
            ("muscle", 4.0.into()),
            ("voice_pitch", 0.1.into()),
            ("skin_tone", Json::Array(vec![Json::from(2.0f64), Json::from(-1.0f64), Json::from(0.5f64)])),
        ]));
        assert_eq!(wild.height, 1.4);
        assert_eq!(wild.muscle, 1.0);
        assert_eq!(wild.voice_pitch, 0.5);
        assert_eq!(wild.skin_tone, [1.0, 0.0, 0.5]);
    }

    #[test]
    fn instant_switch_and_speaker_resolution() {
        let mut c = coll();
        assert_eq!(c.active().unwrap().id, "knight");
        assert!(c.set_active("mage"));
        assert_eq!(c.active().unwrap().id, "mage");
        assert!(!c.set_active("missing"));
        // Player aliases resolve to the active character.
        assert_eq!(c.resolve_speaker("player").unwrap().id, "mage");
        assert_eq!(c.resolve_speaker("You").unwrap().id, "mage");
        assert_eq!(c.resolve_speaker("mage").unwrap().id, "mage");
        assert_eq!(c.resolve_speaker("Mage").unwrap().id, "mage");
        // NPC speakers stay untouched.
        assert!(c.resolve_speaker("Shopkeeper").is_none());
        assert!(c.resolve_speaker("").is_none());
    }

    #[test]
    fn appearance_maps_to_npc_shape() {
        let knight = CharacterConfig::preset("knight");
        let a = knight.appearance_json();
        assert_eq!(a.get("body_type").and_then(|v| v.as_str()), Some("athletic"));
        assert_eq!(a.get("accessory").and_then(|v| v.as_str()), Some("none"));
        assert_eq!(a.get("weapon").and_then(|v| v.as_str()), Some("none"));
        assert!(a.get("primary_color").is_some());
        let m = knight.morph_params();
        assert!(m.get("muscle").is_some());
        assert!(m.get("jaw_width").is_some());
    }

    #[test]
    fn simulate_switch_patch_say_and_flags() {
        let script = Json::obj([
            ("characters", Json::Array(CharacterConfig::presets().iter().map(|c| c.to_json()).collect())),
            ("active_id", "knight".into()),
            (
                "steps",
                Json::Array(vec![
                    Json::obj([("dt", 0.1.into()), ("say", "player".into())]),
                    Json::obj([
                        ("dt", 0.1.into()),
                        ("switch_to", "rogue".into()),
                        ("set", Json::obj([("muscle", 0.9.into()), ("height", 5.0.into())])),
                        ("say", "Shopkeeper".into()),
                    ]),
                ]),
            ),
        ]);
        let out = simulate(&script);
        assert_eq!(out.get("active_id").and_then(|v| v.as_str()), Some("rogue"));
        let trace = out.get("trace").and_then(|v| v.as_array()).unwrap();
        assert_eq!(trace.len(), 2);
        // Step 1: "player" resolves to Knight.
        assert_eq!(trace[0].get("is_player"), Some(&Json::Bool(true)));
        assert_eq!(trace[0].get("speaker_resolved").and_then(|v| v.as_str()), Some("Knight"));
        // Step 2: switched instantly, patch clamped (height 5 -> 1.4), NPC untouched.
        assert_eq!(trace[1].get("switched"), Some(&Json::Bool(true)));
        assert_eq!(trace[1].get("is_player"), Some(&Json::Bool(false)));
        assert_eq!(trace[1].get("speaker_resolved").and_then(|v| v.as_str()), Some("Shopkeeper"));
        let flags = out.get("flags").and_then(|v| v.as_array()).unwrap();
        let has = |name: &str| flags.iter().any(|f| f.get("name").and_then(|v| v.as_str()) == Some(name));
        assert!(has("player_name"));
        assert!(has("player_character_rogue"));
    }

    #[test]
    fn describe_and_portrait_mention_look() {
        let mage = CharacterConfig::preset("mage");
        let d = mage.describe();
        assert!(d.contains("robe"), "describe: {d}");
        assert!(d.contains("tattoo"), "describe: {d}");
        let p = mage.portrait_prompt();
        assert!(p.contains("Mage"));
        assert!(p.contains("bun"));
    }
}
