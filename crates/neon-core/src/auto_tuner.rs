//! Low-Spec Auto-Tuner Agent for NEON IDE.
//!
//! Reads live Profiler snapshots (frame ms, draw calls, instancing, RAM, render
//! scale) and active Studio graphics state, then proposes or safely applies
//! targeted optimizations for 8 GB RAM / integrated-GPU laptops.

use crate::render::QualityPreset;
use crate::{Json, Scene};
use std::collections::HashMap;

#[derive(Debug, Clone)]
pub struct AutoTuneSnapshot {
    pub avg_ms: f32,
    pub p95_ms: f32,
    pub ema_ms: f32,
    pub render_scale: f32,
    pub auto_scale: f32,
    pub dynamic_res: bool,
    pub quality: QualityPreset,
    pub draw_calls: usize,
    pub instanced_entities: usize,
    pub unique_meshes: usize,
    pub triangles: usize,
    pub rss_mb: f64,
    pub total_ram_mb: f64,
    pub shadows_enabled: bool,
    pub shadow_samples: u32,
    pub reflections_enabled: bool,
    pub clouds_enabled: bool,
    pub bloom: f32,
}

#[derive(Debug, Clone)]
pub struct TunerState {
    pub quality: QualityPreset,
    pub dynamic_res: bool,
    pub auto_scale: f32,
    pub shadows_enabled: bool,
    pub shadow_samples: u32,
    pub reflections_enabled: bool,
    pub clouds_enabled: bool,
    pub bloom: f32,
}

#[derive(Debug, Clone)]
pub struct AutoTuneAction {
    pub id: String,
    pub severity: String, // critical | warning | info
    pub category: String, // instancing | shadows | resolution | post_fx | memory | preset
    pub title: String,
    pub reason: String,
    pub current_value: String,
    pub recommended_value: String,
    pub estimated_ms_saved: f32,
    pub estimated_draw_calls_saved: usize,
    pub safe_auto_apply: bool,
}

impl AutoTuneAction {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("id", self.id.clone().into()),
            ("severity", self.severity.clone().into()),
            ("category", self.category.clone().into()),
            ("title", self.title.clone().into()),
            ("reason", self.reason.clone().into()),
            ("current_value", self.current_value.clone().into()),
            ("recommended_value", self.recommended_value.clone().into()),
            ("estimated_ms_saved", (self.estimated_ms_saved as f64).into()),
            ("estimated_draw_calls_saved", (self.estimated_draw_calls_saved as f64).into()),
            ("safe_auto_apply", Json::Bool(self.safe_auto_apply)),
        ])
    }
}

#[derive(Debug, Clone)]
pub struct AutoTuneReport {
    pub low_spec_detected: bool,
    pub needs_tuning: bool,
    pub health_score: i32,
    pub target_fps: f32,
    pub target_ms: f32,
    pub current_ms: f32,
    pub estimated_ms_after: f32,
    pub estimated_ms_saved: f32,
    pub estimated_draw_calls_saved: usize,
    pub recommended_quality: String,
    pub actions: Vec<AutoTuneAction>,
}

impl AutoTuneReport {
    pub fn summary(&self) -> String {
        if self.actions.is_empty() {
            return format!(
                "Optimal {}/100 · frame budget healthy for {:.0} FPS",
                self.health_score, self.target_fps
            );
        }
        format!(
            "Score {}/100 · {} optimization(s) · est. -{:.1} ms · -{} draws · preset {}",
            self.health_score,
            self.actions.len(),
            self.estimated_ms_saved,
            self.estimated_draw_calls_saved,
            self.recommended_quality
        )
    }

    pub fn to_json(&self) -> Json {
        Json::obj([
            ("low_spec_detected", Json::Bool(self.low_spec_detected)),
            ("needs_tuning", Json::Bool(self.needs_tuning)),
            ("health_score", (self.health_score as f64).into()),
            ("target_fps", (self.target_fps as f64).into()),
            ("target_ms", (self.target_ms as f64).into()),
            ("current_ms", (self.current_ms as f64).into()),
            ("estimated_ms_after", (self.estimated_ms_after as f64).into()),
            ("estimated_ms_saved", (self.estimated_ms_saved as f64).into()),
            ("estimated_draw_calls_saved", (self.estimated_draw_calls_saved as f64).into()),
            ("recommended_quality", self.recommended_quality.clone().into()),
            ("summary", self.summary().into()),
            ("actions", Json::Array(self.actions.iter().map(AutoTuneAction::to_json).collect())),
        ])
    }
}

