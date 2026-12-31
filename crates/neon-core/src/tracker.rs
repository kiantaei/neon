//! Quest Tracker & Minimap model (`neon.tracker.v1`).
//!
//! Builds the on-screen quest list, compass strip and minimap from
//! TriggerGraph flags: each tracked quest watches a flag (e.g.
//! `quest_rat_cellar == active`), shows its current step title/objective, and
//! drops markers (quest-givers, goals, pickups) on the compass and minimap.
//! Fully customizable: colors, sizes, marker glyphs, compass/minimap toggles.
use crate::Json;

#[derive(Debug, Clone)]
pub struct TrackerMarker {
    pub id: String,
    /// `giver` | `goal` | `pickup` | `custom`
    pub kind: String,
    pub label: String,
    /// World position `[x, y, z]` (y ignored by compass/minimap).
    pub position: [f32; 3],
    /// Flag that must be set for the marker to show (empty = always).
    pub show_when_flag: String,
    /// Flag value compared with `==` (empty = `true`).
    pub show_when_value: String,
    pub color: String,
    /// Marker glyph/emoji, e.g. `!`, `★`, `◆`.
    pub glyph: String,
}
impl TrackerMarker {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("kind", self.kind.clone().into()),
            ("label", self.label.clone().into()),
            ("position", Json::Array(self.position.iter().map(|v| (*v as f64).into()).collect())),
            ("show_when_flag", self.show_when_flag.clone().into()),
            ("show_when_value", self.show_when_value.clone().into()),
            ("color", self.color.clone().into()),
            ("glyph", self.glyph.clone().into()),
        ])
    }
    pub fn from_json(val: &Json) -> Self {
        let get = |k: &str| val.get(k).and_then(Json::as_str).unwrap_or("").to_string();
        let mut pos = [0.0f32; 3];
        if let Some(a) = val.get("position").and_then(Json::as_array) {
            for (i, v) in a.iter().take(3).enumerate() {
                pos[i] = v.as_f64().unwrap_or(0.0) as f32;
            }
        }
        Self {
            id: get("id"),
            kind: {
                let k = get("kind");
                if k.is_empty() { "custom".to_string() } else { k }
            },
            label: get("label"),
            position: pos,
            show_when_flag: get("show_when_flag"),
            show_when_value: get("show_when_value"),
            color: get("color"),
            glyph: get("glyph"),
        }
    }
    pub fn is_visible(&self, flags: &std::collections::HashMap<String, String>) -> bool {
        if self.show_when_flag.trim().is_empty() {
            return true;
        }
        let cur = flags.get(&self.show_when_flag).cloned().unwrap_or_else(|| "false".to_string());
        let expect = if self.show_when_value.trim().is_empty() { "true" } else { self.show_when_value.as_str() };
        crate::dialogue::eval_compare(&cur, "==", expect)
    }
}

