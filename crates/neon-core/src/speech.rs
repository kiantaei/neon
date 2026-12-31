//! ElevenLabs speech generation model for the IDE Speech Creator pane.
//!
//! The user's ElevenLabs API key is entered in the IDE pane itself and kept
//! only in the IDE's local storage (the same rule as the AI Coding Agent
//! key): it is sent to the ElevenLabs API at generation time by the editor,
//! and is never written into the project, committed to git, or baked into
//! the exported game. This module only builds/parses API payloads — the
//! actual HTTP call runs in the editor through its curl helper, and the
//! returned audio bytes are saved as native MP3 files inside the project
//! (default `assets/audio/voice/`), where the Dialogue editor can attach
//! them to lines and the native export ships them like any other media.
//!
//! API reference (ElevenLabs v1):
//! - `GET  https://api.elevenlabs.io/v1/voices` → `{ "voices": [...] }`
//! - `POST https://api.elevenlabs.io/v1/text-to-speech/{voice_id}` with
//!   `{ "text", "model_id", "voice_settings": { stability, similarity_boost,
//!   style, use_speaker_boost, speed } }` and header `xi-api-key: <key>`.
//!   The response body is raw audio (mp3 by default).
use crate::Json;

/// Default ElevenLabs TTS endpoint base (no trailing slash).
pub const ELEVENLABS_BASE_URL: &str = "https://api.elevenlabs.io/v1";

/// Models offered in the Speech Creator pane. `eleven_multilingual_v2` is
/// the recommended default (29 languages); `eleven_flash_v2_5` is the
/// cheapest/lowest-latency option; the Turbo and v3 models are included for
/// users on plans that expose them.
pub const ELEVENLABS_MODELS: &[(&str, &str)] = &[
    ("eleven_multilingual_v2", "Multilingual v2 — best quality, 29 languages (default)"),
    ("eleven_flash_v2_5", "Flash v2.5 — cheapest, lowest latency"),
    ("eleven_turbo_v2_5", "Turbo v2.5 — fast, good quality"),
    ("eleven_v3", "Eleven v3 — newest expressive model"),
];

/// Fallback voice used when the voice list cannot be loaded (Rachel, the
/// standard ElevenLabs demo voice id).
pub const DEFAULT_VOICE_ID: &str = "21m00Tcm4TlvDq8ikWAM";

/// Voice presets offered in the pane (name + voice id). These are the
/// well-known ElevenLabs library voice ids; users can also paste any voice
/// id from their own ElevenLabs library.
pub const VOICE_PRESETS: &[(&str, &str)] = &[
    ("Rachel (calm female)", "21m00Tcm4TlvDq8ikWAM"),
    ("Adam (deep male)", "pNInz6obpgDQGcFmaJgB"),
    ("Bella (soft female)", "EXAVITQu4vr4xnSDxMaL"),
    ("Antoni (well-rounded male)", "ErXwobaYiN019PkySvjV"),
    ("Elli (young female)", "MF3mGyEYCl7XYWbV9V6O"),
    ("Josh (deep male)", "TxGEqnHWrfWFTfGW9XjX"),
    ("Arnold (strong male)", "VR6AewLTigWG4xTheoiV"),
    ("Domi (strong female)", "AZnzlk1XvdvUeBnXmld"),
    ("Glinda (witchy female)", "z9fANrhRtQz0jTcxWbZg"),
    ("Custom voice id…", ""),
];

/// TTS voice settings. Values are clamped to the ranges the ElevenLabs API
/// accepts before a request is built.
#[derive(Debug, Clone, Copy)]
pub struct VoiceSettings {
    /// 0.0 (more variation) … 1.0 (more stable / consistent).
    pub stability: f32,
    /// 0.0 … 1.0 — how closely the output matches the original voice.
    pub similarity_boost: f32,
    /// 0.0 … 1.0 — exaggeration of the voice's style (v2+ models).
    pub style: f32,
    /// Applies the post-processing speaker boost.
    pub use_speaker_boost: bool,
    /// 0.5 … 2.0 — speaking-rate multiplier (supported models only).
    pub speed: f32,
}

