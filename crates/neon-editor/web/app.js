const $ = id => document.getElementById(id)
const invoke = window.__TAURI__.core.invoke
const editor = $('editor')
const tabs = new Map()
const view = $('view')
const ctx = view.getContext('2d')
let info, active, scene, pane, selected = 0, extra = true, playing = false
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
    const b = button(path, () => open(path), active?.path === path)
    b.title = path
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
    if (model.session) {
      for (const rate of [0.25, 0.5, 1]) {
        panel.append(button('Playback  ' + rate + '×', () => studio('rate', 0, 0, rate), model.rate === rate))
      }
      panel.append(button('Restart', actions.restart), button('Stop and edit', actions.end))
      return
    }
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

async function studio(action, index = 0, axis = 0, value = 0) {
  model = JSON.parse(await (action === 'import'
    ? invoke('import_model', {path: value})
    : invoke('studio', {action, index, axis, value})))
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
  $('play').textContent = playing ? 'Ⅱ Pause' : '▶ Play'
  inspector()
  const version = ++renderVersion
  async function render() {
    if (pane !== 'studio' || version !== renderVersion) return
    const bytes = new Uint8Array(await invoke('studio_frame'))
    if (version !== renderVersion) return
    const size = 640 * 360 * 4
    $('preview').getContext('2d').putImageData(new ImageData(new Uint8ClampedArray(bytes.buffer,0,size),640,360),0,0)
    if (bytes.length > size) {
      const debug = new TextDecoder().decode(bytes.subarray(size))
      $('telemetry').textContent = debug
      if (!debug.startsWith('running') && playing) {
        playing = false
        $('step').disabled = !debug.startsWith('paused')
        $('play').textContent = '▶ Play'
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
async function task(action) {
  if (['validate','render'].includes(action)) {
    if (!scene) throw Error('Open a scene first')
    await save(scene)
  }
  const command = await invoke('task', {action, path:scene?.path || '', extra})
  $('console').hidden = false
  log([command])
  if (action === 'stop') return
  status('Running ' + action)
  async function poll() {
    const [running, lines] = await invoke('poll')
    if (lines.length) log(lines)
    if (running) setTimeout(run(poll),150)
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
const actions = {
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
$('cancelSource').onclick = () => $('sourceDialog').close()
$('sourceForm').onsubmit = event => {
  event.preventDefault()
  const name = $('sourceName').value
  $('sourceDialog').close()
  run(() => createSource(name))()
}
$('quality').onclick = () => {
  extra = !extra
  $('quality').textContent = extra ? 'Extra High' : 'Preview'
  status(extra ? '1920 × 1080 · 16 samples · 4 shadow rays' : '1280 × 720 · 4 samples')
}
$('execute').onclick = run(async () => {
  $('output').textContent = await invoke('mcp', {name:$('tool').value, args:$('args').value})
})
for (const b of document.querySelectorAll('[data-action],[data-pane]')) b.onclick = run(actions[b.dataset.action || b.dataset.pane])
document.onkeydown = event => {
  const key = event.key.toLowerCase()
  const shortcuts = {s:'save',p:'print',b:'build',t:'test',j:'console',n:'new',1:'code',2:'scene',3:'studio',4:'mcp','.':'stop'}
  const name = key === 'f5' ? 'play' : key === 'f7' ? 'buildGame' : event.ctrlKey && (event.shiftKey ? {p:'palette',r:'render',v:'validate'}[key] : shortcuts[key])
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
  $('project').textContent = info.name
  $('engine').textContent = info.cli ? 'Engine connected' : 'Engine CLI unavailable'
  for (const tool of info.tools) $('tool').add(new Option(tool.name,tool.name))
  files()
  const first = hasGame() && info.files.includes('src/game.cpp') ? 'src/game.cpp' : info.files.find(path => path.endsWith('.scene.json')) || info.files.find(path => path.endsWith('.model.json')) || info.files.find(path => /\.(cpp|h|md)$/.test(path))
  if (first) await open(first)
  else switchPane('code')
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
