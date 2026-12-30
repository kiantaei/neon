const $ = id => document.getElementById(id)
const invoke = window.__TAURI__.core.invoke
const editor = $('editor')
const tabs = new Map()
const view = $('view')
const ctx = view.getContext('2d', { alpha: false, desynchronized: true })
const previewCanvas = $('preview')
const previewCtx = previewCanvas.getContext('2d', { alpha: false, desynchronized: true })
let sceneImgData = null, studioImgData = null, lastF3Update = 0, settleTimer = 0
const utf8 = new TextDecoder()
let info, active, scene, pane, selected = 0, extra = true, playing = false
let model, renderVersion = 0, highlightTimer, highlightVersion = 0
let modelTab
let levelMode = false
let levelDoc = null, levelOriginal = '', configDoc = null, configOriginal = ''
const vpState = { wireframe: false, grid: true, clouds: true, atmosphere: 'golden_hour', quality: 'high' }
let sceneF3On = false, studioF3On = false, playFpsOn = false
let sceneMeta = null, studioMeta = null
let lastPlayStamp = performance.now(), playFps = 0
const keys = new Set()
let building = false
let diagnostics = []
const hasGame = () => info.files.includes('src/neon_game.h')
const isSource = path => /^src\/[^/]+\.(cpp|c|h|hpp|cc|cxx|hxx|inl)$/.test(path)
const status = message => { $('status').textContent = message }
const report = error => status(String(error))
const run = fn => () => Promise.resolve().then(fn).catch(report)

function button(label, fn, isActive = false, cls = '') {
  const b = document.createElement('button')
  b.textContent = label
  b.onclick = run(fn)
  if (cls) b.className = cls
  b.classList.toggle('active', isActive)
  return b
}

function fileExtTag(path) {
  if (path.endsWith('.scene.json')) return 'scene'
  if (path.endsWith('.model.json')) return 'model'
  if (path.endsWith('.neon.json')) return 'neon'
  const dot = path.lastIndexOf('.')
  return dot >= 0 ? path.slice(dot + 1).toLowerCase() : ''
}

function files() {
  $('starter').hidden = hasGame()
  $('buildGame').disabled = building || !hasGame()
  $('exportExe').disabled = building
  const query = $('filter').value.toLowerCase()
  $('files').replaceChildren(...info.files
    .filter(path => !/\.(exe|dll|lib|a|obj|pdb|so|dylib)$/i.test(path) && path.toLowerCase().includes(query))
    .map(path => {
      const b = button(path, () => open(path), active?.path === path)
      b.title = path
      b.dataset.ext = fileExtTag(path)
      return b
    }))
}

function tabBar() {
  $('tabs').replaceChildren(...Array.from(tabs.values(), tab => {
    const row = document.createElement('div')
    row.className = 'tab' + (tab === active ? ' active' : '')
    const title = tab.path.split('/').pop() + (tab.text !== tab.original ? ' •' : '')
    row.append(button(title, () => open(tab.path)), button('×', async () => {
      if (tab.text !== tab.original && !confirm('Discard changes to ' + tab.path + '?')) return
      tabs.delete(tab.path)
      if (modelTab === tab) {
        modelTab = undefined
        studioImgData = null
        previewCtx.clearRect(0, 0, previewCanvas.width, previewCanvas.height)
        studioMeta = null
      }
      if (scene === tab) {
        clearTimeout(settleTimer)
        scene = undefined
        lastText = undefined
        sceneImgData = null
        ctx.clearRect(0, 0, view.width, view.height)
        sceneMeta = null
        renderF3()
      }
      if (active === tab) {
        active = undefined
        editor.value = ''
        const next = tabs.keys().next().value
        if (next) await open(next)
        else switchPane('code')
      }
      tabBar()
    }))
    return row
  }))
  $('save').disabled = !active
}

function fmt3(v) {
  if (!Array.isArray(v)) return '--'
  return `${Number(v[0]).toFixed(2)}, ${Number(v[1]).toFixed(2)}, ${Number(v[2]).toFixed(2)}`
}

function renderF3() {
  $('vpF3').classList.toggle('active', sceneF3On)
  $('sceneF3').hidden = !sceneF3On || pane !== 'scene'
  if (sceneF3On && sceneMeta) {
    const fps = sceneMeta.render_ms > 0 ? Math.min(999, Math.round(1000 / sceneMeta.render_ms)) : 0
    $('sceneF3').textContent = [
      `NEON Engine Debug [F3]`,
      `Renderer : ${sceneMeta.backend}`,
      `Frame    : ${sceneMeta.w}x${sceneMeta.h} @ ${Math.round(sceneMeta.render_scale * 100)}%  ${sceneMeta.render_ms.toFixed(1)} ms (~${fps} FPS)`,
      `Geometry : ${sceneMeta.triangles} tris · ${sceneMeta.entities} entities · ${sceneMeta.threads} threads`,
      `Quality  : ${sceneMeta.quality} · ${sceneMeta.atmosphere}`,
      `XYZ      : ${fmt3(sceneMeta.eye)}`,
      `Target   : ${fmt3(sceneMeta.target)}`,
      `Facing   : ${sceneMeta.facing}  (yaw ${sceneMeta.yaw_deg.toFixed(1)}°  pitch ${sceneMeta.pitch_deg.toFixed(1)}°)`,
      `Seed     : ${sceneMeta.seed}`,
      `Selected : ${sceneMeta.selected_name || 'none'}  ${fmt3(sceneMeta.selected_pos)}`,
      `Code     : ${active?.path || 'none'} · ${diagnostics.length} diagnostics`,
    ].join('\n')
  }

  const inPlay = !!model?.session
  $('studioF3Btn').classList.toggle('active', inPlay ? playFpsOn : studioF3On)
  $('playFps').hidden = !(pane === 'studio' && inPlay && playFpsOn)
  $('playFps').textContent = `FPS: ${playFps}`

  $('studioF3').hidden = !(pane === 'studio' && !inPlay && studioF3On)
  if (!inPlay && studioF3On && studioMeta) {
    const fps = studioMeta.render_ms > 0 ? Math.min(999, Math.round(1000 / studioMeta.render_ms)) : 0
    $('studioF3').textContent = [
      `NEON Studio Debug [F3]`,
      `Renderer : ${studioMeta.backend}`,
      `Frame    : 640x360 · ${studioMeta.render_ms.toFixed(1)} ms (~${fps} FPS) · ${studioMeta.triangles} tris`,
      `Quality  : ${studioMeta.quality} · ${studioMeta.atmosphere}`,
      `Camera   : ${fmt3(studioMeta.eye)}`,
      `Facing   : ${studioMeta.facing}  (yaw ${studioMeta.yaw_deg.toFixed(1)}°  pitch ${studioMeta.pitch_deg.toFixed(1)}°)`,
      `Seed     : ${studioMeta.seed}`,
      `Node     : ${studioMeta.node || 'none'} (${studioMeta.nodes} total) · rough ${Number(studioMeta.roughness).toFixed(2)} · metal ${Number(studioMeta.metallic).toFixed(2)}`,
      `Code     : ${active?.path || 'none'} · ${diagnostics.length} diagnostics`,
    ].join('\n')
  }
}

function toggleF3() {
  if (pane === 'scene') sceneF3On = !sceneF3On
  else if (pane === 'studio' && model?.session) playFpsOn = !playFpsOn
  else if (pane === 'studio') studioF3On = !studioF3On
  renderF3()
}

async function importModel(path) {
  if (!modelTab || !tabs.has(modelTab.path)) throw Error('Open or create a model first (＋ New model), then import')
  if (model?.session) throw Error('Stop playback to edit the model')
  if (active !== modelTab) await open(modelTab.path)
  switchPane('studio')
  await studio('import', 0, 0, path)
}

async function open(path) {
  if (path.toLowerCase().endsWith('.glb')) return importModel(path)
  if (!tabs.has(path)) {
    const original = await invoke('open_file', { path })
    tabs.set(path, { path, original, text: original })
  }
  active = tabs.get(path)
  editor.value = active.text
  if (path.endsWith('.model.json')) {
    await invoke('select_model', { path, text: active.text })
    modelTab = active
    playing = false
  }
  if (path.endsWith('.scene.json')) {
    lastText = undefined
    scene = active
    selected = 0
  }
  files()
  tabBar()
  switchPane(path.endsWith('.model.json') ? 'studio' : path.endsWith('.scene.json') ? 'scene' : 'code')
  status(path)
}

async function save(tab = active) {
  if (!tab || tab.original === tab.text) return
  const { path, original, text } = tab
  await invoke('save_file', { path, original, text })
  tab.original = text
  tabBar()
  status('Saved ' + path)
}

