# Plugin DLLs — build your own native gameplay systems

Neon games are native C++. Your game logic lives in `src/game.cpp` (the
`neon_tick` function) and compiles into the game executable. **Plugins** let
you add brand-new gameplay systems, physics effects, or tools as separate
native DLLs (`.dll` on Windows, `.so` on Linux, `.dylib` on macOS) that the
game loads at startup from its `plugins/` folder.

Nothing here is a scripting language. A plugin is ordinary compiled C++ code
built against one small header — the Neon Plugin SDK
(`sdk/include/neon_plugin.h`). When you export your game, plugin DLLs ship
right alongside the `.exe` and the other DLLs, in the game's `plugins/`
folder, exactly where the game expects them.

This tutorial takes you from zero to a working plugin in about five minutes.

## The 5-minute hello-world

Neon ships two ready-made examples in [`plugins/examples/`](../plugins/examples/):

- **`double_jump.cpp`** — press jump again in mid-air and the second jump is
  20% stronger.
- **`speed_boost.cpp`** — after 3 pickups you run 50% faster with 10% lighter
  gravity. This one also shows how to keep per-plugin state.

Build them with CMake (works on Windows and Linux):

```bash
cd plugins/examples
cmake -S . -B build
cmake --build build
```

That gives you `double_jump.dll` (or `.so`) and `speed_boost.dll` (or `.so`).

Or build one directly, without CMake:

```bash
# Windows (MSVC Developer Command Prompt, from the repo root)
cl /LD /EHsc /I sdk\include plugins\examples\double_jump.cpp /Fe:double_jump.dll

# Linux
g++ -shared -fPIC -I sdk/include plugins/examples/double_jump.cpp -o double_jump.so
```

Now put the built library in your game's `plugins/` folder and enable it.
The easiest way is the IDE's **Plugins** pane (see below); by hand, create
`logic/plugins.json`:

```json
{
  "format": "neon.plugins.v1",
  "id": "plugins",
  "plugins": [
    {
      "id": "double_jump",
      "name": "Double Jump",
      "file": "double_jump.dll",
      "category": "gameplay",
      "enabled": true,
      "description": "A second jump press in mid-air jumps 20% higher.",
      "author": "NEON examples",
      "version": "1.0.0"
    }
  ],
  "load_order": []
}
```

Export the game and play: jump, jump again in the air, and you float higher.
That is a plugin doing real gameplay work — with zero changes to your
`game.cpp`.

## How a plugin works

Every plugin exports **one C function**:

```cpp
extern "C" const NeonPluginInfo* neon_plugin_info(void);
```

It returns a small struct describing the plugin — its id, name, version,
author, category — plus up to three hooks the host calls for you:

| Hook | When it runs | Use it for |
| --- | --- | --- |
| `on_load(ctx)` | once, when the DLL is loaded | set up state, return it as `ctx->user_data` |
| `on_tick(ctx, frame)` | every game tick, in load order | read inputs, adjust outputs |
| `on_shutdown(ctx)` | once, before the DLL unloads | free the state you allocated |

The context (`NeonPluginContext`) carries your `user_data` (whatever
`on_load` returned — keep per-plugin state there), the game's base folder
(`base_dir`, UTF-8), and the host's API version.

### The frame: what a plugin can read and change

Each tick, every enabled plugin receives a `NeonPluginFrame`. The first
fields mirror the classic `NeonFrame` your `game.cpp` already knows:

**Inputs (read them):**

| Field | Meaning |
| --- | --- |
| `x, y, z` | player position (Y is up) |
| `elapsed` | seconds since the game started |
| `dt` | seconds since the previous tick (usually 1/60) |
| `forward, strafe` | movement input, roughly −1..1 |
| `grounded` | 1 while standing on ground, 0 in the air |
| `jump_pressed` | 1 only on the tick jump was pressed |
| `sprint` | 1 while Shift is held |
| `pickups` | pickups collected so far this run |

**Outputs (adjust them):** `speed`, `jump`, `gravity`, `pickup_radius`, and
`points_per_pickup`. After your `neon_tick` runs, each plugin runs in turn
and can tweak these. The host clamps every output after *each* plugin to the
same sane ranges it applies to `neon_tick`, so a buggy plugin can never
explode the game:

- `speed`: 0.5 – 35
- `jump`: 1 – 30
- `gravity`: 0 – 100
- `pickup_radius`: 0.1 – 5
- `points_per_pickup`: 1 – 10000

A `reserved[8]` block is always zero today and exists so future SDK versions
can grow without breaking your existing plugins. Don't rely on it.

### A complete minimal plugin

Here is the whole thing — copy it, rename the id, change the numbers:

```cpp
#define NEON_PLUGIN_EXPORTS
#include "neon_plugin.h"

namespace {

void* on_load(const NeonPluginContext* ctx) {
    (void)ctx;
    return nullptr; // no per-plugin state needed
}

void on_tick(NeonPluginContext* ctx, NeonPluginFrame* frame) {
    (void)ctx;
    frame->jump *= 1.25f;  // stronger jumps, everywhere
}

void on_shutdown(NeonPluginContext* ctx) {
    (void)ctx;
}

const NeonPluginInfo kInfo = {
    NEON_PLUGIN_API_VERSION, "my_plugin", "My Plugin", "1.0.0",
    "You", "Does something fun", "gameplay",
    on_load, on_tick, on_shutdown,
};

} // namespace

extern "C" NEON_PLUGIN_API const NeonPluginInfo* neon_plugin_info(void) {
    return &kInfo;
}
```

