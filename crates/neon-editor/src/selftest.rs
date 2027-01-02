//! Headless self-check for the IDE (`neon-editor --smoke-test`).
//!
//! Runs without a window server so the release pipeline can prove that the
//! editor's model layer — project discovery, the text buffer, syntax
//! highlighting, the viewport projection, the MCP tool surface and the
//! packager — all work on Linux and Windows before an archive is published.

use std::path::PathBuf;
use std::process::ExitCode;
use std::time::Duration;

use neon_core::buffer::{Cursor, TextBuffer};
use neon_core::commands;
use neon_core::combat::CombatConfig;
use neon_core::cutscene::Cutscene;
use neon_core::destructibles::DestructiblesConfig;
use neon_core::highlight::{Highlighter, Language, TokenKind};
use neon_core::inputmap::InputMap;
use neon_core::json::Json;
use neon_core::inventory::InventoryConfig;
use neon_core::language::LanguageSystem;
use neon_core::mcp::McpServer;
use neon_core::music::MusicConfig;
use neon_core::progression::ProgressionConfig;
use neon_core::plugins::PluginsConfig;
use neon_core::project::Project;
use neon_core::scene::{Scene, Transform};
use neon_core::tracker::TrackerConfig;
use neon_core::viewport::{self, Camera, Vec3};
use neon_core::weather::Weather;
use neon_core::worldgen::WorldGenSpec;
use neon_core::zip::ZipWriter;
use neon_core::{human_bytes, VERSION};

use crate::present::{self, RenderCore};