let caretLine = 0
function scroll() {
  $('code').style.setProperty('--line-top', (14 + caretLine * 22 - editor.scrollTop) + 'px')
  $('syntax').scrollTop = $('numbers').scrollTop = editor.scrollTop
  $('syntax').scrollLeft = editor.scrollLeft
}

let gutterKey
function annotate() {
  const rows = new Set(diagnostics.filter(d => d.path === active?.path && d.severity === 'error').map(d => d.line))
  const numbers = document.createDocumentFragment()
  const count = editor.value.split('\n').length
  const key = [count, ...rows].join(',')
  if (key === gutterKey) return
  gutterKey = key
  for (let i = 1; i <= count; i++) {
    const line = document.createElement('span')
    line.textContent = i
    if (rows.has(i)) line.className = 'error'
    numbers.append(line)
  }
  $('numbers').replaceChildren(numbers)
  scroll()
}

function highlight() {
  clearTimeout(highlightTimer)
  const version = ++highlightVersion
  const text = editor.value
  $('syntax').textContent = text + '\n'
  annotate()
  scroll()
  if (!active || text.length > 300000) return
  const path = active.path
  highlightTimer = setTimeout(run(async () => {
    const rows = await invoke('highlight', { path, text, light: info.light })
    if (version !== highlightVersion || active?.path !== path || editor.value !== text) return
    const fragment = document.createDocumentFragment()
    for (const row of rows) {
      for (const [word, color] of row) {
        const span = document.createElement('span')
        span.style.color = '#' + color.toString(16).padStart(6, '0')
        span.textContent = word
        fragment.append(span)
      }
      fragment.append('\n')
    }
    $('syntax').replaceChildren(fragment)
    scroll()
  }), 100)
}

let scrollFrame
editor.onscroll = () => {
  if (!scrollFrame) scrollFrame = requestAnimationFrame(() => { scrollFrame = 0; scroll() })
}
editor.onselectionchange = () => {
  const lines = editor.value.slice(0, editor.selectionStart).split('\n')
  caretLine = lines.length - 1
  $('code').style.setProperty('--line-top', (14 + caretLine * 22 - editor.scrollTop) + 'px')
  $('cursor').textContent = 'Ln ' + lines.length + '  Col ' + (lines.at(-1).length + 1)
}
editor.oninput = () => {
  if (!active) return
  if (diagnostics.some(d => d.path === active.path)) {
    diagnostics = diagnostics.filter(d => d.path !== active.path)
    showProblems()
  }
  const wasDirty = active.text !== active.original
  active.text = editor.value
  if (wasDirty !== (active.text !== active.original)) tabBar()
  highlight()
}
editor.onkeydown = event => {
  if (event.ctrlKey && event.key.toLowerCase() === 'f') {
    event.preventDefault()
    $('findBar').hidden = false
    const sel = editor.value.slice(editor.selectionStart, editor.selectionEnd)
    if (sel && !sel.includes('\n')) $('findText').value = sel
    $('findText').focus()
    $('findText').select()
    return
  }
  if (event.key !== 'Tab' || editor.readOnly || event.ctrlKey) return
  event.preventDefault()
  const { value, selectionStart: start, selectionEnd: end } = editor
  if (start === end && !event.shiftKey) {
    editor.setRangeText('    ', start, end, 'end')
  } else {
    const first = value.slice(0, start).lastIndexOf('\n') + 1
    const last = end > start && value[end - 1] === '\n' ? end - 1 : end
    const lines = value.slice(first, last).split('\n')
    const changed = lines.map(line => event.shiftKey ? line.replace(/^( {1,4}|\t)/, '') : '    ' + line)
    editor.setRangeText(changed.join('\n'), first, last, 'select')
    if (start === end) editor.selectionStart = editor.selectionEnd
  }
  editor.oninput()
}

function findMatch(backward) {
  const query = $('findText').value
  if (!query) return
  const text = editor.value
  let index = backward ? (editor.selectionStart >= query.length ?
    text.lastIndexOf(query, editor.selectionStart - query.length) : -1) :
    text.indexOf(query, editor.selectionEnd)
  if (index < 0) index = backward ? text.lastIndexOf(query) : text.indexOf(query)
  $('findResult').textContent = index < 0 ? 'No matches' : ''
  if (index < 0) return
  editor.setSelectionRange(index, index + query.length)
  const prefix = text.slice(0, index)
  editor.scrollTop = (prefix.split('\n').length - 1) * 22 - editor.clientHeight / 2
  const column = prefix.slice(prefix.lastIndexOf('\n') + 1).replaceAll('\t', '    ').length
  editor.scrollLeft = column * 8.4 - editor.clientWidth / 2
  scroll()
}
$('findNext').onclick = () => findMatch(false)
$('findPrev').onclick = () => findMatch(true)
$('findClose').onclick = () => { $('findBar').hidden = true; editor.focus() }
$('findBar').onkeydown = event => {
  if (event.key === 'Escape') $('findClose').click()
  if (event.key === 'Enter' && event.target === $('findText')) findMatch(event.shiftKey)
}

function switchPane(id) {
  levelMode = false
  $('levelBtn').classList.remove('active')
  const modelViewport = id === 'scene' && (!scene || active === modelTab)
  if (modelViewport) id = 'studio'
  pane = id
  $('saveImage').hidden = id !== 'scene' && id !== 'studio'
  $('cursor').hidden = id !== 'code'
  for (const article of document.querySelectorAll('article')) article.hidden = article.id !== id
  for (const b of document.querySelectorAll('[data-pane]')) b.classList.toggle('active', b.dataset.pane === (modelViewport ? 'scene' : id))
  if (id === 'code') {
    editor.readOnly = !active
    highlight()
    editor.focus()
  }
  if (id === 'scene') draw('frame')
  if (id === 'studio' && !playing) run(() => studio('refresh'))()
  if (id !== 'studio' && playing) run(() => studio('pause'))()
  inspector()
  renderF3()
}

function insSection(title) {
  const sec = document.createElement('div')
  sec.className = 'ins-section'
  const h = document.createElement('div')
  h.className = 'ins-title'
  h.textContent = title
  sec.append(h)
  return sec
}

function sliderField(label, min, max, step, value, onChange) {
  const row = document.createElement('div')
  row.className = 'ins-field'
  const name = document.createElement('span')
  name.textContent = label
  const input = document.createElement('input')
  input.type = 'range'; input.min = min; input.max = max; input.step = step; input.value = value
  const readout = document.createElement('span')
  readout.className = 'ins-val'
  readout.textContent = Number(value).toFixed(step < 0.01 ? 4 : step < 0.1 ? 2 : 1)
  input.oninput = () => { readout.textContent = Number(input.value).toFixed(step < 0.01 ? 4 : step < 0.1 ? 2 : 1) }
  input.onchange = run(() => onChange(Number(input.value)))
  row.append(name, input, readout)
  return row
}

function toggleChip(label, on, onClick) {
  return button(label, onClick, on, 'ins-chip')
}
function rgbToHex(rgb) {
  return '#' + rgb.map(v => Math.round(Math.max(0, Math.min(1, v)) * 255).toString(16).padStart(2, '0')).join('')
}
function hexToRgb(hex) {
  return [
    parseInt(hex.slice(1, 3), 16) / 255,
    parseInt(hex.slice(3, 5), 16) / 255,
    parseInt(hex.slice(5, 7), 16) / 255,
  ]
}

async function openLevelBuilder() {
  if (!info.files.includes('level.neon.json') || !info.files.includes('game.neon.json')) {
    await actions.newGame()
  }
  levelOriginal = await invoke('open_file', { path: 'level.neon.json' })
  levelDoc = JSON.parse(levelOriginal)
  configOriginal = await invoke('open_file', { path: 'game.neon.json' })
  configDoc = JSON.parse(configOriginal)
  levelMode = true
  $('levelBtn').classList.add('active')
  inspector()
}

async function saveLevelAndConfig(playAfter = false) {
  const writeIfChanged = async (path, doc, orig) => {
    const text = JSON.stringify(doc, null, 2) + '\n'
    if (text === orig) return orig
    await invoke('save_file', { path, original: orig, text })
    const tab = tabs.get(path)
    if (tab) {
      tab.original = tab.text = text
      if (active === tab) editor.value = text
      tabBar()
    }
    return text
  }
  if (configDoc) configOriginal = await writeIfChanged('game.neon.json', configDoc, configOriginal)
  if (levelDoc) levelOriginal = await writeIfChanged('level.neon.json', levelDoc, levelOriginal)
  status('Saved game rules & level')
  if (playAfter) {
    if (model?.session) await studio('stop')
    await actions.play()
  }
}