#[derive(Debug, Clone)]
pub struct TrackerQuest {
    pub id: String,
    pub title: String,
    /// Flag that marks this quest active (e.g. `quest_rat_cellar`).
    pub flag: String,
    /// Value that means "active" (default `active`; `true` also works for bool quests).
    pub active_value: String,
    /// Ordered steps: title + objective shown in the tracker.
    pub steps: Vec<TrackerStep>,
    pub color: String,
}
#[derive(Debug, Clone)]
pub struct TrackerStep {
    pub id: String,
    pub title: String,
    pub objective: String,
    /// Flag set when this step is current (empty = first step until flag changes).
    pub flag: String,
}
impl TrackerStep {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("title", self.title.clone().into()),
            ("objective", self.objective.clone().into()),
            ("flag", self.flag.clone().into()),
        ])
    }
    pub fn from_json(val: &Json) -> Self {
        let get = |k: &str| val.get(k).and_then(Json::as_str).unwrap_or("").to_string();
        Self { id: get("id"), title: get("title"), objective: get("objective"), flag: get("flag") }
    }
}
impl TrackerQuest {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("title", self.title.clone().into()),
            ("flag", self.flag.clone().into()),
            ("active_value", self.active_value.clone().into()),
            ("color", self.color.clone().into()),
            ("steps", Json::Array(self.steps.iter().map(TrackerStep::to_json).collect())),
        ])
    }
    pub fn from_json(val: &Json) -> Self {
        let get = |k: &str| val.get(k).and_then(Json::as_str).unwrap_or("").to_string();
        Self {
            id: get("id"),
            title: get("title"),
            flag: get("flag"),
            active_value: {
                let v = get("active_value");
                if v.is_empty() { "active".to_string() } else { v }
            },
            color: get("color"),
            steps: val
                .get("steps")
                .and_then(Json::as_array)
                .map(|a| a.iter().map(TrackerStep::from_json).collect())
                .unwrap_or_default(),
        }
    }
    pub fn is_active(&self, flags: &std::collections::HashMap<String, String>) -> bool {
        let cur = flags.get(&self.flag).cloned().unwrap_or_default();
        cur == self.active_value || (self.active_value == "active" && cur == "true")
    }
    /// Current step: the last step whose flag is `true`, else the first step.
    pub fn current_step(&self, flags: &std::collections::HashMap<String, String>) -> Option<&TrackerStep> {
        let mut current: Option<&TrackerStep> = self.steps.first();
        for step in &self.steps {
            if !step.flag.trim().is_empty() && flags.get(&step.flag).map(|s| s.as_str()) == Some("true") {
                current = Some(step);
            }
        }
        current
    }
}

