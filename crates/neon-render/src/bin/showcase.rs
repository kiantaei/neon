//! `neon-showcase` — renders the engine's showcase sample to a PNG.
//!
//! ```text
//! neon-showcase [OUT.png] [WIDTH] [HEIGHT]
//! neon-showcase                          # docs/images/showcase.png at 1600x900
//! neon-showcase dist/sample.png 2560 1440
//! ```
//!
//! The image is drawn by `neon_core::render` on the CPU: procedural meshes, GGX
//! materials, ray-traced soft shadows, ambient occlusion and a bloom glare pass.
//! Nothing is downloaded and no pre-rendered asset is involved.

use std::path::PathBuf;
use std::process::ExitCode;

fn main() -> ExitCode {
    let mut arguments = std::env::args().skip(1);
    let path = arguments
        .next()
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("docs/images/showcase.png"));
    let width = arguments
        .next()
        .and_then(|value| value.parse::<usize>().ok())
        .unwrap_or(1600)
        .clamp(64, 4096);
    let height = arguments
        .next()
        .and_then(|value| value.parse::<usize>().ok())
        .unwrap_or(900)
        .clamp(36, 4096);

    match neon_render::render_showcase(&path, width, height) {
        Ok(report) => {
            println!("{report}");
            ExitCode::SUCCESS
        }
        Err(error) => {
            eprintln!("neon-showcase: {error}");
            ExitCode::FAILURE
        }
    }
}
