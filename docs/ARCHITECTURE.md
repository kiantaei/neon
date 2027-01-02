# NEON Engine architecture

NEON is organized as a reusable C++ engine library (`neon_engine`), a CLI
executable (`neon`), a Catch2 test executable (`neon_tests`), and a small CPU
validation sample (`EngineValidation`). On top of that sits a Rust tooling layer —
the Tauri IDE (`neon-editor`), an MCP stdio server (`neon-mcp`) and the release
packager (`xtask`) — which drives the engine exclusively through its executable
and its JSON scene format. The engine never depends on the tooling, and the
tooling never re-implements engine behaviour.

## Implemented module boundaries

| Module | Responsibility | CLI surface |
| --- | --- | --- |
| `engine/core` | Types, assertions, logging, configuration, math, platform files/time/process queries | `neon doctor` |
| `engine/memory` | Lock-free stats, size-class recycling cache, segregated pools, coalescing free-list arena, growable linear/stack arenas, RAM/core auto-tuning (LowRam/Balanced/HighPerformance) — see `docs/MEMORY.md` | reported by diagnostics APIs |
| `engine/ecs` | Generation-checked entities, sparse-set component stores, views, and update systems | used by the validation sample |
| `engine/jobs` | Worker pool, futures, parallel loops, and dependency-aware task scheduling | exercised by `neon profile --cpu` |
| `engine/events` | Typed synchronous subscriptions with safe unsubscription | library API |
| `engine/resources` | Typed file resource loading, caching, metadata, reload, and handle lifetime | library API |
| `engine/serialization` | Strict JSON and little-endian binary serialization | JSON CLI reports |
| `engine/profiling` | Scoped CPU timings, process snapshots, JSON and CSV export | `neon profile --cpu` |
| `engine/physics` | Sphere/plane dynamics, sweep-and-prune broadphase, impulses, raycasts, constraints, plane CCD, telemetry | `neon physics profile` |
| `engine/scene` | Named ECS scenes, JSON save/load, validation, and scene management | `neon scene create`, `neon scene validate` |
| `engine/assets` | OBJ/glTF/GLB/image/WAV/font/scene inspection, import, cooked containers, and manifests | `neon assets import`, `validate`, `cook`, `list` |
| `engine/audio` | Procedural CPU synthesis, stereo spatial mixing, buses, occlusion, reverb, telemetry, and WAV export | `neon audio test`, `neon audio profile` |
| `engine/ai` | Typed-blackboard behavior trees, grid A*, and crowd separation/steering with walkability checks | `neon ai test`, `neon ai profile` |
| `tools/neon-cli` | Headless command dispatcher, interactive terminal dashboard, and test-runner integration | `neon dashboard`, `neon --help` |
| `tools/neon-editor` | Retired PySide6 inspector, kept only as a reference for the Rust rewrite | not shipped |
| `crates/neon-core` | Dependency-free Rust model: project, scene, text buffer, highlighting, viewport projection, MCP tool surface, zip writer, theme | used by `neon-editor`, `neon-mcp`, `xtask` |
| `crates/neon-editor` | The Tauri IDE: code editor, 3D viewport, build console, MCP panel, command palette | `neon-editor [--project DIR]` |
| `crates/neon-mcp` | Model Context Protocol server over stdio, scoped to one project folder | `neon-mcp --project DIR` |
| `crates/xtask` | Release packager: `neon-<target>.zip` with executables and docs only | `xtask package --target linux-amd64` |

Views are synchronous and do not permit structural component changes during
iteration. Event publication is synchronous; payloads are borrowed for the
duration of the callback. Resource handles use shared ownership so cache
unloading does not invalidate live users. Behavior trees are reactive and retain
no per-node running memory between ticks. Crowd steering supplies separation and
axis-separated, swept grid walkability checks; it does not claim physical
agent-agent collision resolution or navmesh path following.

## Current non-goals and explicit seams

There is no GPU rendering backend, audio device backend, animation system,
networking stack, or scripting runtime in this checkpoint. AI is limited to
reusable behavior trees, grid A*, and local crowd steering; it does not include
navmesh generation, learned agents, or advanced decision making. The physics
module is a sphere/plane foundation; angular dynamics, arbitrary shapes, and
sphere-sphere CCD are not yet implemented. Asset cooking supports OBJ, glTF/GLB,
PNG/JPEG/HDR, WAV, NEON scene JSON, and basic font metadata; it does not yet
implement texture compression or the remaining format-specific importers. Those
are roadmap items, not silently simulated features. The profiler reports GPU
availability as unavailable, and the validation sample prints the same limitation.
Audio is likewise a CPU synthesis/mixing foundation: it does not open a playback
device or claim compressed-format streaming/environmental acoustic support. The
optional desktop editor is a CPU scene inspector with real CLI integration; it
does not provide a 3D viewport or GPU telemetry and is distributed as source.

The Rust crates mirror that rule: `neon-core` holds the model and the algorithms
(text editing, highlighting, projection, MCP dispatch) with unit tests, and the
binaries are thin shells over it — `neon-editor` paints and routes input,
`neon-mcp` speaks JSON-RPC, `xtask` writes archives.

The intended extension points are independent engine modules behind the same
library/CLI boundaries. New backends must provide real calculations or device
interactions and tests; status output alone is not considered an implementation.