function renderLevelInspector(panel) {
  const heading = document.createElement('h2')
  heading.textContent = 'Game & Level Builder'
  panel.replaceChildren(heading)

  const act = insSection('Publish & Export')
  const row = document.createElement('div')
  row.className = 'ins-grid-2'
  row.append(
    button('Save Level', () => saveLevelAndConfig(false), false, 'ins-chip'),
    button('▶ Save & Play', () => saveLevelAndConfig(true), false, 'play-btn'),
  )
  act.append(row)
  act.append(button('Export…', actions.exportExe, false, 'accent-outline'))
  panel.append(act)

  if (configDoc) {
    const rules = insSection('Game Rules (game.neon.json)')
    const seedRow = document.createElement('div')
    seedRow.className = 'ins-field'
    seedRow.innerHTML = '<span>World Seed</span>'
    const seedInp = document.createElement('input')
    seedInp.type = 'number'; seedInp.step = '1'; seedInp.value = configDoc.seed ?? 421337
    seedInp.onchange = () => {
      configDoc.seed = Math.max(0, Math.round(Number(seedInp.value)))
      if (levelDoc) levelDoc.seed = configDoc.seed
    }
    const randSeed = button('🎲', () => {
      const next = Math.floor(Math.random() * 999999) + 1
      configDoc.seed = next; seedInp.value = next
      if (levelDoc) levelDoc.seed = next
    }, false, 'ins-chip')
    randSeed.title = 'Randomize World Seed'
    seedRow.append(seedInp, randSeed)
    rules.append(seedRow)

    const fields = [
      ['speed', 'Run Speed', 1, 30, 0.5],
      ['sprint_mult', 'Sprint ×', 1, 3, 0.05],
      ['jump', 'Jump Force', 2, 25, 0.5],
      ['max_jumps', 'Max Jumps', 1, 4, 1],
      ['gravity', 'Gravity', 1, 60, 1],
      ['lives', 'Lives', 1, 20, 1],
      ['friction', 'Friction', 0, 30, 0.5],
      ['pickup_radius', 'Pickup Rad', 0.2, 4, 0.05],
      ['pickup_value', 'Pickup Pts', 1, 200, 1],
      ['goal_radius', 'Goal Rad', 0.5, 8, 0.25],
      ['prop_count', 'Seed Props', 0, 40, 1],
      ['time_limit', 'Time (s)', 10, 600, 5],
    ]
    for (const [key, label, min, max, step] of fields) {
      rules.append(sliderField(label, min, max, step, configDoc[key] ?? min, v => { configDoc[key] = v }))
    }
    rules.append(toggleChip(
      (configDoc.sound_enabled ?? true) ? 'Audio FX: ON' : 'Audio FX: OFF',
      configDoc.sound_enabled ?? true,
      () => { configDoc.sound_enabled = !(configDoc.sound_enabled ?? true); inspector() },
    ))
    panel.append(rules)

    const camSec = insSection('Camera Rig')
    camSec.append(sliderField('Distance', 3, 20, 0.2, configDoc.cam_distance ?? 6.8, v => { configDoc.cam_distance = v }))
    camSec.append(sliderField('Pitch', 0.08, 1.2, 0.02, configDoc.cam_pitch ?? 0.38, v => { configDoc.cam_pitch = v }))
    camSec.append(sliderField('FOV (°)', 38, 100, 1, configDoc.cam_fov_deg ?? 54, v => { configDoc.cam_fov_deg = v }))
    panel.append(camSec)

    const envSec = insSection('World Environment & Post-FX')
    const atmoRow = document.createElement('div')
    atmoRow.className = 'ins-field'
    atmoRow.innerHTML = '<span>Mood</span>'
    const atmoSel = document.createElement('select')
    for (const [id, lbl] of [['golden_hour', 'Golden Hour'], ['high_noon', 'High Noon'], ['cyber_dusk', 'Cyber Dusk'], ['midnight', 'Midnight']]) {
      atmoSel.add(new Option(lbl, id))
    }
    atmoSel.value = configDoc.atmosphere || 'golden_hour'
    atmoSel.onchange = () => { configDoc.atmosphere = atmoSel.value }
    atmoRow.append(atmoSel)
    envSec.append(atmoRow)

    const qualRow = document.createElement('div')
    qualRow.className = 'ins-field'
    qualRow.innerHTML = '<span>Quality</span>'
    const qualSel = document.createElement('select')
    for (const [id, lbl] of [['low', 'Low'], ['medium', 'Medium'], ['high', 'High'], ['very_high', 'Very High'], ['extra_high', 'Extra High']]) {
      qualSel.add(new Option(lbl, id))
    }
    qualSel.value = configDoc.quality || 'high'
    qualSel.onchange = () => { configDoc.quality = qualSel.value }
    qualRow.append(qualSel)
    envSec.append(qualRow)

    for (const [key, label, min, max, step, def] of [
      ['sun_elevation', 'Sun Elev', 6, 85, 1, 34],
      ['sun_azimuth', 'Sun Azim', -180, 180, 5, -42],
      ['sun_intensity', 'Sun Power', 0.2, 5.0, 0.1, 2.35],
      ['exposure', 'Exposure', 0.25, 2.0, 0.05, 0.78],
      ['bloom', 'Bloom', 0.0, 1.4, 0.05, 0.36],
      ['fog_density', 'Fog', 0.0, 0.012, 0.0005, 0.00045],
      ['vignette', 'Vignette', 0.0, 0.75, 0.05, 0.22],
      ['contrast', 'Contrast', 0.8, 1.35, 0.02, 1.06],
      ['saturation', 'Saturation', 0.2, 1.8, 0.05, 1.10],
    ]) {
      envSec.append(sliderField(label, min, max, step, configDoc[key] ?? def, v => { configDoc[key] = v }))
    }
    const eTog = document.createElement('div')
    eTog.className = 'ins-row'
    for (const [k, lbl] of [['clouds', 'Clouds'], ['reflections', 'Reflect'], ['fxaa', 'FXAA'], ['anamorphic', 'Flare']]) {
      const on = configDoc[k] ?? true
      eTog.append(toggleChip(lbl, on, () => { configDoc[k] = !on; inspector() }))
    }
    envSec.append(eTog)
    panel.append(envSec)
  }

  if (levelDoc) {
    const sp = insSection('Spawn & Goal Portal')
    const spLbl = document.createElement('div')
    spLbl.className = 'ins-field'
    spLbl.innerHTML = '<span>Spawn</span>'
    const spGrid = document.createElement('div')
    spGrid.className = 'ins-grid-3'; spGrid.style.flex = '1'
    levelDoc.spawn = levelDoc.spawn || [0, 0.9, 6]
    for (let a = 0; a < 3; a++) {
      const inp = document.createElement('input')
      inp.type = 'number'; inp.step = '0.2'; inp.value = levelDoc.spawn[a]
      inp.onchange = () => { levelDoc.spawn[a] = Number(inp.value) }
      spGrid.append(inp)
    }
    spLbl.append(spGrid)
    sp.append(spLbl)

    const hasGoal = Array.isArray(levelDoc.goal)
    sp.append(toggleChip(hasGoal ? 'Goal Portal: ON' : 'Goal Portal: OFF (Collect All)', hasGoal, () => {
      levelDoc.goal = hasGoal ? null : [0, 3.8, -11.5]
      inspector()
    }))
    if (hasGoal) {
      const goalLbl = document.createElement('div')
      goalLbl.className = 'ins-field'
      goalLbl.innerHTML = '<span>Goal</span>'
      const gGrid = document.createElement('div')
      gGrid.className = 'ins-grid-3'; gGrid.style.flex = '1'
      for (let a = 0; a < 3; a++) {
        const inp = document.createElement('input')
        inp.type = 'number'; inp.step = '0.5'; inp.value = levelDoc.goal[a]
        inp.onchange = () => { levelDoc.goal[a] = Number(inp.value) }
        gGrid.append(inp)
      }
      goalLbl.append(gGrid)
      sp.append(goalLbl)
    }
    panel.append(sp)

    const lightsSec = insSection(`Point Lights (${(levelDoc.lights || []).length})`)
    levelDoc.lights = levelDoc.lights || []
    lightsSec.append(button('＋ Add Light', () => {
      levelDoc.lights.push({ position: [0, 3.2, 0], color: [0.2, 0.9, 1.0], intensity: 10.0, radius: 13.0 })
      inspector()
    }, false, 'ins-chip'))
    levelDoc.lights.forEach((lt, i) => {
      const card = document.createElement('div')
      card.className = 'ins-card'
      const top = document.createElement('div')
      top.className = 'ins-row'
      const lbl = document.createElement('strong')
      lbl.textContent = `Light #${i + 1}`; lbl.style.fontSize = '11px'
      const pick = document.createElement('input')
      pick.type = 'color'; pick.value = rgbToHex(lt.color || [0.2, 0.9, 1.0])
      pick.onchange = () => { lt.color = hexToRgb(pick.value) }
      const del = button('×', () => { levelDoc.lights.splice(i, 1); inspector() }, false, 'ins-danger')
      del.style.marginLeft = 'auto'
      top.append(lbl, pick, del)
      const pRow = document.createElement('div')
      pRow.className = 'ins-grid-3'
      lt.position = lt.position || [0, 3.2, 0]
      for (let a = 0; a < 3; a++) {
        const inp = document.createElement('input')
        inp.type = 'number'; inp.step = '0.5'; inp.value = lt.position[a]
        inp.onchange = () => { lt.position[a] = Number(inp.value) }
        pRow.append(inp)
      }
      card.append(top, pRow)
      card.append(sliderField('Power', 1, 40, 0.5, lt.intensity ?? 10.0, v => { lt.intensity = v }))
      card.append(sliderField('Radius', 2, 40, 1, lt.radius ?? 13.0, v => { lt.radius = v }))
      lightsSec.append(card)
    })
    panel.append(lightsSec)

    const blocks = insSection(`Platforms (${(levelDoc.blocks || []).length})`)
    levelDoc.blocks = levelDoc.blocks || []
    blocks.append(button('＋ Add Platform', () => {
      levelDoc.blocks.push({ center: [0, 0.8, 0], size: [2.5, 0.8, 2.5], kind: 'solid', pattern: 'brushed_metal' })
      inspector()
    }, false, 'ins-chip'))
    const patOpts = [['', 'Default'], ['solid', 'Solid'], ['grid_tile', 'Sci-Fi Grid'], ['brushed_metal', 'Brushed Metal'], ['asphalt', 'Wet Asphalt'], ['carbon_weave', 'Carbon Fiber'], ['marble', 'Marble']]
    levelDoc.blocks.forEach((b, i) => {
      const card = document.createElement('div')
      card.className = 'ins-card'
      const top = document.createElement('div')
      top.className = 'ins-row'
      const lbl = document.createElement('strong')
      lbl.textContent = '#' + (i + 1)
      lbl.style.fontSize = '11px'
      const kindSel = document.createElement('select')
      kindSel.style.padding = '2px 5px'; kindSel.style.fontSize = '11px'
      for (const k of ['solid', 'moving', 'bounce', 'checkpoint', 'hazard']) kindSel.add(new Option(k, k))
      kindSel.value = b.kind || 'solid'
      kindSel.onchange = () => { b.kind = kindSel.value; inspector() }
      const dup = button('⧉', () => {
        const copy = JSON.parse(JSON.stringify(b))
        copy.center[0] = Number(copy.center[0]) + 2.5
        levelDoc.blocks.splice(i + 1, 0, copy)
        inspector()
      }, false, 'ins-chip')
      dup.title = 'Duplicate Platform'; dup.style.marginLeft = 'auto'
      const del = button('×', () => { levelDoc.blocks.splice(i, 1); inspector() }, false, 'ins-danger')
      top.append(lbl, kindSel, dup, del)
      const cRow = document.createElement('div')
      cRow.className = 'ins-grid-3'
      for (let a = 0; a < 3; a++) {
        const inp = document.createElement('input')
        inp.type = 'number'; inp.step = '0.2'; inp.value = b.center[a]
        inp.title = 'Center ' + 'XYZ'[a]
        inp.onchange = () => { b.center[a] = Number(inp.value) }
        cRow.append(inp)
      }
      const sRow = document.createElement('div')
      sRow.className = 'ins-grid-3'
      for (let a = 0; a < 3; a++) {
        const inp = document.createElement('input')
        inp.type = 'number'; inp.step = '0.2'; inp.min = '0.2'; inp.value = b.size[a]
        inp.title = 'Size ' + 'XYZ'[a]
        inp.onchange = () => { b.size[a] = Math.max(0.2, Number(inp.value)) }
        sRow.append(inp)
      }
      const matRow = document.createElement('div')
      matRow.className = 'ins-row'
      const patSel = document.createElement('select')
      patSel.style.flex = '1'; patSel.style.fontSize = '10px'
      for (const [id, pl] of patOpts) patSel.add(new Option(pl, id))
      patSel.value = b.pattern || ''
      patSel.onchange = () => { if (patSel.value) b.pattern = patSel.value; else delete b.pattern }
      const cPick = document.createElement('input')
      cPick.type = 'color'; cPick.value = b.color ? rgbToHex(b.color) : '#4f6582'
      cPick.title = 'Override Platform Color'
      cPick.onchange = () => { b.color = hexToRgb(cPick.value) }
      matRow.append(patSel, cPick)
      card.append(top, cRow, sRow, matRow)
      card.append(sliderField('Clearcoat', 0, 1, 0.05, b.clearcoat ?? 0, v => { b.clearcoat = v }))
      card.append(sliderField('Emissive', 0, 4, 0.1, b.emissive ?? 0, v => { b.emissive = v }))
      if (b.kind === 'moving') {
        const axRow = document.createElement('div')
        axRow.className = 'ins-field'
        axRow.innerHTML = '<span>Axis</span>'
        const axSel = document.createElement('select')
        axSel.add(new Option('X', '0')); axSel.add(new Option('Y', '1')); axSel.add(new Option('Z', '2'))
        axSel.value = String(b.move_axis ?? 0)
        axSel.onchange = () => { b.move_axis = Number(axSel.value) }
        axRow.append(axSel)
        card.append(axRow)
        card.append(sliderField('Amp', 0.5, 10, 0.5, b.move_amp ?? 3.0, v => { b.move_amp = v }))
        card.append(sliderField('Speed', 0.2, 6, 0.2, b.move_speed ?? 1.5, v => { b.move_speed = v }))
      }
      if (b.kind === 'bounce') {
        card.append(sliderField('Bounce', 6, 30, 1, b.bounce_force ?? 15.0, v => { b.bounce_force = v }))
      }
      blocks.append(card)
    })
    panel.append(blocks)

    const picks = insSection(`Pickups (${(levelDoc.pickups || []).length})`)
    levelDoc.pickups = levelDoc.pickups || []
    picks.append(button('＋ Add Pickup', () => {
      levelDoc.pickups.push([0, 1.8, 0])
      inspector()
    }, false, 'ins-chip'))
    levelDoc.pickups.forEach((p, i) => {
      const card = document.createElement('div')
      card.className = 'ins-row'
      const g = document.createElement('div')
      g.className = 'ins-grid-3'; g.style.flex = '1'
      for (let a = 0; a < 3; a++) {
        const inp = document.createElement('input')
        inp.type = 'number'; inp.step = '0.2'; inp.value = p[a]
        inp.onchange = () => { p[a] = Number(inp.value) }
        g.append(inp)
      }
      const del = button('×', () => { levelDoc.pickups.splice(i, 1); inspector() }, false, 'ins-danger')
      card.append(g, del)
      picks.append(card)
    })
    panel.append(picks)
  }
}

