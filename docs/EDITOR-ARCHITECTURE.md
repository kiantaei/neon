# NEON IDE architecture

The desktop entry point in `crates/neon-editor/src/main.rs` resolves the project and engine CLI. The headless smoke test runs before window creation. The desktop path launches Tauri 2 with the bundled frontend in `web/`.

## Desktop boundary

`src/app.rs` registers Rust commands and owns workspace state. The frontend invokes them through Tauri IPC. It renders filenames, source text and command output as text nodes. The webview has no general shell or filesystem plugin. The Rust backend checks canonical file paths against the project root and accepts a fixed set of engine tasks.

The browser owns tabs, unsaved text, keyboard shortcuts and layout. Rust provides highlighting, scene edits, projection, Studio simulation and MCP tools through `neon-core`. Build and render processes run as child jobs. The console polls while a job is active.

## Rendering

The viewport asks Rust for projected grid lines and depth-sorted faces, then paints them on a canvas. Pointer movement is merged between frames. The frontend resends scene text only when it changes. Studio sends raw RGBA frames over IPC and requests the next frame after the current one arrives. Playback uses a 640 × 360 preview.

The Turi adapter in `src/present/` is a separate headless presentation model exercised by the smoke test. Tauri hosts the desktop UI. The engine CLI handles PNG output with its CPU ray tracer.

The picture quality of every one of those paths comes from `neon-core::render`:
GGX materials, ray-traced soft shadows, ambient occlusion, HDR bloom and a tent
resolve. [RENDERING.md](RENDERING.md) documents the pipeline, its quality knobs
per preset and the `neon-render` shared library.

## Build and verification

Install the [Tauri prerequisites](https://v2.tauri.app/start/prerequisites/) and run `cargo build --release -p neon-editor`. The workspace release packager ships the executable with the frontend embedded. Run `neon-editor --smoke-test` to exercise the shared model without opening the webview.
