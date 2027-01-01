// Pet & Companion AI — lives inside the NPC Creator pane (section 4).
// Talks to neon-core pets.rs via Tauri commands: pets_presets,
// pets_load_config, pets_save_config, pets_simulate, pet_spawn.
// The preview runs the same brain rules as the native C++ engine
// (engine/ai/pet_companion.*), throttled + cheap for weak laptops.
let petLoaded = false
let petPresets = []
let petSteps = []
let petBusy = false

function petEl(id) { return document.getElementById(id) }
function petNum(id, def) {
  const v = Number(petEl(id)?.value)
  return Number.isFinite(v) ? v : def
}
function petText(id) { return (petEl(id)?.value || '').trim() }

function petConfigFromUi() {
  return {
    id: petText('petId') || 'buddy',
    name: petText('petName') || petText('petId') || 'Buddy',
    species: petEl('petPresetSelect')?.value || 'dog',
    npc_id: petText('petNpcId'),
    loyalty: Math.min(1, Math.max(0, petNum('petLoyalty', 80) / 100)),
    speed: petNum('petSpeed', 5.5),
    follow_distance: petNum('petFollowDist', 2.0),
    teleport_range: petNum('petTeleportRange', 30),
    attack_damage: petNum('petDamage', 10),
    attack_range: petNum('petAttackRange', 2.0),
    attack_cooldown: petNum('petAttackCd', 1.0),
    tame_threshold: Math.min(1, Math.max(0, petNum('petTameThreshold', 70) / 100)),
    tame_gain: petNum('petTameGain', 25) / 100,
    loyalty_decay: petNum('petDecay', 4) / 1000,
    tameable: !!petEl('petTameable')?.checked,
    can_fetch: !!petEl('petCanFetch')?.checked,
    can_ride: !!petEl('petCanRide')?.checked,
    can_attack: !!petEl('petCanAttack')?.checked,
    tame_item: petText('petTameItem'),
    tame_flag: petText('petTameFlag'),
    sounds: {
      idle: petText('petSndIdle'),
      happy: petText('petSndHappy'),
      alert: petText('petSndAlert'),
      attack: petText('petSndAttack'),
      fetch: petText('petSndFetch'),
      return: petText('petSndReturn'),
      sit: petText('petSndSit'),
    },
    reactions: {
      tamed: petText('petFlagTamed'),
      fetched: petText('petFlagFetched'),
      attacked: petText('petFlagAttacked'),
    },
    emotions: {
      happy_above: Math.min(1, Math.max(0, petNum('petHappyAbove', 75) / 100)),
      scared_below: Math.min(1, Math.max(0, petNum('petScaredBelow', 30) / 100)),
      hungry_below: Math.min(1, Math.max(0, petNum('petHungryBelow', 35) / 100)),
    },
  }
}

function petApplyToUi(cfg) {
  if (!cfg) return
  const set = (id, v) => { const el = petEl(id); if (el && v !== undefined && v !== null) el.value = v }
  set('petId', cfg.id)
  set('petName', cfg.name)
  set('petNpcId', cfg.npc_id)
  set('petPresetSelect', cfg.species)
  set('petLoyalty', Math.round((cfg.loyalty ?? 0.75) * 100))
  set('petSpeed', cfg.speed)
  set('petFollowDist', cfg.follow_distance)
  set('petTeleportRange', cfg.teleport_range)
  set('petDamage', cfg.attack_damage)
  set('petAttackRange', cfg.attack_range)
  set('petAttackCd', cfg.attack_cooldown)
  set('petTameThreshold', Math.round((cfg.tame_threshold ?? 0.7) * 100))
  set('petTameGain', Math.round((cfg.tame_gain ?? 0.25) * 100))
  set('petDecay', Math.round((cfg.loyalty_decay ?? 0.004) * 1000))
  set('petTameItem', cfg.tame_item)
  set('petTameFlag', cfg.tame_flag)
  const check = (id, v) => { const el = petEl(id); if (el) el.checked = v !== false }
  check('petTameable', cfg.tameable)
  check('petCanFetch', cfg.can_fetch)
  check('petCanRide', cfg.can_ride)
  check('petCanAttack', cfg.can_attack)
  const s = cfg.sounds || {}
  set('petSndIdle', s.idle); set('petSndHappy', s.happy); set('petSndAlert', s.alert)
  set('petSndAttack', s.attack); set('petSndFetch', s.fetch); set('petSndReturn', s.return); set('petSndSit', s.sit)
  const r = cfg.reactions || {}
  set('petFlagTamed', r.tamed); set('petFlagFetched', r.fetched); set('petFlagAttacked', r.attacked)
  const e = cfg.emotions || {}
  set('petHappyAbove', Math.round((e.happy_above ?? 0.75) * 100))
  set('petScaredBelow', Math.round((e.scared_below ?? 0.3) * 100))
  set('petHungryBelow', Math.round((e.hungry_below ?? 0.35) * 100))
}