fn extra_value<'a>(extra: &'a [(String, Json)], key: &str) -> Option<&'a Json> {
    extra.iter().find(|(k, _)| k == key).map(|(_, v)| v)
}

fn repeated_uninstanced_props(scene: &Scene) -> (usize, usize) {
    let mut counts: HashMap<String, usize> = HashMap::new();
    for e in &scene.entities {
        if extra_value(&e.extra, "npc").is_some() {
            continue;
        }
        if extra_value(&e.extra, "instanced").and_then(Json::as_bool).unwrap_or(false) {
            continue;
        }
        if let Some(mesh) = extra_value(&e.extra, "mesh").and_then(Json::as_str) {
            *counts.entry(mesh.to_string()).or_insert(0) += 1;
        }
    }
    let mut groups = 0usize;
    let mut excess = 0usize;
    for (_, c) in counts {
        if c >= 3 {
            groups += 1;
            excess += c - 1;
        }
    }
    (groups, excess)
}

fn quantize_scale(s: f32) -> f32 {
    (s.clamp(0.55, 1.0) * 20.0).round() / 20.0
}

fn effective_ms(snap: &AutoTuneSnapshot) -> f32 {
    if snap.p95_ms > 0.0 {
        snap.avg_ms.max(snap.p95_ms * 0.9)
    } else if snap.avg_ms > 0.0 {
        snap.avg_ms
    } else {
        snap.ema_ms
    }
}