Rules that keep the host happy:

- `#define NEON_PLUGIN_EXPORTS` **before** including the header (on Windows
  this makes the export use `__declspec(dllexport)`; without it you'd get an
  import declaration and the linker will complain).
- The plugin `id` is a unique machine name: lowercase letters, digits, and
  underscores (e.g. `"double_jump"`). It must match the `id` in
  `logic/plugins.json`, and two DLLs reporting the same id cannot both load —
  the second one is skipped with a warning.
- Keep the strings (`id`, `name`, …) as static literals. The host copies
  them at load time, but a dangling pointer helps nobody.
- If `on_load` allocates state, free it in `on_shutdown`. If you return
  `nullptr` from `on_load`, `ctx->user_data` simply stays null — that's fine.
- `on_tick` and `on_shutdown` may be `nullptr` in the info struct if you
  don't need them; `on_load` may be null too. Only `neon_plugin_info()` is
  required.

## Where plugins live, and how they're enabled

- **DLLs** go in your project's `plugins/` folder (next to `src/`,
  `assets/`, `logic/`).
- **The enable list** is `logic/plugins.json` (format `neon.plugins.v1`).
  Each entry has an `id`, a `file` name, an `enabled` switch, and display
  info (name, category, author, version, description). `load_order` is an
  optional list of ids that sets tick order; empty means alphabetical file
  order.
- At startup the game loads every library in `plugins/` in file-name order,
  checks the API version and id uniqueness, then ticks only the enabled
  ones. A plugin that fails to load (wrong platform, missing export, API
  mismatch, duplicate id) is logged and skipped — it never stops the game,
  and the remaining plugins keep running.
- No `logic/plugins.json` at all? Then every DLL found in `plugins/` is
  enabled. That's handy while you're experimenting.

### The Plugins pane in the IDE

Open **Plugins** in the activity bar (or the tab strip) to manage all of
this without hand-writing JSON:

- Tick/untick each plugin's **Enabled** checkbox, edit its id, file name,
  category, author, version, and description.
- **Load example preset** fills in the two example plugins.
- **Scan plugins/ folder** lists the libraries actually built in `plugins/`
  (with sizes) and marks each entry "DLL found" or "not built yet".
- **Add a plugin** appends a new entry from an id + file name.
- **Save plugins.json** writes `logic/plugins.json` (the pane validates
  first and shows problems inline).
- **Simulate a tick** runs the two example plugins against frame values you
  type in, so you can see the effect (and the clamping) before you build
  anything.

## Exporting

Plugins export with your game like everything else native:

1. In the export dialog, tick **Plugin DLLs (plugins/) + logic/plugins.json**
   in the system chooser (it's on by default).
2. The exported folder gets a `plugins/` folder beside the `.exe`, containing
   your built libraries, plus `logic/plugins.json` telling the game which
   ones to enable.

Untick the system and neither the DLLs nor `plugins.json` ship — the game
simply runs without plugins. The export report counts them as
`plugins_copied` with their file names listed.

One platform rule to remember: a plugin DLL only loads on the platform it
was built for. A Windows `.dll` won't load in a Linux build and vice versa —
build the plugin for the same platform you export to.

## Versioning

- The SDK header carries `NEON_PLUGIN_API_VERSION` (currently **1**). The
  host refuses plugins built against a different version, with a clear log
  message telling you to rebuild against the current SDK.
- When the SDK changes incompatibly, the version number bumps and old
  plugins must be rebuilt. Rebuilding is cheap: it's the same source file
  with the new header.
- Give your plugin a `version` string (e.g. `"1.2.0"`) in `neon_plugin_info`
  and in `plugins.json`; the Plugins pane shows it, which makes debugging
  "which build is actually in the folder?" painless.

## Troubleshooting

| Symptom | Likely cause & fix |
| --- | --- |
| "does not export neon_plugin_info()" | You forgot the `extern "C"` export, or (Windows) the missing `#define NEON_PLUGIN_EXPORTS`. Rebuild with the template above. |
| "Could not load plugin DLL … built for another platform" | The DLL was built for a different OS/architecture. Rebuild it for the export platform. |
| "built for Neon plugin API vX but this host runs vY" | Rebuild the plugin against the current `sdk/include/neon_plugin.h`. |
| "Duplicate plugin id" | Two DLLs report the same id. Give one of them a new id (in both the DLL and `plugins.json`). |
| Plugin loads but does nothing | It's probably disabled: check `enabled` in `logic/plugins.json` (or the Plugins pane checkbox), and that its `id` there matches the id the DLL reports. |
| Nothing loads at all | The `plugins/` folder must sit **beside the exe** in the exported game (not in `assets/` or `logic/`). Re-export with the Plugin DLLs system ticked. |

## A note on safety

Plugin DLLs are native code running inside your game process — they can do
anything compiled C++ can do. Only load plugins you built yourself or from
sources you trust, exactly like any other DLL beside an exe. The loader's
checks (API version, unique ids, output clamping, graceful failure) protect
your game from *broken* plugins; trusting the *author* is still on you.

## Where to go next

- [`plugins/examples/`](../plugins/examples/) — the two example sources and a
  ready CMake project.
- [`sdk/include/neon_plugin.h`](../sdk/include/neon_plugin.h) — the full SDK
  with field-by-field comments and a minimal template.
- [The NEON IDE](EDITOR.md) — the Plugins pane and the export chooser.
- [Game Builder](GAME_BUILDER.md) — how native export works end to end.
