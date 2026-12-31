//! Gamepad, Touch & Keyboard Control Editor model (`neon.input.v1`).
//!
//! Actions (`move`, `jump`, `interact`, `attack`, ...) bind to keyboard keys,
//! gamepad buttons/axes and on-screen touch controls (virtual joystick +
//! buttons) — all remappable in the IDE and testable live. [`InputMap::resolve`]
//! turns a raw device event into an action so the editor test pad and the
//! runtime agree.
use crate::Json;

#[derive(Debug, Clone)]
pub struct ActionBinding {
    pub action: String,
    /// Keyboard key name, e.g. `W`, `Space`, `KeyE`.
    pub keyboard: String,
    /// Gamepad button name, e.g. `south`, `east`, `left_shoulder`.
    pub gamepad_button: String,
    /// Gamepad axis, e.g. `left_stick_y` (empty = none).
    pub gamepad_axis: String,
    /// Touch control id shown on screen (empty = hidden).
    pub touch_id: String,
    /// `button` | `joystick` | `dpad`
    pub touch_kind: String,
    /// Touch button label.
    pub touch_label: String,
    /// Touch button position preset: `bottom-right` | `bottom-left` | `top-right` | `top-left`
    pub touch_position: String,
    /// Axis scale/deadzone for analog inputs.
    pub sensitivity: f32,
    pub deadzone: f32,
}
impl ActionBinding {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("action", self.action.clone().into()),
            ("keyboard", self.keyboard.clone().into()),
            ("gamepad_button", self.gamepad_button.clone().into()),
            ("gamepad_axis", self.gamepad_axis.clone().into()),
            ("touch_id", self.touch_id.clone().into()),
            ("touch_kind", self.touch_kind.clone().into()),
            ("touch_label", self.touch_label.clone().into()),
            ("touch_position", self.touch_position.clone().into()),
            ("sensitivity", (self.sensitivity as f64).into()),
            ("deadzone", (self.deadzone as f64).into()),
        ])
    }
    pub fn from_json(val: &Json) -> Self {
        let get = |k: &str| val.get(k).and_then(Json::as_str).unwrap_or("").to_string();
        Self {
            action: get("action"),
            keyboard: get("keyboard"),
            gamepad_button: get("gamepad_button"),
            gamepad_axis: get("gamepad_axis"),
            touch_id: get("touch_id"),
            touch_kind: {
                let k = get("touch_kind");
                if k.is_empty() { "button".to_string() } else { k }
            },
            touch_label: get("touch_label"),
            touch_position: {
                let p = get("touch_position");
                if p.is_empty() { "bottom-right".to_string() } else { p }
            },
            sensitivity: val.get("sensitivity").and_then(Json::as_f64).unwrap_or(1.0) as f32,
            deadzone: val.get("deadzone").and_then(Json::as_f64).unwrap_or(0.15) as f32,
        }
    }
}