function inspector() {
  const panel = $('inspector')
  if (levelMode) { renderLevelInspector(panel); return }
  const heading = document.createElement('h2')
  heading.textContent = pane === 'studio' ? 'Studio Details' : pane === 'code' ? 'Project Tools' : 'Outliner & Details'
  panel.replaceChildren(heading)

  if (pane === 'code') {
    const s = insSection('Quick Actions')
    if (hasGame()) {
      for (const path of ['src/game.cpp', 'src/collect.c', 'src/neon_game.h']) {
        if (info.files.includes(path)) s.append(button(path.split('/').pop(), () => open(path), active?.path === path, 'ins-item'))
      }
      s.append(button('Build Game  F7', () => buildGame(false), false, 'ins-chip'))
      s.append(button('▶ Build & Play  F5', actions.play, false, 'play-btn'))
      s.append(button('Export…', actions.exportExe, false, 'accent-outline'))
      s.append(button('Install Build Tools', actions.installTools, false, 'ins-chip'))
    } else {
      s.append(button('＋ New Playable Game', actions.newGame, false, 'accent-outline'))
    }
    s.append(button('＋ New Scene', actions.new, false, 'ins-chip'))
    s.append(button('Game & Level Builder', openLevelBuilder, false, 'ins-chip'))
    panel.append(s)
    return
  }

  if (pane === 'studio') {
    if (!model) return
    const g = model.graphics
    if (model.session) {
      const playSec = insSection('Live Play Controls (UE Eject)')
      const rates = document.createElement('div')
      rates.className = 'ins-grid-3'
      for (const rate of [0.25, 0.5, 1]) {
        rates.append(button(rate + '×', () => studio('rate', 0, 0, rate), model.rate === rate, 'ins-chip'))
      }
      playSec.append(rates)
      if (model.live_game) {
        const lg = model.live_game
        playSec.append(sliderField('Run Speed', 1, 30, 0.5, lg.speed, v => setLiveGame('speed', v)))
        playSec.append(sliderField('Sprint ×', 1, 3, 0.05, lg.sprint_mult, v => setLiveGame('sprint_mult', v)))
        playSec.append(sliderField('Jump', 2, 25, 0.5, lg.jump, v => setLiveGame('jump', v)))
        playSec.append(sliderField('Gravity', 1, 60, 1, lg.gravity, v => setLiveGame('gravity', v)))
        playSec.append(sliderField('Cam Dist', 3, 20, 0.2, lg.cam_distance, v => setLiveGame('cam_distance', v)))
        playSec.append(sliderField('Cam FOV', 38, 100, 1, lg.cam_fov_deg, v => setLiveGame('cam_fov_deg', v)))
      }
      playSec.append(button('Save World to Game', saveWorldLook, false, 'accent-outline'))
      playSec.append(button('Restart Run', actions.restart, false, 'ins-chip'))
      playSec.append(button('Stop & Edit', actions.end, false, 'ins-danger'))
      panel.append(playSec)
    } else {
      const outliner = insSection('Model Outliner')
      const topRow = document.createElement('div')
      topRow.className = 'ins-grid-2'
      topRow.append(
        button('＋ Model', actions.newModel, false, 'ins-chip'),
        button('＋ Import .glb', () => {
          const path = prompt('Path of a .glb file inside your project', info.files.find(f => f.toLowerCase().endsWith('.glb')) || 'assets/model.glb')
          if (path) return importModel(path)
        }, false, 'ins-chip'),
      )
      outliner.append(topRow)
      model.nodes.forEach((name, i) => outliner.append(button(name, () => studio('select', i), i === model.selected, 'ins-item')))
      const prims = document.createElement('div')
      prims.className = 'ins-row'
      for (const kind of info.primitives) prims.append(button('＋' + kind, () => studio(kind), false, 'ins-chip'))
      outliner.append(prims)
      const ops = document.createElement('div')
      ops.className = 'ins-grid-2'
      ops.append(
        button('Duplicate', () => studio('duplicate'), false, 'ins-chip'),
        button('Delete', () => studio('remove'), false, 'ins-danger'),
        button('Export OBJ', () => studio('export'), false, 'ins-chip'),
        button('Capture PNG', () => studio('capture'), false, 'ins-chip'),
      )
      outliner.append(ops)
      panel.append(outliner)

      if (model.node) {
        const n = model.node
        const tf = insSection('Transform')
        for (const prop of ['position', 'scale']) {
          const lbl = document.createElement('div')
          lbl.className = 'ins-field'
          lbl.innerHTML = `<span>${prop}</span>`
          const grid = document.createElement('div')
          grid.className = 'ins-grid-3'; grid.style.flex = '1'
          for (let a = 0; a < 3; a++) {
            const inp = document.createElement('input')
            inp.type = 'number'; inp.step = prop === 'scale' ? '0.1' : '0.2'
            inp.value = Number(n[prop][a]).toFixed(2)
            inp.onchange = run(() => updateNode(prop, a, Number(inp.value)))
            grid.append(inp)
          }
          lbl.append(grid)
          tf.append(lbl)
        }
        const visRow = document.createElement('div')
        visRow.className = 'ins-row'
        visRow.append(
          toggleChip(n.visible ? 'Visible: ON' : 'Visible: OFF', n.visible, () => updateNode('visible', 0, n.visible ? 0 : 1)),
          button('Scale +', () => studio('scale', 0, 0, 1.15), false, 'ins-chip'),
          button('Scale −', () => studio('scale', 0, 0, 0.87), false, 'ins-chip'),
        )
        tf.append(visRow)
        panel.append(tf)

        const mat = insSection('PBR Material')
        const colRow = document.createElement('div')
        colRow.className = 'ins-field'
        const colLbl = document.createElement('span'); colLbl.textContent = 'Albedo'
        const picker = document.createElement('input'); picker.type = 'color'; picker.value = rgbToHex(n.color)
        picker.onchange = run(async () => {
          const rgb = hexToRgb(picker.value)
          await updateNode('color', 0, rgb[0], true)
          await updateNode('color', 1, rgb[1], true)
          await updateNode('color', 2, rgb[2], false)
        })
        colRow.append(colLbl, picker)
        mat.append(colRow)
        mat.append(sliderField('Roughness', 0.05, 1.0, 0.02, n.roughness, v => updateNode('roughness', 0, v)))
        mat.append(sliderField('Metallic', 0.0, 1.0, 0.02, n.metallic, v => updateNode('metallic', 0, v)))
        mat.append(sliderField('Clearcoat', 0.0, 1.0, 0.02, n.clearcoat ?? 0, v => updateNode('clearcoat', 0, v)))
        const patRow = document.createElement('div')
        patRow.className = 'ins-field'
        const patLbl = document.createElement('span'); patLbl.textContent = 'Pattern'
        const patSel = document.createElement('select')
        const patterns = [
          ['solid', 'Solid'], ['grid_tile', 'Sci-Fi Grid'], ['brushed_metal', 'Brushed Metal'],
          ['asphalt', 'Wet Asphalt'], ['carbon_weave', 'Carbon Fiber'], ['marble', 'Carrara Marble'],
        ]
        patterns.forEach(([id, lbl]) => patSel.add(new Option(lbl, id)))
        patSel.value = n.pattern || 'solid'
        patSel.onchange = run(() => updateNode('pattern', 0, patterns.findIndex(p => p[0] === patSel.value)))
        patRow.append(patLbl, patSel)
        mat.append(patRow)
        mat.append(sliderField('Detail', 4, 48, 2, n.detail, v => updateNode('detail', 0, v)))
        const lib = document.createElement('div')
        lib.className = 'ins-grid-2'
        for (const [id, lbl] of [
          ['wet_asphalt', 'Wet Asphalt'], ['obsidian', 'Obsidian Glass'],
          ['titanium', 'Brushed Ti'], ['gold_24k', '24K Gold'],
          ['carbon', 'Carbon Fiber'], ['marble', 'Marble'],
          ['scifi_grid', 'Sci-Fi Grid'], ['ruby_coat', 'Ruby Coat'],
        ]) {
          lib.append(button(lbl, () => applyMatPreset(id), false, 'ins-chip'))
        }
        mat.append(lib)
        panel.append(mat)
      }
    }

    if (g) {
      const gfx = insSection('Atmosphere & Post-FX')
      gfx.append(sliderField('Sun Elev', 6, 85, 1, g.sun_elevation, v => setGraphics('knob', 'sun_elevation', v)))
      gfx.append(sliderField('Sun Azim', -180, 180, 5, g.sun_azimuth, v => setGraphics('knob', 'sun_azimuth', v)))
      gfx.append(sliderField('Sun Power', 0.2, 5.0, 0.1, g.intensity, v => setGraphics('knob', 'intensity', v)))
      gfx.append(sliderField('Exposure', 0.25, 2.0, 0.05, g.exposure, v => setGraphics('knob', 'exposure', v)))
      gfx.append(sliderField('Bloom', 0.0, 1.4, 0.05, g.bloom, v => setGraphics('knob', 'bloom', v)))
      gfx.append(sliderField('Fog', 0.0, 0.012, 0.0005, g.fog, v => setGraphics('knob', 'fog', v)))
      gfx.append(sliderField('Vignette', 0.0, 0.75, 0.05, g.vignette, v => setGraphics('knob', 'vignette', v)))
      gfx.append(sliderField('Contrast', 0.8, 1.35, 0.02, g.contrast ?? 1.06, v => setGraphics('knob', 'contrast', v)))
      gfx.append(sliderField('Saturation', 0.2, 1.8, 0.05, g.saturation ?? 1.10, v => setGraphics('knob', 'saturation', v)))
      const toggles = document.createElement('div')
      toggles.className = 'ins-row'
      toggles.append(
        toggleChip('Clouds', g.clouds, () => setGraphics('knob', 'clouds', g.clouds ? 0 : 1)),
        toggleChip('Reflect', g.reflections, () => setGraphics('knob', 'reflections', g.reflections ? 0 : 1)),
        toggleChip('FXAA', g.fxaa, () => setGraphics('knob', 'fxaa', g.fxaa ? 0 : 1)),
        toggleChip('Flare', g.anamorphic ?? true, () => setGraphics('knob', 'anamorphic', (g.anamorphic ?? true) ? 0 : 1)),
      )
      gfx.append(toggles)
      if (!model.session) gfx.append(button('Save Look to game.neon.json', saveWorldLook, false, 'ins-chip'))
      panel.append(gfx)
    }
    return
  }

  if (!scene) return
  let entities
  try { entities = JSON.parse(scene.text).entities } catch { return }
  if (!Array.isArray(entities)) return
  const out = insSection('Scene Outliner')
  out.append(button('＋ Add Entity', () => edit('add'), false, 'ins-chip'))
  entities.forEach((entity, i) => out.append(button(entity.name, () => {
    selected = i
    inspector()
    if (pane === 'scene') draw()
  }, i === selected, 'ins-item')))
  panel.append(out)

  if (!entities[selected]) return
  const tf = insSection('Transform — ' + entities[selected].name)
  for (const action of ['position', 'scale']) {
    const title = document.createElement('div')
    title.className = 'ins-field'
    title.innerHTML = `<span>${action}</span>`
    const grid = document.createElement('div')
    grid.className = 'ins-grid-3'; grid.style.flex = '1'
    for (let axis = 0; axis < 3; axis++) {
      const input = document.createElement('input')
      input.type = 'number'; input.step = '0.1'
      input.value = entities[selected].transform?.[action]?.[axis] ?? (action === 'scale' ? 1 : 0)
      input.onchange = run(() => edit(action, axis, Number(input.value)))
      grid.append(input)
    }
    title.append(grid)
    tf.append(title)
  }
  tf.append(button('Remove Entity', () => edit('remove'), false, 'ins-danger'))
  panel.append(tf)
}

