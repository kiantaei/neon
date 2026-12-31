/* Director pane: cutscene editor, weather/day-night, procedural worldgen,
   quest tracker & minimap, subtitles/languages, gamepad/touch controls.
   Loaded after app.js; uses the same $, invoke, run, toast helpers. */
'use strict'

const DIR_CS_PATH = 'logic/cutscene.json'
const DIR_W_PATH = 'logic/weather.json'
const DIR_WG_PATH = 'logic/worldgen.json'
const DIR_TR_PATH = 'logic/tracker.json'
const DIR_LANG_PATH = 'assets/lang/language.json'
const DIR_IN_PATH = 'logic/controls.json'

let dirLoaded = false
let dirCs = null, dirCsPlaying = null, dirCsTime = 0
let dirW = null, dirWPresets = []
let dirWG = null
let dirTr = null
let dirLang = null, dirLangSounds = []
let dirIn = null

const dirNum = (v, d = 0) => {
  const n = parseFloat(v)
  return Number.isFinite(n) ? n : d
}
const dirInt = (v, d = 0) => Math.trunc(dirNum(v, d))
const dirStr = (v, d = '') => (v === null || v === undefined ? d : String(v))
const dirEsc = s => String(s ?? '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]))
const dirParse = raw => (typeof raw === 'string' ? JSON.parse(raw) : raw)
const dirIssues = (el, issues) => {
  if (!el) return
  el.replaceChildren()
  for (const issue of issues || []) {
    const div = document.createElement('div')
    div.className = 'dir-issue ' + (String(issue).startsWith('error:') ? 'error' : 'warning')
    div.textContent = String(issue)
    el.append(div)
  }
}
const dirStatus = msg => { const el = $('dirStatus'); if (el) el.textContent = msg }
const dirField = (label, control) => {
  const lab = document.createElement('label')
  lab.className = 'npc-field'
  const span = document.createElement('span')
  span.textContent = label
  lab.append(span, control)
  return lab
}
const dirInput = (value, type = 'text', oninput) => {
  const input = document.createElement('input')
  input.type = type
  input.value = value ?? ''
  if (oninput) input.addEventListener('input', () => oninput(input.value))
  return input
}
const dirSelect = (options, value, onchange) => {
  const sel = document.createElement('select')
  for (const opt of options) sel.append(new Option(opt.label ?? opt, opt.value ?? opt))
  sel.value = value ?? ''
  if (onchange) sel.addEventListener('change', () => onchange(sel.value))
  return sel
}
const dirSetIssues = (id, issues) => dirIssues($(id), issues)

/* ---------------------------------------------------------------- cutscene */

function dirCsCollect() {
  if (!dirCs) return
  dirCs.id = $('dirCsId').value.trim() || dirCs.id
  dirCs.title = $('dirCsTitle').value
  dirCs.duration = Math.max(0, dirNum($('dirCsDuration').value, 0))
  dirCs.fade_in = Math.max(0, dirNum($('dirCsFadeIn').value, 0))
  dirCs.fade_out = Math.max(0, dirNum($('dirCsFadeOut').value, 0))
  dirCs.skippable = $('dirCsSkippable').checked
  dirCs.skip_label = $('dirCsSkipLabel').value || 'Skip'
  dirCs.skip_position = $('dirCsSkipPos').value
}

function dirCsTotal(cs) {
  if (cs.duration > 0) return cs.duration
  return (cs.clips || []).reduce((m, c) => Math.max(m, (c.start || 0) + (c.duration || 0)), 0)
}

function dirCsRenderClips() {
  const wrap = $('dirCsClips')
  wrap.replaceChildren()
  const total = dirCsTotal(dirCs)
  for (const clip of dirCs.clips || []) {
    const row = document.createElement('div')
    row.className = 'dir-clip' + (dirCsTime >= clip.start && dirCsTime <= clip.start + clip.duration ? ' active' : '')
    const kind = document.createElement('div')
    kind.className = 'dir-clip-kind'
    kind.textContent = clip.kind || 'camera'
    const fields = document.createElement('div')
    fields.className = 'dir-clip-fields'
    const add = (label, control) => fields.append(dirField(label, control))
    add('ID', dirInput(clip.id, 'text', v => { clip.id = v }))
    add('Start (s)', dirInput(clip.start, 'number', v => { clip.start = dirNum(v, 0); dirCsRenderClips() }))
    add('Duration (s)', dirInput(clip.duration, 'number', v => { clip.duration = Math.max(0, dirNum(v, 0)); dirCsRenderClips() }))
    if (clip.kind === 'camera' || clip.kind === 'closeup') {
      const keys = clip.camera_keys || []
      const first = keys[0] || { position: [0, 2, 6], look_at: [0, 1, 0], fov: 55 }
      const last = keys[keys.length - 1] || first
      add('Cam from (x,y,z)', dirInput((first.position || []).join(','), 'text', v => {
        const p = v.split(',').map(s => dirNum(s, 0))
        clip.camera_keys = clip.camera_keys || []
        clip.camera_keys[0] = clip.camera_keys[0] || { time: 0, position: [0, 2, 6], look_at: [0, 1, 0], fov: 55 }
        clip.camera_keys[0].position = [p[0] || 0, p[1] || 0, p[2] || 0]
      }))
      add('Cam to (x,y,z)', dirInput((last.position || []).join(','), 'text', v => {
        const p = v.split(',').map(s => dirNum(s, 0))
        clip.camera_keys = clip.camera_keys || []
        if (!clip.camera_keys[0]) clip.camera_keys[0] = { time: 0, position: [0, 2, 6], look_at: [0, 1, 0], fov: 55 }
        clip.camera_keys[1] = { time: clip.duration || 4, position: [p[0] || 0, p[1] || 0, p[2] || 0], look_at: clip.camera_keys[0].look_at, fov: clip.camera_keys[0].fov }
      }))
      add('Actor', dirInput(clip.actor || '', 'text', v => { clip.actor = v }))
    } else if (clip.kind === 'dialogue') {
      add('Speaker', dirInput(clip.speaker || '', 'text', v => { clip.speaker = v }))
      add('Text', dirInput(clip.text || '', 'text', v => { clip.text = v }))
      add('Sound path', dirInput(clip.sound || '', 'text', v => { clip.sound = v }))
      add('Subtitle key', dirInput(clip.subtitle_key || '', 'text', v => { clip.subtitle_key = v }))
    } else if (clip.kind === 'letterbox') {
      add('Bar height 0..1', dirInput(clip.letterbox ?? 0.12, 'number', v => { clip.letterbox = dirNum(v, 0.12) }))
    } else if (clip.kind === 'fade') {
      add('Fade alpha 0..1', dirInput(clip.fade_alpha ?? 0, 'number', v => { clip.fade_alpha = dirNum(v, 0) }))
    } else if (clip.kind === 'title') {
      add('Title text', dirInput(clip.title || '', 'text', v => { clip.title = v }))
    }
    const del = document.createElement('button')
    del.type = 'button'
    del.className = 'mini-btn'
    del.textContent = 'Delete'
    del.onclick = () => {
      dirCs.clips = dirCs.clips.filter(c => c !== clip)
      dirCsRenderClips()
      dirCsPreview()
    }
    row.append(kind, fields, del)
    wrap.append(row)
  }
  $('dirCsTime').max = Math.max(total, 0.1)
  $('dirCsTimeLabel').textContent = `${dirCsTime.toFixed(1)}s / ${total.toFixed(1)}s`
}

async function dirCsPreview() {
  if (!dirCs) return
  dirCsCollect()
  const total = dirCsTotal(dirCs)
  dirCsTime = Math.min(Math.max(dirCsTime, 0), Math.max(total, 0))
  $('dirCsTime').value = dirCsTime
  $('dirCsTimeLabel').textContent = `${dirCsTime.toFixed(1)}s / ${total.toFixed(1)}s`
  try {
    const s = dirParse(await invoke('cutscene_sample', { jsonText: JSON.stringify(dirCs), time: dirCsTime }))
    const bar = Math.round((s.letterbox || 0) * 220)
    $('dirCsBarTop').style.height = bar + 'px'
    $('dirCsBarBottom').style.height = bar + 'px'
    $('dirCsFade').style.opacity = s.fade_alpha ?? 0
    $('dirCsTitleCard').textContent = s.title || ''
    const dlg = $('dirCsDialogue')
    if (s.dialogue_text) {
      dlg.style.display = ''
      dlg.replaceChildren()
      if (s.dialogue_speaker) {
        const strong = document.createElement('strong')
        strong.textContent = s.dialogue_speaker
        dlg.append(strong)
      }
      dlg.append(document.createTextNode(s.dialogue_text))
    } else dlg.style.display = 'none'
    const skip = $('dirCsSkip')
    if (s.skippable) {
      skip.style.display = ''
      skip.textContent = s.skip_label || 'Skip'
      skip.style.right = dirCs.skip_position === 'bottom-left' || dirCs.skip_position === 'top-left' ? 'auto' : '14px'
      skip.style.left = dirCs.skip_position === 'bottom-left' || dirCs.skip_position === 'top-left' ? '14px' : 'auto'
      skip.style.top = dirCs.skip_position.startsWith('top') ? '34px' : 'auto'
      skip.style.bottom = dirCs.skip_position.startsWith('top') ? 'auto' : '34px'
    } else skip.style.display = 'none'
    $('dirCsReadout').textContent =
      `clip: ${s.active_clip || '—'} (${s.active_kind || '—'}) · camera [${(s.camera_position || []).map(v => Number(v).toFixed(1)).join(', ')}] → [${(s.camera_look_at || []).map(v => Number(v).toFixed(1)).join(', ')}] · fov ${Number(s.fov || 0).toFixed(0)}°` +
      (s.dialogue_sound ? ` · 🔊 ${s.dialogue_sound}` : '')
  } catch (e) {
    $('dirCsReadout').textContent = String(e)
  }
}

function dirCsValidateLocal() {
  const issues = []
  const seen = new Set()
  for (const clip of dirCs.clips || []) {
    if (!clip.id) issues.push('error: clip with empty id')
    else if (seen.has(clip.id)) issues.push(`error: duplicate clip id '${clip.id}'`)
    seen.add(clip.id)
    if (clip.duration < 0) issues.push(`error: clip '${clip.id}' has negative duration`)
    if (clip.kind === 'camera' && !(clip.camera_keys || []).length) issues.push(`warning: camera clip '${clip.id}' has no camera keys`)
    if (clip.kind === 'dialogue' && !clip.text && !clip.subtitle_key) issues.push(`warning: dialogue clip '${clip.id}' has no text`)
  }
  if (!(dirCs.clips || []).length) issues.push('warning: cutscene has no clips')
  return issues
}

async function dirCsLoad(preset = '') {
  const text = await invoke('cutscene_load', { path: DIR_CS_PATH, preset: preset || null })
  dirCs = JSON.parse(text)
  $('dirCsId').value = dirCs.id || ''
  $('dirCsTitle').value = dirCs.title || ''
  $('dirCsDuration').value = dirCs.duration ?? 0
  $('dirCsFadeIn').value = dirCs.fade_in ?? 0
  $('dirCsFadeOut').value = dirCs.fade_out ?? 0
  $('dirCsSkippable').checked = dirCs.skippable !== false
  $('dirCsSkipLabel').value = dirCs.skip_label || 'Skip'
  $('dirCsSkipPos').value = dirCs.skip_position || 'bottom-right'
  dirCsTime = 0
  dirCsRenderClips()
  dirSetIssues('dirCsIssues', dirCsValidateLocal())
  await dirCsPreview()
}

async function dirCsSave() {
  dirCsCollect()
  const issues = dirCsValidateLocal()
  dirSetIssues('dirCsIssues', issues)
  if (issues.some(i => i.startsWith('error:'))) {
    toast('Fix cutscene errors before saving', 'warn')
    return
  }
  const saved = await invoke('cutscene_save', { path: DIR_CS_PATH, jsonText: JSON.stringify(dirCs) })
  dirStatus(`Cutscene saved to ${saved}`)
  toast(`Saved cutscene to ${saved}`, 'ok')
  await refreshProject()
}

function dirCsTogglePlay() {
  if (dirCsPlaying) {
    cancelAnimationFrame(dirCsPlaying)
    dirCsPlaying = null
    $('dirCsPlay').textContent = '▶ Play'
    return
  }
  $('dirCsPlay').textContent = '⏸ Pause'
  let last = performance.now()
  const step = now => {
    if (!dirCsPlaying) return
    const dt = (now - last) / 1000
    last = now
    dirCsTime += dt
    const total = dirCsTotal(dirCs)
    if (dirCsTime >= total) {
      dirCsTime = 0
      dirCsPlaying = null
      $('dirCsPlay').textContent = '▶ Play'
    } else {
      dirCsPlaying = requestAnimationFrame(step)
    }
    dirCsRenderClips()
    dirCsPreview()
  }
  dirCsPlaying = requestAnimationFrame(step)
}

function dirCsAddClip() {
  dirCsCollect()
  const kind = $('dirCsNewKind').value
  const total = dirCsTotal(dirCs)
  const clip = {
    id: `${kind}_${(dirCs.clips || []).length + 1}`,
    kind,
    start: Math.round(total * 10) / 10,
    duration: kind === 'camera' ? 4 : kind === 'letterbox' ? Math.max(2, total) : 3,
    camera_keys: kind === 'camera' || kind === 'closeup'
      ? [
          { time: 0, position: [0, 2, 6], look_at: [0, 1, 0], fov: 55 },
          { time: kind === 'camera' ? 4 : 3, position: [0, 1.6, 3], look_at: [0, 1.2, 0], fov: 45 },
        ]
      : [],
    actor: '', offset: [0, 0, 0], text: '', speaker: '', sound: '', subtitle_key: '',
    letterbox: 0.12, fade_alpha: kind === 'fade' ? 1 : 0, title: '',
  }
  if (kind === 'dialogue') { clip.text = 'New line…'; clip.speaker = 'Guide' }
  if (kind === 'title') clip.title = 'TITLE'
  dirCs.clips = dirCs.clips || []
  dirCs.clips.push(clip)
  dirCsRenderClips()
  dirCsPreview()
}

/* ----------------------------------------------------------------- weather */

const DIR_W_SLIDERS = [
  ['rain', 'Rain'], ['snow', 'Snow'], ['fog', 'Fog'], ['wetness', 'Wet ground'],
  ['wind', 'Wind'], ['clouds', 'Clouds'], ['moonlight', 'Moonlight'],
]

function dirWCollect() {
  if (!dirW) return
  dirW.day_length_hours = Math.max(0.1, dirNum($('dirWDayLen').value, 24))
  dirW.start_hour = dirNum($('dirWStartHour').value, 10)
  dirW.cycle_speed = Math.max(0, dirNum($('dirWSpeed').value, 1))
  dirW.sun_tilt = dirNum($('dirWTilt').value, 23.5)
  dirW.fog_color = $('dirWFogColor').value.trim()
  dirW.ambient = Math.max(0, dirNum($('dirWAmbient').value, 1))
  for (const [key] of DIR_W_SLIDERS) {
    const el = $(`dirW-${key}`)
    if (el) dirW[key] = dirNum(el.value, dirW[key] ?? 0)
  }
}

function dirWRenderSliders() {
  const wrap = $('dirWSliders')
  wrap.replaceChildren()
  for (const [key, label] of DIR_W_SLIDERS) {
    const input = document.createElement('input')
    input.type = 'range'
    input.min = 0
    input.max = 1
    input.step = 0.05
    input.id = `dirW-${key}`
    input.value = dirW[key] ?? 0
    input.addEventListener('input', () => { dirWCollect(); dirWPreview() })
    const val = document.createElement('span')
    val.className = 'count-badge'
    val.id = `dirW-${key}-val`
    val.textContent = Math.round((dirW[key] ?? 0) * 100) + '%'
    input.addEventListener('input', () => { val.textContent = Math.round(dirNum(input.value, 0) * 100) + '%' })
    const lab = dirField(`${label} (${Math.round((dirW[key] ?? 0) * 100)}%)`, input)
    lab.append(val)
    wrap.append(lab)
  }
}

function dirWRenderPresets() {
  const wrap = $('dirWPresets')
  wrap.replaceChildren()
  for (const name of dirWPresets) {
    const btn = document.createElement('button')
    btn.type = 'button'
    btn.className = 'ins-chip' + (dirW && dirW.id === name ? ' active' : '')
    btn.textContent = name.replaceAll('_', ' ')
    btn.onclick = async () => {
      dirW = JSON.parse(await invoke('weather_load', { path: null, preset: name }))
      dirWRenderAll()
      dirStatus(`Weather preset “${name}” loaded`)
    }
    wrap.append(btn)
  }
}

const dirRgb = c => `rgb(${c.map(v => Math.round(Math.min(1, Math.max(0, v)) * 255)).join(',')})`

async function dirWPreview() {
  if (!dirW) return
  dirWCollect()
  const hour = dirNum($('dirWHour').value, dirW.start_hour ?? 10)
  try {
    const s = dirParse(await invoke('weather_sample', { jsonText: JSON.stringify(dirW), hour }))
    $('dirWSky').style.background = `linear-gradient(180deg, ${dirRgb(s.sky_color)} 0%, ${dirRgb(s.fog_color)} 100%)`
    const h = Math.floor(s.hour)
    const m = Math.floor((s.hour - h) * 60)
    $('dirWClock').textContent = `${String(h).padStart(2, '0')}:${String(m).padStart(2, '0')}${s.is_night ? ' 🌙' : ' ☀️'}`
    $('dirWPerf').textContent = `perf cost ${Math.round((s.perf_cost || 0) * 100)}%`
    $('dirWReadout').textContent =
      `sun ${Number(s.sun_intensity).toFixed(2)} · moon ${Number(s.moon_intensity).toFixed(2)} · elevation ${Number(s.sun_elevation_deg).toFixed(1)}°\n` +
      `rain ${Math.round(s.rain * 100)}% · snow ${Math.round(s.snow * 100)}% · fog ${Math.round(s.fog_density * 100)}% · wet ${Math.round(s.wetness * 100)}% · wind ${Math.round(s.wind * 100)}%`
    const issues = []
    if (dirW.rain > 0 && dirW.snow > 0) issues.push('warning: rain and snow are both on - the colder one usually wins')
    dirSetIssues('dirWIssues', issues)
  } catch (e) {
    $('dirWReadout').textContent = String(e)
  }
}

function dirWRenderAll() {
  $('dirWDayLen').value = dirW.day_length_hours ?? 24
  $('dirWStartHour').value = dirW.start_hour ?? 10
  $('dirWSpeed').value = dirW.cycle_speed ?? 1
  $('dirWTilt').value = dirW.sun_tilt ?? 23.5
  $('dirWFogColor').value = dirW.fog_color || ''
  $('dirWAmbient').value = dirW.ambient ?? 1
  $('dirWHour').value = dirW.start_hour ?? 10
  dirWRenderSliders()
  dirWRenderPresets()
  dirWPreview()
}

async function dirWLoad() {
  dirW = JSON.parse(await invoke('weather_load', { path: DIR_W_PATH, preset: null }))
  dirWRenderAll()
}

async function dirWSave() {
  dirWCollect()
  const saved = await invoke('weather_save', { path: DIR_W_PATH, jsonText: JSON.stringify(dirW) })
  dirStatus(`Weather saved to ${saved}`)
  toast(`Saved weather to ${saved}`, 'ok')
  await refreshProject()
}

/* ---------------------------------------------------------------- worldgen */

function dirWGCollect() {
  if (!dirWG) return
  dirWG.kind = $('dirWGKind').value
  dirWG.seed = Math.max(0, dirInt($('dirWGSeed').value, 1337))
  dirWG.size = Math.max(10, dirNum($('dirWGSize').value, 60))
  dirWG.building_density = dirNum($('dirWGBuildDensity').value, 1)
  dirWG.prop_density = dirNum($('dirWGPropDensity').value, 1)
  dirWG.spawns = Math.max(0, dirInt($('dirWGSpawns').value, 1))
  dirWG.npc_spawns = Math.max(0, dirInt($('dirWGNpcs').value, 1))
  dirWG.path_style = $('dirWGPath').value
  dirWG.goal = $('dirWGGoal').checked
  const list = v => v.split(',').map(s => s.trim()).filter(Boolean)
  const b = list($('dirWGBuildings').value)
  if (b.length) dirWG.buildings = b
  const p = list($('dirWGProps').value)
  if (p.length) dirWG.props = p
  const t = list($('dirWGTrees').value)
  if (t.length) dirWG.trees = t
}

function dirWGRenderPlacements() {
  const wrap = $('dirWGPlacements')
  wrap.replaceChildren()
  const placements = dirWG.placements || []
  $('dirWGCount').textContent = `${placements.length} placements · ${placements.filter(p => p.enabled).length} enabled`
  for (const p of placements) {
    const row = document.createElement('div')
    row.className = 'dir-placement' + (p.enabled ? '' : ' off')
    const role = document.createElement('span')
    role.className = 'dir-role'
    role.textContent = p.role || 'prop'
    const name = document.createElement('span')
    name.textContent = `${p.prefab}_${p.id}`
    const pos = document.createElement('span')
    pos.className = 'count-badge'
    pos.textContent = `[${(p.position || []).map(v => Number(v).toFixed(0)).join(', ')}]`
    const rot = dirInput(Math.round(p.rotation_y || 0), 'number', v => { p.rotation_y = dirNum(v, 0) })
    rot.title = 'Rotation Y (degrees)'
    rot.style.width = '64px'
    const scl = dirInput(p.scale ?? 1, 'number', v => { p.scale = dirNum(v, 1) })
    scl.title = 'Scale'
    scl.step = '0.1'
    const lock = document.createElement('label')
    lock.className = 'trig-check'
    const lockBox = document.createElement('input')
    lockBox.type = 'checkbox'
    lockBox.checked = !!p.locked
    lockBox.onchange = () => { p.locked = lockBox.checked }
    const lockTxt = document.createElement('span')
    lockTxt.textContent = '🔒 lock'
    lock.append(lockBox, lockTxt)
    const on = document.createElement('label')
    on.className = 'trig-check'
    const onBox = document.createElement('input')
    onBox.type = 'checkbox'
    onBox.checked = p.enabled !== false
    onBox.onchange = () => { p.enabled = onBox.checked; dirWGRenderPlacements() }
    const onTxt = document.createElement('span')
    onTxt.textContent = 'enabled'
    on.append(onBox, onTxt)
    row.append(role, name, pos, rot, scl, lock, on)
    wrap.append(row)
  }
}

function dirWGRenderForm() {
  $('dirWGKind').value = dirWG.kind || 'village'
  $('dirWGSeed').value = dirWG.seed ?? 1337
  $('dirWGSize').value = dirWG.size ?? 60
  $('dirWGBuildDensity').value = dirWG.building_density ?? 1
  $('dirWGPropDensity').value = dirWG.prop_density ?? 1
  $('dirWGSpawns').value = dirWG.spawns ?? 1
  $('dirWGNpcs').value = dirWG.npc_spawns ?? 1
  $('dirWGPath').value = dirWG.path_style || 'ring'
  $('dirWGGoal').checked = dirWG.goal !== false
  $('dirWGBuildings').value = (dirWG.buildings || []).join(', ')
  $('dirWGProps').value = (dirWG.props || []).join(', ')
  $('dirWGTrees').value = (dirWG.trees || []).join(', ')
  dirWGRenderPlacements()
}

async function dirWGLoad() {
  dirWG = JSON.parse(await invoke('worldgen_load', { path: DIR_WG_PATH, kind: null }))
  dirWGRenderForm()
}

async function dirWGGenerate() {
  dirWGCollect()
  const res = dirParse(await invoke('worldgen_generate', { jsonText: JSON.stringify(dirWG) }))
  dirWG = res.spec
  dirWGRenderForm()
  dirSetIssues('dirWGIssues', res.issues || [])
  dirStatus(`Generated ${(dirWG.placements || []).length} placements (seed ${dirWG.seed})`)
  toast(`World generated: ${(dirWG.placements || []).length} placements`, 'ok')
}

async function dirWGSave() {
  dirWGCollect()
  const saved = await invoke('worldgen_save', { path: DIR_WG_PATH, jsonText: JSON.stringify(dirWG) })
  dirStatus(`Worldgen spec saved to ${saved}`)
  toast(`Saved worldgen spec to ${saved}`, 'ok')
  await refreshProject()
}

async function dirWGApply() {
  dirWGCollect()
  const res = dirParse(await invoke('worldgen_apply_scene', { jsonText: JSON.stringify(dirWG), scenePath: null }))
  dirSetIssues('dirWGIssues', res.issues || [])
  dirStatus(`${res.message} — ${res.entities} entities in ${res.scene_path}`)
  toast(res.message, 'ok')
  await refreshProject()
  if (typeof scene !== 'undefined' && scene) {
    scene.original = scene.text = res.scene_text
    if (active === scene) { editor.value = res.scene_text; highlight() }
  }
}

/* ----------------------------------------------------------------- tracker */

function dirTrCollect() {
  if (!dirTr) return
  dirTr.show_quest_list = $('dirTrShowQuests').checked
  dirTr.show_compass = $('dirTrShowCompass').checked
  dirTr.show_minimap = $('dirTrShowMinimap').checked
  dirTr.minimap_range = Math.max(10, dirNum($('dirTrRange').value, 80))
  dirTr.minimap_size = Math.max(64, dirNum($('dirTrMapSize').value, 168))
  dirTr.max_quests = Math.max(1, dirInt($('dirTrMaxQuests').value, 5))
  dirTr.quest_list_color = $('dirTrColor').value
  dirTr.quest_list_font_size = dirNum($('dirTrFont').value, 14)
  dirTr.compass_width = Math.max(120, dirNum($('dirTrCompassW').value, 420))
}

function dirTrRenderQuests() {
  const wrap = $('dirTrQuests')
  wrap.replaceChildren()
  for (const q of dirTr.quests || []) {
    const box = document.createElement('div')
    box.className = 'dir-tquest'
    box.append(
      dirField('Quest ID', dirInput(q.id, 'text', v => { q.id = v })),
      dirField('Title', dirInput(q.title, 'text', v => { q.title = v })),
      dirField('Watches flag', dirInput(q.flag, 'text', v => { q.flag = v })),
      dirField('Active when =', dirInput(q.active_value || 'active', 'text', v => { q.active_value = v || 'active' })),
      dirField('Color', dirInput(q.color || '', 'text', v => { q.color = v })),
    )
    const steps = document.createElement('div')
    steps.className = 'dir-tstep'
    for (const s of q.steps || []) {
      steps.append(
        dirField('Step title', dirInput(s.title, 'text', v => { s.title = v })),
        dirField('Objective', dirInput(s.objective, 'text', v => { s.objective = v })),
        dirField('Step flag (true = current)', dirInput(s.flag || '', 'text', v => { s.flag = v })),
      )
    }
    const addStep = document.createElement('button')
    addStep.type = 'button'
    addStep.className = 'mini-btn'
    addStep.textContent = '＋ Step'
    addStep.onclick = () => {
      q.steps = q.steps || []
      q.steps.push({ id: `step_${q.steps.length + 1}`, title: 'New step', objective: '', flag: '' })
      dirTrRenderQuests()
    }
    const del = document.createElement('button')
    del.type = 'button'
    del.className = 'mini-btn'
    del.textContent = 'Delete quest'
    del.onclick = () => { dirTr.quests = dirTr.quests.filter(x => x !== q); dirTrRenderQuests() }
    box.append(steps, addStep, del)
    wrap.append(box)
  }
}

function dirTrRenderMarkers() {
  const wrap = $('dirTrMarkers')
  wrap.replaceChildren()
  for (const m of dirTr.markers || []) {
    const box = document.createElement('div')
    box.className = 'dir-tmarker'
    box.append(
      dirField('Marker ID', dirInput(m.id, 'text', v => { m.id = v })),
      dirField('Kind', dirSelect(['giver', 'goal', 'pickup', 'custom'], m.kind || 'custom', v => { m.kind = v })),
      dirField('Label', dirInput(m.label, 'text', v => { m.label = v })),
      dirField('Glyph', dirInput(m.glyph || '', 'text', v => { m.glyph = v })),
      dirField('Color', dirInput(m.color || '', 'text', v => { m.color = v })),
      dirField('Position x,y,z', dirInput((m.position || [0, 0, 0]).join(','), 'text', v => {
        const p = v.split(',').map(s => dirNum(s, 0))
        m.position = [p[0] || 0, p[1] || 0, p[2] || 0]
      })),
      dirField('Show when flag', dirInput(m.show_when_flag || '', 'text', v => { m.show_when_flag = v })),
      dirField('…equals (empty = true)', dirInput(m.show_when_value || '', 'text', v => { m.show_when_value = v })),
    )
    const del = document.createElement('button')
    del.type = 'button'
    del.className = 'mini-btn'
    del.textContent = 'Delete'
    del.onclick = () => { dirTr.markers = dirTr.markers.filter(x => x !== m); dirTrRenderMarkers() }
    box.append(del)
    wrap.append(box)
  }
}

function dirTrFlagsFromText() {
  const flags = {}
  for (const line of $('dirTrFlags').value.split('\n')) {
    const idx = line.indexOf('=')
    if (idx > 0) flags[line.slice(0, idx).trim()] = line.slice(idx + 1).trim()
  }
  return flags
}

async function dirTrRefreshHud() {
  if (!dirTr) return
  dirTrCollect()
  try {
    const hud = dirParse(await invoke('tracker_hud', {
      jsonText: JSON.stringify(dirTr),
      flagsJson: JSON.stringify(dirTrFlagsFromText()),
      playerX: 0,
      playerZ: 0,
    }))
    const minimap = $('dirTrMinimap')
    minimap.style.width = minimap.style.height = `${Math.min(220, Math.max(96, hud.minimap_size || 168))}px`
    minimap.style.display = hud.show_minimap ? '' : 'none'
    minimap.replaceChildren()
    const playerDot = document.createElement('div')
    playerDot.className = 'dir-player-dot'
    minimap.append(playerDot)
    for (const mk of hud.markers || []) {
      const dot = document.createElement('div')
      dot.className = 'dir-map-dot'
      dot.style.left = `${(mk.map_x || 0) * 100}%`
      dot.style.top = `${(mk.map_y || 0) * 100}%`
      dot.style.color = mk.color || '#fff'
      dot.textContent = mk.glyph || '◆'
      dot.title = `${mk.label} · ${Math.round(mk.distance || 0)}m`
      minimap.append(dot)
    }
    const compass = $('dirTrCompass')
    compass.style.display = hud.show_compass ? '' : 'none'
    compass.style.width = `${Math.min(560, Math.max(200, hud.compass_width || 420))}px`
    compass.replaceChildren()
    const sorted = [...(hud.markers || [])].sort((a, b) => (a.bearing_deg || 0) - (b.bearing_deg || 0))
    for (const mk of sorted) {
      const el = document.createElement('span')
      el.className = 'dir-compass-marker'
      const deg = ((mk.bearing_deg || 0) + 360) % 360
      el.style.left = `${(deg / 360) * 100}%`
      el.style.color = mk.color || '#fff'
      el.textContent = mk.glyph || '◆'
      el.title = `${mk.label} · ${Math.round(mk.distance || 0)}m`
      compass.append(el)
    }
    const list = $('dirTrQuestList')
    list.style.display = hud.show_quest_list ? '' : 'none'
    list.style.color = hud.quest_list_color || '#ffd166'
    list.style.fontSize = `${hud.quest_list_font_size || 14}px`
    list.replaceChildren()
    if (!(hud.active_quests || []).length) {
      const none = document.createElement('div')
      none.className = 'dir-quest-item'
      none.textContent = 'No active quests — set a flag to preview.'
      list.append(none)
    }
    for (const q of hud.active_quests || []) {
      const item = document.createElement('div')
      item.className = 'dir-quest-item'
      const title = document.createElement('div')
      title.textContent = q.title || q.id
      const obj = document.createElement('div')
      obj.className = 'dir-obj'
      obj.textContent = `${q.step_title || ''} — ${q.objective || ''}`
      item.append(title, obj)
      list.append(item)
    }
  } catch (e) {
    $('dirTrQuestList').textContent = String(e)
  }
}

function dirTrRenderAll() {
  $('dirTrShowQuests').checked = dirTr.show_quest_list !== false
  $('dirTrShowCompass').checked = dirTr.show_compass !== false
  $('dirTrShowMinimap').checked = dirTr.show_minimap !== false
  $('dirTrRange').value = dirTr.minimap_range ?? 80
  $('dirTrMapSize').value = dirTr.minimap_size ?? 168
  $('dirTrMaxQuests').value = dirTr.max_quests ?? 5
  $('dirTrColor').value = dirTr.quest_list_color || '#ffd166'
  $('dirTrFont').value = dirTr.quest_list_font_size ?? 14
  $('dirTrCompassW').value = dirTr.compass_width ?? 420
  dirTrRenderQuests()
  dirTrRenderMarkers()
  dirTrRefreshHud()
}

async function dirTrLoad(preset = '') {
  dirTr = JSON.parse(await invoke('tracker_load', { path: DIR_TR_PATH, preset: preset || null }))
  dirTrRenderAll()
}

async function dirTrSave() {
  dirTrCollect()
  const saved = await invoke('tracker_save', { path: DIR_TR_PATH, jsonText: JSON.stringify(dirTr) })
  dirStatus(`Tracker saved to ${saved}`)
  toast(`Saved tracker to ${saved}`, 'ok')
  await refreshProject()
}

/* ---------------------------------------------------------------- language */

function dirLangCollect() {
  if (!dirLang) return
  dirLang.current = $('dirLangCurrent').value || dirLang.current
  dirLang.fallback = $('dirLangFallback').value || dirLang.fallback
  dirLang.subtitles_enabled = $('dirLangSubs').checked
  dirLang.style = dirLang.style || {}
  dirLang.style.font_size = dirNum($('dirLangFont').value, 20)
  dirLang.style.color = $('dirLangColor').value
  dirLang.style.background = $('dirLangBg').value
  dirLang.style.background_alpha = dirNum($('dirLangAlpha').value, 0.65)
  dirLang.style.position = $('dirLangPos').value
  dirLang.style.bold = $('dirLangBold').checked
}

function dirLangRenderPacks() {
  const wrap = $('dirLangPacks')
  wrap.replaceChildren()
  for (const pack of dirLang.packs || []) {
    const box = document.createElement('div')
    box.className = 'dir-pack'
    const head = document.createElement('div')
    head.className = 'dir-pack-head'
    head.append(
      dirField('Code', dirInput(pack.code, 'text', v => { pack.code = v })),
      dirField('Name', dirInput(pack.name, 'text', v => { pack.name = v })),
      dirField('Native name', dirInput(pack.native_name, 'text', v => { pack.native_name = v })),
    )
    const rtl = document.createElement('label')
    rtl.className = 'trig-check'
    const rtlBox = document.createElement('input')
    rtlBox.type = 'checkbox'
    rtlBox.checked = !!pack.rtl
    rtlBox.onchange = () => { pack.rtl = rtlBox.checked; dirLangRenderPacks() }
    const rtlTxt = document.createElement('span')
    rtlTxt.textContent = 'RTL'
    rtl.append(rtlBox, rtlTxt)
    head.append(rtl)
    const addStr = document.createElement('button')
    addStr.type = 'button'
    addStr.className = 'mini-btn'
    addStr.textContent = '＋ String'
    addStr.onclick = () => {
      pack.strings = pack.strings || {}
      let i = 1
      while (pack.strings[`new.key${i}`] !== undefined) ++i
      pack.strings[`new.key${i}`] = 'New text'
      dirLangRenderPacks()
    }
    const del = document.createElement('button')
    del.type = 'button'
    del.className = 'mini-btn'
    del.textContent = 'Delete pack'
    del.onclick = () => {
      dirLang.packs = dirLang.packs.filter(p => p !== pack)
      dirLangRenderAll()
    }
    head.append(addStr, del)
    box.append(head)
    const strings = pack.strings || {}
    for (const key of Object.keys(strings).sort()) {
      const row = document.createElement('div')
      row.className = 'dir-string-row'
      const keyEl = document.createElement('span')
      keyEl.className = 'dir-key'
      keyEl.textContent = key
      const val = dirInput(strings[key], 'text', v => { pack.strings[key] = v; dirLangPreview() })
      const delStr = document.createElement('button')
      delStr.type = 'button'
      delStr.className = 'mini-btn'
      delStr.textContent = '×'
      delStr.title = 'Remove string'
      delStr.onclick = () => { delete pack.strings[key]; dirLangRenderPacks() }
      row.append(keyEl, val, delStr)
      box.append(row)
    }
    wrap.append(box)
  }
}

async function dirLangPreview() {
  if (!dirLang) return
  dirLangCollect()
  const preview = $('dirLangPreview')
  try {
    const res = dirParse(await invoke('language_subtitle', {
      jsonText: JSON.stringify(dirLang),
      key: 'intro.line1',
      fallbackText: 'Every legend starts with a single step. Yours begins now.',
    }))
    const sub = res.subtitle
    if (!sub) {
      preview.textContent = '(subtitles disabled)'
      preview.style.opacity = '0.4'
      return
    }
    preview.style.opacity = ''
    preview.textContent = sub.text
    preview.style.fontSize = `${sub.style.font_size}px`
    preview.style.color = sub.style.color
    preview.style.fontWeight = sub.style.bold ? '700' : '400'
    preview.style.direction = sub.rtl ? 'rtl' : 'ltr'
    preview.style.background = sub.style.background
    const alpha = Math.round((sub.style.background_alpha ?? 0.65) * 100)
    preview.style.background = sub.style.background + alpha.toString(16).padStart(2, '0')
    preview.style.alignItems = sub.style.position === 'top' ? 'flex-start' : sub.style.position === 'center' ? 'center' : 'flex-end'
  } catch (e) {
    preview.textContent = String(e)
  }
}

function dirLangRenderAll() {
  const codes = (dirLang.packs || []).map(p => p.code).filter(Boolean)
  const fill = (sel, value) => {
    sel.replaceChildren()
    for (const c of codes) sel.append(new Option(c, c))
    if (value && codes.includes(value)) sel.value = value
  }
  fill($('dirLangCurrent'), dirLang.current)
  fill($('dirLangFallback'), dirLang.fallback)
  $('dirLangSubs').checked = dirLang.subtitles_enabled !== false
  const style = dirLang.style || {}
  $('dirLangFont').value = style.font_size ?? 20
  $('dirLangColor').value = style.color || '#ffffff'
  $('dirLangBg').value = style.background || '#000000'
  $('dirLangAlpha').value = style.background_alpha ?? 0.65
  $('dirLangPos').value = style.position || 'bottom'
  $('dirLangBold').checked = style.bold !== false
  dirLangRenderPacks()
  dirLangPreview()
}

async function dirLangLoad() {
  dirLang = JSON.parse(await invoke('language_load', { path: DIR_LANG_PATH }))
  dirLangRenderAll()
}

async function dirLangSave() {
  dirLangCollect()
  const saved = await invoke('language_save', { path: DIR_LANG_PATH, jsonText: JSON.stringify(dirLang) })
  const issues = []
  if (!(dirLang.packs || []).some(p => p.code === dirLang.current)) issues.push(`error: current language '${dirLang.current}' has no pack`)
  if (!(dirLang.packs || []).some(p => p.code === dirLang.fallback)) issues.push(`error: fallback language '${dirLang.fallback}' has no pack`)
  dirSetIssues('dirLangIssues', issues)
  dirStatus(`Languages saved to ${saved}`)
  toast(`Saved languages to ${saved}`, 'ok')
  await refreshProject()
}

/* ------------------------------------------------------------------ input */

function dirInCollect() {
  if (!dirIn) return
  dirIn.touch_enabled = $('dirInTouchOn').checked
  dirIn.gamepad_prompts = $('dirInPadPrompts').checked
  dirIn.joystick_radius = Math.max(24, dirNum($('dirInJoyR').value, 64))
  dirIn.touch_button_size = Math.max(28, dirNum($('dirInBtnSize').value, 56))
  dirIn.touch_opacity = dirNum($('dirInOpacity').value, 0.75)
}

const DIR_IN_KINDS = ['button', 'joystick', 'dpad']
const DIR_IN_POSITIONS = ['bottom-left', 'bottom-right', 'top-left', 'top-right', 'center-left', 'center-right']

function dirInRenderBindings() {
  const wrap = $('dirInBindings')
  wrap.replaceChildren()
  for (const b of dirIn.bindings || []) {
    const box = document.createElement('div')
    box.className = 'dir-binding'
    box.dataset.action = b.action
    box.append(
      dirField('Action', dirInput(b.action, 'text', v => { b.action = v })),
      dirField('Keyboard key', dirInput(b.keyboard || '', 'text', v => { b.keyboard = v })),
      dirField('Gamepad button', dirInput(b.gamepad_button || '', 'text', v => { b.gamepad_button = v })),
      dirField('Gamepad axis', dirInput(b.gamepad_axis || '', 'text', v => { b.gamepad_axis = v })),
      dirField('Touch ID', dirInput(b.touch_id || '', 'text', v => { b.touch_id = v; dirInRenderTouch() })),
      dirField('Touch kind', dirSelect(DIR_IN_KINDS, b.touch_kind || 'button', v => { b.touch_kind = v; dirInRenderTouch() })),
      dirField('Touch label', dirInput(b.touch_label || '', 'text', v => { b.touch_label = v; dirInRenderTouch() })),
      dirField('Touch position', dirSelect(DIR_IN_POSITIONS, b.touch_position || 'bottom-right', v => { b.touch_position = v; dirInRenderTouch() })),
      dirField('Sensitivity', dirInput(b.sensitivity ?? 1, 'number', v => { b.sensitivity = dirNum(v, 1) })),
      dirField('Deadzone', dirInput(b.deadzone ?? 0.15, 'number', v => { b.deadzone = dirNum(v, 0.15) })),
    )
    const del = document.createElement('button')
    del.type = 'button'
    del.className = 'mini-btn'
    del.textContent = 'Delete'
    del.onclick = () => { dirIn.bindings = dirIn.bindings.filter(x => x !== b); dirInRenderBindings(); dirInRenderTouch() }
    box.append(del)
    wrap.append(box)
  }
}

function dirTouchPlace(el, position, size, joystick) {
  el.style.width = el.style.height = `${size}px`
  const m = 14
  el.style.left = position.includes('left') ? `${m}px` : ''
  el.style.right = position.includes('right') ? `${m}px` : ''
  el.style.top = position.includes('top') ? `${m}px` : ''
  el.style.bottom = position.includes('top') ? '' : `${m}px`
  if (position.startsWith('center')) el.style.top = '50%'
  if (joystick) el.style.borderRadius = '50%'
}

function dirInTouchButtons() {
  if (!dirIn || !dirIn.touch_enabled) return []
  return (dirIn.bindings || []).filter(b => (b.touch_id || '').trim())
}

function dirInRenderTouch() {
  dirInCollect()
  const preview = $('dirInPreview')
  preview.replaceChildren()
  const layer = $('dirInTestpad').querySelector('.dir-touch-layer')
  if (layer) layer.replaceChildren()
  const stick = $('dirInStick')
  stick.style.width = stick.style.height = `${Math.max(72, (dirIn.joystick_radius || 64) * 2)}px`
  for (const b of dirInTouchButtons()) {
    const isJoy = b.touch_kind === 'joystick'
    const size = isJoy ? (dirIn.joystick_radius || 64) * 2 : (dirIn.touch_button_size || 56)
    for (const host of [preview, layer]) {
      if (!host) continue
      const btn = document.createElement('div')
      btn.className = 'dir-touch-btn'
      btn.dataset.touchId = b.touch_id
      btn.dataset.action = b.action
      btn.textContent = b.touch_label || b.action
      btn.style.opacity = dirIn.touch_opacity ?? 0.75
      dirTouchPlace(btn, b.touch_position || 'bottom-right', size, isJoy)
      if (host === layer) {
        btn.addEventListener('pointerdown', e => { e.preventDefault(); btn.classList.add('pressed'); dirInTest('touch', b.touch_id, 0) })
        btn.addEventListener('pointerup', () => btn.classList.remove('pressed'))
        btn.addEventListener('pointerleave', () => btn.classList.remove('pressed'))
      }
      host.append(btn)
    }
  }
}

async function dirInTest(device, control, axisValue) {
  if (!dirIn) return
  dirInCollect()
  try {
    const res = dirParse(await invoke('input_resolve', {
      jsonText: JSON.stringify(dirIn),
      device,
      control,
      axisValue,
    }))
    $('dirInLast').textContent = res.action
      ? `→ ${res.action}  (${device}: ${control}${device === 'gamepad' ? ' @ ' + Number(axisValue).toFixed(2) : ''})`
      : `(${device}: ${control}) — not bound`
    document.querySelectorAll('.dir-binding').forEach(el => {
      el.classList.toggle('hit', !!res.action && el.dataset.action === res.action)
    })
  } catch (e) {
    $('dirInLast').textContent = String(e)
  }
}

function dirInRenderAll() {
  $('dirInTouchOn').checked = dirIn.touch_enabled !== false
  $('dirInPadPrompts').checked = dirIn.gamepad_prompts !== false
  $('dirInJoyR').value = dirIn.joystick_radius ?? 64
  $('dirInBtnSize').value = dirIn.touch_button_size ?? 56
  $('dirInOpacity').value = dirIn.touch_opacity ?? 0.75
  dirInRenderBindings()
  dirInRenderTouch()
}

async function dirInLoad() {
  dirIn = JSON.parse(await invoke('input_load', { path: DIR_IN_PATH }))
  dirInRenderAll()
}

async function dirInSave() {
  dirInCollect()
  const issues = []
  const seen = new Map()
  for (const b of dirIn.bindings || []) {
    if (!b.action) issues.push('error: binding with empty action')
    if (b.keyboard) {
      const k = b.keyboard.toLowerCase()
      if (seen.has(k)) issues.push(`warning: key '${b.keyboard}' bound to both '${seen.get(k)}' and '${b.action}'`)
      seen.set(k, b.action)
    }
    if (!b.keyboard && !b.gamepad_button && !b.touch_id) issues.push(`warning: action '${b.action}' has no inputs bound`)
  }
  dirSetIssues('dirInIssues', issues)
  const saved = await invoke('input_save', { path: DIR_IN_PATH, jsonText: JSON.stringify(dirIn) })
  dirStatus(`Controls saved to ${saved}`)
  toast(`Saved controls to ${saved}`, 'ok')
  await refreshProject()
}

/* -------------------------------------------------------------------- init */

async function initDirectorPane() {
  if (dirLoaded) {
    await dirCsPreview()
    await dirWPreview()
    await dirTrRefreshHud()
    await dirLangPreview()
    return
  }
  dirLoaded = true
  try {
    const presets = dirParse(await invoke('weather_presets'))
    dirWPresets = presets.presets || []
  } catch { dirWPresets = [] }
  await Promise.allSettled([dirCsLoad(), dirWLoad(), dirWGLoad(), dirTrLoad(), dirLangLoad(), dirInLoad()])
  dirStatus('Director ready — six systems loaded')
}

function dirWire() {
  /* cutscene */
  $('dirCsLoadPreset').onclick = run(() => dirCsLoad($('dirCsPreset').value))
  $('dirCsSave').onclick = run(dirCsSave)
  $('dirCsAddClip').onclick = () => dirCsAddClip()
  $('dirCsPlay').onclick = () => dirCsTogglePlay()
  $('dirCsTime').addEventListener('input', e => { dirCsTime = dirNum(e.target.value, 0); dirCsPreview() })
  for (const id of ['dirCsId', 'dirCsTitle', 'dirCsDuration', 'dirCsFadeIn', 'dirCsFadeOut', 'dirCsSkipLabel']) {
    $(id).addEventListener('input', () => { dirCsCollect(); dirCsPreview() })
  }
  $('dirCsSkippable').addEventListener('change', () => { dirCsCollect(); dirCsPreview() })
  $('dirCsSkipPos').addEventListener('change', () => { dirCsCollect(); dirCsPreview() })
  /* weather */
  $('dirWSave').onclick = run(dirWSave)
  $('dirWHour').addEventListener('input', () => dirWPreview())
  for (const id of ['dirWDayLen', 'dirWStartHour', 'dirWSpeed', 'dirWTilt', 'dirWFogColor', 'dirWAmbient']) {
    $(id).addEventListener('input', () => { dirWCollect(); dirWPreview() })
  }
  /* worldgen */
  $('dirWGGenerate').onclick = run(dirWGGenerate)
  $('dirWGSave').onclick = run(dirWGSave)
  $('dirWGApply').onclick = run(dirWGApply)
  $('dirWGKind').addEventListener('change', async () => {
    dirWG = JSON.parse(await invoke('worldgen_load', { path: null, kind: $('dirWGKind').value }))
    dirWGRenderForm()
  })
  /* tracker */
  $('dirTrLoadPreset').onclick = run(() => dirTrLoad($('dirTrPreset').value))
  $('dirTrSave').onclick = run(dirTrSave)
  $('dirTrRefreshHud').onclick = run(dirTrRefreshHud)
  $('dirTrFlags').addEventListener('input', () => dirTrRefreshHud())
  for (const id of ['dirTrShowQuests', 'dirTrShowCompass', 'dirTrShowMinimap']) {
    $(id).addEventListener('change', () => { dirTrCollect(); dirTrRefreshHud() })
  }
  for (const id of ['dirTrRange', 'dirTrMapSize', 'dirTrMaxQuests', 'dirTrColor', 'dirTrFont', 'dirTrCompassW']) {
    $(id).addEventListener('input', () => { dirTrCollect(); dirTrRefreshHud() })
  }
  $('dirTrAddQuest').onclick = () => {
    dirTr.quests = dirTr.quests || []
    dirTr.quests.push({
      id: `quest_${dirTr.quests.length + 1}`,
      title: 'New Quest',
      flag: 'quest_new',
      active_value: 'active',
      color: '#ffd166',
      steps: [{ id: 'start', title: 'Begin', objective: 'Do the thing', flag: '' }],
    })
    dirTrRenderQuests()
  }
  $('dirTrAddMarker').onclick = () => {
    dirTr.markers = dirTr.markers || []
    dirTr.markers.push({
      id: `marker_${dirTr.markers.length + 1}`,
      kind: 'custom',
      label: 'New marker',
      position: [0, 0, 0],
      show_when_flag: '',
      show_when_value: '',
      color: '#ffffff',
      glyph: '◆',
    })
    dirTrRenderMarkers()
  }
  /* language */
  $('dirLangSave').onclick = run(dirLangSave)
  $('dirLangCurrent').addEventListener('change', async () => {
    dirLangCollect()
    try {
      const res = dirParse(await invoke('language_set', { jsonText: JSON.stringify(dirLang), code: $('dirLangCurrent').value }))
      if (res.system) dirLang = res.system
      dirLangRenderAll()
    } catch { dirLangRenderAll() }
  })
  $('dirLangFallback').addEventListener('change', () => { dirLangCollect(); dirLangPreview() })
  $('dirLangSubs').addEventListener('change', () => { dirLangCollect(); dirLangPreview() })
  $('dirLangBold').addEventListener('change', () => { dirLangCollect(); dirLangPreview() })
  $('dirLangPos').addEventListener('change', () => { dirLangCollect(); dirLangPreview() })
  for (const id of ['dirLangFont', 'dirLangColor', 'dirLangBg', 'dirLangAlpha']) {
    $(id).addEventListener('input', () => { dirLangCollect(); dirLangPreview() })
  }
  $('dirLangAddPack').onclick = () => {
    const code = $('dirLangNewCode').value.trim().toLowerCase()
    if (!code) return
    dirLang.packs = dirLang.packs || []
    if (dirLang.packs.some(p => p.code === code)) return
    dirLang.packs.push({ code, name: code, native_name: code, rtl: false, strings: {} })
    $('dirLangNewCode').value = ''
    dirLangRenderAll()
  }
  /* input */
  $('dirInSave').onclick = run(dirInSave)
  $('dirInAdd').onclick = () => {
    dirIn.bindings = dirIn.bindings || []
    dirIn.bindings.push({
      action: `action_${dirIn.bindings.length + 1}`,
      keyboard: '', gamepad_button: '', gamepad_axis: '',
      touch_id: '', touch_kind: 'button', touch_label: '', touch_position: 'bottom-right',
      sensitivity: 1, deadzone: 0.15,
    })
    dirInRenderBindings()
  }
  for (const id of ['dirInTouchOn', 'dirInPadPrompts']) {
    $(id).addEventListener('change', () => { dirInCollect(); dirInRenderTouch() })
  }
  for (const id of ['dirInJoyR', 'dirInBtnSize', 'dirInOpacity']) {
    $(id).addEventListener('input', () => { dirInCollect(); dirInRenderTouch() })
  }
  const pad = $('dirInTestpad')
  pad.addEventListener('keydown', e => {
    if (e.key === ' ') e.preventDefault()
    const name = e.key.length === 1 ? e.key.toUpperCase() : e.key
    dirInTest('keyboard', name, 0)
  })
  const knob = $('dirInStickKnob')
  const stick = $('dirInStick')
  let draggingStick = false
  const stickMove = e => {
    if (!draggingStick) return
    const r = stick.getBoundingClientRect()
    const cx = r.left + r.width / 2
    const cy = r.top + r.height / 2
    let dx = (e.clientX - cx) / (r.width / 2)
    let dy = (e.clientY - cy) / (r.height / 2)
    const len = Math.hypot(dx, dy)
    if (len > 1) { dx /= len; dy /= len }
    knob.style.transform = `translate(calc(-50% + ${dx * 34}px), calc(-50% + ${dy * 34}px))`
    if (Math.abs(dy) > 0.15) dirInTest('gamepad', 'left_stick_y', dy)
    if (Math.abs(dx) > 0.15) dirInTest('gamepad', 'left_stick_x', dx)
  }
  stick.addEventListener('pointerdown', e => { draggingStick = true; stick.setPointerCapture(e.pointerId); stickMove(e) })
  stick.addEventListener('pointermove', stickMove)
  stick.addEventListener('pointerup', () => {
    draggingStick = false
    knob.style.transform = 'translate(-50%, -50%)'
  })
}

dirWire()