function petLogLine(text) {
  const log = petEl('petSimLog')
  if (!log) return
  const div = document.createElement('div')
  div.textContent = text
  log.append(div)
  log.scrollTop = log.scrollHeight
}

async function petRunStep(step, label) {
  if (petBusy) return
  petBusy = true
  try {
    petSteps.push(step)
    const script = {
      pet: petConfigFromUi(),
      pos: [0, 0, 0],
      owner: [0, 0, 0],
      steps: petSteps,
    }
    const res = JSON.parse(await invoke('pets_simulate', { scriptJson: JSON.stringify(script) }))
    const trace = Array.isArray(res.trace) ? res.trace : []
    const last = trace[trace.length - 1] || {}
    const badge = petEl('petStateBadge')
    if (badge) badge.textContent = `${res.final_state || '?'} · ${res.final_emotion || '?'} · loyalty ${Math.round((res.loyalty ?? 0) * 100)}${res.tamed ? '' : ' · wild'}`
    const bits = [`${label}: ${res.final_state}/${res.final_emotion}`]
    if (step.command) bits.push(last.accepted === false ? 'REFUSED' : 'accepted')
    if (last.tamed_now) bits.push('TAMED!')
    if (last.attack_hit) bits.push(`hit for ${last.damage}`)
    if (last.teleport) bits.push('teleport catch-up')
    if (last.sound) bits.push(`sound: ${last.sound}`)
    petLogLine(bits.join(' · '))
    const flags = Array.isArray(res.flags) ? res.flags : []
    const interesting = flags.filter(f => /fetched|attacked|tamed/.test(f.name) && f.value === 'true')
    if (interesting.length) petLogLine('Flags: ' + interesting.map(f => `${f.name}=${f.value}`).join(', '))
  } catch (e) {
    petLogLine('Preview failed: ' + String(e))
  } finally {
    petBusy = false
  }
}

