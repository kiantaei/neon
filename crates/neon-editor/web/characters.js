// Player Character Creator — sliders for body, face, hair, skin, outfit,
// tattoos, scars, and accessories. Characters save as presets in
// logic/characters.json, switch instantly, and the same active character
// drives gameplay appearance, dialogue speaker/portrait, and cutscene
// close-ups. Talks to neon-core characters.rs via Tauri commands:
// characters_presets, characters_load_config, characters_save_config,
// characters_simulate, character_apply_scene. Preview runs the exact same
// rules as the native C++ engine (engine/characters/character_creator.*).
let charLoaded = false
let charPresets = []
let charSaved = null // last loaded {format,id,active_id,characters}
let charBusy = false

function chEl(id) { return document.getElementById(id) }
function chText(id) { return (chEl(id)?.value || '').trim() }
function chNum(id, def) {
  const v = Number(chEl(id)?.value)
  return Number.isFinite(v) ? v : def
}
function chHexToRgb(hex) {
  const m = /^#?([0-9a-f]{6})$/i.exec(hex || '')
  if (!m) return [0, 0, 0]
  const n = parseInt(m[1], 16)
  return [((n >> 16) & 255) / 255, ((n >> 8) & 255) / 255, (n & 255) / 255]
}
function chRgbToHex(rgb) {
  const c = (v) => Math.max(0, Math.min(255, Math.round(Number(v) * 255))).toString(16).padStart(2, '0')
  const a = Array.isArray(rgb) ? rgb : [0, 0, 0]
  return '#' + c(a[0] ?? 0) + c(a[1] ?? 0) + c(a[2] ?? 0)
}
// Slider groups: [element-id prefix, json key, label, min, max, step, scale]
// 0..1 sliders show as percentages; others show raw values.
const CH_SLIDERS = [
  // Body
  ['Height', 'height', 'Height', 0.7, 1.4, 0.01, 1],
  ['Build', 'build', 'Build (slim..heavy)', 0, 1, 0.01, 100],
  ['Shoulder', 'shoulder_width', 'Shoulder width', 0.5, 1.6, 0.01, 1],
  ['Hip', 'hip_width', 'Hip width', 0.5, 1.6, 0.01, 1],
  ['Muscle', 'muscle', 'Muscle', 0, 1, 0.01, 100],
  ['Posture', 'posture', 'Posture (slouched..upright)', 0, 1, 0.01, 100],
  // Face
  ['HeadScale', 'head_scale', 'Head size', 0.7, 1.4, 0.01, 1],
  ['Jaw', 'jaw_width', 'Jaw width', 0, 1, 0.01, 100],
  ['Cheekbones', 'cheekbones', 'Cheekbones', 0, 1, 0.01, 100],
  ['Brow', 'brow', 'Brow', 0, 1, 0.01, 100],
  ['Nose', 'nose_size', 'Nose size', 0, 1, 0.01, 100],
  ['EyeSize', 'eye_size', 'Eye size', 0, 1, 0.01, 100],
  ['EyeSpacing', 'eye_spacing', 'Eye spacing', 0, 1, 0.01, 100],
  ['Chin', 'chin', 'Chin', 0, 1, 0.01, 100],
  ['Ears', 'ears', 'Ears', 0, 1, 0.01, 100],
  ['Forehead', 'forehead', 'Forehead', 0, 1, 0.01, 100],
  // Skin
  ['SkinRoughness', 'skin_roughness', 'Skin roughness', 0, 1, 0.01, 100],
  ['Freckles', 'freckles', 'Freckles', 0, 1, 0.01, 100],
  ['Blush', 'blush', 'Blush', 0, 1, 0.01, 100],
  ['Wrinkles', 'wrinkles', 'Wrinkles', 0, 1, 0.01, 100],
  ['Dirt', 'dirt', 'Dirt', 0, 1, 0.01, 100],
  ['Tan', 'tan', 'Tan', 0, 1, 0.01, 100],
  // Hair
  ['HairLength', 'hair_length', 'Hair length', 0, 1, 0.01, 100],
  ['HairThickness', 'hair_thickness', 'Hair thickness', 0, 1, 0.01, 100],
  // Tattoos / scars
  ['TattooOpacity', 'tattoo_opacity', 'Tattoo opacity', 0, 1, 0.01, 100],
  ['ScarOpacity', 'scar_opacity', 'Scar opacity', 0, 1, 0.01, 100],
  // Identity
  ['VoicePitch', 'voice_pitch', 'Voice pitch', 0.5, 2, 0.01, 1],
]
const CH_COLORS = [
  ['SkinTone', 'skin_tone', 'Skin tone'],
  ['HairColor', 'hair_color', 'Hair color'],
  ['FacialHairColor', 'facial_hair_color', 'Facial hair color'],
  ['Primary', 'primary_color', 'Outfit primary'],
  ['Secondary', 'secondary_color', 'Outfit secondary'],
  ['Accent', 'accent_color', 'Outfit accent'],
  ['TattooColor', 'tattoo_color', 'Tattoo color'],
  ['AccessoryColor', 'accessory_color', 'Accessory color'],
]
const CH_SELECTS = [
  ['BodyType', 'body_type'],
  ['FaceShape', 'face_shape'],
  ['HairStyle', 'hair_style'],
  ['FacialHair', 'facial_hair'],
  ['OutfitStyle', 'outfit_style'],
  ['OutfitPattern', 'outfit_pattern'],
  ['TattooStyle', 'tattoo_style'],
  ['TattooSide', 'tattoo_side'],
  ['ScarStyle', 'scar_style'],
  ['Accessory', 'accessory'],
]

