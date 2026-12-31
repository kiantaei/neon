//! Dynamic weather & day/night cycle model (`neon.weather.v1`).
//!
//! A fully customizable atmosphere: sun/moon orbit, day length, rain/snow/fog,
//! wet-ground reflections, wind, and one-click mood presets (`sunset_rain`,
//! `night_fog`, ...). [`Weather::sample`] evaluates sun position, sky/lighting
//! colors, precipitation and a performance-cost estimate at any time of day so
//! the IDE preview matches the game and low-spec budgets stay honest.
use crate::Json;

#[derive(Debug, Clone)]
pub struct Weather {
    pub id: String,
    pub title: String,
    /// Hours in a full day cycle (24 = real-time; small values = fast cycle).
    pub day_length_hours: f32,
    /// Starting time of day 0..24.
    pub start_hour: f32,
    /// 0 = frozen time, 1 = normal cycle speed.
    pub cycle_speed: f32,
    /// Sun orbit tilt in degrees (season feel).
    pub sun_tilt: f32,
    /// 0..1 rain intensity.
    pub rain: f32,
    /// 0..1 snow intensity.
    pub snow: f32,
    /// Fog density 0..1.
    pub fog: f32,
    /// Fog color override, e.g. `#aebfd0` (empty = auto from time of day).
    pub fog_color: String,
    /// 0..1 wet ground (boosts reflections, costs GPU).
    pub wetness: f32,
    /// Wind strength 0..1 (rain slant, particle drift).
    pub wind: f32,
    /// Cloud cover 0..1.
    pub clouds: f32,
    /// Moonlight strength 0..1 at night.
    pub moonlight: f32,
    /// Ambient light multiplier.
    pub ambient: f32,
}
impl Default for Weather {
    fn default() -> Self {
        Self {
            id: "clear_day".to_string(),
            title: "Clear Day".to_string(),
            day_length_hours: 24.0,
            start_hour: 10.0,
            cycle_speed: 1.0,
            sun_tilt: 23.5,
            rain: 0.0,
            snow: 0.0,
            fog: 0.05,
            fog_color: String::new(),
            wetness: 0.0,
            wind: 0.2,
            clouds: 0.15,
            moonlight: 0.6,
            ambient: 1.0,
        }
    }
}

#[derive(Debug, Clone)]
pub struct WeatherSample {
    pub hour: f32,
    /// Sun direction (normalized-ish) the light comes FROM.
    pub sun_direction: [f32; 3],
    pub sun_elevation_deg: f32,
    pub sun_intensity: f32,
    pub moon_intensity: f32,
    pub sky_color: [f32; 3],
    pub fog_color: [f32; 3],
    pub fog_density: f32,
    pub rain: f32,
    pub snow: f32,
    pub wetness: f32,
    pub wind: f32,
    pub clouds: f32,
    /// Estimated extra frame cost 0..1 (particles + reflections + fog).
    pub perf_cost: f32,
    pub is_night: bool,
}

fn hex_rgb(hex: &str) -> Option<[f32; 3]> {
    let h = hex.trim().trim_start_matches('#');
    if h.len() != 6 {
        return None;
    }
    let r = u8::from_str_radix(&h[0..2], 16).ok()?;
    let g = u8::from_str_radix(&h[2..4], 16).ok()?;
    let b = u8::from_str_radix(&h[4..6], 16).ok()?;
    Some([r as f32 / 255.0, g as f32 / 255.0, b as f32 / 255.0])
}
fn lerp3(a: [f32; 3], b: [f32; 3], k: f32) -> [f32; 3] {
    [a[0] + (b[0] - a[0]) * k, a[1] + (b[1] - a[1]) * k, a[2] + (b[2] - a[2]) * k]
}

