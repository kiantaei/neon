# NEON Engine

NEON Engine is an original, modular C++20 engine foundation with a headless CLI,
a reusable static engine library, real CPU subsystems, and an automated test
suite. This repository is under active construction; it is not yet a complete
AAA engine or a graphics/physics/audio product.

## Implemented foundation

- Core types, assertions, thread-safe logging, configuration, math, and platform
  file/time/process utilities.
- System, fixed-block pool, stack, and linear allocators with alignment,
  bounds checks, and balanced memory accounting.
- Sparse-set ECS with generation-checked entity handles, component views, and
  update systems.
- Worker-thread job system, futures, parallel loops, and dependency-aware task
  scheduling.
- Type-safe synchronous event bus with safe subscription changes.
- Typed file resource cache with metadata, reload, and shared handle lifetime.
- Strict JSON and little-endian binary serialization.
- Scoped CPU profiling, process telemetry, JSON export, and CSV export.
- CPU sphere/plane physics with broadphase, narrowphase contacts, impulses,
  friction, raycasts, distance constraints, plane CCD, and measured telemetry.
- Rotating rigid boxes and spheres (`physics::RigidWorld`): contacts, friction,
  restitution, stable stacking and sleeping of resting groups. It is separate
  from the older sphere world, and the two do not interact.
- Studio `.glb` import: put the file inside your project, open a model, then
  click the file or **＋ Import .glb**. Geometry, material factors and
  colour textures (PNG and JPEG) load too. Normal maps and
  animation do not yet. The limit is 500,000 triangles.
- Named ECS scenes with JSON save/load, validation, and scene management.
- Asset inspection/import/cooking for OBJ, glTF/GLB, PNG/JPEG/HDR, WAV, NEON
  scene JSON, and basic TrueType/OpenType metadata, with dependency manifests.
- CPU procedural/spatial audio with stereo mixing, distance attenuation, Doppler,
  panning, buses, physics/callback occlusion, feedback reverb, telemetry, and WAV
  export. Audio-device playback is not included.
- Reusable behavior trees with a typed blackboard, grid A* navigation (Manhattan
  and octile costs), and crowd steering with separation and swept walkability
  checks. Advanced AI, navmesh generation, and learned agents are not included.
