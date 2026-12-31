//! Cinematic Cutscene Editor model (`neon.cutscene.v1`).
//!
//! A cutscene is a timeline of clips: camera moves (position + look-at keyframes),
//! letterbox bar animations, character close-ups (camera locked to an actor with
//! a framing offset), dialogue lines (reusing the dialogue sound fields), fades,
//! and a skip button. [`Cutscene::sample`] evaluates the whole timeline at any
//! time `t` so the IDE preview and the runtime agree exactly.
use crate::Json;
use std::collections::HashSet;

#[derive(Debug, Clone)]
pub struct CameraKey {
    pub time: f32,
    /// Camera position `[x, y, z]`.
    pub position: [f32; 3],
    /// Point the camera looks at `[x, y, z]`.
    pub look_at: [f32; 3],
    /// Field of view in degrees.
    pub fov: f32,
}
impl CameraKey {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("time", (self.time as f64).into()),
            ("position", Json::Array(self.position.iter().map(|v| (*v as f64).into()).collect())),
            ("look_at", Json::Array(self.look_at.iter().map(|v| (*v as f64).into()).collect())),
            ("fov", (self.fov as f64).into()),
        ])
    }
    pub fn from_json(val: &Json) -> Self {
        let arr3 = |k: &str, d: [f32; 3]| -> [f32; 3] {
            let mut out = d;
            if let Some(a) = val.get(k).and_then(Json::as_array) {
                for (i, v) in a.iter().take(3).enumerate() {
                    out[i] = v.as_f64().unwrap_or(out[i] as f64) as f32;
                }
            }
            out
        };
        Self {
            time: val.get("time").and_then(Json::as_f64).unwrap_or(0.0) as f32,
            position: arr3("position", [0.0, 2.0, 6.0]),
            look_at: arr3("look_at", [0.0, 1.0, 0.0]),
            fov: val.get("fov").and_then(Json::as_f64).unwrap_or(55.0) as f32,
        }
    }
}

#[derive(Debug, Clone)]
pub struct CutsceneClip {
    pub id: String,
    /// `camera` | `letterbox` | `closeup` | `dialogue` | `fade` | `title`
    pub kind: String,
    pub start: f32,
    pub duration: f32,
    /// Camera keyframes (camera/closeup clips).
    pub camera_keys: Vec<CameraKey>,
    /// Actor this clip focuses (closeup/dialogue).
    pub actor: String,
    /// Close-up framing offset `[x, y, z]` added to the actor position.
    pub offset: [f32; 3],
    /// Dialogue line text (dialogue clips).
    pub text: String,
    /// Speaker display name (dialogue clips).
    pub speaker: String,
    /// Sound played with the line (dialogue clips), e.g. `assets/sounds/intro.wav`.
    pub sound: String,
    /// Subtitle key looked up in the language packs (dialogue clips).
    pub subtitle_key: String,
    /// Letterbox bar height 0..1 (letterbox clips).
    pub letterbox: f32,
    /// Fade target alpha 0..1 (fade clips).
    pub fade_alpha: f32,
    /// Big center title text (title clips).
    pub title: String,
}
impl Default for CutsceneClip {
    fn default() -> Self {
        Self {
            id: String::new(),
            kind: "camera".to_string(),
            start: 0.0,
            duration: 3.0,
            camera_keys: Vec::new(),
            actor: String::new(),
            offset: [0.0, 0.0, 0.0],
            text: String::new(),
            speaker: String::new(),
            sound: String::new(),
            subtitle_key: String::new(),
            letterbox: 0.12,
            fade_alpha: 0.0,
            title: String::new(),
        }
    }
}
impl CutsceneClip {
    pub fn end(&self) -> f32 {
        self.start + self.duration.max(0.0)
    }
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("kind", self.kind.clone().into()),
            ("start", (self.start as f64).into()),
            ("duration", (self.duration as f64).into()),
            ("camera_keys", Json::Array(self.camera_keys.iter().map(CameraKey::to_json).collect())),
            ("actor", self.actor.clone().into()),
            ("offset", Json::Array(self.offset.iter().map(|v| (*v as f64).into()).collect())),
            ("text", self.text.clone().into()),
            ("speaker", self.speaker.clone().into()),
            ("sound", self.sound.clone().into()),
            ("subtitle_key", self.subtitle_key.clone().into()),
            ("letterbox", (self.letterbox as f64).into()),
            ("fade_alpha", (self.fade_alpha as f64).into()),
            ("title", self.title.clone().into()),
        ])
    }
    pub fn from_json(val: &Json) -> Self {
        let get = |k: &str| val.get(k).and_then(Json::as_str).unwrap_or("").to_string();
        let num = |k: &str, d: f64| val.get(k).and_then(Json::as_f64).unwrap_or(d) as f32;
        let mut c = Self {
            id: get("id"),
            kind: {
                let k = get("kind");
                if k.is_empty() { "camera".to_string() } else { k }
            },
            start: num("start", 0.0),
            duration: num("duration", 3.0),
            camera_keys: val
                .get("camera_keys")
                .and_then(Json::as_array)
                .map(|a| a.iter().map(CameraKey::from_json).collect())
                .unwrap_or_default(),
            actor: get("actor"),
            offset: [0.0, 0.0, 0.0],
            text: get("text"),
            speaker: get("speaker"),
            sound: get("sound"),
            subtitle_key: get("subtitle_key"),
            letterbox: num("letterbox", 0.12),
            fade_alpha: num("fade_alpha", 0.0),
            title: get("title"),
        };
        if let Some(a) = val.get("offset").and_then(Json::as_array) {
            for (i, v) in a.iter().take(3).enumerate() {
                c.offset[i] = v.as_f64().unwrap_or(0.0) as f32;
            }
        }
        c
    }
}

