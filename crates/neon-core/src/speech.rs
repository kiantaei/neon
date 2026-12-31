//! Speech generation model for the IDE Speech Creator pane: ElevenLabs
//! (cloud, user API key) and local OmniVoice (self-hosted Gradio demo).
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

// ---------------------------------------------------------------------------
// Local OmniVoice (self-hosted demo) support.
// The user runs the demo themselves on their own machine:
//   1. `pip install omnivoice`
//   2. `omnivoice-demo --share`
// The IDE then talks to that local Gradio server over HTTP (queue API) and
// saves the generated WAV into the project like ElevenLabs audio. The model
// itself never runs inside the IDE or the exported game — the engine and
// export stay fully native; only the user's own demo process does the work.
// ---------------------------------------------------------------------------

/// Shown to the user before the local OmniVoice option is used.
pub const OMNIVOICE_WARNING: &str = "It's danger for your CPU / GPU";

/// Default base URL of a locally running OmniVoice demo
/// (`omnivoice-demo` defaults to port 7860 on all interfaces).
pub const OMNIVOICE_DEFAULT_URL: &str = "http://127.0.0.1:7860";

/// Install command the user runs themselves (step 1).
pub const OMNIVOICE_INSTALL_CMD: &str = "pip install omnivoice";

/// Launch command the user runs themselves (step 2). `--share` also prints a
/// public gradio.live link, which works too but exposes the demo to anyone
/// with the link — the local 127.0.0.1 URL is the safer default.
pub const OMNIVOICE_LAUNCH_CMD: &str = "omnivoice-demo --share";

/// Generation settings for the local OmniVoice demo's Voice Design tab.
/// Mirrors the demo's `_gen_settings()` controls and their ranges.
#[derive(Debug, Clone, Copy)]
pub struct OmniVoiceSettings {
    /// Inference steps (slider 4–64, default 32). Lower = faster.
    pub num_step: f64,
    /// Guidance scale / CFG (slider 0–4, default 2.0).
    pub guidance_scale: f64,
    /// Denoise checkbox (default true).
    pub denoise: bool,
    /// Speed slider 0.5–1.5 (default 1.0). Ignored when duration is set.
    pub speed: f64,
    /// Fixed duration in seconds; `<= 0` means "not set" (use speed).
    pub duration: f64,
    /// Preprocess prompt checkbox (default true).
    pub preprocess_prompt: bool,
    /// Postprocess output checkbox (default true).
    pub postprocess_output: bool,
}

impl Default for OmniVoiceSettings {
    fn default() -> Self {
        Self {
            num_step: 32.0,
            guidance_scale: 2.0,
            denoise: true,
            speed: 1.0,
            duration: 0.0,
            preprocess_prompt: true,
            postprocess_output: true,
        }
    }
}

impl OmniVoiceSettings {
    /// Clamps every field into the demo slider ranges.
    pub fn clamped(self) -> Self {
        Self {
            num_step: self.num_step.clamp(4.0, 64.0),
            guidance_scale: self.guidance_scale.clamp(0.0, 4.0),
            denoise: self.denoise,
            speed: self.speed.clamp(0.5, 1.5),
            duration: if self.duration.is_finite() && self.duration > 0.0 {
                self.duration
            } else {
                0.0
            },
            preprocess_prompt: self.preprocess_prompt,
            postprocess_output: self.postprocess_output,
        }
    }
}

