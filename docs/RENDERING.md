# NEON rendering pipeline

`neon-core::render` is the renderer the IDE viewport, the modeler preview, the
playable studio and the MCP `game_preview` tool all use. It runs on the CPU,
deterministically, with no GPU driver in the path — which is what lets CI prove
a frame on every platform before an archive is published.

The sample image in this document, [`images/showcase.png`](images/showcase.png),
is rendered by that renderer in CI on every push (`neon-showcase`, see below).
No pre-rendered asset, downloaded image or external tool is involved.

## The frame

```
meshes ──► world-space triangles ──► near-plane clip ──► project
                                                          │
                             per-thread row bands ◄────────┘
                                │  depth-only pass: nearest triangle per sample
                                │  shade pass: once per visible sample
                                │     ├─ shadow rays (BVH, sun disc → penumbra)
                                │     ├─ ambient occlusion (short hemisphere rays)
                                │     └─ GGX metal/dielectric + sky environment
                                ▼
                       linear HDR bands ──► tent-filter resolve
                                │
                                ├─ bloom: threshold → ¼-res blur → add
                                ▼
                     ACES tone map ──► sRGB encode ──► RGBA8 / PNG
```

Design points that matter for quality:

- **Hidden surfaces cost nothing.** Depth is resolved in a first pass with no
  lighting; shading runs once per visible sample, not per fragment of every
  triangle.
- **HDR until the end.** Bands accumulate linear floats, so bloom sees real
  highlight energy instead of clipped bytes, and tone mapping is applied once
  over the whole image.
- **Tent-filter resolve.** Averaging a supersample block with a box filter
  aliases on high-contrast edges; the separable tent weights samples by distance
  so silhouettes resolve smoothly.
- **Thresholded bloom** at quarter resolution: two 5-tap gaussian passes, which
  costs a few milliseconds and reads as glow rather than haze. Emissive
  materials above the threshold are what make neon light bleed onto neighbours.
- **Ray-traced soft shadows** fan over a small sun disc; penumbrae widen with
  distance from the occluder, and supersamples split the ray budget.
- **Ambient occlusion** dims indirect light only, so contact areas read as
  contact without darkening direct sunlight.

## Quality knobs

| `Settings` field | Meaning | Captures | Play mode |
| --- | --- | --- | --- |
| `sampling` | Supersamples per pixel (1–3) | 3 | 1 |
| `shadows` + `Light::shadow_samples` | Shadow rays per sample (shared across supersamples) | 4–6 | 4 |
| `ambient_occlusion` | AO rays per sample | 3–6 | 0 |
| `bloom` | Glare strength over the HDR image | 0.7 | 0.45 |
| `exposure` | Pre-tone-map multiplier | 0.7 | 0.7 |

Play mode turns AO off deliberately: shadow rays alone carry the contact
shading, and the 8 ms frame budget matters more than soft corners while playing.

## The sample CLI

```bash
cargo run --release -p neon-render --bin neon-showcase -- docs/images/showcase.png 1600 900
```

It prints what it did — resolution, triangle count, AO rays, bloom, milliseconds
— so a CI log shows the frame was really produced rather than copied. The CI run
that last refreshed `images/showcase.png` reported:

```text
rendered docs/images/showcase.png (1600x900, 23419 triangles, 6 AO rays, bloom 0.85) in 12215 ms
```

That is an offline-quality frame on a GitHub `ubuntu-latest` runner (release
build, thin LTO): 1600 x 900, three supersamples per pixel, six ambient-occlusion
rays, four shadow rays and two bloom octaves. Play mode is a different budget —
one supersample, no AO, weaker bloom — and is what the IDE's 640 x 360 preview
uses.

## The shared library (and what it is *not*)

`crates/neon-render` builds as `crate-type = ["rlib", "cdylib"]`, so a release
also ships `libneon_render.so` / `neon_render.dll`:

```c
/* ABI version 1 */
uint32_t neon_render_abi_version(void);
int32_t  neon_render_showcase(const char *png_path, uint32_t width, uint32_t height);
const char *neon_render_message(int32_t code);
```

One copy of the renderer for the engine, tools and plugins; smaller binaries;
and a stable C ABI to load from the C++ engine when the GPU work lands.

**Be accurate about the performance claim:** a DLL does not raise FPS. The
frame costs what the shading costs. What actually moves the needle here is
`[profile.release]` (`lto = "thin"`, `codegen-units = 1`), the BVH that makes a
shadow ray cost a handful of triangle tests instead of a scene walk, the
depth-first-then-shade band structure, and the play-mode preset dropping AO and
bloom work. Loading the renderer dynamically buys build time, package size and a
single shared instance — not frames per second.
