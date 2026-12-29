# CLI reference

All commands are headless and return nonzero on invalid usage or failure.

```text
neon --version
neon doctor
neon doctor --json
neon profile --cpu
neon profile --cpu --json
neon profile --cpu --csv
neon physics profile
neon physics profile --json
neon scene create CityTest ./CityTest.scene.json
neon scene validate ./CityTest.scene.json --json
neon model create box ./box.glb
neon model info ./assets/models/Duck.glb --json
neon model import ./assets/models/Duck.glb ./duck.obj --json
neon render ./assets/Showcase.scene.json --out ./showcase.png --width 640 --height 360 --samples 8 --json
neon assets validate ./tests/data --json
neon assets import ./tests/data --output ./imported
neon assets cook ./tests/data --output ./cooked --manifest ./assets.manifest.json
neon assets list --manifest ./assets.manifest.json --json
neon audio test --output ./audio-test.wav --seconds 1
neon audio profile --json
neon ai test --json
neon ai profile --json
neon dashboard
neon dashboard --json
neon test
neon test --all
neon --help
```

- `doctor` reports the actual compiler, CMake version, OS, logical CPU count,
  load, process memory, working directory, logger level, and tracked allocator
  bytes. `--json` emits a machine-readable document.
- `profile --cpu` runs real ECS and worker-pool workloads while recording scoped
  timings. It prints a terminal table, CSV, or JSON. GPU status is explicitly
  unavailable because no GPU backend is configured.
- `physics profile` runs a real 64-sphere/plane simulation for 120 steps and
  reports frame time, active bodies, contact pairs, broadphase/narrowphase work,
  solver passes, CCD checks/hits, penetration, memory, and CPU profile data.
  `--json` emits the telemetry and profile as one machine-readable document.
- `scene create <name> [path]` writes a real JSON scene with a root entity.
  The default path is `<name>.scene.json`; existing files require `--force`.
  `--json` reports the created path and entity count.
- `scene validate [path]` loads and validates a scene, reporting duplicate or
  missing names/transforms and non-finite values. The default path is
  `scene.json`; `--json` provides a machine-readable validation result.
- `assets validate [path]` validates a file or recursively validates a directory.
  The default path is `assets`. Supported files are OBJ, glTF/GLB, PNG/JPEG/HDR,
  WAV, NEON scene JSON, and TrueType/OpenType metadata. Unsupported files in a
  directory are reported as skipped; malformed supported files are errors.
  `--json` emits processed assets, skips, and errors.
- `assets import <path> [--output dir]` copies supported files and their local
  dependencies into an import tree. The default output is `imported`; existing
  manifests are loaded and updated. Dependencies must remain inside the source
  file's directory so relative references remain valid.
- `assets cook <path> [--output dir] [--manifest path]` writes versioned
  `.neonasset` containers. OBJ payloads are packed with deduplicated vertices and
  triangle indices; other supported payloads retain their source bytes. The
  default output is `cooked`, and the default manifest is
  `assets.manifest.json` in the project root.
- `assets list [--manifest path] [--json]` lists manifest records without
  modifying them.
- `model create <shape|interceptor|runner> <out.obj|out.glb>` generates a procedural
  mesh or the built-in interceptor/runner car and writes `.glb` (default material
  factors for simple shapes) or `.obj` (merged positions/normals/triangles).
  Options: `--size`, `--height`, `--segments`, `--rings`, `--seed`,
  `--style hills|mountains|dunes|islands`, `--json`.
- `model info <file.glb|file.obj> [--json]` loads a model through the real GLB/OBJ
  loaders and reports vertices, triangles, submesh count (for `.glb`), and world-space
  bounds (`bounds_min`, `bounds_max`).
- `model import <src.glb|src.obj> <dst.glb|dst.obj> [--json]` imports geometry and
  merges all submeshes into one mesh, exporting to `.obj` or `.glb`. When writing
  `.glb`, it writes a single mesh with default material (baseColor textures and
  per-submesh materials are not preserved). Prefer keeping the original `.glb` for
  textured rendering; use `model import` for geometry conversion/OBJ export.
