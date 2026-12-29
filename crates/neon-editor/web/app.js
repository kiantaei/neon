const $ = id => document.getElementById(id)
const invoke = window.__TAURI__.core.invoke
const editor = $('editor')
const tabs = new Map()
const view = $('view')
let glView = null
let ctx2d = null
let info, active, scene, pane, selected = 0, extra = true, playing = false
let model, renderVersion = 0, highlightTimer, highlightVersion = 0
let modelTab
let levelMode = false
let levelDoc = null, levelOriginal = '', configDoc = null, configOriginal = ''
const vpState = { wireframe: false, grid: true, clouds: true, atmosphere: 'golden_hour', quality: 'high' }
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
      if (modelTab === tab) modelTab = undefined
      if (scene === tab) {
        scene = undefined
        lastText = undefined
        if (ctx2d) ctx2d.clearRect(0, 0, view.width, view.height)
        faces = []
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
  if (!scrollFrame) scrollFrame = requestAnimationFrame(() => {
    scrollFrame = 0
    scroll()
  })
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
$('findClose').onclick = () => {
  $('findBar').hidden = true
  editor.focus()
}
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
  if (id === 'scene') {
    initViewport()
    draw('frame')
  }
  if (id === 'studio' && !playing) run(() => studio('refresh'))()
  if (id !== 'studio' && playing) run(() => studio('pause'))()
  inspector()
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
  input.type = 'range'
  input.min = min
  input.max = max
  input.step = step
  input.value = value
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

  const act = insSection('Publish & Test')
  const row = document.createElement('div')
  row.className = 'ins-grid-2'
  row.append(
    button('Save Level', () => saveLevelAndConfig(false), false, 'ins-chip'),
    button('▶ Save & Play', () => saveLevelAndConfig(true), false, 'play-btn'),
  )
  act.append(row)
  panel.append(act)

  if (configDoc) {
    const rules = insSection('Game Rules (game.neon.json)')
    const fields = [
      ['speed', 'Run Speed', 1, 30, 0.5],
      ['jump', 'Jump Force', 2, 25, 0.5],
      ['gravity', 'Gravity', 1, 60, 1],
      ['friction', 'Friction', 0, 30, 0.5],
      ['pickup_radius', 'Pickup Radius', 0.2, 4, 0.05],
      ['time_limit', 'Time Limit (s)', 10, 600, 5],
    ]
    for (const [key, label, min, max, step] of fields) {
      rules.append(sliderField(label, min, max, step, configDoc[key] ?? min, v => { configDoc[key] = v }))
    }
    panel.append(rules)
  }

  if (levelDoc) {
    const sp = insSection('Spawn Position')
    const spGrid = document.createElement('div')
    spGrid.className = 'ins-grid-3'
    levelDoc.spawn = levelDoc.spawn || [0, 0.9, 6]
    for (let a = 0; a < 3; a++) {
      const inp = document.createElement('input')
      inp.type = 'number'; inp.step = '0.2'; inp.value = levelDoc.spawn[a]
      inp.title = 'Spawn ' + 'XYZ'[a]
      inp.onchange = () => { levelDoc.spawn[a] = Number(inp.value) }
      spGrid.append(inp)
    }
    sp.append(spGrid)
    panel.append(sp)

    const blocks = insSection(`Platforms (${(levelDoc.blocks || []).length})`)
    levelDoc.blocks = levelDoc.blocks || []
    blocks.append(button('＋ Add Platform', () => {
      levelDoc.blocks.push({ center: [0, 0.8, 0], size: [2.5, 0.8, 2.5] })
      inspector()
    }, false, 'ins-chip'))
    levelDoc.blocks.forEach((b, i) => {
      const card = document.createElement('div')
      card.className = 'ins-card'
      const top = document.createElement('div')
      top.className = 'ins-row'
      const lbl = document.createElement('strong')
      lbl.textContent = 'Platform ' + (i + 1)
      lbl.style.fontSize = '11.5px'
      const del = button('×', () => { levelDoc.blocks.splice(i, 1); inspector() }, false, 'ins-danger')
      del.style.marginLeft = 'auto'
      top.append(lbl, del)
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
      card.append(top, cRow, sRow)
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
      g.className = 'ins-grid-3'
      g.style.flex = '1'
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
  if (levelMode) {
    renderLevelInspector(panel)
    return
  }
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
      const playSec = insSection('Play Session')
      const rates = document.createElement('div')
      rates.className = 'ins-grid-3'
      for (const rate of [0.25, 0.5, 1]) {
        rates.append(button(rate + '×', () => studio('rate', 0, 0, rate), model.rate === rate, 'ins-chip'))
      }
      playSec.append(rates)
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
          grid.className = 'ins-grid-3'
          grid.style.flex = '1'
          for (let a = 0; a < 3; a++) {
            const inp = document.createElement('input')
            inp.type = 'number'
            inp.step = prop === 'scale' ? '0.1' : '0.2'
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
        const colLbl = document.createElement('span')
        colLbl.textContent = 'Albedo'
        const picker = document.createElement('input')
        picker.type = 'color'
        picker.value = rgbToHex(n.color)
        picker.onchange = run(async () => {
          const rgb = hexToRgb(picker.value)
          await updateNode('color', 0, rgb[0])
          await updateNode('color', 1, rgb[1])
          await updateNode('color', 2, rgb[2])
        })
        colRow.append(colLbl, picker)
        mat.append(colRow)
        mat.append(sliderField('Roughness', 0.05, 1.0, 0.02, n.roughness, v => updateNode('roughness', 0, v)))
        mat.append(sliderField('Metallic', 0.0, 1.0, 0.02, n.metallic, v => updateNode('metallic', 0, v)))
        mat.append(sliderField('Detail', 4, 48, 2, n.detail, v => updateNode('detail', 0, v)))
        panel.append(mat)
      }
    }

    if (g) {
      const gfx = insSection('Atmosphere & Post-FX')
      gfx.append(sliderField('Sun Elev', 6, 85, 1, g.sun_elevation, v => setGraphics('knob', 'sun_elevation', v)))
      gfx.append(sliderField('Sun Azim', -180, 180, 5, g.sun_azimuth, v => setGraphics('knob', 'sun_azimuth', v)))
      gfx.append(sliderField('Exposure', 0.25, 2.0, 0.05, g.exposure, v => setGraphics('knob', 'exposure', v)))
      gfx.append(sliderField('Bloom', 0.0, 1.4, 0.05, g.bloom, v => setGraphics('knob', 'bloom', v)))
      gfx.append(sliderField('Fog', 0.0, 0.012, 0.0005, g.fog, v => setGraphics('knob', 'fog', v)))
      gfx.append(sliderField('Vignette', 0.0, 0.75, 0.05, g.vignette, v => setGraphics('knob', 'vignette', v)))
      const toggles = document.createElement('div')
      toggles.className = 'ins-row'
      toggles.append(
        toggleChip('Clouds', g.clouds, () => setGraphics('knob', 'clouds', g.clouds ? 0 : 1)),
        toggleChip('Reflections', g.reflections, () => setGraphics('knob', 'reflections', g.reflections ? 0 : 1)),
        toggleChip('FXAA', g.fxaa, () => setGraphics('knob', 'fxaa', g.fxaa ? 0 : 1)),
      )
      gfx.append(toggles)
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
    grid.className = 'ins-grid-3'
    grid.style.flex = '1'
    for (let axis = 0; axis < 3; axis++) {
      const input = document.createElement('input')
      input.type = 'number'
      input.step = '0.1'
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
  if (pane === 'studio') {
    inspector()
    await refreshStudioFrame()
  }
  if (pane === 'scene') draw()
}

async function updateNode(field, axis, value) {
  model = JSON.parse(await invoke('edit_node', { field, axis, value }))
  if (modelTab) {
    modelTab.text = model.text + '\n'
    if (active === modelTab) editor.value = modelTab.text
    tabBar()
  }
  inspector()
  await refreshStudioFrame()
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
  if (active === scene) {
    editor.value = scene.text
    highlight()
  }
  tabBar()
  inspector()
  if (pane === 'scene') draw()
}

function initViewport() {
  if (glView !== null || ctx2d !== null) return
  if (window.createNeonViewport) {
    glView = window.createNeonViewport(view)
  }
  if (glView) {
    const label = glView.info()
    $('gpuBadge').textContent = label
    $('gpuStatus').textContent = label
  } else {
    ctx2d = view.getContext('2d')
    $('gpuBadge').textContent = 'Software 2D'
    $('gpuStatus').textContent = 'Software 2D (Fallback)'
  }
}

let faces = [], pending, drawing = false, lastText
function draw(motion = '', x = 0, y = 0) {
  if (pane !== 'scene' || !scene) return
  if (pending?.motion === motion) {
    x += pending.x
    y += pending.y
  }
  pending = { motion, x, y }
  if (!drawing) requestAnimationFrame(paint)
  drawing = true
}

async function paint() {
  const input = pending
  pending = undefined
  try {
    initViewport()
    if (glView) {
      let entities = []
      try { entities = JSON.parse(scene.text).entities || [] } catch {}
      if (input.motion === 'orbit') glView.orbit(input.x, input.y)
      if (input.motion === 'pan') glView.pan(input.x, input.y)
      if (input.motion === 'zoom') glView.zoom(input.x)
      if (input.motion === 'fly') glView.fly(input.x, input.y)
      if (input.motion === 'frame') glView.frame(entities)
      const renderScale = vpState.quality === 'low' ? 0.65 : vpState.quality === 'medium' ? 0.85 : 1.0
      const ok = glView.draw({
        entities,
        selected,
        atmosphere: vpState.atmosphere,
        wireframe: vpState.wireframe,
        grid: vpState.grid,
        clouds: vpState.clouds,
        renderScale,
      })
      if (ok) return
      glView = null
      ctx2d = view.getContext('2d')
      $('gpuBadge').textContent = 'Software 2D'
      $('gpuStatus').textContent = 'Software 2D (Fallback)'
    }
    const width = view.clientWidth, height = view.clientHeight
    const text = scene.text === lastText ? null : scene.text
    const frame = JSON.parse(await invoke('viewport_frame', { width, height, text, ...input }))
    if (text) lastText = text
    const ratio = window.devicePixelRatio
    view.width = width * ratio
    view.height = height * ratio
    ctx2d.scale(ratio, ratio)
    for (const [x, y, a, b, major] of frame.grid) {
      ctx2d.strokeStyle = major ? '#61799670' : '#61799635'
      ctx2d.beginPath()
      ctx2d.moveTo(x, y)
      ctx2d.lineTo(a, b)
      ctx2d.stroke()
    }
    faces = frame.faces.map(([index, tint, shade, ...points]) => {
      const path = new Path2D()
      path.moveTo(points[0], points[1])
      for (let i = 2; i < 8; i += 2) path.lineTo(points[i], points[i + 1])
      path.closePath()
      ctx2d.fillStyle = 'hsl(' + (190 + tint * 48) + ' 54% ' + (22 + shade * 42) + '%)'
      ctx2d.fill(path)
      ctx2d.strokeStyle = selected === index ? '#38bdf8' : '#0b152d99'
      ctx2d.stroke(path)
      return { path, index }
    })
  } catch (error) {
    report(error)
    if (ctx2d) ctx2d.clearRect(0, 0, view.width, view.height)
  } finally {
    if (pending) requestAnimationFrame(paint)
    else drawing = false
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
view.onpointerup = event => {
  if (event.button !== 0 || dragged) return
  if (glView) {
    const idx = glView.pick(event.clientX, event.clientY)
    if (idx >= 0) {
      selected = idx
      inspector()
      draw()
    }
    return
  }
  const hit = faces.findLast(face => ctx2d.isPointInPath(face.path, event.offsetX * devicePixelRatio, event.offsetY * devicePixelRatio))
  if (hit) {
    selected = hit.index
    inspector()
    draw()
  }
}
view.onwheel = event => {
  event.preventDefault()
  draw('zoom', event.deltaY / 100)
}
new ResizeObserver(() => draw()).observe(view)

async function refreshStudioFrame() {
  const version = ++renderVersion
  const bytes = new Uint8Array(await invoke('studio_frame'))
  if (version !== renderVersion) return
  const size = 640 * 360 * 4
  $('preview').getContext('2d').putImageData(new ImageData(new Uint8ClampedArray(bytes.buffer, 0, size), 640, 360), 0, 0)
  if (bytes.length > size) {
    const infoText = new TextDecoder().decode(bytes.subarray(size))
    if (model?.session) {
      $('telemetry').textContent = infoText
      $('studioHud').textContent = ''
      if (!infoText.startsWith('running') && playing) {
        playing = false
        $('step').disabled = !infoText.startsWith('paused')
        $('play').textContent = '▶ Play'
      }
    } else {
      $('studioHud').textContent = infoText
    }
  }
  if (playing && version === renderVersion) requestAnimationFrame(run(refreshStudioFrame))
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
  building = true
  files()
  $('play').disabled = true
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
      status('Fix the highlighted errors before playing.')
      return
    }
    status('Game built successfully')
    if (play) {
      keys.clear()
      switchPane('studio')
    }
  } catch (error) {
    diagnostics = [{ severity: 'error', message: String(error) }]
    showProblems()
    $('problems').hidden = false
    report(error)
  } finally {
    building = false
    $('play').disabled = false
    files()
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
  levelBuilder: openLevelBuilder,
  gameCode: () => createSource(''),
  newSource: () => {
    $('sourceDialog').showModal()
    $('sourceName').focus()
  },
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
  theme: () => {
    info.light = !info.light
    document.documentElement.classList.toggle('light', info.light)
    highlight()
  },
  new: async () => {
    const path = await invoke('new_scene')
    info.files.unshift(path)
    await open(path)
    switchPane('scene')
  },
  palette: () => {
    $('palette').showModal()
    $('query').value = ''
    commands()
    $('query').focus()
  }
}

function snapshotViewport() {
  const source = pane === 'scene' ? view : pane === 'studio' ? $('preview') : null
  if (!source || !source.width || !source.height) throw Error('Open a viewport first')
  const copy = document.createElement('canvas')
  copy.width = source.width
  copy.height = source.height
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
    event.preventDefault()
    event.stopImmediatePropagation()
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
$('vpGrid').onclick = () => {
  vpState.grid = !vpState.grid
  $('vpGrid').classList.toggle('active', vpState.grid)
  draw()
}
$('vpClouds').onclick = () => {
  vpState.clouds = !vpState.clouds
  $('vpClouds').classList.toggle('active', vpState.clouds)
  draw()
}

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
  const shortcuts = { s: 'save', p: 'print', b: 'build', t: 'test', j: 'console', n: 'new', 1: 'code', 2: 'scene', 3: 'studio', 4: 'mcp', '.': 'stop' }
  const name = key === 'f5' ? 'play' : key === 'f7' ? 'buildGame' : event.ctrlKey && (event.shiftKey ? { p: 'palette', r: 'render', v: 'validate' }[key] : shortcuts[key])
  if (pane === 'studio' && model?.session && !playing && key === 'f10') {
    event.preventDefault()
    if (!event.repeat) run(actions.step)()
  } else if (name) {
    event.preventDefault()
    run(actions[name])()
  } else if (pane === 'studio' && model?.session && ['w', 'a', 's', 'd', ' '].includes(key)) {
    event.preventDefault()
    if (!event.repeat) {
      keys.add(key)
      sendInput(key === ' ')
    }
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
    jump
  }).catch(report)
}
document.onkeyup = event => { if (keys.delete(event.key.toLowerCase())) sendInput() }
window.onblur = () => {
  keys.clear()
  if (model?.session) sendInput()
}
window.onbeforeunload = event => {
  if (Array.from(tabs.values()).some(tab => tab.text !== tab.original)) event.preventDefault()
}

run(async () => {
  info = JSON.parse(await invoke('project'))
  document.documentElement.classList.toggle('light', info.light)
  $('project').textContent = info.name
  $('engine').textContent = info.cli ? '● Engine Online' : '○ CLI Offline'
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
    if (active === tab) {
      editor.value = text
      highlight()
    }
    inspector()
    draw()
    status('Reloaded ' + tab.path)
  }), 1500)
})()