function chConfigFromUi() {
  const cfg = {
    id: chText('chId') || 'hero',
    name: chText('chName') || chText('chId') || 'Hero',
    dialogue_name: chText('chDialogueName'),
    portrait_asset: chText('chPortrait'),
  }
  for (const [suffix, key] of CH_SELECTS) cfg[key] = chEl('ch' + suffix)?.value || ''
  for (const [suffix, key, , , , scale] of CH_SLIDERS) {
    cfg[key] = chNum('ch' + suffix, 0) / scale
  }
  for (const [suffix, key] of CH_COLORS) cfg[key] = chHexToRgb(chEl('ch' + suffix)?.value)
  const off = (chEl('chCloseup')?.value || '0,0.1,1.6').split(',').map(Number)
  cfg.closeup_offset = [off[0] || 0, off[1] ?? 0.1, off[2] ?? 1.6]
  return cfg
}

function chApplyToUi(cfg) {
  if (!cfg) return
  const set = (id, v) => { const el = chEl(id); if (el && v !== undefined && v !== null) el.value = v }
  set('chId', cfg.id)
  set('chName', cfg.name)
  set('chDialogueName', cfg.dialogue_name)
  set('chPortrait', cfg.portrait_asset)
  for (const [suffix, key] of CH_SELECTS) set('ch' + suffix, cfg[key])
  for (const [suffix, key, , , , scale] of CH_SLIDERS) {
    if (cfg[key] !== undefined && cfg[key] !== null) set('ch' + suffix, Math.round(cfg[key] * scale * 100) / 100)
  }
  for (const [suffix, key] of CH_COLORS) set('ch' + suffix, chRgbToHex(cfg[key]))
  if (Array.isArray(cfg.closeup_offset)) set('chCloseup', cfg.closeup_offset.join(','))
  chRefreshLabels()
  chRefreshPreview()
}

function chRefreshLabels() {
  for (const [suffix, , , , , scale] of CH_SLIDERS) {
    const val = chEl('ch' + suffix + 'Val')
    const raw = chNum('ch' + suffix, 0)
    if (val) val.textContent = scale === 100 ? `${Math.round(raw)}%` : raw.toFixed(2)
  }
}

function chDescribe(cfg) {
  let out = `${cfg.body_type || 'average'} ${cfg.outfit_style || 'casual'} ${cfg.name || 'Hero'}`
  if (cfg.hair_style && cfg.hair_style !== 'bald' && cfg.hair_style !== 'none') out += `, ${cfg.hair_style} hair`
  if (cfg.facial_hair && cfg.facial_hair !== 'none') out += `, ${cfg.facial_hair} facial hair`
  if (cfg.tattoo_style && cfg.tattoo_style !== 'none') out += `, ${cfg.tattoo_style} tattoo`
  if (cfg.scar_style && cfg.scar_style !== 'none') out += `, scar (${cfg.scar_style})`
  if (cfg.accessory && cfg.accessory !== 'none') out += `, wearing ${cfg.accessory}`
  return out
}

