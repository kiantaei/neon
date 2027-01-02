# Traffic & City Life

Cars that stop at traffic lights, pedestrians crossing streets, and crowds
that walk, wait, and flee from danger. You control traffic density,
schedules, and rush hour — and it all stays smooth with streaming chunks,
even on weak laptops.

Open the **Traffic** pane in the IDE (Ctrl+Shift+T), pick a preset, tweak
everything, run the simulation preview, then save. The config lands in
`logic/traffic.json` and ships in the native export like any other game file.
The preview runs the exact same rules as the C++ engine
(`engine/ai/traffic.h`), so what you see in the IDE is what the exported
game does.

## The three building blocks

- **Traffic lights** — each light cycles green → amber → red. Cycle =
  `green_secs + amber_secs + red_secs`. To sync an intersection, give the
  opposing light a `phase_offset` of `green + amber` so cross traffic takes
  turns. Cars stop on amber and red; pedestrians cross only on green man.
- **Lanes** — driveable polylines. A lane's `light_id` guards the **end** of
  the lane: cars brake within `brake_distance` of the stop line, wait, and
  queue behind the car ahead keeping `car_gap` metres. `loop_lane` lanes
  (ring road, roundabout) wrap back to the start; other lanes park the car
  at the end with an `arrived` event.
- **Crosswalks** — pedestrian polylines (curb → road → curb). Pedestrians
  walk to the curb, wait `wait_secs`, cross on their light's green, then
  ping-pong back. Crowd members (no crosswalk) wander around an anchor
  point instead.

## Cars

Cars accelerate/brake toward the lane speed limit, slow down in rain and
snow (`weather_slowdown`), stop at red/amber lights, queue behind slower
cars, and honk while stuck (`horn_interval` seconds between honks, 0 =
silent; per-light `horn_sound` wins over the city-wide one). Think ticks
are throttled by `think_interval` — raise it on very weak PCs.

## Pedestrians and fleeing crowds

- **Walking** — toward the crosswalk start, or wandering the crowd anchor.
- **WaitingCurb** — standing at the curb until the wait timer expires *and*
  the pedestrian light is green.
- **Crossing** — walking the crosswalk polyline at `ped_speed`.
- **Fleeing** — when a danger point comes within `danger_radius`, agents
  run directly away at `ped_speed × flee_speed_mult` and keep fleeing for
  `flee_memory_secs` after the threat passes, then calm down and resume.

Drop danger in the pane preview ("Drop danger mid-run") or from game code
(explosion, fight, siren) to scatter a crowd and watch it regroup.

## Density, schedules, and rush hour

- **Density** (0–100%) sets the fraction of the hard budgets
  (`max_cars`, `max_pedestrians`, `max_crowd`) that spawn.
- **Rush windows** multiply density during schedule windows — morning rush
  07:30–09:30 ×1.6, evening rush 16:30–18:30 ×1.8 in the downtown preset.
  Windows may wrap past midnight. The effective density clamps at 100%.
- **Day length** is how many real seconds make one full game day;
  **start hour** is where the clock begins.
- **Weather** (`rain`/`snow`) applies `weather_slowdown` to car speeds.

Flags written every tick (dialogue/TriggerGraph ready):
`city_rush_hour` ("true"/"false"), `city_traffic_density` (0–100),
`city_light_<id>` (green/amber/red), `city_ped_<id>_state` for the first
eight pedestrians. Rush-hour and density flag names are customizable in
the pane.

## Streaming chunks and weak PCs

Agents use three LOD tiers by distance to the player, aligned with the
streaming chunk grid (`chunk_size`, default 64 m — keep it in sync with
your `assets/world/world.json` manifest):

| Tier | Where | Cost |
| --- | --- | --- |
| 0 — full | within `active_radius` (96 m) | full think rate |
| 1 — cheap | within `sleep_radius` (160 m) | half think rate |
| 2 — sleeping | beyond | frozen, zero decision cost |

Plus hard budgets on cars/pedestrians/crowd and throttled think timers, a
huge streamed city costs almost nothing on an 8 GB laptop: distant
districts are parked until the player streams them in. The pane's
"Agents per streaming chunk" table shows the live budget per chunk.

## Presets

- **downtown** — a 4-way intersection (Main × 5th) with synced lights, two
  crossing lanes, a ring road, two crosswalks, and morning/evening rush.
- **rush_hour** — downtown at 95% density starting at 17:00, evening rush.
- **night_quiet** — downtown at 15% density, tiny budgets, 23:00 start.

"Place markers in open scene" spawns `traffic_light_*`, `traffic_lane_*`,
and `traffic_crosswalk_*` entities (with the full config attached) into
your scene so the city layout lives in the level.

## C++ API sketch

```cpp
#include "ai/traffic.h"
using namespace neon::ai;

TrafficConfig cfg = TrafficCollection::make_preset("downtown");
CitySim city(cfg);

CityInputs in;
in.player = player_pos;          // streaming/LOD anchor
in.dt = delta_time;
in.weather = "rain";             // optional
// in.danger = explosion_pos; in.has_danger = true;  // scatter crowds

std::vector<CityEvent> events;
std::vector<std::string> sounds;
city.tick(in, events, sounds);   // cars, peds, lights, LOD — all cheap

FlagMap flags;                   // dialogue/quest flags for free
city.write_flags(flags);         // city_rush_hour, city_light_<id>, ...

// Or drive single agents yourself:
CarAgent car; /* ... */
std::string horn = tick_car(cfg, car, cfg.lanes[0], -1.0f, in, events);
```

## Export

Include **Traffic & City Life** in the export systems chooser to ship
`logic/traffic.json` beside the exe (exclude it and the file is dropped,
even if `logic` is included). Horn/siren/crowd sounds are ordinary media
files and ship with the media/assets systems. Everything stays fully
native — no web files in the engine or the export.
