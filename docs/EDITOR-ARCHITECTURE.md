# NEON IDE architecture — presentation, viewport and agents

This document is the architecture review for the IDE's performance-critical paths:
how a frame is decided, produced and presented, how the game viewport lives inside
an editor panel without costing the UI its responsiveness, and how AI tooling
(MCP and Codex) is threaded through that frame loop without ever sitting inside it.

It describes what the code does **today** (GPUI as the presentation core) and the
seam that makes replacing that core a one-directory change
(`crates/neon-editor/src/present/`).

## 1. Scope and support matrix

- Windows 10+ (x64), Linux X11 and Wayland (the two platforms the release
  pipeline builds and archives), macOS best-effort.
- One window per project; multiple OS windows are out of scope for v1.
- GPU: any `wgpu`-class backend the presentation core selects (Vulkan, Metal,
  D3D12); software fallback is a degraded mode, not a target.
- `neon-core` (model, buffers, scenes, MCP surface, renderer) carries **no**
  presentation types. The IDE owns presentation; the engine owns simulation.

## 2. Rendering pipeline

One presenter, two producers.

```
UI thread                                Engine thread
─────────                                ─────────────
input queue                              fixed 1/60 step, ≤4 catch-up
   ↓                                     raster into ring[3] HDR textures
dispatch → layout(dirty) → prepaint          ↓
   → paint (quads) → present seam        publish {slot, frame, sim_time}
                                             ↓ (atomic slot, no lock)
                        ┌───────────────► ViewportRing::acquire (try, never wait)
                        ▼
       FramePlan { size, damage, quads, viewport, stale }
                        ↓
              RenderCore::submit → batches → present
```

The frame is a `FramePlan`: surface size, merged damage rectangles, batched quads
in paint order, and the viewport stamp to composite. The presentation seam
(`present::RenderCore`) turns that into backend work. Quadratic behaviour is
avoided by construction: quads are grouped by `(layer, atlas)` before they reach
the core, so the editor never issues per-widget state changes.

**Frame scheduling is tri-state, not a 60 Hz loop.** `present::RepaintScheduler`
answers "is a frame worth producing?":

| State | Trigger | Cadence |
| --- | --- | --- |
| Idle | No input, no animation, no stream, viewport stopped | 0 frames/s |
| Interactive | Input, transition, AI stream, play | vsync, coalesced |
| Delayed | Caret blink, debounce timer | `RepaintHint::After(d)` |

A caret blink is a single small damage rect every 500 ms, not 60 full frames per
second — `present::BLINK_PERIOD` and one `DamageTracker::add` call.

## 3. Retained vs immediate

| Surface | Mode | Reason |
| --- | --- | --- |
| Dock layout, tabs, splitters | Retained | Persistent geometry, drag state, hit-test identity |
| Text buffers, selection, folds | Retained | Incremental edits, stable offsets, undo, IME anchoring |
| Viewport panel | Retained | Owns a foreign render target and a state machine |
| Command palette, tooltips, hover | Immediate | Lifetime is one interaction; nothing to persist |
| Inspector rows | Immediate + id-keyed state | Rows reorder; identity must be the entity, not the call index |

The rule that keeps the two honest: **the model is the only source of truth.**
Retained nodes hold identifiers, not values. Immediate widgets read the model
during paint and emit commands by id, so a row that disappears between frames can
never make a click land on the wrong target — commands carry ids, not indices.

## 4. Component tree and event model

```
App
└─ Window (DPI, damage tracker, layer stack)
   ├─ Dock shell → sidebar panels | editor area (tabs) | right rail (agents)
   ├─ Layer: floating (palette, modals) — focus trap
   ├─ Layer: ghost (drag, hover preview) — never focused
   └─ Status bar
```

Phases per frame: dispatch → layout (dirty subtrees only) → prepaint (text
shaping, atlas lookup) → paint (quads + damage) → submit → present.