- A Rust IDE, `neon-editor`, built on [Tauri 2](https://v2.tauri.app/): syntax-highlighted code editor for C and C++, a live 3D
  scene viewport (orbit, pan, select, edit transforms), a streaming build/test
  console, a command palette, dark and light palettes, and hot reload of scene
  changes made by any other tool. The engine stays C/C++; the IDE drives it
  through the real `neon` CLI. See [docs/EDITOR.md](docs/EDITOR.md).
- A showcase/renderer crate (`neon-render`): an rlib + `cdylib` with a C ABI and
  a `neon-showcase` CLI that renders the sample image above.
- A built-in **studio** in the IDE, so no other application is needed to make a
  game: a 3D modeler (primitives, per-node transform/colour/material editing,
  `.model.json` documents, OBJ + MTL export for the engine), a playable runtime
  with WASD steering, jumping and pickups, screenshot capture to
  `dist/studio-preview.png`, and an in-IDE debug log that classifies build/run
  output, counts errors and warnings, and names the first failure.
- A Rust MCP server, `neon-mcp`, so AI agents such as Claude Code, Claude
  Desktop, OpenAI Codex, and WorkBuddy can create and edit NEON scenes, build and
  export models, scaffold game projects, render PNG previews, and diagnose
  logs. See [docs/AGENTS.md](docs/AGENTS.md).
- Release archives for Linux amd64 and Windows amd64 published by CI as GitHub
  pre-releases (see [docs/RELEASES.md](docs/RELEASES.md)).
- `neon` CLI, CMake presets, Catch2 tests, and a CPU `EngineValidation` sample.

## License and usage terms

NEON Engine uses a **dual free-personal / paid-commercial license** (see
[`LICENSE`](LICENSE)):

- **Personal users — FREE.** If you are an individual person, you can download,
  use, modify, and build your own personal projects with NEON **free of charge**
  and without problems or issues. Hobby projects, learning, schoolwork, mods,
  prototypes, and personal creations are all welcome at no cost.
- **Businesses and commercial use — PAID LICENSE REQUIRED.** Companies, studios,
  and other commercial entities (or anyone using NEON for paid commercial work,
  revenue-generating products, or client projects on behalf of a business)
  **must purchase a commercial license** from the copyright holders. Do not use
  NEON commercially without a paid commercial license agreement.
- **Third-party components** (Catch2, stb, Tauri and the Rust crates it pulls in, imported Khronos
  sample assets, etc.) stay under their own original licenses.

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for module boundaries,
[docs/GAME_BUILDER.md](docs/GAME_BUILDER.md) for the real engine viewport, F3 debug HUD, advanced level builder, and standalone `.exe` export workflow, and
[docs/CLI.md](docs/CLI.md) for the command reference.

## Requirements

- CMake 3.20 or newer
- A C++20 compiler with thread support
- Linux x64 or Windows x64
- Rust 1.85+ (`cargo`) to build the IDE, the MCP server and the packager
- Tauri desktop prerequisites including WebView2 on Windows or WebKitGTK 4.1 on Linux
- `clang-format` only when running the formatting script

Catch2 3.5.2 is vendored under `third_party/catch2` with its license. The engine
library itself has no third-party runtime dependency; the Rust IDE uses Tauri 2. Build the tools with
`cargo build --release` and see [docs/EDITOR.md](docs/EDITOR.md) for the IDE.

## Build and test

```bash
cmake --preset dev
cmake --build --preset dev
ctest --test-dir build/dev --output-on-failure
```

Or use the scripts:

```bash
scripts/build.sh dev
scripts/test.sh dev
```

GitHub Actions builds and tests everything on Ubuntu and Windows for pushes and
pull requests. Tag `vX.Y.Z` (any `v*` tag) to publish the two release archives:

- `neon-linux-amd64.zip`
- `neon-windows-amd64.zip`

Both are attached to a GitHub release that is always marked as a **pre-release**.
The tag must point to a commit containing
`.github/workflows/build-and-release.yml`. The pipeline builds the C++ engine,
builds the Tauri IDE, MCP server and packager with Cargo, runs CTest, the Rust unit
tests, `neon-mcp --selftest` and `neon-editor --smoke-test`, and only then packages
executables plus documentation and licenses (no source code). A normal branch
build never creates a tag or a release. See [docs/RELEASES.md](docs/RELEASES.md)
for the complete procedure.

Debug, Release, and RelWithDebInfo presets are available as `debug`, `release`,
and `relwithdebinfo`. Set `NEON_WERROR=ON` during development to treat compiler
warnings as errors. Tests and samples can be controlled with
`NEON_BUILD_TESTS` and `NEON_BUILD_SAMPLES`.

The two Windows-only OpenGL game executables (`neon_grand_city`,
`neon_night_run`) and the legacy `neon_gpu` renderer they link are legacy
samples kept for reference. They are off by default so that the portable build
(engine, tests, validation sample, Rust IDE/MCP server) succeeds with a plain
`cmake --preset release`; enable them explicitly with `-DNEON_BUILD_GAMES=ON`.

## CLI

```bash
./build/dev/neon --version
./build/dev/neon doctor --json
./build/dev/neon profile --cpu
./build/dev/neon profile --cpu --csv
./build/dev/neon physics profile --json
./build/dev/neon scene create CityTest ./CityTest.scene.json
./build/dev/neon scene validate ./CityTest.scene.json --json
./build/dev/neon assets validate ./tests/data --json
./build/dev/neon assets import ./tests/data --output ./imported
./build/dev/neon assets cook ./tests/data --output ./cooked
./build/dev/neon assets list
./build/dev/neon audio test --output ./audio-test.wav --seconds 1
./build/dev/neon audio profile --json
./build/dev/neon ai test --json
./build/dev/neon ai profile --json
./build/dev/neon dashboard
./build/dev/neon dashboard --json
./build/dev/neon test --all
```

`profile --cpu` measures real ECS and job-system workloads. `test` runs the
Catch2 executable beside the CLI. `dashboard` opens the interactive editor-style
terminal; `dashboard --json` is its non-interactive snapshot. The optional
desktop shell is documented in [docs/EDITOR.md](docs/EDITOR.md). Commands return
nonzero on errors. GPU profiling is reported as unavailable rather than
fabricated.

Run the validation sample with:

```bash
./build/dev/EngineValidation
```

It exercises ECS updates, parallel jobs, sphere/plane physics, CPU audio
synthesis, behavior trees, and A* navigation, then prints measured CPU timings
and subsystem telemetry. It is a technical validation program, not a game.

## Sample render

![NEON showcase: procedurally meshed spheres, GGX metals, ray-traced soft
shadows, ambient occlusion and bloom, rendered by `neon-core::render`](docs/images/showcase.png)

Everything in that frame is drawn by this engine: procedural meshes
(`neon-core::mesh`), Cook-Torrance materials, ray-traced soft shadows and
ambient occlusion through BVH any-hit queries (`neon-core::raytrace`), a sky
environment, a two-pixel tent supersample resolve, HDR emissive materials and a
bilinear two-octave bloom pass. The last CI render reported 23,419 triangles at
1600 × 900 with 6 AO rays in 12.2 s on a stock GitHub runner — an offline-quality
frame, not a play-mode one.
CI renders it on every push, so the image in the repository is produced by the
code, not by a design tool:

```bash
cargo run --release -p neon-render --bin neon-showcase -- docs/images/showcase.png 1600 900
```

`neon-render` also builds as a shared library (`libneon_render.so` /
`neon_render.dll`) with a small C ABI, so the engine, tools and plugins can load
one copy of the renderer. See [docs/RENDERING.md](docs/RENDERING.md).

## Known limitations

- The interactive IDE viewport, modeler and viewport captures use the Rust CPU
  renderer. **View → Render PNG** runs the native still renderer, which can
  use Vulkan. Ultra renders can take minutes on integrated graphics.
- The sphere physics world currently supports translated spheres, planes, distance
  constraints, and plane CCD. Rotation is available only in `RigidWorld`, which
  has no CCD. Arbitrary shapes, sphere-sphere CCD, joints, soft bodies, vehicles,
  fluids, and particles remain roadmap items.
- Audio currently synthesizes CPU buffers and exports WAV; it does not open an
  audio device, stream compressed formats, or provide environmental acoustics
  beyond the simple feedback reverb. AI currently provides behavior trees, grid
  A*, and local crowd steering; navmesh generation, advanced decision making,
  animation, world streaming, networking, scripting, and plugin interfaces remain
  roadmap items.
- Asset cooking currently supports the formats listed above. OBJ is triangulated
  and vertex-deduplicated; other formats retain their source payload in a
  versioned container. Texture compression, mesh optimization beyond OBJ
  deduplication, FBX, EXR, OGG, FLAC, and font rasterization are not implemented.
  Remote glTF dependencies are not downloaded; local dependencies are validated.
- Windows build scripts are supplied but have not been executed in this Linux
  environment.

## Roadmap

1. Add remaining asset formats and large-world streaming.
2. Extend physics with angular dynamics, arbitrary shapes, sphere-sphere CCD,
   joints, and broader collision/constraint coverage.
3. Add vehicle, deformation, ragdoll, fluid, and particle simulations.
4. Add audio-device backends, compressed audio, animation, and advanced AI.
5. Add a real graphics backend and rendering diagnostics where hardware is
   available.
6. Expand integration/performance tests, packaging, and release documentation.

## Security and contribution workflow

Do not commit credentials or personal access tokens. Use the authorized Git
integration for pushes and open a pull request rather than pushing directly to
the default branch. Third-party licenses are documented in
`third_party/README.md`.

## Vulkan renderer upgrade

### Ultra daylight and moonlight

Open [Solstice](assets/Solstice.scene.json) in the editor and choose **View → Render settings**.
Select **Ultra**, set lighting to **Noon** or **Moonlight**, then click **Render PNG**.
The editor opens the result and saves it beside the scene. A new render replaces
that PNG. Use the [CLI](docs/CLI.md) with separate `--out` filenames to keep both.

| Noon | Moonlight |
| --- | --- |
| ![Sunlit columns reflected in water](README-previews/Solstice-Noon.png) | ![Moonlit columns reflected in water](README-previews/Solstice-Moon.png) |

Both views use the same camera and geometry at 960 × 540 and 32 samples per pixel.
Ultra defaults to 1920 × 1080 with soft shadows, a diffuse bounce, up to eight
reflection bounces and ACES tone mapping. Set `time_of_day`, `sky_rotation_deg`
and `cloud_cover` in the scene's `settings` to adjust the sky and directional light.

### GPU support

The Vulkan renderer adds physically based GGX materials, soft sun and sphere-light shadows, contact occlusion, reflected scene lighting, and GLB base-color, normal, and emission maps. It selects Vulkan 1.1 compute devices, including AMD, NVIDIA, and Intel GPUs, when a compatible driver is installed. If Vulkan initialization or dispatch fails, rendering falls back to the CPU and reports the reason in JSON output.

Build with Vulkan headers, the Vulkan loader, and glslang available. Render with `neon render scene.json --vulkan --samples 16 --json`. The JSON output reports the backend and selected GPU. The shader pipeline cache is stored in the user's local cache directory and validated against the GPU and driver.

### Before and after preview

The following comparison uses the same 960 × 540 material scene on an AMD Radeon 610M. The before image used 16 samples per pixel and the latest image used 32 samples per pixel with additional reflection bounces. The latest render took 4.44 seconds.

| Before | After |
| --- | --- |
| ![Before rendering preview](README-previews/Materials-Before.png) | ![After rendering preview with additional reflection bounces](README-previews/Materials-Multibounce.png) |

The new lighting was verified on an AMD Radeon 610M. NVIDIA, Intel and other compatible devices use the same Vulkan path and still need hardware testing.

### Material and camera renders

These earlier renders used 960 × 540 with 32 samples per pixel on an AMD Radeon 610M.

![Material spheres](README-previews/Materials-Latest.png)

![Perspective camera](README-previews/Perspective-Latest.png)

![Orthographic camera](README-previews/Orthographic-Latest.png)