async function setGraphics(kind, name, value = 0) {
  model = JSON.parse(await invoke('set_graphics', { kind, name, value }))
  syncGraphicsBadges()
  if (pane === 'studio') { inspector(); await refreshStudioFrame() }
  if (pane === 'scene') draw()
}

async function updateNode(field, axis, value, skipRender = false) {
  model = JSON.parse(await invoke('edit_node', { field, axis, value }))
  if (modelTab) {
    modelTab.text = model.text + '\n'
    if (active === modelTab) editor.value = modelTab.text
    tabBar()
  }
  if (!skipRender) {
    inspector()
    await refreshStudioFrame()
  }
}

async function applyMatPreset(preset) {
  model = JSON.parse(await invoke('apply_material_preset', { preset }))
  if (modelTab) {
    modelTab.text = model.text + '\n'
    if (active === modelTab) editor.value = modelTab.text
    tabBar()
  }
  inspector()
  await refreshStudioFrame()
}

async function setLiveGame(key, value) {
  model = JSON.parse(await invoke('set_live_game_knob', { key, value }))
}

async function saveWorldLook() {
  model = JSON.parse(await invoke('save_world_to_game'))
  status('Saved lighting, post-FX & physics to game.neon.json')
}

function syncGraphicsBadges() {
  const g = model?.graphics
  if (g) {
    $('qualitySelect').value = g.preset
    $('atmosphereSelect').value = g.atmosphere
    vpState.atmosphere = g.atmosphere
    vpState.quality = g.preset
    $('studioBadge').textContent = `${g.preset_label} · ${g.atmosphere_label}`
  }
}

