# Visual Shader Graphs — Tutorial

Build water, lava, glow, glass, and stylized materials by connecting nodes
instead of writing shader code. Open the **Shader Graphs** pane in the IDE
(activity bar icon, or the command palette entry *Pane: Shader Graphs*),
drag nodes onto the canvas, wire output ports into input ports, and watch
the material preview update live. Everything is fully customizable: every
node has editable parameters, every graph has editable defaults, and you can
save as many graphs as your game needs.

A shader graph compiles to the native PBR material the engine already
understands — base colour, roughness, metallic, clearcoat, emissive strength,
and one of the built-in surface patterns. There is no shader code, no web
assets, and no extra GPU programs: each graph is just a handful of cheap
procedural nodes evaluated per shaded point, so it stays light on integrated
GPUs (Radeon 610M-class hardware and 8 GB laptops included).

## Where graphs live

Saved graphs are plain JSON files:

```
logic/shaders/<id>.shadergraph.json
```

For example `logic/shaders/water.shadergraph.json`. The id in the file name
must match the graph's `"id"` field. On export, tick the **Visual Shader
Graphs** system in the export chooser and the whole `logic/shaders/` folder
ships beside the exe, exactly like your other logic and media files.

## Using a graph in your game

Reference a graph from a level block in `level.neon.json`:

```json
{
  "kind": "solid",
  "shader_graph": "water",
  "position": [0, 0, 0],
  "size": [6, 1, 6]
}
```

The runtime loads every `logic/shaders/*.shadergraph.json` at startup,
compiles the named graph at the block's centre, and uses it as the block's
material. Explicit per-block fields (`color`, `roughness`, `metallic`,
`clearcoat`, `emissive`, `pattern`) still win over the graph when present —
use them for small per-block tweaks on top of a shared graph.

The C++ engine renderer understands the same format: a scene material may
carry `"shader_graph": { ... }` (an inline graph object) or
`"shader_graph": "logic/shaders/water.shadergraph.json"` (a file path).

## The presets

The pane ships six starting points — pick one from the preset list, then
make it yours:

| Preset | What it does |
| --- | --- |
| **Water** | Noise-driven mix between deep and shallow blue, wave-driven roughness, clearcoat 0.9, asphalt micro-pattern. |
| **Lava** | Voronoi cracks: dark crust with glowing hot seams (emissive from the crack edges). |
| **Glow** | Fresnel rim multiplied by a cyan tint feeding emissive — energy shields and neon edges. |
| **Glass** | Pale tint mixed toward fresnel, very low roughness, full clearcoat. |
| **Stylized** | Noise shaped by a power curve into a two-colour ramp, grid-tile pattern — flat-shaded game look. |
| **Blank** | A single Output node plus the graph defaults. The clean starting point for your own graphs. |

## The node catalogue

Drag a node from the palette, then edit its parameters in its card. Click an
output port, then click an input port to wire them; click a wired input port
again (or re-wire it) to replace the edge. Press Esc to cancel a pending
wire.