impl Default for VoiceSettings {
    fn default() -> Self {
        Self {
            stability: 0.5,
            similarity_boost: 0.75,
            style: 0.0,
            use_speaker_boost: true,
            speed: 1.0,
        }
    }
}

impl VoiceSettings {
    /// Clamps every field into the API's accepted range.
    pub fn clamped(self) -> Self {
        Self {
            stability: self.stability.clamp(0.0, 1.0),
            similarity_boost: self.similarity_boost.clamp(0.0, 1.0),
            style: self.style.clamp(0.0, 1.0),
            use_speaker_boost: self.use_speaker_boost,
            speed: self.speed.clamp(0.5, 2.0),
        }
    }

    pub fn to_json(&self) -> Json {
        let c = self.clamped();
        Json::obj([
            ("stability", Json::number(c.stability as f64)),
            ("similarity_boost", Json::number(c.similarity_boost as f64)),
            ("style", Json::number(c.style as f64)),
            ("use_speaker_boost", Json::Bool(c.use_speaker_boost)),
            ("speed", Json::number(c.speed as f64)),
        ])
    }
}

/// One voice from the ElevenLabs `GET /v1/voices` response.
#[derive(Debug, Clone, PartialEq)]
pub struct Voice {
    pub id: String,
    pub name: String,
    pub category: String,
}

/// Parses a `GET /v1/voices` response body into voices (id, name, category).
/// Malformed entries are skipped; an unparseable body yields an empty list.
pub fn parse_voices_response(raw: &str) -> Vec<Voice> {
    let Ok(parsed) = Json::parse(raw) else {
        return Vec::new();
    };
    let Some(items) = parsed.get("voices").and_then(Json::as_array) else {
        return Vec::new();
    };
    let mut voices = Vec::new();
    for item in items {
        let id = item
            .get("voice_id")
            .and_then(Json::as_str)
            .unwrap_or("")
            .to_string();
        if id.is_empty() {
            continue;
        }
        let name = item
            .get("name")
            .and_then(Json::as_str)
            .unwrap_or("")
            .to_string();
        let category = item
            .get("category")
            .and_then(Json::as_str)
            .unwrap_or("")
            .to_string();
        voices.push(Voice {
            name: if name.is_empty() { id.clone() } else { name },
            id,
            category,
        });
    }
    voices
}

/// Builds the `POST /v1/text-to-speech/{voice_id}` request body. The text is
/// trimmed; `model_id` falls back to the multilingual default when blank.
pub fn build_tts_request(text: &str, model_id: &str, settings: &VoiceSettings) -> Json {
    let model = model_id.trim();
    Json::obj([
        ("text", text.trim().into()),
        (
            "model_id",
            (if model.is_empty() {
                ELEVENLABS_MODELS[0].0
            } else {
                model
            })
            .into(),
        ),
        ("voice_settings", settings.to_json()),
    ])
}

/// URL of the voices endpoint for a base URL (trailing slashes trimmed).
pub fn voices_url(base_url: &str) -> String {
    format!("{}/voices", base_url.trim().trim_end_matches('/'))
}

/// URL of the text-to-speech endpoint for one voice.
pub fn tts_url(base_url: &str, voice_id: &str) -> String {
    format!(
        "{}/text-to-speech/{}",
        base_url.trim().trim_end_matches('/'),
        voice_id.trim()
    )
}