- `render <scene.json> [--quality preview|extra_high|ultra] [--time HOUR] [--vulkan] [--out f.png] [--width N] [--height N] [--samples N] [--json]`
  ray-traces a `neon.render` or `neon.scene` JSON file and writes a PNG.
  The CLI defaults to CPU rendering. Use `--vulkan` to try GPU rendering first.
  `--width`, `--height`, and `--samples` override the document's `settings`.
- `audio test [--output path] [--seconds seconds] [--json]` synthesizes a real
  spatial stereo buffer and writes 16-bit PCM WAV. The default output is
  `neon_audio_test.wav`; duration must be in `(0, 30]` seconds. JSON includes
  measured RMS, peak, clipping, mix time, and telemetry. No audio device is opened.
- `audio profile [--json]` benchmarks 32 procedural sources across 120 stereo
  buffers and reports measured mix time, frames, RMS/peak, clipping, and CPU
  profile data. It also does not open an audio device.
- `ai test [--json]` executes a real behavior-tree sequence and an A* query around
  blocked cells. It reports the behavior status, action count, path length, and
  expanded-node count; a failed check returns nonzero.
- `ai profile [--json]` benchmarks 32 A* queries on an obstacle grid and 60 crowd
  steering steps for 16 agents. JSON includes path/expansion telemetry, crowd
  collision-avoidance counts, and measured CPU profile data. This is CPU AI
  foundation profiling, not a learned-agent or navmesh benchmark.
- `dashboard [--json]` opens the interactive C++ editor-style terminal. It
  supports scene new/load/save/validate/entity commands, asset/audio/AI/CPU
  commands, `run <command>`, full history, and `quit`. `--json` prints a
  non-interactive scene/capability snapshot instead of starting the input loop.
- `test` locates the `neon_tests` executable beside `neon` and runs the complete
  Catch2 suite. `--all` is accepted as an explicit request for that same complete
  suite. Build with `NEON_BUILD_TESTS=ON` first.

The optional desktop editor is launched with `python tools/neon-editor/main.py`;
see `docs/EDITOR.md`. Planned project, remaining asset formats, general
simulation, renderer, audio-device, and advanced-AI commands
will be added only with working implementations and documented exit behavior.

## Adding a 3D model (.glb) to a NEON project

### 1. Prepare and place the `.glb`

- `.glb` is binary glTF 2.0. NEON's loader (`render::load_glb_file` /
  `render::decode_glb` in `engine/render/glb_io.cpp`) supports GLB 2.0 JSON/BIN chunks,
  embedded buffers, data URIs, external `.bin` buffers, node TRS/matrix hierarchies
  (baked into world-space geometry per submesh), PBR metallic/roughness factors, and
  embedded baseColor and emissive textures.
- Prefer a **self-contained `.glb`** (buffers and textures embedded). If a `.glb` or
  `.gltf` references external `.bin` files or image files, those are resolved relative
  to the model's directory and must travel with it. `assets import` only copies
  dependencies located inside the model's own source directory; external dependencies
  outside it fail the import.
- Put the file in your project, e.g. `assets/models/MyModel.glb`. Sample GLBs are already
  in `assets/models/` (`Duck.glb`, `DamagedHelmet.glb`, `CesiumMilkTruck.glb`, `ToyCar.glb`,
  `BoxAnimated.glb`, `NeonInterceptor.glb`, `NeonRunner.glb`).

### 2. Validate, inspect, and optionally import/cook

Run from the project root (or pass absolute paths):

```bash
neon model info assets/models/MyModel.glb --json
neon assets validate assets/models/MyModel.glb --json
neon assets import assets/models/MyModel.glb --json
neon assets cook assets/models/MyModel.glb --json
```

- `assets import` copies the `.glb` (and any valid local dependencies) under `imported/`
  by default (e.g. `imported/assets/models/MyModel.glb`), preserving the relative
  directory structure, and updates `assets.manifest.json` in the working directory.
  Use `--output <dir>` and `--manifest <path>` to override.
