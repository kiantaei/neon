# NEON IDE Game Builder & Standalone Export

This guide describes how to build, preview, debug, and export a complete playable 3D game entirely inside **NEON IDE**, using the engine's real renderer with no WebGL dependency.

## 1. Real Engine Viewport (No WebGL)

Both the **Scene Viewport** and the **Studio Modeler / Play Viewport** render frames directly through `neon-core::render` on the Rust side and blit the resulting RGBA8 framebuffer into the IDE canvas:

- **BVH-accelerated ray-traced soft shadows and glossy reflections** (`neon-core::raytrace`)
- **Real-time colored local point lights** (inverse-square smooth falloff with GGX specular highlights from orbs, neon bars, portals, pads, and spark bursts)
- **Metallic/roughness PBR shading** (GGX distribution, Smith-Schlick geometry, Schlick Fresnel) plus **dielectric clearcoat** lacquer
- **Procedural world-space surface patterns** (`Solid`, `Sci-Fi Grid`, `Brushed Metal`, `Wet Asphalt` with rain puddles, `Carbon Fiber`, `Carrara Marble`) with analytic micro-normal detail and zero texture memory cost
- **One-click Studio Material Preset Library** (*Wet Asphalt*, *Obsidian Glass*, *Brushed Ti*, *24K Gold*, *Carbon Fiber*, *Marble*, *Sci-Fi Grid*, *Ruby Coat*)
- **Persistent work-stealing thread pool + cached object-space BVHs + adaptive resolution scaling** for smooth, stable frame pacing even on integrated laptops
- **Procedural atmospheric sky** with Mie sun corona, volumetric sun-shaft fog glow, sun disk, and layered fBM clouds (`Golden Hour`, `High Noon`, `Cyber Dusk`, `Midnight`)
- **Linear HDR bloom** with optional **horizontal cinema anamorphic glare streak**, **ACES filmic tonemapping**, anti-banding IGN film dither, contrast/saturation grading, vignette, and **FXAA**
- **Night sky starfield** automatically rendered for `Midnight` and `Cyber Dusk` moods
- **Atmospheric rim edge lighting** separating silhouettes against skies and fog
- **Full Unreal-style World & Game Control in the IDE**:
  - **Level Builder** edits game rules (`seed`, randomize `🎲`, `speed`, `sprint_mult`, `jump`, `max_jumps`, `gravity`, `lives`, `friction`, `pickup_radius`, `pickup_value`, `goal_radius`, `prop_count`, `time_limit`, `sound_enabled`), **Camera Rig** (`cam_distance`, `cam_pitch`, `cam_fov_deg`), **World Environment & Post-FX** (`atmosphere`, `quality`, `sun_elevation`, `sun_azimuth`, `sun_intensity`, `exposure`, `bloom`, `fog_density`, `vignette`, `contrast`, `saturation`, `clouds`, `reflections`, `fxaa`, `anamorphic`), **Custom Point Lights** (`lights` array in `level.neon.json`), and **per-platform PBR overrides** (`color`, `pattern`, `clearcoat`, `emissive`, `move_axis`, duplicate `⧉`).
  - **Live Play Controls (UE Eject style)**: adjust physics, camera distance/FOV, lighting, and post-FX *while playing*, and click **Save World to Game** to persist straight into `game.neon.json` with 100% parity inside exported executables (`neon_render.dll`).
- **Interleaved Gradient Noise** rotation for smooth soft shadow penumbrae
- **Scalable quality presets** (`Low`, `Medium`, `High`, `Very High`, `Extra High`) with internal `render_scale` so previewing works smoothly on any GPU or CPU-only machine
- **Real ray-AABB entity selection** (`viewport_pick`), software world grid with X (red) and Z (blue) axes, optional wireframe overlay, and RGB XYZ gizmo arrows drawn directly into the engine framebuffer

No WebGL1 or WebGL2 context is created or required inside the IDE.

## 2. F3 Debug Overlay (IDE vs. Real Game)

Pressing **F3** behaves differently depending on whether you are editing inside the IDE or playing the game:

