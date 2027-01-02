# The NEON IDE

The desktop editor uses Tauri 2 with a Rust backend and bundled HTML, CSS and JavaScript. Install the [desktop prerequisites](https://v2.tauri.app/start/prerequisites/) before building. The frontend needs no separate Node build.

**Native boundary:** those HTML/CSS/JavaScript files exist *only* inside the IDE editor UI (`crates/neon-editor/web`). The engine runtime, the exported game, and the DLL package are fully native — a built `.exe`, `neon_render.dll` and runtime DLLs, plus your own textures, sounds, videos, scenes and game data. No web files ever ship in a game export, and the engine has no Lua/JavaScript/Python scripting — game logic is C/C++, the visual trigger graph, and Neon JSON data.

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

## Working in the IDE

Use the Explorer to open a file and Ctrl+S to save. The editor checks the original file contents before writing. A clean scene tab reloads when an external tool changes the file.

- **Viewport** projects entity transforms from `neon.scene` files. Drag to orbit, Shift+drag to pan, scroll to zoom and click an entity to inspect it. Use F to frame the scene. The inspector edits the scene buffer.
- **Studio** displays the Rust model and game preview. F5 starts or pauses playback. Use WASD to move and Space to jump.
- **MCP** lists the engine tools. Select a tool, enter its JSON arguments and choose Run tool.
- **Console** displays builds, tests and engine output. Ctrl+J toggles the console. Ctrl+. stops the current task.

Ctrl+Shift+P opens the command palette. Ctrl+P prints the current document or viewport. Ctrl+1 through Ctrl+4 switch between Code, Viewport, Studio and MCP. In a viewport, use **Save image…** or right-click and choose **Save image as…** to save the displayed frame as a PNG.

## C and C++ game code

Install CMake 3.20 or newer and a C17/C++20 compiler. On Windows, install the Visual Studio 2022 Desktop development with C++ workload. On Linux, install GCC and G++.

Choose **Create game code** in Explorer to create the starter files. Existing projects with `src/neon_game.h` use their own code. **＋ File** adds a C, C++ or header file in `src/`. Keep the source files directly in that directory.

- `game.cpp` implements `neon_tick`. NEON passes the player's position, controls, elapsed time and pickup count. Set the speed, jump, gravity, pickup radius and points per pickup.
- `collect.c` implements the scoring function used by the starter game.
- `neon_game.h` defines the shared C interface. The IDE supplies the entry point, so game files should define `neon_tick` instead of `main`.

Press **F7** to save and build. The Problems panel shows compiler errors and warnings. Click a diagnostic to jump to the file, line and column. The Console includes the full compiler output.

Press **F5** to build and play. The NEON Studio simulation uses the active model as the player. The game code runs in a separate process during play. Use only trusted source files. F5 pauses or resumes a session, and Esc stops it. Stop and press F5 again to rebuild after editing.

## Plugin DLLs
Open the **Plugins** pane to load your own native C++ plugin DLLs (`.dll` / `.so` / `.dylib`) for new gameplay systems, physics effects, or tools. Build a plugin against the single-header SDK in `sdk/include/neon_plugin.h`, put the built library in the project's `plugins/` folder, tick it in the pane (which writes `logic/plugins.json`), and it ticks after your `neon_tick` game code every frame. Plugins export right alongside the exe and DLLs, in the game's `plugins/` folder. The full step-by-step tutorial — hello-world build commands, the SDK frame fields, versioning, and troubleshooting — is in [Plugin DLLs](PLUGINS.md).
## Visual Shader Graphs
Open the **Shader Graphs** pane to build water, lava, glow, glass, and stylized materials by connecting nodes instead of writing shader code. Drag nodes (noise, voronoi, wave, ramp, mix, fresnel, …) onto the canvas, wire their ports, tune every parameter, and watch the live preview — the graph compiles to your native PBR renderer with no shader code and stays cheap on integrated GPUs. Saved graphs live in `logic/shaders/<id>.shadergraph.json`, level blocks reference one with `"shader_graph": "<id>"`, and they export beside the exe when the **Visual Shader Graphs** system is ticked. The full tutorial — node catalogue, presets, wiring rules, and troubleshooting — is in [Visual Shader Graphs](SHADER_GRAPH.md).
## Open-World Streaming (chunked levels)
Open the **Streaming** pane to split a huge map into square chunks that load around the player and unload behind them, so only nearby areas stay in memory and 8 GB laptops stay smooth. Splitting writes native chunk scene files plus `assets/world/world.json`; the preview shows which chunks load, wait in the budget queue, or stay unloaded for any player position, with hysteresis radii and per-update budgets tunable in the pane. The engine's `WorldStreamer` streams the chunks at runtime and the native export ships them as its own choosable system. The full tutorial — settings, manifest format, C++ usage, troubleshooting — is in [Open-World Streaming](STREAMING.md).
## Pet & Companion AI
In the **NPC Creator** pane (Ctrl+7), section **4 · Pet & Companion AI** lets you create tameable pets that follow, sit, stay, fetch items, ride vehicles, or attack on command. Pick a species preset (dog, cat, wolf, robot, dragon) or customize everything: loyalty, speed, follow distance, attack damage/cooldown, tame item and tame-gating quest flag, per-reaction sounds, reaction flags, and emotion thresholds. The live preview runs the exact engine brain (feed to tame, then Follow / Sit / Stay / Fetch / Ride / Attack), **Save Pet Config** writes `logic/pets.json`, and **Spawn Pet into Scene** creates a real NPC entity with GLB, model, dialogue and triggers. Pets write the same flags as NPCs (`pet_<id>_state`, `pet_<id>_loyalty`, `pet_<id>_emotion`, `pet_<id>_tamed`, plus custom reaction flags), thinking is throttled and far pets sleep so it stays smooth on weak PCs and 8 GB laptops, and the config exports as its own choosable native system. The full tutorial is in [Pet & Companion AI](PETS.md).
## Traffic & City Life

Open the **Traffic** pane (Ctrl+Shift+T) to build a living city: traffic lights (green/amber/red cycles with phase offsets so intersections take turns), lanes whose lights guard the lane end, and crosswalks pedestrians wait at before crossing on green man. Cars brake, queue behind each other, and honk while stuck; crowd members wander their anchor and flee danger at a boosted speed, then calm down. You control traffic density, hard agent budgets (max cars/pedestrians/crowd), rush-hour schedule windows that multiply density, day length and start hour, weather slowdown, and every sound/flag name — presets: downtown, rush_hour, night_quiet. The simulation preview (with optional mid-run danger drop and rain/snow) runs the exact rules the native C++ engine runs, writes `city_rush_hour` / `city_traffic_density` / `city_light_<id>` / `city_ped_<id>_state` flags for TriggerGraph and dialogue, and **Save** writes `logic/traffic.json` while **Place markers in open scene** drops light/lane/crosswalk entities into the level. Agents beyond the sleep radius freeze inside the streaming chunks (tiered LOD tied to `chunk_size`), so huge streamed cities stay smooth on 8 GB laptops, and the config exports as its own choosable native system. The full tutorial is in [Traffic & City Life](TRAFFIC.md).
## Visual Debugger with Breakpoints
Open the **Triggers** pane (Ctrl+6) and use the **Visual Debugger** card to pause your TriggerGraph logic and step through it node by node — click a node's red dot to set a breakpoint, Start paused, Step one node at a time, or Continue to the next breakpoint. Flags, gold, score, quest stages, and NPC state update live in the Variables table and watch chips, and you can edit any variable while paused (flip `has_key` at the door check and watch the branch change) with no debug-print logs. Compiled dialogue and quest graphs debug through the same board, and the combat snapshot shows the selected fighter's HP, boss phase, weapons, and abilities against the current flags. Breakpoints/watches save to `logic/debug.json` and export as their own choosable system; the engine `TriggerDebugger` and Rust `visual_debugger` model share the exact execution core with `fire()`. The full tutorial — quick start, breakpoints, live variables, C++ API, troubleshooting — is in [Visual Debugger](VISUAL_DEBUGGER.md).

## Speech Creator (ElevenLabs & Local OmniVoice)
Open the **Speech** pane to generate spoken dialogue with ElevenLabs text-to-speech. Paste your own ElevenLabs API key right in the pane (it is stored only in the IDE, never in project files or exports), pick a voice — built-in presets, your loaded ElevenLabs library voices, or a custom voice id — tune stability/similarity/style/speed, write the line, and generate. Each line saves as a native MP3 in `assets/audio/voice/`, ready to attach in the Dialogue editor's Sound dropdown, and ships in the native export as media. The full tutorial — key handling, voice settings, attaching lines, and troubleshooting — is in [Speech Creator](SPEECH.md). The pane can also use **Local OmniVoice**: you install it yourself (`pip install omnivoice`), start it (`omnivoice-demo --share`), and the IDE generates through your local demo after showing the "It's danger for your CPU / GPU" warning — see the Local OmniVoice section of the tutorial.
## Custom courses and physics

Open [Sky Steps](../samples/SkySteps) as a project or copy its `level.neon.json` beside your game's `game.neon.json`. Without a course file, Play uses the original arena. The MCP game preview also reads this course when no model path is specified.

Each position is an XYZ array. Y points up. The spawn is the player's center, 0.9 units above the floor. Blocks use their center and full size. The engine accepts up to 256 blocks and 256 pickups. An empty pickup list lets you practice until the timer runs out. Restart resets the course. Stop and press F5 to load file changes.

The controller caps diagonal movement at the configured speed. Jump up to 90 ms after leaving an edge or press Space up to 120 ms before landing to queue a jump.

Select ¼, ½ or normal speed in the Studio inspector. Pause with F5 and press F10 to simulate 1/60 second, including one native game callback when attached. Hold a movement key while stepping to inspect velocity and ground contact. Stepping uses the same interval at all playback speeds.

## PNG rendering

The CPU renderer uses a bounding volume hierarchy that groups nearby triangles and visits nearer geometry first. Both presets use it automatically. The CLI JSON in the IDE console includes `bvh_nodes` and `ray_triangle_tests` for profiling.

Open a renderable scene such as `assets/Showcase.scene.json`. Choose Render PNG or press Ctrl+Shift+R. The editor saves pending scene changes and runs the engine CLI. The PNG is written next to the scene.

Extra High defaults to 1920 × 1080 with 16 samples per pixel and four shadow rays per light. Preview uses 1280 × 720 with four samples and the scene's shadow settings. Click the quality control to switch.

```bash
neon render assets/Showcase.scene.json --quality extra_high --out showcase.png
neon render assets/Showcase.scene.json --quality preview --out preview.png
```

CLI width, height, samples and shadow-ray flags override preset values. Without a preset, the CLI uses the scene settings.

See [editor architecture](EDITOR-ARCHITECTURE.md) for the desktop integration.