#[derive(Debug, Clone)]
pub struct TrackerConfig {
    pub id: String,
    pub show_quest_list: bool,
    pub show_compass: bool,
    pub show_minimap: bool,
    /// Minimap world size in meters covered by the widget.
    pub minimap_range: f32,
    /// Minimap widget size in px.
    pub minimap_size: f32,
    /// Quest list max entries.
    pub max_quests: usize,
    pub quest_list_color: String,
    pub quest_list_font_size: f32,
    /// Compass width in px.
    pub compass_width: f32,
    pub quests: Vec<TrackerQuest>,
    pub markers: Vec<TrackerMarker>,
}
impl Default for TrackerConfig {
    fn default() -> Self {
        Self {
            id: "tracker".to_string(),
            show_quest_list: true,
            show_compass: true,
            show_minimap: true,
            minimap_range: 80.0,
            minimap_size: 168.0,
            max_quests: 5,
            quest_list_color: "#ffd166".to_string(),
            quest_list_font_size: 14.0,
            compass_width: 420.0,
            quests: Vec::new(),
            markers: Vec::new(),
        }
    }
}
impl TrackerConfig {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.tracker.v1".into()),
            ("id", self.id.clone().into()),
            ("show_quest_list", self.show_quest_list.into()),
            ("show_compass", self.show_compass.into()),
            ("show_minimap", self.show_minimap.into()),
            ("minimap_range", (self.minimap_range as f64).into()),
            ("minimap_size", (self.minimap_size as f64).into()),
            ("max_quests", (self.max_quests as f64).into()),
            ("quest_list_color", self.quest_list_color.clone().into()),
            ("quest_list_font_size", (self.quest_list_font_size as f64).into()),
            ("compass_width", (self.compass_width as f64).into()),
            ("quests", Json::Array(self.quests.iter().map(TrackerQuest::to_json).collect())),
            ("markers", Json::Array(self.markers.iter().map(TrackerMarker::to_json).collect())),
        ])
    }
    pub fn from_json(val: &Json) -> Result<Self, String> {
        let get = |k: &str| val.get(k).and_then(Json::as_str).unwrap_or("").to_string();
        let num = |k: &str, d: f64| val.get(k).and_then(Json::as_f64).unwrap_or(d) as f32;
        let b = |k: &str, d: bool| val.get(k).and_then(Json::as_bool).unwrap_or(d);
        Ok(Self {
            id: get("id"),
            show_quest_list: b("show_quest_list", true),
            show_compass: b("show_compass", true),
            show_minimap: b("show_minimap", true),
            minimap_range: num("minimap_range", 80.0),
            minimap_size: num("minimap_size", 168.0),
            max_quests: val.get("max_quests").and_then(Json::as_usize).unwrap_or(5),
            quest_list_color: get("quest_list_color"),
            quest_list_font_size: num("quest_list_font_size", 14.0),
            compass_width: num("compass_width", 420.0),
            quests: val
                .get("quests")
                .and_then(Json::as_array)
                .map(|a| a.iter().map(TrackerQuest::from_json).collect())
                .unwrap_or_default(),
            markers: val
                .get("markers")
                .and_then(Json::as_array)
                .map(|a| a.iter().map(TrackerMarker::from_json).collect())
                .unwrap_or_default(),
        })
    }
    pub fn validate(&self) -> Vec<String> {
        let mut issues = Vec::new();
        for q in &self.quests {
            if q.flag.trim().is_empty() {
                issues.push(format!("warning: quest '{}' watches no flag - it will never show", q.id));
            }
            if q.steps.is_empty() {
                issues.push(format!("warning: quest '{}' has no steps", q.id));
            }
        }
        issues
    }
    pub fn has_errors(&self) -> bool {
        self.validate().iter().any(|i| i.starts_with("error:"))
    }

    /// Live HUD state for `flags`: active quests (with current step) and the
    /// markers currently visible, projected for the minimap around `player`.
    pub fn hud_state(&self, flags: &std::collections::HashMap<String, String>, player: [f32; 3]) -> Json {
        let mut active = Vec::new();
        for q in self.quests.iter().filter(|q| q.is_active(flags)).take(self.max_quests.max(1)) {
            let step = q.current_step(flags);
            active.push(Json::obj([
                ("id", q.id.clone().into()),
                ("title", q.title.clone().into()),
                ("color", q.color.clone().into()),
                ("step_title", step.map(|s| s.title.clone()).unwrap_or_default().into()),
                ("objective", step.map(|s| s.objective.clone()).unwrap_or_default().into()),
                ("step_id", step.map(|s| s.id.clone()).unwrap_or_default().into()),
            ]));
        }
        let half = (self.minimap_range / 2.0).max(1.0);
        let mut markers = Vec::new();
        for m in self.markers.iter().filter(|m| m.is_visible(flags)) {
            // Minimap coords: 0..1 across the widget, clamped to the edge.
            let nx = ((m.position[0] - player[0]) / (2.0 * half) + 0.5).clamp(0.0, 1.0);
            let nz = ((m.position[2] - player[2]) / (2.0 * half) + 0.5).clamp(0.0, 1.0);
            let dx = m.position[0] - player[0];
            let dz = m.position[2] - player[2];
            let bearing = dz.atan2(dx).to_degrees();
            let dist = (dx * dx + dz * dz).sqrt();
            markers.push(Json::obj([
                ("id", m.id.clone().into()),
                ("kind", m.kind.clone().into()),
                ("label", m.label.clone().into()),
                ("glyph", m.glyph.clone().into()),
                ("color", m.color.clone().into()),
                ("map_x", (nx as f64).into()),
                ("map_y", (nz as f64).into()),
                ("bearing_deg", (bearing as f64).into()),
                ("distance", (dist as f64).into()),
            ]));
        }
        Json::obj([
            ("show_quest_list", self.show_quest_list.into()),
            ("show_compass", self.show_compass.into()),
            ("show_minimap", self.show_minimap.into()),
            ("minimap_size", (self.minimap_size as f64).into()),
            ("quest_list_color", self.quest_list_color.clone().into()),
            ("quest_list_font_size", (self.quest_list_font_size as f64).into()),
            ("compass_width", (self.compass_width as f64).into()),
            ("active_quests", Json::Array(active)),
            ("markers", Json::Array(markers)),
        ])
    }

    pub fn preset(name: &str) -> Self {
        let mut t = Self::default();
        if name == "minimal" {
            t.show_compass = false;
            t.show_minimap = false;
            t.max_quests = 3;
        }
        t.quests = vec![TrackerQuest {
            id: "rat_cellar".to_string(),
            title: "Rat Cellar".to_string(),
            flag: "quest_rat_cellar".to_string(),
            active_value: "active".to_string(),
            color: "#ffd166".to_string(),
            steps: vec![
                TrackerStep {
                    id: "accepted".to_string(),
                    title: "Clear the cellar".to_string(),
                    objective: "Defeat the cellar rats and take a rat tail".to_string(),
                    flag: String::new(),
                },
                TrackerStep {
                    id: "complete".to_string(),
                    title: "Return to Bram".to_string(),
                    objective: "Give Bram the rat tail".to_string(),
                    flag: "quest_rat_cellar_done".to_string(),
                },
            ],
        }];
        t.markers = vec![
            TrackerMarker {
                id: "bram".to_string(),
                kind: "giver".to_string(),
                label: "Merchant Bram".to_string(),
                position: [2.0, 0.0, -4.0],
                show_when_flag: String::new(),
                show_when_value: String::new(),
                color: "#ffd166".to_string(),
                glyph: "!".to_string(),
            },
            TrackerMarker {
                id: "cellar".to_string(),
                kind: "goal".to_string(),
                label: "Cellar trapdoor".to_string(),
                position: [-14.0, 0.0, -22.0],
                show_when_flag: "quest_rat_cellar".to_string(),
                show_when_value: "active".to_string(),
                color: "#7dd3fc".to_string(),
                glyph: "★".to_string(),
            },
            TrackerMarker {
                id: "potion".to_string(),
                kind: "pickup".to_string(),
                label: "Health potion".to_string(),
                position: [6.0, 0.0, 8.0],
                show_when_flag: "has_potion".to_string(),
                show_when_value: "false".to_string(),
                color: "#f472b6".to_string(),
                glyph: "◆".to_string(),
            },
        ];
        t
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn flags(pairs: &[(&str, &str)]) -> std::collections::HashMap<String, String> {
        pairs.iter().map(|(k, v)| (k.to_string(), v.to_string())).collect()
    }
    #[test]
    fn hud_state_tracks_flags_and_projects_markers() {
        let t = TrackerConfig::preset("full");
        let parsed = TrackerConfig::from_json(&t.to_json()).unwrap();
        assert_eq!(parsed.quests.len(), 1);
        assert_eq!(parsed.markers.len(), 3);
        // Quest inactive: no active quests, giver marker always visible.
        let f0 = flags(&[]);
        let hud0 = t.hud_state(&f0, [0.0, 0.0, 0.0]);
        assert_eq!(hud0.get("active_quests").and_then(Json::as_array).map(|a| a.len()), Some(0));
        // Quest active: shows first step; goal marker appears.
        let f1 = flags(&[("quest_rat_cellar", "active")]);
        let hud1 = t.hud_state(&f1, [0.0, 0.0, 0.0]);
        let active = hud1.get("active_quests").and_then(Json::as_array).unwrap();
        assert_eq!(active.len(), 1);
        assert_eq!(active[0].get("step_id").and_then(Json::as_str), Some("accepted"));
        let markers = hud1.get("markers").and_then(Json::as_array).unwrap();
        assert!(markers.iter().any(|m| m.get("id").and_then(Json::as_str) == Some("cellar")));
        // Step flag flips the objective; minimap coords are in 0..1.
        let f2 = flags(&[("quest_rat_cellar", "active"), ("quest_rat_cellar_done", "true")]);
        let hud2 = t.hud_state(&f2, [0.0, 0.0, 0.0]);
        let active2 = hud2.get("active_quests").and_then(Json::as_array).unwrap();
        assert_eq!(active2[0].get("step_id").and_then(Json::as_str), Some("complete"));
        let bram = hud2.get("markers").and_then(Json::as_array).unwrap().iter()
            .find(|m| m.get("id").and_then(Json::as_str) == Some("bram")).unwrap().clone();
        let mx = bram.get("map_x").and_then(Json::as_f64).unwrap();
        assert!(mx > 0.5 && mx < 0.6, "bram map_x {mx}");
    }
}
