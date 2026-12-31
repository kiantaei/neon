//! Plugin DLL config model (`neon.plugins.v1`).
//!
//! Lists the user's own native C++ plugin libraries (`.dll` / `.so` /
//! `.dylib`) that live in the project's `plugins/` folder. Each entry is
//! matched to a loaded plugin by its machine `id` (the id the plugin itself
//! reports from `neon_plugin_info()`), so entries only *enable/disable* and
//! *order* plugins — the DLLs themselves are plain native code built against
//! `sdk/include/neon_plugin.h` and shipped beside the exported `.exe`.
//!
//! The exported game reads the same file at `logic/plugins.json` and hands
//! the enabled ids to the engine's `PluginManager`, which loads every DLL in
//! `plugins/` in file-name order and ticks the enabled ones.

use crate::Json;

#[derive(Debug, Clone)]
pub struct PluginEntry {
    /// Machine id the plugin reports (e.g. `double_jump`).
    pub id: String,
    pub name: String,
    /// Library file name inside `plugins/`, e.g. `double_jump.dll`.
    pub file: String,
    /// `gameplay` | `physics` | `tool` | `audio` | …
    pub category: String,
    pub enabled: bool,
    pub description: String,
    pub author: String,
    pub version: String,
}

#[derive(Debug, Clone)]
pub struct PluginsConfig {
    pub id: String,
    pub plugins: Vec<PluginEntry>,
    /// Tick order override (plugin ids). Empty = alphabetical file order.
    pub load_order: Vec<String>,
}

fn s(v: &Json, k: &str) -> String {
    v.get(k).and_then(Json::as_str).unwrap_or("").to_string()
}
fn arr(v: &Json, k: &str) -> Vec<Json> {
    v.get(k).and_then(Json::as_array).map(|a| a.to_vec()).unwrap_or_default()
}
fn strs(v: &Json, k: &str) -> Vec<String> {
    arr(v, k).iter().filter_map(Json::as_str).map(|x| x.to_string()).collect()
}
fn jarr(items: &[String]) -> Json {
    Json::Array(items.iter().map(|x| x.clone().into()).collect())
}

/// True for file names the host can load as plugins on any platform.
pub fn is_plugin_library_file(file: &str) -> bool {
    let lower = file.rsplit('/').next().unwrap_or(file).to_ascii_lowercase();
    lower.ends_with(".dll") || lower.ends_with(".so") || lower.ends_with(".dylib")
}

/// Same sane output ranges the C++ host clamps after every plugin tick.
pub const FRAME_LIMITS: [(&str, f64, f64); 5] = [
    ("speed", 0.5, 35.0),
    ("jump", 1.0, 30.0),
    ("gravity", 0.0, 100.0),
    ("pickup_radius", 0.1, 5.0),
    ("points_per_pickup", 1.0, 10000.0),
];

impl PluginEntry {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("name", self.name.clone().into()),
            ("file", self.file.clone().into()),
            ("category", self.category.clone().into()),
            ("enabled", self.enabled.into()),
            ("description", self.description.clone().into()),
            ("author", self.author.clone().into()),
            ("version", self.version.clone().into()),
        ])
    }
    pub fn from_json(v: &Json) -> Self {
        Self {
            id: s(v, "id"),
            name: s(v, "name"),
            file: s(v, "file"),
            category: {
                let c = s(v, "category");
                if c.is_empty() { "gameplay".into() } else { c }
            },
            enabled: v.get("enabled").and_then(Json::as_bool).unwrap_or(true),
            description: s(v, "description"),
            author: s(v, "author"),
            version: {
                let ver = s(v, "version");
                if ver.is_empty() { "1.0.0".into() } else { ver }
            },
        }
    }
}

impl Default for PluginsConfig {
    fn default() -> Self {
        Self {
            id: "plugins".to_string(),
            plugins: Vec::new(),
            load_order: Vec::new(),
        }
    }
}