| Node | Inputs | Outputs | Parameters | Notes |
| --- | --- | --- | --- | --- |
| Constant | — | `value` | `value` | A fixed scalar. |
| Colour | — | `rgb` | `rgb` | A fixed [r,g,b] colour. |
| Time | — | `t` | — | Seconds since the game started (animated effects). |
| Noise | `scale`, `offset` | `value` | `scale`, `offset`, `octaves` | Smooth value noise (fBm, max 6 octaves). |
| Voronoi | `scale`, `offset` | `value`, `edge` | `scale`, `offset` | Cell distance (`value`) and crack edges (`edge`) — lava seams. |
| Wave | `scale`, `speed` | `value` | `scale`, `speed` | A moving sine wave — water ripple timing. |
| Checker | `scale` | `value` | `scale` | 0/1 checkerboard. |
| Grid | `scale`, `width` | `line`, `cell` | `scale`, `width` | Grid lines plus a per-cell random value. |
| Ramp | `t`, `a`, `b` | `rgb` | `t`, `a`, `b` | Colour gradient between `a` and `b` at `t`. |
| Mix | `a`, `b`, `t` | `value` | `a`, `b`, `t` | Blend two values (scalars or colours). |
| Multiply | `a`, `b` | `value` | `a`, `b` | Multiply two values (colours promote). |
| Add | `a`, `b` | `value` | `a`, `b` | Add two values (colours promote). |
| Power | `base`, `exp` | `value` | `base`, `exp` | `base ^ exp`, exp clamped to 0–16. |
| Clamp | `value`, `min`, `max` | `value` | `value`, `min`, `max` | Bound a value (e.g. wave → roughness range). |
| Fresnel | `power` | `value` | `power` | View-angle rim factor — glass and glow edges. |
| Output | `base_color`, `roughness`, `metallic`, `clearcoat`, `emissive` | — | — | The material sockets. One per graph. |

Rules that keep graphs cheap and predictable:

- **Unwired inputs use the node's parameter** (or its built-in default).
  A Mix with only `a` wired and a `b` parameter set still works.
- **Scalars promote to colours** when mixed/multiplied/added with a colour,
  so a tint × fresnel stays coloured instead of greying out.
- **Outputs are clamped**: roughness 0.02–1, metallic/clearcoat 0–1,
  emissive 0–64, colour channels 0–64. HDR emissive above 1.0 feeds bloom.
- **Cycles are tolerated at compile time** (treated as unwired) but flagged
  in the Issues list — fix them so the graph means what you intend.
- Caps: at most 128 nodes and 256 edges per graph.

## Graph defaults and pattern

The header fields (id, name, base colour, roughness, metallic, clearcoat,
emissive, pattern) are the material used for any Output socket you leave
unwired. The **pattern** picks one of the engine's built-in surface patterns
(solid, asphalt, grid tile, …) — micro-detail a graph would be wasteful to
compute per pixel. The **preview time** field scrubs animated nodes (wave,
time) in the live preview.

## The live preview

The pane compiles the graph as you edit and shows:

- the compiled material values (colour, roughness, metallic, clearcoat,
  emissive, pattern),
- the validation issues (missing nodes, bad ports, cycles, caps), and
- a 24×24 ground-plane preview painted from the actual compile, with
  emissive added so glow and lava seams read correctly.

The same compile runs in the IDE viewport, in the exported game, and in the
C++ engine renderer — identical rules implemented in Rust
(`crates/neon-core/src/shadergraph.rs`) and C++
(`engine/render/shader_graph.cpp`).

## Performance notes (integrated GPUs)

- A graph is evaluated per shaded pixel with memoised node values; typical
  presets use 5–9 nodes. Keep graphs small and they cost less than a texture
  fetch.
- Noise defaults to 3 octaves (max 6). Voronoi checks a 3×3 neighbourhood.
- Prefer graph defaults + the built-in pattern for static detail; reserve
  nodes for colour/roughness/emissive variation you can see.
- If a scene with graphs stutters, check the Profiler pane — the Low-Spec
  Auto-Tuner can tighten render scale and shadow budgets automatically.

## Troubleshooting

- **"graph has no Output node"** — add an Output node; nothing renders from
  a graph without one (the defaults are used instead).
- **Wiring does nothing** — click an *output* port first (right side of a
  node card), then the input port. Esc cancels. Re-wiring an occupied input
  replaces its edge.
- **Block ignores the graph** — check the block's `"shader_graph"` id matches
  a file in `logic/shaders/`, and that explicit `color`/`roughness`/… fields
  on the block aren't overriding the sockets you wired.
- **Export missing graphs** — tick **Visual Shader Graphs** in the export
  chooser; excluding it drops `logic/shaders/` even when Logic is ticked.
- **Preview looks flat** — the preview ground plane is up-facing; side-face
  patterns (dominant-axis planes) appear on the actual geometry.