#[derive(Debug, Clone)]
pub struct InputMap {
    pub id: String,
    /// Show on-screen touch controls automatically on touch devices.
    pub touch_enabled: bool,
    /// Virtual joystick radius in px.
    pub joystick_radius: f32,
    /// Touch button size in px.
    pub touch_button_size: f32,
    /// Touch controls opacity 0..1.
    pub touch_opacity: f32,
    /// Show gamepad prompts (Xbox glyphs) in hints.
    pub gamepad_prompts: bool,
    pub bindings: Vec<ActionBinding>,
}
impl Default for InputMap {
    fn default() -> Self {
        Self {
            id: "controls".to_string(),
            touch_enabled: true,
            joystick_radius: 64.0,
            touch_button_size: 56.0,
            touch_opacity: 0.75,
            gamepad_prompts: true,
            bindings: Vec::new(),
        }
    }
}
impl InputMap {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.input.v1".into()),
            ("id", self.id.clone().into()),
            ("touch_enabled", self.touch_enabled.into()),
            ("joystick_radius", (self.joystick_radius as f64).into()),
            ("touch_button_size", (self.touch_button_size as f64).into()),
            ("touch_opacity", (self.touch_opacity as f64).into()),
            ("gamepad_prompts", self.gamepad_prompts.into()),
            ("bindings", Json::Array(self.bindings.iter().map(ActionBinding::to_json).collect())),
        ])
    }
    pub fn from_json(val: &Json) -> Result<Self, String> {
        let get = |k: &str| val.get(k).and_then(Json::as_str).unwrap_or("").to_string();
        let num = |k: &str, d: f64| val.get(k).and_then(Json::as_f64).unwrap_or(d) as f32;
        let b = |k: &str, d: bool| val.get(k).and_then(Json::as_bool).unwrap_or(d);
        Ok(Self {
            id: get("id"),
            touch_enabled: b("touch_enabled", true),
            joystick_radius: num("joystick_radius", 64.0),
            touch_button_size: num("touch_button_size", 56.0),
            touch_opacity: num("touch_opacity", 0.75),
            gamepad_prompts: b("gamepad_prompts", true),
            bindings: val
                .get("bindings")
                .and_then(Json::as_array)
                .map(|a| a.iter().map(ActionBinding::from_json).collect())
                .unwrap_or_default(),
        })
    }
    pub fn validate(&self) -> Vec<String> {
        let mut issues = Vec::new();
        let mut seen_keys: std::collections::HashMap<String, String> = std::collections::HashMap::new();
        for bind in &self.bindings {
            if bind.action.trim().is_empty() {
                issues.push("error: binding with empty action".to_string());
                continue;
            }
            if !bind.keyboard.trim().is_empty() {
                let key = bind.keyboard.trim().to_ascii_lowercase();
                if let Some(prev) = seen_keys.insert(key, bind.action.clone()) {
                    issues.push(format!("warning: key '{}' bound to both '{}' and '{}'", bind.keyboard, prev, bind.action));
                }
            }
            if bind.keyboard.trim().is_empty() && bind.gamepad_button.trim().is_empty() && bind.touch_id.trim().is_empty() {
                issues.push(format!("warning: action '{}' has no inputs bound", bind.action));
            }
        }
        issues
    }
    pub fn has_errors(&self) -> bool {
        self.validate().iter().any(|i| i.starts_with("error:"))
    }

    /// Resolves a raw device event to an action name. `device` is `keyboard`,
    /// `gamepad` or `touch`; `control` is the key/button/axis name. Returns
    /// None when nothing is bound (or an axis value is inside the deadzone).
    pub fn resolve(&self, device: &str, control: &str, axis_value: f32) -> Option<String> {
        for bind in &self.bindings {
            let matched = match device {
                "keyboard" => !bind.keyboard.is_empty() && bind.keyboard.eq_ignore_ascii_case(control),
                "gamepad" => {
                    (!bind.gamepad_button.is_empty() && bind.gamepad_button.eq_ignore_ascii_case(control))
                        || (!bind.gamepad_axis.is_empty()
                            && bind.gamepad_axis.eq_ignore_ascii_case(control)
                            && axis_value.abs() >= bind.deadzone.max(0.0))
                }
                "touch" => !bind.touch_id.is_empty() && bind.touch_id == control,
                _ => false,
            };
            if matched {
                return Some(bind.action.clone());
            }
        }
        None
    }
    /// Analog strength after deadzone + sensitivity (0..1-ish, signed).
    pub fn axis_strength(&self, action: &str, raw: f32) -> f32 {
        if let Some(bind) = self.bindings.iter().find(|b| b.action == action) {
            let dz = bind.deadzone.clamp(0.0, 0.9);
            let a = raw.abs();
            if a <= dz {
                return 0.0;
            }
            let scaled = (a - dz) / (1.0 - dz).max(1e-6);
            return scaled.signum() * raw.signum() * scaled * bind.sensitivity.max(0.0);
        }
        raw
    }
    /// Touch controls to render on screen (only when touch is enabled).
    pub fn touch_controls(&self) -> Vec<Json> {
        if !self.touch_enabled {
            return Vec::new();
        }
        self.bindings
            .iter()
            .filter(|b| !b.touch_id.trim().is_empty())
            .map(|b| {
                Json::obj([
                    ("action", b.action.clone().into()),
                    ("touch_id", b.touch_id.clone().into()),
                    ("touch_kind", b.touch_kind.clone().into()),
                    ("touch_label", if b.touch_label.trim().is_empty() { b.action.clone() } else { b.touch_label.clone() }.into()),
                    ("touch_position", b.touch_position.clone().into()),
                    ("size", (if b.touch_kind == "joystick" { self.joystick_radius * 2.0 } else { self.touch_button_size } as f64).into()),
                    ("opacity", (self.touch_opacity as f64).into()),
                ])
            })
            .collect()
    }

    pub fn preset() -> Self {
        let mk = |action: &str, kb: &str, pad: &str, axis: &str, touch: &str, kind: &str, label: &str, pos: &str| ActionBinding {
            action: action.to_string(),
            keyboard: kb.to_string(),
            gamepad_button: pad.to_string(),
            gamepad_axis: axis.to_string(),
            touch_id: touch.to_string(),
            touch_kind: kind.to_string(),
            touch_label: label.to_string(),
            touch_position: pos.to_string(),
            sensitivity: 1.0,
            deadzone: 0.15,
        };
        Self {
            bindings: vec![
                mk("move", "W", "", "left_stick_y", "stick_move", "joystick", "Move", "bottom-left"),
                mk("strafe", "A", "", "left_stick_x", "", "joystick", "", "bottom-left"),
                mk("jump", "Space", "south", "", "btn_jump", "button", "Jump", "bottom-right"),
                mk("interact", "E", "east", "", "btn_interact", "button", "Talk", "bottom-right"),
                mk("attack", "Mouse0", "west", "", "btn_attack", "button", "Attack", "bottom-right"),
                mk("sprint", "Shift", "left_stick_click", "", "", "button", "", "bottom-right"),
                mk("pause", "Escape", "start", "", "btn_pause", "button", "II", "top-right"),
            ],
            ..Self::default()
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn preset_resolves_all_devices_and_roundtrips() {
        let m = InputMap::preset();
        assert!(!m.has_errors(), "{:?}", m.validate());
        assert_eq!(m.resolve("keyboard", "w", 0.0).as_deref(), Some("move"));
        assert_eq!(m.resolve("keyboard", "SPACE", 0.0).as_deref(), Some("jump"));
        assert_eq!(m.resolve("gamepad", "south", 0.0).as_deref(), Some("jump"));
        assert_eq!(m.resolve("touch", "btn_interact", 0.0).as_deref(), Some("interact"));
        // Axis inside deadzone does not trigger; outside does.
        assert!(m.resolve("gamepad", "left_stick_y", 0.05).is_none());
        assert_eq!(m.resolve("gamepad", "left_stick_y", -0.8).as_deref(), Some("move"));
        assert_eq!(m.axis_strength("move", 0.05), 0.0);
        assert!(m.axis_strength("move", 1.0) > 0.9);
        // Touch controls list honors the toggle.
        assert!(!m.touch_controls().is_empty());
        let mut off = m.clone();
        off.touch_enabled = false;
        assert!(off.touch_controls().is_empty());
        // Round-trip.
        let parsed = InputMap::from_json(&m.to_json()).unwrap();
        assert_eq!(parsed.bindings.len(), m.bindings.len());
        assert_eq!(parsed.resolve("keyboard", "e", 0.0).as_deref(), Some("interact"));
    }
}