/// Voice Design attribute groups, in the exact order the demo builds its
/// dropdowns (`_CATEGORIES` in `omnivoice/cli/demo.py`). Each entry is
/// (label, choices without the leading "Auto").
pub const OMNIVOICE_DESIGN_CATEGORIES: &[(&str, &[&str])] = &[
    ("Gender", &["Male / 男", "Female / 女"]),
    (
        "Age",
        &[
            "Child / 儿童",
            "Teenager / 少年",
            "Young Adult / 青年",
            "Middle-aged / 中年",
            "Elderly / 老年",
        ],
    ),
    (
        "Pitch",
        &[
            "Very Low Pitch / 极低音调",
            "Low Pitch / 低音调",
            "Moderate Pitch / 中音调",
            "High Pitch / 高音调",
            "Very High Pitch / 极高音调",
        ],
    ),
    ("Style", &["Whisper / 耳语"]),
    (
        "English Accent",
        &[
            "American Accent / 美式口音",
            "Australian Accent / 澳大利亚口音",
            "British Accent / 英国口音",
            "Chinese Accent / 中国口音",
            "Canadian Accent / 加拿大口音",
            "Indian Accent / 印度口音",
            "Korean Accent / 韩国口音",
            "Portuguese Accent / 葡萄牙口音",
            "Russian Accent / 俄罗斯口音",
            "Japanese Accent / 日本口音",
        ],
    ),
    (
        "Chinese Dialect",
        &[
            "Henan Dialect / 河南话",
            "Shaanxi Dialect / 陕西话",
            "Sichuan Dialect / 四川话",
            "Guizhou Dialect / 贵州话",
            "Yunnan Dialect / 云南话",
            "Guilin Dialect / 桂林话",
            "Jinan Dialect / 济南话",
            "Shijiazhuang Dialect / 石家庄话",
            "Gansu Dialect / 甘肃话",
            "Ningxia Dialect / 宁夏话",
            "Qingdao Dialect / 青岛话",
            "Northeast Dialect / 东北话",
        ],
    ),
];

/// Normalizes a demo base URL: trims whitespace and trailing slashes, and
/// falls back to the default local address when blank. A pasted public
/// `--share` link (https://….gradio.live) is kept as-is.
pub fn omni_base_url(base_url: &str) -> String {
    let trimmed = base_url.trim().trim_end_matches('/');
    if trimmed.is_empty() {
        OMNIVOICE_DEFAULT_URL.to_string()
    } else {
        trimmed.to_string()
    }
}

/// `GET {base}/gradio_api/info` — component/dependency metadata.
pub fn omni_info_url(base_url: &str) -> String {
    format!("{}/gradio_api/info", omni_base_url(base_url))
}

/// `POST {base}/gradio_api/queue/join` — enqueue a generation job.
pub fn omni_queue_join_url(base_url: &str) -> String {
    format!("{}/gradio_api/queue/join", omni_base_url(base_url))
}

/// `GET {base}/gradio_api/queue/data?session_hash=…` — SSE result stream.
pub fn omni_queue_data_url(base_url: &str, session_hash: &str) -> String {
    format!(
        "{}/gradio_api/queue/data?session_hash={}",
        omni_base_url(base_url),
        session_hash.trim()
    )
}

/// Builds the Voice Design queue payload `data` array in the exact input
/// order of the demo's `_design_fn` click handler:
/// `[text, lang, ns, gs, dn, sp, du, pp, po, *category_dropdowns]`.
/// `attrs` holds one selected value per `OMNIVOICE_DESIGN_CATEGORIES` entry
/// (missing/blank entries become "Auto"). Duration is `null` when unset,
/// matching the demo's empty Number field.
pub fn build_omni_design_data(
    text: &str,
    language: &str,
    settings: &OmniVoiceSettings,
    attrs: &[&str],
) -> Vec<Json> {
    let s = settings.clamped();
    let lang = language.trim();
    let mut data = vec![
        Json::String(text.trim().to_string()),
        Json::String(if lang.is_empty() { "Auto".to_string() } else { lang.to_string() }),
        Json::number(s.num_step),
        Json::number(s.guidance_scale),
        Json::Bool(s.denoise),
        Json::number(s.speed),
        if s.duration > 0.0 {
            Json::number(s.duration)
        } else {
            Json::Null
        },
        Json::Bool(s.preprocess_prompt),
        Json::Bool(s.postprocess_output),
    ];
    for (i, _) in OMNIVOICE_DESIGN_CATEGORIES.iter().enumerate() {
        let v = attrs.get(i).map(|x| x.trim()).unwrap_or("");
        data.push(Json::String(if v.is_empty() {
            "Auto".to_string()
        } else {
            v.to_string()
        }));
    }
    data
}

/// Builds the `POST /gradio_api/queue/join` request body.
pub fn build_omni_join_body(fn_index: usize, data: Vec<Json>, session_hash: &str) -> Json {
    Json::obj([
        ("data", Json::Array(data)),
        ("fn_index", Json::number(fn_index as f64)),
        ("session_hash", Json::String(session_hash.trim().to_string())),
    ])
}

