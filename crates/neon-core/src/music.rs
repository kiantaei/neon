//! Adaptive Music Composer model (`neon.music.v1`).
//!
//! Layered music that crossfades between exploration, dialogue and combat
//! states, per scene. Layers are audio files from the project (streamed by the
//! engine's audio backend, cheap on 8 GB systems) with per-layer volume,
//! fade times, reverb send and tempo. The runtime calls `resolve(state,
//! scene)` whenever the game state changes and crossfades to the new mix.

use crate::Json;
use std::collections::HashMap;

pub const MUSIC_STATES: &[&str] = &["exploration", "dialogue", "combat", "boss", "menu", "victory"];
pub const STREAM_MODES: &[&str] = &["stream", "preload"];

#[derive(Debug, Clone)]
pub struct MusicLayer {
    pub id: String,
    /// Audio file path in the project (e.g. `assets/sounds/music/explore.wav`).
    pub sound: String,
    pub volume: f64,
    /// Fade in/out seconds when this layer enters/leaves the mix.
    pub fade_in: f64,
    pub fade_out: f64,
    /// Reverb send 0..1 (built on the engine reverb).
    pub reverb: f64,
    /// Playback rate multiplier (tempo feel without pitch tools).
    pub tempo: f64,
    /// Loop the track.
    pub loop_track: bool,
}

#[derive(Debug, Clone)]
pub struct StateMix {
    /// `exploration` | `dialogue` | `combat` | `boss` | `menu` | `victory`
    pub state: String,
    pub layers: Vec<String>,
    /// Master fade seconds when switching to this state.
    pub crossfade: f64,
    /// Scene id this mix is scoped to (empty = all scenes).
    pub scene: String,
}

#[derive(Debug, Clone)]
pub struct MusicConfig {
    pub id: String,
    pub layers: Vec<MusicLayer>,
    pub mixes: Vec<StateMix>,
    pub master_volume: f64,
    /// `stream` (disk-streamed, lowest RAM) | `preload`
    pub stream_mode: String,
    /// Silence when no mix matches (true) or keep the last mix playing (false).
    pub stop_when_idle: bool,
    /// Auto-switch rules: combat starts on first damage taken/dealt.
    pub combat_on_damage: bool,
    pub exploration_on_calm_seconds: f64,
}

fn s(v: &Json, k: &str) -> String {
    v.get(k).and_then(Json::as_str).unwrap_or("").to_string()
}
fn n(v: &Json, k: &str, d: f64) -> f64 {
    v.get(k).and_then(Json::as_f64).unwrap_or(d)
}
fn arr(v: &Json, k: &str) -> Vec<Json> {
    v.get(k).and_then(Json::as_array).map(|a| a.to_vec()).unwrap_or_default()
}
fn strs(v: &Json, k: &str) -> Vec<String> {
    arr(v, k).iter().filter_map(Json::as_str).map(|x| x.to_string()).collect()
}

impl MusicLayer {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("sound", self.sound.clone().into()),
            ("volume", self.volume.into()),
            ("fade_in", self.fade_in.into()),
            ("fade_out", self.fade_out.into()),
            ("reverb", self.reverb.into()),
            ("tempo", self.tempo.into()),
            ("loop", self.loop_track.into()),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            id: s(v, "id"),
            sound: s(v, "sound"),
            volume: n(v, "volume", 0.8),
            fade_in: n(v, "fade_in", 2.0),
            fade_out: n(v, "fade_out", 2.0),
            reverb: n(v, "reverb", 0.25),
            tempo: n(v, "tempo", 1.0),
            loop_track: v.get("loop").and_then(Json::as_bool).unwrap_or(true),
        }
    }
}
impl StateMix {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("state", self.state.clone().into()),
            ("layers", Json::Array(self.layers.iter().map(|x| x.clone().into()).collect())),
            ("crossfade", self.crossfade.into()),
            ("scene", self.scene.clone().into()),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            state: s(v, "state"),
            layers: strs(v, "layers"),
            crossfade: n(v, "crossfade", 2.0),
            scene: s(v, "scene"),
        }
    }
}