/// Slugifies a dialogue-line name into a safe audio file stem:
/// lowercase, alphanumerics and `-` kept, everything else becomes `-`,
/// collapsed and trimmed; falls back to `voice` when nothing usable remains.
pub fn audio_file_stem(name: &str) -> String {
    let mut out = String::new();
    let mut last_dash = true; // suppress leading dashes
    for ch in name.chars() {
        if ch.is_ascii_alphanumeric() {
            out.push(ch.to_ascii_lowercase());
            last_dash = false;
        } else if !last_dash {
            out.push('-');
            last_dash = true;
        }
    }
    while out.ends_with('-') {
        out.pop();
    }
    if out.is_empty() {
        "voice".to_string()
    } else {
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn tts_request_trims_text_and_defaults_model() {
        let req = build_tts_request("  Hello, traveler.  ", "", &VoiceSettings::default());
        assert_eq!(req.get("text").and_then(Json::as_str), Some("Hello, traveler."));
        assert_eq!(
            req.get("model_id").and_then(Json::as_str),
            Some("eleven_multilingual_v2")
        );
        let vs = req.get("voice_settings").expect("voice_settings");
        assert_eq!(vs.get("stability").and_then(Json::as_f64), Some(0.5));
        assert_eq!(vs.get("similarity_boost").and_then(Json::as_f64), Some(0.75));
        assert_eq!(vs.get("use_speaker_boost").and_then(Json::as_bool), Some(true));
        assert_eq!(vs.get("speed").and_then(Json::as_f64), Some(1.0));
    }

    #[test]
    fn voice_settings_are_clamped_to_api_ranges() {
        let c = VoiceSettings {
            stability: 9.0,
            similarity_boost: -3.0,
            style: 2.5,
            use_speaker_boost: false,
            speed: 99.0,
        }
        .clamped();
        assert_eq!(c.stability, 1.0);
        assert_eq!(c.similarity_boost, 0.0);
        assert_eq!(c.style, 1.0);
        assert_eq!(c.speed, 2.0);
        let slow = VoiceSettings {
            speed: 0.1,
            ..VoiceSettings::default()
        }
        .clamped();
        assert_eq!(slow.speed, 0.5);
    }

    #[test]
    fn parse_voices_response_extracts_id_name_category() {
        let raw = r#"{"voices":[
            {"voice_id":"abc123","name":"My Narrator","category":"cloned"},
            {"voice_id":"def456","name":"Old Guard"},
            {"name":"no id here"},
            {"voice_id":"","name":"empty id"}
        ]}"#;
        let voices = parse_voices_response(raw);
        assert_eq!(voices.len(), 2);
        assert_eq!(voices[0].id, "abc123");
        assert_eq!(voices[0].name, "My Narrator");
        assert_eq!(voices[0].category, "cloned");
        assert_eq!(voices[1].category, "");
        assert!(parse_voices_response("not json").is_empty());
        assert!(parse_voices_response("{}").is_empty());
    }

    #[test]
    fn urls_trim_trailing_slashes() {
        assert_eq!(
            voices_url("https://api.elevenlabs.io/v1/"),
            "https://api.elevenlabs.io/v1/voices"
        );
        assert_eq!(
            tts_url("https://api.elevenlabs.io/v1", " 21m00Tcm4TlvDq8ikWAM "),
            "https://api.elevenlabs.io/v1/text-to-speech/21m00Tcm4TlvDq8ikWAM"
        );
    }

    #[test]
    fn audio_stem_slugifies_names() {
        assert_eq!(audio_file_stem("Guard: Halt! Who goes there?"), "guard-halt-who-goes-there");
        assert_eq!(audio_file_stem("  Quest Giver_Intro  "), "quest-giver-intro");
        assert_eq!(audio_file_stem("!!!"), "voice");
        assert_eq!(audio_file_stem(""), "voice");
    }

    #[test]
    fn presets_cover_default_voice() {
        assert!(ELEVENLABS_MODELS.iter().any(|(id, _)| *id == "eleven_multilingual_v2"));
        assert!(VOICE_PRESETS.iter().any(|(_, id)| *id == DEFAULT_VOICE_ID));
    }
}