async function edit(action, axis = 0, value = 0) {
  scene.text = await invoke('edit_scene', { text: scene.text, action, index: selected, axis, value })
  if (action === 'add') selected = JSON.parse(scene.text).entities.length - 1
  if (action === 'remove') selected = 0
  if (active === scene) { editor.value = scene.text; highlight() }
  tabBar(); inspector()
  if (pane === 'scene') draw()
}

// Pure NEON Engine Scene Viewport (no WebGL2 / WebGL1 — renders directly via neon-core::render).
let pending, drawing = false, lastText, needsSettle = false
function draw(motion = '', x = 0, y = 0, interactive = false) {
  if (pane !== 'scene' || !scene) return
  const isMoving = interactive || motion === 'orbit' || motion === 'pan' || motion === 'zoom' || motion === 'fly'
  if (pending?.motion === motion) { x += pending.x; y += pending.y }
  pending = { motion, x, y, interactive: isMoving }
  if (isMoving) needsSettle = true
  else needsSettle = false
  if (!drawing) requestAnimationFrame(paint)
  drawing = true
  if (isMoving) {
    clearTimeout(settleTimer)
    settleTimer = setTimeout(() => {
      if (needsSettle && !drawing) {
        needsSettle = false
        draw('', 0, 0, false)
      }
    }, 140)
  }
}

async function paint() {
  const input = pending
  pending = undefined
  try {
    const targetW = Math.min(960, Math.max(320, Math.round(view.clientWidth * 0.8)))
    const targetH = Math.min(540, Math.max(200, Math.round(view.clientHeight * 0.8)))
    const text = scene.text === lastText ? null : scene.text
    const raw = new Uint8Array(await invoke('viewport_render', {
      text,
      width: targetW,
      height: targetH,
      motion: input.motion,
      x: input.x,
      y: input.y,
      selected,
      wireframe: vpState.wireframe,
      grid: vpState.grid,
      clouds: vpState.clouds,
      interactive: !!input.interactive,
    }))
    if (text) lastText = text
    const expectedPixels = targetW * targetH * 4
    if (raw.length >= expectedPixels) {
      if (view.width !== targetW || view.height !== targetH || !sceneImgData) {
        view.width = targetW
        view.height = targetH
        sceneImgData = ctx.createImageData(targetW, targetH)
      }
      sceneImgData.data.set(raw.subarray(0, expectedPixels))
      ctx.putImageData(sceneImgData, 0, 0)
      if (raw.length > expectedPixels) {
        try {
          sceneMeta = JSON.parse(utf8.decode(raw.subarray(expectedPixels)))
          const label = `NEON CPU BVH · ${sceneMeta.render_ms.toFixed(0)} ms · ${sceneMeta.triangles} tris`
          $('gpuBadge').textContent = label
          $('gpuStatus').textContent = `NEON Engine (${sceneMeta.threads}T)`
        } catch {}
      }
      renderF3()
    }
  } catch (error) {
    report(error)
    ctx.clearRect(0, 0, view.width, view.height)
  } finally {
    if (pending) requestAnimationFrame(paint)
    else {
      drawing = false
      if (needsSettle) {
        clearTimeout(settleTimer)
        settleTimer = setTimeout(() => {
          if (needsSettle && !drawing) {
            needsSettle = false
            draw('', 0, 0, false)
          }
        }, 80)
      }
    }
  }
}

let dragged
view.onpointerdown = event => {
  if (event.button !== 0) return
  view.setPointerCapture(event.pointerId)
  dragged = false
}
view.onpointermove = event => {
  if (!view.hasPointerCapture(event.pointerId)) return
  dragged = true
  draw(event.shiftKey ? 'pan' : 'orbit', event.movementX, event.movementY)
}
view.onpointerup = run(async event => {
  if (event.button !== 0 || dragged) return
  const rect = view.getBoundingClientRect()
  const idx = await invoke('viewport_pick', {
    width: rect.width,
    height: rect.height,
    x: event.clientX - rect.left,
    y: event.clientY - rect.top,
  })
  if (idx >= 0) { selected = idx; inspector(); draw() }
})
view.onwheel = event => { event.preventDefault(); draw('zoom', event.deltaY / 100) }
new ResizeObserver(() => draw()).observe(view)

async function refreshStudioFrame() {
  const version = ++renderVersion
  const bytes = new Uint8Array(await invoke('studio_frame'))
  if (version !== renderVersion) return
  if (bytes.length < 8) {
    if (playing) setTimeout(run(refreshStudioFrame), 8)
    return
  }
  const viewData = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength)
  const w = viewData.getUint32(0, true)
  const h = viewData.getUint32(4, true)
  const size = w * h * 4
  const start = 8
  if (bytes.length < start + size) return
  if (previewCanvas.width !== w || previewCanvas.height !== h || !studioImgData) {
    previewCanvas.width = w
    previewCanvas.height = h
    studioImgData = previewCtx.createImageData(w, h)
  }
  studioImgData.data.set(bytes.subarray(start, start + size))
  previewCtx.putImageData(studioImgData, 0, 0)
  const now = performance.now()
  const dtMs = Math.max(1, now - lastPlayStamp)
  lastPlayStamp = now
  playFps = Math.min(999, Math.round(playFps * 0.65 + (1000 / dtMs) * 0.35))
  if (bytes.length > start + size) {
    const infoText = utf8.decode(bytes.subarray(start + size))
    if (model?.session) {
      studioMeta = null
      $('telemetry').textContent = infoText
      $('studioHud').textContent = ''
      if (!infoText.startsWith('running') && playing) {
        playing = false
        $('step').disabled = !infoText.startsWith('paused')
        $('play').textContent = '▶ Play'
      }
    } else {
      try {
        studioMeta = JSON.parse(infoText)
        $('studioHud').textContent = `${studioMeta.quality} · ${studioMeta.atmosphere} · ${studioMeta.render_ms.toFixed(0)} ms · ${studioMeta.triangles} tris`
      } catch {
        $('studioHud').textContent = infoText
      }
    }
  }
  if (!playing || now - lastF3Update > 120) {
    lastF3Update = now
    renderF3()
  }
  if (playing && version === renderVersion) {
    requestAnimationFrame(run(refreshStudioFrame))
  }
}