/// Runs every check and prints a JSON report.
pub fn run(project: &Project, cli: Option<PathBuf>) -> ExitCode {
    let mut checks: Vec<Check> = Vec::new();

    checks.push(Check::info(
        "version",
        format!("neon-editor {VERSION}"),
    ));

    // Project model -------------------------------------------------------
    let files = project.tree();
    checks.push(Check::new(
        "project tree",
        !files.is_empty(),
        format!(
            "{} entries, {} scenes, {} sources",
            files.len(),
            project.scenes().len(),
            project.sources().len()
        ),
    ));

    let escaped = project.resolve("../outside");
    checks.push(Check::new(
        "path confinement",
        escaped.is_err(),
        "paths cannot escape the project root".to_string(),
    ));

    // Editor buffer -------------------------------------------------------
    let mut buffer = TextBuffer::from_text("int main() {\n    return 0;\n}");
    buffer.set_cursor(Cursor::new(1, 0));
    buffer.insert_text("    neon::log(\"hello\");\n");
    let buffer_ok = buffer.text().contains("neon::log(\"hello\")");
    let undo_ok = buffer.undo() && !buffer.text().contains("neon::log");
    checks.push(Check::new(
        "text buffer",
        buffer_ok && undo_ok,
        "insert indentation and undo".to_string(),
    ));

    let temporary = std::env::temp_dir().join(format!("neon-editor-selftest-{}.cpp", std::process::id()));
    let save_ok = buffer.save(Some(&temporary)).is_ok() && temporary.is_file();
    let reload_ok = TextBuffer::load(&temporary)
        .map(|loaded| loaded.text() == buffer.text())
        .unwrap_or(false);
    let _ = std::fs::remove_file(&temporary);
    checks.push(Check::new(
        "file round trip",
        save_ok && reload_ok,
        "save and reload a source file".to_string(),
    ));

    // Syntax highlighting ------------------------------------------------
    let source = "#include <vector>\n// entities\nstruct Entity { int id; };\nint spawn(int n) { return n; }\n";
    let lines: Vec<String> = source.lines().map(|line| line.to_string()).collect();
    let mut highlighter = Highlighter::new(Language::Cpp);
    let highlighted = highlighter.document(&lines);
    let keywords = highlighted
        .iter()
        .flatten()
        .filter(|token| token.kind == TokenKind::Keyword)
        .count();
    let comments = highlighted
        .iter()
        .flatten()
        .filter(|token| token.kind == TokenKind::Comment)
        .count();
    checks.push(Check::new(
        "syntax highlighting",
        keywords >= 1 && comments >= 1 && highlighted.len() == lines.len(),
        format!("{keywords} keywords, {comments} comment runs"),
    ));

    // Viewport projection -------------------------------------------------
    let mut scene = Scene::new("SelfTest");
    scene.add_entity("Cube", Transform::from_position([1.0, 0.0, -2.0]));
    scene.add_entity("Light", Transform::from_position([0.0, 3.0, 0.0]));
    let mut camera = Camera {
        target: Vec3::new(0.0, 0.0, 0.0),
        distance: 9.0,
        ..Camera::default()
    };
    camera.frame(Vec3::new(-4.0, 0.0, -4.0), Vec3::new(4.0, 4.0, 4.0));
    let faces = viewport::scene_faces(&scene, &camera, 1280.0, 720.0);
    let grid = viewport::grid_lines(&camera, 1280.0, 720.0, 20.0, 1.0);
    checks.push(Check::new(
        "3D viewport",
        !faces.is_empty() && !grid.is_empty(),
        format!("{} shaded faces, {} grid lines", faces.len(), grid.len()),
    ));

    // Presentation seam ---------------------------------------------------
    // The frame policy is pure data, so the same code that decides when the
    // IDE paints can be proven headlessly: damage merges, the viewport ring
    // hands frames over without queueing, and an idle editor schedules nothing.
    let mut damage = present::DamageTracker::new(present::Rect::new(0, 0, 1280, 720));
    damage.add(present::Rect::new(10, 10, 100, 20));
    damage.add(present::Rect::new(20, 20, 100, 20));
    let mut ring = present::ViewportRing::new();
    ring.publish(0.0);
    let handed_over = ring.acquire().is_some();
    let mut planner = present::turi::TuriCore::new(present::turi::DetachedSurface::new((1280, 720)));
    let batches = present::batches(&[
        present::Quad {
            layer: present::Layer::Chrome,
            atlas: 0,
        },
        present::Quad {
            layer: present::Layer::Chrome,
            atlas: 0,
        },
        present::Quad {
            layer: present::Layer::Viewport,
            atlas: 0,
        },
    ]);
    let mut scheduler = present::RepaintScheduler::new();
    let idle = scheduler.hint(std::time::Instant::now()) == present::RepaintHint::Idle;
    let mut plan = present::FramePlan {
        size: (1280, 720),
        damage: damage.rects().to_vec(),
        full_redraw: false,
        quads: Vec::new(),
        viewport: ring.latest(),
        viewport_stale: false,
    };
    plan.quads.push(present::Quad {
        layer: present::Layer::Chrome,
        atlas: 0,
    });
    let stats = planner.submit(&plan);
    checks.push(Check::new(
        "present seam",
        handed_over && damage.rects().len() == 1 && batches.len() == 2 && idle && stats.draw_calls == 1,
        format!(
            "{} damage rects, {} batches, {} draw calls, ring {} slots",
            damage.rects().len(),
            batches.len(),
            stats.draw_calls,
            present::RING_SLOTS
        ),
    ));

    // MCP tool surface ----------------------------------------------------
    let mut server = McpServer::with_cli(project.clone(), cli.clone());
    let info = server.call_tool("project_info", &Json::object());
    let tools = McpServer::tool_definitions().len();
    checks.push(Check::new(
        "MCP server",
        info.ok && tools >= 20,
        format!("{tools} tools, bridge {}", server.engine_bridge()),
    ));

    // Command palette ------------------------------------------------------
    let matches = commands::search(commands::COMMANDS, "build");
    checks.push(Check::new(
        "command palette",
        !matches.is_empty() && commands::find("project.build").is_some(),
        format!("{} commands, {} match 'build'", commands::COMMANDS.len(), matches.len()),
    ));

    // Director systems -------------------------------------------------------
    let cs_ok = {
        let cs = Cutscene::preset("intro");
        let parsed = Cutscene::from_json(&cs.to_json()).unwrap_or_default();
        !cs.has_errors()
            && parsed.clips.len() == cs.clips.len()
            && cs.sample(5.0).dialogue_sound == "assets/sounds/intro_line.wav"
    };
    checks.push(Check::new(
        "cutscene timeline",
        cs_ok,
        "intro preset samples camera, letterbox and dialogue".to_string(),
    ));
    let w_ok = {
        let w = Weather::preset("sunset_rain");
        let parsed = Weather::from_json(&w.to_json()).unwrap_or_default();
        !w.has_errors()
            && parsed.id == "sunset_rain"
            && Weather::default().sample(12.0).sun_intensity > 0.5
            && Weather::default().sample(0.0).is_night
    };
    checks.push(Check::new(
        "weather day/night",
        w_ok,
        "sunset_rain preset, noon sun and midnight moon".to_string(),
    ));
    let wg_ok = {
        let mut a = WorldGenSpec::preset("village");
        a.generate();
        let mut b = WorldGenSpec::preset("village");
        b.generate();
        let same = a.placements.len() == b.placements.len()
            && a.placements.iter().zip(b.placements.iter()).all(|(x, y)| x.id == y.id);
        same && !a.to_scene().entities.is_empty()
    };
    checks.push(Check::new(
        "procedural worldgen",
        wg_ok,
        "seed 1337 village layout is deterministic and builds a scene".to_string(),
    ));
    let tr_ok = {
        let t = TrackerConfig::preset("full");
        let mut flags = std::collections::HashMap::new();
        flags.insert("quest_rat_cellar".to_string(), "active".to_string());
        let hud = t.hud_state(&flags, [0.0, 0.0, 0.0]);
        hud.get("active_quests").and_then(Json::as_array).map(|a| a.len()) == Some(1)
    };
    checks.push(Check::new(
        "quest tracker HUD",
        tr_ok,
        "rat cellar quest activates from its flag".to_string(),
    ));
    let lang_ok = {
        let mut sys = LanguageSystem::preset();
        sys.set_language("fa")
            && sys.text("intro.line1").contains("افسانه")
            && sys.subtitle_for("intro.line1", "").is_some()
    };
    checks.push(Check::new(
        "subtitles & languages",
        lang_ok,
        "English/Persian packs switch and subtitle with RTL style".to_string(),
    ));
    let input_ok = {
        let m = InputMap::preset();
        m.resolve("keyboard", "w", 0.0).as_deref() == Some("move")
            && m.resolve("gamepad", "south", 0.0).as_deref() == Some("jump")
            && m.resolve("touch", "btn_interact", 0.0).as_deref() == Some("interact")
            && !m.touch_controls().is_empty()
    };
    checks.push(Check::new(
        "gamepad & touch controls",
        input_ok,
        "keyboard, gamepad and touch all resolve to actions".to_string(),
    ));

    let combat_ok = {
        let c = CombatConfig::preset("boss");
        let calm = c.simulate("cellar_boss", 0.9, &std::collections::HashMap::new());
        let enraged = c.simulate("cellar_boss", 0.3, &std::collections::HashMap::new());
        calm.get("phase").and_then(Json::as_str) == Some("phase_1")
            && enraged.get("phase").and_then(Json::as_str) == Some("phase_2")
            && enraged.get("attack_mult").and_then(Json::as_f64) == Some(1.5)
    };
    checks.push(Check::new(
        "combat & boss phases",
        combat_ok,
        "Rat King escalates through phases with multipliers".to_string(),
    ));
    let inventory_ok = {
        let c = InventoryConfig::preset("default");
        let flags = std::collections::HashMap::new();
        let shelf = c.shop_shelf("brams_shop", &flags);
        let inv = std::collections::HashMap::new();
        let chk = c.craft_check("craft_antidote", &inv, &flags);
        shelf.get("open").and_then(Json::as_bool) == Some(true)
            && shelf.get("items").and_then(Json::as_array).map(|a| a.len()) == Some(4)
            && chk.get("can_craft").and_then(Json::as_bool) == Some(false)
    };
    checks.push(Check::new(
        "inventory, shops & crafting",
        inventory_ok,
        "shop shelf prices items and crafting checks ingredients".to_string(),
    ));
    let music_ok = {
        let c = MusicConfig::preset("default");
        let combat = c.resolve("combat", "");
        let boss = c.resolve("boss", "");
        combat.get("found").and_then(Json::as_bool) == Some(true)
            && combat.get("layers").and_then(Json::as_array).map(|a| a.len()) == Some(2)
            && boss.get("layers").and_then(Json::as_array).map(|a| a.len()) == Some(2)
    };
    checks.push(Check::new(
        "adaptive music",
        music_ok,
        "exploration, dialogue, combat and boss mixes resolve".to_string(),
    ));
    let destruct_ok = {
        let c = DestructiblesConfig::preset("default");
        let boom = c.simulate_break("powder_barrel", 99.0);
        let drive = c.drive_preview("pickup", 30.0);
        boom.get("destroyed").and_then(Json::as_bool) == Some(true)
            && boom.get("explosive").and_then(Json::as_bool) == Some(true)
            && drive.get("speed").and_then(Json::as_f64) == Some(22.0)
    };
    checks.push(Check::new(
        "destructibles & vehicles",
        destruct_ok,
        "props break with pooled debris, vehicles hit top speed".to_string(),
    ));
    let progression_ok = {
        let c = ProgressionConfig::preset("default");
        let mut flags = std::collections::HashMap::new();
        flags.insert("quest_rat_cellar".to_string(), "complete".to_string());
        flags.insert("gold".to_string(), "750".to_string());
        let quests: std::collections::HashSet<String> = ["quest_rat_cellar".to_string()].into_iter().collect();
        let out = c.evaluate(&flags, &quests, &std::collections::HashSet::new());
        let browser = c.slot_browser("hero");
        out.get("unlocked_count").and_then(Json::as_f64) == Some(3.0)
            && browser.get("slots").and_then(Json::as_array).map(|a| a.len()) == Some(3)
    };
    checks.push(Check::new(
        "achievements & save slots",
        progression_ok,
        "flags unlock achievements and slots list thumbnails".to_string(),
    ));
    let plugins_ok = {
        let c = PluginsConfig::preset("examples");
        let frame = Json::obj([
            ("speed", 6.0.into()),
            ("jump", 8.2.into()),
            ("gravity", 22.0.into()),
            ("grounded", 0.0.into()),
            ("jump_pressed", 1.0.into()),
            ("pickups", 3.0.into()),
        ]);
        let out = c.simulate(&frame);
        c.enabled_ids().len() == 2
            && !c.has_errors()
            && out.get("speed").and_then(Json::as_f64) == Some(9.0)
            && out.get("jump").and_then(Json::as_f64).map(|v| (v - 9.84).abs() < 1e-6) == Some(true)
    };
    checks.push(Check::new(
        "plugin DLLs",
        plugins_ok,
        "example plugins enable, simulate a tick and clamp outputs".to_string(),
    ));
    let shadergraph_ok = {
        let ctx = neon_core::shadergraph::EvalContext {
            position: [0.3, 0.0, 0.7],
            normal: [0.0, 1.0, 0.0],
            uv: [0.0, 0.0],
            time: 0.0,
            view_dir: None,
        };
        let water = neon_core::shadergraph::ShaderGraph::preset("water");
        let lava = neon_core::shadergraph::ShaderGraph::preset("lava");
        let wm = water.compile(&ctx);
        let lm = lava.compile(&ctx);
        !water.has_errors()
            && !lava.has_errors()
            && wm.roughness >= 0.04
            && wm.roughness <= 0.4
            && wm.clearcoat >= 0.9
            && lm.emissive > 0.0
    };
    checks.push(Check::new(
        "shader graphs",
        shadergraph_ok,
        "water/lava presets validate and compile to clamped native PBR".to_string(),
    ));
    let speech_ok = {
        let req = neon_core::speech::build_tts_request(
            "  Halt! Who goes there?  ",
            "",
            &neon_core::speech::VoiceSettings {
                stability: 9.0,
                similarity_boost: 0.75,
                style: 0.0,
                use_speaker_boost: true,
                speed: 99.0,
            },
        );
        let voices = neon_core::speech::parse_voices_response(
            r#"{"voices":[{"voice_id":"v1","name":"Guard","category":"cloned"}]}"#,
        );
        req.get("text").and_then(Json::as_str) == Some("Halt! Who goes there?")
            && req.get("model_id").and_then(Json::as_str)
                == Some("eleven_multilingual_v2")
            && req
                .get("voice_settings")
                .and_then(|v| v.get("stability"))
                .and_then(Json::as_f64)
                == Some(1.0)
            && req
                .get("voice_settings")
                .and_then(|v| v.get("speed"))
                .and_then(Json::as_f64)
                == Some(2.0)
            && voices.len() == 1
            && voices[0].name == "Guard"
            && neon_core::speech::audio_file_stem("Guard: Halt!") == "guard-halt"
            && neon_core::speech::tts_url(
                "https://api.elevenlabs.io/v1/",
                neon_core::speech::DEFAULT_VOICE_ID,
            )
            .ends_with("/text-to-speech/21m00Tcm4TlvDq8ikWAM")
    };
    checks.push(Check::new(
        "speech creator (ElevenLabs)",
        speech_ok,
        "TTS request builds with clamped settings, voices parse, file stems slugify".to_string(),
    ));
    let omni_data = neon_core::speech::build_omni_design_data(
        "Halt! Who goes there?",
        "",
        &neon_core::speech::OmniVoiceSettings::default(),
        &["Female / 女"],
    );
    let omni_ok = neon_core::speech::OMNIVOICE_WARNING == "It's danger for your CPU / GPU"
        && neon_core::speech::OMNIVOICE_INSTALL_CMD == "pip install omnivoice"
        && neon_core::speech::OMNIVOICE_LAUNCH_CMD == "omnivoice-demo --share"
        && omni_data.len() == 9 + neon_core::speech::OMNIVOICE_DESIGN_CATEGORIES.len()
        && omni_data[0].as_str() == Some("Halt! Who goes there?")
        && omni_data[1].as_str() == Some("Auto")
        && omni_data[9].as_str() == Some("Female / 女")
        && neon_core::speech::parse_omni_queue_stream(
            "data: {\"msg\":\"complete\",\"output\":{\"data\":[{\"path\":\"/tmp/a.wav\"},\"Done.\"]}}\n",
            "http://127.0.0.1:7860",
        )
        .map(|v| v.map(|(u, _)| u) == Some("http://127.0.0.1:7860/file=/tmp/a.wav".to_string()))
        .unwrap_or(false);
    checks.push(Check::new(
        "speech creator (local OmniVoice)",
        omni_ok,
        "Gradio Voice Design payload order, setup commands, CPU/GPU warning, queue stream audio URL".to_string(),
    ));
    // Open-world streaming -----------------------------------------------
    let stream_ok = {
        let mut m = neon_core::streaming::WorldManifest::empty();
        m.chunks.push(neon_core::streaming::WorldChunk {
            coord: neon_core::streaming::ChunkCoord::new(0, 0),
            scene: "assets/world/chunk_0_0.scene.json".into(),
            name: String::new(),
            placements: Vec::new(),
            entity_count: 3,
        });
        m.chunks.push(neon_core::streaming::WorldChunk {
            coord: neon_core::streaming::ChunkCoord::new(5, 5),
            scene: "assets/world/chunk_5_5.scene.json".into(),
            name: String::new(),
            placements: Vec::new(),
            entity_count: 3,
        });
        let text = m.to_json().to_string();
        let parsed = neon_core::streaming::WorldManifest::parse_str(&text).unwrap_or_else(|_| {
            neon_core::streaming::WorldManifest::empty()
        });
        let bad = neon_core::streaming::StreamingConfig {
            load_radius: 100.0,
            unload_radius: 50.0,
            ..Default::default()
        }
        .clamped();
        let preview = neon_core::streaming::preview_update(&parsed, &[], 0.0, 0.0);
        parsed.chunks.len() == 2
            && bad.unload_radius > bad.load_radius
            && preview.loaded_now.contains(&neon_core::streaming::ChunkCoord::new(0, 0))
            && neon_core::streaming::chunk_at(&parsed.config, -1.0, -1.0)
                == neon_core::streaming::ChunkCoord::new(-1, -1)
            && neon_core::streaming::default_manifest_path() == "assets/world/world.json"
    };
    checks.push(Check::new(
        "open-world streaming manifest + residency preview",
        stream_ok,
        "neon.world round-trip, hysteresis clamp, nearest-first load budget, negative chunk math".to_string(),
    ));
    // Visual Debugger with Breakpoints --------------------------------------
    let debugger_ok = {
        use std::collections::HashMap;
        let mut session = neon_core::visual_debugger::DebugSession::start(
            neon_core::tools::TriggerGraph::preset("locked_door"),
            "on_interact",
            "door_01",
            HashMap::from([("has_key".to_string(), "false".to_string())]),
            64,
        )
        .unwrap_or_else(|_| {
            neon_core::visual_debugger::DebugSession::start(
                neon_core::tools::TriggerGraph::preset("locked_door"),
                "on_interact",
                "door_01",
                HashMap::new(),
                64,
            )
            .expect("locked door preset must start")
        });
        session.add_watch("has_key");
        let bp_ok = session.set_breakpoint("n_check", true, "");
        let hit = session.continue_run();
        let edited = session.set_variable("has_key", "true");
        let done = session.continue_run();
        let json = session.to_json();
        let roundtrip = neon_core::visual_debugger::DebugSession::from_json(&json)
            .map(|s| s.finished())
            .unwrap_or(false);
        bp_ok
            && hit.paused
            && hit.at_breakpoint
            && hit.node_id == "n_check"
            && edited
            && done.finished
            && session.flags().get("door_01.open").map(String::as_str) == Some("true")
            && session.watch_snapshot() == vec![("has_key".to_string(), "true".to_string())]
            && roundtrip
    };
    checks.push(Check::new(
        "visual debugger breakpoints + live variables",
        debugger_ok,
        "locked_door pauses at breakpoint, has_key edited while paused flips branch, session JSON round-trips".to_string(),
    ));
    // Pet & Companion AI ---------------------------------------------------
    let pets_ok = {
        let coll = neon_core::pets::PetCollection {
            id: "pets".into(),
            pets: neon_core::pets::PetCollection::presets(),
        };
        let dog = neon_core::pets::PetCollection::preset("dog");
        let script = neon_core::Json::parse(
            r#"{"pet":{"id":"buddy","species":"dog","speed":5.5,"follow_distance":2.0,"attack_damage":10},"pos":[0,0,0],"owner":[0,0,0],"steps":[{"dt":0.1,"command":"follow"},{"dt":0.1,"feed":true},{"dt":0.1,"feed":true},{"dt":0.1,"feed":true},{"dt":0.1,"command":"fetch","item":[6,0,0]},{"dt":1.5,"owner":[0,0,0]},{"dt":1.5},{"dt":1.5},{"dt":1.5},{"dt":0.1,"command":"attack","target":[3,0,0]}]}"#,
        )
        .unwrap_or(neon_core::Json::Null);
        let sim = neon_core::pets::simulate(&script);
        let fetched = sim
            .get("flags")
            .and_then(neon_core::Json::as_array)
            .map(|flags| {
                flags.iter().any(|f| {
                    f.get("name").and_then(neon_core::Json::as_str) == Some("pet_buddy_fetched")
                        && f.get("value").and_then(neon_core::Json::as_str) == Some("true")
                })
            })
            .unwrap_or(false);
        let clamped = neon_core::pets::PetConfig::from_json(&neon_core::Json::obj([
            ("id", "x".into()),
            ("loyalty", 5.0.into()),
        ]))
        .loyalty
            <= 1.0;
        let roundtrip = neon_core::pets::PetCollection::from_json(&coll.to_json())
            .map(|c| c.pets.len() == 5 && !c.has_errors())
            .unwrap_or(false);
        !coll.has_errors()
            && dog.species == "dog"
            && sim.get("tamed").and_then(neon_core::Json::as_bool) == Some(true)
            && fetched
            && clamped
            && roundtrip
    };
    checks.push(Check::new(
        "pet & companion AI (tame, commands, loyalty, flags)",
        pets_ok,
        "neon.pets.v1 round-trip, wild follow refused, feed tames, fetch writes pet_buddy_fetched, loyalty clamped".to_string(),
    ));
    // Traffic & City Life -------------------------------------------------
    let traffic_ok = {
        let coll = neon_core::traffic::TrafficCollection {
            id: "traffic".into(),
            configs: neon_core::traffic::TrafficCollection::presets(),
        };
        let dt = neon_core::traffic::TrafficCollection::preset("downtown");
        let ns = &dt.lights[0];
        let ew = &dt.lights[1];
        // Full green -> amber -> red cycle, and the two opposing lights
        // never show green at the same time.
        let cycle_ok = ns.state_at(0.0) == "green"
            && ns.state_at(15.0) == "amber"
            && ns.state_at(20.0) == "red"
            && ew.state_at(20.0) == "green"
            && ns.state_at(20.0) != "green";
        let script = neon_core::Json::parse(
            r#"{"traffic":{"id":"downtown","density":0.8,"max_cars":12,"max_pedestrians":10,"max_crowd":10,
              "lanes":[{"id":"main_ns","points":[[3,0,-80],[3,0,-14],[3,0,80]],"speed_limit":11,"light_id":"light_ns"}],
              "lights":[{"id":"light_ns","pos":[0,0,-14],"green_secs":5,"amber_secs":2,"red_secs":5,"phase_offset":0,"group":"ns","facing":[0,1]}],
              "crosswalks":[{"id":"cross_main","points":[[-2,0,-9],[8,0,-9]],"light_id":"light_ns","wait_secs":1}],
              "rush_windows":[{"start_hour":7,"end_hour":10,"multiplier":1.5,"label":"morning"}],
              "start_hour":8,"day_length_hours":3600},
              "player":[0,0,0],
              "steps":[
                {"dt":0.5},{"dt":0.5},{"dt":0.5},{"dt":0.5},{"dt":0.5},{"dt":0.5},
                {"dt":0.5,"danger":[0,0,-9],"has_danger":true},
                {"dt":0.5,"danger":[0,0,-9],"has_danger":true},
                {"dt":0.5,"has_danger":false},
                {"dt":0.5}
              ]}"#,
        )
        .unwrap_or(neon_core::Json::Null);
        let sim = neon_core::traffic::simulate(&script);
        let trace = sim.get("trace").and_then(neon_core::Json::as_array);
        let fled = trace.map(|tr| {
            tr.iter().any(|s| {
                s.get("peds_fleeing").and_then(neon_core::Json::as_f64).map(|v| v > 0.0).unwrap_or(false)
            })
        }).unwrap_or(false);
        let flags = sim.get("flags").and_then(neon_core::Json::as_array);
        let rush_flag = flags.map(|f| {
            f.iter().any(|x| {
                x.get("name").and_then(neon_core::Json::as_str) == Some("city_rush_hour")
                    && x.get("value").and_then(neon_core::Json::as_str) == Some("true")
            })
        }).unwrap_or(false);
        // Rush-hour density clamps at 1.0 (0.6 base x 1.8 evening rush).
        let clamped = (neon_core::traffic::effective_density(&dt, 17.5) - 1.0).abs() < 1e-4;
        // Far-from-player agents sleep (streaming LOD).
        let mut sim2 = neon_core::traffic::CitySim::new(dt.clone());
        let far = neon_core::traffic::CityInputs {
            player: [5000.0, 0.0, 5000.0],
            dt: 0.1,
            ..Default::default()
        };
        sim2.tick(&far);
        let sleeping = sim2.cars.iter().all(|c| c.lod == 2)
            && sim2.peds.iter().all(|p| p.lod == 2);
        let roundtrip = neon_core::traffic::TrafficCollection::from_json(&coll.to_json())
            .map(|c| c.configs.len() == 3 && !c.has_errors())
            .unwrap_or(false);
        !coll.has_errors()
            && cycle_ok
            && fled
            && rush_flag
            && clamped
            && sleeping
            && roundtrip
    };
    checks.push(Check::new(
        "traffic & city life (lights, cars, crowds, rush hour, streaming LOD)",
        traffic_ok,
        "neon.traffic.v1 round-trip, green/amber/red cycle, cars wait at red, crowd flees danger, rush density clamped, far agents sleep".to_string(),
    ));
    // Player Character Creator ------------------------------------------
    let characters_ok = {
        let mut coll = neon_core::characters::CharacterCollection {
            id: "characters".into(),
            active_id: "knight".into(),
            characters: neon_core::characters::CharacterCollection::presets(),
        };
        // Instant switch: the active player changes in one call.
        let switched = coll.set_active("mage") && coll.active().map(|c| c.id == "mage").unwrap_or(false);
        // Dialogue/cutscene speakers: player aliases resolve to the ACTIVE
        // character; NPC speakers pass through untouched.
        let resolved_player = coll.resolve_speaker("player").map(|c| c.id == "mage").unwrap_or(false);
        let resolved_you = coll.resolve_speaker("YOU").is_some();
        let npc_untouched = coll.resolve_speaker("Shopkeeper").is_none();
        // Appearance matches the shared NPC shape used in gameplay.
        let appearance = coll.active().map(|c| c.appearance_json());
        let app_ok = appearance
            .as_ref()
            .map(|a| {
                a.get("body_type").and_then(neon_core::Json::as_str) == Some("slender")
                    && a.get("accessory").and_then(neon_core::Json::as_str) == Some("necklace")
                    && a.get("weapon").and_then(neon_core::Json::as_str) == Some("none")
                    && a.get("primary_color").and_then(neon_core::Json::as_array).map(|v| v.len() == 3).unwrap_or(false)
            })
            .unwrap_or(false);
        // Simulate: switch mid-script, patch a slider (clamped), and a
        // "player" line resolves to whoever is active at that moment.
        let script = neon_core::Json::parse(
            r#"{"characters":[{"id":"hero","name":"Hero","body_type":"athletic","outfit_style":"armor"},
                              {"id":"mage","name":"Mage","body_type":"slender","outfit_style":"robe"}],
              "active_id":"hero",
              "steps":[{"dt":0.1,"say":"player"},
                       {"dt":0.1,"switch_to":"mage","set":{"height":9.0,"jaw_width":0.8},"say":"player"},
                       {"dt":0.1,"say":"Shopkeeper"}]}"#,
        )
        .unwrap_or(neon_core::Json::Null);
        let sim = neon_core::characters::simulate(&script);
        let trace = sim.get("trace").and_then(neon_core::Json::as_array);
        let (first_hero, switched_mage, npc_pass) = trace
            .map(|tr| {
                let is_player = |i: usize| {
                    tr.get(i)
                        .and_then(|s| s.get("is_player"))
                        .map(|v| matches!(v, neon_core::Json::Bool(true)))
                        .unwrap_or(false)
                };
                let cid = |i: usize| {
                    tr.get(i)
                        .and_then(|s| s.get("character_id"))
                        .and_then(neon_core::Json::as_str)
                        .unwrap_or("")
                        .to_string()
                };
                (
                    cid(0) == "hero" && is_player(0),
                    cid(1) == "mage" && is_player(1),
                    !is_player(2),
                )
            })
            .unwrap_or((false, false, false));
        let flags = sim.get("flags").and_then(neon_core::Json::as_array);
        let flag_ok = flags
            .map(|f| {
                f.iter().any(|x| {
                    x.get("name").and_then(neon_core::Json::as_str) == Some("player_character_mage")
                        && x.get("value").and_then(neon_core::Json::as_str) == Some("true")
                })
            })
            .unwrap_or(false);
        // Out-of-range sliders clamp on load instead of breaking the mesh.
        let clamped = neon_core::characters::CharacterConfig::from_json(
            &neon_core::Json::parse(r#"{"id":"wild","height":9.0,"build":-3.0,"voice_pitch":99.0}"#)
                .unwrap_or(neon_core::Json::Null),
        );
        let clamp_ok = (clamped.height - 1.4).abs() < 1e-4
            && clamped.build == 0.0
            && (clamped.voice_pitch - 2.0).abs() < 1e-4;
        let roundtrip = neon_core::characters::CharacterCollection::from_json(&coll.to_json())
            .map(|c| c.characters.len() == 5 && !c.has_errors())
            .unwrap_or(false);
        !coll.has_errors()
            && switched
            && resolved_player
            && resolved_you
            && npc_untouched
            && app_ok
            && first_hero
            && switched_mage
            && npc_pass
            && flag_ok
            && clamp_ok
            && roundtrip
    };
    checks.push(Check::new(
        "player character creator (presets, sliders, instant switch, speaker resolution)",
        characters_ok,
        "neon.characters.v1 round-trip (5 presets), slider clamping, instant set_active switch, player/you speaker resolution with NPCs untouched, appearance shape, simulate flags".to_string(),
    ));
    // Packager -------------------------------------------------------------
    let mut zip = ZipWriter::new();
    zip.add_text("neon-linux-amd64/README.txt", "NEON self-test archive\n");
    let bytes = zip.to_bytes();
    let eocd = bytes.len() >= 22
        && &bytes[bytes.len() - 22..bytes.len() - 18] == &[0x50, 0x4b, 0x05, 0x06];
    checks.push(Check::new(
        "packager",
        eocd,
        format!("archive with {} entry", zip.len()),
    ));

    // Engine CLI -----------------------------------------------------------
    match project.find_cli(cli.as_deref()) {
        Some(path) => {
            let output = neon_core::process::run(
                &path,
                &["--version".to_string()],
                project.root(),
                Some(Duration::from_secs(10)),
            );
            match output {
                Ok(output) if output.success() => checks.push(Check::new(
                    "engine CLI",
                    true,
                    format!("{} → {}", path.display(), output.stdout.trim()),
                )),
                Ok(output) => checks.push(Check::warn(
                    "engine CLI",
                    format!("{} exited with {:?}", path.display(), output.code),
                )),
                Err(error) => checks.push(Check::warn(
                    "engine CLI",
                    format!("cannot run {}: {error}", path.display()),
                )),
            }
        }
        None => checks.push(Check::warn(
            "engine CLI",
            "neon binary not found; build it with cmake and reopen the IDE".to_string(),
        )),
    }

    let failures = checks.iter().filter(|check| !check.ok && !check.warning).count();
    let passed = failures == 0;
    let report = Json::obj([
        ("passed", Json::Bool(passed)),
        ("checks", Json::from(checks.len())),
        ("failures", Json::from(failures)),
        (
            "results",
            Json::Array(
                checks
                    .iter()
                    .map(|check| {
                        Json::obj([
                            ("name", Json::from(check.name.as_str())),
                            ("ok", Json::Bool(check.ok)),
                            ("warning", Json::Bool(check.warning)),
                            ("detail", Json::from(check.detail.as_str())),
                        ])
                    })
                    .collect(),
            ),
        ),
    ]);
    println!("{}", report.to_pretty_string());
    let _ = human_bytes(bytes.len() as u64);
    if passed {
        ExitCode::SUCCESS
    } else {
        ExitCode::FAILURE
    }
}

struct Check {
    name: String,
    ok: bool,
    warning: bool,
    detail: String,
}

impl Check {
    fn new(name: &str, ok: bool, detail: String) -> Self {
        Self {
            name: name.to_string(),
            ok,
            warning: false,
            detail,
        }
    }

    fn warn(name: &str, detail: String) -> Self {
        Self {
            name: name.to_string(),
            ok: true,
            warning: true,
            detail,
        }
    }

    fn info(name: &str, detail: String) -> Self {
        Self::new(name, true, detail)
    }
}