Keyboard routes in one fixed order: user keymap → command dispatch with context
predicates → focused widget's text handler → panel scope → global fallback.
Pointer hit-testing runs per layer, topmost first; the viewport captures the
pointer only while a look/drag gesture is active, otherwise events fall through
to chrome. Focus is retained tree state with explicit scopes and a capture stack
that `Esc` unwinds in order.

## 5. Embedded game viewport

The engine renders into a **ring of three textures**, never a queue. Publishing
overwrites the oldest unconsumed slot, so memory is constant and latency never
accumulates; staleness is visible in the status bar instead of being hidden in a
backlog. The compositor imports the newest slot as a sampled image and draws it
into the panel's scissor rect, with the colour-space boundary handled once (the
engine writes display-referred values; the compositor must not re-encode).

| State | Engine | UI |
| --- | --- | --- |
| Stopped | Idle, textures resident | Static, click to play |
| Playing | Fixed step, interpolated render | Live compose, input to game |
| Paused | Re-render on edit only | Badge, stepper |
| Step(n) | n steps then paused | Stepper buttons |
| Edit | Paused + live scene channel | Inspector edits stream in |

Responsiveness is protected by five mechanisms, not by hope: the engine thread
runs below UI priority; its budget is 8 ms and overruns immediately drop internal
resolution along the ladder 1.0 → 0.75 → 0.5 (`present::ViewportRing::note_frame_time`,
fast down, 30 good frames to climb back); occluded viewports do zero work;
over-budget frames are dropped rather than queued; and a watchdog pauses play
after repeated misses or a device-loss event.

## 6. MCP integration

- **Transport.** JSON-RPC over stdio for local servers (process isolation, OS
  backpressure, no ports), WebSocket for remote ones (bidirectional progress,
  cancellation, server-initiated requests). REST is rejected: it cannot express
  cancellation or server push, and would need SSE anyway.
- **Surfaces.** A context panel (roots, exposed resources, tool registry, token
  budget), palette commands (`mcp.restartServer`, `mcp.toggleTool`,
  `mcp.showTimeline`), and an activity strip in the status bar.
- **Lifecycle.** spawn → `initialize` → `tools/list` → idle, 15 s heartbeat,
  restart with backoff (1 s, 4 s, 15 s, then manual), every call audited by
  agent → tool → time.
- **Cancellation.** Soft timeout 10 s sends `notifications/cancelled`; hard
  timeout 60 s kills the process. Progress notifications are coalesced (newest
  per request) so a chatty tool cannot starve a frame.
- **Frame safety.** All I/O on blocking threads; results drain from a bounded
  queue once per frame. Terminal results are never dropped; progress is.

## 7. Codex integration

Chat rail, inline `Ctrl+K` command bar, palette commands. Outbound context packs
carry path, base content hash, line range, surrounding code and project rules.
Responses stream into a `ProposalBuilder` on the agent thread — **the token
stream never touches a buffer**. When the stream ends the proposal becomes an
ephemeral diff tab (not a document) validated against the base hash: applying goes
through the normal command layer as one undo group, and a stale base hash offers
a rebase instead of a silent overwrite.

| Path | Budget |
| --- | --- |
| Keystroke → glyph (AI never in this path) | ≤ 16 ms p95 |
| Submit → first token | ≤ 600 ms p50 |
| Last token → diff visible | ≤ 50 ms |
| Accept → applied | ≤ 20 ms for 5k lines |

## 8. Extension points

| Tier | Mechanism | Containment |
| --- | --- | --- |
| 0 | Declarative manifest: commands, keys, panels, themes, snippets | Data only; a bad manifest skips its contribution |
| 1 | WASM components for panels and text transforms | Fuel metering, 64 MB cap, no ambient FS, auto-disable after 3 traps |
| 2 | Out-of-process LSP / MCP servers | Own process, watchdog restart, kill switch |

Language features are tier 2 with one shared client path, which is also why MCP
and LSP feel the same to the UI: external process, eventual answer, cancellable
request, never a blocking call.

## 9. Performance budgets

