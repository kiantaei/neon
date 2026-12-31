//! Subtitles & Language System model (`neon.lang.v1`).
//!
//! Every dialogue line and cutscene line can carry a subtitle key; language
//! packs (`assets/lang/<code>.json`) map keys to translated text. Switching
//! language at runtime re-renders all game text with zero code changes.
//! Subtitle styling (font size/color/background/position) lives here too, so
//! accessibility preferences travel with the game.
use crate::Json;
use std::collections::HashMap;

#[derive(Debug, Clone)]
pub struct SubtitleStyle {
    pub font_size: f32,
    pub color: String,
    pub background: String,
    /// `bottom` | `top` | `center`
    pub position: String,
    /// Background opacity 0..1.
    pub background_alpha: f32,
    pub bold: bool,
}
impl Default for SubtitleStyle {
    fn default() -> Self {
        Self {
            font_size: 20.0,
            color: "#ffffff".to_string(),
            background: "#000000".to_string(),
            position: "bottom".to_string(),
            background_alpha: 0.65,
            bold: true,
        }
    }
}
impl SubtitleStyle {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("font_size", (self.font_size as f64).into()),
            ("color", self.color.clone().into()),
            ("background", self.background.clone().into()),
            ("position", self.position.clone().into()),
            ("background_alpha", (self.background_alpha as f64).into()),
            ("bold", self.bold.into()),
        ])
    }
    pub fn from_json(val: Option<&Json>) -> Self {
        let get = |k: &str| val.and_then(|v| v.get(k)).and_then(Json::as_str).unwrap_or("").to_string();
        let mut s = Self::default();
        if let Some(v) = val {
            s.font_size = v.get("font_size").and_then(Json::as_f64).unwrap_or(s.font_size as f64) as f32;
            let c = get("color");
            if !c.is_empty() { s.color = c; }
            let b = get("background");
            if !b.is_empty() { s.background = b; }
            let p = get("position");
            if !p.is_empty() { s.position = p; }
            s.background_alpha = v.get("background_alpha").and_then(Json::as_f64).unwrap_or(s.background_alpha as f64) as f32;
            s.bold = v.get("bold").and_then(Json::as_bool).unwrap_or(true);
        }
        s
    }
}

#[derive(Debug, Clone)]
pub struct LanguagePack {
    /// Language code, e.g. `en`, `fa`, `ar`, `de`.
    pub code: String,
    pub name: String,
    /// Native display name, e.g. `فارسی`.
    pub native_name: String,
    /// Right-to-left rendering.
    pub rtl: bool,
    /// subtitle key -> translated text.
    pub strings: HashMap<String, String>,
}
impl LanguagePack {
    pub fn to_json(&self) -> Json {
        let mut strings = Json::object();
        let mut keys: Vec<&String> = self.strings.keys().collect();
        keys.sort();
        for k in keys {
            strings.set(k, self.strings[k].clone().into());
        }
        Json::obj([
            ("format", "neon.lang.v1".into()),
            ("code", self.code.clone().into()),
            ("name", self.name.clone().into()),
            ("native_name", self.native_name.clone().into()),
            ("rtl", self.rtl.into()),
            ("strings", strings),
        ])
    }
    pub fn from_json(val: &Json) -> Result<Self, String> {
        let get = |k: &str| val.get(k).and_then(Json::as_str).unwrap_or("").to_string();
        let mut strings = HashMap::new();
        if let Some(obj) = val.get("strings").and_then(Json::as_object) {
            for (k, v) in obj {
                strings.insert(k.clone(), v.as_str().unwrap_or("").to_string());
            }
        }
        Ok(Self {
            code: get("code"),
            name: get("name"),
            native_name: get("native_name"),
            rtl: val.get("rtl").and_then(Json::as_bool).unwrap_or(false),
            strings,
        })
    }
    pub fn get(&self, key: &str) -> Option<&str> {
        self.strings.get(key).map(|s| s.as_str())
    }
}