| Context | What `F3` Displays |
| --- | --- |
| **IDE Scene Viewport** | Full diagnostics overlay: backend, frame time & estimated FPS, internal resolution & `render_scale`, triangles, entities, thread count, quality & atmosphere preset, camera `XYZ` and target `XYZ`, compass facing (`North` / `East` / `South` / `West` + intercardinals, yaw/pitch°), active world `seed`, selected entity name/position, active source file, and diagnostics count. |
| **IDE Studio (Edit mode)** | Full diagnostics overlay: backend, frame time & estimated FPS, triangles, quality & atmosphere preset, camera `XYZ`, compass facing (yaw/pitch°), active world `seed`, selected node material (`roughness`, `metallic`), active source file, and diagnostics count. |
| **IDE Studio (Play mode)** | **FPS only** (`FPS: <N>` in the top-left corner). |
| **Exported Standalone Game (`.exe`)** | **FPS only** (`FPS: <N>` in the top-left corner). |

## 3. Building a Complete Game Inside the IDE

Click **＋ New Game** in the top toolbar to scaffold all project files without overwriting existing ones:

- `game.neon.json` — gameplay tuning, world seed, lives, sprint multiplier, double jump
- `level.neon.json` — spawn point, optional goal portal, interactive platforms, pickups
- `assets/level.model.json` — editable hero/level 3D model
- `assets/level.scene.json` — editable 3D scene document
- `src/neon_game.h`, `src/game.cpp`, `src/collect.c` — native C/C++ gameplay logic compiled into both live play and the exported executable

Open the **Level** activity bar tab to edit every parameter visually and click **Save & Play**.

### Gameplay Features

- **World Seed (`seed`)**: Deterministic SplitMix64 generator creates repeatable surrounding pillars and glowing beacons (`seed_props`) and is surfaced in the IDE `F3` debug overlay.
- **Platform Types (`kind`)**:
  - `solid` — standard architectural platform
  - `moving` — oscillates smoothly along `move_axis` (`0` = X, `1` = Y, `2` = Z) using `move_amp` and `move_speed`, carrying the player on top
  - `bounce` — jump pad launching the player upward at `bounce_force`
  - `checkpoint` — saves the player's active respawn position on contact
  - `hazard` — deducts one life, resets the combo, and respawns at the last checkpoint (brief invulnerability flash); reaching `0` lives triggers `Game Over`
- **Controls**: `WASD` / Arrow keys to move, `Shift` to sprint, `Space` to jump (double jump + coyote time + jump buffer), `R` to restart, `F3` for FPS, `Esc` to quit.
- **Scoring & Goal**: Pickups award `pickup_value * combo` (combo increases up to `4×` on consecutive pickups within 3.5 seconds). If `goal` is set, reaching the goal portal wins the run; otherwise collecting all pickups wins.

### Example `game.neon.json`

```json
{
  "format": "neon.game",
  "version": 1,
  "name": "Sky Runner",
  "seed": 421337,
  "speed": 6.5,
  "sprint_mult": 1.55,
  "jump": 8.4,
  "max_jumps": 2,
  "gravity": 22.0,
  "lives": 3,
  "friction": 12.0,
  "pickup_radius": 0.8,
  "time_limit": 90.0,
  "level": "level.neon.json"
}
```

### Example `level.neon.json`

```json
{
  "seed": 421337,
  "spawn": [0.0, 0.9, 7.0],
  "goal": [0.0, 3.8, -11.5],
  "blocks": [
    { "center": [0.0, 0.5, 2.2], "size": [3.2, 1.0, 2.2], "kind": "solid" },
    { "center": [0.0, 0.6, -1.6], "size": [2.8, 0.8, 2.0], "kind": "moving", "move_axis": 0, "move_amp": 3.0, "move_speed": 1.6 },
    { "center": [0.0, 0.4, -5.2], "size": [2.4, 0.6, 2.2], "kind": "checkpoint" },
    { "center": [-3.6, 0.3, -5.2], "size": [2.0, 0.4, 2.0], "kind": "bounce", "bounce_force": 15.0 },
    { "center": [3.8, 0.25, -3.5], "size": [2.4, 0.3, 2.4], "kind": "hazard" },
    { "center": [0.0, 2.6, -10.5], "size": [4.2, 1.2, 3.8], "kind": "solid" }
  ],
  "pickups": [
    [0.0, 1.6, 2.2],
    [0.0, 1.7, -1.6],
    [-3.6, 3.2, -5.2],
    [0.0, 3.9, -9.8]
  ]
}
```

