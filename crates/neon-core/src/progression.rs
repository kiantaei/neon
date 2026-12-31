//! Achievements, Profiles & Save Slots model (`neon.progression.v1`).
//!
//! Player profiles with multiple save slots (with thumbnail scene refs),
//! achievements unlocked from TriggerGraph flags / quest tracker state, and
//! unlock popups. Save data itself lives in the slot files the game writes;
//! this module is the schema: what a slot contains, which achievements exist,
//! and how the runtime decides an unlock.

use crate::dialogue::eval_compare;
use crate::Json;
use std::collections::{HashMap, HashSet};

#[derive(Debug, Clone)]
pub struct Achievement {
    pub id: String,
    pub title: String,
    pub description: String,
    pub icon: String,
    /// CSS color for the popup accent.
    pub color: String,
    /// TriggerGraph flag watched for the unlock.
    pub flag: String,
    pub op: String,
    pub value: String,
    /// Optional quest id (tracker) that must be active/complete.
    pub quest: String,
    pub reward_xp: f64,
    pub sound: String,
    /// Hidden until unlocked (spoiler-safe list).
    pub secret: bool,
}

#[derive(Debug, Clone)]
pub struct SaveSlot {
    pub id: String,
    pub label: String,
    /// Scene the save belongs to (thumbnail source).
    pub scene: String,
    /// Thumbnail image path (empty = auto-capture from scene).
    pub thumbnail: String,
    /// ISO-ish timestamp text written by the game (empty = new slot).
    pub saved_at: String,
    pub playtime_seconds: f64,
    pub player_level: f64,
    /// Extra slot metadata (location name, gold, quest progress...).
    pub notes: String,
}

#[derive(Debug, Clone)]
pub struct Profile {
    pub id: String,
    pub name: String,
    pub slots: Vec<SaveSlot>,
    pub active_slot: String,
}

#[derive(Debug, Clone)]
pub struct ProgressionConfig {
    pub id: String,
    pub achievements: Vec<Achievement>,
    pub profiles: Vec<Profile>,
    /// Popup styling.
    pub popup_enabled: bool,
    pub popup_color: String,
    pub popup_seconds: f64,
    pub popup_sound: String,
    pub show_secret_hints: bool,
    pub max_slots_per_profile: f64,
    /// File pattern (relative to project) the game writes slot saves to.
    pub save_dir: String,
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

impl Achievement {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("title", self.title.clone().into()),
            ("description", self.description.clone().into()),
            ("icon", self.icon.clone().into()),
            ("color", self.color.clone().into()),
            ("flag", self.flag.clone().into()),
            ("op", self.op.clone().into()),
            ("value", self.value.clone().into()),
            ("quest", self.quest.clone().into()),
            ("reward_xp", self.reward_xp.into()),
            ("sound", self.sound.clone().into()),
            ("secret", self.secret.into()),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            id: s(v, "id"),
            title: s(v, "title"),
            description: s(v, "description"),
            icon: s(v, "icon"),
            color: s(v, "color"),
            flag: s(v, "flag"),
            op: { let o = s(v, "op"); if o.is_empty() { "==".into() } else { o } },
            value: s(v, "value"),
            quest: s(v, "quest"),
            reward_xp: n(v, "reward_xp", 0.0),
            sound: s(v, "sound"),
            secret: v.get("secret").and_then(Json::as_bool).unwrap_or(false),
        }
    }
    /// True when the watched flag (and optional quest gate) is satisfied.
    pub fn is_unlocked(&self, flags: &HashMap<String, String>, active_quests: &HashSet<String>) -> bool {
        if !self.quest.is_empty() && !active_quests.contains(&self.quest) {
            return false;
        }
        if self.flag.is_empty() {
            return !self.quest.is_empty();
        }
        let cur = flags.get(&self.flag).map(|x| x.as_str()).unwrap_or("");
        eval_compare(cur, &self.op, &self.value)
    }
}
impl SaveSlot {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("label", self.label.clone().into()),
            ("scene", self.scene.clone().into()),
            ("thumbnail", self.thumbnail.clone().into()),
            ("saved_at", self.saved_at.clone().into()),
            ("playtime_seconds", self.playtime_seconds.into()),
            ("player_level", self.player_level.into()),
            ("notes", self.notes.clone().into()),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            id: s(v, "id"),
            label: s(v, "label"),
            scene: s(v, "scene"),
            thumbnail: s(v, "thumbnail"),
            saved_at: s(v, "saved_at"),
            playtime_seconds: n(v, "playtime_seconds", 0.0),
            player_level: n(v, "player_level", 1.0),
            notes: s(v, "notes"),
        }
    }
    pub fn is_empty(&self) -> bool {
        self.saved_at.is_empty()
    }
}
impl Profile {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("name", self.name.clone().into()),
            ("active_slot", self.active_slot.clone().into()),
            ("slots", Json::Array(self.slots.iter().map(SaveSlot::to_json).collect())),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            id: s(v, "id"),
            name: s(v, "name"),
            active_slot: s(v, "active_slot"),
            slots: arr(v, "slots").iter().map(SaveSlot::from_json).collect(),
        }
    }
}