- `assets cook` writes a `.neonasset` container to `cooked/` (e.g.
  `cooked/assets/models/MyModel.glb.neonasset`). For `.glb` inputs the cooked container
  retains the original source GLB bytes.
- Important: `neon render` and the OpenGL loader read **`.glb` files directly**, not
  `.neonasset` containers. Importing/cooking is for the asset manifest/build pipeline;
  referencing the `.glb` path in render JSON is what displays it.

### 3A. Display with the CPU ray-tracer (`neon render`)

#### Format A: `neon.render` render-scene JSON (recommended for rendering)

Create `MyRender.render.json` (see `assets/Showcase.scene.json` for a full example):

```json
{
  "format": "neon.render",
  "settings": { "width": 640, "height": 360, "samples_per_pixel": 4 },
  "camera": { "position": [4, 3, 6], "target": [0, 1, 0], "fov_y_deg": 50 },
  "lights": [
    { "type": "directional", "direction": [-0.45, -0.85, -0.35], "intensity": 2.6, "color": [1, 0.96, 0.9] }
  ],
  "meshes": [
    {
      "glb": "assets/models/MyModel.glb",
      "transform": { "position": [0, 0, 0], "rotation_deg": [0, 30, 0], "scale": [1, 1, 1] }
    },
    { "shape": "plane", "size": 30, "material": { "albedo": [0.15, 0.16, 0.2], "roughness": 0.8 } }
  ]
}
```

Render it:

```bash
neon render MyRender.render.json --out my_model.png --width 640 --height 360 --samples 8 --json
```

Renderer details to know (`engine/render/model_io.cpp`, `transform_from_json`, `load_render_scene`):

- Paths: `"glb"` paths are resolved relative to the **current working directory**
  (or pass an absolute path). Running from the repo/project root makes
  `"assets/models/MyModel.glb"` work directly.
- Transforms: `transform_from_json` reads **`position` `[x,y,z]`**, **`scale` `[x,y,z]`**,
  and **`rotation_deg` `[x,y,z]`** (Euler degrees). Quaternion `"rotation": [x,y,z,w]` is
  **ignored** here — use `rotation_deg` for `neon render` inputs. Use uniform `scale`
  (or avoid large non-uniform scale on rotated meshes) since the matrix is built as
  `translation * scaling * rotation_euler`.
- GLB primitives retain their own materials, vertex colors and embedded base color,
  normal and emissive maps. The renderer uses repeating UVs with bilinear filtering.
  A JSON material override replaces the imported materials. Set `indirect_diffuse`
  to true in settings to enable one diffuse bounce and emissive mesh lighting.
  Extra High enables both automatically. Multi-sample renders filter indirect light
  using depth, surface normals and albedo. The CLI reports bounce ray counts.
- Camera settings work in both renderers. Set `position`, `target` and `up` to aim
  the camera, or use `rotation_deg` for pitch, yaw and roll in degrees. Rotation
  takes precedence over target and up. Perspective uses `fov_y_deg`. For an
  orthographic view, set `"projection": "orthographic"` and `orthographic_size`
  to half the visible height. Set `near_clip` and `far_clip` in world units.
- **Lighting and quality.** Open `assets/Solstice.scene.json` in the IDE, then
  choose **View → Render settings** to pick the lighting, device and quality
  for a still image. The editor writes a PNG next to the scene and opens it
  for review. Preview uses 720p and 4 samples per pixel. Extra High uses 1080p
  and 16 samples. Ultra uses 1080p, 32 samples, ACES tone mapping and up to
  eight reflection bounces. Extra High and Ultra enable a diffuse bounce.
  Width, height and sample overrides take precedence over quality presets.
  In C++ use `GraphicsSettings::for_preset(GraphicsQualityPreset::Ultra).apply_to(scene.settings)`
  in the `neon::render` namespace. These presets target still renders.