/// Timeline state at time `t`.
#[derive(Debug, Clone)]
pub struct CutsceneSample {
    pub time: f32,
    pub camera_position: [f32; 3],
    pub camera_look_at: [f32; 3],
    pub fov: f32,
    /// Letterbox bar height 0..1.
    pub letterbox: f32,
    /// Black fade overlay alpha 0..1.
    pub fade_alpha: f32,
    pub active_clip: String,
    pub active_kind: String,
    pub dialogue_text: String,
    pub dialogue_speaker: String,
    pub dialogue_sound: String,
    pub title: String,
}

#[derive(Debug, Clone)]
pub struct Cutscene {
    pub id: String,
    pub title: String,
    /// Seconds; 0 = auto (end of the last clip).
    pub duration: f32,
    /// Show the skip button (customizable label/position in the IDE).
    pub skippable: bool,
    pub skip_label: String,
    /// `bottom-right` | `bottom-center` | `top-right`
    pub skip_position: String,
    /// Fade in/out seconds at the edges.
    pub fade_in: f32,
    pub fade_out: f32,
    pub clips: Vec<CutsceneClip>,
}
impl Default for Cutscene {
    fn default() -> Self {
        Self {
            id: "intro".to_string(),
            title: "Intro".to_string(),
            duration: 0.0,
            skippable: true,
            skip_label: "Skip ▸▸".to_string(),
            skip_position: "bottom-right".to_string(),
            fade_in: 0.5,
            fade_out: 0.5,
            clips: Vec::new(),
        }
    }
}
impl Cutscene {
    pub fn total_duration(&self) -> f32 {
        if self.duration > 0.0 {
            return self.duration;
        }
        self.clips.iter().map(|c| c.end()).fold(0.0f32, f32::max)
    }
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.cutscene.v1".into()),
            ("id", self.id.clone().into()),
            ("title", self.title.clone().into()),
            ("duration", (self.duration as f64).into()),
            ("skippable", self.skippable.into()),
            ("skip_label", self.skip_label.clone().into()),
            ("skip_position", self.skip_position.clone().into()),
            ("fade_in", (self.fade_in as f64).into()),
            ("fade_out", (self.fade_out as f64).into()),
            ("clips", Json::Array(self.clips.iter().map(CutsceneClip::to_json).collect())),
        ])
    }
    pub fn from_json(val: &Json) -> Result<Self, String> {
        let get = |k: &str| val.get(k).and_then(Json::as_str).unwrap_or("").to_string();
        let num = |k: &str, d: f64| val.get(k).and_then(Json::as_f64).unwrap_or(d) as f32;
        Ok(Self {
            id: get("id"),
            title: get("title"),
            duration: num("duration", 0.0),
            skippable: val.get("skippable").and_then(Json::as_bool).unwrap_or(true),
            skip_label: {
                let l = get("skip_label");
                if l.is_empty() { "Skip ▸▸".to_string() } else { l }
            },
            skip_position: {
                let p = get("skip_position");
                if p.is_empty() { "bottom-right".to_string() } else { p }
            },
            fade_in: num("fade_in", 0.0),
            fade_out: num("fade_out", 0.0),
            clips: val
                .get("clips")
                .and_then(Json::as_array)
                .map(|a| a.iter().map(CutsceneClip::from_json).collect())
                .unwrap_or_default(),
        })
    }
    pub fn validate(&self) -> Vec<String> {
        let mut issues = Vec::new();
        if self.id.trim().is_empty() {
            issues.push("warning: cutscene has no id".to_string());
        }
        if self.clips.is_empty() {
            issues.push("warning: cutscene has no clips".to_string());
        }
        let mut seen: HashSet<&str> = HashSet::new();
        for c in &self.clips {
            if c.id.trim().is_empty() {
                issues.push("error: clip with empty id".to_string());
                continue;
            }
            if !seen.insert(c.id.as_str()) {
                issues.push(format!("error: duplicate clip id '{}'", c.id));
            }
            if c.duration < 0.0 {
                issues.push(format!("error: clip '{}' has negative duration", c.id));
            }
            match c.kind.as_str() {
                "camera" | "closeup" => {
                    if c.camera_keys.is_empty() && c.kind == "camera" {
                        issues.push(format!("warning: camera clip '{}' has no camera keys", c.id));
                    }
                }
                "dialogue" => {
                    if c.text.trim().is_empty() && c.subtitle_key.trim().is_empty() {
                        issues.push(format!("warning: dialogue clip '{}' has no text", c.id));
                    }
                }
                other => {
                    if !matches!(other, "letterbox" | "fade" | "title") {
                        issues.push(format!("warning: clip '{}' has unknown kind '{}'", c.id, other));
                    }
                }
            }
        }
        issues
    }
    pub fn has_errors(&self) -> bool {
        self.validate().iter().any(|i| i.starts_with("error:"))
    }
    /// Evaluates the timeline at `t` seconds (clamped to the cutscene length).
    pub fn sample(&self, t: f32) -> CutsceneSample {
        let total = self.total_duration();
        let t = t.clamp(0.0, total.max(0.0));
        let mut s = CutsceneSample {
            time: t,
            camera_position: [0.0, 2.0, 6.0],
            camera_look_at: [0.0, 1.0, 0.0],
            fov: 55.0,
            letterbox: 0.0,
            fade_alpha: 0.0,
            active_clip: String::new(),
            active_kind: String::new(),
            dialogue_text: String::new(),
            dialogue_speaker: String::new(),
            dialogue_sound: String::new(),
            title: String::new(),
        };
        // Edge fades.
        if self.fade_in > 0.0 && t < self.fade_in {
            s.fade_alpha = (1.0 - t / self.fade_in).clamp(0.0, 1.0);
        }
        if self.fade_out > 0.0 && total > 0.0 && t > total - self.fade_out {
            s.fade_alpha = s.fade_alpha.max(((t - (total - self.fade_out)) / self.fade_out).clamp(0.0, 1.0));
        }
        for clip in &self.clips {
            if t < clip.start || t > clip.end() {
                continue;
            }
            let local = if clip.duration > 0.0 { ((t - clip.start) / clip.duration).clamp(0.0, 1.0) } else { 0.0 };
            match clip.kind.as_str() {
                "camera" | "closeup" => {
                    if let Some(key) = sample_camera_keys(&clip.camera_keys, clip.start, clip.duration, t) {
                        s.camera_position = key.position;
                        s.camera_look_at = key.look_at;
                        s.fov = key.fov;
                    }
                    s.active_clip = clip.id.clone();
                    s.active_kind = clip.kind.clone();
                }
                "letterbox" => {
                    // Smooth in/out over the first/last 20% of the clip.
                    let edge = 0.2f32.min(local).min(1.0 - local).max(0.0) / 0.2;
                    s.letterbox = clip.letterbox.clamp(0.0, 1.0) * edge.clamp(0.0, 1.0);
                }
                "fade" => {
                    s.fade_alpha = s.fade_alpha.max(clip.fade_alpha.clamp(0.0, 1.0));
                }
                "dialogue" => {
                    s.dialogue_text = clip.text.clone();
                    s.dialogue_speaker = clip.speaker.clone();
                    s.dialogue_sound = clip.sound.clone();
                    s.active_clip = clip.id.clone();
                    s.active_kind = clip.kind.clone();
                }
                "title" => {
                    s.title = clip.title.clone();
                }
                _ => {}
            }
        }
        s
    }
    pub fn sample_json(&self, t: f32) -> Json {
        let s = self.sample(t);
        Json::obj([
            ("time", (s.time as f64).into()),
            ("total", (self.total_duration() as f64).into()),
            ("camera_position", Json::Array(s.camera_position.iter().map(|v| (*v as f64).into()).collect())),
            ("camera_look_at", Json::Array(s.camera_look_at.iter().map(|v| (*v as f64).into()).collect())),
            ("fov", (s.fov as f64).into()),
            ("letterbox", (s.letterbox as f64).into()),
            ("fade_alpha", (s.fade_alpha as f64).into()),
            ("active_clip", s.active_clip.into()),
            ("active_kind", s.active_kind.into()),
            ("dialogue_text", s.dialogue_text.into()),
            ("dialogue_speaker", s.dialogue_speaker.into()),
            ("dialogue_sound", s.dialogue_sound.into()),
            ("title", s.title.into()),
            ("skippable", self.skippable.into()),
            ("skip_label", self.skip_label.clone().into()),
        ])
    }
    /// Starter cutscene: a slow push-in, a letterboxed close-up line with a
    /// voice sound, a title card, and a fade out.
    pub fn preset(name: &str) -> Self {
        let mut cs = match name {
            "quest_ending" => Self {
                id: "quest_ending".to_string(),
                title: "Quest Ending".to_string(),
                ..Self::default()
            },
            _ => Self::default(),
        };
        let _ = &mut cs;
        cs.clips = vec![
            CutsceneClip {
                id: "push_in".to_string(),
                kind: "camera".to_string(),
                start: 0.0,
                duration: 4.0,
                camera_keys: vec![
                    CameraKey { time: 0.0, position: [-6.0, 3.0, 9.0], look_at: [0.0, 1.2, 0.0], fov: 60.0 },
                    CameraKey { time: 4.0, position: [-1.5, 1.8, 3.2], look_at: [0.0, 1.4, 0.0], fov: 45.0 },
                ],
                ..CutsceneClip::default()
            },
            CutsceneClip {
                id: "bars".to_string(),
                kind: "letterbox".to_string(),
                start: 0.0,
                duration: 10.0,
                letterbox: 0.14,
                ..CutsceneClip::default()
            },
            CutsceneClip {
                id: "line1".to_string(),
                kind: "dialogue".to_string(),
                start: 4.0,
                duration: 3.5,
                actor: "guide".to_string(),
                text: "Every legend starts with a single step. Yours begins now.".to_string(),
                speaker: "Guide".to_string(),
                sound: "assets/sounds/intro_line.wav".to_string(),
                subtitle_key: "intro.line1".to_string(),
                ..CutsceneClip::default()
            },
            CutsceneClip {
                id: "title_card".to_string(),
                kind: "title".to_string(),
                start: 7.5,
                duration: 2.5,
                title: if name == "quest_ending" { "QUEST COMPLETE".to_string() } else { "NEON ADVENTURE".to_string() },
                ..CutsceneClip::default()
            },
            CutsceneClip {
                id: "out".to_string(),
                kind: "fade".to_string(),
                start: 9.5,
                duration: 0.5,
                fade_alpha: 1.0,
                ..CutsceneClip::default()
            },
        ];
        cs
    }
}

