const $ = id => document.getElementById(id)
const invoke = window.__TAURI__.core.invoke
const editor = $('editor')
const tabs = new Map()
const view = $('view')
const ctx = view.getContext('2d')
let info, active, scene, pane, selected = 0, playing = false
let model, renderVersion = 0, highlightTimer, highlightVersion = 0
let modelTab
const keys = new Set()
let building = false
let diagnostics = []
const hasGame = () => info.files.includes('src/neon_game.h')
const isSource = path => /^src\/[^/]+\.(cpp|c|h|hpp|cc|cxx|hxx|inl)$/.test(path)
const status = message => $('status').textContent = message
const report = error => status(String(error))
const run = fn => () => Promise.resolve().then(fn).catch(report)

function button(label, fn, active = false) {
  const b = document.createElement('button')
  b.textContent = label
  b.onclick = run(fn)
  b.classList.toggle('active', active)
  return b
}
function files() {
  $('starter').hidden = hasGame()
  $('buildGame').disabled = building || !hasGame()
  const query = $('filter').value.toLowerCase()
  $('files').replaceChildren(...info.files.filter(path => !/\.(exe|dll|lib|a|obj|pdb|so|dylib)$/i.test(path) && path.toLowerCase().includes(query)).map(path => {
    const parts = path.split('/')
    const b = button(parts.pop(), () => open(path), active?.path === path)
    const folder = document.createElement('small')
    folder.textContent = parts.join('/')
    b.append(folder)
    b.title = path
    return b
  }))
}
function tabBar() {
  $('tabs').replaceChildren(...Array.from(tabs.values(), tab => {
    const row = document.createElement('div')
    row.className = 'tab' + (tab === active ? ' active' : '')
    const extension = tab.path.split('.').pop().toLowerCase()
    row.dataset.kind = ({c:'C',cpp:'C++',h:'H',hpp:'H',json:'{}',rs:'Rs'})[extension] || '◇'
    row.title = tab.path
    const title = tab.path.split('/').pop() + (tab.text !== tab.original ? ' •' : '')
    row.append(button(title, () => open(tab.path)), button('×', async () => {
      if (tab.text !== tab.original && !confirm('Discard changes to ' + tab.path + '?')) return
      tabs.delete(tab.path)
      if (modelTab === tab) modelTab = undefined
    if (scene === tab) {
      scene = undefined
      lastText = undefined
      ctx.clearRect(0,0,view.width,view.height)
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
  const ext = active?.path.split('.').pop().toLowerCase()
  const language = ({cpp:'C++',hpp:'C++',cc:'C++',h:'C/C++',c:'C',json:'JSON',rs:'Rust'})[ext]
  $('fileInfo').textContent = active ? 'Spaces: 4    UTF-8    ' + (language || ext.toUpperCase()) : ''
  $('breadcrumb').textContent = active?.path.split('/').join('   ›   ') || 'Explorer'
  $('tabs').querySelector('.active')?.scrollIntoView({block:'nearest',inline:'nearest'})
}
async function importModel(path) {
  if (!modelTab || !tabs.has(modelTab.path)) throw Error('Open or create a model first (＋ New model), then import')
  if (model?.session) throw Error('Stop playback to edit the model')
  if (active !== modelTab) await open(modelTab.path)
  switchPane('studio')
  await studio('import', 0, 0, path)
}
async function open(path) {
  dismiss()
  if (path.toLowerCase().endsWith('.glb')) return importModel(path)
  if (!tabs.has(path)) {
    const original = await invoke('open_file', {path})
    tabs.set(path, {path, original, text: original})
  }
  active = tabs.get(path)
  editor.value = active.text
  if (path.endsWith('.model.json')) {
    await invoke('select_model', {path, text:active.text})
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
  switchPane(path.endsWith('.model.json') ? 'studio' : 'code')
  status(path)
}
async function save(tab = active) {
  if (!tab || tab.original === tab.text) return
  const {path, original, text} = tab
  await invoke('save_file', {path, original, text})
  tab.original = text
  tabBar()
  status('Saved ' + path)
}
let caretLine = 0
function scroll() {
  $('code').style.setProperty('--line-top', (14 + caretLine * 22 - editor.scrollTop) + 'px')
  $('syntax').scrollTop = $('numbers').scrollTop = editor.scrollTop
  $('syntax').scrollLeft = editor.scrollLeft
  positionOverview()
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
function setPlayLabel(pausedAvailable) {
  $('playLabel').textContent = pausedAvailable ? 'Pause' : 'Play'
  $('play').querySelector('path').setAttribute('d', pausedAvailable ? 'M8 5v14M16 5v14' : 'M6 4v16l13-8z')
}

let minimapTab
function highlight() {
  clearTimeout(highlightTimer)
  const version = ++highlightVersion
  $('overview').hidden = !active || editor.value.length > 300000
  if (minimapTab !== active) {
    $('mini').hidden = true
    minimapTab = active
  }
  const text = editor.value
  $('syntax').textContent = text + '\n'
  annotate()
  scroll()
  if (!active || text.length > 300000) return
  const path = active.path
  highlightTimer = setTimeout(run(async () => {
    const rows = await invoke('highlight', {path, text, light: info.light})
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
    drawOverview(rows)
    scroll()
  }), text.length < 20000 ? 45 : 100)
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

const popup = $('suggestions')
const frameFields = 'x y z elapsed forward strafe grounded jump_pressed pickups speed jump gravity pickup_radius points_per_pickup'.split(' ')
const keywords = 'NeonFrame neon_tick pickup_value auto bool break case char class const constexpr continue default double else enum extern false float for if include inline int namespace nullptr private public return sizeof static struct switch true typedef unsigned void while std string string_view vector array size_t uint32_t'.split(' ')
const measure = document.createElement('canvas').getContext('2d')
let completion, selectedOption = 0
function dismiss() {
  popup.hidden = true
  completion = null
  editor.removeAttribute('aria-activedescendant')
}
function selectOption(index) {
  selectedOption = index
  for (const item of popup.children) item.setAttribute('aria-selected', item === popup.children[index])
  editor.setAttribute('aria-activedescendant', popup.children[index].id)
}
function acceptOption(index) {
  const current = completion
  dismiss()
  if (!current || active !== current.tab || editor.selectionStart !== current.end ||
      editor.selectionEnd !== current.end || editor.readOnly) return
  const suffix = current.items[index].slice(current.prefix.length)
  if (!document.execCommand('insertText', false, suffix)) {
    editor.setRangeText(suffix, current.end, current.end, 'end')
    editor.oninput()
  }
  dismiss()
}
function suggest(force = false) {
  dismiss()
  if (!active || !/\.(c|cc|cpp|cxx|h|hpp|hxx|inl)$/i.test(active.path) || editor.readOnly ||
      editor.selectionStart !== editor.selectionEnd || editor.value.length > 300000) return
  const end = editor.selectionStart
  const before = editor.value.slice(0,end)
  const line = before.slice(before.lastIndexOf('\n')+1)
  const prefix = line.match(/[a-zA-Z_]\w*$/)?.[0] || ''
  const member = /(?:->|\.)\w*$/.test(line)
  if (!force && !member && prefix.length < 2) return
  const words = editor.value.match(/[a-zA-Z_]\w*/g) || []
  const candidates = member ? [...frameFields,...words] : [...keywords,...words]
  const items = [...new Set(candidates)].filter(word => word.startsWith(prefix) && word !== prefix).slice(0,6)
  if (!items.length) return
  completion = {tab:active,end,prefix,items}
  popup.replaceChildren(...items.map((word,i) => {
    const item = document.createElement('div')
    item.id = 'option-' + i
    item.setAttribute('role','option')
    item.textContent = word
    item.onmousedown = e => { e.preventDefault(); acceptOption(i) }
    return item
  }))
  popup.hidden = false
  selectOption(0)
  measure.font = getComputedStyle(editor).font
  const x = 62 + measure.measureText(line.replaceAll('\t','    ')).width - editor.scrollLeft
  const y = 14 + (before.split('\n').length-1)*22 - editor.scrollTop
  popup.style.left = Math.max(0, Math.min(x, $('code').clientWidth-popup.offsetWidth-8)) + 'px'
  popup.style.top = Math.max(0, y+24+popup.offsetHeight > editor.clientHeight ? y-popup.offsetHeight : y+24) + 'px'
}
editor.addEventListener('input', e => {
  if (!e.isComposing && e.inputType === 'insertText') suggest()
  else dismiss()
})
for (const name of ['blur','pointerdown','scroll']) editor.addEventListener(name,dismiss)
editor.onkeydown = event => {
  if (event.isComposing) return
  if (event.ctrlKey && event.code === 'Space') {
    event.preventDefault()
    suggest(true)
    return
  }
  if (completion && !event.shiftKey && !event.ctrlKey && !event.altKey &&
      ['Tab','ArrowUp','ArrowDown','Escape'].includes(event.key)) {
    event.preventDefault()
    if (event.key === 'Tab') acceptOption(selectedOption)
    else if (event.key === 'Escape') dismiss()
    else {
      const count = completion.items.length
      selectOption((selectedOption + count + (event.key === 'ArrowDown' ? 1 : -1)) % count)
    }
    return
  }
  dismiss()
  if (event.ctrlKey && event.key.toLowerCase() === 'f') {
    event.preventDefault()
    $('findBar').hidden = false
    const selected = editor.value.slice(editor.selectionStart, editor.selectionEnd)
    if (selected && !selected.includes('\n')) $('findText').value = selected
    $('findText').focus()
    $('findText').select()
    return
  }
  if (event.key !== 'Tab' || editor.readOnly || event.ctrlKey) return
  event.preventDefault()
  const {value, selectionStart: start, selectionEnd: end} = editor
  if (start === end && !event.shiftKey) {
    editor.setRangeText('    ', start, end, 'end')
  } else {
    const first = value.slice(0,start).lastIndexOf('\n') + 1
    const last = end > start && value[end-1] === '\n' ? end-1 : end
    const lines = value.slice(first,last).split('\n')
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
  const prefix = text.slice(0,index)
  editor.scrollTop = (prefix.split('\n').length - 1) * 22 - editor.clientHeight / 2
  const column = prefix.slice(prefix.lastIndexOf('\n') + 1).replaceAll('\t','    ').length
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
  const modelViewport = id === 'scene' && (!scene || active === modelTab)
  if (modelViewport) id = 'studio'
  pane = id
  document.querySelector('main').classList.toggle('coding',id === 'code')
  $('fileInfo').hidden = id !== 'code'
<<<<<<< feat/extra-high-characters-ai-seeded-worlds
  $('viewportQuality').hidden = id !== 'scene' && id !== 'studio'
=======
>>>>>>> main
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
}
function inspector() {
  const panel = $('inspector')
  const heading = document.createElement('h2')
  heading.textContent = pane === 'studio' ? 'Model' : pane === 'code' ? 'Game code' : 'Scene'
  panel.replaceChildren(heading)
  if (pane === 'code') {
    if (hasGame()) {
      for (const path of ['src/game.cpp', 'src/collect.c', 'src/neon_game.h']) {
        if (info.files.includes(path)) panel.append(button(path.split('/').pop(), () => open(path), active?.path === path))
      }
      panel.append(button('Build game   F7', () => buildGame(false)), button('Build & play   F5', actions.play))
    }
    panel.append(button('New scene', actions.new))
    return
  }
  if (pane === 'studio') {
    if (!model) return
    const addHeading = text => {
      const h = document.createElement('h2')
      h.textContent = text
      panel.append(h)
    }
    const worldAct = async (action, extra = {}) => {
      model = JSON.parse(await invoke('studio_world', {
        action,
        seed: Number(extra.seed ?? model.seed ?? 1337),
        biome: extra.biome ?? model.biome ?? 'solstice',
        character: extra.character ?? model.character ?? 'runner',
        role: extra.role ?? 'patrol',
        hour: Number(extra.hour ?? 12),
      }))
      $('debug').hidden = !model.session
      playing = model.playing
      setPlayLabel(playing)
      status(model.status)
      inspector()
      await studio('refresh')
    }
    if (model.session) {
      addHeading('Character')
      const charRow = document.createElement('div')
      charRow.className = 'row'
      for (const [id, label] of [['runner','Runner'],['knight','Knight'],['bot','Bot'],['wisp','Wisp'],['custom','Custom']]) {
        charRow.append(button(label, () => worldAct('character', {character: id}), (model.character || 'runner') === id))
      }
      panel.append(charRow)

      addHeading('AI Squad')
      const aiRow = document.createElement('div')
      aiRow.className = 'row'
      for (const [role, label] of [['patrol','＋ Patrol'],['chaser','＋ Chaser'],['companion','＋ Ally'],['collector','＋ Scout']]) {
        aiRow.append(button(label, () => worldAct('add_ai', {role})))
      }
      panel.append(aiRow)
      if ((model.aiCount || 0) > 0) {
        const aiHint = document.createElement('small')
        aiHint.className = 'hint'
        aiHint.textContent = model.aiSummary || ''
        panel.append(aiHint)
        panel.append(button('Remove last AI', () => worldAct('remove_ai')))
      }

      addHeading('Seeded World')
      const seedRow = document.createElement('div')
      seedRow.className = 'row'
      const seedInput = document.createElement('input')
      seedInput.type = 'number'
      seedInput.value = String(model.seed ?? 1337)
      seedInput.setAttribute('aria-label', 'World seed')
      const biomeSelect = document.createElement('select')
      for (const [id, label] of [['solstice','Solstice'],['neon_city','Neon City'],['canyon','Canyon'],['citadel','Citadel']]) {
        const opt = new Option(label, id)
        opt.selected = (model.biome || 'solstice') === id
        biomeSelect.add(opt)
      }
      seedRow.append(seedInput, biomeSelect)
      panel.append(seedRow)
      const genRow = document.createElement('div')
      genRow.className = 'row'
      genRow.append(
        button('Generate', () => worldAct('generate', {seed: Number(seedInput.value) || 0, biome: biomeSelect.value})),
        button('Random', () => worldAct('generate', {seed: Math.floor(Math.random() * 999999), biome: biomeSelect.value})),
        button('Save', () => worldAct('save_level'))
      )
      panel.append(genRow)

      addHeading('Lighting')
      const lightRow = document.createElement('div')
      lightRow.className = 'row'
      for (const [hour, label] of [[6,'Dawn'],[12,'Noon'],[17,'Golden'],[0,'Moon']]) {
        lightRow.append(button(label, () => worldAct('lighting', {hour})))
      }
      panel.append(lightRow)

      addHeading('Playback & Graphics')
      const rateRow = document.createElement('div')
      rateRow.className = 'row'
      for (const rate of [0.25, 0.5, 1]) {
        rateRow.append(button(rate + '×', () => studio('rate', 0, 0, rate), model.rate === rate))
      }
      panel.append(rateRow)
      panel.append(button(
        (model.autoSmooth !== false ? '✓ ' : '') + 'Smooth play / Auto Extra High',
        () => worldAct('auto_smooth'),
        model.autoSmooth !== false
      ))
      const qRow = document.createElement('div')
      qRow.className = 'row'
      for (const [id, label] of [['realtime','Smooth'],['preview','Preview'],['high','High'],['extra_high','Extra High']]) {
        qRow.append(button(label, () => setViewportQuality(id), (model.quality || 'extra_high') === id))
      }
      panel.append(qRow)
      if (hasGame() && !model.scripted) {
        panel.append(button('Build & attach C/C++ (F5)', () => buildGame(true)))
      }
      panel.append(button('Restart', actions.restart), button('Stop and edit', actions.end))
      return
    }
    panel.append(button('▶ Test play (no build)', actions.testPlay))
    if (info.files.includes('assets/Solstice.scene.json')) {
      panel.append(button('▶ Play Solstice (no build)', () => playWorld('assets/Solstice.scene.json')))
    }
    if (hasGame()) panel.append(button('Build & play C/C++ (F5)', () => buildGame(true)))
    panel.append(button('＋ New model', actions.newModel))
    panel.append(button('＋ Import .glb', () => {
      const path = prompt('Path of a .glb file inside your project', info.files.find(file => file.toLowerCase().endsWith('.glb')) || 'assets/model.glb')
      if (path) return importModel(path)
    }))
    for (const kind of info.primitives) panel.append(button('＋ ' + kind, () => studio(kind)))
    for (const action of ['duplicate','remove','export','capture']) panel.append(button(action, () => studio(action)))
    panel.append(button('Scale up', () => studio('scale',0,0,1.1)), button('Scale down', () => studio('scale',0,0,0.9)))
    for (let axis = 0; axis < 3; axis++) {
      const row = document.createElement('div')
      for (const value of [-0.25, 0.25]) row.append(button('XYZ'[axis] + (value < 0 ? ' −' : ' +'), () => studio('nudge', 0, axis, value)))
      panel.append(row)
    }
    model.nodes.forEach((name, i) => panel.append(button(name, () => studio('select', i), i === model.selected)))
    return
  }
  if (!scene) return
  let entities
  try { entities = JSON.parse(scene.text).entities } catch { return }
  if (!Array.isArray(entities)) return
  panel.append(button('＋ Add entity', () => edit('add')))
  entities.forEach((entity, i) => panel.append(button(entity.name, () => {
    selected = i
    inspector()
    if (pane === 'scene') draw()
  }, i === selected)))
  if (!entities[selected]) return
  for (const action of ['position','scale']) {
    const title = document.createElement('h2')
    title.textContent = action
    panel.append(title)
    for (let axis = 0; axis < 3; axis++) {
      const label = document.createElement('label')
      label.textContent = 'XYZ'[axis]
      const input = document.createElement('input')
      input.type = 'number'
      input.step = '0.1'
      input.value = entities[selected].transform?.[action]?.[axis] ?? (action === 'scale' ? 1 : 0)
      input.onchange = run(() => edit(action, axis, Number(input.value)))
      label.append(input)
      panel.append(label)
    }
  }
  panel.append(button('Remove entity', () => edit('remove')))
}
async function edit(action, axis = 0, value = 0) {
  scene.text = await invoke('edit_scene', {text: scene.text, action, index: selected, axis, value})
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
let faces = [], pending, drawing = false, lastText
function draw(motion = '', x = 0, y = 0) {
  if (pane !== 'scene' || !scene) return
  if (pending?.motion === motion) {
    x += pending.x
    y += pending.y
  }
  pending = {motion, x, y}
  if (!drawing) requestAnimationFrame(paint)
  drawing = true
}
async function paint() {
  const input = pending
  pending = undefined
  try {
    const width = view.clientWidth, height = view.clientHeight
    const text = scene.text === lastText ? null : scene.text
    const frame = JSON.parse(await invoke('viewport_frame', {width, height, text, ...input}))
    if (text) lastText = text
    const ratio = window.devicePixelRatio
    view.width = width * ratio
    view.height = height * ratio
    ctx.scale(ratio, ratio)
    for (const [x,y,a,b,major] of frame.grid) {
      ctx.strokeStyle = major ? '#61799670' : '#61799635'
      ctx.beginPath()
      ctx.moveTo(x,y)
      ctx.lineTo(a,b)
      ctx.stroke()
    }
    faces = frame.faces.map(([index,tint,shade,...points]) => {
      const path = new Path2D()
      path.moveTo(points[0],points[1])
      for (let i=2;i<8;i+=2) path.lineTo(points[i],points[i+1])
      path.closePath()
      ctx.fillStyle = 'hsl(' + (190 + tint * 48) + ' 54% ' + (22 + shade * 42) + '%)'
      ctx.fill(path)
      ctx.strokeStyle = selected === index ? '#63f9ff' : '#0b152d99'
      ctx.stroke(path)
      return {path,index}
    })
  } catch (error) {
    report(error)
    ctx.clearRect(0,0,view.width,view.height)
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
  const hit = faces.findLast(face => ctx.isPointInPath(face.path, event.offsetX * devicePixelRatio, event.offsetY * devicePixelRatio))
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

const QUALITY_LEVELS = ['realtime', 'preview', 'high', 'extra_high']
async function setViewportQuality(value) {
  const index = QUALITY_LEVELS.indexOf(value)
  if (index < 0) return
  $('viewportQuality').value = value
  if (value === 'preview' || value === 'extra_high') $('quality').value = value
  if (pane === 'studio') await studio('quality', index)
  else {
    model = JSON.parse(await invoke('studio', {action: 'quality', index, axis: 0, value: 0}))
    status('Graphics quality: ' + $('viewportQuality').selectedOptions[0].textContent)
  }
}
$('viewportQuality').onchange = run(() => setViewportQuality($('viewportQuality').value))
let sceneRenderUrl
function showSceneRender(url, label) {
  if (sceneRenderUrl) URL.revokeObjectURL(sceneRenderUrl)
  sceneRenderUrl = url
  $('sceneRender').src = url
  $('sceneRender').hidden = false
  $('editView').hidden = false
  $('sceneHint').textContent = label
}
function hideSceneRender() {
  $('sceneRender').hidden = true
  $('editView').hidden = true
  $('sceneHint').textContent = 'Orbit · Shift + drag to pan · Scroll to zoom'
  draw()
}
async function studio(action, index = 0, axis = 0, value = 0) {
  model = JSON.parse(await (action === 'import'
    ? invoke('import_model', {path: value})
    : invoke('studio', {action, index, axis, value})))
  if (model.quality && $('viewportQuality').value !== model.quality) {
    $('viewportQuality').value = model.quality
  }
  if (modelTab && ['duplicate','remove','nudge','scale','import',...info.primitives].includes(action)) {
    modelTab.text = model.text + '\n'
    if (active === modelTab) editor.value = modelTab.text
    tabBar()
  }
  $('debug').hidden = !model.session
  if (!model.session || action === 'pause' || action === 'restart') keys.clear()
  $('step').disabled = model.playing
  status(model.status)
  playing = model.playing
  setPlayLabel(playing)
  inspector()
  const version = ++renderVersion
  let studioCtx = null
  let frameImage = null
  async function render() {
    if (pane !== 'studio' || version !== renderVersion) return
    const bytes = new Uint8Array(await invoke('studio_frame'))
    if (version !== renderVersion || bytes.length < 8) return
    const header = new DataView(bytes.buffer, bytes.byteOffset, 8)
    const width = header.getUint32(0, true)
    const height = header.getUint32(4, true)
    const size = width * height * 4
    if (bytes.length < 8 + size) return
    const canvas = $('preview')
    if (canvas.width !== width || canvas.height !== height || !frameImage) {
      canvas.width = width
      canvas.height = height
      studioCtx = canvas.getContext('2d')
      frameImage = studioCtx.createImageData(width, height)
    }
    frameImage.data.set(new Uint8Array(bytes.buffer, bytes.byteOffset + 8, size))
    studioCtx.putImageData(frameImage, 0, 0)
    if (bytes.length > 8 + size) {
      const debug = new TextDecoder().decode(bytes.subarray(8 + size))
      $('telemetry').textContent = debug
      if (!debug.startsWith('running') && playing) {
        playing = false
        $('step').disabled = !debug.startsWith('paused')
        setPlayLabel(false)
      }
    }
    if (playing && version === renderVersion) requestAnimationFrame(run(render))
  }
  await render()
}
function log(lines) {
  const output = $('log')
  output.textContent = (output.textContent + lines.join('\n') + '\n').slice(-100000)
  output.scrollTop = output.scrollHeight
}
<<<<<<< feat/extra-high-characters-ai-seeded-worlds
async function task(action, showInViewport = false) {
=======
async function task(action) {
>>>>>>> main
  const input = scene
  if (['validate','render'].includes(action)) {
    if (!input) throw Error('Open a scene first')
    await save(input)
  }
  const path = input?.path || ''
  const quality = $('quality').value
  const hour = $('hour').value === '' ? null : Number($('hour').value)
  const useGpu = $('device').value === 'auto'
  const command = await invoke('task', {action, path, quality, hour, useGpu})
  $('console').hidden = false
  log([command])
  if (action === 'stop') return
  status('Running ' + action)
  async function poll() {
    const [running, lines] = await invoke('poll')
    if (lines.length) log(lines)
    if (running) setTimeout(run(poll),150)
    else if (action === 'render' && lines.at(-1) === 'Exit code 0') {
      const bytes = await invoke('render_image', {path})
      const url = URL.createObjectURL(new Blob([bytes], {type:'image/png'}))
<<<<<<< feat/extra-high-characters-ai-seeded-worlds
      const label = path.split('/').pop() + ' · ' + quality.replace('_',' ')
      if (showInViewport && pane === 'scene') {
        showSceneRender(url, label + ' · ' + (useGpu ? 'Vulkan/CPU' : 'CPU'))
      } else {
        const preview = $('renderPreview')
        preview.onclose = () => URL.revokeObjectURL(url)
        $('rendered').src = url
        $('renderTitle').textContent = label
        preview.showModal()
      }
      status('Rendered ' + path)
=======
      const preview = $('renderPreview')
      preview.onclose = () => URL.revokeObjectURL(url)
      $('rendered').src = url
      $('renderTitle').textContent = path.split('/').pop() + ' · ' + quality.replace('_',' ')
      status('Rendered ' + path)
      preview.showModal()
>>>>>>> main
    } else status(lines.at(-1) || 'Task complete')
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
    for (const tab of tabs.values()) if (isSource(tab.path) || (play && ['game.neon.json','level.neon.json'].includes(tab.path))) await save(tab)
    const result = JSON.parse(await invoke('build_game', {play}))
    log([result.log])
    diagnostics = result.problems
    if (!result.ok && !diagnostics.length) {
      diagnostics.push({severity:'error', message:'Build failed. Open Console for the compiler output.'})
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
    diagnostics = [{severity:'error', message:String(error)}]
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
  const paths = await invoke('create_source', {name})
  info.files.unshift(...paths)
  await open(name ? paths[0] : 'src/game.cpp')
}
async function playWorld(path) {
  switchPane('studio')
  model = JSON.parse(await invoke('play_world', {path}))
  if (model.quality && $('viewportQuality').value !== model.quality) {
    $('viewportQuality').value = model.quality
  }
  $('debug').hidden = !model.session
  $('step').disabled = model.playing
  status(model.status)
  playing = model.playing
  setPlayLabel(playing)
  inspector()
  await studio('refresh')
}
const actions = {
  renderSettings: () => $('renderOptions').showModal(),
<<<<<<< feat/extra-high-characters-ai-seeded-worlds
  renderInViewport: () => task('render', true),
  editView: () => hideSceneRender(),
  playScene: () => {
    if (!scene) throw Error('Open a scene first')
    return playWorld(scene.path)
  },
  testPlay: () => {
    const target = scene?.path || (info.files.includes('assets/Solstice.scene.json') ? 'assets/Solstice.scene.json' : '')
    if (target) return playWorld(target)
    if (pane !== 'studio') switchPane('studio')
    return studio(playing ? 'pause' : 'play')
  },
=======
>>>>>>> main
  gameCode: () => createSource(''),
  newSource: () => {
    $('sourceDialog').showModal()
    $('sourceName').focus()
  },
  problems: () => $('problems').hidden = !$('problems').hidden,
  buildGame: () => buildGame(false),
  save: () => save(pane === 'studio' ? modelTab : active),
  saveImage: async () => {
    const blob = await viewportBlob()
    const path = await invoke('save_viewport_png', {bytes: Array.from(new Uint8Array(await blob.arrayBuffer()))})
    if (path) status('Saved image to ' + path)
  },
  copyImage: async () => {
    if (!navigator.clipboard?.write || !window.ClipboardItem) throw Error('Image copying is unavailable on this system')
    await navigator.clipboard.write([new ClipboardItem({'image/png': viewportBlob()})])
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
    const path = await invoke('create_model', {name})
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
    document.documentElement.classList.toggle('light',info.light)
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
for (const name of ['build','test','validate','render','doctor','stop']) actions[name] = () => task(name)
for (const name of ['code','scene','studio','mcp']) actions[name] = () => switchPane(name)
function commands() {
  const query = $('query').value.toLowerCase()
  $('commands').replaceChildren(...Object.keys(actions).filter(name => name.includes(query)).map(name => button(name, () => {
    $('palette').close()
    return actions[name]()
  })))
}
$('query').oninput = commands
$('query').onkeydown = event => {
  if (event.key === 'Enter') $('commands').firstElementChild?.click()
}
$('filter').oninput = files
$('filter').onkeydown = event => {
  if (event.key === 'Enter') $('files').querySelector('button')?.click()
  if (event.key === 'Escape') {
    $('filter').value = ''
    files()
    if (pane === 'code') editor.focus()
  }
}
$('cancelSource').onclick = () => $('sourceDialog').close()
$('sourceForm').onsubmit = event => {
  event.preventDefault()
  const name = $('sourceName').value
  $('sourceDialog').close()
  run(() => createSource(name))()
}
$('execute').onclick = run(async () => {
  $('output').textContent = await invoke('mcp', {name:$('tool').value, args:$('args').value})
})
for (const b of document.querySelectorAll('[data-action],[data-pane]')) b.onclick = run(actions[b.dataset.action || b.dataset.pane])
document.onkeydown = event => {
  const key = event.key.toLowerCase()
  if (event.ctrlKey && !event.shiftKey && key === 'p') {
    event.preventDefault()
    document.querySelector('main').classList.remove('compact')
    $('filter').focus()
    $('filter').select()
    return
  }
  const shortcuts = {s:'save',b:'build',t:'test',j:'console',n:'new',1:'code',2:'scene',3:'studio',4:'mcp','.':'stop'}
<<<<<<< feat/extra-high-characters-ai-seeded-worlds
  const name = key === 'f5' ? (event.shiftKey ? 'testPlay' : 'play') : key === 'f7' ? 'buildGame' : event.ctrlKey && (event.shiftKey ? {p:'palette',r:'render',v:'validate'}[key] : shortcuts[key])
=======
  const name = key === 'f5' ? 'play' : key === 'f7' ? 'buildGame' : event.ctrlKey && (event.shiftKey ? {p:'palette',r:'render',v:'validate'}[key] : shortcuts[key])
>>>>>>> main
  if (pane === 'studio' && model?.session && !playing && key === 'f10') {
    event.preventDefault()
    if (!event.repeat) run(actions.step)()
  } else if (name) {
    event.preventDefault()
    run(actions[name])()
  } else if (pane === 'studio' && model?.session && ['w','a','s','d',' '].includes(key)) {
    event.preventDefault()
    if (!event.repeat) {
      keys.add(key)
      sendInput(key === ' ')
    }
  } else if (pane === 'studio' && model?.session && key === 'escape') {
    run(actions.end)()
  } else if (pane === 'scene' && !event.target.matches('input,textarea')) {
    if (key === 'f') draw('frame')
    if (key === 'w' || key === 's') draw('fly',key === 'w' ? 1 : -1,0)
    if (key === 'a' || key === 'd') draw('fly',0,key === 'a' ? -1 : 1)
  }
}
function sendInput(jump = false) {
  invoke('game_input', {
    forward: Number(keys.has('w')) - Number(keys.has('s')),
    strafe: Number(keys.has('d')) - Number(keys.has('a')), jump
  }).catch(report)
}
document.onkeyup = event => {
  if (keys.delete(event.key.toLowerCase())) sendInput()
}
window.onblur = () => {
  keys.clear()
  if (model?.session) sendInput()
}
window.onbeforeunload = event => {
  if (Array.from(tabs.values()).some(tab => tab.text !== tab.original)) event.preventDefault()
}
run(async () => {
  info = JSON.parse(await invoke('project'))
  document.documentElement.classList.toggle('light',info.light)

  $('engine').textContent = info.cli ? 'Engine connected' : 'Engine CLI unavailable'
  for (const tool of info.tools) $('tool').add(new Option(tool.name,tool.name))
  files()
  const first = hasGame() && info.files.includes('src/game.cpp') ? 'src/game.cpp' : info.files.find(path => path.endsWith('.scene.json')) || info.files.find(path => path.endsWith('.model.json')) || info.files.find(path => /\.(cpp|h|md)$/.test(path))
  if (first) await open(first)
  else switchPane('code')
  if (info.playWorld) {
    await playWorld(info.playWorld)
  }
  setInterval(run(async () => {
    const tab = scene
    if (!tab || tab.original !== tab.text) return
    const original = tab.original
    const text = await invoke('reload_scene', {path:tab.path})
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

const menus = [...document.querySelectorAll('#menuBar details')]
function closeMenus(except) {
  for (const menu of menus) if (menu !== except) menu.open = false
}
document.addEventListener('click', event => closeMenus(event.target.closest('summary')?.parentElement))
document.addEventListener('keydown', event => {
  if (event.key === 'Escape') closeMenus()
})
$('sidebarToggle').onclick = () => document.querySelector('main').classList.toggle('compact')
for (const item of document.querySelectorAll('[data-edit]')) {
  item.onclick = run(async () => {
    const action = item.dataset.edit
    if (action === 'files') {
      document.querySelector('main').classList.remove('compact')
      $('filter').focus()
      $('filter').select()
      return
    }
    if (action === 'next' || action === 'previous') {
      const paths = [...tabs.keys()]
      const index = paths.indexOf(active?.path)
      if (paths.length) await open(paths[(index + (action === 'next' ? 1 : -1) + paths.length) % paths.length])
      return
    }
    if (!active) return
    if (pane !== 'code') switchPane('code')
    editor.focus()
    if (action === 'all') editor.select()
    else if (action === 'line') {
      const pos = editor.selectionStart
      const start = editor.value.slice(0,pos).lastIndexOf('\n')+1
      const end = editor.value.indexOf('\n',pos)
      editor.setSelectionRange(start,end < 0 ? editor.value.length : end)
    } else if (action === 'find') {
      $('findBar').hidden = false
      $('findText').focus()
      $('findText').select()
    } else document.execCommand(action)
  })
}

$('explore').onclick = $('sidebarToggle').onclick
$('toggleInspector').onclick = () => document.querySelector('main').classList.toggle('showInspector')
function positionOverview() {
  const height = $('mini').clientHeight
  if (!height || !editor.scrollHeight) return
  const visible = Math.min(height, Math.max(5, height * editor.clientHeight / editor.scrollHeight))
  $('visibleLines').style.height = visible + 'px'
  $('visibleLines').style.top = (height-visible)*editor.scrollTop/Math.max(1,editor.scrollHeight-editor.clientHeight) + 'px'
}
function drawOverview(rows) {
  const canvas = $('mini')
  canvas.hidden = false
  canvas.width = 120
  canvas.height = Math.max(1, Math.min(2000,rows.length*3))
  const ctx = canvas.getContext('2d')
  for (let y=0; y<canvas.height; y+=rows.length*3 > 2000 ? 1 : 3) {
    const row = rows[Math.floor(y*rows.length/canvas.height)]
    let x=0
    for (const [word,color] of row) {
      ctx.fillStyle = '#' + color.toString(16).padStart(6,'0')
      for (const part of word.matchAll(/\S+/g)) ctx.fillRect(x+part.index,y,part[0].length,1)
      x+=word.length
      if (x>=canvas.width) break
    }
  }
  positionOverview()
}
function seekOverview(event) {
  const box = $('mini').getBoundingClientRect()
  if (box.height) editor.scrollTop = (event.clientY-box.top)/box.height*editor.scrollHeight-editor.clientHeight/2
}
$('overview').onpointerdown = event => {
  $('overview').setPointerCapture(event.pointerId)
  seekOverview(event)
}
$('overview').onpointermove = event => {
  if ($('overview').hasPointerCapture(event.pointerId)) seekOverview(event)
}
new ResizeObserver(positionOverview).observe(editor)