/// Analyzes live Profiler metrics + open scene and returns actionable optimizations.
pub fn analyze(scene: &Scene, snap: &AutoTuneSnapshot, target_fps: f32) -> AutoTuneReport {
    let target_fps = target_fps.clamp(15.0, 240.0);
    let target_ms = 1000.0 / target_fps;
    let current_ms = effective_ms(snap);
    let low_ram = snap.total_ram_mb > 0.0 && snap.total_ram_mb <= 9216.0;
    let ram_share = if snap.total_ram_mb > 0.0 {
        (snap.rss_mb / snap.total_ram_mb) * 100.0
    } else {
        0.0
    };
    let ram_pressure = low_ram || ram_share >= 58.0;
    let low_spec = low_ram || ram_share >= 65.0;
    let frame_over = current_ms > target_ms * 1.05;
    let frame_severe = current_ms > target_ms * 1.45;
    let (groups, excess_props) = repeated_uninstanced_props(scene);
    let cur_scale = snap.auto_scale.clamp(0.55, 1.0);

    let mut actions = Vec::new();
    let mut saved_ms = 0.0f32;
    let mut saved_draws = 0usize;

    // 1. Instance repeated props to cut draw calls & CPU overhead.
    if excess_props >= 2 {
        let est_ms = (excess_props as f32 * 0.08).clamp(0.4, 6.0);
        actions.push(AutoTuneAction {
            id: "instance_repeated_props".into(),
            severity: if excess_props >= 10 { "critical" } else { "warning" }.into(),
            category: "instancing".into(),
            title: format!("Instance {excess_props} repeated prop draw(s)"),
            reason: format!(
                "{groups} repeated mesh group(s) are uninstanced, inflating draw calls ({}) on low-spec CPUs/iGPUs.",
                snap.draw_calls
            ),
            current_value: format!("{} instanced · {} draws", snap.instanced_entities, snap.draw_calls),
            recommended_value: format!("Mark instanced (~{} fewer draws)", excess_props),
            estimated_ms_saved: est_ms,
            estimated_draw_calls_saved: excess_props,
            safe_auto_apply: true,
        });
        saved_ms += est_ms;
        saved_draws += excess_props;
    }

    // 2. Tighten shadow budget (disable soft shadow rays or cap sample count).
    if (frame_over || low_spec) && (snap.shadow_samples > 2 || (frame_severe && snap.shadows_enabled)) {
        let tight = frame_severe || low_ram;
        let next_samples = if tight { 1 } else { 2 };
        let next_enabled = !frame_severe;
        let est_ms = if !next_enabled { 3.2 } else { ((snap.shadow_samples.saturating_sub(next_samples)) as f32 * 0.65).max(0.8) };
        actions.push(AutoTuneAction {
            id: "tighten_shadow_budget".into(),
            severity: if frame_severe { "critical" } else { "warning" }.into(),
            category: "shadows".into(),
            title: "Tighten shadow ray & PCF budget".into(),
            reason: "Multi-sample shadows dominate fill-rate and BVH traversal cost on 8 GB / integrated-GPU laptops.".into(),
            current_value: if snap.shadows_enabled {
                format!("on · {} shadow samples", snap.shadow_samples)
            } else {
                "off".into()
            },
            recommended_value: if next_enabled {
                format!("on · {} sample(s)", next_samples)
            } else {
                "off (fastest iGPU path)".into()
            },
            estimated_ms_saved: est_ms,
            estimated_draw_calls_saved: 0,
            safe_auto_apply: true,
        });
        saved_ms += est_ms;
    }

    // 3. Enable dynamic resolution + lower internal scale.
    let target_scale = if frame_over && current_ms > 0.1 {
        quantize_scale(cur_scale * (target_ms / current_ms).sqrt().max(0.55))
    } else if low_spec {
        cur_scale.min(0.75)
    } else {
        cur_scale
    };
    if (!snap.dynamic_res && (frame_over || low_spec)) || (frame_over && target_scale + 0.04 < cur_scale) {
        let est_ms = if frame_over {
            ((1.0 - (target_scale * target_scale) / (cur_scale * cur_scale).max(0.25)) * current_ms * 0.6)
                .clamp(0.8, 12.0)
        } else {
            1.2
        };
        actions.push(AutoTuneAction {
            id: "enable_dynamic_resolution".into(),
            severity: if frame_severe { "critical" } else { "warning" }.into(),
            category: "resolution".into(),
            title: "Enable auto dynamic resolution".into(),
            reason: "Lowers internal viewport scale under heavy load while keeping UI text crisp at native resolution.".into(),
            current_value: format!("{} · {:.0}%", if snap.dynamic_res { "DRS on" } else { "DRS off" }, cur_scale * 100.0),
            recommended_value: format!("DRS on · {:.0}% scale", target_scale * 100.0),
            estimated_ms_saved: est_ms,
            estimated_draw_calls_saved: 0,
            safe_auto_apply: true,
        });
        saved_ms += est_ms;
    }

    // 4. Trim heavy post-FX (reflections, clouds, bloom).
    if (frame_over || low_spec) && (snap.reflections_enabled || snap.clouds_enabled || snap.bloom > 0.15) {
        let mut est_ms = 0.0f32;
        if snap.reflections_enabled { est_ms += 2.0; }
        if snap.clouds_enabled { est_ms += 0.9; }
        if snap.bloom > 0.15 { est_ms += 0.4; }
        actions.push(AutoTuneAction {
            id: "trim_post_fx".into(),
            severity: if snap.reflections_enabled && frame_severe { "warning" } else { "info" }.into(),
            category: "post_fx".into(),
            title: "Trim reflections, sky clouds & bloom".into(),
            reason: "Turning off secondary ray reflections and trimming bloom reduces memory bandwidth on integrated GPUs.".into(),
            current_value: format!(
                "Refl {} · Clouds {} · Bloom {:.2}",
                if snap.reflections_enabled { "on" } else { "off" },
                if snap.clouds_enabled { "on" } else { "off" },
                snap.bloom
            ),
            recommended_value: "Refl off · Clouds off · Bloom 0.10".into(),
            estimated_ms_saved: est_ms,
            estimated_draw_calls_saved: 0,
            safe_auto_apply: true,
        });
        saved_ms += est_ms;
    }

    // 5. Lower quality preset if running too heavy for host RAM/budget.
    let rec_preset = if (low_spec && (frame_severe || ram_pressure || snap.draw_calls >= 100))
        || current_ms > target_ms * 1.9
    {
        QualityPreset::Low
    } else if frame_over || low_spec {
        QualityPreset::Medium
    } else {
        snap.quality
    };
    let rank = |q: QualityPreset| match q {
        QualityPreset::Low => 0,
        QualityPreset::Medium => 1,
        QualityPreset::High => 2,
        QualityPreset::VeryHigh => 3,
        QualityPreset::ExtraHigh => 4,
    };
    if rank(rec_preset) < rank(snap.quality) {
        actions.push(AutoTuneAction {
            id: "lower_quality_preset".into(),
            severity: if frame_severe { "critical" } else { "warning" }.into(),
            category: "preset".into(),
            title: format!("Drop baseline preset to {}", rec_preset.label()),
            reason: "Aligns viewport sampling, AO, and render scale with available RAM and integrated GPU throughput.".into(),
            current_value: snap.quality.label().into(),
            recommended_value: rec_preset.label().into(),
            estimated_ms_saved: 1.5,
            estimated_draw_calls_saved: 0,
            safe_auto_apply: true,
        });
    }

    // 6. RAM warning if laptop memory pressure is high.
    if ram_share >= 65.0 {
        actions.push(AutoTuneAction {
            id: "lower_quality_preset".into(),
            severity: "critical".into(),
            category: "memory".into(),
            title: "Reduce RAM footprint (high memory share)".into(),
            reason: format!(
                "Process memory is {:.0}% of {:.1} GB system RAM — stepping down quality avoids swapping on 8 GB laptops.",
                ram_share,
                snap.total_ram_mb / 1024.0
            ),
            current_value: format!("{:.0} MB ({:.0}%)", snap.rss_mb, ram_share),
            recommended_value: "Low preset + 75% scale".into(),
            estimated_ms_saved: 0.6,
            estimated_draw_calls_saved: 0,
            safe_auto_apply: true,
        });
    }

    let mut score = 100i32;
    for a in &actions {
        score -= match a.severity.as_str() {
            "critical" => 22,
            "warning" => 12,
            _ => 4,
        };
    }

    AutoTuneReport {
        low_spec_detected: low_spec,
        needs_tuning: !actions.is_empty(),
        health_score: score.clamp(0, 100),
        target_fps,
        target_ms,
        current_ms,
        estimated_ms_after: if current_ms > 0.0 {
            (current_ms - saved_ms).max(4.0)
        } else {
            0.0
        },
        estimated_ms_saved: saved_ms,
        estimated_draw_calls_saved: saved_draws,
        recommended_quality: rec_preset.label().into(),
        actions,
    }
}