function chPortraitPrompt(cfg) {
  const tone = Array.isArray(cfg.skin_tone) ? cfg.skin_tone.map(v => Number(v).toFixed(2)).join(',') : '0.85,0.65,0.50'
  let out = `portrait of ${cfg.dialogue_name || cfg.name || 'Hero'}, ${cfg.body_type || 'average'} body, ${cfg.face_shape || 'oval'} face, ${cfg.hair_style || 'short'} hair, ${cfg.outfit_style || 'casual'} outfit, skin tone (${tone})`
  if (cfg.accessory && cfg.accessory !== 'none') out += `, wearing ${cfg.accessory}`
  return out
}

function chRefreshPreview() {
  const cfg = chConfigFromUi()
  const desc = chEl('chDescOut')
  if (desc) desc.textContent = '“' + chDescribe(cfg) + '” — this exact character is the player in gameplay, dialogue, and cutscene close-ups.'
  const prompt = chEl('chPortraitOut')
  if (prompt) prompt.textContent = chPortraitPrompt(cfg)
  const badge = chEl('chBadge')
  if (badge) badge.textContent = `${cfg.id || 'hero'} · ${cfg.dialogue_name || cfg.name || 'Hero'}`
}

function chStatus(text) {
  const box = chEl('chStatus')
  if (box) box.textContent = text
}

function chCollectionFromUi() {
  const cfg = chConfigFromUi()
  const base = charSaved && Array.isArray(charSaved.characters) ? charSaved.characters : []
  const characters = base.filter(c => c.id !== cfg.id)
  characters.push(cfg)
  return {
    format: 'neon.characters.v1',
    id: 'characters',
    active_id: cfg.id,
    characters,
  }
}

async function chLoadSaved() {
  const res = JSON.parse(await invoke('characters_load_config'))
  charSaved = res
  return res
}

function chRandomize() {
  const pick = (arr) => arr[Math.floor(Math.random() * arr.length)]
  const rnd = () => Math.round(Math.random() * 100) / 100
  const set = (id, v) => { const el = chEl(id); if (el) el.value = v }
  set('chBodyType', pick(['slender', 'average', 'athletic', 'robust', 'tiny']))
  set('chFaceShape', pick(['oval', 'square', 'round', 'heart', 'long']))
  set('chHairStyle', pick(['bald', 'short', 'buzz', 'long', 'ponytail', 'bun', 'mohawk', 'bob', 'spiky', 'curly', 'braids']))
  set('chFacialHair', pick(['none', 'stubble', 'beard', 'mustache', 'goatee']))
  set('chOutfitStyle', pick(['casual', 'armor', 'robe', 'uniform', 'suit', 'sporty', 'fantasy', 'scifi', 'custom']))
  set('chOutfitPattern', pick(['solid', 'striped', 'checked', 'camo', 'trim']))
  set('chTattooStyle', pick(['none', 'tribal', 'flame', 'dragon', 'symbol', 'band']))
  set('chTattooSide', pick(['left', 'right', 'both']))
  set('chScarStyle', pick(['none', 'cheek', 'brow', 'chin', 'multiple']))
  set('chAccessory', pick(['none', 'glasses', 'hat', 'cap', 'helmet', 'earrings', 'necklace', 'scarf', 'hood', 'backpack', 'visor', 'halo', 'crown']))
  for (const [suffix, , , , , scale] of CH_SLIDERS) {
    const el = chEl('ch' + suffix)
    if (el) el.value = Math.round((Number(el.min) + Math.random() * (Number(el.max) - Number(el.min))) * scale * 100) / 100
  }
  const hex = () => '#' + Math.floor(Math.random() * 0xffffff).toString(16).padStart(6, '0')
  for (const [suffix] of CH_COLORS) set('ch' + suffix, hex())
  chRefreshLabels()
  chRefreshPreview()
  chStatus('Randomized a new hero. Press Save preset to keep it, or Spawn player into scene to try it in-game.')
}