async function studio(action, index = 0, axis = 0, value = 0) {
  model = JSON.parse(await (action === 'import'
    ? invoke('import_model', { path: value })
    : invoke('studio', { action, index, axis, value })))
  if (modelTab && ['duplicate', 'remove', 'nudge', 'scale', 'import', ...info.primitives].includes(action)) {
    modelTab.text = model.text + '\n'
    if (active === modelTab) editor.value = modelTab.text
    tabBar()
  }
  $('debug').hidden = !model.session
  if (!model.session || action === 'pause' || action === 'restart') keys.clear()
  $('step').disabled = model.playing
  status(model.status)
  playing = model.playing
  $('play').textContent = playing ? 'Ⅱ Pause' : '▶ Play'
  syncGraphicsBadges()
  inspector()
  await refreshStudioFrame()
}

function log(lines) {
  const output = $('log')
  output.textContent = (output.textContent + lines.join('\n') + '\n').slice(-100000)
  output.scrollTop = output.scrollHeight
}

async function task(action) {
  if (['validate', 'render'].includes(action)) {
    if (!scene) throw Error('Open a scene first')
    await save(scene)
  }
  const command = await invoke('task', { action, path: scene?.path || '', extra })
  $('console').hidden = false
  log([command])
  if (action === 'stop') return
  status('Running ' + action)
  async function poll() {
    const [running, lines] = await invoke('poll')
    if (lines.length) log(lines)
    if (running) setTimeout(run(poll), 150)
    else status(lines.at(-1) || 'Task complete')
  }
  await poll()
}

function showProblems() {
  $('problemCount').textContent = 'Problems' + (diagnostics.length ? '  ' + diagnostics.length : '')
  $('diagnostics').replaceChildren(...diagnostics.map(d => {
    const row = button('', async () => {
      if (!d.path) return
      await open(d.path)
      const lines = editor.value.split('\n')
      const start = lines.slice(0, d.line - 1).reduce((n, line) => n + line.length + 1, 0)
      const offset = Math.min(editor.value.length, start + Math.max(0, d.column - 1))
      editor.focus()
      editor.setSelectionRange(offset, offset)
      editor.scrollTop = Math.max(0, (d.line - 3) * 22)
      scroll()
    })
    row.className = d.severity
    const location = document.createElement('strong')
    location.textContent = d.path ? d.path + ':' + d.line + ':' + d.column : 'Build'
    const message = document.createElement('span')
    message.textContent = d.message
    row.append(location, message)
    if (d.hint) {
      const hint = document.createElement('small')
      hint.textContent = d.hint
      row.append(hint)
    }
    return row
  }))
  annotate()
}

async function buildGame(play) {
  if (building) return
  building = true; files(); $('play').disabled = true
  status('Building C/C++ game…')
  try {
    for (const tab of tabs.values()) if (isSource(tab.path) || (play && ['game.neon.json', 'level.neon.json'].includes(tab.path))) await save(tab)
    const result = JSON.parse(await invoke('build_game', { play }))
    log([result.log])
    diagnostics = result.problems
    if (!result.ok && !diagnostics.length) {
      diagnostics.push({ severity: 'error', message: 'Build failed. Open Console for the compiler output.' })
      $('console').hidden = false
    }
    showProblems()
    $('problems').hidden = !diagnostics.length
    if (!result.ok) {
      if (result.missing_deps?.length && result.winget_available) {
        if (confirm(`Missing build tools: ${result.missing_deps.join(', ')}.\n\nDownload and install them automatically using winget now?`)) {
          await actions.installTools()
        }
      }
      status('Fix the highlighted errors before playing.')
      return
    }
    status('Game built successfully')
    if (play) { keys.clear(); switchPane('studio') }
  } catch (error) {
    diagnostics = [{ severity: 'error', message: String(error) }]
    showProblems(); $('problems').hidden = false; report(error)
  } finally {
    building = false; $('play').disabled = false; files()
  }
}

async function createSource(name) {
  const paths = await invoke('create_source', { name })
  for (const p of paths) if (!info.files.includes(p)) info.files.unshift(p)
  await open(name ? paths[0] : 'src/game.cpp')
}

const actions = {
  newGame: async () => {
    const created = await invoke('create_game_setup', { name: '' })
    for (const p of created) if (!info.files.includes(p)) info.files.unshift(p)
    files()
    if (created.includes('assets/level.scene.json')) await open('assets/level.scene.json')
    else if (info.files.includes('assets/level.scene.json')) await open('assets/level.scene.json')
    status(created.length ? `Created game files: ${created.join(', ')}` : 'Game workspace ready — open Level Builder or press Play!')
  },
  installTools: async () => {
    if (building) return
    building = true; files()
    $('console').hidden = false
    status('Installing missing C/C++ build dependencies via winget…')
    log(['[winget] Checking and installing missing CMake / MSVC Build Tools…'])
    try {
      const result = JSON.parse(await invoke('install_toolchain'))
      if (result.log) log([result.log])
      if (result.ok) status('Build tools installed — ready to build and Export!')
      else status(`Still missing: ${(result.missing_deps || []).join(', ')}. Restart the IDE if needed.`)
    } catch (error) {
      log([String(error)])
      report(error)
    } finally {
      building = false; files()
    }
  },
  exportExe: async () => {
    if (building) return
    building = true; files()
    status('Select output folder to export game…')
    try {
      for (const tab of tabs.values()) {
        if (isSource(tab.path) || ['game.neon.json', 'level.neon.json'].includes(tab.path)) await save(tab)
      }
      const raw = await invoke('export_executable')
      if (!raw) { status('Export canceled'); return }
      const result = JSON.parse(raw)
      $('console').hidden = false
      log([result.log || ''])
      diagnostics = result.problems || []
      showProblems()
      $('problems').hidden = !diagnostics.length
      if (!result.ok) {
        if (result.missing_deps?.length && result.winget_available) {
          if (confirm(`Missing build tools: ${result.missing_deps.join(', ')}.\n\nDownload and install them automatically using winget now?`)) {
            building = false
            await actions.installTools()
            return
          }
        }
        status('Export failed — check Problems or Output Log.')
        return
      }
      const summary = `Exported ${result.exe} (+${result.dlls_copied} DLLs, +${result.assets_copied} assets) → ${result.folder}`
      log([summary])
      status(summary)
    } catch (error) {
      report(error)
    } finally {
      building = false; files()
    }
  },
  levelBuilder: openLevelBuilder,
  toggleF3,
  gameCode: () => createSource(''),
  newSource: () => { $('sourceDialog').showModal(); $('sourceName').focus() },
  problems: () => $('problems').hidden = !$('problems').hidden,
  buildGame: () => buildGame(false),
  capture: () => studio('capture'),
  export: () => studio('export'),
  save: () => save(pane === 'studio' ? modelTab : active),
  saveImage: async () => {
    const blob = await viewportBlob()
    const path = await invoke('save_viewport_png', { bytes: Array.from(new Uint8Array(await blob.arrayBuffer())) })
    if (path) status('Saved image to ' + path)
  },
  copyImage: async () => {
    if (!navigator.clipboard?.write || !window.ClipboardItem) throw Error('Image copying is unavailable on this system')
    await navigator.clipboard.write([new ClipboardItem({ 'image/png': viewportBlob() })])
    status('Viewport image copied')
  },
  print: async () => {
    const isViewport = pane === 'scene' || pane === 'studio'
    if (!isViewport && (pane !== 'code' || !active)) throw Error('Open a document or viewport to print')
    $('printTitle').textContent = isViewport ? 'NEON viewport' : active.path
    $('printText').hidden = isViewport
    $('printImage').hidden = !isViewport
    if (isViewport) {
      $('printImage').src = snapshotViewport().toDataURL('image/png')
      await $('printImage').decode()
    } else $('printText').textContent = active.text
    window.print()
    $('printImage').removeAttribute('src')
    $('printText').textContent = ''
  },
  step: () => studio('step'),
  restart: () => studio('restart'),
  end: () => studio('stop'),
  newModel: async () => {
    const name = prompt('New model name')
    if (!name) return
    const path = await invoke('create_model', { name })
    info.files.unshift(path)
    await open(path)
  },
  play: () => {
    if (hasGame() && !model?.session) return buildGame(true)
    if (pane !== 'studio') switchPane('studio')
    return studio(playing ? 'pause' : 'play')
  },
  frame: () => draw('frame'),
  console: () => $('console').hidden = !$('console').hidden,
  theme: () => { info.light = !info.light; document.documentElement.classList.toggle('light', info.light); highlight() },
  new: async () => {
    const path = await invoke('new_scene')
    info.files.unshift(path)
    await open(path)
    switchPane('scene')
  },
  palette: () => { $('palette').showModal(); $('query').value = ''; commands(); $('query').focus() }
}