## 4. Exporting a Standalone Game (**Export**)

Click **Export** in the IDE top toolbar (or inside **Game & Level Builder** / **Command Palette**):

1. If **CMake** or **MSVC C++ Build Tools** are missing on Windows, NEON detects them automatically and offers to download and install them via **`winget`** (`Kitware.CMake` and `Microsoft.VisualStudio.2022.BuildTools` with `Microsoft.VisualStudio.Workload.VCTools`). You can also trigger this manually via **Install Build Tools** in the inspector.
2. A native OS **folder picker dialog** asks where to save the exported game folder.
3. Any unsaved C/C++ source files, `game.neon.json`, and `level.neon.json` are saved automatically.
4. The IDE builds `standalone.cpp` together with your project's `src/*.c` and `src/*.cpp` in **Release** mode using CMake and static CRT (`/MT` on Windows).
5. The following files are copied into the folder you chose:
   - `<GameName>.exe` — native Win32 standalone game named from `game.neon.json`'s `"name"`
   - **`neon_render.dll`** — shared NEON PBR renderer loaded dynamically by the `.exe`, guaranteeing the exported game renders with the **exact same** BVH ray-traced shadows, glossy reflections, smooth spheres, `.model.json` hero, HDR bloom, fBM clouds, ACES tonemapping, FXAA, and particle sparks as the IDE Studio
   - Any additional runtime `.dll` files found alongside the build output (`TARGET_RUNTIME_DLLS`) or inside the project root, `bin/`, and `lib/`
   - `game.neon.json`, `level.neon.json`, and the full `assets/` directory
   - `plugins/` (your built plugin DLLs) plus `logic/plugins.json`, when the **Plugin DLLs** system is ticked in the export chooser — see [Plugin DLLs](PLUGINS.md)
6. Build diagnostics appear in the **Problems** panel and **Output Log**, followed by a summary of the copied `.exe`, DLL count, and asset count.

### Standalone Game Controls

- `WASD` / Arrow keys: move (camera-relative)
- `Shift`: sprint
- `Space`: jump / double jump
- `Q` / `E`: rotate chase camera around player
- `1`–`5`: live graphics quality switch (`Low`, `Medium`, `High`, `Very High`, `Extra High`)
- `T`: cycle time-of-day atmosphere (`Golden Hour`, `High Noon`, `Cyber Dusk`, `Midnight`)
- `F3`: **FPS counter only** (`FPS: <N>`)
- `F11`: toggle borderless fullscreen (also supported inside the IDE)
- `M`: mute / unmute procedural audio
- `R`: restart level
- `Esc`: quit

Procedural sound effects (jump whoosh, combo-scaled pickup chimes, bounce launch, checkpoint fanfare, hazard impact, victory chord) are synthesized at runtime via Win32 `waveOut` with zero external audio files required.

You can validate any exported executable headlessly from the terminal:

```bash
./MyGame.exe --selftest
```

It parses `game.neon.json` and `level.neon.json`, executes 60 simulation ticks calling `neon_tick`, renders a 640×360 frame, verifies varied pixels, and prints a JSON pass/fail report.

## 5. Verification Commands

```bash
cargo test --workspace
cargo run --bin neon-editor -- --smoke-test
cargo run --bin neon-mcp -- --selftest
```
   - `logic/shaders/` (your visual shader graphs, compiled by the native renderer at load), when the **Visual Shader Graphs** system is ticked in the export chooser — see [Visual Shader Graphs](SHADER_GRAPH.md)
   - `assets/audio/voice/` (ElevenLabs speech MP3s generated in the Speech Creator pane — your API key never ships, only the audio files), with the **Media** system ticked — see [Speech Creator](SPEECH.md)