/// A dependency (event handler) discovered in `GET /gradio_api/info`.
#[derive(Debug, Clone, PartialEq)]
pub struct OmniEndpoint {
    /// Index into the info `dependencies` array — the `fn_index` the queue
    /// API expects.
    pub fn_index: usize,
    /// Number of inputs the handler takes.
    pub input_count: usize,
    /// Input component labels (from `parameters[].label`), lowercased.
    pub labels: Vec<String>,
}

/// Parses `GET /gradio_api/info` and lists every dependency with its input
/// labels, so the caller can find the Voice Design handler at runtime
/// instead of hard-coding an index that changes between demo versions.
pub fn parse_omni_info(raw: &str) -> Vec<OmniEndpoint> {
    let Ok(parsed) = Json::parse(raw) else {
        return Vec::new();
    };
    let Some(deps) = parsed.get("dependencies").and_then(Json::as_array) else {
        return Vec::new();
    };
    let mut out = Vec::new();
    for (i, dep) in deps.iter().enumerate() {
        let mut labels = Vec::new();
        if let Some(params) = dep.get("parameters").and_then(Json::as_array) {
            for p in params {
                if let Some(label) = p.get("label").and_then(Json::as_str) {
                    labels.push(label.to_ascii_lowercase());
                }
            }
        }
        let input_count = dep
            .get("inputs")
            .and_then(Json::as_array)
            .map(|a| a.len())
            .unwrap_or(labels.len());
        out.push(OmniEndpoint {
            fn_index: i,
            input_count,
            labels,
        });
    }
    out
}

/// Finds the Voice Design dependency: it takes the 9 base inputs
/// (text, language, 7 generation settings) plus one dropdown per attribute
/// category, and has no reference-audio/file input (that would be Voice
/// Clone). Falls back to any endpoint with >= 9 inputs and a text input when
/// the category count differs between demo versions.
pub fn find_omni_design_endpoint(endpoints: &[OmniEndpoint]) -> Option<usize> {
    let has_label = |e: &OmniEndpoint, needle: &str| e.labels.iter().any(|l| l.contains(needle));
    let expected = 9 + OMNIVOICE_DESIGN_CATEGORIES.len();
    endpoints
        .iter()
        .find(|e| {
            e.input_count == expected
                && has_label(e, "text to synthesize")
                && !has_label(e, "reference audio")
        })
        .map(|e| e.fn_index)
        .or_else(|| {
            endpoints
                .iter()
                .find(|e| {
                    e.input_count >= 9
                        && has_label(e, "text to synthesize")
                        && !has_label(e, "reference audio")
                })
                .map(|e| e.fn_index)
        })
}

/// Extracts the `event_id` from a queue/join response body.
pub fn parse_omni_event_id(raw: &str) -> Option<String> {
    let parsed = Json::parse(raw).ok()?;
    let id = parsed.get("event_id")?.as_str()?.trim();
    if id.is_empty() {
        None
    } else {
        Some(id.to_string())
    }
}

/// Finds the generated audio file URL in a completed queue result. Gradio
/// serializes file outputs as objects with `url` (preferred) or `path`
/// (relative to the server root, served at `{base}/file=<path>`). The demo
/// returns `(audio, status)`, so the audio is the first file object found.
pub fn find_omni_audio_url(data: &Json, base_url: &str) -> Option<String> {
    fn search(v: &Json, base: &str) -> Option<String> {
        match v {
            Json::Object(_) => {
                if let Some(url) = v.get("url").and_then(Json::as_str) {
                    let url = url.trim();
                    if !url.is_empty() {
                        return Some(url.to_string());
                    }
                }
                if let Some(path) = v.get("path").and_then(Json::as_str) {
                    let path = path.trim();
                    if !path.is_empty() {
                        return Some(format!("{}/file={}", base, path));
                    }
                }
                if let Some(entries) = v.as_array() {
                    let _ = entries;
                }
                None
            }
            Json::Array(items) => {
                for item in items {
                    if let Some(found) = search(item, base) {
                        return Some(found);
                    }
                }
                None
            }
            _ => None,
        }
    }
    search(data, &omni_base_url(base_url))
}