function snapshotViewport() {
  const source = pane === 'scene' ? view : pane === 'studio' ? $('preview') : null
  if (!source || !source.width || !source.height) throw Error('Open a viewport first')
  const copy = document.createElement('canvas')
  copy.width = source.width; copy.height = source.height
  const context = copy.getContext('2d')
  context.fillStyle = getComputedStyle(source.parentElement).backgroundColor
  context.fillRect(0, 0, copy.width, copy.height)
  context.drawImage(source, 0, 0)
  return copy
}
async function viewportBlob() {
  const blob = await new Promise(resolve => snapshotViewport().toBlob(resolve, 'image/png'))
  if (!blob) throw Error('Could not create viewport image')
  return blob
}

const viewportMenu = $('viewportMenu')
for (const canvas of [view, $('preview')]) canvas.addEventListener('contextmenu', event => {
  event.preventDefault()
  viewportMenu.hidden = false
  viewportMenu.style.left = Math.max(0, Math.min(event.clientX, innerWidth - viewportMenu.offsetWidth - 4)) + 'px'
  viewportMenu.style.top = Math.max(0, Math.min(event.clientY, innerHeight - viewportMenu.offsetHeight - 4)) + 'px'
  viewportMenu.querySelector('button').focus()
})
document.addEventListener('pointerdown', event => { if (!viewportMenu.contains(event.target)) viewportMenu.hidden = true })
viewportMenu.addEventListener('click', () => { viewportMenu.hidden = true })
document.addEventListener('keydown', event => {
  if (event.key === 'Escape' && !viewportMenu.hidden) {
    viewportMenu.hidden = true
    event.preventDefault(); event.stopImmediatePropagation()
  }
})

for (const name of ['build', 'test', 'validate', 'render', 'doctor', 'stop']) actions[name] = () => task(name)
for (const name of ['code', 'scene', 'studio', 'mcp']) actions[name] = () => switchPane(name)

function commands() {
  const query = $('query').value.toLowerCase()
  $('commands').replaceChildren(...Object.keys(actions).filter(name => name.toLowerCase().includes(query)).map(name => button(name, () => {
    $('palette').close()
    return actions[name]()
  })))
}
$('query').oninput = commands
$('query').onkeydown = event => { if (event.key === 'Enter') $('commands').firstElementChild?.click() }
$('filter').oninput = files
$('cancelSource').onclick = () => $('sourceDialog').close()
$('sourceForm').onsubmit = event => {
  event.preventDefault()
  const name = $('sourceName').value
  $('sourceDialog').close()
  run(() => createSource(name))()
}

$('qualitySelect').onchange = run(() => {
  const q = $('qualitySelect').value
  extra = q === 'extra_high' || q === 'very_high'
  vpState.quality = q
  return setGraphics('preset', q)
})
$('atmosphereSelect').onchange = run(() => {
  const a = $('atmosphereSelect').value
  vpState.atmosphere = a
  return setGraphics('atmosphere', a)
})
$('vpMode').onclick = () => {
  vpState.wireframe = !vpState.wireframe
  $('vpMode').textContent = vpState.wireframe ? 'Wireframe' : 'Lit'
  $('vpMode').classList.toggle('active', vpState.wireframe)
  draw()
}
$('vpGrid').onclick = () => { vpState.grid = !vpState.grid; $('vpGrid').classList.toggle('active', vpState.grid); draw() }
$('vpClouds').onclick = () => { vpState.clouds = !vpState.clouds; $('vpClouds').classList.toggle('active', vpState.clouds); draw() }
$('vpF3').onclick = toggleF3
$('studioF3Btn').onclick = toggleF3

$('quality').onclick = () => {
  extra = !extra
  $('quality').textContent = extra ? 'Extra High' : 'Preview'
  status(extra ? '1920 × 1080 · 16 samples · 4 shadow rays' : '1280 × 720 · 4 samples')
}
$('execute').onclick = run(async () => {
  $('output').textContent = await invoke('mcp', { name: $('tool').value, args: $('args').value })
})
for (const b of document.querySelectorAll('[data-action],[data-pane]')) b.onclick = run(actions[b.dataset.action || b.dataset.pane])

document.onkeydown = event => {
  const key = event.key.toLowerCase()
  if (key === 'f11') {
    event.preventDefault()
    if (!document.fullscreenElement) document.documentElement.requestFullscreen?.().catch(() => {})
    else document.exitFullscreen?.().catch(() => {})
    return
  }
  if (key === 'f3') {
    event.preventDefault()
    if (!event.repeat) toggleF3()
    return
  }
  const shortcuts = { s: 'save', p: 'print', b: 'build', t: 'test', j: 'console', n: 'new', 1: 'code', 2: 'scene', 3: 'studio', 4: 'mcp', '.': 'stop' }
  const name = key === 'f5' ? 'play' : key === 'f7' ? 'buildGame' : event.ctrlKey && (event.shiftKey ? { p: 'palette', r: 'render', v: 'validate' }[key] : shortcuts[key])
  if (pane === 'studio' && model?.session && !playing && key === 'f10') {
    event.preventDefault()
    if (!event.repeat) run(actions.step)()
  } else if (name) {
    event.preventDefault()
    run(actions[name])()
  } else if (pane === 'studio' && model?.session && ['w', 'a', 's', 'd', ' ', 'shift'].includes(key)) {
    event.preventDefault()
    if (!event.repeat) { keys.add(key); sendInput(key === ' ') }
  } else if (pane === 'studio' && model?.session && key === 'escape') {
    run(actions.end)()
  } else if (pane === 'scene' && !event.target.matches('input,textarea,select')) {
    if (key === 'f') draw('frame')
    if (key === 'w' || key === 's') draw('fly', key === 'w' ? 1 : -1, 0)
    if (key === 'a' || key === 'd') draw('fly', 0, key === 'a' ? -1 : 1)
  }
}

function sendInput(jump = false) {
  invoke('game_input', {
    forward: Number(keys.has('w')) - Number(keys.has('s')),
    strafe: Number(keys.has('d')) - Number(keys.has('a')),
    jump,
    sprint: keys.has('shift'),
  }).catch(report)
}
document.onkeyup = event => { if (keys.delete(event.key.toLowerCase())) sendInput() }
window.onblur = () => { keys.clear(); if (model?.session) sendInput() }
window.onbeforeunload = event => {
  if (Array.from(tabs.values()).some(tab => tab.text !== tab.original)) event.preventDefault()
}

run(async () => {
  info = JSON.parse(await invoke('project'))
  document.documentElement.classList.toggle('light', info.light)
  $('project').textContent = info.name
  $('engine').textContent = info.cli ? '● Engine Online' : '○ CLI Offline'
  $('gpuStatus').textContent = 'NEON Engine (CPU BVH PBR)'
  for (const tool of info.tools) $('tool').add(new Option(tool.name, tool.name))
  files()
  const first = hasGame() && info.files.includes('src/game.cpp')
    ? 'src/game.cpp'
    : info.files.find(p => p.endsWith('.scene.json')) || info.files.find(p => p.endsWith('.model.json')) || info.files.find(p => /\.(cpp|h|md)$/.test(p))
  if (first) await open(first)
  else switchPane('code')
  setInterval(run(async () => {
    const tab = scene
    if (!tab || tab.original !== tab.text) return
    const original = tab.original
    const text = await invoke('reload_scene', { path: tab.path })
    if (text === null || text === original || tab !== scene || tab.text !== original || tab.original !== original) return
    tab.original = tab.text = text
    if (active === tab) { editor.value = text; highlight() }
    inspector(); draw()
    status('Reloaded ' + tab.path)
  }), 1500)
})()
