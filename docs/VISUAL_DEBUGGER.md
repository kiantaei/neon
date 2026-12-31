# Visual Debugger with Breakpoints

Pause your game logic and step through it node by node — no debug-print logs. The Visual Debugger works on **TriggerGraph** logic (`neon.triggers.v1`), and because dialogue and quest graphs compile into triggers, the same debugger steps **branching dialogue, quest stages, and combat-adjacent flag logic** too. While paused you can watch flags, gold, score, quest stages, and NPC state change live, edit any variable, and continue — the next condition re-evaluates against your edited value.

Open the **Triggers** pane (Ctrl+6) and look for the **Visual Debugger — Breakpoints** card on the right side of the board.

## Quick start (30 seconds)

1. Load a preset (for example **Locked Door**) with the Trigger Flow board.
2. Click the hollow circle **○** at the left of a node card to set a breakpoint (it turns into a red **●**). Click again to remove it.
3. Set the event fields the way Test Fire does (`on_interact` / `door_01`), adjust **Flags JSON** if you want different starting variables, then press **▶ Start (paused)**. Execution stops before the first node.
4. Press **⏭ Step** to execute exactly one node at a time, or **▶▶ Continue** to run until the next breakpoint. The current node is highlighted in gold on the board; executed nodes dim.
5. Watch the **Variables (live)** table update after every step. Click **edit** on a row (or type a key/value at the bottom) and press **Set while paused** to change a variable mid-run — for example set `has_key` to `true` at the door-check breakpoint and the door opens instead of showing the locked message.
6. **⏹ Stop** ends the run. Breakpoints and watches survive for the next run.

## Breakpoints

- Click a node's dot to toggle a breakpoint. Breakpoints can also be set from code (see below) and saved into the project with **Save breakpoints**, which writes `logic/debug.json`. **Load saved** reads it back. The IDE also remembers breakpoints/watches locally between sessions.
- A breakpoint pauses *before* its node executes, so you see the exact variable state that node will use. Continuing executes that node first — it never re-pauses on the same breakpoint twice in a row.
- Conditional breakpoints (for example "pause at the score node only when `score >= 10`") are supported by the engine and Rust APIs; in the pane, plain breakpoints cover most debugging, and watches show the values you care about.
- The status badge shows `⏸ paused · <node>` or `⏸ breakpoint · <node>`, plus the step count when finished.

## Live variables and watches

- **Variables (live)** lists every blackboard entry sorted by key: flags like `has_key`, currency like `gold`, `score`, quest counters like `main_quest` / `quest_stage`, door states like `door_01.open`, and NPC flags such as `quest_rat_cellar`.
- **Watch (comma keys)** pins the variables you care about as chips above the table (`gold,score` by default). Watches update on every step.
- Editing a variable while paused writes straight into the live blackboard. This is the fastest way to test both branches of a condition without replaying the whole game: pause at a check, flip the flag, continue.
- The **Trace** log records each step: node id, kind, branch taken, actions emitted (`open_door(door_01)`, `add_score(gold) 70`, …), and breakpoint hits.

## Dialogue, quests, and combat

- **Dialogue & quests:** compile a conversation with **Compile to Triggers** in the Dialogue editor (or load a preset graph), then debug the compiled nodes exactly like any other graph. The merchant's `gold >= 50` buy check, `has_potion` flag, and rat-cellar quest advance all step through the debugger — set a breakpoint on the `..._check` node, edit `gold` while paused, and watch the hidden-choice branch flip.
- **Combat:** the **Combat snapshot** section loads `logic/combat.json`, picks a fighter (for example the `cellar_boss` preset) and HP fraction, and shows current health, boss phase and phase message, weapons with damage/cooldowns, and unlocked abilities — evaluated against the debugger's current flags. Adjust HP or edit flags while paused, refresh the snapshot, and see phase thresholds crossed live.

## In C++ (engine)

The engine exposes the same session API. `TriggerGraph::fire()` and the debugger share one execution core (`execute_node_for_debug`), so stepping never changes game behaviour.

```cpp
#include "scripting/trigger_graph.h"
#include "scripting/trigger_debugger.h"
using namespace neon::scripting;

auto graph = TriggerGraph::make_preset("locked_door");
Blackboard bb;
bb.set_bool("has_key", false);

TriggerDebugger dbg;
dbg.add_watch("has_key");
std::string err;
dbg.start(graph, bb, TriggerNodeKind::OnInteract, "door_01", 64, &err);
dbg.set_breakpoint("n_check_key");            // pause before the key check

auto hit = dbg.continue_run();                 // runs to the breakpoint
if (hit.paused && hit.at_breakpoint) {
    dbg.set_variable("has_key", "true");       // edit live, no debug prints
    for (auto& [k, v] : dbg.snapshot()) { /* inspect every variable */ }
}
auto done = dbg.continue_run();                // door opens on this branch
```

Useful calls: `step()` (one node), `continue_run()` (to next breakpoint),
`set_breakpoint(node, enabled, condition)` with conditions like `"gold >= 50"`,
`remove_breakpoint()`, `add_watch()` / `watch_snapshot()`, `set_variable()`,
`snapshot()` (all variables, sorted), `executed_nodes()`, and `on_pause()`
for IDE hooks. A 64-step cycle guard (configurable via `max_steps`) stops
runaway loops exactly like `fire()`.

## Rust / IDE model

`crates/neon-core/src/visual_debugger.rs` mirrors the engine: `DebugSession`
with `start` / `step` / `continue_run`, breakpoints with hit counts and
optional conditions, watches, live snapshots, stateless session JSON
(`neon.debug.session.v1`), a `DebugConfig` for `logic/debug.json`, and
`combat_snapshot()` reusing the Combat Designer's simulate sheet. The editor
commands are `debugger_start`, `debugger_step`, `debugger_continue`,
`debugger_set_breakpoints`, `debugger_set_variable`, `debugger_state`,
`debugger_load_config`, `debugger_save_config`, and
`debugger_combat_snapshot`.

## Export

Breakpoints and watches are a developer tool, but they can ship with the
game: **Save breakpoints** writes `logic/debug.json`, which the native
export includes as its own choosable **Visual Debugger** system. Excluding
that system drops only `logic/debug.json` — your logic, dialogue, and combat
files still ship normally. The exported game stays fully native (exe + DLLs
+ your own data/media); no HTML/CSS/JS ever ships.

## Troubleshooting

- **Start says no node matches:** the event kind/target must match an entry node (check the Test Fire fields). Preset graphs use `on_interact`/`door_01`, `on_pickup`/`coin`, and `on_interact`/`npc_guide`.
- **A breakpoint never pauses:** it may be on a node this run never reaches (for example the false-branch node while `has_key` is true), or its condition is false. Check the Trace and the executed (dimmed) nodes.
- **Editing a variable seems ignored:** edits apply to the *next* condition evaluation. If you edited after the check already ran, restart and edit at the breakpoint before the check.
- **Run ends with the cycle guard:** your graph loops (a node edges back to an earlier node). The debugger stops at `max_steps` (64 in the pane) and reports it in the Trace — break the loop or raise the limit in code.