fn sample_camera_keys(keys: &[CameraKey], clip_start: f32, clip_duration: f32, t: f32) -> Option<CameraKey> {
    if keys.is_empty() {
        return None;
    }
    let mut sorted: Vec<&CameraKey> = keys.iter().collect();
    sorted.sort_by(|a, b| a.time.partial_cmp(&b.time).unwrap_or(std::cmp::Ordering::Equal));
    let local_t = t - clip_start;
    let _ = clip_duration;
    if local_t <= sorted[0].time {
        return Some(sorted[0].clone());
    }
    for w in sorted.windows(2) {
        let (a, b) = (w[0], w[1]);
        if local_t >= a.time && local_t <= b.time {
            let span = (b.time - a.time).max(1e-6);
            let k = ((local_t - a.time) / span).clamp(0.0, 1.0);
            let lerp3 = |x: [f32; 3], y: [f32; 3]| [x[0] + (y[0] - x[0]) * k, x[1] + (y[1] - x[1]) * k, x[2] + (y[2] - x[2]) * k];
            return Some(CameraKey {
                time: local_t,
                position: lerp3(a.position, b.position),
                look_at: lerp3(a.look_at, b.look_at),
                fov: a.fov + (b.fov - a.fov) * k,
            });
        }
    }
    Some(sorted[sorted.len() - 1].clone())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn preset_validates_roundtrips_and_samples() {
        let cs = Cutscene::preset("intro");
        assert!(!cs.has_errors(), "{:?}", cs.validate());
        assert_eq!(cs.total_duration(), 10.0);
        let parsed = Cutscene::from_json(&cs.to_json()).unwrap();
        assert_eq!(parsed.clips.len(), cs.clips.len());
        assert_eq!(parsed.clips[2].sound, "assets/sounds/intro_line.wav");
        // t=0: wide camera; t=4: pushed in (lerp end), dialogue line active.
        let s0 = cs.sample(0.0);
        assert_eq!(s0.camera_position, [-6.0, 3.0, 9.0]);
        let s4 = cs.sample(4.0);
        assert!((s4.camera_position[2] - 3.2).abs() < 1e-4, "{:?}", s4.camera_position);
        assert!(s4.dialogue_text.contains("legend"));
        assert_eq!(s4.dialogue_sound, "assets/sounds/intro_line.wav");
        assert!(s4.letterbox > 0.05, "letterbox should be up mid-clip: {}", s4.letterbox);
        // Edge fade-in at t=0 is full black; title shows at 8s.
        assert_eq!(s0.fade_alpha, 1.0);
        assert_eq!(cs.sample(8.0).title, "NEON ADVENTURE");
        assert_eq!(cs.sample(99.0).time, 10.0);
    }
    #[test]
    fn validation_catches_duplicates() {
        let mut cs = Cutscene::preset("intro");
        cs.clips.push(cs.clips[0].clone());
        assert!(cs.validate().iter().any(|i| i.contains("duplicate")));
    }
}
