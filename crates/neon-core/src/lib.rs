//! `neon-core` — the dependency-free heart of the NEON tooling.
//!
//! Everything here is plain Rust with no third-party crates so that the same
//! code can be compiled into:
//!
//! * `neon-editor` — the Tauri-based IDE,
//! * `neon-mcp` — the Model Context Protocol server used by AI agents,
//! * `xtask` — the release packager,
//!
//! and unit-tested anywhere, including a machine with no network access.

pub mod buffer;
pub mod ai_agent;
pub mod auto_tuner;
pub mod commands;
pub mod characters;
pub mod combat;
pub mod cutscene;
pub mod destructibles;
pub mod dialogue;
pub mod debug;
pub mod game;
pub mod glb;
pub mod highlight;
pub mod inputmap;
pub mod inventory;
pub mod language;
pub mod json;
pub mod mcp;
pub mod mesh;
pub mod model;
pub mod music;
pub mod npc;
pub mod pets;
pub mod playtest;
pub mod plugins;
pub mod process;
pub mod progression;
mod raytrace;
pub mod project;
pub mod render;
pub mod scene;
pub mod speech;
pub mod streaming;
pub mod theme;
pub mod traffic;
pub mod shadergraph;
pub mod tracker;
pub mod texture;
pub mod tools;
pub mod visual_debugger;
pub mod weather;
pub mod viewport;
pub mod worldgen;
pub mod zip;

pub use json::Json;
pub use mcp::McpServer;
pub use model::ModelDocument;
pub use project::Project;
pub use scene::{Entity, Scene, Transform};
pub use theme::Theme;

/// Human readable name of the tooling suite.
pub const SUITE_NAME: &str = "NEON IDE";

/// Version of the Rust tooling (`neon-core`, `neon-editor`, `neon-mcp`).
pub const VERSION: &str = env!("CARGO_PKG_VERSION");

/// Engine version the tooling was validated against. The real value is
/// discovered at runtime from the `neon` CLI (`neon --version`).
pub const ENGINE_SERIES: &str = "0.1.x";

/// Formats a size in bytes for display in the IDE status bar.
pub fn human_bytes(bytes: u64) -> String {
    const UNITS: [&str; 5] = ["B", "KiB", "MiB", "GiB", "TiB"];
    let mut value = bytes as f64;
    let mut unit = 0;
    while value >= 1024.0 && unit + 1 < UNITS.len() {
        value /= 1024.0;
        unit += 1;
    }
    if unit == 0 {
        format!("{bytes} B")
    } else {
        format!("{value:.1} {}", UNITS[unit])
    }
}

/// Formats a duration in milliseconds as `1.2 s` or `840 ms`.
pub fn human_duration_ms(ms: u128) -> String {
    if ms >= 1000 {
        format!("{:.1} s", ms as f64 / 1000.0)
    } else {
        format!("{ms} ms")
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn formats_bytes() {
        assert_eq!(human_bytes(12), "12 B");
        assert_eq!(human_bytes(2048), "2.0 KiB");
        assert_eq!(human_bytes(5 * 1024 * 1024), "5.0 MiB");
    }

    #[test]
    fn formats_durations() {
        assert_eq!(human_duration_ms(999), "999 ms");
        assert_eq!(human_duration_ms(1500), "1.5 s");
    }
}
