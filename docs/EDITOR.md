# The NEON IDE (`neon-editor`)

`neon-editor` is the NEON IDE: a Rust application built on [GPUI], the
GPU-accelerated UI framework that powers Zed. It is the GUI for developing C and
C++ games with the NEON engine. The engine itself stays C/C++ — the IDE never
re-implements engine behaviour, it drives the real `neon` executable.

```
crates/neon-editor   the IDE          (Rust + GPUI)
crates/neon-core     shared model     (Rust, no third-party dependencies)
crates/neon-mcp      MCP stdio server (Rust)
crates/xtask         release packager (Rust)
engine/ gpu/ game/   the engine       (C/C++, unchanged)
```

## Running it

```bash
# from a checkout: build the engine once so the CLI exists
cmake --preset release && cmake --build --preset release --parallel

cargo run --release -p neon-editor -- --project /path/to/your/game
```

| Flag | Meaning |
| --- | --- |
| `--project <DIR>` | Project folder (default: `$NEON_PROJECT_DIR`, else discovered from the current directory) |
| `--cli <PATH>` | Path to the `neon` engine CLI (default: `$NEON_CLI`, else auto-detected in `build/*`) |
| `--theme dark\|neon\|light\|daylight` | Start with the neon dark palette (`dark`, `neon`) or the daylight palette (`light`, `daylight`) |
| `--smoke-test` | Headless self-check used by CI; prints a JSON report and never opens a window |
| `--version`, `-h` | Version and usage |

On Linux the IDE needs the usual GPUI system libraries
(`libxkbcommon`, `libwayland`, `libx11-xcb`, `libxcb`, Mesa/EGL, fontconfig).

The frame policy, the presentation seam and the embedded viewport handoff are
specified in [EDITOR-ARCHITECTURE.md](EDITOR-ARCHITECTURE.md).

## Layout

```
┌ title bar ── project · engine version · Build/Test/Play/Validate/MCP/Theme ┐
├ project tree ─┬ tab strip ───────────────────────────┬ inspector ──────────┤
│ files, scenes │ code | viewport | MCP | studio       │ scene, transform,   │
│ outliner      │                                      │ engine facts        │
├───────────────┴ build console ───────────────────────┴─────────────────────┤
└ status bar ── job · scene · Ln/Col · language · MCP tool count ────────────┘
```

### Code editor

Syntax-highlighted editing for C, C++, Rust, CMake, JSON, TOML, Markdown and
shell, with tabs, dirty markers, undo/redo, line numbers, caret placement by
click and a sticky column when moving vertically. Lines are shaped once per frame
through GPUI's text system and painted straight into a canvas, so scrolling a
large translation unit stays cheap.

### 3D viewport

The scene is projected on the CPU by `neon-core` and painted through GPUI: a
gradient sky, a ground grid with coloured world axes that is clipped against the
near plane, depth-sorted Lambert-shaded faces, and an accent outline around the
selected entity. Editing is direct:

| Input | Action |
| --- | --- |
| Left drag | Orbit |
| Shift + left drag | Pan |
| Wheel | Dolly |
| Click | Select the entity under the cursor |
| `F5` | Toggle play mode (`WASD`/`Q`/`E` fly, `F` frames the scene) |

The inspector exposes ±steppers for position and scale, entity creation and
deletion. Every change is written back atomically through the scene model, so the
MCP server and the IDE always agree on what is on disk.

### Studio pane (`Ctrl+4`)

The studio is the answer to "I should not need another program to make this game".
It puts the modeler, the playable runtime and the debug log in one pane and hands
all of it to `neon-core`, so the same code runs headless in CI and in the MCP
server.

- **Modeler.** `+ Box`, `+ Sphere`, `+ Cylinder`, `+ Cone`, `+ Torus`, `+ Plane`
  append nodes to the open document (the first `assets/*.model.json`, else
  `assets/model.model.json` created from a starter room). The node list selects a
  node; `X±`/`Y±`/`Z±` nudge it, `Scale±` grows or shrinks it, and duplicate /
  remove work on the selection. `Ctrl+5` saves, `Export OBJ` writes
  `<name>.obj` + `<name>.mtl` next to the document for the engine's asset cooker.
- **Play.** `Play`/`Restart`/`Stop` drive the game runtime at a clamped 0.1 s
  timestep: `WASD`/arrows steer, `Space` jumps, the chase camera follows, and the
  HUD shows blocks, pickups and score.
- **Capture.** `Capture` renders the current view at 1280×720 through the
  supersampled CPU renderer and writes `dist/studio-preview.png`.
- **New game.** `New Game` scaffolds `games/<slug>/` with a config, a level model,
  an engine scene and a README, ready to play and export.
- **Debug.** The log tail lists classifiable lines with error/warning colours and
  its summary names the first failure, using the same `neon-core::debug`
  classifier that diagnoses engine crashes.

### Build console and jobs

`Build` runs the engine's own CMake preset (configure + build), `Test` runs
`neon test --all`, `Validate` runs `neon scene validate`, `Render` runs
`neon render`, and `Doctor` runs `neon doctor --json`. Commands stream into the
console line by line while the UI stays responsive; `Ctrl+.` stops the job.

### MCP panel

The IDE hosts the same tool surface agents get over stdio, lists every tool, and
can write a ready-to-use `.mcp.json` for Claude Code, Codex and Cursor. Read-only
tools run in-process; tools that need arguments are listed with their
description so you know what to ask an agent for.

### Live reload

The scene file is watched through its modification time. When an agent (or any
other tool) rewrites the scene, the viewport and inspector refresh within a
frame, so agent edits appear in the 3D view as they happen.

## Key bindings

| Keys | Action |
| --- | --- |
| `Ctrl+S` / `Ctrl+Shift+S` | Save file / save all files |
| `Ctrl+P` | Command palette (fuzzy search over every command) |
| `Ctrl+B` / `Ctrl+Shift+B` | Build the engine / build the Rust tools |
| `Ctrl+T` | Run the engine test suite |
| `Ctrl+Shift+V` | Validate the current scene |
| `Ctrl+Shift+R` | Render the scene to PNG |
| `Ctrl+N` | New scene |
| `Ctrl+O` / `Ctrl+Shift+O` | Open a file / reload the scene |
| `Ctrl+J`, `Ctrl+K` | Toggle console, toggle sidebar |
| `Ctrl+1` … `Ctrl+4` | Code / viewport / MCP / studio pane |
| `Ctrl+5` | Save the model document |
| `Ctrl+.` | Stop the running job |
| `F1`, `F5`, `Esc` | Docs, play/pause, leave play mode |

## Self-check

`neon-editor --smoke-test` runs without a display server and verifies the model
layer end to end: project discovery, path confinement, the text buffer
(edit/undo, save and reload), syntax highlighting, scene projection, the MCP tool
surface, the command palette, the zip writer and the engine CLI version probe. The
release pipeline runs it on Linux and Windows before packaging.

[GPUI]: https://gpui.rs