impl Weather {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.weather.v1".into()),
            ("id", self.id.clone().into()),
            ("title", self.title.clone().into()),
            ("day_length_hours", (self.day_length_hours as f64).into()),
            ("start_hour", (self.start_hour as f64).into()),
            ("cycle_speed", (self.cycle_speed as f64).into()),
            ("sun_tilt", (self.sun_tilt as f64).into()),
            ("rain", (self.rain as f64).into()),
            ("snow", (self.snow as f64).into()),
            ("fog", (self.fog as f64).into()),
            ("fog_color", self.fog_color.clone().into()),
            ("wetness", (self.wetness as f64).into()),
            ("wind", (self.wind as f64).into()),
            ("clouds", (self.clouds as f64).into()),
            ("moonlight", (self.moonlight as f64).into()),
            ("ambient", (self.ambient as f64).into()),
        ])
    }
    pub fn from_json(val: &Json) -> Result<Self, String> {
        let get = |k: &str| val.get(k).and_then(Json::as_str).unwrap_or("").to_string();
        let num = |k: &str, d: f64| val.get(k).and_then(Json::as_f64).unwrap_or(d) as f32;
        let mut w = Self::default();
        w.id = get("id");
        w.title = get("title");
        w.day_length_hours = num("day_length_hours", 24.0);
        w.start_hour = num("start_hour", 10.0);
        w.cycle_speed = num("cycle_speed", 1.0);
        w.sun_tilt = num("sun_tilt", 23.5);
        w.rain = num("rain", 0.0);
        w.snow = num("snow", 0.0);
        w.fog = num("fog", 0.05);
        w.fog_color = get("fog_color");
        w.wetness = num("wetness", 0.0);
        w.wind = num("wind", 0.2);
        w.clouds = num("clouds", 0.15);
        w.moonlight = num("moonlight", 0.6);
        w.ambient = num("ambient", 1.0);
        Ok(w)
    }
    pub fn validate(&self) -> Vec<String> {
        let mut issues = Vec::new();
        let unit = |name: &str, v: f32, issues: &mut Vec<String>| {
            if !(0.0..=1.0).contains(&v) {
                issues.push(format!("warning: {name} {v} is outside 0..1 (it will be clamped)"));
            }
        };
        unit("rain", self.rain, &mut issues);
        unit("snow", self.snow, &mut issues);
        unit("fog", self.fog, &mut issues);
        unit("wetness", self.wetness, &mut issues);
        unit("wind", self.wind, &mut issues);
        unit("clouds", self.clouds, &mut issues);
        unit("moonlight", self.moonlight, &mut issues);
        if self.day_length_hours <= 0.0 {
            issues.push("error: day_length_hours must be positive".to_string());
        }
        if self.rain > 0.0 && self.snow > 0.0 {
            issues.push("warning: rain and snow are both on - the colder one usually wins".to_string());
        }
        issues
    }
    pub fn has_errors(&self) -> bool {
        self.validate().iter().any(|i| i.starts_with("error:"))
    }
    /// Time of day `elapsed_secs` after start, respecting cycle speed.
    pub fn hour_at(&self, elapsed_secs: f32) -> f32 {
        let cycle_secs = (self.day_length_hours.max(0.01) * 3600.0 * self.cycle_speed.max(0.0)).max(1e-6);
        let frac = (elapsed_secs / cycle_secs).rem_euclid(1.0);
        (self.start_hour + frac * 24.0).rem_euclid(24.0)
    }
    /// Full atmosphere state at `hour` (0..24).
    pub fn sample(&self, hour: f32) -> WeatherSample {
        let hour = hour.rem_euclid(24.0);
        // Sun path: elevation peaks at noon, below horizon at night.
        let sun_angle = (hour - 6.0) / 12.0 * std::f32::consts::PI; // 6h=0, 18h=PI
        let elevation = sun_angle.sin();
        let azimuth = (hour / 24.0) * std::f32::consts::TAU;
        let tilt = self.sun_tilt.to_radians();
        let horiz = elevation.max(-1.0).cos();
        let sun_direction = [
            horiz * azimuth.cos(),
            elevation,
            horiz * azimuth.sin() * tilt.cos().max(0.2),
        ];
        let day_k = (elevation.clamp(-0.15, 1.0) + 0.15) / 1.15; // 0 night .. 1 noon
        let dusk_k = (1.0 - elevation.abs()).clamp(0.0, 1.0) * if elevation > -0.25 { 1.0 } else { 0.0 };
        let storm_dim = 1.0 - 0.45 * self.rain.clamp(0.0, 1.0) - 0.25 * self.clouds.clamp(0.0, 1.0);
        let sun_intensity = (elevation.max(0.0) * 1.2 * storm_dim).clamp(0.0, 1.2);
        let moon_intensity = ((1.0 - day_k) * self.moonlight.clamp(0.0, 1.0)).clamp(0.0, 1.0);
        // Sky: night -> dawn/dusk orange -> day blue; rain greys it.
        let night = [0.02, 0.03, 0.08];
        let dusk = [0.95, 0.45, 0.18];
        let day = [0.35, 0.55, 0.85];
        let mut sky = lerp3(night, day, day_k);
        sky = lerp3(sky, dusk, dusk_k * 0.55 * (1.0 - self.rain.clamp(0.0, 1.0)));
        let grey = sky.iter().map(|v| v * 0.6 + 0.18).collect::<Vec<_>>();
        sky = lerp3(sky, [grey[0], grey[1], grey[2]], self.rain.clamp(0.0, 1.0) * 0.7);
        let fog_color = hex_rgb(&self.fog_color).unwrap_or(sky);
        let rain = self.rain.clamp(0.0, 1.0);
        let snow = self.snow.clamp(0.0, 1.0);
        let perf_cost = (rain * 0.35 + snow * 0.3 + self.wetness.clamp(0.0, 1.0) * 0.3 + self.fog.clamp(0.0, 1.0) * 0.15)
            .clamp(0.0, 1.0);
        WeatherSample {
            hour,
            sun_direction,
            sun_elevation_deg: elevation.to_degrees(),
            sun_intensity,
            moon_intensity,
            sky_color: sky,
            fog_color,
            fog_density: self.fog.clamp(0.0, 1.0),
            rain,
            snow,
            wetness: self.wetness.clamp(0.0, 1.0),
            wind: self.wind.clamp(0.0, 1.0),
            clouds: self.clouds.clamp(0.0, 1.0),
            perf_cost,
            is_night: elevation < 0.0,
        }
    }
    pub fn sample_json(&self, hour: f32) -> Json {
        let s = self.sample(hour);
        Json::obj([
            ("hour", (s.hour as f64).into()),
            ("sun_elevation_deg", (s.sun_elevation_deg as f64).into()),
            ("sun_intensity", (s.sun_intensity as f64).into()),
            ("moon_intensity", (s.moon_intensity as f64).into()),
            ("sun_direction", Json::Array(s.sun_direction.iter().map(|v| (*v as f64).into()).collect())),
            ("sky_color", Json::Array(s.sky_color.iter().map(|v| (*v as f64).into()).collect())),
            ("fog_color", Json::Array(s.fog_color.iter().map(|v| (*v as f64).into()).collect())),
            ("fog_density", (s.fog_density as f64).into()),
            ("rain", (s.rain as f64).into()),
            ("snow", (s.snow as f64).into()),
            ("wetness", (s.wetness as f64).into()),
            ("wind", (s.wind as f64).into()),
            ("clouds", (s.clouds as f64).into()),
            ("perf_cost", (s.perf_cost as f64).into()),
            ("is_night", s.is_night.into()),
        ])
    }
    /// One-click mood presets. Unknown names fall back to a clear day.
    pub fn preset(name: &str) -> Self {
        match name {
            "sunset_rain" => Self {
                id: "sunset_rain".to_string(),
                title: "Sunset Rain".to_string(),
                start_hour: 18.4,
                rain: 0.8,
                wetness: 0.85,
                wind: 0.5,
                clouds: 0.65,
                fog: 0.25,
                ..Self::default()
            },
            "night_fog" => Self {
                id: "night_fog".to_string(),
                title: "Night Fog".to_string(),
                start_hour: 23.0,
                fog: 0.85,
                moonlight: 0.9,
                clouds: 0.4,
                ..Self::default()
            },
            "snow_day" => Self {
                id: "snow_day".to_string(),
                title: "Snow Day".to_string(),
                start_hour: 11.0,
                snow: 0.7,
                wetness: 0.3,
                wind: 0.4,
                clouds: 0.55,
                fog: 0.35,
                ..Self::default()
            },
            "storm" => Self {
                id: "storm".to_string(),
                title: "Storm".to_string(),
                start_hour: 16.0,
                rain: 1.0,
                wetness: 1.0,
                wind: 1.0,
                clouds: 0.95,
                fog: 0.45,
                ..Self::default()
            },
            "golden_hour" => Self {
                id: "golden_hour".to_string(),
                title: "Golden Hour".to_string(),
                start_hour: 17.6,
                clouds: 0.25,
                ..Self::default()
            },
            "midnight" => Self {
                id: "midnight".to_string(),
                title: "Midnight".to_string(),
                start_hour: 0.0,
                moonlight: 1.0,
                clouds: 0.1,
                ..Self::default()
            },
            _ => Self::default(),
        }
    }
    pub fn preset_names() -> Vec<&'static str> {
        vec!["clear_day", "sunset_rain", "night_fog", "snow_day", "storm", "golden_hour", "midnight"]
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn preset_roundtrips_and_samples_day_and_night() {
        let w = Weather::preset("sunset_rain");
        assert!(!w.has_errors());
        let parsed = Weather::from_json(&w.to_json()).unwrap();
        assert_eq!(parsed.id, "sunset_rain");
        assert_eq!(parsed.rain, 0.8);
        let noon = Weather::default().sample(12.0);
        assert!(noon.sun_intensity > 0.5, "noon sun: {}", noon.sun_intensity);
        assert!(!noon.is_night);
        let night = Weather::default().sample(0.0);
        assert!(night.is_night);
        assert!(night.moon_intensity > 0.3);
        assert!(night.sun_intensity < 0.05);
        let rainy = Weather::preset("storm").sample(16.0);
        assert!(rainy.perf_cost > 0.5, "storm cost {}", rainy.perf_cost);
        assert!(rainy.sky_color[0] < noon.sky_color[0] + 0.3);
    }
    #[test]
    fn cycle_advances_hour() {
        let w = Weather { day_length_hours: 1.0, start_hour: 6.0, cycle_speed: 1.0, ..Weather::default() };
        assert_eq!(w.hour_at(0.0), 6.0);
        assert!((w.hour_at(1800.0) - 18.0).abs() < 1e-3);
        assert!((w.hour_at(3600.0) - 6.0).abs() < 1e-3);
    }
}
