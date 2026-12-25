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
- Named ECS scenes with JSON save/load, validation, and scene management.
- Asset inspection/import/cooking for OBJ, glTF/GLB, PNG/JPEG/HDR, WAV, NEON
  scene JSON, and basic TrueType/OpenType metadata, with dependency manifests.
- CPU procedural/spatial audio with stereo mixing, distance attenuation, Doppler,
  panning, buses, physics/callback occlusion, feedback reverb, telemetry, and WAV
  export. Audio-device playback is not included.
- Reusable behavior trees with a typed blackboard, grid A* navigation (Manhattan
  and octile costs), and crowd steering with separation and swept walkability
  checks. Advanced AI, navmesh generation, and learned agents are not included.
- Interactive C++ terminal dashboard plus an optional PySide6 desktop editor
  with a CPU software 3D viewport (orbit, select, move, add entities), a 2D top
  view, undo/redo, and live reload. Standalone `neon-editor` and `neon-mcp`
  executables are built for Windows x64 and Linux x64 (see
  [docs/EDITOR.md](docs/EDITOR.md)).
- An MCP server (`tools/neon-mcp`) so AI agents such as Claude Code, Claude
  Desktop, OpenAI Codex, and WorkBuddy can create and edit NEON scenes. See
  [docs/AGENTS.md](docs/AGENTS.md).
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
- **Third-party components** (Catch2, stb, Python/Qt packages, imported Khronos
  sample assets, etc.) stay under their own original licenses.

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for module boundaries and
[docs/CLI.md](docs/CLI.md) for the command reference.

## Requirements

- CMake 3.20 or newer
- A C++20 compiler with thread support
- Linux x64 or Windows x64
- `clang-format` only when running the formatting script

Catch2 3.5.2 is vendored under `third_party/catch2` with its license. The engine
library itself has no third-party runtime dependency. The optional desktop editor
additionally requires Python 3.10+ and the packages in
`tools/neon-editor/requirements.txt`; see [docs/EDITOR.md](docs/EDITOR.md).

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

GitHub Actions runs the release build and CTest suite on Ubuntu and Windows for
pushes and pull requests. Tag `vX.Y.Z` to publish a stable GitHub release, or
`vX.Y.Z-*` (for example `v0.2.0-rc.1`) to publish a pre-release. The tag must
point to a commit containing `.github/workflows/build-and-release.yml`; the
workflow builds the engine, editor, and MCP server for Windows x64 and Linux x64
and packages standalone executables with documentation and licenses (no source
code). The editor and MCP tests run in the same pipeline. No tag or release is created by the normal branch build. See
[docs/RELEASES.md](docs/RELEASES.md) for the complete release procedure.

Debug, Release, and RelWithDebInfo presets are available as `debug`, `release`,
and `relwithdebinfo`. Set `NEON_WERROR=ON` during development to treat compiler
warnings as errors. Tests and samples can be controlled with
`NEON_BUILD_TESTS` and `NEON_BUILD_SAMPLES`.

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

## Known limitations

- No GPU rendering backend is configured; Vulkan execution cannot be validated
  in the current CPU-only environment. The desktop editor's 3D view is a CPU
  software renderer (flat-shaded boxes), not a GPU renderer.
- The physics foundation currently supports translated spheres, planes, distance
  constraints, and plane CCD. Angular dynamics, arbitrary shapes, sphere-sphere
  CCD, joints, soft bodies, vehicles, fluids, and particles remain roadmap items.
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
