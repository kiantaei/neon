# The NEON IDE

The desktop editor uses Tauri 2 with a Rust backend and bundled HTML, CSS and JavaScript. Install the [desktop prerequisites](https://v2.tauri.app/start/prerequisites/) before building. The frontend needs no separate Node build.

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

Ctrl+P opens the command palette. Ctrl+1 through Ctrl+4 switch between Code, Viewport, Studio and MCP.

## C and C++ game code

Install CMake 3.20 or newer and a C17/C++20 compiler. On Windows, install the Visual Studio 2022 Desktop development with C++ workload. On Linux, install GCC and G++.

Choose **Create game code** in Explorer to create the starter files. Existing projects with `src/neon_game.h` use their own code. **＋ File** adds a C, C++ or header file in `src/`. Keep the source files directly in that directory.

- `game.cpp` implements `neon_tick`. NEON passes the player's position, controls, elapsed time and pickup count. Set the speed, jump, gravity, pickup radius and points per pickup.
- `collect.c` implements the scoring function used by the starter game.
- `neon_game.h` defines the shared C interface. The IDE supplies the entry point, so game files should define `neon_tick` instead of `main`.

Press **F7** to save and build. The Problems panel shows compiler errors and warnings. Click a diagnostic to jump to the file, line and column. The Console includes the full compiler output.

Press **F5** to build and play. The NEON Studio simulation uses the active model as the player. The game code runs in a separate process during play. Use only trusted source files. F5 pauses or resumes a session, and Esc stops it. Stop and press F5 again to rebuild after editing.

## PNG rendering

Open a renderable scene such as `assets/Showcase.scene.json`. Choose Render PNG or press Ctrl+Shift+R. The editor saves pending scene changes and runs the engine CLI. The PNG is written next to the scene.

Extra High defaults to 1920 × 1080 with 16 samples per pixel and four shadow rays per light. Preview uses 1280 × 720 with four samples and the scene's shadow settings. Click the quality control to switch.

```bash
neon render assets/Showcase.scene.json --quality extra_high --out showcase.png
neon render assets/Showcase.scene.json --quality preview --out preview.png
```

CLI width, height, samples and shadow-ray flags override preset values. Without a preset, the CLI uses the scene settings.

See [editor architecture](EDITOR-ARCHITECTURE.md) for the desktop integration.