- Set `settings.time_of_day` in the scene or pass `--time` to override it for
  one render. Solar hours range from 0 to 24, including fractions. Midnight is
  0 or 24, sunrise is 6, noon is 12 and sunset is 18. The procedural sky
  replaces directional lights with sun and moon lighting and keeps local lights.
  Omit both time settings to use the original lights and sky. Rotate the sky
  with `settings.sky_rotation_deg` and vary `settings.cloud_cover` from 0 to 1.
  Clouds tint the sky and attenuate sunlight globally. They do not project
  individual moving shadows. The moon follows a stylized low orbit.

  ```sh
  neon render assets/Solstice.scene.json --vulkan --quality ultra --time 12 --out noon.png --json
  neon render assets/Solstice.scene.json --vulkan --quality ultra --time 0 --out midnight.png --json
  ```

  Solstice rendered at 960 × 540 with 32 samples per pixel on an AMD Radeon 610M.

  | Noon | Moonlight |
  | --- | --- |
  | ![Noon sun and reflections](../README-previews/Solstice-Noon.png) | ![Moonlit colonnade](../README-previews/Solstice-Moon.png) |

- The CLI checks for GLB and OBJ files beside the scene before trying the working
  directory. Build with Vulkan headers, the loader and glslang to use `--vulkan`.
  The renderer prefers discrete Vulkan 1.1 compute GPUs and falls back to CPU
  rendering if Vulkan is unavailable or dispatch fails. Use `--json` to check
  the backend and GPU status. Vulkan supports embedded GLB color, normal and
  emission maps, soft shadows, reflections and up to 256 samples per pixel.
  Vulkan samples each light once per surface sample. The CPU renderer supports
  additional samples with `--shadow-rays`. For a CPU comparison, omit `--vulkan`.
  The Vulkan pipeline cache is stored in the user's
  local cache directory and checked against the GPU and driver before reuse.
- Auto framing: in a `neon.render` document, if `"camera"` or `"lights"` are omitted, no
  auto-light/auto-frame is added by `load_render_scene` (only `render_scene_from_document`
  adds a default sun and auto-frames the camera), so specify camera and lights in
  `neon.render` JSON.

#### Format B: `neon.scene` document (scenes created by `neon scene create` or MCP)

Entities can carry a `"mesh": {"glb": ...}` object; `neon scene validate` accepts and
preserves it. `render_scene_from_document` renders all entities that have a `"mesh"`
object and ignores plain entities. Minimal working scene (`settings` must be present
as an object — omitting `"settings"` fails with `render settings must be a JSON object`):

```json
{
  "format": "neon.scene",
  "version": 1,
  "name": "ModelScene",
  "settings": { "width": 640, "height": 360, "samples_per_pixel": 4 },
  "entities": [
    {
      "handle": "1",
      "name": "root",
      "transform": { "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1] }
    },
    {
      "handle": "2",
      "name": "duck",
      "transform": {
        "position": [0, 0, 0],
        "rotation": [0, 0, 0, 1],
        "rotation_deg": [0, 45, 0],
        "scale": [1, 1, 1]
      },
      "mesh": { "glb": "assets/models/Duck.glb" }
    }
  ]
}
```

```bash
neon scene validate ModelScene.scene.json --json
neon render ModelScene.scene.json --out model_scene.png --json
```

Details:

- Include `"settings"` (`{}` is valid and uses defaults 640x360). If `"camera"` or
  `"lights"` are omitted, `render_scene_from_document` adds a default directional sun
  and frames the mesh bounds automatically.
- `entity["transform"]` replaces `mesh["transform"]`, and `transform_from_json` only
  reads `position`, `scale`, `rotation_deg`. Keep the quaternion `"rotation"` field for
  scene validation (`Scene::load_json` expects a 4-element `rotation`), and add
  `"rotation_deg"` (extra transform keys pass validation, as tested) if you want the
  rendered model rotated.
- MCP tools do not expose a `mesh` parameter on `scene_add_entity`; add entities with
  `scene_create`/`scene_open` + `scene_add_entity` first (strict scene-first order), then
  set `"mesh"` on the entity in the JSON file (or write the `neon.render` JSON directly).

### 3B. Display with textures in OpenGL (`neon_night_run`)

`tools/neon-editor` draws entities as boxes only, and the CPU ray-tracer does not sample
baseColor textures. For **textured GLB rendering**, use the OpenGL sample game
`neon_night_run` (`game/gl_renderer.cpp`), which loads each `.glb` via
`render::load_glb_file`, uploads every submesh with its own baseColor and emissive
textures, and draws it with lighting and shadows.

