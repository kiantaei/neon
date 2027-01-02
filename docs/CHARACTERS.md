# Player Character Creator

Sliders for body, face, hair, skin, outfit, tattoos, scars, and accessories.
Save characters as presets, switch between them instantly, and use the same
character in cutscene close-ups, dialogue, and gameplay. Perfect for RPGs
and story games.

Open the **Hero** pane in the IDE (Ctrl+Shift+C), pick a preset or hit
Randomize, tweak the sliders, then **Save preset** or **Spawn player into
scene**. Characters save to `logic/characters.json` and ship in the native
export like any other game file. The preview runs the exact same rules as
the C++ engine (`engine/characters/character_creator.h`), so what you see in
the IDE is what the exported game does.

## The slider groups

Every group is plain data — no per-frame cost, so it stays free on weak PCs:

- **Body** — body type (slender / average / athletic / robust / tiny),
  height (0.7–1.4), build, shoulder width, hip width, muscle, posture.
- **Face** — face shape (oval / square / round / heart / long), head size,
  jaw, cheekbones, brow, nose, eye size, eye spacing, chin, ears, forehead.
- **Skin** — skin tone color, roughness, freckles, blush, wrinkles, dirt, tan.
- **Hair** — style (bald / short / buzz / long / ponytail / bun / mohawk /
  bob / spiky / curly / braids), color, length, thickness, facial hair
  (none / stubble / beard / mustache / goatee) and its color.
- **Outfit** — style (casual / armor / robe / uniform / suit / sporty /
  fantasy / sci-fi / custom), primary / secondary / accent colors, pattern
  (solid / striped / checked / camo / trim).
- **Tattoos** — style (none / tribal / flame / dragon / symbol / band),
  color, opacity, side (left / right / both).
- **Scars** — style (none / cheek / brow / chin / multiple) and opacity.
- **Accessories** — none / glasses / hat / cap / helmet / earrings /
  necklace / scarf / hood / backpack / visor / halo / crown, plus color.
- **Identity** — display name, dialogue name, portrait asset, voice pitch
  (0.5–2.0), and the cutscene close-up camera offset.

Out-of-range values are clamped on load, so an old or hand-edited file can
never break the mesh.

## Presets and instant switching

Five presets ship with the engine: **Knight** (athletic armor, cheek scar),
**Mage** (slender robe, bun, symbol tattoo), **Rogue** (mohawk, camo, hood),
**Captain** (robust uniform, beard, cap), and **Android** (sci-fi, bald,
visor). **Save preset** stores your character in `logic/characters.json` and
makes it the active player (`active_id`). Switching is one call —
`set_active(id)` in C++, **Spawn player into scene** or Save in the IDE — and
everything follows instantly: gameplay appearance, dialogue name/portrait,
close-up prompt, and the `player_*` flags. No restart, no re-export.

## One character everywhere

- **Gameplay** — `appearance_json()` produces the shared NPC appearance shape
  (body type, height, head scale, shoulder width, outfit colors, accessory),
  and `morph_params()` gives the renderer every 0–1 slider by name.
  **Spawn player into scene** creates/updates a `player_<id>` entity carrying
  the full character config, appearance, and morph params as metadata.
- **Dialogue** — when a dialogue or cutscene line's speaker is `player`,
  `you`, or the active character's id/name (case-insensitive), it resolves to
  the active character's display name and portrait. Any other speaker is an
  NPC and is left completely unchanged. Use **Test instant switch + dialogue
  speakers** in the pane to watch this happen.
- **Cutscene close-ups** — `portrait_prompt()` is a one-line description of
  the exact same character ("portrait of Kael the Mage, slender body, heart
  face, bun hair, robe outfit, skin tone (…)…"), and `closeup_offset` frames
  the camera. Paste the prompt into any portrait generator and the close-up
  face matches gameplay.

The active character also writes flags your TriggerGraph and quests already
understand: `player_name`, `player_character_<id>` = `true`,
`player_body_type`, `player_outfit`, `player_hair`, `player_accessory`.

## In C++ (native engine)

```cpp
#include "characters/character_creator.h"
using namespace neon::characters;

CharacterCollection heroes;
heroes.load("logic/characters.json");      // tolerant, clamped
heroes.set_active("mage");                 // instant switch

if (const CharacterConfig* hero = heroes.active()) {
    spawn_player(hero->appearance_json(), hero->morph_params());
}

// Dialogue / cutscene speaker → same character everywhere:
if (const CharacterConfig* hero = heroes.resolve_speaker(speaker)) {
    show_line(hero->display_name(), hero->portrait_asset, hero->portrait_prompt());
}

FlagMap flags;
heroes.active()->write_flags(flags);       // player_name, player_body_type, …
```

## Export

`logic/characters.json` is owned by the **Characters** system in the export
chooser: excluding it drops the file even when "logic" is included, and
including only "Characters" still ships it. Portrait images and speech audio
are ordinary media files and ship with the Media/Assets systems. The export
stays fully native — exe + DLLs + your own game files, no web files.