/// Parses the SSE stream from `GET /gradio_api/queue/data` and returns the
/// audio file URL from the `complete` event, plus the demo's status text
/// (second output) when present. Returns `None` while still processing;
/// a failed job surfaces as `Err(status_text)`.
pub fn parse_omni_queue_stream(raw: &str, base_url: &str) -> Result<Option<(String, String)>, String> {
    let mut last_status = String::new();
    for line in raw.lines() {
        let Some(payload) = line.strip_prefix("data:") else {
            continue;
        };
        let payload = payload.trim();
        if payload.is_empty() {
            continue;
        }
        let Ok(event) = Json::parse(payload) else {
            continue;
        };
        let kind = event.get("msg").and_then(Json::as_str).unwrap_or("");
        let output = event.get("output");
        let status_text = output
            .and_then(|o| o.get("data"))
            .and_then(Json::as_array)
            .and_then(|items| items.get(1))
            .and_then(Json::as_str)
            .unwrap_or("")
            .to_string();
        if !status_text.is_empty() {
            last_status = status_text;
        }
        if kind == "complete" {
            if let Some(data) = output.and_then(|o| o.get("data")) {
                if let Some(url) = find_omni_audio_url(data, base_url) {
                    return Ok(Some((url, last_status)));
                }
            }
            return Err(if last_status.is_empty() {
                "OmniVoice finished without audio. Check the demo window for details.".to_string()
            } else {
                last_status
            });
        }
        if kind == "error" {
            return Err(if last_status.is_empty() {
                "OmniVoice demo reported an error. Check the demo window for details.".to_string()
            } else {
                last_status
            });
        }
    }
    Ok(None)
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
    #[test]
    fn omni_warning_and_setup_commands_are_exact() {
        assert_eq!(OMNIVOICE_WARNING, "It's danger for your CPU / GPU");
        assert_eq!(OMNIVOICE_INSTALL_CMD, "pip install omnivoice");
        assert_eq!(OMNIVOICE_LAUNCH_CMD, "omnivoice-demo --share");
        assert!(OMNIVOICE_DEFAULT_URL.ends_with(":7860"));
    }

    #[test]
    fn omni_base_url_fallback_and_trim() {
        assert_eq!(omni_base_url(""), OMNIVOICE_DEFAULT_URL);
        assert_eq!(omni_base_url("  http://127.0.0.1:8001/  "), "http://127.0.0.1:8001");
        assert_eq!(
            omni_info_url("https://abc.gradio.live/"),
            "https://abc.gradio.live/gradio_api/info"
        );
        assert_eq!(
            omni_queue_data_url("http://127.0.0.1:7860", "sess1"),
            "http://127.0.0.1:7860/gradio_api/queue/data?session_hash=sess1"
        );
    }

    #[test]
    fn omni_settings_clamp_to_demo_ranges() {
        let s = OmniVoiceSettings {
            num_step: 999.0,
            guidance_scale: -2.0,
            denoise: false,
            speed: 3.0,
            duration: -5.0,
            preprocess_prompt: false,
            postprocess_output: true,
        }
        .clamped();
        assert_eq!(s.num_step, 64.0);
        assert_eq!(s.guidance_scale, 0.0);
        assert_eq!(s.speed, 1.5);
        assert_eq!(s.duration, 0.0);
        assert!(!s.denoise && !s.preprocess_prompt && s.postprocess_output);
        let d = OmniVoiceSettings::default().clamped();
        assert_eq!((d.num_step, d.guidance_scale, d.speed), (32.0, 2.0, 1.0));
    }

    #[test]
    fn omni_design_data_order_matches_demo_inputs() {
        let attrs = ["Female / 女", "", "High Pitch / 高音调"];
        let data = build_omni_design_data(
            "  Hello, traveler.  ",
            "",
            &OmniVoiceSettings::default(),
            &attrs,
        );
        assert_eq!(data.len(), 9 + OMNIVOICE_DESIGN_CATEGORIES.len());
        assert_eq!(data[0].as_str(), Some("Hello, traveler."));
        assert_eq!(data[1].as_str(), Some("Auto"));
        assert_eq!(data[2].as_f64(), Some(32.0)); // num_step
        assert_eq!(data[3].as_f64(), Some(2.0)); // guidance
        assert_eq!(data[4].as_bool(), Some(true)); // denoise
        assert_eq!(data[5].as_f64(), Some(1.0)); // speed
        assert!(matches!(data[6], Json::Null)); // duration unset
        assert_eq!(data[7].as_bool(), Some(true)); // preprocess
        assert_eq!(data[8].as_bool(), Some(true)); // postprocess
        assert_eq!(data[9].as_str(), Some("Female / 女")); // Gender
        assert_eq!(data[10].as_str(), Some("Auto")); // Age blank -> Auto
        assert_eq!(data[11].as_str(), Some("High Pitch / 高音调")); // Pitch
        for extra in &data[12..] {
            assert_eq!(extra.as_str(), Some("Auto"));
        }
        let body = build_omni_join_body(1, data, " sess9 ");
        assert_eq!(body.get("fn_index").and_then(Json::as_f64), Some(1.0));
        assert_eq!(body.get("session_hash").and_then(Json::as_str), Some("sess9"));
    }

    #[test]
    fn omni_info_finds_design_endpoint_not_clone() {
        let raw = r#"{"dependencies":[
          {"inputs":[0,1,2,3,4,5,6,7,8,9,10,11],"outputs":[12,13],"parameters":[
            {"label":"Text to Synthesize"},{"label":"Language"},
            {"label":"Reference Audio"},{"label":"Reference Text"},
            {"label":"Instruct"},{"label":"Inference Steps"},
            {"label":"Guidance Scale"},{"label":"Denoise"},{"label":"Speed"},
            {"label":"Duration"},{"label":"Preprocess Prompt"},
            {"label":"Postprocess Output"}]},
          {"inputs":[0,1,2,3,4,5,6,7,8,9,10,11,12,13,14],"outputs":[15,16],"parameters":[
            {"label":"Text to Synthesize"},{"label":"Language"},
            {"label":"Inference Steps"},{"label":"Guidance Scale"},
            {"label":"Denoise"},{"label":"Speed"},{"label":"Duration"},
            {"label":"Preprocess Prompt"},{"label":"Postprocess Output"},
            {"label":"Gender"},{"label":"Age"},{"label":"Pitch"},
            {"label":"Style"},{"label":"English Accent"},
            {"label":"Chinese Dialect"}]}
        ]}"#;
        let endpoints = parse_omni_info(raw);
        assert_eq!(endpoints.len(), 2);
        assert_eq!(find_omni_design_endpoint(&endpoints), Some(1));
        assert!(parse_omni_info("not json").is_empty());
        assert!(parse_omni_info("{}").is_empty());
    }

    #[test]
    fn omni_queue_stream_extracts_audio_url() {
        let raw = concat!(
            "event: message\ndata: {\"msg\":\"send_hash\",\"session_hash\":\"s1\"}\n\n",
            "event: message\ndata: {\"msg\":\"estimation\",\"rank\":0}\n\n",
            "event: message\ndata: {\"msg\":\"process_starts\"}\n\n",
            "event: message\ndata: {\"msg\":\"complete\",\"output\":{\"data\":[",
            "{\"path\":\"/tmp/gradio/out.wav\",\"url\":\"http://127.0.0.1:7860/file=/tmp/gradio/out.wav\"},\"Done.\"]}}\n\n"
        );
        let got = parse_omni_queue_stream(raw, "http://127.0.0.1:7860/")
            .expect("stream parses")
            .expect("complete event present");
        assert_eq!(got.0, "http://127.0.0.1:7860/file=/tmp/gradio/out.wav");
        assert_eq!(got.1, "Done.");
        // Still processing -> None; path-only file objects get a /file= URL.
        assert!(parse_omni_queue_stream("data: {\"msg\":\"estimation\"}\n", "http://x:7860")
            .unwrap()
            .is_none());
        let path_only = "data: {\"msg\":\"complete\",\"output\":{\"data\":[{\"path\":\"/tmp/a.wav\"},\"Done.\"]}}\n";
        let got2 = parse_omni_queue_stream(path_only, "http://127.0.0.1:7860")
            .unwrap()
            .unwrap();
        assert_eq!(got2.0, "http://127.0.0.1:7860/file=/tmp/a.wav");
        // Failed job surfaces the demo status text.
        let failed = "data: {\"msg\":\"complete\",\"output\":{\"data\":[null,\"Error: boom\"]}}\n";
        assert_eq!(
            parse_omni_queue_stream(failed, "http://127.0.0.1:7860"),
            Err("Error: boom".to_string())
        );
        assert_eq!(parse_omni_event_id(r#"{"event_id":"abc123"}"#).as_deref(), Some("abc123"));
        assert!(parse_omni_event_id("{}").is_none());
    }

}