**Without code changes (model swap via `--asset-dir`):**

`GlRenderer::load_assets` loads seven fixed filenames from `--asset-dir` and **fails
if any of the seven is missing**. To display your model by replacing a slot, copy the
existing `assets/models` folder and overwrite one file with yours (keep its slot
filename), e.g. replace `Duck.glb`:

```bash
cp -r assets/models my_models
cp /path/to/MyModel.glb my_models/Duck.glb

# Playable window using the custom asset dir:
./build/dev/RelWithDebInfo/neon_night_run --asset-dir my_models

# Offscreen OpenGL screenshot (runs a fixed-step loop, saves a PNG, and exits):
./build/dev/RelWithDebInfo/neon_night_run --capture my_model.png --showcase --frames 10 --width 1280 --height 720 --asset-dir my_models
```

(Windows paths shown earlier in this doc apply too: run `build\dev\RelWithDebInfo\neon_night_run.exe ...`.)

Scale and placement caveat (verified in `game/gl_renderer.cpp`): `load_assets` computes
`model.offset`, `model.base_yaw`, and `model.fit_scale` from the GLB bounds and the
`target_size`/`mode`/`ground_pivot` arguments, **but the current draw loop passes
`item.mat` directly to the `uModel` uniform and never reads those fields**. Your swapped
model therefore renders at its own GLB vertex scale and position (node transforms are
already baked into vertices by `glb_io`) multiplied only by the slot's `item.mat`
transform. For example, the `DamagedHelmet` landmark uses
`translation({-22.0, 2.6, -22.0}) * rotation_axis({0,1,0}, t*0.25) * scaling({1.8,1.8,1.8})`,
and the `Duck` landmark uses `translation({-28.5, 0, -17.0}) * ... * scaling(1.7)` in
the plaza (near the central landmarks, visible in `--showcase` mode). Pick a swap slot
whose location/scale suits your model, or normalize the model's transform in code below.

**Permanent custom model slot (requires rebuilding `neon_night_run`):**

1. Add a field to `LoadedAssets` in `game/gl_renderer.h` (next to `GpuModel duck;`):
   `GpuModel my_model;`
2. Add a load call in `GlRenderer::load_assets` (`game/gl_renderer.cpp`), chained into
   the `return` with `&&`:
   `load("MyModel.glb", assets.my_model, 2.0f, 3, true)` — arguments are
   `(filename, GpuModel&, target_size, mode, ground_pivot)`. `load` uploads every
   submesh (`model.meshes`) with its baseColor/emissive textures and fills `offset`,
   `base_yaw`, `fit_scale` (though, per above, `render` currently uses only `item.mat`).
3. Draw it in `GlRenderer::render` where `items` is built (alongside `assets.helmet` and
   `assets.duck` landmarks), setting position and scale explicitly in `item.mat` (and
   compensating for any non-zero model origin yourself if needed):
   ```cpp
   const float fit = assets.my_model.fit_scale > 0.0f ? assets.my_model.fit_scale : 1.0f;
   const math::Mat4 place =
       math::Mat4::translation({10.0f, 0.0f, -10.0f}) *
       math::Mat4::rotation_axis({0, 1, 0}, 0.5f) *
       math::Mat4::scaling({2.0f * fit, 2.0f * fit, 2.0f * fit}) *
       math::Mat4::translation(assets.my_model.offset);
   items.push_back({&assets.my_model, place, {}, {}, false, 1.0f});
   ```
   `DrawItem` fields are `{const GpuModel* model, math::Mat4 mat, math::Vec3 tint,
   math::Vec3 emissive, bool override_mat, float scale}` (`{}` uses per-mesh material
   factors; `override_mat=false` keeps GLB materials and textures). The model is drawn in
   both the shadow pass and the main lit pass with its uploaded textures. Rebuild the
   game target and run with `--asset-dir` pointing to a folder containing all eight
   `.glb` files (or place `MyModel.glb` in `assets/models`).