impl Default for ProgressionConfig {
    fn default() -> Self {
        Self {
            id: "progression".to_string(),
            achievements: Vec::new(),
            profiles: Vec::new(),
            popup_enabled: true,
            popup_color: "#ffd166".to_string(),
            popup_seconds: 4.0,
            popup_sound: "assets/sounds/achievement.wav".into(),
            show_secret_hints: false,
            max_slots_per_profile: 6.0,
            save_dir: "saves".to_string(),
        }
    }
}
impl ProgressionConfig {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.progression.v1".into()),
            ("id", self.id.clone().into()),
            ("achievements", Json::Array(self.achievements.iter().map(Achievement::to_json).collect())),
            ("profiles", Json::Array(self.profiles.iter().map(Profile::to_json).collect())),
            ("popup_enabled", self.popup_enabled.into()),
            ("popup_color", self.popup_color.clone().into()),
            ("popup_seconds", self.popup_seconds.into()),
            ("popup_sound", self.popup_sound.clone().into()),
            ("show_secret_hints", self.show_secret_hints.into()),
            ("max_slots_per_profile", self.max_slots_per_profile.into()),
            ("save_dir", self.save_dir.clone().into()),
        ])
    }
    pub fn from_json(val: &Json) -> Result<Self, String> {
        let mut c = Self::default();
        let id = s(val, "id");
        if !id.is_empty() { c.id = id; }
        c.achievements = arr(val, "achievements").iter().map(Achievement::from_json).collect();
        c.profiles = arr(val, "profiles").iter().map(Profile::from_json).collect();
        c.popup_enabled = val.get("popup_enabled").and_then(Json::as_bool).unwrap_or(true);
        let pc = s(val, "popup_color");
        if !pc.is_empty() { c.popup_color = pc; }
        c.popup_seconds = n(val, "popup_seconds", 4.0);
        let ps = s(val, "popup_sound");
        if !ps.is_empty() { c.popup_sound = ps; }
        c.show_secret_hints = val.get("show_secret_hints").and_then(Json::as_bool).unwrap_or(false);
        c.max_slots_per_profile = n(val, "max_slots_per_profile", 6.0);
        let sd = s(val, "save_dir");
        if !sd.is_empty() { c.save_dir = sd; }
        Ok(c)
    }
    pub fn achievement(&self, id: &str) -> Option<&Achievement> {
        self.achievements.iter().find(|a| a.id == id)
    }
    pub fn profile(&self, id: &str) -> Option<&Profile> {
        self.profiles.iter().find(|p| p.id == id)
    }
    pub fn validate(&self) -> Vec<String> {
        let mut issues = Vec::new();
        let mut seen = std::collections::HashSet::new();
        for a in &self.achievements {
            if a.id.is_empty() {
                issues.push("error: achievement without an id".to_string());
            } else if !seen.insert(a.id.as_str()) {
                issues.push(format!("error: duplicate achievement id '{}'", a.id));
            }
            if a.flag.is_empty() && a.quest.is_empty() {
                issues.push(format!("warning: achievement '{}' watches nothing", a.id));
            }
        }
        for p in &self.profiles {
            if (p.slots.len() as f64) > self.max_slots_per_profile && self.max_slots_per_profile > 0.0 {
                issues.push(format!(
                    "warning: profile '{}' has more slots than the {} limit",
                    p.id, self.max_slots_per_profile
                ));
            }
        }
        issues
    }
    /// Evaluates every achievement against current flags + active quests.
    /// Returns unlock list, popup payloads (for newly unlocked ids passed in),
    /// and progress counts. Secret achievements are masked unless unlocked.
    pub fn evaluate(&self, flags: &HashMap<String, String>, active_quests: &HashSet<String>, already: &HashSet<String>) -> Json {
        let mut unlocked: Vec<Json> = Vec::new();
        let mut newly: Vec<Json> = Vec::new();
        let mut total_xp = 0.0;
        for a in &self.achievements {
            let is = a.is_unlocked(flags, active_quests);
            if is {
                total_xp += a.reward_xp;
                unlocked.push(Json::obj([
                    ("id", a.id.clone().into()),
                    ("title", a.title.clone().into()),
                    ("icon", a.icon.clone().into()),
                    ("color", a.color.clone().into()),
                    ("reward_xp", a.reward_xp.into()),
                ]));
                if !already.contains(&a.id) {
                    newly.push(Json::obj([
                        ("id", a.id.clone().into()),
                        ("title", a.title.clone().into()),
                        ("description", a.description.clone().into()),
                        ("icon", a.icon.clone().into()),
                        ("color", if a.color.is_empty() { self.popup_color.clone() } else { a.color.clone() }.into()),
                        ("reward_xp", a.reward_xp.into()),
                        ("sound", a.sound.clone().into()),
                        ("popup_seconds", self.popup_seconds.into()),
                        ("popup_sound", self.popup_sound.clone().into()),
                    ]));
                }
            }
        }
        Json::obj([
            ("unlocked", Json::Array(unlocked.clone())),
            ("unlocked_count", (unlocked.len() as f64).into()),
            ("total", (self.achievements.len() as f64).into()),
            ("total_xp", total_xp.into()),
            ("newly_unlocked", Json::Array(newly)),
            ("popup_enabled", self.popup_enabled.into()),
        ])
    }
    /// Slot browser payload for one profile (thumbnail cards for the IDE/game UI).
    pub fn slot_browser(&self, profile_id: &str) -> Json {
        let Some(p) = self.profile(profile_id) else {
            return Json::obj([("error", format!("unknown profile '{profile_id}'").into())]);
        };
        Json::obj([
            ("profile", p.id.clone().into()),
            ("name", p.name.clone().into()),
            ("active_slot", p.active_slot.clone().into()),
            ("max_slots", self.max_slots_per_profile.into()),
            ("save_dir", self.save_dir.clone().into()),
            ("slots", Json::Array(p.slots.iter().map(|sl| Json::obj([
                ("id", sl.id.clone().into()),
                ("label", sl.label.clone().into()),
                ("scene", sl.scene.clone().into()),
                ("thumbnail", sl.thumbnail.clone().into()),
                ("saved_at", sl.saved_at.clone().into()),
                ("empty", sl.is_empty().into()),
                ("playtime_seconds", sl.playtime_seconds.into()),
                ("player_level", sl.player_level.into()),
                ("notes", sl.notes.clone().into()),
                ("active", (sl.id == p.active_slot).into()),
            ])).collect())),
        ])
    }
    pub fn preset(name: &str) -> Self {
        let mut c = Self::default();
        let ach = |id: &str, title: &str, desc: &str, icon: &str, flag: &str, op: &str, val: &str, xp: f64, secret: bool| Achievement {
            id: id.into(),
            title: title.into(),
            description: desc.into(),
            icon: icon.into(),
            color: String::new(),
            flag: flag.into(),
            op: op.into(),
            value: val.into(),
            quest: String::new(),
            reward_xp: xp,
            sound: String::new(),
            secret,
        };
        c.achievements = vec![
            ach("first_steps", "First Steps", "Accept your first quest.", "👣", "quest_rat_cellar", ">=", "active", 50.0, false),
            ach("rat_slayer", "Rat Slayer", "Clear the Rat Cellar.", "🐀", "quest_rat_cellar", "==", "complete", 150.0, false),
            ach("rich", "Getting Rich", "Hold 500 gold.", "💰", "gold", ">=", "500", 100.0, false),
            ach("boss_down", "Boss Down", "Defeat the Rat King.", "👑", "boss_phase_3", "==", "true", 300.0, false),
            ach("breaker", "Smash!", "Break 10 props.", "💥", "props_broken", ">=", "10", 75.0, false),
            ach("secret_hero", "???", "A hidden achievement.", "❓", "used_health_potion", "==", "true", 250.0, true),
        ];
        let slot = |id: &str, label: &str, scene: &str, saved: &str, mins: f64, lvl: f64, notes: &str| SaveSlot {
            id: id.into(),
            label: label.into(),
            scene: scene.into(),
            thumbnail: String::new(),
            saved_at: saved.into(),
            playtime_seconds: mins * 60.0,
            player_level: lvl,
            notes: notes.into(),
        };
        c.profiles = vec![Profile {
            id: "hero".into(),
            name: "Hero".into(),
            active_slot: "slot_1".into(),
            slots: vec![
                slot("slot_1", "New Game", "assets/level.scene.json", "2026-01-01 12:00", 0.0, 1.0, "The beginning."),
                slot("slot_2", "— Empty Slot —", "assets/level.scene.json", "", 0.0, 1.0, ""),
                slot("slot_3", "— Empty Slot —", "assets/level.scene.json", "", 0.0, 1.0, ""),
            ],
        }];
        let _ = name;
        c
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn preset_roundtrips() {
        let c = ProgressionConfig::preset("default");
        let j = c.to_json();
        let back = ProgressionConfig::from_json(&j).unwrap();
        assert_eq!(back.achievements.len(), 6);
        assert_eq!(back.profiles.len(), 1);
        assert_eq!(j.get("format").and_then(Json::as_str), Some("neon.progression.v1"));
        assert!(back.validate().iter().all(|i| !i.starts_with("error:")));
    }
    #[test]
    fn evaluate_unlocks_from_flags_and_quests() {
        let c = ProgressionConfig::preset("default");
        let mut flags = HashMap::new();
        flags.insert("quest_rat_cellar".into(), "complete".into());
        flags.insert("gold".into(), "750".into());
        let quests: HashSet<String> = ["quest_rat_cellar".into()].into_iter().collect();
        let out = c.evaluate(&flags, &quests, &HashSet::new());
        assert_eq!(out.get("unlocked_count").and_then(Json::as_f64), Some(3.0)); // first_steps, rat_slayer, rich
        assert_eq!(out.get("newly_unlocked").and_then(Json::as_array).unwrap().len(), 3);
        assert_eq!(out.get("total_xp").and_then(Json::as_f64), Some(300.0));
        // Already-unlocked ids produce no new popups.
        let already: HashSet<String> = ["first_steps".into()].into_iter().collect();
        let out2 = c.evaluate(&flags, &quests, &already);
        assert_eq!(out2.get("newly_unlocked").and_then(Json::as_array).unwrap().len(), 2);
    }
    #[test]
    fn slot_browser_lists_thumbnails() {
        let c = ProgressionConfig::preset("default");
        let b = c.slot_browser("hero");
        let slots = b.get("slots").and_then(Json::as_array).unwrap();
        assert_eq!(slots.len(), 3);
        assert_eq!(slots[0].get("empty").and_then(Json::as_bool), Some(false));
        assert_eq!(slots[1].get("empty").and_then(Json::as_bool), Some(true));
        assert_eq!(slots[0].get("active").and_then(Json::as_bool), Some(true));
    }
}