/// Applies one auto-tune action (or `"all"`) to `scene` and `state`.
/// Returns `(message, scene_mutated)`.
pub fn apply_action(
    action_id: &str,
    scene: &mut Scene,
    state: &mut TunerState,
    report: &AutoTuneReport,
) -> Result<(String, bool), String> {
    let instance_props = |sc: &mut Scene| -> usize {
        let mut counts: HashMap<String, usize> = HashMap::new();
        for e in &sc.entities {
            if extra_value(&e.extra, "npc").is_some() {
                continue;
            }
            if let Some(m) = extra_value(&e.extra, "mesh").and_then(Json::as_str) {
                *counts.entry(m.to_string()).or_insert(0) += 1;
            }
        }
        let mut updated = 0usize;
        for e in &mut sc.entities {
            if extra_value(&e.extra, "npc").is_some() {
                continue;
            }
            let mesh = extra_value(&e.extra, "mesh").and_then(Json::as_str).unwrap_or("").to_string();
            if counts.get(&mesh).copied().unwrap_or(0) >= 3 {
                if let Some(slot) = e.extra.iter_mut().find(|(k, _)| k == "instanced") {
                    if slot.1.as_bool() != Some(true) {
                        slot.1 = Json::Bool(true);
                        updated += 1;
                    }
                } else {
                    e.extra.push(("instanced".into(), Json::Bool(true)));
                    updated += 1;
                }
            }
        }
        updated
    };

    match action_id {
        "instance_repeated_props" => {
            let n = instance_props(scene);
            Ok((format!("Marked {n} repeated prop(s) as instanced"), n > 0))
        }
        "tighten_shadow_budget" => {
            let severe = report.current_ms > report.target_ms * 1.45;
            state.shadow_samples = if severe { 1 } else { 2 };
            state.shadows_enabled = !severe;
            Ok((
                if state.shadows_enabled {
                    format!("Shadow budget capped to {} sample(s)", state.shadow_samples)
                } else {
                    "Shadows disabled for fastest iGPU frame time".into()
                },
                false,
            ))
        }
        "enable_dynamic_resolution" => {
            state.dynamic_res = true;
            state.auto_scale = if report.current_ms > report.target_ms * 1.05 {
                quantize_scale(state.auto_scale * (report.target_ms / report.current_ms).sqrt().max(0.55))
            } else {
                state.auto_scale.min(0.75)
            };
            Ok((
                format!("Auto dynamic res enabled · scale set to {:.0}%", state.auto_scale * 100.0),
                false,
            ))
        }
        "trim_post_fx" => {
            state.reflections_enabled = false;
            state.clouds_enabled = false;
            state.bloom = state.bloom.min(0.10);
            Ok(("Disabled reflections & clouds; capped bloom to 0.10".into(), false))
        }
        "lower_quality_preset" => {
            let q = QualityPreset::parse(&report.recommended_quality).unwrap_or(QualityPreset::Low);
            state.quality = q;
            Ok((format!("Switched quality preset to {}", q.label()), false))
        }
        "all" => {
            let mut mutated = false;
            let mut applied = Vec::new();
            for act in &report.actions {
                if !act.safe_auto_apply {
                    continue;
                }
                match act.id.as_str() {
                    "instance_repeated_props" => {
                        let n = instance_props(scene);
                        if n > 0 {
                            mutated = true;
                            applied.push(format!("{n} instanced"));
                        }
                    }
                    "tighten_shadow_budget" => {
                        let severe = report.current_ms > report.target_ms * 1.45;
                        state.shadow_samples = if severe { 1 } else { 2 };
                        state.shadows_enabled = !severe;
                        applied.push("shadows".into());
                    }
                    "enable_dynamic_resolution" => {
                        state.dynamic_res = true;
                        state.auto_scale = if report.current_ms > report.target_ms * 1.05 {
                            quantize_scale(state.auto_scale * (report.target_ms / report.current_ms).sqrt().max(0.55))
                        } else {
                            state.auto_scale.min(0.75)
                        };
                        applied.push(format!("{:.0}% DRS", state.auto_scale * 100.0));
                    }
                    "trim_post_fx" => {
                        state.reflections_enabled = false;
                        state.clouds_enabled = false;
                        state.bloom = state.bloom.min(0.10);
                        applied.push("post-FX".into());
                    }
                    "lower_quality_preset" => {
                        let q = QualityPreset::parse(&report.recommended_quality).unwrap_or(QualityPreset::Low);
                        state.quality = q;
                        applied.push(q.label().into());
                    }
                    _ => {}
                }
            }
            applied.dedup();
            if applied.is_empty() {
                Ok(("No low-spec optimizations needed".into(), false))
            } else {
                Ok((format!("Applied auto-tune: {}", applied.join(", ")), mutated))
            }
        }
        _ => Err(format!("Unknown auto-tune action '{action_id}'")),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::scene::{Entity, Transform};

    #[test]
    fn analyzes_and_applies_low_spec_optimizations() {
        let mut scene = Scene::new("Plaza");
        for i in 0..8 {
            scene.entities.push(Entity {
                handle: format!("t{i}"),
                name: format!("tree_{i}"),
                transform: Transform::default(),
                has_transform: true,
                extra: vec![("mesh".into(), "pine".into())],
            });
        }
        let snap = AutoTuneSnapshot {
            avg_ms: 34.0,
            p95_ms: 42.0,
            ema_ms: 33.0,
            render_scale: 1.0,
            auto_scale: 1.0,
            dynamic_res: false,
            quality: QualityPreset::ExtraHigh,
            draw_calls: 128,
            instanced_entities: 0,
            unique_meshes: 1,
            triangles: 48000,
            rss_mb: 4800.0,
            total_ram_mb: 8192.0,
            shadows_enabled: true,
            shadow_samples: 6,
            reflections_enabled: true,
            clouds_enabled: true,
            bloom: 0.45,
        };
        let report = analyze(&scene, &snap, 60.0);
        assert!(report.low_spec_detected);
        assert!(report.needs_tuning);
        assert!(report.estimated_draw_calls_saved >= 7);
        assert!(report.estimated_ms_saved > 5.0);
        assert_eq!(report.recommended_quality, "Low");

        let mut st = TunerState {
            quality: snap.quality,
            dynamic_res: snap.dynamic_res,
            auto_scale: snap.auto_scale,
            shadows_enabled: snap.shadows_enabled,
            shadow_samples: snap.shadow_samples,
            reflections_enabled: snap.reflections_enabled,
            clouds_enabled: snap.clouds_enabled,
            bloom: snap.bloom,
        };
        let (msg, mutated) = apply_action("all", &mut scene, &mut st, &report).unwrap();
        assert!(mutated);
        assert!(msg.contains("instanced"));
        assert!(st.dynamic_res);
        assert!(st.auto_scale < 0.9);
        assert!(!st.shadows_enabled);
        assert!(!st.reflections_enabled);
        assert_eq!(st.quality, QualityPreset::Low);
    }

    #[test]
    fn clean_desktop_snapshot_returns_perfect_score() {
        let scene = Scene::new("Clean");
        let snap = AutoTuneSnapshot {
            avg_ms: 9.5,
            p95_ms: 11.2,
            ema_ms: 9.8,
            render_scale: 1.0,
            auto_scale: 1.0,
            dynamic_res: true,
            quality: QualityPreset::High,
            draw_calls: 24,
            instanced_entities: 10,
            unique_meshes: 4,
            triangles: 12000,
            rss_mb: 1200.0,
            total_ram_mb: 32768.0,
            shadows_enabled: true,
            shadow_samples: 2,
            reflections_enabled: false,
            clouds_enabled: false,
            bloom: 0.1,
        };
        let report = analyze(&scene, &snap, 60.0);
        assert!(!report.low_spec_detected);
        assert!(!report.needs_tuning);
        assert_eq!(report.health_score, 100);
    }
}
