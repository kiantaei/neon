# Open-World Level Streaming — huge worlds that stay smooth on 8 GB laptops

A big map is split into square **chunks**. Only the chunks around the player stay loaded; the ones behind the player unload and free their memory. The world feels endless, but RAM only ever holds the neighbourhood — exactly what an 8 GB / integrated-GPU laptop needs.

This tutorial covers the whole flow: splitting a scene in the IDE, tuning the radii, the manifest format, and using the streamer in C++.

## The Streaming pane

Open the **Streaming** pane (activity bar or `Ctrl+Shift+P` → "Pane: Open-World Streaming — Chunked Levels").

- **Streaming settings** — chunk size, load/unload radii, per-update load budget, and resident caps. These are remembered in the IDE and written into the manifest when you save.
- **Split a big scene into chunks** — pick your open `.scene.json` (or type a project path) and hit **Split scene into chunks**. Every entity joins the chunk containing its position. Entities without a transform are skipped and reported. The original scene is untouched.
- **Residency preview** — type a player X/Z and see, per chunk, whether it loads now, waits in the budget queue, or stays unloaded.

Splitting writes plain native files under `assets/world/`:

```
assets/world/
  world.json                  <- the manifest (neon.world v1)
  chunk_0_0.scene.json
  chunk_-1_0.scene.json
  ...
```

These are ordinary `neon.scene` files plus one JSON manifest — no web anything. The native export's **Open-world streaming chunks** system ships `assets/world/` beside the exe; untick it to leave the chunks out.

## How loading works (the three low-spec rules)

1. **Hysteresis.** A chunk loads when its centre comes within `load_radius` of the player, but only unloads when it drifts beyond the larger `unload_radius`. Walking back and forth across a border therefore never thrashes loads/unloads. Defaults: load 96 m, unload 144 m, chunk 64 m — roughly a 3×3 fully-loaded neighbourhood.
2. **Budget.** At most `max_loads_per_update` chunks activate per update (default 2), nearest first, and at most `max_entities` entities / `max_resident_chunks` chunks stay resident (0 = unlimited). A teleport or a fast vehicle fills in over a few frames instead of hitching for seconds.
3. **Nearest-first.** Pending chunks activate closest-to-player first, so the area you can see fills in before the periphery.

Tuning hints for 8 GB laptops: keep chunk size 32–64 m, load radius around 1.5× the chunk size, unload radius ≥ 1.5× the load radius, and raise `max_loads_per_update` only if distant pop-in bothers you more than the occasional fill-in frame.

## The manifest (`neon.world` v1)

```json
{
  "format": "neon.world",
  "version": 1,
  "chunk_size": 64,
  "load_radius": 96,
  "unload_radius": 144,
  "max_loads_per_update": 2,
  "max_entities": 20000,
  "max_resident_chunks": 0,
  "chunks": [
    { "x": 0, "z": 0, "scene": "assets/world/chunk_0_0.scene.json" },
    { "x": -1, "z": 0, "scene": "assets/world/chunk_-1_0.scene.json",
      "placements": [ { "prefab": "tree", "position": [10, 0, 20], "yaw": 0.5, "scale": 1.0 } ] }
  ]
}
```

Each chunk references a scene file and/or inline prefab placements. Scene paths resolve relative to the manifest folder. The loader rejects a wrong format/version, duplicate chunk coordinates, and chunks with neither a scene nor placements.

## Using it in C++

```cpp
#include "scene/streaming.h"

neon::scene::WorldStreamer streamer;              // defaults: 64 m chunks
std::string error;
if (!neon::scene::load_world_manifest(streamer, "assets/world/world.json", &error)) {
    // handle error
}
streamer.attach_scene(&scene);
streamer.set_prefab_library(&prefabs);            // needed only for placements

// Once per frame (or per fixed step):
auto result = streamer.update(player_position);
// result.loaded_now / unloaded_now / pending / resident_entities feed your HUD or profiler
```

- `update()` unloads far chunks, sheds any over-budget residents (farthest first), then activates wanted chunks nearest-first within budget.
- `activate_chunk()` / `deactivate_chunk()` force residency (teleports, pre-warming). Loading is synchronous on the calling thread, bounded per update; for background IO, pre-warm with `jobs::JobSystem` and call `activate_chunk()` yourself.
- Failed activations roll back completely — no partial entities — and are not retried every frame.
- Every spawned entity carries a `StreamedChunk{coord}` tag component, so tools can tell streamed content apart.
- `split_scene_into_chunks(scene, "assets/world", 64.0)` does at runtime what the IDE pane does.

The shipped **Night Run** game uses the same rules for its city: blocks are grouped into chunks, `Game::active_buildings()` holds only resident buildings, and the renderer rebuilds its building meshes only when residency changes (`stream_stats().revision`).

## Troubleshooting

- **Chunks pop in at the edge.** Raise `load_radius` (and keep `unload_radius` larger), or lower `max_loads_per_update` pressure by shrinking the chunk size so more, smaller chunks fill in sooner.
- **Memory still climbs.** Lower `max_entities` / set `max_resident_chunks`, and check that `update()` is actually called with the player position each step.
- **Nothing loads.** Confirm `assets/world/world.json` exists, its `scene` paths are relative to the manifest folder, and `attach_scene()` was called before `update()`. `streamer.last_error()` and `state(coord)` (Unloaded/Resident/Missing) pinpoint bad files.
- **Split skipped entities.** Only entities with a transform can be placed; add transforms in the scene editor and split again.