async function initPetPane() {
  if (petLoaded) return
  petLoaded = true
  try {
    const res = JSON.parse(await invoke('pets_presets'))
    petPresets = Array.isArray(res.presets) ? res.presets : []
  } catch (e) {
    petPresets = []
  }
  const sel = petEl('petPresetSelect')
  if (sel) {
    sel.innerHTML = ''
    for (const p of petPresets) {
      const opt = document.createElement('option')
      opt.value = p.species || p.id
      opt.textContent = `${p.name || p.id} (${p.species || p.id})`
      opt.dataset.presetId = p.id
      sel.append(opt)
    }
    sel.onchange = () => {
      const preset = petPresets.find(p => (p.species || p.id) === sel.value) || petPresets[0]
      if (preset) {
        petApplyToUi(preset)
        petSteps = []
        petLogLine(`Preset loaded: ${preset.name || preset.id}. Feed it to tame, then try commands.`)
      }
    }
  }
  if (petPresets.length) petApplyToUi(petPresets[0])

  petEl('petBtnFeed')?.addEventListener('click', () => petRunStep({ dt: 0.1, feed: true }, 'Feed'))
  petEl('petBtnPet')?.addEventListener('click', () => petRunStep({ dt: 0.1, pet: true }, 'Pet'))
  petEl('petBtnFollow')?.addEventListener('click', () => petRunStep({ dt: 0.5, command: 'follow', owner: [12, 0, 0] }, 'Follow'))
  petEl('petBtnSit')?.addEventListener('click', () => petRunStep({ dt: 0.3, command: 'sit' }, 'Sit'))
  petEl('petBtnStay')?.addEventListener('click', () => petRunStep({ dt: 0.3, command: 'stay' }, 'Stay'))
  petEl('petBtnFetch')?.addEventListener('click', () => petRunStep({ dt: 1.2, command: 'fetch', item: [6, 0, 0], owner: [0, 0, 0] }, 'Fetch'))
  petEl('petBtnRide')?.addEventListener('click', () => petRunStep({ dt: 0.3, command: 'ride', vehicle: [20, 0, 0], seat: [0, 1.5, 0] }, 'Ride'))
  petEl('petBtnAttack')?.addEventListener('click', () => petRunStep({ dt: 0.5, command: 'attack', target: [3, 0, 0] }, 'Attack'))
  petEl('petBtnIgnore')?.addEventListener('click', () => petRunStep({ dt: 0.5, ignore: 20 }, 'Ignore 20s'))
  petEl('petBtnRelease')?.addEventListener('click', () => petRunStep({ dt: 0.3, command: 'release' }, 'Release'))

  petEl('petSaveBtn')?.addEventListener('click', async () => {
    try {
      const cfg = petConfigFromUi()
      const existing = JSON.parse(await invoke('pets_load_config'))
      const pets = (Array.isArray(existing.pets) ? existing.pets : []).filter(p => p.id !== cfg.id)
      pets.push(cfg)
      await invoke('pets_save_config', { jsonText: JSON.stringify({ format: 'neon.pets.v1', id: 'pets', pets }) })
      petLogLine(`Saved "${cfg.id}" to logic/pets.json — it ships in the native export with the Pets system.`)
    } catch (e) {
      petLogLine('Save failed: ' + String(e))
    }
  })
  petEl('petLoadBtn')?.addEventListener('click', async () => {
    try {
      const res = JSON.parse(await invoke('pets_load_config'))
      const pets = Array.isArray(res.pets) ? res.pets : []
      if (pets.length) petApplyToUi(pets[pets.length - 1])
      petLogLine(`Reloaded ${pets.length} saved pet(s) from logic/pets.json.`)
    } catch (e) {
      petLogLine('Load failed: ' + String(e))
    }
  })
  petEl('petSpawnBtn')?.addEventListener('click', async () => {
    const box = petEl('petResult')
    try {
      const res = JSON.parse(await invoke('pet_spawn', { specJson: JSON.stringify(petConfigFromUi()) }))
      if (box) {
        box.hidden = false
        box.textContent = [
          `Spawned pet "${res.entity_name}" into ${res.scene_path}`,
          `Config saved: ${res.pets_path}`,
          res.glb_path ? `GLB: ${res.glb_path}` : '',
          res.model_path ? `Model: ${res.model_path}` : '',
          'The pet uses the same dialogue/quest flags as NPCs — wire reactions in TriggerGraph/Dialogue.',
        ].filter(Boolean).join('\n')
      }
      petLogLine(`Spawned "${res.entity_name}" into the scene with full pet config.`)
      if (typeof syncSceneTab === 'function' && res.scene_path && res.scene_text) syncSceneTab(res.scene_path, res.scene_text)
      if (typeof refreshProject === 'function') await refreshProject()
    } catch (e) {
      if (box) { box.hidden = false; box.textContent = 'Spawn failed: ' + String(e) }
    }
  })
}