| Mechanism | Decision | Budget |
| --- | --- | --- |
| Virtual text | Rope + line index; paint visible lines + one screen | 200 MB file opens < 400 ms |
| Damage | Merge to ≤ 8 rects; promote to full paint above 60 % coverage | Blink = 1 rect, idle = 0 frames |
| Batching | Group by `(layer, atlas)`, stable order | ≤ 60 draw calls per frame |
| Viewport | Ring of 3, drop-don't-queue, dynamic resolution | Engine 8 ms; UI unaffected |
| Uploads | One persistent-mapped staging ring, one upload per frame | ≤ 1 upload call |
| Memory | Enforced ledger with caps; caches evict | Idle 350–500 MB with 40 MB of files open |

Measurement is in-app, not aspirational: spans for dispatch, layout, prepaint,
paint, submit and present-wait, with rolling p50/p95/p99 and a Chrome trace
export; scripted CI scenarios (open 10 MB file, scroll to end, palette open/close,
viewport at 1440p) fail the build on regression.

## 10. Why a presentation seam, and what `turi` means here

There is no published `turi` rendering core. The only Rust project under that
name is a terminal-UI library, so depending on it would break `cargo fetch` for
everyone and claim a capability that does not exist. Instead the editor declares
the contract it needs and confines the dependency to one directory:

- `present::RenderCore` — the editor's view of a core (resize, submit, present,
  request repaint).
- `present::turi::TuriSurface` — the turi-shaped surface: size, imported viewport
  texture per ring slot, batch submission, present, wakeups.
- `present::turi::TuriCore` — the adapter that turns a `FramePlan` into batches
  and maps repaint hints onto core wakeups.
- `present::turi::DetachedSurface` — headless surface used by `--smoke-test`, so
  CI proves the seam on both platforms before an archive is published.

Adopting a real core is therefore one `impl TuriSurface for ThatCore` in
`present/turi.rs`; nothing in `app`, `panels`, `studio` or `neon-core` moves.
That is the test of a good seam: if swapping the renderer touches more than one
file, the seam was in the wrong place.

### Comparison

| Criterion | `egui` | `iced` | turi-shaped core |
| --- | --- | --- | --- |
| Frame model | Immediate, CPU tessellation per frame | Retained element diff | Explicit draw list, caller-driven frames |
| Large-document text | Custom widgets required | Weak point historically | Ours to own, which an editor wants |
| Foreign render target | `egui-wgpu` paint callbacks | Version-dependent custom primitive | Assumed native import — the load-bearing requirement |
| Dense chrome cost | 1–3 ms/frame tessellation | Diff grows with tree | Batched by the core |

The seam is worth it precisely because that table can change under us.

## 11. Trade-offs taken

| Decision | Alternative | Why |
| --- | --- | --- |
| Hybrid retained/immediate | Pure immediate | Pure IM loses buffer identity, IME anchoring and a11y |
| One device, two producers | Child window / readback | Zero-copy import; child windows break clipping, DPI and focus |
| Drop stale viewport frames | Queue | Constant memory, latency never accumulates |
| stdio MCP primary | HTTP everywhere | Isolation and backpressure without a port surface |
| Proposals, not direct writes | AI writes buffers | Reviewable, staleness-checked, one undo group |
| Window-sized viewport targets | Monitor-sized | ≈ 48 MB vs ≈ 384 MB at 4K |

## 12. Risks and open questions

1. **Texture import is load-bearing.** If a future core cannot sample textures
   written by another queue, the viewport degrades to readback and the design's
   central claim fails. Verify before committing to a core.
2. **IME on Wayland** differs from X11 and Windows in preedit geometry and commit
   timing; needs a real test matrix, not a smoke test.
3. **DPI transitions** across monitors combine a viewport resize with a text
   re-shape — the classic glitch window; debounce one frame and stretch.
4. **Colour management**: HDR viewport textures composited into SDR chrome need
   one explicit tone-map boundary; later HDR windows make this structural.
5. **Accessibility**: a custom-drawn UI needs an AccessKit-class bridge; schedule
   it early, because retrofitting an a11y tree is expensive.
6. **Device loss** (TDR, reset) must be tested by fault injection.
7. **WASM plugin performance** on very large files probably needs a streaming host
   API rather than one buffer.