impl Default for MusicConfig {
    fn default() -> Self {
        Self {
            id: "music".to_string(),
            layers: Vec::new(),
            mixes: Vec::new(),
            master_volume: 0.85,
            stream_mode: "stream".to_string(),
            stop_when_idle: true,
            combat_on_damage: true,
            exploration_on_calm_seconds: 8.0,
        }
    }
}
impl MusicConfig {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.music.v1".into()),
            ("id", self.id.clone().into()),
            ("layers", Json::Array(self.layers.iter().map(MusicLayer::to_json).collect())),
            ("mixes", Json::Array(self.mixes.iter().map(StateMix::to_json).collect())),
            ("master_volume", self.master_volume.into()),
            ("stream_mode", self.stream_mode.clone().into()),
            ("stop_when_idle", self.stop_when_idle.into()),
            ("combat_on_damage", self.combat_on_damage.into()),
            ("exploration_on_calm_seconds", self.exploration_on_calm_seconds.into()),
        ])
    }
    pub fn from_json(val: &Json) -> Result<Self, String> {
        let mut c = Self::default();
        let id = s(val, "id");
        if !id.is_empty() { c.id = id; }
        c.layers = arr(val, "layers").iter().map(MusicLayer::from_json).collect();
        c.mixes = arr(val, "mixes").iter().map(StateMix::from_json).collect();
        c.master_volume = n(val, "master_volume", 0.85);
        let sm = s(val, "stream_mode");
        if !sm.is_empty() { c.stream_mode = sm; }
        c.stop_when_idle = val.get("stop_when_idle").and_then(Json::as_bool).unwrap_or(true);
        c.combat_on_damage = val.get("combat_on_damage").and_then(Json::as_bool).unwrap_or(true);
        c.exploration_on_calm_seconds = n(val, "exploration_on_calm_seconds", 8.0);
        Ok(c)
    }
    pub fn layer(&self, id: &str) -> Option<&MusicLayer> {
        self.layers.iter().find(|l| l.id == id)
    }
    pub fn validate(&self) -> Vec<String> {
        let mut issues = Vec::new();
        let mut seen = std::collections::HashSet::new();
        for l in &self.layers {
            if l.id.is_empty() {
                issues.push("error: music layer without an id".to_string());
            } else if !seen.insert(l.id.as_str()) {
                issues.push(format!("error: duplicate music layer id '{}'", l.id));
            }
            if l.sound.is_empty() {
                issues.push(format!("warning: layer '{}' has no sound file", l.id));
            }
        }
        for m in &self.mixes {
            if !MUSIC_STATES.contains(&m.state.as_str()) {
                issues.push(format!("warning: unknown music state '{}'", m.state));
            }
            for id in &m.layers {
                if self.layer(id).is_none() {
                    issues.push(format!("warning: {} mix references unknown layer '{}'", m.state, id));
                }
            }
        }
        if !STREAM_MODES.contains(&self.stream_mode.as_str()) {
            issues.push(format!("warning: unknown stream mode '{}'", self.stream_mode));
        }
        issues
    }
    /// Resolves the mix for a game state (and optional scene). Scene-scoped
    /// mixes win over global ones. Returns the layer list with full playback
    /// parameters, or an empty mix when nothing matches.
    pub fn resolve(&self, state: &str, scene: &str) -> Json {
        let pick = self
            .mixes
            .iter()
            .find(|m| m.state == state && !scene.is_empty() && m.scene == scene)
            .or_else(|| self.mixes.iter().find(|m| m.state == state && m.scene.is_empty()))
            .or_else(|| self.mixes.iter().find(|m| m.state == state));
        let Some(mix) = pick else {
            return Json::obj([
                ("state", state.to_string().into()),
                ("scene", scene.to_string().into()),
                ("found", false.into()),
                ("crossfade", 0.0.into()),
                ("master_volume", self.master_volume.into()),
                ("stream_mode", self.stream_mode.clone().into()),
                ("layers", Json::Array(vec![])),
            ]);
        };
        let layers: Vec<Json> = mix
            .layers
            .iter()
            .filter_map(|id| self.layer(id))
            .map(|l| Json::obj([
                ("id", l.id.clone().into()),
                ("sound", l.sound.clone().into()),
                ("volume", (l.volume * self.master_volume).into()),
                ("fade_in", l.fade_in.into()),
                ("fade_out", l.fade_out.into()),
                ("reverb", l.reverb.into()),
                ("tempo", l.tempo.into()),
                ("loop", l.loop_track.into()),
            ]))
            .collect();
        Json::obj([
            ("state", mix.state.clone().into()),
            ("scene", mix.scene.clone().into()),
            ("found", true.into()),
            ("crossfade", mix.crossfade.into()),
            ("master_volume", self.master_volume.into()),
            ("stream_mode", self.stream_mode.clone().into()),
            ("layers", Json::Array(layers)),
        ])
    }
    /// Preview table for the IDE: every state with its layer count.
    pub fn state_table(&self) -> Json {
        let counts: HashMap<String, usize> = self
            .mixes
            .iter()
            .map(|m| (m.state.clone(), m.layers.len()))
            .collect();
        Json::Array(
            MUSIC_STATES
                .iter()
                .map(|st| Json::obj([
                    ("state", (*st).to_string().into()),
                    ("layers", (*counts.get(*st).unwrap_or(&0) as f64).into()),
                    ("has_mix", counts.contains_key(*st).into()),
                ]))
                .collect(),
        )
    }
    pub fn preset(name: &str) -> Self {
        let mut c = Self::default();
        let layer = |id: &str, sound: &str, vol: f64, rev: f64, tempo: f64| MusicLayer {
            id: id.into(),
            sound: sound.into(),
            volume: vol,
            fade_in: 2.0,
            fade_out: 2.0,
            reverb: rev,
            tempo,
            loop_track: true,
        };
        c.layers = vec![
            layer("explore_pad", "assets/sounds/music/explore_pad.wav", 0.7, 0.35, 1.0),
            layer("explore_melody", "assets/sounds/music/explore_melody.wav", 0.55, 0.3, 1.0),
            layer("dialogue_soft", "assets/sounds/music/dialogue.wav", 0.5, 0.4, 0.95),
            layer("combat_drums", "assets/sounds/music/combat_drums.wav", 0.85, 0.15, 1.05),
            layer("combat_strings", "assets/sounds/music/combat_strings.wav", 0.7, 0.2, 1.0),
            layer("boss_theme", "assets/sounds/music/boss.wav", 0.9, 0.25, 1.1),
        ];
        let mix = |state: &str, layers: &[&str], xf: f64| StateMix {
            state: state.into(),
            layers: layers.iter().map(|x| x.to_string()).collect(),
            crossfade: xf,
            scene: String::new(),
        };
        c.mixes = vec![
            mix("exploration", &["explore_pad", "explore_melody"], 3.0),
            mix("dialogue", &["explore_pad", "dialogue_soft"], 1.5),
            mix("combat", &["combat_drums", "combat_strings"], 0.8),
            mix("boss", &["boss_theme", "combat_drums"], 1.0),
            mix("menu", &["explore_pad"], 2.0),
            mix("victory", &["explore_melody"], 2.5),
        ];
        let _ = name;
        c
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn preset_roundtrips() {
        let c = MusicConfig::preset("default");
        let j = c.to_json();
        let back = MusicConfig::from_json(&j).unwrap();
        assert_eq!(back.layers.len(), 6);
        assert_eq!(back.mixes.len(), 6);
        assert_eq!(j.get("format").and_then(Json::as_str), Some("neon.music.v1"));
        assert!(back.validate().iter().all(|i| !i.starts_with("error:")));
    }
    #[test]
    fn resolve_applies_master_and_scene_scope() {
        let mut c = MusicConfig::preset("default");
        let combat = c.resolve("combat", "");
        assert_eq!(combat.get("found").and_then(Json::as_bool), Some(true));
        let layers = combat.get("layers").and_then(Json::as_array).unwrap();
        assert_eq!(layers.len(), 2);
        // master 0.85 * drums 0.85 = 0.7225
        let vol = layers[0].get("volume").and_then(Json::as_f64).unwrap();
        assert!((vol - 0.7225).abs() < 1e-9);
        // Scene-scoped mix wins over the global one.
        c.mixes.push(StateMix {
            state: "combat".into(),
            layers: vec!["boss_theme".into()],
            crossfade: 0.5,
            scene: "cellar".into(),
        });
        let scoped = c.resolve("combat", "cellar");
        assert_eq!(scoped.get("layers").and_then(Json::as_array).unwrap().len(), 1);
        assert_eq!(scoped.get("scene").and_then(Json::as_str), Some("cellar"));
        // Unknown state -> empty mix.
        let none = c.resolve("stealth", "");
        assert_eq!(none.get("found").and_then(Json::as_bool), Some(false));
    }
}
