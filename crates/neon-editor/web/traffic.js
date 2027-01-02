'use strict'
// Traffic & City Life pane: cars that stop at traffic lights, pedestrians
// crossing streets, crowds that walk, wait, and flee from danger. You control
// traffic density, schedules, and rush hour; agents far from the player sleep
// (streaming-chunk LOD), so huge streamed cities stay smooth on weak PCs.
// Config lives in logic/traffic.json (neon.traffic.v1); the preview runs the
// exact same rules the native C++ engine runs in the exported game.
let trafficInitDone = false
let trafficCfg = null // TrafficConfig currently being edited (single city)

function trafficEl(id) { return document.getElementById(id) }
function trafficNum(id, fallback) {
  const v = parseFloat(trafficEl(id)?.value)
  return Number.isFinite(v) ? v : fallback
}
function trafficEsc(s) {
  return String(s ?? '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]))
}
function trafficStatus(text, warn) {
  const el = trafficEl('tcStatus')
  if (!el) return
  el.textContent = text
  el.style.borderColor = warn ? 'rgba(255,170,60,.55)' : ''
}

function trafficApplyToForm(cfg) {
  trafficCfg = cfg
  const set = (id, v) => { const el = trafficEl(id); if (el) el.value = v }
  set('tcDensity', Math.round((cfg.density ?? 0.6) * 100))
  set('tcMaxCars', cfg.max_cars ?? 24)
  set('tcMaxPeds', cfg.max_pedestrians ?? 40)
  set('tcMaxCrowd', cfg.max_crowd ?? 60)
  set('tcThink', cfg.think_interval ?? 0.25)
  set('tcChunkSize', cfg.chunk_size ?? 64)
  set('tcActiveRadius', cfg.active_radius ?? 96)
  set('tcSleepRadius', cfg.sleep_radius ?? 160)
  set('tcCarGap', cfg.car_gap ?? 4)
  set('tcBrakeDistance', cfg.brake_distance ?? 12)
  set('tcPedSpeed', cfg.ped_speed ?? 1.4)
  set('tcFleeMult', cfg.flee_speed_mult ?? 2.2)
  set('tcDangerRadius', cfg.danger_radius ?? 18)
  set('tcFleeMemory', cfg.flee_memory_secs ?? 6)
  set('tcHornInterval', cfg.horn_interval ?? 8)
  set('tcDayLength', cfg.day_length_hours ?? 24)
  set('tcStartHour', cfg.start_hour ?? 8)
  set('tcWeatherSlowdown', cfg.weather_slowdown ?? 0.7)
  set('tcHornSound', cfg.horn_sound ?? '')
  set('tcSirenSound', cfg.siren_sound ?? '')
  set('tcCrowdSound', cfg.crowd_sound ?? '')
  set('tcFlagRush', cfg.flag_rush_hour ?? '')
  set('tcFlagDensity', cfg.flag_density ?? '')
  trafficRenderRushWindows(cfg.rush_windows || [])
  trafficRenderLights(cfg.lights || [])
  trafficRenderLanes(cfg.lanes || [])
  trafficRenderCrosswalks(cfg.crosswalks || [])
  trafficSaveLocal()
}

function trafficReadForm() {
  const base = trafficCfg || { id: 'downtown', lights: [], lanes: [], crosswalks: [], rush_windows: [] }
  const get = id => trafficEl(id)?.value ?? ''
  return {
    id: base.id || 'downtown',
    lights: base.lights || [],
    lanes: base.lanes || [],
    crosswalks: base.crosswalks || [],
    density: Math.min(1, Math.max(0, trafficNum('tcDensity', 60) / 100)),
    max_cars: Math.max(0, Math.round(trafficNum('tcMaxCars', 24))),
    max_pedestrians: Math.max(0, Math.round(trafficNum('tcMaxPeds', 40))),
    max_crowd: Math.max(0, Math.round(trafficNum('tcMaxCrowd', 60))),
    think_interval: Math.max(0.01, trafficNum('tcThink', 0.25)),
    chunk_size: Math.max(4, trafficNum('tcChunkSize', 64)),
    active_radius: Math.max(0, trafficNum('tcActiveRadius', 96)),
    sleep_radius: Math.max(trafficNum('tcActiveRadius', 96), trafficNum('tcSleepRadius', 160)),
    car_gap: Math.max(0, trafficNum('tcCarGap', 4)),
    brake_distance: Math.max(0, trafficNum('tcBrakeDistance', 12)),
    ped_speed: Math.max(0, trafficNum('tcPedSpeed', 1.4)),
    flee_speed_mult: Math.max(0, trafficNum('tcFleeMult', 2.2)),
    danger_radius: Math.max(0, trafficNum('tcDangerRadius', 18)),
    flee_memory_secs: Math.max(0, trafficNum('tcFleeMemory', 6)),
    horn_interval: Math.max(0, trafficNum('tcHornInterval', 8)),
    rush_windows: base.rush_windows || [],
    day_length_hours: Math.max(0.01, trafficNum('tcDayLength', 24)),
    start_hour: trafficNum('tcStartHour', 8),
    weather_slowdown: Math.min(1, Math.max(0, trafficNum('tcWeatherSlowdown', 0.7))),
    horn_sound: get('tcHornSound').trim(),
    siren_sound: get('tcSirenSound').trim(),
    crowd_sound: get('tcCrowdSound').trim(),
    flag_rush_hour: get('tcFlagRush').trim(),
    flag_density: get('tcFlagDensity').trim(),
  }
}

function trafficSaveLocal() {
  try { localStorage.setItem('neon-traffic-cfg', JSON.stringify(trafficCfg)) } catch { /* private mode */ }
}
function trafficLoadLocal() {
  try {
    const raw = localStorage.getItem('neon-traffic-cfg')
    return raw ? JSON.parse(raw) : null
  } catch { return null }
}

function trafficRenderRushWindows(windows) {
  const host = trafficEl('tcRushList')
  if (!host) return
  host.innerHTML = ''
  windows.forEach((w, i) => {
    const row = document.createElement('div')
    row.className = 'gs-row'
    row.innerHTML =
      `<label>Start hour<input type="number" step="0.5" min="0" max="24" value="${trafficEsc(w.start_hour)}" data-rush="start_hour" data-i="${i}"></label>` +
      `<label>End hour<input type="number" step="0.5" min="0" max="24" value="${trafficEsc(w.end_hour)}" data-rush="end_hour" data-i="${i}"></label>` +
      `<label>Multiplier<input type="number" step="0.1" min="0" value="${trafficEsc(w.multiplier)}" data-rush="multiplier" data-i="${i}"></label>` +
      `<label>Label<input type="text" value="${trafficEsc(w.label || '')}" data-rush="label" data-i="${i}"></label>` +
      `<button type="button" class="mini-btn" data-rush-del="${i}">Remove</button>`
    host.appendChild(row)
  })
  if (!windows.length) host.innerHTML = '<p class="gs-note">No rush windows — traffic density stays at the base value all day.</p>'
  host.querySelectorAll('[data-rush]').forEach(input => {
    input.addEventListener('change', () => {
      const i = Number(input.dataset.i)
      const key = input.dataset.rush
      if (!trafficCfg?.rush_windows?.[i]) return
      trafficCfg.rush_windows[i][key] = key === 'label' ? input.value : parseFloat(input.value) || 0
      trafficSaveLocal()
    })
  })
  host.querySelectorAll('[data-rush-del]').forEach(btn => {
    btn.addEventListener('click', () => {
      trafficCfg.rush_windows.splice(Number(btn.dataset.rushDel), 1)
      trafficRenderRushWindows(trafficCfg.rush_windows)
      trafficSaveLocal()
    })
  })
}

function trafficRenderLights(lights) {
  const host = trafficEl('tcLightList')
  if (!host) return
  host.innerHTML = ''
  lights.forEach((l, i) => {
    const row = document.createElement('div')
    row.className = 'gs-row'
    row.innerHTML =
      `<label>ID<input type="text" value="${trafficEsc(l.id)}" data-light="id" data-i="${i}"></label>` +
      `<label>Green (s)<input type="number" step="1" min="0.5" value="${trafficEsc(l.green_secs)}" data-light="green_secs" data-i="${i}"></label>` +
      `<label>Amber (s)<input type="number" step="0.5" min="0" value="${trafficEsc(l.amber_secs)}" data-light="amber_secs" data-i="${i}"></label>` +
      `<label>Red (s)<input type="number" step="1" min="0" value="${trafficEsc(l.red_secs ?? l.green_secs)}" data-light="red_secs" data-i="${i}"></label>` +
      `<label>Phase offset (s)<input type="number" step="1" value="${trafficEsc(l.phase_offset)}" data-light="phase_offset" data-i="${i}"></label>` +
      `<button type="button" class="mini-btn" data-light-del="${i}">Remove</button>`
    host.appendChild(row)
  })
  if (!lights.length) host.innerHTML = '<p class="gs-note">No traffic lights.</p>'
  host.querySelectorAll('[data-light]').forEach(input => {
    input.addEventListener('change', () => {
      const i = Number(input.dataset.i)
      const key = input.dataset.light
      if (!trafficCfg?.lights?.[i]) return
      trafficCfg.lights[i][key] = key === 'id' ? input.value : parseFloat(input.value) || 0
      trafficSaveLocal()
    })
  })
  host.querySelectorAll('[data-light-del]').forEach(btn => {
    btn.addEventListener('click', () => {
      trafficCfg.lights.splice(Number(btn.dataset.lightDel), 1)
      trafficRenderLights(trafficCfg.lights)
      trafficSaveLocal()
    })
  })
}

function trafficRenderLanes(lanes) {
  const host = trafficEl('tcLaneList')
  if (!host) return
  host.innerHTML = ''
  lanes.forEach((l, i) => {
    const row = document.createElement('div')
    row.className = 'gs-row'
    row.innerHTML =
      `<label>ID<input type="text" value="${trafficEsc(l.id)}" data-lane="id" data-i="${i}"></label>` +
      `<label>Speed limit<input type="number" step="0.5" min="0" value="${trafficEsc(l.speed_limit)}" data-lane="speed_limit" data-i="${i}"></label>` +
      `<label>Light ID<input type="text" value="${trafficEsc(l.light_id || '')}" data-lane="light_id" data-i="${i}"></label>` +
      `<label>Loop lane<input type="checkbox" ${l.loop_lane ? 'checked' : ''} data-lane="loop_lane" data-i="${i}"></label>` +
      `<button type="button" class="mini-btn" data-lane-del="${i}">Remove</button>`
    host.appendChild(row)
  })
  if (!lanes.length) host.innerHTML = '<p class="gs-note">No lanes — add one, or load the downtown preset.</p>'
  host.querySelectorAll('[data-lane]').forEach(input => {
    input.addEventListener('change', () => {
      const i = Number(input.dataset.i)
      const key = input.dataset.lane
      if (!trafficCfg?.lanes?.[i]) return
      trafficCfg.lanes[i][key] = input.type === 'checkbox' ? input.checked : (key === 'speed_limit' ? parseFloat(input.value) || 0 : input.value)
      trafficSaveLocal()
    })
  })
  host.querySelectorAll('[data-lane-del]').forEach(btn => {
    btn.addEventListener('click', () => {
      trafficCfg.lanes.splice(Number(btn.dataset.laneDel), 1)
      trafficRenderLanes(trafficCfg.lanes)
      trafficSaveLocal()
    })
  })
}

function trafficRenderCrosswalks(crosswalks) {
  const host = trafficEl('tcCrosswalkList')
  if (!host) return
  host.innerHTML = ''
  crosswalks.forEach((x, i) => {
    const row = document.createElement('div')
    row.className = 'gs-row'
    row.innerHTML =
      `<label>ID<input type="text" value="${trafficEsc(x.id)}" data-xw="id" data-i="${i}"></label>` +
      `<label>Light ID<input type="text" value="${trafficEsc(x.light_id || '')}" data-xw="light_id" data-i="${i}"></label>` +
      `<label>Wait (s)<input type="number" step="0.5" min="0" value="${trafficEsc(x.wait_secs)}" data-xw="wait_secs" data-i="${i}"></label>` +
      `<button type="button" class="mini-btn" data-xw-del="${i}">Remove</button>`
    host.appendChild(row)
  })
  if (!crosswalks.length) host.innerHTML = '<p class="gs-note">No crosswalks.</p>'
  host.querySelectorAll('[data-xw]').forEach(input => {
    input.addEventListener('change', () => {
      const i = Number(input.dataset.i)
      const key = input.dataset.xw
      if (!trafficCfg?.crosswalks?.[i]) return
      trafficCfg.crosswalks[i][key] = key === 'wait_secs' ? parseFloat(input.value) || 0 : input.value
      trafficSaveLocal()
    })
  })
  host.querySelectorAll('[data-xw-del]').forEach(btn => {
    btn.addEventListener('click', () => {
      trafficCfg.crosswalks.splice(Number(btn.dataset.xwDel), 1)
      trafficRenderCrosswalks(trafficCfg.crosswalks)
      trafficSaveLocal()
    })
  })
}

function trafficCollectionJson(cfg) {
  return JSON.stringify({ format: 'neon.traffic.v1', id: 'traffic', traffic: [cfg] })
}

async function trafficRunSimulation() {
  const cfg = trafficReadForm()
  trafficCfg = cfg
  const dangerOn = trafficEl('tcDangerOn')?.checked
  const steps = []
  const total = Math.max(1, Math.round(trafficNum('tcSimSteps', 120)))
  const dt = Math.max(0.01, trafficNum('tcSimDt', 0.1))
  const dangerStep = Math.floor(total / 2)
  for (let i = 0; i < total; i++) {
    const step = { dt }
    if (dangerOn && i === dangerStep) {
      step.danger = [trafficNum('tcDangerX', 0), 0, trafficNum('tcDangerZ', -9)]
      step.has_danger = true
    }
    if (dangerOn && i > dangerStep + 4) step.has_danger = false
    steps.push(step)
  }
  const script = {
    traffic: cfg,
    player: [trafficNum('tcPlayerX', 0), 0, trafficNum('tcPlayerZ', 0)],
    steps,
  }
  const weather = trafficEl('tcWeather')?.value || ''
  if (weather) steps.forEach(s => { s.weather = weather })
  let out
  try {
    out = JSON.parse(await invoke('traffic_simulate', { scriptJson: JSON.stringify(script) }))
  } catch (e) {
    trafficStatus('Simulation failed: ' + (e?.message || e), true)
    return
  }
  trafficRenderSummary(out)
}

function trafficRenderSummary(out) {
  const badge = trafficEl('tcBadge')
  if (badge) {
    badge.textContent = out.rush_hour ? 'Rush hour!' : 'City life'
    badge.className = 'pt-badge' + (out.rush_hour ? ' warning' : '')
  }
  const lines = []
  lines.push(`Game hour ${Number(out.hour || 0).toFixed(2)} · clock ${Number(out.clock_secs || 0).toFixed(1)}s · rush ${out.rush_hour ? 'YES' : 'no'} (×${Number(out.rush_multiplier || 1).toFixed(2)})`)
  lines.push(`Effective density ${Math.round((out.effective_density || 0) * 100)}% · cars ${out.cars_active}/${out.cars_total} active · pedestrians ${out.peds_active}/${out.peds_total} active · sleeping ${out.sleeping_agents} (streaming LOD)`)
  const trace = out.trace || []
  const waited = trace.some(s => (s.cars_waiting || 0) > 0)
  const drove = trace.some(s => (s.cars_driving || 0) > 0)
  const crossed = trace.some(s => (s.peds_crossing || 0) > 0)
  const fled = trace.some(s => (s.peds_fleeing || 0) > 0)
  const honked = trace.some(s => (s.sounds || []).length > 0)
  lines.push(`Story: cars drove ${drove ? 'yes' : 'no'} · waited at lights ${waited ? 'yes' : 'no'} · peds crossed ${crossed ? 'yes' : 'no'} · crowd fled danger ${fled ? 'YES' : 'no'} · horns ${honked ? 'yes' : 'no'}`)
  const lights = (out.lights || []).map(l => `${l.id}: ${l.state}`).join(' · ')
  if (lights) lines.push('Lights now: ' + lights)
  const flags = (out.flags || []).slice(0, 10).map(f => `${f.name} = ${f.value}`).join(' · ')
  if (flags) lines.push('Flags: ' + flags)
  const host = trafficEl('tcSimOut')
  if (host) host.textContent = lines.join('\n')
  const chunkHost = trafficEl('tcChunkOut')
  if (chunkHost) {
    const rows = (out.chunk_agents || []).map(c => `chunk (${c.chunk_x}, ${c.chunk_z}): ${c.cars} cars · ${c.pedestrians} pedestrians`)
    chunkHost.textContent = rows.length ? rows.join('\n') : 'No agents placed yet.'
  }
  trafficStatus(`Simulation done: ${trace.length} steps, ${out.cars_total} cars, ${out.peds_total} pedestrians/crowd.`)
}

async function initTrafficPane() {
  if (trafficInitDone) return
  trafficInitDone = true
  const on = (id, ev, fn) => trafficEl(id)?.addEventListener(ev, fn)

  on('tcPreset', 'change', async () => {
    const name = trafficEl('tcPreset').value
    try {
      const data = JSON.parse(await invoke('traffic_presets'))
      const preset = (data.presets || []).find(p => p.id === name) || data.presets?.[0]
      if (preset) {
        trafficApplyToForm(preset)
        trafficStatus(`Loaded preset “${preset.id}”.`)
      }
    } catch (e) { trafficStatus('Could not load presets: ' + (e?.message || e), true) }
  })

  on('tcDensity', 'input', () => {
    const el = trafficEl('tcDensityVal')
    if (el) el.textContent = `${Math.round(trafficNum('tcDensity', 60))}%`
  })

  on('tcAddRushBtn', 'click', () => {
    trafficCfg = trafficReadForm()
    trafficCfg.rush_windows = trafficCfg.rush_windows || []
    trafficCfg.rush_windows.push({ start_hour: 17, end_hour: 19, multiplier: 1.5, label: 'rush' })
    trafficRenderRushWindows(trafficCfg.rush_windows)
    trafficSaveLocal()
  })
  on('tcAddLightBtn', 'click', () => {
    trafficCfg = trafficReadForm()
    trafficCfg.lights = trafficCfg.lights || []
    const n = trafficCfg.lights.length + 1
    trafficCfg.lights.push({
      id: `light_${n}`, name: '', pos: [0, 0, -14],
      green_secs: 12, amber_secs: 3, red_secs: 12, phase_offset: 0,
      group: '', facing: [0, 1], horn_sound: '', click_sound: '',
    })
    trafficRenderLights(trafficCfg.lights)
    trafficSaveLocal()
  })
  on('tcAddLaneBtn', 'click', () => {
    trafficCfg = trafficReadForm()
    trafficCfg.lanes = trafficCfg.lanes || []
    const n = trafficCfg.lanes.length + 1
    trafficCfg.lanes.push({
      id: `lane_${n}`, points: [[3, 0, -60], [3, 0, 60]],
      speed_limit: 10, light_id: '', loop_lane: false, crosswalk_id: '',
    })
    trafficRenderLanes(trafficCfg.lanes)
    trafficSaveLocal()
  })
  on('tcAddCrosswalkBtn', 'click', () => {
    trafficCfg = trafficReadForm()
    trafficCfg.crosswalks = trafficCfg.crosswalks || []
    const n = trafficCfg.crosswalks.length + 1
    trafficCfg.crosswalks.push({
      id: `crosswalk_${n}`, points: [[-2, 0, -9], [8, 0, -9]],
      light_id: '', wait_secs: 2,
    })
    trafficRenderCrosswalks(trafficCfg.crosswalks)
    trafficSaveLocal()
  })

  on('tcRunBtn', 'click', () => run(trafficRunSimulation)())
  on('tcSaveBtn', 'click', async () => {
    const cfg = trafficReadForm()
    try {
      const saved = await invoke('traffic_save_config', { jsonText: trafficCollectionJson(cfg) })
      trafficStatus(`Saved to logic/traffic.json — ${saved}`)
    } catch (e) { trafficStatus('Save failed: ' + (e?.message || e), true) }
  })
  on('tcLoadBtn', 'click', async () => {
    try {
      const data = JSON.parse(await invoke('traffic_load_config'))
      const cfg = (data.traffic || [])[0] || data
      trafficApplyToForm(cfg)
      trafficStatus('Loaded logic/traffic.json.')
    } catch (e) { trafficStatus('Load failed: ' + (e?.message || e), true) }
  })
  on('tcApplyBtn', 'click', async () => {
    const cfg = trafficReadForm()
    try {
      const out = JSON.parse(await invoke('traffic_apply_scene', { jsonText: trafficCollectionJson(cfg) }))
      trafficStatus(`Placed ${out.lights} lights, ${out.lanes} lanes, ${out.crosswalks} crosswalks into ${out.scene_path} and saved logic/traffic.json.`)
    } catch (e) { trafficStatus('Apply to scene failed: ' + (e?.message || e), true) }
  })

  // Initial state: local edits first, then the project file / presets.
  const local = trafficLoadLocal()
  if (local && local.id) {
    trafficApplyToForm(local)
    trafficStatus('Restored your last traffic edits from this browser.')
    return
  }
  try {
    const data = JSON.parse(await invoke('traffic_load_config'))
    const cfg = (data.traffic || [])[0] || data
    trafficApplyToForm(cfg)
    trafficStatus('Loaded logic/traffic.json (or the downtown preset).')
  } catch (e) {
    trafficStatus('Traffic pane ready — pick a preset to begin.', true)
  }
}