#[derive(Debug, Clone)]
pub struct LanguageSystem {
    /// Active language code.
    pub current: String,
    /// Fallback language code used when a key is missing.
    pub fallback: String,
    pub subtitles_enabled: bool,
    pub style: SubtitleStyle,
    pub packs: Vec<LanguagePack>,
}
impl Default for LanguageSystem {
    fn default() -> Self {
        Self {
            current: "en".to_string(),
            fallback: "en".to_string(),
            subtitles_enabled: true,
            style: SubtitleStyle::default(),
            packs: vec![LanguagePack {
                code: "en".to_string(),
                name: "English".to_string(),
                native_name: "English".to_string(),
                rtl: false,
                strings: HashMap::new(),
            }],
        }
    }
}
impl LanguageSystem {
    pub fn pack(&self, code: &str) -> Option<&LanguagePack> {
        self.packs.iter().find(|p| p.code == code)
    }
    pub fn pack_mut(&mut self, code: &str) -> Option<&mut LanguagePack> {
        self.packs.iter_mut().find(|p| p.code == code)
    }
    pub fn set_language(&mut self, code: &str) -> bool {
        if self.pack(code).is_some() {
            self.current = code.to_string();
            true
        } else {
            false
        }
    }
    /// Localized text for `key`: current pack -> fallback pack -> the key.
    pub fn text(&self, key: &str) -> String {
        if let Some(p) = self.pack(&self.current) {
            if let Some(s) = p.get(key) {
                if !s.is_empty() {
                    return s.to_string();
                }
            }
        }
        if self.fallback != self.current {
            if let Some(p) = self.pack(&self.fallback) {
                if let Some(s) = p.get(key) {
                    if !s.is_empty() {
                        return s.to_string();
                    }
                }
            }
        }
        key.to_string()
    }
    /// Subtitle payload for a spoken line: localized text + style + rtl flag.
    /// Returns None when subtitles are disabled.
    pub fn subtitle_for(&self, key: &str, fallback_text: &str) -> Option<Json> {
        if !self.subtitles_enabled {
            return None;
        }
        let localized = if key.trim().is_empty() {
            fallback_text.to_string()
        } else {
            let t = self.text(key);
            if t == key && !fallback_text.trim().is_empty() {
                fallback_text.to_string()
            } else {
                t
            }
        };
        let rtl = self.pack(&self.current).map(|p| p.rtl).unwrap_or(false);
        Some(Json::obj([
            ("text", localized.into()),
            ("key", key.to_string().into()),
            ("language", self.current.clone().into()),
            ("rtl", rtl.into()),
            ("style", self.style.to_json()),
        ]))
    }
    /// Keys present in the fallback pack but missing from `code` (translation gaps).
    pub fn missing_keys(&self, code: &str) -> Vec<String> {
        let mut missing = Vec::new();
        if let (Some(fb), Some(pack)) = (self.pack(&self.fallback), self.pack(code)) {
            for k in fb.strings.keys() {
                if !pack.strings.contains_key(k) || pack.strings[k].trim().is_empty() {
                    missing.push(k.clone());
                }
            }
        }
        missing.sort();
        missing
    }
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.lang.v1".into()),
            ("current", self.current.clone().into()),
            ("fallback", self.fallback.clone().into()),
            ("subtitles_enabled", self.subtitles_enabled.into()),
            ("style", self.style.to_json()),
            ("packs", Json::Array(self.packs.iter().map(|p| p.to_json()).collect())),
        ])
    }
    pub fn from_json(val: &Json) -> Result<Self, String> {
        let get = |k: &str| val.get(k).and_then(Json::as_str).unwrap_or("").to_string();
        let mut sys = Self::default();
        sys.current = {
            let v = get("current");
            if v.is_empty() { sys.current.clone() } else { v }
        };
        sys.fallback = {
            let v = get("fallback");
            if v.is_empty() { sys.fallback.clone() } else { v }
        };
        sys.subtitles_enabled = val.get("subtitles_enabled").and_then(Json::as_bool).unwrap_or(true);
        sys.style = SubtitleStyle::from_json(val.get("style"));
        if let Some(arr) = val.get("packs").and_then(Json::as_array) {
            let packs: Vec<LanguagePack> = arr.iter().filter_map(|p| LanguagePack::from_json(p).ok()).collect();
            if !packs.is_empty() {
                sys.packs = packs;
            }
        }
        Ok(sys)
    }
    pub fn validate(&self) -> Vec<String> {
        let mut issues = Vec::new();
        if self.pack(&self.current).is_none() {
            issues.push(format!("error: current language '{}' has no pack", self.current));
        }
        if self.pack(&self.fallback).is_none() {
            issues.push(format!("error: fallback language '{}' has no pack", self.fallback));
        }
        for p in &self.packs {
            if p.code.trim().is_empty() {
                issues.push("error: language pack with empty code".to_string());
            }
        }
        issues
    }
    pub fn has_errors(&self) -> bool {
        self.validate().iter().any(|i| i.starts_with("error:"))
    }

    /// Starter system: English + Persian packs with the intro lines translated,
    /// ready to extend with more languages in the IDE.
    pub fn preset() -> Self {
        let mut en = HashMap::new();
        en.insert("intro.line1".to_string(), "Every legend starts with a single step. Yours begins now.".to_string());
        en.insert("intro.title".to_string(), "NEON ADVENTURE".to_string());
        en.insert("ui.skip".to_string(), "Skip".to_string());
        en.insert("quest.rat_cellar.accepted".to_string(), "Clear the cellar".to_string());
        let mut fa = HashMap::new();
        fa.insert("intro.line1".to_string(), "هر افسانه‌ای با یک قدم شروع می‌شود. قدم شما همین حالا است.".to_string());
        fa.insert("intro.title".to_string(), "ماجراجویی نئون".to_string());
        fa.insert("ui.skip".to_string(), "رد کردن".to_string());
        fa.insert("quest.rat_cellar.accepted".to_string(), "زیرزمین را پاک کنید".to_string());
        Self {
            current: "en".to_string(),
            fallback: "en".to_string(),
            subtitles_enabled: true,
            style: SubtitleStyle::default(),
            packs: vec![
                LanguagePack {
                    code: "en".to_string(),
                    name: "English".to_string(),
                    native_name: "English".to_string(),
                    rtl: false,
                    strings: en,
                },
                LanguagePack {
                    code: "fa".to_string(),
                    name: "Persian".to_string(),
                    native_name: "فارسی".to_string(),
                    rtl: true,
                    strings: fa,
                },
            ],
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn language_switch_and_fallback_work() {
        let mut sys = LanguageSystem::preset();
        assert!(!sys.has_errors(), "{:?}", sys.validate());
        assert!(sys.text("intro.line1").contains("legend"));
        assert!(sys.set_language("fa"));
        assert!(sys.text("intro.line1").contains("افسانه"));
        // Missing key falls back to English, then to the key itself.
        sys.pack_mut("fa").unwrap().strings.remove("ui.skip");
        assert_eq!(sys.text("ui.skip"), "Skip");
        assert_eq!(sys.text("no.such.key"), "no.such.key");
        assert!(sys.missing_keys("fa").contains(&"ui.skip".to_string()));
        // Subtitle payload carries style + rtl.
        let sub = sys.subtitle_for("intro.line1", "").unwrap();
        assert_eq!(sub.get("rtl").and_then(Json::as_bool), Some(true));
        assert_eq!(sub.get("style").and_then(|s| s.get("font_size")).and_then(Json::as_f64), Some(20.0));
        sys.subtitles_enabled = false;
        assert!(sys.subtitle_for("intro.line1", "hi").is_none());
        // Round-trip.
        let parsed = LanguageSystem::from_json(&sys.to_json()).unwrap();
        assert_eq!(parsed.packs.len(), 2);
        assert_eq!(parsed.current, "fa");
    }
}