async function initCharacterPane() {
  if (charLoaded) return
  charLoaded = true
  try {
    const res = JSON.parse(await invoke('characters_presets'))
    charPresets = Array.isArray(res.presets) ? res.presets : []
  } catch (e) {
    charPresets = []
  }
  const sel = chEl('chPreset')
  if (sel) {
    sel.innerHTML = ''
    for (const p of charPresets) {
      const opt = document.createElement('option')
      opt.value = p.id
      opt.textContent = `${p.name || p.id} (${p.id})`
      sel.append(opt)
    }
    sel.onchange = () => {
      const preset = charPresets.find(p => p.id === sel.value) || charPresets[0]
      if (preset) {
        chApplyToUi(preset)
        chStatus(`Preset loaded: ${preset.name || preset.id}. Tweak the sliders, then Save preset or Spawn player into scene.`)
      }
    }
  }
  // Live label + preview updates on every slider/select/color change.
  const pane = chEl('characters')
  pane?.addEventListener('input', () => { chRefreshLabels(); chRefreshPreview() })
  pane?.addEventListener('change', () => { chRefreshLabels(); chRefreshPreview() })

  try {
    const saved = await chLoadSaved()
    const active = (Array.isArray(saved.characters) ? saved.characters : []).find(c => c.id === saved.active_id)
    if (active) chApplyToUi(active)
    else if (charPresets.length) chApplyToUi(charPresets[0])
  } catch (e) {
    if (charPresets.length) chApplyToUi(charPresets[0])
  }
  chRefreshPreview()

  chEl('chSaveBtn')?.addEventListener('click', async () => {
    try {
      const collection = chCollectionFromUi()
      await invoke('characters_save_config', { jsonText: JSON.stringify(collection) })
      charSaved = collection
      chStatus(`Saved "${collection.active_id}" as the active player in logic/characters.json. It ships in the native export with the Characters system.`)
    } catch (e) {
      chStatus('Save failed: ' + String(e))
    }
  })
  chEl('chLoadBtn')?.addEventListener('click', async () => {
    try {
      const saved = await chLoadSaved()
      const list = Array.isArray(saved.characters) ? saved.characters : []
      const active = list.find(c => c.id === saved.active_id) || list[list.length - 1]
      if (active) chApplyToUi(active)
      chStatus(`Reloaded ${list.length} saved character(s) from logic/characters.json. Active: ${saved.active_id || '(first)'}.`)
    } catch (e) {
      chStatus('Load failed: ' + String(e))
    }
  })
  chEl('chSpawnBtn')?.addEventListener('click', async () => {
    if (charBusy) return
    charBusy = true
    try {
      const res = JSON.parse(await invoke('character_apply_scene', { jsonText: JSON.stringify(chCollectionFromUi()) }))
      charSaved = res.characters || charSaved
      chStatus(`Player "${res.entity}" is now in ${res.scene_path} with the ${res.active_id} appearance. Dialogue/cutscene speakers named “player”, “you”, or “${res.display_name}” resolve to this same character.`)
      if (typeof syncSceneTab === 'function' && res.scene_path && res.scene_text) syncSceneTab(res.scene_path, res.scene_text)
      if (typeof refreshProject === 'function') await refreshProject()
    } catch (e) {
      chStatus('Spawn failed: ' + String(e))
    } finally {
      charBusy = false
    }
  })
  chEl('chTestBtn')?.addEventListener('click', async () => {
    try {
      const cfg = chConfigFromUi()
      const other = charPresets.find(p => p.id !== cfg.id) || cfg
      const script = {
        characters: [cfg, other],
        active_id: cfg.id,
        steps: [
          { dt: 0.1, say: 'player' },
          { dt: 0.1, switch_to: other.id },
          { dt: 0.1, say: 'player' },
          { dt: 0.1, say: 'Shopkeeper' },
        ],
      }
      const res = JSON.parse(await invoke('characters_simulate', { scriptJson: JSON.stringify(script) }))
      const lines = (Array.isArray(res.trace) ? res.trace : []).map(t =>
        `t=${Number(t.t).toFixed(1)} say="${t.speaker_input}" → ${t.speaker_resolved ? `${t.speaker_resolved} (${t.character_id})` : '(NPC unchanged)'}${t.switched ? ' · SWITCHED' : ''}`)
      chStatus(['Instant-switch test (same rules as the C++ engine):', ...lines].join('\n'))
    } catch (e) {
      chStatus('Test failed: ' + String(e))
    }
  })
  chEl('chRandomBtn')?.addEventListener('click', chRandomize)
  chEl('chResetBtn')?.addEventListener('click', () => {
    const preset = charPresets.find(p => p.id === chEl('chPreset')?.value) || charPresets[0]
    if (preset) chApplyToUi(preset)
    chStatus('Reset to the selected preset.')
  })
}
