# Pet & Companion AI

Tameable pets that follow you, sit, stay, fetch items, ride vehicles, or attack on command. Customize loyalty, speed, sounds, reactions, and emotions in the NPC Creator — and pets use the **same dialogue/quest flags as other NPCs**, so your TriggerGraph and dialogue react to them for free.

Everything is native and data-driven: pet configs live in `logic/pets.json` (format `neon.pets.v1`) and ship in the native export as their own choosable system. The AI is deliberately cheap — throttled thinking, plain steering, far pets sleep, and following pets teleport-catch-up instead of running — so it stays smooth on weak PCs and 8 GB laptops.

## Quick start

1. Open the **NPC Creator** pane (Ctrl+7) and scroll to **4 · Pet & Companion AI**.
2. Pick a species preset: **Buddy the dog**, **Miso the cat**, **Fang the wolf**, **Bolt the robot**, or **Ember the dragon**. Robots and dragons are born tame; animals need taming.
3. Tune everything: loyalty, speed, follow distance, attack damage/range/cooldown, tame threshold/gain, tame item, sounds, reaction flags, emotion thresholds.
4. Click **Feed (tame)** a few times in the live preview until the pet is tamed, then try **Follow**, **Sit**, **Stay**, **Fetch Ball**, **Ride Vehicle**, **Attack Target**.
5. **Save Pet Config** writes `logic/pets.json`, and **Spawn Pet into Scene** creates a real NPC entity (GLB + model + dialogue trigger) with the full pet config attached.

## Taming

- A wild pet refuses commands. **Feed** raises trust (1.5× faster with the configured tame item, e.g. `bone`); **Pet** raises trust slower but also works.
- When trust reaches the tame threshold, the pet is tamed: the `pet_<id>_tamed` flag is set (or your custom reaction flag), loyalty gets a boost, and commands start working.
- Set **Tame Requires Flag** to gate taming behind a quest: feeding does nothing until that flag is `"true"`.
- Loyalty slowly decays while the pet is ignored. Feed/pet to restore it. Below ~20 loyalty the pet stops obeying; below 35 it refuses commands outright.

## Commands

| Command | Behavior |
|---|---|
| Follow | Stays at your follow distance; speeds up when you run ahead, and teleport-catches-up beyond the teleport range (very cheap on weak PCs). |
| Sit | Sits still with the sit pose + sit sound. |
| Stay | Pins itself to the exact spot where you gave the command. |
| Fetch | Runs to the item, picks it up, brings it back, sets the fetched flag. |
| Ride | Snaps onto a vehicle seat offset and rides along. |
| Attack | Chases the target and hits on its cooldown, dealing attack damage. |
| Release | Back to idle (or wild, if never tamed). |

Commands can be refused (wild pet, low loyalty, species can't do it) — the brain emits a `command_refused` event and plays no sound, so your game can react.

## Loyalty, emotions, and reactions

- **Emotions**: `happy` (high loyalty), `scared` (low loyalty), `hungry` (wild pet that wants attention), `excited` (fetching/attacking or an enemy near you), `sleepy` (you're far away), otherwise `calm`.
- **Flags** (same HashMap as dialogue/quests): `pet_<id>_state`, `pet_<id>_emotion`, `pet_<id>_loyalty` (0–100), `pet_<id>_tamed`, plus custom reaction flags for tamed/fetched/attacked. Wire them in TriggerGraph conditions, dialogue choices, and quest stages exactly like NPC flags.
- **Sounds**: per-reaction media paths (idle, happy, alert, attack, fetch, return, sit). They ship in the native export with your other media files.

## Performance notes (weak PCs welcome)

- Decisions run on a 0.25 s think timer, not every frame.
- Steering is plain seek/arrive math — pair with `Navigation2D` only when you need pathfinding around obstacles.
- Pets far from the owner sleep and skip thinking entirely.
- Follow uses teleport catch-up beyond `teleport_range` instead of burning CPU sprinting across the map.
- No per-frame allocations in the tick hot path.

## C++ API

```cpp
#include "ai/pet_companion.h"
using namespace neon::ai;

PetBrain pet(PetCollection::make_preset("dog")); // Buddy the dog
pet.set_position({0, 0, 0});
pet.interact_feed(true);  // with tame item
pet.interact_feed(true);
pet.interact_feed(true);  // tamed!

pet.cmd_follow();
PetInputs in;
in.owner = player_pos;
in.has_item = true;
in.item = ball_pos;
FlagMap flags; // shared with dialogue/quests
auto action = pet.tick(dt, in, &flags);
// action.state / action.moving / action.target / action.speed
// action.sound, action.attack_hit, action.damage, action.events
```

Config files use `PetCollection::save/load` with `logic/pets.json`; the Rust mirror (`crates/neon-core/src/pets.rs`) powers the IDE preview and spawn commands, with identical rules.

## Export

Tick **Pets & Companions** in the export chooser and `logic/pets.json` ships beside the exe and DLLs (native only, like everything else). Pet sounds are ordinary media files and ship with the Media/Assets systems. Untick it and the pet config is left out even if the whole Logic system is included.

## Troubleshooting

- **Pet refuses Follow**: it's probably still wild (feed it more), or loyalty dropped below 35 — pet/feed it, or raise starting loyalty.
- **Pet ignores Fetch**: check "Can fetch items" is ticked for the species, and the item position is set.
- **Ride does nothing**: ride needs a tamed pet with "Can ride vehicles" ticked; the preview uses a seat offset of `[0, 1.5, 0]`.
- **Taming never completes**: check the tame threshold vs gain (e.g. threshold 85 with gain 25 needs 4 feeds with the item), and any required tame flag.