impl PluginsConfig {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.plugins.v1".into()),
            ("id", self.id.clone().into()),
            ("plugins", Json::Array(self.plugins.iter().map(PluginEntry::to_json).collect())),
            ("load_order", jarr(&self.load_order)),
        ])
    }
    pub fn from_json(val: &Json) -> Result<Self, String> {
        let mut c = Self::default();
        let id = s(val, "id");
        if !id.is_empty() {
            c.id = id;
        }
        c.plugins = arr(val, "plugins").iter().map(PluginEntry::from_json).collect();
        c.load_order = strs(val, "load_order");
        Ok(c)
    }
    pub fn plugin(&self, id: &str) -> Option<&PluginEntry> {
        self.plugins.iter().find(|p| p.id == id)
    }
    /// Ids of the enabled plugins, in tick order (load_order first when set).
    pub fn enabled_ids(&self) -> Vec<String> {
        let mut out: Vec<String> = Vec::new();
        for id in &self.load_order {
            if self.plugin(id).is_some_and(|p| p.enabled) && !out.contains(id) {
                out.push(id.clone());
            }
        }
        for p in &self.plugins {
            if p.enabled && !out.contains(&p.id) {
                out.push(p.id.clone());
            }
        }
        out
    }
    pub fn validate(&self) -> Vec<String> {
        let mut issues = Vec::new();
        let mut seen = std::collections::HashSet::new();
        for p in &self.plugins {
            if p.id.is_empty() {
                issues.push("error: plugin entry without an id".to_string());
            } else if !seen.insert(p.id.as_str()) {
                issues.push(format!("error: duplicate plugin id '{}'", p.id));
            }
            if p.file.is_empty() {
                issues.push(format!("warning: plugin '{}' has no DLL file name", p.id));
            } else if !is_plugin_library_file(&p.file) {
                issues.push(format!(
                    "warning: plugin '{}' file '{}' is not a .dll/.so/.dylib library",
                    p.id, p.file
                ));
            }
        }
        for id in &self.load_order {
            if self.plugin(id).is_none() {
                issues.push(format!("warning: load_order references unknown plugin '{id}'"));
            }
        }
        issues
    }
    pub fn has_errors(&self) -> bool {
        self.validate().iter().any(|i| i.starts_with("error:"))
    }
    /// Simulates one plugin tick for the IDE preview: reads the frame fields
    /// from `frame_json` (`speed`, `jump`, `gravity`, `pickup_radius`,
    /// `points_per_pickup`, plus the inputs `grounded`, `jump_pressed`,
    /// `pickups`, `sprint`) and applies the two example plugins' effects for
    /// the enabled examples, then clamps every output exactly like the C++
    /// host does after each real plugin tick. The result is the clamped
    /// frame plus which plugins were enabled.
    pub fn simulate(&self, frame_json: &Json) -> Json {
        let num = |k: &str, d: f64| frame_json.get(k).and_then(Json::as_f64).unwrap_or(d);
        let mut speed = num("speed", 6.0);
        let mut jump = num("jump", 8.2);
        let mut gravity = num("gravity", 22.0);
        let mut radius = num("pickup_radius", 0.8);
        let mut points = num("points_per_pickup", 10.0);
        let grounded = frame_json.get("grounded").and_then(Json::as_f64).unwrap_or(1.0) != 0.0;
        let jump_pressed = frame_json.get("jump_pressed").and_then(Json::as_f64).unwrap_or(0.0) != 0.0;
        let pickups = num("pickups", 0.0);

        let clamp_all = |speed: &mut f64, jump: &mut f64, gravity: &mut f64, radius: &mut f64, points: &mut f64| {
            *speed = speed.clamp(0.5, 35.0);
            *jump = jump.clamp(1.0, 30.0);
            *gravity = gravity.clamp(0.0, 100.0);
            *radius = radius.clamp(0.1, 5.0);
            *points = points.clamp(1.0, 10000.0);
        };

        // Mirror plugins/examples/double_jump.cpp and speed_boost.cpp, in
        // tick order, clamping after each one like the engine loader does.
        for id in self.enabled_ids() {
            match id.as_str() {
                "double_jump" => {
                    if !grounded && jump_pressed {
                        jump *= 1.2;
                    }
                }
                "speed_boost" => {
                    if pickups >= 3.0 {
                        speed *= 1.5;
                        gravity *= 0.9;
                    }
                }
                _ => {}
            }
            clamp_all(&mut speed, &mut jump, &mut gravity, &mut radius, &mut points);
        }
        clamp_all(&mut speed, &mut jump, &mut gravity, &mut radius, &mut points);

        Json::obj([
            ("speed", speed.into()),
            ("jump", jump.into()),
            ("gravity", gravity.into()),
            ("pickup_radius", radius.into()),
            ("points_per_pickup", points.into()),
            ("grounded", (!grounded && jump_pressed).into()),
            ("enabled", jarr(&self.enabled_ids())),
            ("plugins", Json::number(self.plugins.len() as f64)),
        ])
    }
    pub fn preset(name: &str) -> Self {
        let mut c = Self::default();
        match name {
            "examples" | "example" | "default" | "" => {
                c.plugins = vec![
                    PluginEntry {
                        id: "double_jump".into(),
                        name: "Double Jump".into(),
                        file: "double_jump.dll".into(),
                        category: "gameplay".into(),
                        enabled: true,
                        description: "A second jump press in mid-air jumps 20% higher.".into(),
                        author: "NEON examples".into(),
                        version: "1.0.0".into(),
                    },
                    PluginEntry {
                        id: "speed_boost".into(),
                        name: "Speed Boost".into(),
                        file: "speed_boost.dll".into(),
                        category: "physics".into(),
                        enabled: true,
                        description: "After 3 pickups: 50% faster, 10% lighter gravity.".into(),
                        author: "NEON examples".into(),
                        version: "1.0.0".into(),
                    },
                ];
            }
            _ => {}
        }
        c
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn preset_roundtrips() {
        let c = PluginsConfig::preset("examples");
        let j = c.to_json();
        let back = PluginsConfig::from_json(&j).unwrap();
        assert_eq!(back.plugins.len(), 2);
        assert_eq!(back.plugin("double_jump").unwrap().file, "double_jump.dll");
        assert_eq!(j.get("format").and_then(Json::as_str), Some("neon.plugins.v1"));
        assert!(!back.has_errors());
    }
    #[test]
    fn enabled_ids_respect_switches_and_order() {
        let mut c = PluginsConfig::preset("examples");
        c.plugins[0].enabled = false;
        assert_eq!(c.enabled_ids(), vec!["speed_boost".to_string()]);
        c.load_order = vec!["speed_boost".into(), "double_jump".into()];
        c.plugins[0].enabled = true;
        assert_eq!(c.enabled_ids()[0], "speed_boost");
    }
    #[test]
    fn simulate_applies_examples_and_clamps() {
        let c = PluginsConfig::preset("examples");
        // Airborne second jump + enough pickups: both examples fire.
        let frame = Json::obj([
            ("speed", 6.0.into()),
            ("jump", 8.2.into()),
            ("gravity", 22.0.into()),
            ("grounded", 0.0.into()),
            ("jump_pressed", 1.0.into()),
            ("pickups", 3.0.into()),
        ]);
        let out = c.simulate(&frame);
        assert!((out.get("jump").and_then(Json::as_f64).unwrap() - 9.84).abs() < 1e-6);
        assert!((out.get("speed").and_then(Json::as_f64).unwrap() - 9.0).abs() < 1e-6);
        assert!((out.get("gravity").and_then(Json::as_f64).unwrap() - 19.8).abs() < 1e-6);
        // Wild inputs clamp to the host ranges.
        let wild = Json::obj([("speed", 999.0.into()), ("jump", Json::number(-5.0)), ("gravity", 500.0.into())]);
        let out = c.simulate(&wild);
        assert_eq!(out.get("speed").and_then(Json::as_f64), Some(35.0));
        assert_eq!(out.get("jump").and_then(Json::as_f64), Some(1.0));
        assert_eq!(out.get("gravity").and_then(Json::as_f64), Some(100.0));
    }
    #[test]
    fn validate_flags_bad_entries() {
        let mut c = PluginsConfig::preset("examples");
        c.plugins.push(PluginEntry {
            id: "double_jump".into(),
            name: "Copy".into(),
            file: "notes.txt".into(),
            category: "gameplay".into(),
            enabled: true,
            description: String::new(),
            author: String::new(),
            version: "1.0.0".into(),
        });
        let issues = c.validate();
        assert!(issues.iter().any(|i| i.starts_with("error:")), "{issues:?}");
        assert!(issues.iter().any(|i| i.contains("not a .dll")), "{issues:?}");
        assert!(is_plugin_library_file("plugins/Double_Jump.DLL"));
        assert!(!is_plugin_library_file("plugins/readme.txt"));
    }
}
