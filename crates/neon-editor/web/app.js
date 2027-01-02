const $ = id => document.getElementById(id)
const invoke = window.__TAURI__.core.invoke
const editor = $('editor')
const editorShell = $('editorShell')
const shell = $('shell')
const view = $('view')
const ctx = view.getContext('2d', { alpha: false, desynchronized: true })
const previewCanvas = $('preview')
const previewCtx = previewCanvas.getContext('2d', { alpha: false, desynchronized: true })
const minimap = $('minimap')
const minimapCtx = minimap.getContext('2d')
const utf8 = new TextDecoder()

const tabs = new Map()
const expandedDirs = new Set()
const collapsedSections = new Set()
const keys = new Set()
const mcpHistory = []

let sceneImgData = null, studioImgData = null, lastF3Update = 0, settleTimer = 0
let info, active, scene, pane = 'code', selected = 0, extra = true, playing = false
let model, renderVersion = 0, highlightTimer, highlightVersion = 0, minimapTimer = 0
let modelTab, levelMode = false, levelDoc = null, levelOriginal = '', configDoc = null, configOriginal = ''
let levelBaseline = '', configBaseline = ''
const vpState = { wireframe: false, grid: true, clouds: true, atmosphere: 'golden_hour', quality: 'high' }
let sceneF3On = false, studioF3On = false, playFpsOn = false
let sceneMeta = null, studioMeta = null
let lastPlayStamp = performance.now(), playFps = 0
let building = false, taskRunning = false, diagnostics = []
let liveDiagnostics = [], syntaxTimer = 0, acTimer = 0, acItems = [], acIndex = 0, acRange = null
let sidebarView = 'files', dockTab = 'problems', findCaseSensitive = false, searchCaseSensitive = false
let paletteMode = 'cmds', paletteIndex = 0, paletteItems = []
let wordWrap = false, showMinimap = true
let mcpSelectedTool = null, activeSearchTimer = 0
let lastText = undefined, pending = undefined, drawing = false, needsSettle = false
let caretLine = 0, gutterKey = '', scrollFrame = 0, dragged = false

const pref = (k, d) => {
  try { const v = localStorage.getItem('neon.ide.' + k); return v === null ? d : v } catch { return d }
}
const savePref = (k, v) => {
  try { localStorage.setItem('neon.ide.' + k, String(v)) } catch {}
}

const hasGame = () => !!info?.files?.includes('src/neon_game.h')
const isSource = path => /^src\/[^/]+\.(cpp|c|h|hpp|cc|cxx|hxx|inl)$/.test(path)
const isJson = path => /\.json$/i.test(path || '')

function toast(message, kind = 'info') {
  const stack = $('toastStack')
  if (!stack) return
  const el = document.createElement('div')
  el.className = 'toast ' + kind
  const span = document.createElement('span')
  span.textContent = String(message)
  const close = document.createElement('button')
  close.textContent = '×'
  close.title = 'Dismiss'
  close.onclick = () => el.remove()
  el.append(span, close)
  stack.append(el)
  while (stack.children.length > 4) stack.firstElementChild.remove()
  setTimeout(() => el.remove(), kind === 'err' ? 6500 : 3200)
}

const status = message => { $('status').textContent = String(message) }
const report = error => {
  const msg = String(error)
  status(msg)
  toast(msg, 'err')
}
const run = fn => () => Promise.resolve().then(fn).catch(report)

function button(label, fn, isActive = false, cls = '') {
  const b = document.createElement('button')
  b.textContent = label
  if (fn) b.onclick = run(fn)
  if (cls) b.className = cls
  b.classList.toggle('active', !!isActive)
  return b
}

function chevronSvg() {
  const ns = 'http://www.w3.org/2000/svg'
  const svg = document.createElementNS(ns, 'svg')
  svg.setAttribute('viewBox', '0 0 16 16')
  svg.setAttribute('fill', 'none')
  svg.setAttribute('stroke', 'currentColor')
  svg.setAttribute('stroke-width', '1.8')
  svg.classList.add('chev')
  const p = document.createElementNS(ns, 'path')
  p.setAttribute('d', 'M6 3.5L10.5 8 6 12.5')
  svg.append(p)
  return svg
}

function fileExtTag(path) {
  if (path.endsWith('.scene.json')) return 'scene'
  if (path.endsWith('.model.json')) return 'model'
  if (path.endsWith('.neon.json')) return 'neon'
  const base = path.split('/').pop().toLowerCase()
  if (base === 'cmakelists.txt') return 'cmake'
  const dot = base.lastIndexOf('.')
  return dot >= 0 ? base.slice(dot + 1) : ''
}

function langLabel(path) {
  if (!path) return ''
  const ext = fileExtTag(path)
  const map = {
    cpp: 'C++', cc: 'C++', cxx: 'C++', h: 'C/C++ H', hpp: 'C++ H', hxx: 'C++ H', inl: 'Inline',
    c: 'C', rs: 'Rust', scene: 'NEON Scene', model: 'NEON Model', neon: 'NEON Config',
    json: 'JSON', md: 'Markdown', txt: 'Text', js: 'JavaScript', ts: 'TypeScript',
    css: 'CSS', html: 'HTML', cmake: 'CMake', toml: 'TOML', yml: 'YAML', yaml: 'YAML',
    py: 'Python', sh: 'Shell', glb: 'GLB Mesh', gltf: 'glTF',
  }
  return map[ext] || (ext ? ext.toUpperCase() : 'Plain Text')
}

function askInput({ title, sub = '', placeholder = '', value = '', okLabel = 'Confirm' }) {
  return new Promise(resolve => {
    const dlg = $('inputDialog')
    $('inputDialogTitle').textContent = title
    $('inputDialogSub').textContent = sub
    $('inputDialogSub').hidden = !sub
    const field = $('inputDialogField')
    field.placeholder = placeholder
    field.value = value
    $('inputDialogOk').textContent = okLabel
    const cleanup = res => {
      dlg.close()
      $('inputForm').onsubmit = null
      $('inputDialogCancel').onclick = null
      dlg.oncancel = null
      resolve(res)
    }
    $('inputForm').onsubmit = e => { e.preventDefault(); cleanup(field.value.trim()) }
    $('inputDialogCancel').onclick = () => cleanup(null)
    dlg.oncancel = () => cleanup(null)
    dlg.showModal()
    field.focus()
    field.select()
  })
}

async function copyText(text, label = 'Copied to clipboard') {
  try {
    await navigator.clipboard.writeText(text)
    toast(label, 'ok')
  } catch {
    const ta = document.createElement('textarea')
    ta.value = text
    document.body.append(ta)
    ta.select()
    document.execCommand('copy')
    ta.remove()
    toast(label, 'ok')
  }
}

/* Layout Toggles & Resizable Splitters */
function applyLayoutPrefs() {
  const sw = Number(pref('sidebarW', 248))
  const iw = Number(pref('inspectorW', 292))
  const bh = Number(pref('bottomH', 210))
  document.documentElement.style.setProperty('--sidebar-w', Math.max(170, Math.min(480, sw)) + 'px')
  document.documentElement.style.setProperty('--inspector-w', Math.max(220, Math.min(520, iw)) + 'px')
  document.documentElement.style.setProperty('--bottom-h', Math.max(100, Math.min(520, bh)) + 'px')
  const hideSide = pref('hideSidebar', '0') === '1'
  const hideInsp = pref('hideInspector', '0') === '1'
  shell.classList.toggle('no-sidebar', hideSide)
  shell.classList.toggle('no-inspector', hideInsp)
  $('toggleSidebar')?.classList.toggle('active', !hideSide)
  $('toggleInspector')?.classList.toggle('active', !hideInsp)
  wordWrap = pref('wordWrap', '0') === '1'
  showMinimap = pref('minimap', '1') === '1'
  editorShell.classList.toggle('wrap', wordWrap)
  editorShell.classList.toggle('no-minimap', !showMinimap || wordWrap)
  editor.wrap = wordWrap ? 'soft' : 'off'
  $('wrapToggle')?.classList.toggle('active', wordWrap)
  $('minimapToggle')?.classList.toggle('active', showMinimap)
}

function wireSplitters() {
  const bindCol = (el, side) => {
    el.ondblclick = () => {
      const def = side === 'left' ? 248 : 292
      document.documentElement.style.setProperty(side === 'left' ? '--sidebar-w' : '--inspector-w', def + 'px')
      savePref(side === 'left' ? 'sidebarW' : 'inspectorW', def)
    }
    el.onpointerdown = e => {
      e.preventDefault()
      el.setPointerCapture(e.pointerId)
      el.classList.add('dragging')
      document.body.classList.add('resizing')
      const startX = e.clientX
      const prop = side === 'left' ? '--sidebar-w' : '--inspector-w'
      const startW = parseFloat(getComputedStyle(document.documentElement).getPropertyValue(prop)) || 260
      el.onpointermove = ev => {
        const dx = ev.clientX - startX
        const next = Math.max(side === 'left' ? 170 : 220, Math.min(520, startW + (side === 'left' ? dx : -dx)))
        document.documentElement.style.setProperty(prop, next + 'px')
      }
      el.onpointerup = () => {
        el.classList.remove('dragging')
        document.body.classList.remove('resizing')
        const val = parseFloat(getComputedStyle(document.documentElement).getPropertyValue(prop))
        savePref(side === 'left' ? 'sidebarW' : 'inspectorW', Math.round(val))
        el.onpointermove = null
        el.onpointerup = null
      }
    }
  }
  bindCol($('splitLeft'), 'left')
  bindCol($('splitRight'), 'right')

  const sb = $('splitBottom')
  sb.ondblclick = () => {
    document.documentElement.style.setProperty('--bottom-h', '210px')
    savePref('bottomH', 210)
  }
  sb.onpointerdown = e => {
    e.preventDefault()
    sb.setPointerCapture(e.pointerId)
    sb.classList.add('dragging')
    document.body.classList.add('resizing-h')
    const startY = e.clientY
    const startH = $('bottomDock').getBoundingClientRect().height
    sb.onpointermove = ev => {
      const next = Math.max(100, Math.min(window.innerHeight * 0.62, startH - (ev.clientY - startY)))
      document.documentElement.style.setProperty('--bottom-h', next + 'px')
    }
    sb.onpointerup = () => {
      sb.classList.remove('dragging')
      document.body.classList.remove('resizing-h')
      savePref('bottomH', Math.round($('bottomDock').getBoundingClientRect().height))
      sb.onpointermove = null
      sb.onpointerup = null
    }
  }
}

/* Unified Bottom Dock */
function setBottomOpen(open, tab = dockTab) {
  dockTab = tab
  $('bottomDock').hidden = !open
  $('splitBottom').hidden = !open
  $('toggleBottom')?.classList.toggle('active', open)
  $('dockTabProblems').classList.toggle('active', tab === 'problems')
  $('dockTabConsole').classList.toggle('active', tab === 'console')
  $('problems').hidden = tab !== 'problems'
  $('console').hidden = tab !== 'console'
}
function toggleDockTab(tab) {
  const isOpen = !$('bottomDock').hidden
  if (isOpen && dockTab === tab) setBottomOpen(false, tab)
  else setBottomOpen(true, tab)
}

/* Context Menus */
function showCtxMenu(menu, x, y, items) {
  menu.replaceChildren(...items.map(it => {
    if (it === '-') {
      const sep = document.createElement('div')
      sep.className = 'ctx-sep'
      return sep
    }
    const b = button(it.label, it.fn, false, it.danger ? 'danger' : '')
    b.setAttribute('role', 'menuitem')
    return b
  }))
  menu.hidden = false
  menu.style.left = Math.max(4, Math.min(x, innerWidth - 210)) + 'px'
  menu.style.top = Math.max(4, Math.min(y, innerHeight - 240)) + 'px'
}
function hideAllMenus() {
  for (const id of ['viewportMenu', 'fileMenu', 'tabMenu']) $(id).hidden = true
}

/* Sidebar Explorer Tree & Project Search */
function setSidebarView(mode) {
  sidebarView = mode
  $('explorerFilesView').hidden = mode !== 'files'
  $('explorerSearchView').hidden = mode !== 'search'
  $('searchRailBtn')?.classList.toggle('active', mode === 'search')
  if (shell.classList.contains('no-sidebar')) actions.toggleSidebar()
  if (mode === 'search') {
    $('projectSearchInput').focus()
    $('projectSearchInput').select()
  }
}

function buildTree(paths, dirs = []) {
  const root = { dirs: new Map(), files: [] }
  for (const dir of dirs) {
    const parts = dir.split('/').filter(Boolean)
    let node = root
    for (let i = 0; i < parts.length; i++) {
      const seg = parts[i]
      if (!node.dirs.has(seg)) node.dirs.set(seg, { dirs: new Map(), files: [], path: parts.slice(0, i + 1).join('/') })
      node = node.dirs.get(seg)
    }
  }
  for (const path of paths) {
    const parts = path.split('/')
    let node = root
    for (let i = 0; i < parts.length - 1; i++) {
      const seg = parts[i]
      if (!node.dirs.has(seg)) node.dirs.set(seg, { dirs: new Map(), files: [], path: parts.slice(0, i + 1).join('/') })
      node = node.dirs.get(seg)
    }
    node.files.push({ name: parts[parts.length - 1], path })
  }
  return root
}

function renderTreeNode(node, depth, frag, expandAll) {
  const dirNames = Array.from(node.dirs.keys()).sort((a, b) => a.localeCompare(b))
  for (const name of dirNames) {
    const child = node.dirs.get(name)
    const isOpen = expandAll || expandedDirs.has(child.path)
    const row = document.createElement('button')
    row.className = 'tree-row folder' + (isOpen ? ' open' : '')
    row.style.paddingLeft = (6 + depth * 12) + 'px'
    row.title = child.path
    const label = document.createElement('span')
    label.className = 'name'
    label.textContent = name
    row.append(chevronSvg(), label)
    row.onclick = () => {
      if (expandedDirs.has(child.path)) expandedDirs.delete(child.path)
      else expandedDirs.add(child.path)
      files()
    }
    row.oncontextmenu = e => {
      e.preventDefault()
      showCtxMenu($('fileMenu'), e.clientX, e.clientY, [
        { label: 'New File Here…', fn: () => createFilePrompt(child.path + '/') },
        { label: 'New Folder Here…', fn: () => createFolderPrompt(child.path + '/') },
        '-',
        { label: 'Copy Folder Path', fn: () => copyText(child.path, 'Copied path') },
        { label: 'Reveal in Folder', fn: () => invoke('reveal_path', { path: child.path }) },
        { label: 'Rename Folder…', fn: () => renameEntryPrompt(child.path) },
        { label: 'Delete Empty Folder', danger: true, fn: () => deleteEntryPrompt(child.path) },
      ])
    }
    frag.append(row)
    if (isOpen) renderTreeNode(child, depth + 1, frag, expandAll)
  }
  const sortedFiles = node.files.sort((a, b) => a.name.localeCompare(b.name))
  for (const f of sortedFiles) {
    const row = document.createElement('button')
    row.className = 'tree-row' + (active?.path === f.path ? ' active' : '')
    row.style.paddingLeft = (18 + depth * 12) + 'px'
    row.title = f.path
    const dot = document.createElement('span')
    dot.className = 'ext-dot'
    dot.dataset.ext = fileExtTag(f.path)
    const label = document.createElement('span')
    label.className = 'name'
    label.textContent = f.name
    row.append(dot, label)
    const tab = tabs.get(f.path)
    if (tab && tab.text !== tab.original) {
      const dd = document.createElement('span')
      dd.className = 'dirty-dot'
      dd.title = 'Unsaved changes'
      row.append(dd)
    }
    row.onclick = run(() => open(f.path))
    row.oncontextmenu = e => {
      e.preventDefault()
      showCtxMenu($('fileMenu'), e.clientX, e.clientY, [
        { label: 'Open', fn: () => open(f.path) },
        { label: 'Copy Relative Path', fn: () => copyText(f.path, 'Copied path') },
        { label: 'Reveal in Folder', fn: () => invoke('reveal_path', { path: f.path }) },
        '-',
        { label: 'Rename…', fn: () => renameEntryPrompt(f.path) },
        { label: 'Delete File', danger: true, fn: () => deleteEntryPrompt(f.path) },
      ])
    }
    frag.append(row)
  }
}

function files() {
  if (!info) return
  $('starter').hidden = hasGame()
  $('buildGame').disabled = building || !hasGame()
  $('exportExe').disabled = building
  const query = $('filter').value.trim().toLowerCase()
  const visible = info.files.filter(p => !/\.(exe|dll|lib|a|obj|pdb|so|dylib)$/i.test(p) && p.toLowerCase().includes(query))
  const visibleDirs = (info.directories || []).filter(d => d.toLowerCase().includes(query))
  const frag = document.createDocumentFragment()
  if (!visible.length && !visibleDirs.length) {
    const empty = document.createElement('div')
    empty.className = 'empty-note'
    empty.textContent = query ? 'No files match filter.' : 'No files in project.'
    frag.append(empty)
  } else {
    renderTreeNode(buildTree(visible, visibleDirs), 0, frag, query.length > 0)
  }
  $('files').replaceChildren(frag)
  renderWelcomeFiles()
}

function renderWelcomeFiles() {
  const wf = $('welcomeFiles')
  if (!wf || !info) return
  const preferred = info.files
    .filter(p => /\.(cpp|c|h|hpp|scene\.json|model\.json|neon\.json|md|rs|toml)$/i.test(p))
    .slice(0, 8)
  wf.replaceChildren(...preferred.map(p => {
    const b = button('', () => open(p))
    const dot = document.createElement('span')
    dot.className = 'ext-dot'
    dot.dataset.ext = fileExtTag(p)
    const span = document.createElement('span')
    span.textContent = p
    b.append(dot, span)
    return b
  }))
}

async function runProjectSearch() {
  const query = $('projectSearchInput').value
  if (query.length < 2) {
    $('projectSearchMeta').textContent = 'Type at least 2 characters to search'
    $('projectSearchResults').replaceChildren()
    return
  }
  $('projectSearchMeta').textContent = 'Searching…'
  const res = JSON.parse(await invoke('search_in_files', { query, caseSensitive: searchCaseSensitive }))
  const groups = new Map()
  for (const m of res.matches) {
    if (!groups.has(m.path)) groups.set(m.path, [])
    groups.get(m.path).push(m)
  }
  $('projectSearchMeta').textContent = `${res.matches.length}${res.truncated ? '+' : ''} match${res.matches.length === 1 ? '' : 'es'} in ${groups.size} file${groups.size === 1 ? '' : 's'} (${res.files_searched} scanned)`
  const frag = document.createDocumentFragment()
  for (const [path, hits] of groups) {
    const head = document.createElement('div')
    head.className = 'sr-file'
    const name = document.createElement('span')
    name.textContent = path
    const count = document.createElement('span')
    count.className = 'count-badge'
    count.textContent = hits.length
    head.append(name, count)
    frag.append(head)
    for (const h of hits) {
      const b = document.createElement('button')
      b.className = 'sr-hit'
      b.title = `${path}:${h.line}:${h.column}`
      const ln = document.createElement('span')
      ln.className = 'sr-ln'
      ln.textContent = h.line
      const tx = document.createElement('span')
      tx.className = 'sr-txt'
      tx.textContent = h.text.trim()
      b.append(ln, tx)
      b.onclick = run(async () => { await open(h.path); jumpToLine(h.line, h.column) })
      frag.append(b)
    }
  }
  if (!res.matches.length) {
    const e = document.createElement('div')
    e.className = 'empty-note'
    e.textContent = 'No matches found.'
    frag.append(e)
  }
  $('projectSearchResults').replaceChildren(frag)
}

async function refreshProject() {
  const prevFiles = new Set(info?.files || [])
  const next = JSON.parse(await invoke('refresh_project'))
  info = { ...info, ...next }
  $('project').textContent = info.name
  $('projectBtn').title = info.root + ' (click to switch project)'
  $('engine').textContent = info.cli ? '● Engine Online' : '○ CLI Offline'
  $('engine').classList.toggle('offline', !info.cli)
  files()
  if (prevFiles.size !== next.files.length) status(`Project refreshed (${next.files.length} files)`)
}

async function createFilePrompt(prefix = '') {
  const path = await askInput({
    title: 'New File',
    sub: 'Relative path inside the project folder.',
    placeholder: 'src/notes.md',
    value: prefix,
    okLabel: 'Create',
  })
  if (!path) return
  const created = await invoke('create_file', { path })
  await refreshProject()
  await open(created)
  toast('Created ' + created, 'ok')
}

async function createFolderPrompt(prefix = '') {
  const path = await askInput({
    title: 'New Folder',
    sub: 'Relative folder path inside the project.',
    placeholder: 'assets/textures',
    value: prefix,
    okLabel: 'Create',
  })
  if (!path) return
  const created = await invoke('create_folder', { path })
  const parts = created.split('/').filter(Boolean)
  for (let i = 1; i <= parts.length; i++) expandedDirs.add(parts.slice(0, i).join('/'))
  await refreshProject()
  toast('Created folder ' + created, 'ok')
}

async function renameEntryPrompt(oldPath) {
  const next = await askInput({
    title: 'Rename / Move',
    sub: 'Enter the new relative path.',
    value: oldPath,
    okLabel: 'Rename',
  })
  if (!next || next === oldPath) return
  const renamed = await invoke('rename_entry', { oldPath, newPath: next })
  const isAffected = path => path === oldPath || path.startsWith(oldPath + '/')
  for (const [path, tab] of Array.from(tabs.entries())) {
    if (!isAffected(path)) continue
    const suffix = path.slice(oldPath.length)
    tabs.delete(path)
    tab.path = renamed + suffix
    tabs.set(tab.path, tab)
  }
  for (const path of Array.from(expandedDirs)) {
    if (!isAffected(path)) continue
    expandedDirs.delete(path)
    expandedDirs.add(renamed + path.slice(oldPath.length))
  }
  await refreshProject()
  tabBar()
  updateBreadcrumbs()
  toast(`Renamed to ${renamed}`, 'ok')
}

async function deleteEntryPrompt(path) {
  const isAffected = tabPath => tabPath === path || tabPath.startsWith(path + '/')
  const unsaved = Array.from(tabs.values())
    .filter(tab => isAffected(tab.path) && tab.text !== tab.original)
    .map(tab => tab.path)
  const warning = unsaved.length
    ? `\n\nWarning: this will discard unsaved changes in:\n${unsaved.join('\n')}`
    : ''
  if (!confirm(`Delete "${path}" from disk?${warning}`)) return
  await invoke('delete_entry', { path })
  for (const tab of Array.from(tabs.values())) {
    if (isAffected(tab.path)) await closeTab(tab, true)
  }
  await refreshProject()
  toast('Deleted ' + path, 'ok')
}

/* Tabs & Breadcrumbs */
async function closeTab(tab, force = false) {
  if (!tab) return
  if (!force && tab.text !== tab.original && !confirm('Discard changes to ' + tab.path + '?')) return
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
    const next = Array.from(tabs.keys()).pop()
    if (next) await open(next)
    else { updateWelcome(); switchPane('code') }
  }
  files()
  tabBar()
}

function updateDirtyBadge() {
  const dirty = Array.from(tabs.values()).filter(t => t.text !== t.original).length
  $('dirtyCount').hidden = dirty === 0
  $('dirtyCount').textContent = `${dirty} unsaved`
}

function tabBar() {
  $('tabs').replaceChildren(...Array.from(tabs.values(), tab => {
    const dirty = tab.text !== tab.original
    const row = document.createElement('div')
    row.className = 'tab' + (tab === active ? ' active' : '') + (dirty ? ' dirty' : '')
    row.title = tab.path + (dirty ? ' (modified)' : '')
    const dot = document.createElement('span')
    dot.className = 'ext-dot'
    dot.dataset.ext = fileExtTag(tab.path)
    const lbl = document.createElement('button')
    lbl.className = 'tab-label'
    lbl.textContent = tab.path.split('/').pop()
    lbl.onclick = run(() => open(tab.path))
    const closeBtn = document.createElement('button')
    closeBtn.className = 'tab-close'
    closeBtn.title = 'Close (Ctrl+W)'
    const xSpan = document.createElement('span')
    xSpan.textContent = '×'
    closeBtn.append(xSpan)
    closeBtn.onclick = e => { e.stopPropagation(); run(() => closeTab(tab))() }
    row.onauxclick = e => { if (e.button === 1) { e.preventDefault(); run(() => closeTab(tab))() } }
    row.oncontextmenu = e => {
      e.preventDefault()
      showCtxMenu($('tabMenu'), e.clientX, e.clientY, [
        { label: 'Save', fn: () => save(tab) },
        { label: 'Close', fn: () => closeTab(tab) },
        { label: 'Close Others', fn: async () => { for (const t of Array.from(tabs.values())) if (t !== tab) await closeTab(t) } },
        { label: 'Close All', fn: async () => { for (const t of Array.from(tabs.values())) await closeTab(t) } },
        '-',
        { label: 'Copy Relative Path', fn: () => copyText(tab.path, 'Copied path') },
        { label: 'Reveal in Folder', fn: () => invoke('reveal_path', { path: tab.path }) },
      ])
    }
    row.append(dot, lbl, closeBtn)
    return row
  }))
  $('save').disabled = !active
  updateDirtyBadge()
}

function updateBreadcrumbs() {
  const bc = $('breadcrumbs')
  const lang = active ? langLabel(active.path) : ''
  $('langBadge').textContent = lang
  $('langFoot').textContent = lang
  $('langFoot').hidden = !lang || pane !== 'code'
  $('formatJsonBtn').hidden = !active || !isJson(active.path)
  if (!active) { bc.replaceChildren(); return }
  const parts = active.path.split('/')
  const nodes = []
  parts.forEach((seg, idx) => {
    if (idx > 0) {
      const sep = document.createElement('span')
      sep.className = 'bc-sep'
      sep.textContent = '/'
      nodes.push(sep)
    }
    const b = document.createElement('span')
    b.className = 'bc-seg' + (idx === parts.length - 1 ? ' leaf' : '')
    b.textContent = seg
    nodes.push(b)
  })
  bc.replaceChildren(...nodes)
}

function updateWelcome() {
  const show = !active
  $('welcome').hidden = !show
  $('codeHeader').hidden = show
  $('editorShell').hidden = show
  if (info) $('welcomeSubtitle').textContent = `${info.name} · ${info.files.length} files · ${info.cli ? 'Engine Online' : 'CLI Offline'}`
}

/* F3 Debug Overlay */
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

/* Open & Save */
async function importModel(path) {
  if (!modelTab || !tabs.has(modelTab.path)) throw Error('Open or create a model first (+ New model), then import')
  if (model?.session) throw Error('Stop playback to edit the model')
  if (active !== modelTab) await open(modelTab.path)
  switchPane('studio')
  await studio('import', 0, 0, path)
}

async function open(path) {
  if (path.toLowerCase().endsWith('.glb')) return importModel(path)
  if (active) {
    active.selectionStart = editor.selectionStart
    active.selectionEnd = editor.selectionEnd
    active.scrollTop = editor.scrollTop
    active.scrollLeft = editor.scrollLeft
  }
  if (!tabs.has(path)) {
    const original = await invoke('open_file', { path })
    tabs.set(path, { path, original, text: original, selectionStart: 0, selectionEnd: 0, scrollTop: 0, scrollLeft: 0 })
  }
  active = tabs.get(path)
  editor.value = active.text
  const start = Math.max(0, Math.min(editor.value.length, active.selectionStart || 0))
  const end = Math.max(start, Math.min(editor.value.length, active.selectionEnd ?? start))
  editor.setSelectionRange(start, end)
  editor.scrollTop = active.scrollTop || 0
  editor.scrollLeft = active.scrollLeft || 0
  const parts = path.split('/')
  for (let i = 1; i < parts.length; i++) expandedDirs.add(parts.slice(0, i).join('/'))
  if (path.endsWith('.model.json')) {
    await invoke('select_model', { path, text: active.text })
    modelTab = active
    playing = false
  }
  const isEntityScene = path.endsWith('.scene.json') && isNeonSceneText(active.text)
  if (isEntityScene) {
    lastText = undefined
    scene = active
    selected = 0
  }
  files()
  tabBar()
  updateWelcome()
  updateBreadcrumbs()
  switchPane(path.endsWith('.model.json') ? 'studio' : isEntityScene ? 'scene' : 'code')
  updateCursor()
  status(path.endsWith('.scene.json') && !isEntityScene ? path + ' (render scene JSON)' : path)
}

function isNeonSceneText(text) {
  try { return JSON.parse(text)?.format === 'neon.scene' } catch { return false }
}

async function save(tab = active) {
  if (!tab || tab.original === tab.text) return
  const { path, original, text } = tab
  await invoke('save_file', { path, original, text })
  tab.original = text
  tabBar()
  files()
  status('Saved ' + path)
  toast('Saved ' + path.split('/').pop(), 'ok')
}

/* Code Editor, Highlighting, Minimap & Shortcuts */
function updateMinimapThumb() {
  if (!showMinimap || wordWrap) return
  const total = Math.max(1, editor.scrollHeight)
  const ratio = Math.min(1, editor.clientHeight / total)
  const mapH = Math.min(minimap.clientHeight || editor.clientHeight, editor.clientHeight)
  const thumb = $('minimapThumb')
  const h = Math.max(20, mapH * ratio)
  const maxTop = Math.max(0, mapH - h)
  const scrollPct = editor.scrollHeight > editor.clientHeight ? editor.scrollTop / (editor.scrollHeight - editor.clientHeight) : 0
  thumb.style.height = h + 'px'
  thumb.style.top = (maxTop * scrollPct) + 'px'
}

function renderMinimap(rows = null) {
  if (!showMinimap || wordWrap || !active || editor.value.length > 120000) return
  const lines = rows || editor.value.split('\n').map(l => [[l, 0x7b8ea8]])
  const w = 92
  const rowH = 3
  const maxLines = Math.min(lines.length, Math.floor(Math.max(editor.clientHeight, 360) / rowH))
  const scale = lines.length > maxLines ? lines.length / maxLines : 1
  const h = Math.max(60, Math.min(lines.length * rowH, Math.max(editor.clientHeight, 360)))
  if (minimap.width !== w || minimap.height !== h) {
    minimap.width = w
    minimap.height = h
  }
  minimapCtx.clearRect(0, 0, w, h)
  for (let y = 0; y < maxLines; y++) {
    const srcIdx = Math.min(lines.length - 1, Math.floor(y * scale))
    const runs = lines[srcIdx] || []
    let x = 4
    for (const [word, color] of runs) {
      if (!word) continue
      const text = word.replace(/\t/g, '    ')
      const trimmed = text.trimStart()
      const lead = text.length - trimmed.length
      x += lead * 1.1
      if (trimmed.length) {
        const barW = Math.min(w - x - 4, Math.max(2, trimmed.length * 1.15))
        if (barW > 0 && x < w - 4) {
          minimapCtx.fillStyle = '#' + (color || 0x7b8ea8).toString(16).padStart(6, '0')
          minimapCtx.globalAlpha = 0.52
          minimapCtx.fillRect(x, y * rowH, barW, 2)
        }
        x += trimmed.length * 1.15
      }
      if (x >= w - 4) break
    }
  }
  minimapCtx.globalAlpha = 1
  updateMinimapThumb()
}

$('minimapWrap').onpointerdown = e => {
  e.preventDefault()
  const jump = ev => {
    const rect = $('minimapWrap').getBoundingClientRect()
    const pct = Math.max(0, Math.min(1, (ev.clientY - rect.top) / Math.max(1, rect.height)))
    editor.scrollTop = pct * Math.max(0, editor.scrollHeight - editor.clientHeight)
    scroll()
  }
  jump(e)
  $('minimapWrap').setPointerCapture(e.pointerId)
  $('minimapWrap').onpointermove = jump
  $('minimapWrap').onpointerup = () => {
    $('minimapWrap').onpointermove = null
    $('minimapWrap').onpointerup = null
  }
}

function scroll() {
  editorShell.style.setProperty('--line-top', (12 + caretLine * 22 - editor.scrollTop) + 'px')
  $('syntax').scrollTop = $('numbers').scrollTop = editor.scrollTop
  $('syntax').scrollLeft = editor.scrollLeft
  updateMinimapThumb()
}

function annotate() {
  const errRows = new Map()
  const warnRows = new Map()
  for (const d of [...diagnostics, ...liveDiagnostics]) {
    if (d.path !== active?.path) continue
    if (d.severity === 'error') errRows.set(d.line, d.message)
    else warnRows.set(d.line, d.message)
  }
  const count = editor.value.split('\n').length
  const key = [count, caretLine + 1, ...errRows.keys(), 'w', ...warnRows.keys()].join(',')
  if (key === gutterKey) return
  gutterKey = key
  const frag = document.createDocumentFragment()
  for (let i = 1; i <= count; i++) {
    const line = document.createElement('span')
    line.textContent = i
    if (i === caretLine + 1) line.classList.add('caret-ln')
    if (errRows.has(i)) { line.classList.add('error'); line.title = errRows.get(i) }
    else if (warnRows.has(i)) { line.classList.add('warning'); line.title = warnRows.get(i) }
    frag.append(line)
  }
  $('numbers').replaceChildren(frag)
  scroll()
}

function highlight() {
  clearTimeout(highlightTimer)
  const version = ++highlightVersion
  const text = editor.value
  renderSyntaxPlain()
  annotate()
  scroll()
  if (!active || text.length > 300000) return
  const path = active.path
  highlightTimer = setTimeout(run(async () => {
    const rows = await invoke('highlight', { path, text, light: info.light })
    if (version !== highlightVersion || active?.path !== path || editor.value !== text) return
    renderSyntaxRows(rows)
    scroll()
    clearTimeout(minimapTimer)
    minimapTimer = setTimeout(() => renderMinimap(rows), 60)
  }), 85)
}

/* ---- Live C/C++ syntax diagnostics (red underlines) ---- */
function diagSpansForLine(lineNum) {
  const spans = []
  for (const d of [...diagnostics, ...liveDiagnostics]) {
    if (d.path !== active?.path || d.line !== lineNum) continue
    const col = Math.max(1, d.column || 1)
    const len = Math.max(1, d.length || 1)
    spans.push({ start: col - 1, end: col - 1 + len, cls: d.severity === 'error' ? 'diag-err' : 'diag-warn', title: d.message })
  }
  return spans.sort((a, b) => a.start - b.start)
}

function renderSyntaxPlain() {
  const lines = editor.value.split('\n')
  const frag = document.createDocumentFragment()
  lines.forEach((line, idx) => {
    const spans = diagSpansForLine(idx + 1)
    if (!spans.length) { frag.append(line); frag.append('\n'); return }
    let pos = 0
    for (const sp of spans) {
      const s = Math.min(sp.start, line.length), e = Math.max(s, Math.min(sp.end, line.length))
      if (s > pos) frag.append(line.slice(pos, s))
      if (e > s) {
        const el = document.createElement('span')
        el.className = sp.cls; el.title = sp.title; el.textContent = line.slice(s, e)
        frag.append(el); pos = e
      }
    }
    if (pos < line.length) frag.append(line.slice(pos))
    frag.append('\n')
  })
  $('syntax').replaceChildren(frag)
}

function renderSyntaxRows(rows) {
  const frag = document.createDocumentFragment()
  rows.forEach((row, rowIdx) => {
    const spans = diagSpansForLine(rowIdx + 1)
    if (!spans.length) {
      for (const [word, color] of row) {
        const span = document.createElement('span')
        span.style.color = '#' + color.toString(16).padStart(6, '0')
        span.textContent = word
        frag.append(span)
      }
      frag.append('\n'); return
    }
    // Flatten this line's tokens into a character stream, then re-wrap
    // the diagnostic ranges with red/amber squiggle spans.
    let chars = [] // {ch, color}
    for (const [word, color] of row) for (const ch of word) chars.push({ ch, color })
    const lineLen = chars.length
    let pos = 0
    const emit = (from, to, cls) => {
      if (to <= from) return
      let buf = '', curColor = null
      const flush = () => {
        if (!buf) return
        const span = document.createElement('span')
        if (curColor != null) span.style.color = '#' + curColor.toString(16).padStart(6, '0')
        if (cls) { span.className = cls; span.title = (spans.find(s => s.cls === cls)?.title || '') }
        span.textContent = buf
        frag.append(span); buf = ''
      }
      for (let i = from; i < to; i++) {
        if (chars[i].color !== curColor) { flush(); curColor = chars[i].color }
        buf += chars[i].ch
      }
      flush()
    }
    for (const sp of spans) {
      const s = Math.min(sp.start, lineLen), e = Math.max(s, Math.min(sp.end, lineLen))
      if (s > pos) emit(pos, s, null)
      if (e > s) { emit(s, e, sp.cls); pos = e }
    }
    if (pos < lineLen) emit(pos, lineLen, null)
    frag.append('\n')
  })
  $('syntax').replaceChildren(frag)
}

function updateCursor() {
  if (!active) return
  const lines = editor.value.slice(0, editor.selectionStart).split('\n')
  const prevLine = caretLine
  caretLine = lines.length - 1
  const col = lines.at(-1).length + 1
  const selLen = Math.abs(editor.selectionEnd - editor.selectionStart)
  $('cursor').textContent = `Ln ${lines.length}, Col ${col}` + (selLen ? ` (${selLen} sel)` : '')
  editorShell.style.setProperty('--line-top', (12 + caretLine * 22 - editor.scrollTop) + 'px')
  if (prevLine !== caretLine) annotate()
}

function jumpToLine(lineNum, col = 1) {
  const lines = editor.value.split('\n')
  const target = Math.max(1, Math.min(lines.length, Number(lineNum) || 1))
  const start = lines.slice(0, target - 1).reduce((n, l) => n + l.length + 1, 0)
  const offset = Math.min(editor.value.length, start + Math.max(0, (Number(col) || 1) - 1))
  editor.focus()
  editor.setSelectionRange(offset, offset)
  editor.scrollTop = Math.max(0, (target - 5) * 22)
  updateCursor()
  scroll()
}

function commentPrefix(path) {
  const ext = fileExtTag(path || '')
  if (['py', 'sh', 'cmake', 'yml', 'yaml', 'toml'].includes(ext)) return '#'
  if (['css', 'html', 'json', 'scene', 'model', 'neon', 'md', 'txt'].includes(ext)) return null
  return '//'
}

function toggleLineComment() {
  const pfx = commentPrefix(active?.path)
  if (!pfx || editor.readOnly) return
  const { value, selectionStart: s, selectionEnd: e } = editor
  const first = value.slice(0, s).lastIndexOf('\n') + 1
  const lastIdx = value.indexOf('\n', e)
  const end = lastIdx < 0 ? value.length : lastIdx
  const lines = value.slice(first, end).split('\n')
  const nonEmpty = lines.filter(l => l.trim().length > 0)
  const uncomment = nonEmpty.length > 0 && nonEmpty.every(l => l.trimStart().startsWith(pfx))
  const re = new RegExp('^(\\s*)' + pfx.replace(/[.*+?^${}()|[\]\\]/g, '\\$&') + ' ?')
  const changed = lines.map(l => {
    if (!l.trim()) return l
    return uncomment ? l.replace(re, '$1') : pfx + ' ' + l
  })
  editor.setRangeText(changed.join('\n'), first, end, 'select')
  editor.oninput()
}

function duplicateLine() {
  if (editor.readOnly) return
  const { value, selectionStart: s, selectionEnd: e } = editor
  const first = value.slice(0, s).lastIndexOf('\n') + 1
  const lastIdx = value.indexOf('\n', e)
  const end = lastIdx < 0 ? value.length : lastIdx
  const chunk = value.slice(first, end)
  editor.setRangeText('\n' + chunk, end, end, 'end')
  editor.oninput()
}

function moveLine(dir) {
  if (editor.readOnly) return
  const { value, selectionStart: s } = editor
  const lines = value.split('\n')
  const idx = value.slice(0, s).split('\n').length - 1
  const swap = idx + dir
  if (swap < 0 || swap >= lines.length) return
  const col = s - (value.slice(0, s).lastIndexOf('\n') + 1)
  ;[lines[idx], lines[swap]] = [lines[swap], lines[idx]]
  editor.value = lines.join('\n')
  const newStart = lines.slice(0, swap).reduce((n, l) => n + l.length + 1, 0)
  const pos = newStart + Math.min(col, lines[swap].length)
  editor.setSelectionRange(pos, pos)
  editor.oninput()
}

async function formatActiveJson() {
  if (!active || !isJson(active.path)) return
  const pretty = await invoke('format_json', { text: editor.value })
  editor.value = pretty
  editor.oninput()
  toast('Formatted JSON', 'ok')
}

editor.onscroll = () => {
  if (!scrollFrame) scrollFrame = requestAnimationFrame(() => { scrollFrame = 0; scroll(); if (acPopupOpen()) acRender() })
}
for (const ev of ['selectionchange', 'keyup', 'click', 'mouseup']) editor.addEventListener(ev, ev2 => { updateCursor(); if (ev2.type === 'click' || ev2.type === 'mouseup') acClose() })
editor.oninput = () => {
  if (!active) return
  if (diagnostics.some(d => d.path === active.path)) {
    diagnostics = diagnostics.filter(d => d.path !== active.path)
    showProblems()
  }
  const wasDirty = active.text !== active.original
  active.text = editor.value
  if (wasDirty !== (active.text !== active.original)) { tabBar(); files() }
  updateCursor()
  highlight()
  scheduleSyntaxCheck()
  scheduleAutocomplete()
}

const PAIRS = { '(': ')', '[': ']', '{': '}', '"': '"', "'": "'" }
const CLOSERS = new Set(Object.values(PAIRS))
editor.onkeydown = event => {
  const mod = event.ctrlKey || event.metaKey
  const k = event.key.toLowerCase()
  if (mod && k === 'f') { event.preventDefault(); openFindBar(false); return }
  if (mod && k === 'h') { event.preventDefault(); openFindBar(true); return }
  if (mod && k === 'g') { event.preventDefault(); run(actions.gotoLine)(); return }
  if (mod && k === '/') { event.preventDefault(); toggleLineComment(); return }
  if (mod && event.shiftKey && k === 'd') { event.preventDefault(); duplicateLine(); return }
  if (event.altKey && (event.key === 'ArrowUp' || event.key === 'ArrowDown')) {
    event.preventDefault(); moveLine(event.key === 'ArrowUp' ? -1 : 1); return
  }
  if (acPopupOpen() && !mod && !event.altKey) {
    if (event.key === 'ArrowDown') { event.preventDefault(); acMove(1); return }
    if (event.key === 'ArrowUp') { event.preventDefault(); acMove(-1); return }
    if (event.key === 'Tab' || event.key === 'Enter') { event.preventDefault(); acAccept(); return }
    if (event.key === 'Escape') { event.preventDefault(); acClose(); return }
  }
  if (event.key === 'Escape' && !$('findBar').hidden) { $('findClose').click(); return }
  if (editor.readOnly || mod) return

  const { value, selectionStart: start, selectionEnd: end } = editor
  if (event.key === 'Enter' && start === end) {
    event.preventDefault()
    const lineStart = value.slice(0, start).lastIndexOf('\n') + 1
    const line = value.slice(lineStart, start)
    const indent = (line.match(/^\s*/) || [''])[0]
    const prev = value[start - 1]
    const next = value[start]
    const opens = prev === '{' || prev === '[' || prev === '(' || prev === ':'
    if (opens && (next === '}' || next === ']' || next === ')')) {
      const insert = '\n' + indent + '    \n' + indent
      editor.setRangeText(insert, start, end, 'end')
      editor.selectionStart = editor.selectionEnd = start + indent.length + 5
    } else {
      editor.setRangeText('\n' + indent + (opens ? '    ' : ''), start, end, 'end')
    }
    editor.oninput()
    return
  }
  if (event.key === 'Backspace' && start === end && start > 0 && PAIRS[value[start - 1]] === value[start]) {
    event.preventDefault()
    editor.setRangeText('', start - 1, start + 1, 'end')
    editor.oninput()
    return
  }
  if (PAIRS[event.key] && !event.altKey) {
    if (start !== end) {
      event.preventDefault()
      const sel = value.slice(start, end)
      editor.setRangeText(event.key + sel + PAIRS[event.key], start, end, 'select')
      editor.setSelectionRange(start + 1, end + 1)
      editor.oninput()
      return
    }
    if (event.key === value[start] && CLOSERS.has(event.key)) {
      event.preventDefault()
      editor.setSelectionRange(start + 1, start + 1)
      return
    }
    const next = value[start]
    if (!next || /[\s)\]}:,;]/.test(next)) {
      event.preventDefault()
      editor.setRangeText(event.key + PAIRS[event.key], start, end, 'end')
      editor.setSelectionRange(start + 1, start + 1)
      editor.oninput()
      return
    }
  } else if (CLOSERS.has(event.key) && start === end && value[start] === event.key) {
    event.preventDefault()
    editor.setSelectionRange(start + 1, start + 1)
    return
  }
  if (event.key === 'Tab') {
    event.preventDefault()
    if (start === end && !event.shiftKey) {
      editor.setRangeText('    ', start, end, 'end')
    } else {
      const first = value.slice(0, start).lastIndexOf('\n') + 1
      const last = end > start && value[end - 1] === '\n' ? end - 1 : end
      const lines = value.slice(first, last).split('\n')
      const changed = lines.map(l => event.shiftKey ? l.replace(/^( {1,4}|\t)/, '') : '    ' + l)
      editor.setRangeText(changed.join('\n'), first, last, 'select')
      if (start === end) editor.selectionStart = editor.selectionEnd
    }
    editor.oninput()
  }
}

/* ============================================================
   C/C++ Autocomplete + live syntax checker (IDE editor only)
   ============================================================ */
const isCppFile = path => !!path && /\.(cpp|cc|cxx|c|h|hpp|hh|hxx|inl)$/i.test(path)
const AC_DIRECTIVES = [
  ['#include', '#include <header>'], ['#include"', '#include "file.h"'],
  ['#pragma once', ''], ['#define', '#define NAME value'], ['#undef', ''],
  ['#if', '#if CONDITION'], ['#ifdef', '#ifdef NAME'], ['#ifndef', '#ifndef NAME'],
  ['#elif', '#elif CONDITION'], ['#else', ''], ['#endif', ''], ['#error', '#error message'],
  ['#warning', '#warning message'], ['#line', '#line number "file"'],
]
const AC_KEYWORDS = 'alignas alignof and and_eq asm auto bitand bitor bool break case catch char char8_t char16_t char32_t class compl concept const consteval constexpr constinit const_cast continue co_await co_return co_yield decltype default delete do double dynamic_cast else enum explicit export extern false float for friend goto if inline int long mutable namespace new noexcept not not_eq nullptr operator or or_eq private protected public reflexpr register reinterpret_cast requires return short signed sizeof static static_assert static_cast struct switch template this thread_local throw true try typedef typeid typename union unsigned using virtual void volatile wchar_t while xor xor_eq'.split(' ')
const AC_TYPES = 'size_t ssize_t ptrdiff_t int8_t int16_t int32_t int64_t uint8_t uint16_t uint32_t uint64_t intptr_t uintptr_t FILE string vector map unordered_map set unordered_set pair optional unique_ptr shared_ptr weak_ptr array span'.split(' ')
const AC_STD = 'std::string std::vector std::map std::unordered_map std::set std::unordered_set std::pair std::optional std::unique_ptr std::shared_ptr std::array std::cout std::cerr std::cin std::endl std::move std::forward std::swap std::min std::max std::abs std::sqrt std::pow std::sin std::cos std::tan std::atan2 std::floor std::ceil std::round std::sort std::find std::count std::accumulate std::transform std::function std::thread std::mutex std::lock_guard std::chrono std::pow std::exp std::log std::log10 std::isfinite std::isnan'.split(' ')
const AC_CFUNCS = 'printf fprintf sprintf snprintf scanf fscanf puts putchar fgets fopen fclose fread fwrite malloc calloc realloc free memcpy memmove memset memcmp strlen strcpy strncpy strcat strcmp strncmp strchr strstr atoi atof atol strtol strtod rand srand abs labs fabs sqrt pow sin cos tan asin acos atan atan2 exp log log10 ceil floor round fmod time clock exit abort assert qsort bsearch getenv system'.split(' ')
const AC_HEADERS = [
  ['<cstdio>', 'printf, FILE'], ['<cstdlib>', 'malloc, exit, rand'], ['<cstring>', 'memcpy, strlen'],
  ['<cmath>', 'sqrt, sin, cos'], ['<cstdint>', 'uint32_t, int64_t'], ['<cstddef>', 'size_t, nullptr'],
  ['<cassert>', 'assert'], ['<ctime>', 'time, clock'], ['<csignal>', 'signal'],
  ['<iostream>', 'std::cout, std::cin'], ['<fstream>', 'std::ifstream'], ['<sstream>', 'std::stringstream'],
  ['<string>', 'std::string'], ['<vector>', 'std::vector'], ['<array>', 'std::array'],
  ['<algorithm>', 'std::sort, std::find'], ['<numeric>', 'std::accumulate'], ['<utility>', 'std::pair, std::move'],
  ['<memory>', 'std::unique_ptr'], ['<optional>', 'std::optional'], ['<functional>', 'std::function'],
  ['<map>', 'std::map'], ['<unordered_map>', 'std::unordered_map'], ['<set>', 'std::set'],
  ['<unordered_set>', 'std::unordered_set'], ['<thread>', 'std::thread'], ['<mutex>', 'std::mutex'],
  ['<chrono>', 'std::chrono'], ['<limits>', 'std::numeric_limits'], ['<stdexcept>', 'std::runtime_error'],
  ['<cctype>', 'isalpha, tolower'], ['<climits>', 'INT_MAX'], ['<float.h>', 'FLT_MAX'],
  ['<stdio.h>', 'printf, FILE'], ['<stdlib.h>', 'malloc, exit'], ['<string.h>', 'memcpy, strlen'],
  ['<math.h>', 'sqrt, sin'], ['<stdint.h>', 'uint32_t'], ['<stdbool.h>', 'bool'],
  ['<assert.h>', 'assert'], ['<time.h>', 'time'],
]
const AC_NEON = 'neon_tick NeonFrame pickup_value'.split(' ')
const AC_SNIPPETS = [
  ['for', 'for (int i = 0; i < count; ++i) {\n    \n}'],
  ['if', 'if (condition) {\n    \n}'],
  ['while', 'while (condition) {\n    \n}'],
  ['function', 'void name() {\n    \n}'],
  ['struct', 'struct Name {\n    \n};'],
  ['class', 'class Name {\npublic:\n    \n};'],
  ['main', 'int main() {\n    \n    return 0;\n}'],
  ['include guard', '#ifndef NAME_H\n#define NAME_H\n\n#endif // NAME_H'],
]

function acPopupEl() { return $('acPopup') }
function acPopupOpen() { const el = acPopupEl(); return !!el && !el.hidden && acItems.length > 0 }
function acClose() {
  const el = acPopupEl(); if (el) el.hidden = true
  acItems = []; acIndex = 0; acRange = null
}

function acCandidates(prefix, mode) {
  const out = [], seen = new Set()
  const add = (text, kind, detail = '') => {
    if (!text || seen.has(text)) return
    seen.add(text); out.push({ text, kind, detail })
  }
  if (mode === 'directive') {
    for (const [d, det] of AC_DIRECTIVES) add(d, 'directive', det)
  } else if (mode === 'header') {
    for (const [h, det] of AC_HEADERS) add(h, 'header', det)
    // Local project headers, e.g. "neon_game.h"
    for (const p of (info?.files || [])) {
      const base = p.split('/').pop()
      if (/\.(h|hpp|hh|hxx)$/i.test(base)) add('"' + base + '"', 'header', p)
    }
    if (active?.path?.startsWith('src/')) {
      for (const t of tabs.values()) {
        if (/^src\/[^/]+\.(h|hpp|hh|hxx)$/i.test(t.path)) add('"' + t.path.split('/').pop() + '"', 'header', t.path)
      }
    }
  } else {
    for (const k of AC_KEYWORDS) add(k, 'keyword')
    for (const t of AC_TYPES) add(t, 'type')
    for (const s of AC_STD) add(s, 'std')
    for (const f of AC_CFUNCS) add(f, 'function')
    for (const n of AC_NEON) add(n, 'Neon API')
    for (const [name, body] of AC_SNIPPETS) add(name, 'snippet', body.split('\n')[0])
    // Words already used in open files (identifiers, types, functions)
    const wordRe = /[A-Za-z_][A-Za-z0-9_]*/g
    const collect = text => { let m; while ((m = wordRe.exec(text))) { if (m[0].length >= 2) add(m[0], 'in file') } }
    collect(editor.value)
    for (const t of tabs.values()) if (t !== active && isCppFile(t.path)) collect(t.text || '')
    const headerTab = tabs.get('src/neon_game.h')
    if (headerTab) collect(headerTab.text || '')
  }
  const needle = prefix.toLowerCase()
  const starts = out.filter(c => c.text.toLowerCase().startsWith(needle))
  const rest = out.filter(c => !c.text.toLowerCase().startsWith(needle) && c.text.toLowerCase().includes(needle))
  return [...starts, ...rest].slice(0, 12)
}

function acContext() {
  if (!active || !isCppFile(active.path) || editor.readOnly) return null
  const pos = editor.selectionStart
  if (pos !== editor.selectionEnd) return null
  const text = editor.value
  const lineStart = text.lastIndexOf('\n', pos - 1) + 1
  const before = text.slice(lineStart, pos)
  // Inside #include <...> or #include "..." ?
  const inc = before.match(/#\s*include\s*(<|")([A-Za-z0-9_.\-]*)$/)
  if (inc) {
    const start = pos - inc[2].length
    return { mode: 'header', prefix: inc[2], start, end: pos, quote: inc[1] }
  }
  // Preprocessor directive word, e.g. "#incl"
  const dir = before.match(/#([A-Za-z_]*)$/)
  if (dir && /^\s*#/.test(before)) {
    return { mode: 'directive', prefix: '#' + dir[1], start: lineStart + before.indexOf('#'), end: pos }
  }
  const word = before.match(/[A-Za-z_][A-Za-z0-9_]*$/)
  if (word) return { mode: 'word', prefix: word[0], start: pos - word[0].length, end: pos }
  return null
}

function acPosition() {
  const pos = acRange ? acRange.start : editor.selectionStart
  const before = editor.value.slice(0, pos)
  const lines = before.split('\n')
  const line = lines.length - 1
  const colChars = lines.at(-1).replace(/\t/g, '    ').length
  const cs = getComputedStyle(editor)
  const charW = parseFloat(cs.fontSize) * 0.6 || 7.8
  const lineH = 22
  let x = 56 + 10 + colChars * charW - editor.scrollLeft
  let y = 12 + (line + 1) * lineH - editor.scrollTop
  const shell = editorShell.getBoundingClientRect()
  const maxX = Math.max(8, shell.width - 92 - 348)
  x = Math.max(64, Math.min(x, maxX))
  if (y > shell.height - 290) y = Math.max(8, 12 + line * lineH - editor.scrollTop - 272)
  return { x, y }
}

function acRender() {
  const el = acPopupEl(); if (!el) return
  el.replaceChildren()
  acItems.forEach((item, i) => {
    const row = document.createElement('div')
    row.className = 'ac-item' + (i === acIndex ? ' selected' : '')
    row.setAttribute('role', 'option')
    const txt = document.createElement('span'); txt.className = 'ac-text'; txt.textContent = item.text
    const kind = document.createElement('span'); kind.className = 'ac-kind'; kind.textContent = item.kind
    row.append(txt, kind)
    if (item.detail) row.title = item.detail
    row.addEventListener('mousedown', ev => { ev.preventDefault(); acIndex = i; acAccept() })
    row.addEventListener('mouseenter', () => { acIndex = i; acPaintSelection() })
    el.append(row)
  })
  const foot = document.createElement('div'); foot.className = 'ac-foot'
  foot.textContent = 'Tab / Enter / click to insert · ↑↓ to choose · Esc to close'
  el.append(foot)
  const { x, y } = acPosition()
  el.style.left = x + 'px'; el.style.top = y + 'px'
  el.hidden = false
}

function acPaintSelection() {
  const el = acPopupEl(); if (!el) return
  el.querySelectorAll('.ac-item').forEach((row, i) => row.classList.toggle('selected', i === acIndex))
}

function acMove(dir) {
  if (!acItems.length) return
  acIndex = (acIndex + dir + acItems.length) % acItems.length
  acPaintSelection()
  const el = acPopupEl()
  const row = el?.querySelectorAll('.ac-item')[acIndex]
  row?.scrollIntoView({ block: 'nearest' })
}

function acAccept() {
  const item = acItems[acIndex]
  if (!item || !acRange) { acClose(); return }
  const snippet = AC_SNIPPETS.find(s => s[0] === item.text && item.kind === 'snippet')
  let insert = snippet ? snippet[1] : item.text
  let caretOffset = insert.length
  if (snippet) {
    const hole = insert.indexOf('\n    \n')
    if (hole >= 0) caretOffset = hole + 5
  }
  const { start, end } = acRange
  acClose()
  editor.setRangeText(insert, start, end, 'end')
  if (snippet && caretOffset !== insert.length) editor.setSelectionRange(start + caretOffset, start + caretOffset)
  editor.oninput()
}

function updateAutocomplete() {
  const ctx = acContext()
  if (!ctx) { acClose(); return }
  const items = acCandidates(ctx.prefix, ctx.mode)
  if (!items.length) { acClose(); return }
  acRange = { start: ctx.start, end: ctx.end, mode: ctx.mode, quote: ctx.quote }
  // In header mode keep the full <...> / "..." replacement range:
  // the typed prefix sits between the brackets, accepting replaces it.
  acItems = items; acIndex = 0
  acRender()
}

function scheduleAutocomplete() {
  clearTimeout(acTimer)
  acTimer = setTimeout(updateAutocomplete, 60)
}

/* ---- Live C/C++ syntax checker ---- */
const AC_KNOWN_HEADERS = new Set(AC_HEADERS.map(h => h[0].slice(1, -1)))
const AC_KNOWN_DIRECTIVES = new Set(['include', 'define', 'undef', 'if', 'ifdef', 'ifndef', 'elif', 'else', 'endif', 'error', 'warning', 'pragma', 'line'])

function checkCppSyntax(text, path) {
  const out = []
  const lines = text.split('\n')
  const stack = [] // {ch, line, col}
  let inBlockComment = false, blockCommentLine = 0, blockCommentCol = 0
  const push = (line, col, severity, message, length = 1) =>
    out.push({ path, line, column: col, severity, message, length, hint: '' })
  const CLOSE_FOR = { ')': '(', ']': '[', '}': '{' }
  let prevSignificant = '' // last non-space char of previous code line (for ';' heuristic)
  for (let li = 0; li < lines.length; li++) {
    const raw = lines[li]
    const lineNo = li + 1
    const trimmed = raw.trim()
    // Preprocessor checks
    if (!inBlockComment && trimmed.startsWith('#')) {
      const m = trimmed.match(/^#\s*([A-Za-z_]+)?\s*(.*)$/)
      const directive = m?.[1] || ''
      if (directive && !AC_KNOWN_DIRECTIVES.has(directive)) {
        const col = raw.indexOf(directive) + 1
        push(lineNo, col, 'error', `Unknown preprocessor directive '#${directive}'. Did you mean #include, #define or #pragma?`, directive.length + 1)
      } else if (directive === 'include') {
        const rest = (m?.[2] || '').trim()
        const inc = rest.match(/^(<[^>\n]*>|"[^"\n]*")/)
        if (!inc) {
          const col = raw.indexOf('include') + 1
          push(lineNo, col, 'error', 'Expected a header after #include, like #include <cstdio> or #include "neon_game.h"', 7)
        } else {
          const name = inc[1].slice(1, -1)
          const isAngle = inc[1].startsWith('<')
          const localExists = !isAngle || [...tabs.keys()].some(p => p.endsWith('/' + name) || p === 'src/' + name)
          if (isAngle && !AC_KNOWN_HEADERS.has(name) && !localExists) {
            const col = raw.indexOf('<') + 1
            push(lineNo, col, 'warning', `Unknown header <${name}>. Check the spelling or add the header to the project.`, name.length + 2)
          }
        }
      }
      continue
    }
    // Tokenize the line, skipping strings / char literals / comments.
    let i = 0, lineHasCode = false, lastCodeChar = '', lastCodeCol = 0
    while (i < raw.length) {
      const ch = raw[i], next = raw[i + 1] || ''
      if (inBlockComment) {
        if (ch === '*' && next === '/') { inBlockComment = false; i += 2 } else i++
        continue
      }
      if (ch === '/' && next === '*') { inBlockComment = true; blockCommentLine = lineNo; blockCommentCol = i + 1; i += 2; continue }
      if (ch === '/' && next === '/') break
      if (ch === '"' || ch === "'") {
        const quote = ch, startCol = i + 1
        i++
        let closed = false
        while (i < raw.length) {
          if (raw[i] === '\\') { i += 2; continue }
          if (raw[i] === quote) { closed = true; i++; break }
          i++
        }
        if (!closed) {
          push(lineNo, startCol, 'error', quote === '"' ? 'Unterminated string literal — missing closing "' : "Unterminated character literal — missing closing '", Math.max(1, raw.length - startCol + 1))
        }
        lineHasCode = true; lastCodeChar = quote; lastCodeCol = startCol
        continue
      }
      if ('([{'.includes(ch)) { stack.push({ ch, line: lineNo, col: i + 1 }); lineHasCode = true; lastCodeChar = ch; lastCodeCol = i + 1; i++; continue }
      if (')]}'.includes(ch)) {
        const open = stack.pop()
        if (!open || open.ch !== CLOSE_FOR[ch]) {
          push(lineNo, i + 1, 'error', open ? `Mismatched '${ch}' — this closes '${open.ch}' opened on line ${open.line}` : `Unexpected '${ch}' with no matching opening bracket`, 1)
        }
        lineHasCode = true; lastCodeChar = ch; lastCodeCol = i + 1; i++; continue
      }
      if (!/\s/.test(ch)) { lineHasCode = true; lastCodeChar = ch; lastCodeCol = i + 1 }
      i++
    }
    // Missing-semicolon heuristic: previous code line ended with a word,
    // number, ')' or ']' (not '{', '}', ';', ':' ...) and this line is not a
    // continuation (operators, '.', '->', another statement start handled by
    // common cases). Only flag when both lines look like statements.
    if (lineHasCode && prevSignificant && /[\w)\]]/.test(prevSignificant.ch)) {
      const first = trimmed[0] || ''
      const looksLikeContinuation = /^[+\-*/%=<>!&|^~?:.,)\]}]/.test(first) || trimmed.startsWith('->')
      const prevLooksComplete = !/^(if|for|while|switch|else|catch)\b/.test(prevSignificant.lineText)
      if (!looksLikeContinuation && prevLooksComplete) {
        push(prevSignificant.line, prevSignificant.col, 'warning', "Possible missing ';' at the end of this statement", 1)
      }
    }
    if (lineHasCode) prevSignificant = { ch: lastCodeChar, col: lastCodeCol, line: lineNo, lineText: trimmed }
    else if (trimmed) prevSignificant = prevSignificant // comment-only line: keep previous
    if (!trimmed) prevSignificant = prevSignificant
  }
  if (inBlockComment) push(blockCommentLine, blockCommentCol, 'error', 'Unterminated block comment — missing closing */', 2)
  for (const open of stack) {
    const close = { '(': ')', '[': ']', '{': '}' }[open.ch]
    push(open.line, open.col, 'error', `Unclosed '${open.ch}' — expected '${close}'`, 1)
  }
  return out.slice(0, 60)
}

function scheduleSyntaxCheck() {
  clearTimeout(syntaxTimer)
  syntaxTimer = setTimeout(() => {
    if (!active || !isCppFile(active.path)) {
      if (liveDiagnostics.length) { liveDiagnostics = []; showProblems() }
      return
    }
    const next = checkCppSyntax(editor.value, active.path)
    const same = next.length === liveDiagnostics.length &&
      next.every((d, i) => d.line === liveDiagnostics[i].line && d.column === liveDiagnostics[i].column && d.message === liveDiagnostics[i].message)
    if (same) return
    liveDiagnostics = next
    showProblems()
  }, 350)
}

/* Find & Replace */
function openFindBar(showReplace) {
  $('findBar').hidden = false
  $('replaceRow').hidden = !showReplace
  const sel = editor.value.slice(editor.selectionStart, editor.selectionEnd)
  if (sel && !sel.includes('\n')) $('findText').value = sel
  $('findText').focus()
  $('findText').select()
  updateFindCount()
}

function findIndices(query) {
  if (!query) return []
  const text = findCaseSensitive ? editor.value : editor.value.toLowerCase()
  const needle = findCaseSensitive ? query : query.toLowerCase()
  const out = []
  let idx = 0
  while ((idx = text.indexOf(needle, idx)) >= 0) {
    out.push(idx)
    idx += Math.max(1, needle.length)
    if (out.length > 5000) break
  }
  return out
}

function updateFindCount() {
  const q = $('findText').value
  if (!q) { $('findResult').textContent = ''; return }
  const hits = findIndices(q)
  if (!hits.length) { $('findResult').textContent = '0 / 0'; return }
  const cur = hits.findIndex(i => i >= editor.selectionStart)
  $('findResult').textContent = `${cur >= 0 ? cur + 1 : 1} / ${hits.length}`
}

function findMatch(backward) {
  const q = $('findText').value
  if (!q) return
  const hits = findIndices(q)
  if (!hits.length) { $('findResult').textContent = '0 / 0'; return }
  let idx
  if (backward) {
    idx = [...hits].reverse().find(i => i < editor.selectionStart)
    if (idx === undefined) idx = hits.at(-1)
  } else {
    idx = hits.find(i => i >= editor.selectionEnd)
    if (idx === undefined) idx = hits[0]
  }
  editor.setSelectionRange(idx, idx + q.length)
  const prefix = editor.value.slice(0, idx)
  editor.scrollTop = Math.max(0, (prefix.split('\n').length - 1) * 22 - editor.clientHeight / 2)
  updateCursor()
  scroll()
  $('findResult').textContent = `${hits.indexOf(idx) + 1} / ${hits.length}`
}

$('findText').oninput = updateFindCount
$('findCase').onclick = () => {
  findCaseSensitive = !findCaseSensitive
  $('findCase').classList.toggle('active', findCaseSensitive)
  updateFindCount()
}
$('findNext').onclick = () => findMatch(false)
$('findPrev').onclick = () => findMatch(true)
$('findClose').onclick = () => { $('findBar').hidden = true; editor.focus() }
$('replaceOne').onclick = () => {
  const q = $('findText').value
  if (!q || editor.readOnly) return
  const sel = editor.value.slice(editor.selectionStart, editor.selectionEnd)
  const eq = findCaseSensitive ? sel === q : sel.toLowerCase() === q.toLowerCase()
  if (eq) {
    editor.setRangeText($('replaceText').value, editor.selectionStart, editor.selectionEnd, 'end')
    editor.oninput()
  }
  findMatch(false)
}
$('replaceAll').onclick = () => {
  const q = $('findText').value
  if (!q || editor.readOnly) return
  const hits = findIndices(q)
  if (!hits.length) return
  const esc = q.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')
  const re = new RegExp(esc, findCaseSensitive ? 'g' : 'gi')
  editor.value = editor.value.replace(re, $('replaceText').value)
  editor.oninput()
  toast(`Replaced ${hits.length} occurrences`, 'ok')
  updateFindCount()
}
$('findBar').onkeydown = event => {
  if (event.key === 'Escape') $('findClose').click()
  if (event.key === 'Enter' && event.target === $('findText')) findMatch(event.shiftKey)
  if (event.key === 'Enter' && event.target === $('replaceText')) $('replaceOne').click()
}

/* Panes */
function switchPane(id) {
  levelMode = false
  $('levelBtn').classList.remove('active')
  const modelViewport = id === 'scene' && (!scene || active === modelTab)
  if (modelViewport) id = 'studio'
  pane = id
  $('saveImage').hidden = id !== 'scene' && id !== 'studio'
  $('cursor').hidden = id !== 'code' || !active
  $('langFoot').hidden = id !== 'code' || !active
  for (const article of document.querySelectorAll('#workspaceBody > article')) article.hidden = article.id !== id
  for (const b of document.querySelectorAll('[data-pane]')) b.classList.toggle('active', b.dataset.pane === (modelViewport ? 'scene' : id))
  if (id === 'code') {
    updateWelcome()
    editor.readOnly = !active
    if (active) { highlight(); editor.focus() }
  }
  if (id === 'scene') draw('frame')
  if (id === 'studio' && !playing) run(() => studio('refresh'))()
  if (id !== 'studio' && playing) run(() => studio('pause'))()
  if (id === 'mcp') renderMcpTools()
  if (id === 'profiler') run(refreshProfiler)()
  if (id === 'triggers') run(() => loadTriggers())()
  if (id === 'triggers') run(() => loadDialogue())()
  if (id === 'npcs') run(initNpcPane)()
  if (id === 'playtest') run(runPlaytest)()
  if (id === 'ai') initAiPane()
  if (id === 'director') run(initDirectorPane)()
  if (id === 'gameplay') run(initGameplayPane)()
  if (id === 'plugins') run(initPluginsPane)()
  if (id === 'shadergraph') run(initShaderGraphPane)()
  if (id === 'speech') run(initSpeechPane)()
  if (id === 'streaming') run(initStreamingPane)()
  if (id === 'traffic') run(initTrafficPane)()
  if (id === 'characters') run(initCharacterPane)()
  if (id === 'triggers' && typeof initDebuggerPane === 'function') run(initDebuggerPane)()
  inspector()
  renderF3()
}

/* Inspector Builders (Collapsible Accordion Sections + Colored XYZ Inputs) */
function insSection(title, key = title, defaultOpen = true) {
  const sec = document.createElement('div')
  const isOpen = defaultOpen ? !collapsedSections.has(key) : collapsedSections.has('open:' + key)
  sec.className = 'ins-section' + (isOpen ? ' open' : '')
  const head = document.createElement('button')
  head.type = 'button'
  head.className = 'ins-title'
  const span = document.createElement('span')
  span.textContent = title
  head.append(span, chevronSvg())
  head.onclick = () => {
    const nowOpen = sec.classList.toggle('open')
    if (defaultOpen) {
      if (nowOpen) collapsedSections.delete(key)
      else collapsedSections.add(key)
    } else {
      if (nowOpen) collapsedSections.add('open:' + key)
      else collapsedSections.delete('open:' + key)
    }
  }
  const body = document.createElement('div')
  body.className = 'ins-body'
  sec.append(head, body)
  sec._body = body
  sec.add = (...nodes) => body.append(...nodes)
  return sec
}

function axisInput(axis, value, step, title, onChange, min = undefined) {
  const wrap = document.createElement('div')
  wrap.className = `axis-wrap ax-${axis}`
  const inp = document.createElement('input')
  inp.type = 'number'
  inp.step = String(step)
  if (min !== undefined) inp.min = String(min)
  inp.value = Number(value).toFixed(step < 0.1 ? 2 : 1)
  inp.title = title
  inp.onchange = run(() => onChange(Number(inp.value)))
  wrap.append(inp)
  return wrap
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
  const fmt = v => Number(v).toFixed(step < 0.01 ? 4 : step < 0.1 ? 2 : 1)
  readout.textContent = fmt(value)
  input.oninput = () => { readout.textContent = fmt(input.value) }
  input.onchange = run(() => onChange(Number(input.value)))
  row.append(name, input, readout)
  return row
}

const toggleChip = (label, on, onClick) => button(label, onClick, on, 'ins-chip')
const rgbToHex = rgb => '#' + rgb.map(v => Math.round(Math.max(0, Math.min(1, v)) * 255).toString(16).padStart(2, '0')).join('')
const hexToRgb = hex => [parseInt(hex.slice(1, 3), 16) / 255, parseInt(hex.slice(3, 5), 16) / 255, parseInt(hex.slice(5, 7), 16) / 255]

const levelBuilderText = doc => doc ? JSON.stringify(doc, null, 2) + '\n' : ''
const levelBuilderDirty = () => (configDoc && levelBuilderText(configDoc) !== configBaseline)
  || (levelDoc && levelBuilderText(levelDoc) !== levelBaseline)
const dirtyLevelTab = path => {
  const tab = tabs.get(path)
  return tab && tab.text !== tab.original ? tab : null
}

async function openLevelBuilder() {
  if (!info.files.includes('level.neon.json') || !info.files.includes('game.neon.json')) await actions.newGame()
  if (levelBuilderDirty()) {
    levelMode = true
    if (shell.classList.contains('no-inspector')) actions.toggleInspector()
    $('levelBtn').classList.add('active')
    inspector()
    return
  }
  const loadBuilderFile = async path => {
    const tab = dirtyLevelTab(path)
    const text = tab ? tab.text : await invoke('open_file', { path })
    return { text, original: tab ? tab.original : text }
  }
  const level = await loadBuilderFile('level.neon.json')
  const config = await loadBuilderFile('game.neon.json')
  levelOriginal = level.original
  levelDoc = JSON.parse(level.text)
  configOriginal = config.original
  configDoc = JSON.parse(config.text)
  levelMode = true
  if (shell.classList.contains('no-inspector')) actions.toggleInspector()
  $('levelBtn').classList.add('active')
  inspector()
  levelBaseline = levelBuilderText(levelDoc)
  configBaseline = levelBuilderText(configDoc)
}

async function saveLevelAndConfig(playAfter = false) {
  const pending = [
    ['game.neon.json', configDoc, configOriginal],
    ['level.neon.json', levelDoc, levelOriginal],
  ].filter(([, doc]) => doc)
    .map(([path, doc, orig]) => ({ path, text: levelBuilderText(doc), orig }))
  const conflicts = pending.filter(({ path }) => dirtyLevelTab(path))
  if (conflicts.length) {
    throw Error(`Cannot save builder changes while ${conflicts.map(({ path }) => path).join(' and ')} has unsaved editor changes. Save or discard that tab first.`)
  }
  const writeIfChanged = async ({ path, text, orig }) => {
    if (text === orig) return orig
    await invoke('save_file', { path, original: orig, text })
    const tab = tabs.get(path)
    if (tab) { tab.original = tab.text = text; if (active === tab) editor.value = text; tabBar() }
    return text
  }
  for (const item of pending) {
    const saved = await writeIfChanged(item)
    if (item.path === 'game.neon.json') { configOriginal = saved; configBaseline = item.text }
    else { levelOriginal = saved; levelBaseline = item.text }
  }
  status('Saved game rules & level')
  toast('Saved game rules & level', 'ok')
  if (playAfter) {
    if (model?.session) await studio('stop')
    await actions.play()
  }
}

function renderLevelInspector(panel) {
  const heading = document.createElement('h2')
  heading.textContent = 'Game & Level Builder'
  panel.replaceChildren(heading)

  const act = insSection('Publish & Export', 'lvl-act')
  const row = document.createElement('div')
  row.className = 'ins-grid-2'
  row.append(
    button('Save Level', () => saveLevelAndConfig(false), false, 'ins-chip'),
    button('Save & Play', () => saveLevelAndConfig(true), false, 'play-btn'),
  )
  act.add(row, button('Export Standalone…', actions.exportExe, false, 'accent-outline'))
  panel.append(act)

  if (configDoc) {
    const rules = insSection('Game Rules', 'lvl-rules')
    const seedRow = document.createElement('div')
    seedRow.className = 'ins-field'
    const seedLbl = document.createElement('span'); seedLbl.textContent = 'World Seed'
    const seedInp = document.createElement('input')
    seedInp.type = 'number'; seedInp.step = '1'; seedInp.value = configDoc.seed ?? 421337
    seedInp.onchange = () => { configDoc.seed = Math.max(0, Math.round(Number(seedInp.value))); if (levelDoc) levelDoc.seed = configDoc.seed }
    const randSeed = button('Roll', () => {
      const next = Math.floor(Math.random() * 999999) + 1
      configDoc.seed = next; seedInp.value = next; if (levelDoc) levelDoc.seed = next
    }, false, 'ins-chip')
    seedRow.append(seedLbl, seedInp, randSeed)
    rules.add(seedRow)
    for (const [key, label, min, max, step] of [
      ['speed', 'Run Speed', 1, 30, 0.5], ['sprint_mult', 'Sprint ×', 1, 3, 0.05],
      ['jump', 'Jump Force', 2, 25, 0.5], ['max_jumps', 'Max Jumps', 1, 4, 1],
      ['gravity', 'Gravity', 1, 60, 1], ['lives', 'Lives', 1, 20, 1],
      ['friction', 'Friction', 0, 30, 0.5], ['pickup_radius', 'Pickup Rad', 0.2, 4, 0.05],
      ['pickup_value', 'Pickup Pts', 1, 200, 1], ['goal_radius', 'Goal Rad', 0.5, 8, 0.25],
      ['prop_count', 'Seed Props', 0, 40, 1], ['time_limit', 'Time (s)', 10, 600, 5],
    ]) rules.add(sliderField(label, min, max, step, configDoc[key] ?? min, v => { configDoc[key] = v }))
    rules.add(toggleChip((configDoc.sound_enabled ?? true) ? 'Audio FX: ON' : 'Audio FX: OFF', configDoc.sound_enabled ?? true,
      () => { configDoc.sound_enabled = !(configDoc.sound_enabled ?? true); inspector() }))
    panel.append(rules)

    const camSec = insSection('Camera Rig', 'lvl-cam', false)
    camSec.add(
      sliderField('Distance', 3, 20, 0.2, configDoc.cam_distance ?? 6.8, v => { configDoc.cam_distance = v }),
      sliderField('Pitch', 0.08, 1.2, 0.02, configDoc.cam_pitch ?? 0.38, v => { configDoc.cam_pitch = v }),
      sliderField('FOV (°)', 38, 100, 1, configDoc.cam_fov_deg ?? 54, v => { configDoc.cam_fov_deg = v }),
    )
    panel.append(camSec)

    const envSec = insSection('Environment & Post-FX', 'lvl-env', false)
    const atmoRow = document.createElement('div'); atmoRow.className = 'ins-field'
    const atmoLbl = document.createElement('span'); atmoLbl.textContent = 'Mood'
    const atmoSel = document.createElement('select')
    for (const [id, lbl] of [['golden_hour', 'Golden Hour'], ['high_noon', 'High Noon'], ['cyber_dusk', 'Cyber Dusk'], ['midnight', 'Midnight']]) atmoSel.add(new Option(lbl, id))
    atmoSel.value = configDoc.atmosphere || 'golden_hour'
    atmoSel.onchange = () => { configDoc.atmosphere = atmoSel.value }
    atmoRow.append(atmoLbl, atmoSel)
    const qualRow = document.createElement('div'); qualRow.className = 'ins-field'
    const qualLbl = document.createElement('span'); qualLbl.textContent = 'Quality'
    const qualSel = document.createElement('select')
    for (const [id, lbl] of [['low', 'Low'], ['medium', 'Medium'], ['high', 'High'], ['very_high', 'Very High'], ['extra_high', 'Extra High']]) qualSel.add(new Option(lbl, id))
    qualSel.value = configDoc.quality || 'high'
    qualSel.onchange = () => { configDoc.quality = qualSel.value }
    qualRow.append(qualLbl, qualSel)
    envSec.add(atmoRow, qualRow)
    for (const [key, label, min, max, step, def] of [
      ['sun_elevation', 'Sun Elev', 6, 85, 1, 34], ['sun_azimuth', 'Sun Azim', -180, 180, 5, -42],
      ['sun_intensity', 'Sun Power', 0.2, 5.0, 0.1, 2.35], ['exposure', 'Exposure', 0.25, 2.0, 0.05, 0.78],
      ['bloom', 'Bloom', 0.0, 1.4, 0.05, 0.36], ['fog_density', 'Fog', 0.0, 0.012, 0.0005, 0.00045],
      ['vignette', 'Vignette', 0.0, 0.75, 0.05, 0.22], ['contrast', 'Contrast', 0.8, 1.35, 0.02, 1.06],
      ['saturation', 'Saturation', 0.2, 1.8, 0.05, 1.10],
    ]) envSec.add(sliderField(label, min, max, step, configDoc[key] ?? def, v => { configDoc[key] = v }))
    const eTog = document.createElement('div'); eTog.className = 'ins-row'
    for (const [k, lbl] of [['clouds', 'Clouds'], ['reflections', 'Reflect'], ['fxaa', 'FXAA'], ['anamorphic', 'Flare']]) {
      const on = configDoc[k] ?? true
      eTog.append(toggleChip(lbl, on, () => { configDoc[k] = !on; inspector() }))
    }
    envSec.add(eTog)
    panel.append(envSec)
  }

  if (levelDoc) {
    const sp = insSection('Spawn & Goal Portal', 'lvl-spawn')
    levelDoc.spawn = levelDoc.spawn || [0, 0.9, 6]
    const spLbl = document.createElement('div'); spLbl.className = 'ins-field'
    const spS = document.createElement('span'); spS.textContent = 'Spawn'
    const spGrid = document.createElement('div'); spGrid.className = 'ins-grid-3'; spGrid.style.flex = '1'
    for (let a = 0; a < 3; a++) spGrid.append(axisInput(a, levelDoc.spawn[a], 0.2, 'Spawn ' + 'XYZ'[a], v => { levelDoc.spawn[a] = v }))
    spLbl.append(spS, spGrid)
    sp.add(spLbl)
    const hasGoal = Array.isArray(levelDoc.goal)
    sp.add(toggleChip(hasGoal ? 'Goal Portal: ON' : 'Goal Portal: OFF (Collect All)', hasGoal, () => {
      levelDoc.goal = hasGoal ? null : [0, 3.8, -11.5]; inspector()
    }))
    if (hasGoal) {
      const gl = document.createElement('div'); gl.className = 'ins-field'
      const gs = document.createElement('span'); gs.textContent = 'Goal'
      const gg = document.createElement('div'); gg.className = 'ins-grid-3'; gg.style.flex = '1'
      for (let a = 0; a < 3; a++) gg.append(axisInput(a, levelDoc.goal[a], 0.5, 'Goal ' + 'XYZ'[a], v => { levelDoc.goal[a] = v }))
      gl.append(gs, gg)
      sp.add(gl)
    }
    panel.append(sp)

    levelDoc.lights = levelDoc.lights || []
    const lightsSec = insSection(`Point Lights (${levelDoc.lights.length})`, 'lvl-lights', false)
    lightsSec.add(button('＋ Add Light', () => {
      levelDoc.lights.push({ position: [0, 3.2, 0], color: [0.2, 0.9, 1.0], intensity: 10.0, radius: 13.0 }); inspector()
    }, false, 'ins-chip'))
    levelDoc.lights.forEach((lt, i) => {
      const card = document.createElement('div'); card.className = 'ins-card'
      const top = document.createElement('div'); top.className = 'ins-row'
      const lbl = document.createElement('strong'); lbl.textContent = `Light #${i + 1}`; lbl.style.fontSize = '11px'
      const pick = document.createElement('input'); pick.type = 'color'; pick.value = rgbToHex(lt.color || [0.2, 0.9, 1.0])
      pick.onchange = () => { lt.color = hexToRgb(pick.value) }
      const del = button('×', () => { levelDoc.lights.splice(i, 1); inspector() }, false, 'ins-danger')
      del.style.marginLeft = 'auto'
      top.append(lbl, pick, del)
      const pRow = document.createElement('div'); pRow.className = 'ins-grid-3'
      lt.position = lt.position || [0, 3.2, 0]
      for (let a = 0; a < 3; a++) pRow.append(axisInput(a, lt.position[a], 0.5, 'Pos ' + 'XYZ'[a], v => { lt.position[a] = v }))
      card.append(top, pRow,
        sliderField('Power', 1, 40, 0.5, lt.intensity ?? 10.0, v => { lt.intensity = v }),
        sliderField('Radius', 2, 40, 1, lt.radius ?? 13.0, v => { lt.radius = v }))
      lightsSec.add(card)
    })
    panel.append(lightsSec)

    levelDoc.blocks = levelDoc.blocks || []
    const blocks = insSection(`Platforms (${levelDoc.blocks.length})`, 'lvl-blocks', false)
    blocks.add(button('＋ Add Platform', () => {
      levelDoc.blocks.push({ center: [0, 0.8, 0], size: [2.5, 0.8, 2.5], kind: 'solid', pattern: 'brushed_metal' }); inspector()
    }, false, 'ins-chip'))
    const patOpts = [['', 'Default'], ['solid', 'Solid'], ['grid_tile', 'Sci-Fi Grid'], ['brushed_metal', 'Brushed Metal'], ['asphalt', 'Wet Asphalt'], ['carbon_weave', 'Carbon Fiber'], ['marble', 'Marble']]
    levelDoc.blocks.forEach((b, i) => {
      const card = document.createElement('div'); card.className = 'ins-card'
      const top = document.createElement('div'); top.className = 'ins-row'
      const lbl = document.createElement('strong'); lbl.textContent = '#' + (i + 1); lbl.style.fontSize = '11px'
      const kindSel = document.createElement('select'); kindSel.style.padding = '2px 5px'; kindSel.style.fontSize = '11px'
      for (const k of ['solid', 'moving', 'bounce', 'checkpoint', 'hazard']) kindSel.add(new Option(k, k))
      kindSel.value = b.kind || 'solid'; kindSel.onchange = () => { b.kind = kindSel.value; inspector() }
      const dup = button('Dup', () => {
        const copy = JSON.parse(JSON.stringify(b)); copy.center[0] = Number(copy.center[0]) + 2.5
        levelDoc.blocks.splice(i + 1, 0, copy); inspector()
      }, false, 'ins-chip')
      dup.style.marginLeft = 'auto'
      const del = button('×', () => { levelDoc.blocks.splice(i, 1); inspector() }, false, 'ins-danger')
      top.append(lbl, kindSel, dup, del)
      const cRow = document.createElement('div'); cRow.className = 'ins-grid-3'
      const sRow = document.createElement('div'); sRow.className = 'ins-grid-3'
      for (let a = 0; a < 3; a++) {
        cRow.append(axisInput(a, b.center[a], 0.2, 'Center ' + 'XYZ'[a], v => { b.center[a] = v }))
        sRow.append(axisInput(a, b.size[a], 0.2, 'Size ' + 'XYZ'[a], v => { b.size[a] = Math.max(0.2, v) }, 0.2))
      }
      const matRow = document.createElement('div'); matRow.className = 'ins-row'
      const patSel = document.createElement('select'); patSel.style.flex = '1'; patSel.style.fontSize = '11px'
      for (const [id, pl] of patOpts) patSel.add(new Option(pl, id))
      patSel.value = b.pattern || ''; patSel.onchange = () => { if (patSel.value) b.pattern = patSel.value; else delete b.pattern }
      const cPick = document.createElement('input'); cPick.type = 'color'; cPick.value = b.color ? rgbToHex(b.color) : '#4f6582'
      cPick.onchange = () => { b.color = hexToRgb(cPick.value) }
      matRow.append(patSel, cPick)
      card.append(top, cRow, sRow, matRow,
        sliderField('Clearcoat', 0, 1, 0.05, b.clearcoat ?? 0, v => { b.clearcoat = v }),
        sliderField('Emissive', 0, 4, 0.1, b.emissive ?? 0, v => { b.emissive = v }))
      if (b.kind === 'moving') {
        const axRow = document.createElement('div'); axRow.className = 'ins-field'
        const axLbl = document.createElement('span'); axLbl.textContent = 'Axis'
        const axSel = document.createElement('select')
        axSel.add(new Option('X', '0')); axSel.add(new Option('Y', '1')); axSel.add(new Option('Z', '2'))
        axSel.value = String(b.move_axis ?? 0); axSel.onchange = () => { b.move_axis = Number(axSel.value) }
        axRow.append(axLbl, axSel)
        card.append(axRow,
          sliderField('Amp', 0.5, 10, 0.5, b.move_amp ?? 3.0, v => { b.move_amp = v }),
          sliderField('Speed', 0.2, 6, 0.2, b.move_speed ?? 1.5, v => { b.move_speed = v }))
      }
      if (b.kind === 'bounce') card.append(sliderField('Bounce', 6, 30, 1, b.bounce_force ?? 15.0, v => { b.bounce_force = v }))
      blocks.add(card)
    })
    panel.append(blocks)

    levelDoc.pickups = levelDoc.pickups || []
    const picks = insSection(`Pickups (${levelDoc.pickups.length})`, 'lvl-picks', false)
    picks.add(button('＋ Add Pickup', () => { levelDoc.pickups.push([0, 1.8, 0]); inspector() }, false, 'ins-chip'))
    levelDoc.pickups.forEach((p, i) => {
      const card = document.createElement('div'); card.className = 'ins-row'
      const g = document.createElement('div'); g.className = 'ins-grid-3'; g.style.flex = '1'
      for (let a = 0; a < 3; a++) g.append(axisInput(a, p[a], 0.2, 'Pickup ' + 'XYZ'[a], v => { p[a] = v }))
      card.append(g, button('×', () => { levelDoc.pickups.splice(i, 1); inspector() }, false, 'ins-danger'))
      picks.add(card)
    })
    panel.append(picks)
  }
}

function inspector() {
  const panel = $('inspector')
  if (!info) return
  if (levelMode) { renderLevelInspector(panel); return }
  const heading = document.createElement('h2')
  heading.textContent = pane === 'studio' ? 'Studio Details' : pane === 'code' ? 'Project Tools' : pane === 'mcp' ? 'MCP Quick Tips' : pane === 'profiler' ? 'Profiler Tips' : pane === 'triggers' ? 'Trigger Logic' : 'Outliner & Details'
  panel.replaceChildren(heading)

  if (pane === 'mcp') {
    const s = insSection('Automation Surface', 'mcp-info')
    const p = document.createElement('div')
    p.className = 'empty-note'
    p.style.padding = '2px 0'
    p.textContent = `${info.tools.length} built-in tools ready. Select any tool on the left to inspect its JSON schema, load a template, and invoke it live against this project.`
    s.add(p, button('Run doctor', async () => { selectMcpTool('doctor'); await runMcpTool() }, false, 'ins-chip'),
      button('Run project_info', async () => { selectMcpTool('project_info'); await runMcpTool() }, false, 'ins-chip'))
    panel.append(s)
    return
  }

  if (pane === 'profiler') {
    const s = insSection('Performance Hints', 'prof-hints')
    const note = document.createElement('div')
    note.className = 'empty-note'
    note.style.padding = '2px 0'
    note.textContent = 'Target 16.6 ms for 60 FPS. Enable Auto Dynamic Res on Radeon 610M / Intel iGPUs so internal render scale drops smoothly during heavy frames while keeping the HUD crisp.'
    s.add(note, button('Refresh Metrics', refreshProfiler, false, 'ins-chip'))
    panel.append(s)
    return
  }

  if (pane === 'triggers') {
    const s = insSection('Quick Presets', 'trig-hints')
    s.add(
      button('Locked Door', () => loadTriggers('locked_door'), false, 'ins-chip'),
      button('Coin Pickup', () => loadTriggers('coin_pickup'), false, 'ins-chip'),
      button('Quest NPC', () => loadTriggers('quest_npc'), false, 'ins-chip'),
      button('Save logic/main.triggers.json', saveTriggers, false, 'accent-outline'),
    )
    panel.append(s)
    return
  }

  if (pane === 'code') {
    const s = insSection('Quick Actions', 'code-act')
    if (hasGame()) {
      for (const path of ['src/game.cpp', 'src/collect.c', 'src/neon_game.h']) {
        if (info.files.includes(path)) s.add(button(path.split('/').pop(), () => open(path), active?.path === path, 'ins-item'))
      }
      s.add(button('Build Game (F7)', () => buildGame(false), false, 'ins-chip'),
        button('Build & Play (F5)', actions.play, false, 'play-btn'),
        button('Export Executable…', actions.exportExe, false, 'accent-outline'),
        button('Install Build Tools', actions.installTools, false, 'ins-chip'))
    } else {
      s.add(button('＋ New Playable Game', actions.newGame, false, 'accent-outline'))
    }
    s.add(button('＋ New Scene', actions.new, false, 'ins-chip'),
      button('＋ New Model', actions.newModel, false, 'ins-chip'),
      button('Game & Level Builder', openLevelBuilder, false, 'ins-chip'))
    panel.append(s)

    const proj = insSection('Workspace', 'code-proj')
    const stats = document.createElement('div')
    stats.className = 'empty-note'
    stats.style.padding = '2px 0'
    stats.textContent = `${info.files.length} files · ${info.cli ? 'Engine CLI ready' : 'CLI not built yet'}`
    proj.add(stats,
      button('Reveal Project Folder', () => invoke('reveal_path', { path: '' }), false, 'ins-chip'),
      button('Switch Project…', actions.openProject, false, 'ins-chip'),
      button('Run Diagnostics', () => task('doctor'), false, 'ins-chip'))
    panel.append(proj)
    return
  }

  if (pane === 'studio') {
    if (!model) return
    const g = model.graphics
    if (model.session) {
      const playSec = insSection('Live Play Controls', 'st-play')
      const rates = document.createElement('div'); rates.className = 'ins-grid-3'
      for (const rate of [0.25, 0.5, 1]) rates.append(button(rate + '×', () => studio('rate', 0, 0, rate), model.rate === rate, 'ins-chip'))
      playSec.add(rates)
      if (model.live_game) {
        const lg = model.live_game
        playSec.add(
          sliderField('Run Speed', 1, 30, 0.5, lg.speed, v => setLiveGame('speed', v)),
          sliderField('Sprint ×', 1, 3, 0.05, lg.sprint_mult, v => setLiveGame('sprint_mult', v)),
          sliderField('Jump', 2, 25, 0.5, lg.jump, v => setLiveGame('jump', v)),
          sliderField('Gravity', 1, 60, 1, lg.gravity, v => setLiveGame('gravity', v)),
          sliderField('Cam Dist', 3, 20, 0.2, lg.cam_distance, v => setLiveGame('cam_distance', v)),
          sliderField('Cam FOV', 38, 100, 1, lg.cam_fov_deg, v => setLiveGame('cam_fov_deg', v)),
        )
      }
      playSec.add(
        button('Save World to Game', saveWorldLook, false, 'accent-outline'),
        button('Restart Run', actions.restart, false, 'ins-chip'),
        button('Stop & Edit', actions.end, false, 'ins-danger'),
      )
      panel.append(playSec)
    } else {
      const outliner = insSection(`Model Outliner (${model.nodes.length})`, 'st-out')
      const topRow = document.createElement('div'); topRow.className = 'ins-grid-2'
      topRow.append(
        button('＋ Model', actions.newModel, false, 'ins-chip'),
        button('Import .glb', async () => {
          const def = info.files.find(f => f.toLowerCase().endsWith('.glb')) || 'assets/model.glb'
          const path = await askInput({ title: 'Import .glb Mesh', sub: 'Path inside the project folder.', value: def, okLabel: 'Import' })
          if (path) return importModel(path)
        }, false, 'ins-chip'),
      )
      outliner.add(topRow)
      model.nodes.forEach((name, i) => outliner.add(button(name, () => studio('select', i), i === model.selected, 'ins-item')))
      const prims = document.createElement('div'); prims.className = 'ins-row'
      for (const kind of info.primitives) prims.append(button('＋' + kind, () => studio(kind), false, 'ins-chip'))
      const ops = document.createElement('div'); ops.className = 'ins-grid-2'
      ops.append(
        button('Duplicate', () => studio('duplicate'), false, 'ins-chip'),
        button('Delete', () => studio('remove'), false, 'ins-danger'),
        button('Export OBJ', () => studio('export'), false, 'ins-chip'),
        button('Capture PNG', () => studio('capture'), false, 'ins-chip'),
      )
      outliner.add(prims, ops)
      panel.append(outliner)

      if (model.node) {
        const n = model.node
        const tf = insSection('Transform', 'st-tf')
        for (const prop of ['position', 'scale']) {
          const lbl = document.createElement('div'); lbl.className = 'ins-field'
          const sp = document.createElement('span'); sp.textContent = prop === 'position' ? 'Position' : 'Scale'
          const grid = document.createElement('div'); grid.className = 'ins-grid-3'; grid.style.flex = '1'
          for (let a = 0; a < 3; a++) grid.append(axisInput(a, n[prop][a], prop === 'scale' ? 0.1 : 0.2, `${prop} ${'XYZ'[a]}`, v => updateNode(prop, a, v)))
          lbl.append(sp, grid)
          tf.add(lbl)
        }
        const visRow = document.createElement('div'); visRow.className = 'ins-row'
        visRow.append(
          toggleChip(n.visible ? 'Visible: ON' : 'Visible: OFF', n.visible, () => updateNode('visible', 0, n.visible ? 0 : 1)),
          button('Scale +', () => studio('scale', 0, 0, 1.15), false, 'ins-chip'),
          button('Scale −', () => studio('scale', 0, 0, 0.87), false, 'ins-chip'),
        )
        tf.add(visRow)
        panel.append(tf)

        const mat = insSection('PBR Material', 'st-mat')
        const colRow = document.createElement('div'); colRow.className = 'ins-field'
        const colLbl = document.createElement('span'); colLbl.textContent = 'Albedo'
        const picker = document.createElement('input'); picker.type = 'color'; picker.value = rgbToHex(n.color)
        picker.onchange = run(async () => {
          const rgb = hexToRgb(picker.value)
          await updateNode('color', 0, rgb[0], true)
          await updateNode('color', 1, rgb[1], true)
          await updateNode('color', 2, rgb[2], false)
        })
        colRow.append(colLbl, picker)
        const patRow = document.createElement('div'); patRow.className = 'ins-field'
        const patLbl = document.createElement('span'); patLbl.textContent = 'Pattern'
        const patSel = document.createElement('select')
        const patterns = [['solid', 'Solid'], ['grid_tile', 'Sci-Fi Grid'], ['brushed_metal', 'Brushed Metal'], ['asphalt', 'Wet Asphalt'], ['carbon_weave', 'Carbon Fiber'], ['marble', 'Carrara Marble']]
        patterns.forEach(([id, lbl]) => patSel.add(new Option(lbl, id)))
        patSel.value = n.pattern || 'solid'
        patSel.onchange = run(() => updateNode('pattern', 0, patterns.findIndex(p => p[0] === patSel.value)))
        patRow.append(patLbl, patSel)
        const lib = document.createElement('div'); lib.className = 'ins-grid-2'
        for (const [id, lbl] of [['wet_asphalt', 'Wet Asphalt'], ['obsidian', 'Obsidian Glass'], ['titanium', 'Brushed Ti'], ['gold_24k', '24K Gold'], ['carbon', 'Carbon Fiber'], ['marble', 'Marble'], ['scifi_grid', 'Sci-Fi Grid'], ['ruby_coat', 'Ruby Coat']]) {
          lib.append(button(lbl, () => applyMatPreset(id), false, 'ins-chip'))
        }
        mat.add(colRow,
          sliderField('Roughness', 0.05, 1.0, 0.02, n.roughness, v => updateNode('roughness', 0, v)),
          sliderField('Metallic', 0.0, 1.0, 0.02, n.metallic, v => updateNode('metallic', 0, v)),
          sliderField('Clearcoat', 0.0, 1.0, 0.02, n.clearcoat ?? 0, v => updateNode('clearcoat', 0, v)),
          patRow,
          sliderField('Detail', 4, 48, 2, n.detail, v => updateNode('detail', 0, v)),
          lib)
        panel.append(mat)
      }
    }

    if (g) {
      const gfx = insSection('Atmosphere & Post-FX', 'st-gfx', false)
      gfx.add(
        sliderField('Sun Elev', 6, 85, 1, g.sun_elevation, v => setGraphics('knob', 'sun_elevation', v)),
        sliderField('Sun Azim', -180, 180, 5, g.sun_azimuth, v => setGraphics('knob', 'sun_azimuth', v)),
        sliderField('Sun Power', 0.2, 5.0, 0.1, g.intensity, v => setGraphics('knob', 'intensity', v)),
        sliderField('Exposure', 0.25, 2.0, 0.05, g.exposure, v => setGraphics('knob', 'exposure', v)),
        sliderField('Bloom', 0.0, 1.4, 0.05, g.bloom, v => setGraphics('knob', 'bloom', v)),
        sliderField('Fog', 0.0, 0.012, 0.0005, g.fog, v => setGraphics('knob', 'fog', v)),
        sliderField('Vignette', 0.0, 0.75, 0.05, g.vignette, v => setGraphics('knob', 'vignette', v)),
        sliderField('Contrast', 0.8, 1.35, 0.02, g.contrast ?? 1.06, v => setGraphics('knob', 'contrast', v)),
        sliderField('Saturation', 0.2, 1.8, 0.05, g.saturation ?? 1.10, v => setGraphics('knob', 'saturation', v)),
      )
      const toggles = document.createElement('div'); toggles.className = 'ins-row'
      toggles.append(
        toggleChip('Clouds', g.clouds, () => setGraphics('knob', 'clouds', g.clouds ? 0 : 1)),
        toggleChip('Reflect', g.reflections, () => setGraphics('knob', 'reflections', g.reflections ? 0 : 1)),
        toggleChip('FXAA', g.fxaa, () => setGraphics('knob', 'fxaa', g.fxaa ? 0 : 1)),
        toggleChip('Flare', g.anamorphic ?? true, () => setGraphics('knob', 'anamorphic', (g.anamorphic ?? true) ? 0 : 1)),
      )
      gfx.add(toggles)
      if (!model.session) gfx.add(button('Save Look to game.neon.json', saveWorldLook, false, 'ins-chip'))
      panel.append(gfx)
    }
    return
  }

  if (!scene) {
    const empty = document.createElement('div')
    empty.className = 'empty-note'
    empty.textContent = 'Open a .scene.json file to inspect and edit entities.'
    panel.append(empty)
    return
  }
  let entities
  try { entities = JSON.parse(scene.text).entities } catch { return }
  if (!Array.isArray(entities)) return
  const out = insSection(`Scene Outliner (${entities.length})`, 'sc-out')
  out.add(button('＋ Add Entity', () => edit('add'), false, 'ins-chip'))
  entities.forEach((entity, i) => out.add(button(entity.name, () => {
    selected = i; inspector(); if (pane === 'scene') draw()
  }, i === selected, 'ins-item')))
  panel.append(out)

  const pf = insSection('Prefabs & Instanced Scatter', 'sc-prefabs')
  for (const item of prefabCatalog) {
    const row = document.createElement('div')
    row.className = 'prefab-row'
    const label = document.createElement('span')
    label.className = 'prefab-name'
    label.title = `${item.name} (${item.mesh}${item.instanced ? ', instanced' : ''})`
    const sw = document.createElement('i')
    sw.className = 'prefab-swatch'
    const [r, g, b] = item.color || [0.5, 0.7, 0.9]
    sw.style.background = `rgb(${Math.round(r * 255)}, ${Math.round(g * 255)}, ${Math.round(b * 255)})`
    label.append(sw, document.createTextNode(item.name.replace(/_/g, ' ')))
    row.append(
      label,
      button('+1', () => spawnPrefab(item.name, 1, 8), false, 'mini-btn'),
      button('16×', () => spawnPrefab(item.name, 16, 22), false, 'mini-btn'),
      button('32×', () => spawnPrefab(item.name, 32, 30), false, 'mini-btn'),
    )
    pf.add(row)
  }
  panel.append(pf)

  if (!entities[selected]) return
  const tf = insSection('Transform — ' + entities[selected].name, 'sc-tf')
  for (const action of ['position', 'scale']) {
    const row = document.createElement('div'); row.className = 'ins-field'
    const lbl = document.createElement('span'); lbl.textContent = action === 'position' ? 'Position' : 'Scale'
    const grid = document.createElement('div'); grid.className = 'ins-grid-3'; grid.style.flex = '1'
    for (let axis = 0; axis < 3; axis++) {
      const val = entities[selected].transform?.[action]?.[axis] ?? (action === 'scale' ? 1 : 0)
      grid.append(axisInput(axis, val, 0.1, `${action} ${'XYZ'[axis]}`, v => edit(action, axis, v)))
    }
    row.append(lbl, grid)
    tf.add(row)
  }
  tf.add(button('Remove Entity', () => edit('remove'), false, 'ins-danger'))
  panel.append(tf)
}

/* Scene Viewport — direct neon-core::render RGBA frames */
function draw(motion = '', x = 0, y = 0, interactive = false) {
  if (pane !== 'scene' || !scene) return
  const isMoving = interactive || motion === 'orbit' || motion === 'pan' || motion === 'zoom' || motion === 'fly'
  if (pending?.motion === motion) { x += pending.x; y += pending.y }
  pending = { motion, x, y, interactive: isMoving }
  needsSettle = isMoving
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
          if ($('gpuBadge')) $('gpuBadge').textContent = `NEON CPU BVH · ${sceneMeta.render_ms.toFixed(0)} ms · ${sceneMeta.triangles} tris`
          if ($('gpuStatus')) $('gpuStatus').textContent = `NEON (${sceneMeta.threads}T)`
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

async function edit(action, axis = 0, value = 0) {
  if (!scene) return
  const nextText = await invoke('edit_scene', { text: scene.text, action, index: selected, axis, value })
  scene.text = nextText
  if (active === scene) {
    const wasDirty = active.text !== active.original
    active.text = nextText
    editor.value = nextText
    if (wasDirty !== (active.text !== active.original)) tabBar()
  }
  if (action === 'add') {
    try { selected = JSON.parse(scene.text).entities.length - 1 } catch {}
  }
  if (action === 'remove') selected = 0
  if (active === scene) highlight()
  tabBar(); files(); inspector()
  if (pane === 'scene') draw()
}

function snapshotViewport() {
  return pane === 'studio' ? previewCanvas : view
}

function viewportBlob() {
  const canvas = snapshotViewport()
  return new Promise((resolve, reject) => {
    canvas.toBlob(blob => blob ? resolve(blob) : reject(Error('Viewport capture failed')), 'image/png')
  })
}

view.onpointerdown = event => {
  if (event.button !== 0) return
  view.setPointerCapture(event.pointerId)
  dragged = false
}
view.onpointermove = event => {
  if (!view.hasPointerCapture(event.pointerId)) return
  dragged = true
  draw(event.shiftKey ? 'pan' : 'orbit', event.movementX, event.movementY, true)
}
view.onpointerup = event => run(async () => {
  if (event.button !== 0 || dragged) return
  const rect = view.getBoundingClientRect()
  const idx = await invoke('viewport_pick', {
    width: rect.width,
    height: rect.height,
    x: event.clientX - rect.left,
    y: event.clientY - rect.top,
  })
  if (idx >= 0) { selected = idx; inspector(); draw() }
})()
view.onwheel = event => { event.preventDefault(); draw('zoom', event.deltaY / 100, 0, true) }
view.oncontextmenu = e => {
  e.preventDefault()
  showCtxMenu($('viewportMenu'), e.clientX, e.clientY, [
    { label: 'Frame All', fn: () => draw('frame') },
    { label: vpState.wireframe ? 'Shaded Mode' : 'Wireframe Mode', fn: () => { vpState.wireframe = !vpState.wireframe; $('vpMode').classList.toggle('active', vpState.wireframe); draw() } },
    { label: vpState.grid ? 'Hide Grid' : 'Show Grid', fn: () => { vpState.grid = !vpState.grid; $('vpGrid').classList.toggle('active', vpState.grid); draw() } },
    { label: vpState.clouds ? 'Hide Clouds' : 'Show Clouds', fn: () => { vpState.clouds = !vpState.clouds; $('vpClouds').classList.toggle('active', vpState.clouds); draw() } },
    '-',
    { label: 'Toggle Debug Overlay (F3)', fn: toggleF3 },
    { label: 'Copy Viewport Image', fn: actions.copyImage },
    { label: 'Save Viewport PNG…', fn: actions.saveImage },
  ])
}
new ResizeObserver(() => { if (pane === 'scene' && scene) draw() }).observe(view)

/* Studio Viewport & Live Game */
function syncGraphicsBadges() {
  const g = model?.graphics
  if (g) {
    $('qualitySelect').value = g.preset
    $('atmosphereSelect').value = g.atmosphere
    vpState.atmosphere = g.atmosphere
    vpState.quality = g.preset
    $('studioBadge').textContent = `${g.preset_label} · ${g.atmosphere_label}`
    $('studioBadge').classList.toggle('live', !!model?.session && playing)
  }
}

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
        $('play').classList.remove('playing')
        $('studioBadge').classList.remove('live')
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
    ? invoke('import_model', { path: String(value) })
    : invoke('studio', { action, index, axis, value: Number(value) })))
  if (modelTab && ['duplicate', 'remove', 'nudge', 'scale', 'import', ...info.primitives].includes(action)) {
    modelTab.text = model.text + '\n'
    if (active === modelTab) editor.value = modelTab.text
    tabBar(); files()
  }
  $('debug').hidden = !model.session
  $('step').hidden = !model.session
  if (!model.session || action === 'pause' || action === 'restart') keys.clear()
  $('step').disabled = model.playing
  status(model.status)
  playing = model.playing
  $('play').textContent = playing ? '❚❚ Pause' : '▶ Play'
  $('play').classList.toggle('playing', playing)
  syncGraphicsBadges()
  inspector()
  await refreshStudioFrame()
  if (action === 'capture') { toast('Captured studio frame', 'ok'); await refreshProject() }
  if (action === 'export') { toast('Exported OBJ mesh', 'ok'); await refreshProject() }
}

async function setGraphics(kind, name, value = 0) {
  model = JSON.parse(await invoke('set_graphics', { kind, name, value: Number(value) }))
  syncGraphicsBadges()
  if (pane === 'studio') { inspector(); await refreshStudioFrame() }
  if (pane === 'scene') draw()
}

async function updateNode(field, axis, value, skipRender = false) {
  model = JSON.parse(await invoke('edit_node', { field, axis, value: Number(value) }))
  if (modelTab) {
    modelTab.text = model.text + '\n'
    if (active === modelTab) editor.value = modelTab.text
    tabBar(); files()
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
    tabBar(); files()
  }
  inspector()
  await refreshStudioFrame()
  toast('Applied material: ' + preset, 'ok')
}

async function setLiveGame(key, value) {
  model = JSON.parse(await invoke('set_live_game_knob', { key, value: Number(value) }))
}

async function saveWorldLook() {
  if (dirtyLevelTab('game.neon.json')) {
    throw Error('Cannot save the world look while game.neon.json has unsaved editor changes. Save or discard that tab first.')
  }
  if (levelBuilderDirty()) {
    throw Error('Cannot save the world look while the level builder has unsaved changes. Save or discard them first.')
  }
  model = JSON.parse(await invoke('save_world_to_game'))
  const gameText = await invoke('open_file', { path: 'game.neon.json' })
  const gameTab = tabs.get('game.neon.json')
  if (gameTab && gameTab.text === gameTab.original) {
    gameTab.original = gameTab.text = gameText
    if (active === gameTab) editor.value = gameText
    tabBar()
    files()
  }
  if (configDoc) {
    configOriginal = gameText
    configDoc = JSON.parse(gameText)
    configBaseline = levelBuilderText(configDoc)
  }
  await refreshProject()
  if (levelMode) inspector()
  status('Saved lighting, post-FX & physics to game.neon.json')
  toast('Saved look to game.neon.json', 'ok')
}

function sendGameInput() {
  if (!playing || !model?.session) return
  const fwd = (keys.has('KeyW') || keys.has('ArrowUp') ? 1 : 0) - (keys.has('KeyS') || keys.has('ArrowDown') ? 1 : 0)
  const str = (keys.has('KeyD') || keys.has('ArrowRight') ? 1 : 0) - (keys.has('KeyA') || keys.has('ArrowLeft') ? 1 : 0)
  invoke('game_input', {
    forward: fwd,
    strafe: str,
    jump: keys.has('Space'),
    sprint: keys.has('ShiftLeft') || keys.has('ShiftRight'),
  }).catch(() => {})
}
setInterval(sendGameInput, 33)

// Studio preview rotates automatically; click/WASD drives live game mode.

/* MCP Workbench */
function buildTemplateForTool(tool) {
  const schema = tool?.inputSchema || {}
  const props = schema.properties || {}
  const req = new Set(schema.required || [])
  const out = {}
  for (const [k, def] of Object.entries(props)) {
    if (!req.has(k) && Object.keys(props).length > 5) continue
    if (k === 'path' && active?.path) out[k] = active.path
    else if (def.default !== undefined) out[k] = def.default
    else if (Array.isArray(def.enum) && def.enum.length) out[k] = def.enum[0]
    else if (def.type === 'integer' || def.type === 'number') out[k] = def.minimum ?? 0
    else if (def.type === 'boolean') out[k] = false
    else if (def.type === 'array') out[k] = []
    else if (def.type === 'object') out[k] = {}
    else out[k] = ''
  }
  return JSON.stringify(out, null, 2)
}

function selectMcpTool(name) {
  const tool = info?.tools?.find(t => t.name === name)
  if (!tool) return
  mcpSelectedTool = tool
  $('tool').value = tool.name
  $('mcpToolName').textContent = tool.name
  $('mcpToolDesc').textContent = tool.description || ''
  const req = new Set(tool.inputSchema?.required || [])
  const props = Object.entries(tool.inputSchema?.properties || {})
  const chips = $('mcpSchemaChips')
  if (!props.length) {
    const empty = document.createElement('span')
    empty.className = 'schema-chip'
    empty.textContent = 'no parameters'
    chips.replaceChildren(empty)
  } else {
    chips.replaceChildren(...props.map(([k, v]) => {
      const sp = document.createElement('span')
      sp.className = 'schema-chip' + (req.has(k) ? ' req' : '')
      sp.textContent = `${k}: ${v.type || 'any'}${req.has(k) ? ' *' : ''}`
      sp.title = v.description || ''
      return sp
    }))
  }
  $('args').value = buildTemplateForTool(tool)
  for (const b of $('mcpToolList').querySelectorAll('button')) b.classList.toggle('active', b.dataset.tool === name)
}

function renderMcpTools() {
  if (!info?.tools) return
  const q = $('mcpFilter').value.trim().toLowerCase()
  const filtered = info.tools.filter(t => t.name.toLowerCase().includes(q) || (t.description || '').toLowerCase().includes(q))
  $('mcpToolCount').textContent = String(info.tools.length)
  $('tool').replaceChildren(...info.tools.map(t => new Option(t.name, t.name)))
  $('mcpToolList').replaceChildren(...filtered.map(t => {
    const b = document.createElement('button')
    b.className = 'mcp-tool-item' + (t.name === mcpSelectedTool?.name ? ' active' : '')
    b.dataset.tool = t.name
    const n = document.createElement('strong'); n.textContent = t.name
    const d = document.createElement('span'); d.textContent = (t.description || '').slice(0, 72)
    b.append(n, d)
    b.onclick = () => selectMcpTool(t.name)
    return b
  }))
  if (!mcpSelectedTool && info.tools.length) selectMcpTool(info.tools[0].name)
  else if (mcpSelectedTool) $('tool').value = mcpSelectedTool.name
}

async function runMcpTool() {
  const name = $('tool').value || mcpSelectedTool?.name
  if (!name) return
  const rawArgs = $('args').value || '{}'
  try { JSON.parse(rawArgs) } catch (e) { toast('Invalid JSON arguments: ' + e.message, 'err'); return }
  const t0 = performance.now()
  $('execute').disabled = true
  $('mcpElapsed').hidden = false
  $('mcpHistory').hidden = false
  $('mcpElapsed').textContent = 'Running…'
  try {
    const res = await invoke('mcp', { name, args: rawArgs })
    const ms = Math.round(performance.now() - t0)
    $('mcpElapsed').textContent = `${ms} ms`
    let pretty = res
    try { pretty = JSON.stringify(JSON.parse(res), null, 2) } catch {}
    $('output').textContent = pretty
    mcpHistory.unshift({ name, args: rawArgs, ms, ok: true, out: pretty })
    if (mcpHistory.length > 10) mcpHistory.pop()
    renderMcpHistory()
    toast(`MCP ${name} (${ms} ms)`, 'ok')
  } catch (err) {
    const ms = Math.round(performance.now() - t0)
    $('mcpElapsed').textContent = `ERR ${ms} ms`
    $('output').textContent = String(err)
    mcpHistory.unshift({ name, args: rawArgs, ms, ok: false, out: String(err) })
    if (mcpHistory.length > 10) mcpHistory.pop()
    renderMcpHistory()
    toast(String(err), 'err')
  } finally {
    $('execute').disabled = false
  }
}

function renderMcpHistory() {
  $('mcpHistory').hidden = mcpHistory.length === 0
  $('mcpHistory').replaceChildren(...mcpHistory.map(h => {
    const b = document.createElement('button')
    b.className = 'mcp-hist-chip' + (h.ok ? '' : ' err')
    b.textContent = `${h.name} · ${h.ms}ms`
    b.title = 'Click to reload args & output'
    b.onclick = () => {
      selectMcpTool(h.name)
      $('args').value = h.args
      $('output').textContent = h.out
      $('mcpElapsed').textContent = `${h.ms} ms`
    }
    return b
  }))
}

/* Console Log, Tasks & Diagnostics */
function appendLog(lines) {
  const out = $('log')
  out.textContent = (out.textContent + lines.join('\n') + '\n').slice(-120000)
  out.scrollTop = out.scrollHeight
}

function showProblems() {
  const all = [...diagnostics, ...liveDiagnostics]
  const errs = all.filter(d => d.severity === 'error').length
  const warns = all.filter(d => d.severity !== 'error').length
  $('dockProblemsBadge').textContent = String(all.length)
  $('problemCount').textContent = `${errs} errors · ${warns} warn`
  $('diagnosticsEmpty').hidden = all.length > 0
  $('diagnostics').replaceChildren(...all.map(d => {
    const row = button('', async () => {
      if (!d.path) return
      await open(d.path)
      jumpToLine(d.line || 1, d.column || 1)
    })
    row.className = d.severity === 'error' ? 'err' : 'warn'
    const tag = document.createElement('span'); tag.className = 'diag-tag'; tag.textContent = (d.severity || 'info').toUpperCase()
    const loc = document.createElement('span'); loc.className = 'diag-loc'; loc.textContent = d.path ? `${d.path}:${d.line}:${d.column || 1}` : 'Build'
    const msg = document.createElement('span'); msg.textContent = d.message
    row.append(tag, loc, msg)
    if (d.hint) {
      const hint = document.createElement('small')
      hint.textContent = d.hint
      row.append(hint)
    }
    return row
  }))
  gutterKey = ''
  annotate()
  renderSyntaxPlain()
}

async function task(action) {
  if (['validate', 'render'].includes(action)) {
    if (!scene) throw Error('Open a scene first')
    await save(scene)
  }
  const quality = ['low', 'medium'].includes(vpState.quality) ? 'preview' : (vpState.quality === 'extra_high' ? 'extra_high' : 'ultra')
  const command = await invoke('task', {
    action,
    path: scene?.path || '',
    quality,
    hour: null,
    useGpu: false,
  })
  setBottomOpen(true, 'console')
  appendLog([command])
  if (action === 'stop') {
    taskRunning = false
    $('dockRunningDot').hidden = true
    return
  }
  taskRunning = true
  $('dockRunningDot').hidden = false
  status('Running ' + action + '…')
  async function poll() {
    const [running, lines] = await invoke('poll')
    if (Array.isArray(lines) && lines.length) appendLog(lines)
    if (running) {
      setTimeout(run(poll), 150)
    } else {
      taskRunning = false
      $('dockRunningDot').hidden = true
      const last = Array.isArray(lines) && lines.length ? lines.at(-1) : 'Task complete'
      status(last)
      toast(last, /fail|error/i.test(last) ? 'err' : 'ok')
    }
  }
  await poll()
}

async function buildGame(play) {
  if (building) return
  if (!hasGame()) { await actions.newGame(); return }
  building = true; files(); $('play').disabled = true
  status(play ? 'Building & launching C/C++ game…' : 'Building C/C++ game…')
  try {
    for (const tab of tabs.values()) {
      if (isSource(tab.path) || (play && ['game.neon.json', 'level.neon.json'].includes(tab.path))) await save(tab)
    }
    const result = JSON.parse(await invoke('build_game', { play }))
    if (result.log) appendLog([result.log])
    diagnostics = result.problems || []
    if (!result.ok && !diagnostics.length) {
      diagnostics.push({ severity: 'error', message: 'Build failed. Open Output Log for compiler output.' })
      setBottomOpen(true, 'console')
    }
    showProblems()
    if (!result.ok) {
      setBottomOpen(true, diagnostics.length ? 'problems' : 'console')
      if (result.missing_deps?.length && result.winget_available) {
        if (confirm(`Missing build tools: ${result.missing_deps.join(', ')}.\n\nInstall them automatically now?`)) {
          building = false
          await actions.installTools()
          return
        }
      }
      status('Fix highlighted errors before playing.')
      toast('Build failed — check Problems', 'err')
      return
    }
    status('Game built successfully')
    toast(play ? 'Game built & launched!' : 'Game built successfully', 'ok')
    await refreshProject()
    if (play) { keys.clear(); switchPane('studio') }
  } catch (error) {
    diagnostics = [{ severity: 'error', message: String(error) }]
    showProblems(); setBottomOpen(true, 'problems'); report(error)
  } finally {
    building = false; $('play').disabled = false; files()
  }
}

async function createSource(name) {
  const paths = await invoke('create_source', { name })
  await refreshProject()
  await open(name ? paths[0] : (paths.includes('src/game.cpp') ? 'src/game.cpp' : paths[0]))
  toast('Created ' + (paths[0] || 'source'), 'ok')
}

/* Actions Registry & Command Palette */
const actions = {
  exportChooser: catalog => new Promise(resolve => {
    const overlay = document.createElement('div')
    overlay.className = 'gs-dialog'
    const card = document.createElement('div')
    card.className = 'gs-dialog-card'
    const h = document.createElement('h3')
    h.textContent = 'Export native game — choose systems'
    const p = document.createElement('p')
    p.textContent = 'Native export only: a real .exe + DLLs + game files (scenes, logic, assets, MP4 videos, MP3/WAV sounds & speech). No HTML or web files ever ship. Tick the systems to include; untick to leave them out.'
    card.append(h, p)
    const boxes = []
    for (const sys of catalog || []) {
      const label = document.createElement('label')
      label.className = 'gs-sys'
      const box = document.createElement('input')
      box.type = 'checkbox'; box.checked = true; box.value = sys.id
      const txt = document.createElement('span')
      txt.textContent = sys.label || sys.id
      const small = document.createElement('small')
      small.textContent = (sys.paths || []).join(' · ')
      txt.append(document.createElement('br'), small)
      label.append(box, txt)
      card.append(label)
      boxes.push(box)
    }
    const row = document.createElement('div')
    row.className = 'gs-row'
    const all = document.createElement('button'); all.type = 'button'; all.textContent = 'All'
    const none = document.createElement('button'); none.type = 'button'; none.textContent = 'None'
    const cancel = document.createElement('button'); cancel.type = 'button'; cancel.textContent = 'Cancel'
    const go = document.createElement('button'); go.type = 'button'; go.textContent = 'Export'; go.className = 'accent'
    all.onclick = () => boxes.forEach(b => b.checked = true)
    none.onclick = () => boxes.forEach(b => b.checked = false)
    const done = v => { overlay.remove(); resolve(v) }
    cancel.onclick = () => done(null)
    go.onclick = () => done(boxes.filter(b => b.checked).map(b => b.value))
    overlay.addEventListener('click', e => { if (e.target === overlay) done(null) })
    row.append(all, none, cancel, go)
    card.append(row)
    overlay.append(card)
    document.body.append(overlay)
    go.focus()
  }),
  save: () => save(pane === 'studio' ? modelTab : active),
  saveImage: async () => {
    const blob = await viewportBlob()
    const path = await invoke('save_viewport_png', { bytes: Array.from(new Uint8Array(await blob.arrayBuffer())) })
    if (path) { status('Saved image to ' + path); toast('Saved PNG', 'ok') }
  },
  copyImage: async () => {
    if (!navigator.clipboard?.write || !window.ClipboardItem) throw Error('Image copying is unavailable on this system')
    await navigator.clipboard.write([new ClipboardItem({ 'image/png': viewportBlob() })])
    status('Viewport image copied')
    toast('Viewport image copied', 'ok')
  },
  new: async () => {
    const path = await invoke('new_scene')
    await refreshProject()
    await open(path)
    switchPane('scene')
    toast('Created scene ' + path, 'ok')
  },
  newModel: async () => {
    const name = await askInput({ title: 'New 3D Model', sub: 'Creates a .model.json asset for Studio.', placeholder: 'hero_ship', okLabel: 'Create' })
    if (!name) return
    const path = await invoke('create_model', { name })
    await refreshProject()
    await open(path)
    toast('Created model ' + path, 'ok')
  },
  newGame: async () => {
    const created = await invoke('create_game_setup', { name: '' })
    await refreshProject()
    if (created.includes('assets/level.scene.json')) await open('assets/level.scene.json')
    else if (info.files.includes('assets/level.scene.json')) await open('assets/level.scene.json')
    const msg = created.length ? `Created game files: ${created.join(', ')}` : 'Game workspace ready'
    status(msg)
    toast(msg, 'ok')
  },
  gameCode: () => createSource(''),
  newSource: () => { $('sourceName').value = ''; $('sourceDialog').showModal(); $('sourceName').focus() },
  openProject: async () => {
    const dirty = Array.from(tabs.values()).filter(t => t.text !== t.original)
    const builderDirty = levelBuilderDirty()
    if ((dirty.length || builderDirty) && !confirm(`${dirty.length ? `${dirty.length} file${dirty.length === 1 ? '' : 's'} have unsaved changes` : 'The level builder has unsaved changes'}. Switch project and discard them?`)) return
    const next = await invoke('open_project_dialog')
    if (!next) return
    info = JSON.parse(next)
    info.light = document.documentElement.classList.contains('light')
    tabs.clear(); active = undefined; scene = undefined; modelTab = undefined; model = undefined
    levelMode = false; levelDoc = null; levelOriginal = ''; configDoc = null; configOriginal = ''
    levelBaseline = ''; configBaseline = ''
    expandedDirs.clear(); diagnostics = []; mcpHistory.length = 0; mcpSelectedTool = null
    selected = 0; playing = false; keys.clear(); lastText = undefined; sceneMeta = null; studioMeta = null
    renderVersion++
    ctx.clearRect(0, 0, view.width, view.height)
    previewCtx.clearRect(0, 0, previewCanvas.width, previewCanvas.height)
    $('mcpElapsed').hidden = true
    $('mcpHistory').hidden = true
    $('project').textContent = info.name
    $('projectBtn').title = info.root + ' (click to switch project)'
    $('engine').textContent = info.cli ? '● Engine Online' : '○ CLI Offline'
    $('engine').classList.toggle('offline', !info.cli)
    switchPane('code')
    files(); tabBar(); updateWelcome(); updateBreadcrumbs(); inspector(); renderMcpTools()
    toast('Opened ' + info.name, 'ok')
  },
  refresh: refreshProject,
  refreshFiles: refreshProject,
  searchFiles: () => setSidebarView('search'),
  newFile: () => createFilePrompt(''),
  newFolder: () => createFolderPrompt(''),
  build: () => task('build'),
  test: () => task('test'),
  validate: () => task('validate'),
  render: () => task('render'),
  doctor: () => task('doctor'),
  stopTask: () => task('stop'),
  stop: () => task('stop'),
  closeBottom: () => setBottomOpen(false, dockTab),
  buildGame: () => buildGame(false),
  play: () => {
    if (hasGame() && !model?.session) return buildGame(true)
    if (pane !== 'studio') switchPane('studio')
    return studio(playing ? 'pause' : 'play')
  },
  step: () => studio('step'),
  restart: () => studio('restart'),
  end: () => studio('stop'),
  capture: () => studio('capture'),
  export: () => studio('export'),
  frame: () => draw('frame'),
  levelBuilder: openLevelBuilder,
  toggleF3,
  exportExe: async () => {
    if (building) return
    building = true; files()
    status('Select output folder to export game…')
    try {
      for (const tab of tabs.values()) {
        if (isSource(tab.path) || ['game.neon.json', 'level.neon.json'].includes(tab.path)) await save(tab)
      }
      let systems = null
      try {
        const catalog = JSON.parse(await invoke('export_systems'))
        const chosen = await actions.exportChooser(catalog)
        if (chosen === null) { status('Export canceled'); return }
        systems = chosen
      } catch (_) { systems = null }
      const raw = await invoke('export_executable', systems ? { systems } : {})
      if (!raw) { status('Export canceled'); return }
      const result = JSON.parse(raw)
      setBottomOpen(true, 'console')
      if (result.log) appendLog([result.log])
      diagnostics = result.problems || []
      showProblems()
      if (!result.ok) {
        if (result.missing_deps?.length && result.winget_available) {
          if (confirm(`Missing build tools: ${result.missing_deps.join(', ')}.\n\nInstall them automatically now?`)) {
            building = false
            await actions.installTools()
            return
          }
        }
        status('Export failed — check Problems or Output Log.')
        toast('Export failed', 'err')
        return
      }
      const incl = Array.isArray(result.systems_included) ? ` Systems: ${result.systems_included.join(', ')}.` : ''
      const media = result.media_copied ? `, +${result.media_copied} media files (MP4 videos, MP3/WAV sounds & speech)` : ''
      const plugins = result.plugins_copied ? `, +${result.plugins_copied} plugin DLLs (plugins/)` : ''
      const shaders = result.shaders_copied ? `, +${result.shaders_copied} visual shader graphs (logic/shaders/)` : ''
      const summary = `Exported native game ${result.exe} (+${result.dlls_copied} DLLs, +${result.files_copied ?? result.assets_copied} game files: scenes, logic, dialogue, assets, sounds${media}${plugins}${shaders}; no HTML/web files) → ${result.folder}.${incl}`
      appendLog([summary])
      status(summary)
      toast('Export complete', 'ok')
    } catch (error) {
      report(error)
    } finally {
      building = false; files()
    }
  },
  installTools: async () => {
    if (building) return
    building = true; files()
    setBottomOpen(true, 'console')
    status('Checking and installing C/C++ build dependencies…')
    try {
      const result = JSON.parse(await invoke('install_toolchain'))
      if (result.log) appendLog([result.log])
      if (result.ok) { status('Build tools installed!'); toast('Build tools installed', 'ok') }
      else status(`Still missing: ${(result.missing_deps || []).join(', ')}.`)
    } catch (error) {
      appendLog([String(error)])
      report(error)
    } finally {
      building = false; files()
    }
  },
  toggleSidebar: () => {
    const hide = shell.classList.toggle('no-sidebar')
    savePref('hideSidebar', hide ? '1' : '0')
    $('toggleSidebar').classList.toggle('active', !hide)
  },
  toggleInspector: () => {
    const hide = shell.classList.toggle('no-inspector')
    savePref('hideInspector', hide ? '1' : '0')
    $('toggleInspector').classList.toggle('active', !hide)
  },
  toggleBottom: () => setBottomOpen($('bottomDock').hidden, dockTab),
  problems: () => toggleDockTab('problems'),
  console: () => toggleDockTab('console'),
  theme: async () => {
    const light = document.documentElement.classList.toggle('light')
    info.light = light
    savePref('light', light ? '1' : '0')
    highlight()
    if (pane === 'scene') draw()
  },
  gotoLine: async () => {
    if (!active) return
    const val = await askInput({ title: 'Go to Line', sub: `Enter line number (1–${editor.value.split('\n').length}).`, placeholder: '42', okLabel: 'Jump' })
    if (val) jumpToLine(val, 1)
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
  palette: (mode = 'cmds') => {
    paletteMode = mode
    $('paletteModeCmds').classList.toggle('active', mode === 'cmds')
    $('paletteModeFiles').classList.toggle('active', mode === 'files')
    $('query').value = ''
    $('query').placeholder = mode === 'files' ? 'Type a file name to open…' : 'Type a command…'
    paletteIndex = 0
    renderPalette()
    if (!$('palette').open) $('palette').showModal()
    $('query').focus()
  },
}

const commandCatalog = [
  ['Build Game', 'F7', actions.buildGame],
  ['Build & Play Game', 'F5', actions.play],
  ['Export Standalone Executable…', '', actions.exportExe],
  ['Save Active File', 'Ctrl+S', actions.save],
  ['New File…', '', actions.newFile],
  ['New Folder…', '', actions.newFolder],
  ['New Scene', 'Ctrl+N', actions.new],
  ['New 3D Model…', '', actions.newModel],
  ['New Source File…', '', actions.newSource],
  ['New Playable Game Setup', '', actions.newGame],
  ['Open / Switch Project…', '', actions.openProject],
  ['Refresh Project Tree', '', actions.refresh],
  ['Game & Level Builder', '', openLevelBuilder],
  ['Search in All Files', 'Ctrl+Shift+F', () => setSidebarView('search')],
  ['Format JSON', '', formatActiveJson],
  ['Go to Line…', 'Ctrl+G', actions.gotoLine],
  ['Build Engine (CMake)', 'Ctrl+B', actions.build],
  ['Run Engine Tests', 'Ctrl+T', actions.test],
  ['Validate Scene', 'Ctrl+Shift+V', actions.validate],
  ['Offline Render Scene', 'Ctrl+Shift+R', actions.render],
  ['Run Project Doctor', '', actions.doctor],
  ['Toggle Debug Overlay', 'F3', toggleF3],
  ['Toggle Explorer Sidebar', 'Ctrl+Shift+E', actions.toggleSidebar],
  ['Toggle Inspector Panel', 'Ctrl+Shift+I', actions.toggleInspector],
  ['Toggle Bottom Dock', 'Ctrl+J', actions.toggleBottom],
  ['Toggle Word Wrap', '', () => $('wrapToggle').click()],
  ['Toggle Minimap', '', () => $('minimapToggle').click()],
  ['Toggle Dark / Light Theme', '', actions.theme],
  ['Pane: Code Editor', 'Ctrl+1', () => switchPane('code')],
  ['Pane: 3D Scene Viewport', 'Ctrl+2', () => switchPane('scene')],
  ['Pane: 3D Studio', 'Ctrl+3', () => switchPane('studio')],
  ['Pane: MCP Workbench', 'Ctrl+4', () => switchPane('mcp')],
  ['Pane: Frame-Time & Memory Profiler', 'Ctrl+5', () => switchPane('profiler')],
  ['Pane: Visual Trigger Graph', 'Ctrl+6', () => switchPane('triggers')],
  ['Pane: NPC Creator', 'Ctrl+7', () => switchPane('npcs')],
  ['Pane: Auto Playtest & Bug-Hunter', 'Ctrl+8', () => switchPane('playtest')],
  ['Run Auto Playtest', '', () => { switchPane('playtest'); return runPlaytest() }],
  ['Pane: AI Game Coding Agent (OpenAI-Compatible)', 'Ctrl+9', () => switchPane('ai')],
  ['Pane: Director — Cutscenes, Weather, Worldgen, Tracker, Languages & Controls', 'Ctrl+0', () => switchPane('director')],
  ['Pane: Game Systems — Combat, Inventory, Music, Destructibles, Achievements & Saves', 'Ctrl+Shift+G', () => switchPane('gameplay')],
  ['Pane: Plugins — Native C++ Plugin DLLs', '', () => switchPane('plugins')],
  ['Pane: Shader Graphs — Visual Material Node Editor', '', () => switchPane('shadergraph')],
  ['Pane: Speech Creator — ElevenLabs Voices for Dialogue', '', () => switchPane('speech')],
  ['Pane: Open-World Streaming — Chunked Levels', '', () => switchPane('streaming')],
  ['Pane: Traffic & City Life — Cars, Pedestrians, Crowds & Rush Hour', 'Ctrl+Shift+T', () => switchPane('traffic')],
  ['Pane: Player Character Creator — Presets, Sliders & Instant Switching', 'Ctrl+Shift+C', () => switchPane('characters')],
  ['Debugger: Start Paused Run (breakpoints, step, live variables)', '', () => { switchPane('triggers'); document.getElementById('dbgCard')?.scrollIntoView({ behavior: 'smooth', block: 'center' }) }],
  ['Pets: Open Pet & Companion AI (NPC Creator section 4)', '', () => { switchPane('npcs'); document.getElementById('petCard')?.scrollIntoView({ behavior: 'smooth', block: 'center' }) }],
  ['Dialogue: Open Branching Dialogue & Quest Editor', '', () => { switchPane('triggers'); document.getElementById('dqPreset')?.scrollIntoView({ behavior: 'smooth', block: 'center' }) }],
  ['Dialogue: Compile to TriggerGraph', '', () => { switchPane('triggers'); return compileDialogue() }],
  ['Dialogue: Apply to NPC in Scene', '', () => { switchPane('triggers'); return applyDialogueToNpc() }],
  ['AI Agent: Open API Settings', '', () => { switchPane('ai'); const c = $('aiSettingsCard'); if (c) c.hidden = false }],
  ['Auto-Tune for Low-Spec Laptop (8 GB / iGPU)', '', () => { switchPane('profiler'); return applyAutoTune('all') }],
  ['Copy Viewport Image', '', actions.copyImage],
  ['Save Viewport PNG…', '', actions.saveImage],
  ['Print Active View', 'Ctrl+P', actions.print],
  ['Install / Check Build Tools', '', actions.installTools],
]

function renderPalette() {
  const q = $('query').value.trim().toLowerCase()
  if (paletteMode === 'files') {
    paletteItems = (info?.files || [])
      .filter(p => p.toLowerCase().includes(q))
      .slice(0, 60)
      .map(p => ({ label: p, key: fileExtTag(p).toUpperCase(), fn: () => open(p) }))
  } else {
    paletteItems = commandCatalog
      .filter(([label]) => label.toLowerCase().includes(q))
      .map(([label, key, fn]) => ({ label, key, fn }))
  }
  paletteIndex = Math.max(0, Math.min(paletteIndex, Math.max(0, paletteItems.length - 1)))
  $('commands').replaceChildren(...paletteItems.map((it, idx) => {
    const b = document.createElement('button')
    b.className = 'pal-item' + (idx === paletteIndex ? ' selected' : '')
    const left = document.createElement('span'); left.className = 'pal-left'
    const cat = document.createElement('span'); cat.className = 'pal-cat'; cat.textContent = paletteMode === 'files' ? 'FILE' : 'CMD'
    const lbl = document.createElement('span'); lbl.className = 'pal-label'; lbl.textContent = it.label
    left.append(cat, lbl)
    b.append(left)
    if (it.key) { const k = document.createElement('span'); k.className = 'pal-sub'; k.textContent = it.key; b.append(k) }
    b.onclick = () => { $('palette').close(); run(it.fn)() }
    return b
  }))
}

/* Wire Static DOM Controls */
$('projectBtn').onclick = run(actions.openProject)
$('buildGame').onclick = run(actions.buildGame)
$('exportExe').onclick = run(actions.exportExe)
$('play').onclick = run(actions.play)
$('save').onclick = run(actions.save)
$('saveImage').onclick = run(actions.saveImage)
$('themeBtn').onclick = run(actions.theme)
$('toggleSidebar').onclick = run(actions.toggleSidebar)
$('toggleInspector').onclick = run(actions.toggleInspector)
$('toggleBottom').onclick = run(actions.toggleBottom)
$('levelBtn').onclick = run(openLevelBuilder)
$('searchRailBtn').onclick = () => setSidebarView(sidebarView === 'search' ? 'files' : 'search')
$('searchBackBtn').onclick = () => setSidebarView('files')
$('filter').oninput = files
$('collapseFoldersBtn').onclick = () => { expandedDirs.clear(); files() }
$('projectSearchInput').oninput = () => { clearTimeout(activeSearchTimer); activeSearchTimer = setTimeout(run(runProjectSearch), 180) }
$('projectSearchCase').onclick = () => { searchCaseSensitive = !searchCaseSensitive; $('projectSearchCase').classList.toggle('active', searchCaseSensitive); run(runProjectSearch)() }
$('formatJsonBtn').onclick = run(formatActiveJson)
$('gotoLineBtn').onclick = run(actions.gotoLine)
$('openFindBtn').onclick = () => openFindBar(false)
$('wrapToggle').onclick = () => {
  wordWrap = !wordWrap
  savePref('wordWrap', wordWrap ? '1' : '0')
  editorShell.classList.toggle('wrap', wordWrap)
  editorShell.classList.toggle('no-minimap', !showMinimap || wordWrap)
  editor.wrap = wordWrap ? 'soft' : 'off'
  $('wrapToggle').classList.toggle('active', wordWrap)
  scroll()
}
$('minimapToggle').onclick = () => {
  showMinimap = !showMinimap
  savePref('minimap', showMinimap ? '1' : '0')
  editorShell.classList.toggle('no-minimap', !showMinimap || wordWrap)
  $('minimapToggle').classList.toggle('active', showMinimap)
  if (showMinimap) renderMinimap()
}

$('vpMode').onclick = () => { vpState.wireframe = !vpState.wireframe; $('vpMode').classList.toggle('active', vpState.wireframe); draw() }
$('vpGrid').onclick = () => { vpState.grid = !vpState.grid; $('vpGrid').classList.toggle('active', vpState.grid); draw() }
$('vpClouds').onclick = () => { vpState.clouds = !vpState.clouds; $('vpClouds').classList.toggle('active', vpState.clouds); draw() }
$('vpF3').onclick = toggleF3
$('studioF3Btn').onclick = toggleF3
$('step').onclick = () => run(() => studio('step'))()
$('qualitySelect').onchange = e => {
  vpState.quality = e.target.value
  run(() => setGraphics('preset', e.target.value, 0))()
}
$('atmosphereSelect').onchange = e => {
  vpState.atmosphere = e.target.value
  run(() => setGraphics('atmosphere', e.target.value, 0))()
}

$('mcpFilter').oninput = renderMcpTools
$('tool').onchange = e => selectMcpTool(e.target.value)
$('execute').onclick = run(runMcpTool)
$('mcpTemplateBtn').onclick = () => { if (mcpSelectedTool) $('args').value = buildTemplateForTool(mcpSelectedTool) }
$('mcpFormatBtn').onclick = () => { try { $('args').value = JSON.stringify(JSON.parse($('args').value || '{}'), null, 2) } catch (e) { toast('Invalid JSON: ' + e.message, 'err') } }
$('mcpCopyBtn').onclick = () => copyText($('output').textContent || '', 'Copied MCP output')
$('mcpClearBtn').onclick = () => { $('output').textContent = ''; $('mcpElapsed').textContent = ''; $('mcpElapsed').hidden = true; mcpHistory.length = 0; renderMcpHistory() }

$('dockTabProblems').onclick = () => setBottomOpen(true, 'problems')
$('dockTabConsole').onclick = () => setBottomOpen(true, 'console')
$('copyLogBtn').onclick = () => copyText($('log').textContent || '', 'Copied console log')
$('clearLogBtn').onclick = () => { $('log').textContent = '' }
$('stopTaskBtn').onclick = run(actions.stopTask)

$('sourceForm').onsubmit = e => {
  e.preventDefault()
  const name = $('sourceName').value.trim()
  $('sourceDialog').close()
  if (!name) return
  run(() => createSource(name))()
}
$('cancelSource').onclick = () => $('sourceDialog').close()

$('paletteModeCmds').onclick = () => actions.palette('cmds')
$('paletteModeFiles').onclick = () => actions.palette('files')
$('query').oninput = () => { paletteIndex = 0; renderPalette() }
$('query').onkeydown = e => {
  if (e.key === 'ArrowDown') { e.preventDefault(); paletteIndex = Math.min(paletteItems.length - 1, paletteIndex + 1); renderPalette() }
  else if (e.key === 'ArrowUp') { e.preventDefault(); paletteIndex = Math.max(0, paletteIndex - 1); renderPalette() }
  else if (e.key === 'Enter' && paletteItems[paletteIndex]) { e.preventDefault(); const fn = paletteItems[paletteIndex].fn; $('palette').close(); run(fn)() }
}

for (const el of document.querySelectorAll('[data-action]')) {
  const action = actions[el.dataset.action]
  if (typeof action === 'function' && !el.onclick) el.onclick = run(action)
}
for (const el of document.querySelectorAll('[data-pane]')) el.onclick = () => switchPane(el.dataset.pane)
for (const el of document.querySelectorAll('[data-task]')) el.onclick = run(() => task(el.dataset.task))

document.addEventListener('click', e => {
  if (!e.target.closest('.ctx-menu')) hideAllMenus()
})
document.addEventListener('keydown', e => {
  keys.add(e.code)
  const mod = e.ctrlKey || e.metaKey
  const k = e.key.toLowerCase()
  if (e.key === 'Escape') { hideAllMenus(); return }
  if (mod && e.shiftKey && k === 'p') { e.preventDefault(); actions.palette('cmds') }
  else if (mod && e.shiftKey && k === 'f') { e.preventDefault(); setSidebarView('search') }
  else if (mod && e.shiftKey && k === 'e') { e.preventDefault(); actions.toggleSidebar() }
  else if (mod && k === 'e') { e.preventDefault(); actions.palette('files') }
  else if (mod && e.shiftKey && k === 'i') { e.preventDefault(); actions.toggleInspector() }
  else if (mod && k === 's') { e.preventDefault(); run(actions.save)() }
  else if (mod && k === 'w') { e.preventDefault(); if (active) run(() => closeTab(active))() }
  else if (mod && k === 'b') { e.preventDefault(); run(actions.build)() }
  else if (mod && k === 't') { e.preventDefault(); run(actions.test)() }
  else if (mod && k === 'j') { e.preventDefault(); actions.toggleBottom() }
  else if (mod && k === 'n') { e.preventDefault(); run(actions.new)() }
  else if (mod && k === 'p') { e.preventDefault(); run(actions.print)() }
  else if (mod && e.shiftKey && k === 'v') { e.preventDefault(); run(actions.validate)() }
  else if (mod && e.shiftKey && k === 'r') { e.preventDefault(); run(actions.render)() }
  else if (mod && k === '1') { e.preventDefault(); switchPane('code') }
  else if (mod && k === '2') { e.preventDefault(); switchPane('scene') }
  else if (mod && k === '3') { e.preventDefault(); switchPane('studio') }
  else if (mod && k === '4') { e.preventDefault(); switchPane('mcp') }
  else if (mod && k === '5') { e.preventDefault(); switchPane('profiler') }
  else if (mod && k === '6') { e.preventDefault(); switchPane('triggers') }
  else if (mod && k === '7') { e.preventDefault(); switchPane('npcs') }
  else if (mod && k === '8') { e.preventDefault(); switchPane('playtest') }
  else if (mod && k === '9') { e.preventDefault(); switchPane('ai') }
  else if (mod && k === '0') { e.preventDefault(); switchPane('director') }
  else if (mod && e.shiftKey && k === 'g') { e.preventDefault(); switchPane('gameplay') }
  else if (mod && e.shiftKey && k === 't') { e.preventDefault(); switchPane('traffic') }
  else if (mod && e.shiftKey && k === 'c') { e.preventDefault(); switchPane('characters') }
  else if (e.key === 'F5') { e.preventDefault(); run(actions.play)() }
  else if (e.key === 'F7') { e.preventDefault(); run(actions.buildGame)() }
  else if (e.key === 'F3') { e.preventDefault(); toggleF3() }
  else if (e.key === 'F10' && model?.session) { e.preventDefault(); run(() => studio('step'))() }
  else if (e.key === 'F11') { e.preventDefault(); if (!document.fullscreenElement) document.documentElement.requestFullscreen().catch(() => {}); else document.exitFullscreen().catch(() => {}) }
})
document.addEventListener('keyup', e => keys.delete(e.code))
window.addEventListener('blur', () => keys.clear())
window.addEventListener('focus', () => {
  if (!scene || scene.text !== scene.original) return
  invoke('reload_scene', { path: scene.path }).then(text => {
    if (!text || text === scene.text) return
    scene.original = scene.text = text
    if (active === scene) { editor.value = text; highlight() }
    tabBar(); inspector()
    if (pane === 'scene') draw()
  }).catch(() => {})
})
window.addEventListener('beforeunload', e => {
  if (Array.from(tabs.values()).some(t => t.text !== t.original) || levelBuilderDirty()) {
    e.preventDefault(); e.returnValue = ''
  }
})

/* Boot */
async function boot() {
  applyLayoutPrefs()
  wireSplitters()
  const savedLight = pref('light', null)
  if (savedLight === '1') document.documentElement.classList.add('light')
  info = JSON.parse(await invoke('project'))
  if (savedLight === null && info.light) document.documentElement.classList.add('light')
  else info.light = document.documentElement.classList.contains('light')

  $('project').textContent = info.name
  $('projectBtn').title = info.root + ' (click to switch project)'
  $('engine').textContent = info.cli ? '● Engine Online' : '○ CLI Offline'
  $('engine').classList.toggle('offline', !info.cli)
  files()
  renderMcpTools()
  await loadPrefabs()
  updateWelcome()
  updateBreadcrumbs()
  inspector()
  showProblems()
  setBottomOpen(false, 'problems')
  startHotReloadLoop()

  const initial = info.files.find(p => p === 'src/game.cpp')
    || info.files.find(p => p.endsWith('.scene.json'))
    || info.files.find(p => p.endsWith('.model.json'))
    || info.files.find(p => p === 'README.md')
  if (initial) await open(initial)
  else status('Ready — ' + info.name)
}

/* Live Hot-Reload, Profiler, Prefabs & Visual Trigger Graph */
let hotReloadOn = true
let hotReloadTimer = 0
let profilerTimer = 0
let prefabCatalog = []
let triggerGraphText = ''
let triggerLoaded = false

async function loadPrefabs() {
  try {
    const res = JSON.parse(await invoke('prefabs_list'))
    prefabCatalog = Array.isArray(res.prefabs) ? res.prefabs : []
  } catch {
    prefabCatalog = []
  }
}

async function spawnPrefab(name, count, radius) {
  if (!scene) return
  const nextText = await invoke('prefab_spawn', {
    sceneText: scene.text,
    prefabName: name,
    count,
    radius,
  })
  scene.text = nextText
  if (active === scene) {
    active.text = nextText
    editor.value = nextText
    highlight()
  }
  try { selected = JSON.parse(scene.text).entities.length - 1 } catch {}
  tabBar(); files(); inspector()
  if (pane === 'scene') draw('frame')
  toast(`Spawned ${count}× ${name}${count > 1 ? ' (instanced scatter)' : ''}`, 'ok')
}

function startHotReloadLoop() {
  if (hotReloadTimer) clearInterval(hotReloadTimer)
  hotReloadTimer = setInterval(async () => {
    if (!hotReloadOn || !info) return
    try {
      const res = JSON.parse(await invoke('hot_reload_poll'))
      if (!Array.isArray(res.events) || !res.events.length) return
      const first = res.events[0]
      if (first.kind === 'scene' && scene && scene.text === scene.original) {
        const text = await invoke('reload_scene', { path: scene.path })
        if (text && text !== scene.text) {
          scene.original = scene.text = text
          if (active === scene) { editor.value = text; highlight() }
          tabBar(); inspector()
          if (pane === 'scene') draw()
        }
      } else if (first.kind === 'shader' || first.kind === 'texture' || first.kind === 'material') {
        if (pane === 'scene' && scene) draw()
        if (pane === 'studio') await refreshStudioFrame()
      }
      toast(`Hot-reloaded ${res.events.length} ${first.kind}${res.events.length > 1 ? 's' : ''}: ${first.path}`, 'ok')
      status(`Hot-reloaded ${first.path}`)
    } catch {}
  }, 900)
  if (profilerTimer) clearInterval(profilerTimer)
  profilerTimer = setInterval(() => {
    if (pane === 'profiler') refreshProfiler().catch(() => {})
  }, 850)
}

$('hotReloadBtn')?.addEventListener('click', () => {
  hotReloadOn = !hotReloadOn
  $('hotReloadBtn').classList.toggle('active', hotReloadOn)
  status(hotReloadOn ? 'Live hot-reload active' : 'Live hot-reload paused')
})

async function refreshProfiler() {
  const p = JSON.parse(await invoke('profiler_snapshot'))
  $('profFps').textContent = p.fps > 0 ? p.fps.toFixed(1) : '--'
  $('profLastMs').textContent = `${p.last_ms.toFixed(1)} ms`
  $('profP95Ms').textContent = `${p.p95_ms.toFixed(1)} ms`
  const scalePct = Math.round((p.auto_scale || p.render_scale || 1) * 100)
  $('profScale').textContent = `${scalePct}%`
  $('profDraws').textContent = String(p.draw_calls ?? 0)
  $('profInstanced').textContent = String(p.instanced_entities ?? 0)
  $('profTris').textContent = String(p.triangles ?? 0)
  $('profRam').textContent = p.rss_mb > 0 ? `${p.rss_mb.toFixed(0)} MB` : '-- MB'
  const totalGb = p.total_ram_mb > 0 ? (p.total_ram_mb / 1024).toFixed(1) + ' GB RAM' : 'N/A'
  $('profRamTotal').textContent = `${p.quality || 'High'} · ${totalGb}`

  const dynBtn = $('profDynResBtn')
  if (dynBtn) {
    dynBtn.classList.toggle('active', !!p.dynamic_res)
    dynBtn.textContent = `Auto Dynamic Res: ${p.dynamic_res ? 'ON' : 'OFF'}`
  }
  const emaPct = Math.min(100, (p.ema_ms / 33.3) * 100)
  $('profBarEma').style.width = `${emaPct.toFixed(1)}%`
  $('profBarEmaVal').textContent = `${p.ema_ms.toFixed(1)} ms`
  $('profBarScale').style.width = `${Math.max(10, Math.min(100, scalePct))}%`
  $('profBarScaleVal').textContent = `${scalePct}%`
  const ramPct = p.total_ram_mb > 0 ? Math.min(100, (p.rss_mb / p.total_ram_mb) * 100) : 0
  $('profBarRam').style.width = `${Math.max(2, ramPct).toFixed(1)}%`
  $('profBarRamVal').textContent = `${ramPct.toFixed(1)}%`

  drawProfilerChart(Array.isArray(p.history) ? p.history : [])
  await refreshAutoTuner().catch(() => {})
}

function drawProfilerChart(samples) {
  const canvas = $('profChart')
  if (!canvas) return
  const c = canvas.getContext('2d')
  const w = canvas.width, h = canvas.height
  c.clearRect(0, 0, w, h)
  const maxMs = Math.max(25, ...samples, 20)
  // 16.6ms 60 FPS target line
  const y60 = h - (16.6 / maxMs) * (h - 20) - 8
  c.strokeStyle = 'rgba(52, 211, 153, 0.55)'
  c.setLineDash([5, 5])
  c.beginPath(); c.moveTo(0, y60); c.lineTo(w, y60); c.stroke()
  c.setLineDash([])
  c.fillStyle = 'rgba(52, 211, 153, 0.85)'
  c.font = '11px monospace'
  c.fillText('16.6 ms (60 FPS)', 8, Math.max(14, y60 - 5))

  if (!samples.length) {
    c.fillStyle = 'rgba(148, 163, 184, 0.7)'
    c.font = '12px sans-serif'
    c.fillText('Render a scene or play in Studio to record frame-time samples.', 16, h / 2)
    return
  }
  c.strokeStyle = '#38bdf8'
  c.lineWidth = 2
  c.beginPath()
  samples.forEach((v, i) => {
    const x = samples.length === 1 ? w / 2 : (i / (samples.length - 1)) * (w - 16) + 8
    const y = h - (Math.min(v, maxMs) / maxMs) * (h - 20) - 8
    if (i === 0) c.moveTo(x, y); else c.lineTo(x, y)
  })
  c.stroke()
}

$('profRefreshBtn')?.addEventListener('click', run(refreshProfiler))
$('profDynResBtn')?.addEventListener('click', run(async () => {
  const cur = $('profDynResBtn').classList.contains('active')
  await invoke('set_dynamic_res', { enabled: !cur })
  await refreshProfiler()
  toast(`Auto dynamic resolution ${!cur ? 'enabled' : 'disabled'}`, 'ok')
}))

function renderAutoTuner(r) {
  const badge = $('atTierBadge')
  if (badge) {
    badge.textContent = r.low_spec_detected ? '8 GB / iGPU Mode' : 'Standard Headroom'
    badge.className = 'pt-badge ' + (r.low_spec_detected ? 'warning' : 'info')
  }
  if ($('atSummary')) $('atSummary').textContent = r.summary || 'Profiler analysis complete.'
  if ($('atScore')) $('atScore').textContent = `${r.health_score ?? 100}/100`
  if ($('atProjected')) {
    const cur = Number(r.current_ms || 0)
    const next = Number(r.estimated_ms_after || 0)
    $('atProjected').textContent = cur > 0
      ? `${cur.toFixed(1)} → ${next.toFixed(1)} ms`
      : `${(r.target_ms || 16.7).toFixed(1)} ms budget`
  }
  if ($('atDrawsSaved')) $('atDrawsSaved').textContent = `-${r.estimated_draw_calls_saved ?? 0}`
  if ($('atPreset')) $('atPreset').textContent = r.recommended_quality || 'High'
  const allBtn = $('atApplyAllBtn')
  if (allBtn) {
    const list = Array.isArray(r.actions) ? r.actions : []
    allBtn.disabled = !list.length
  }
  const wrap = $('atActions')
  if (!wrap) return
  const list = Array.isArray(r.actions) ? r.actions : []
  if (!list.length) {
    const ok = document.createElement('div')
    ok.className = 'at-empty'
    ok.textContent = `Clean frame budget for ${r.target_fps || 60} FPS — no low-spec optimizations needed right now.`
    wrap.replaceChildren(ok)
    return
  }
  wrap.replaceChildren(...list.map(a => {
    const card = document.createElement('div')
    const sev = a.severity || 'info'
    card.className = 'at-item ' + sev
    const top = document.createElement('div'); top.className = 'at-item-top'
    const meta = document.createElement('div'); meta.className = 'at-item-meta'
    const bSev = document.createElement('span'); bSev.className = 'pt-badge ' + (sev === 'critical' ? 'error' : sev); bSev.textContent = sev
    const bCat = document.createElement('span'); bCat.className = 'pt-badge'; bCat.textContent = a.category || 'tune'
    const title = document.createElement('span'); title.textContent = a.title || a.id
    meta.append(bSev, bCat, title)
    const applyBtn = button('Apply', () => applyAutoTune(a.id))
    applyBtn.className = 'ins-chip active'
    top.append(meta, applyBtn)
    const vals = document.createElement('div'); vals.className = 'at-item-vals'
    const saveTag = a.estimated_ms_saved > 0 ? `  (est. -${Number(a.estimated_ms_saved).toFixed(1)} ms)` : ''
    vals.textContent = `${a.current_value}  →  ${a.recommended_value}${saveTag}`
    const reason = document.createElement('div'); reason.className = 'at-item-reason'; reason.textContent = a.reason || ''
    card.append(top, vals, reason)
    return card
  }))
}

async function refreshAutoTuner() {
  const targetFps = Number($('atTargetFps')?.value || 60)
  const r = JSON.parse(await invoke('autotune_analyze', { targetFps }))
  renderAutoTuner(r)
  return r
}

async function applyAutoTune(actionId) {
  const targetFps = Number($('atTargetFps')?.value || 60)
  const res = JSON.parse(await invoke('autotune_apply', { actionId, targetFps }))
  if (res.scene_text) syncSceneTab(res.scene_path, res.scene_text)
  await refreshProject()
  await refreshProfiler()
  if (res.report) renderAutoTuner(res.report)
  status(res.message || 'Auto-tune applied')
  toast(res.message || 'Auto-tune applied', 'ok')
}

$('atAnalyzeBtn')?.addEventListener('click', run(refreshAutoTuner))
$('atApplyAllBtn')?.addEventListener('click', run(() => applyAutoTune('all')))
$('atTargetFps')?.addEventListener('change', run(refreshAutoTuner))

async function loadTriggers(preset = '') {
  if (!preset && triggerLoaded) return
  triggerGraphText = await invoke('trigger_graph_load', {
    path: 'logic/main.triggers.json',
    preset: preset || null,
  })
  triggerLoaded = true
  if ($('trigJson')) $('trigJson').value = triggerGraphText
  if (preset && $('trigPreset')) $('trigPreset').value = preset
  if (preset === 'coin_pickup') {
    $('trigEvent').value = 'on_pickup'; $('trigTarget').value = 'coin'
  } else if (preset === 'quest_npc') {
    $('trigEvent').value = 'on_interact'; $('trigTarget').value = 'npc_guide'
  } else if (preset === 'locked_door') {
    $('trigEvent').value = 'on_interact'; $('trigTarget').value = 'door_01'
  }
  renderTriggerGraph(triggerGraphText)
}

function renderTriggerGraph(text) {
  const board = $('trigBoard')
  if (!board) return
  let doc
  try { doc = JSON.parse(text) } catch { return }
  const nodes = Array.isArray(doc.nodes) ? doc.nodes : []
  const edges = Array.isArray(doc.edges) ? doc.edges : []
  if ($('trigCount')) $('trigCount').textContent = `${nodes.length} nodes · ${edges.length} edges`
  board.replaceChildren(...nodes.map(n => {
    const card = document.createElement('div')
    const kindCls = n.kind?.startsWith('on_') ? 'event' : n.kind === 'condition' ? 'condition' : 'action'
    card.className = 'trig-node ' + kindCls
    const head = document.createElement('div'); head.className = 'trig-node-head'
    const k = document.createElement('span'); k.className = 'trig-node-kind'; k.textContent = n.kind
    const id = document.createElement('span'); id.className = 'trig-node-id'; id.textContent = n.id
    head.append(k, id)
    const meta = document.createElement('div'); meta.className = 'trig-node-meta'
    meta.textContent = n.kind === 'condition'
      ? `${n.target} ${n.op || '=='} ${n.value}`
      : [n.target, n.value].filter(Boolean).join(' · ') || '—'
    card.append(head, meta)
    const out = edges.filter(e => e.from === n.id)
    if (out.length) {
      const wrap = document.createElement('div'); wrap.className = 'trig-edges'
      for (const e of out) {
        const pill = document.createElement('span')
        pill.className = 'trig-edge-pill' + (e.branch ? ' ' + e.branch : '')
        pill.textContent = `${e.branch ? e.branch + ' ' : ''}→ ${e.to}`
        wrap.append(pill)
      }
      card.append(wrap)
    }
    return card
  }))
  if (typeof dbgApplyBoardDecorations === 'function') dbgApplyBoardDecorations()
}

async function saveTriggers() {
  const raw = $('trigJson').value
  const saved = await invoke('trigger_graph_save', { path: 'logic/main.triggers.json', jsonText: raw })
  triggerGraphText = raw
  renderTriggerGraph(raw)
  await refreshProject()
  toast(`Saved ${saved}`, 'ok')
}

async function testFireTriggers() {
  const raw = $('trigJson').value
  renderTriggerGraph(raw)
  const flags = { has_key: $('trigFlagKey').checked ? 'true' : 'false' }
  const res = JSON.parse(await invoke('trigger_graph_test', {
    jsonText: raw,
    eventKind: $('trigEvent').value.trim(),
    target: $('trigTarget').value.trim(),
    flagsJson: JSON.stringify(flags),
  }))
  $('trigLog').textContent = (res.log || []).join('\n')
}

$('trigLoadBtn')?.addEventListener('click', run(() => loadTriggers($('trigPreset').value)))
$('trigSaveBtn')?.addEventListener('click', run(saveTriggers))
$('trigTestBtn')?.addEventListener('click', run(testFireTriggers))
$('trigJson')?.addEventListener('input', () => renderTriggerGraph($('trigJson').value))
/* Branching Dialogue & Quest Editor (inside Triggers pane, Ctrl+6) */
const DQ_PATH = 'logic/dialogue/main.dialogue.json'
const DQ_TRIG_PATH = 'logic/main.triggers.json'
let dqGraph = null
let dqSelectedNode = ''
let dqLoaded = false
let dqPlayNode = ''
let dqPlayFlags = {}
let dqPlayLog = []
let dqSounds = []
let dqTypeTimer = null
function dqBlankChoice(text = 'New choice', target = '') {
  return { text, target, condition_flag: '', condition_op: '==', condition_value: '', set_flag: '', set_value: '', add_score: 0, score_flag: '', advance_quest: '', quest_step: '', sound: '' }
}
function dqBlankNode(id) {
  return { id, speaker: '', text: '', sound: '', typewriter_speed: 0, text_color: '', font_size: 0, x: 24, y: 40, choices: [dqBlankChoice('Farewell', '')] }
}
async function dqLoadSounds() {
  try {
    const raw = await invoke('dialogue_list_sounds')
    const parsed = typeof raw === 'string' ? JSON.parse(raw) : raw
    dqSounds = Array.isArray(parsed.sounds) ? parsed.sounds : []
  } catch { dqSounds = [] }
}
function dqSoundSelect(current, onchange) {
  const label = document.createElement('label')
  const span = document.createElement('span'); span.textContent = 'Sound (plays in game)'
  const sel = document.createElement('select')
  sel.replaceChildren(new Option('(none)', ''))
  for (const path of dqSounds) sel.append(new Option(path, path))
  if (current && !dqSounds.includes(current)) sel.append(new Option(current, current))
  sel.value = current || ''
  sel.onchange = () => { onchange(sel.value); if (sel.value) dqPreviewSound(sel.value) }
  label.append(span, sel)
  return label
}
function dqPreviewSound(path) {
  if (!path) return
  try {
    const audio = new Audio(path)
    audio.volume = 0.6
    audio.play().catch(() => {})
  } catch { /* preview is best-effort in the editor */ }
}
function dqStyleText(node) {
  const bits = []
  if (node && Number(node.typewriter_speed || 0) > 0) bits.push(`typewriter ${node.typewriter_speed} chars/s`)
  if (node && node.text_color) bits.push(`color ${node.text_color}`)
  if (node && Number(node.font_size || 0) > 0) bits.push(`${node.font_size}px`)
  if (node && node.sound) bits.push(`🔊 ${node.sound}`)
  return bits.join(' · ')
}
function dqNodeIds() { return dqGraph ? dqGraph.nodes.map(n => n.id) : [] }
function dqFindNode(id) { return dqGraph ? dqGraph.nodes.find(n => n.id === id) : null }
function dqParseFlags(text) {
  const out = {}
  for (const part of String(text || '').split(',')) {
    const [k, ...rest] = part.split('=')
    const key = (k || '').trim()
    if (key) out[key] = rest.join('=').trim()
  }
  return out
}
function dqEvalCompare(cur, op, expect) {
  const a = Number(cur), b = Number(expect)
  const numeric = cur !== '' && expect !== '' && Number.isFinite(a) && Number.isFinite(b)
  const x = numeric ? a : String(cur ?? '')
  const y = numeric ? b : String(expect ?? '')
  switch (op || '==') {
    case '!=': return x !== y
    case '<': return x < y
    case '<=': return x <= y
    case '>': return x > y
    case '>=': return x >= y
    default: return x === y
  }
}
function dqChoiceAvailable(choice, flags) {
  if (!choice.condition_flag) return true
  const expect = choice.condition_value || 'true'
  return dqEvalCompare(flags[choice.condition_flag] ?? '', choice.condition_op || '==', expect)
}
function dqChoiceEffects(choice) {
  const fx = []
  if (choice.sound) fx.push(`🔊 ${choice.sound}`)
  if (choice.condition_flag) fx.push(`needs ${choice.condition_flag} ${choice.condition_op || '=='} ${choice.condition_value || 'true'}`)
  if (choice.set_flag) fx.push(`set ${choice.set_flag}=${choice.set_value || 'true'}`)
  if (Number(choice.add_score || 0) !== 0) fx.push(`${choice.add_score > 0 ? '+' : ''}${choice.add_score} ${choice.score_flag || 'score'}`)
  if (choice.advance_quest) fx.push(`quest ${choice.advance_quest} → ${choice.quest_step || ''}`)
  return fx.join(' · ')
}
function dqValidateLocal() {
  const issues = []
  if (!dqGraph) return issues
  const ids = new Set()
  for (const n of dqGraph.nodes) {
    if (!n.id) issues.push({ level: 'error', text: 'error: dialogue node with empty id' })
    else if (ids.has(n.id)) issues.push({ level: 'error', text: `error: duplicate dialogue node id '${n.id}'` })
    ids.add(n.id)
    if (!String(n.text || '').trim()) issues.push({ level: 'warning', text: `warning: node '${n.id}' has empty dialogue text` })
    for (const c of n.choices || []) {
      if (c.target && !ids.has(c.target) && !dqGraph.nodes.some(m => m.id === c.target)) {
        issues.push({ level: 'error', text: `error: node '${n.id}' choice '${c.text}' jumps to missing node '${c.target}'` })
      }
      if (c.advance_quest && !dqGraph.quests.some(q => q.id === c.advance_quest)) {
        issues.push({ level: 'error', text: `error: node '${n.id}' advances unknown quest '${c.advance_quest}'` })
      }
    }
  }
  if (!dqGraph.start_node) issues.push({ level: 'error', text: 'error: no start node set' })
  else if (!dqGraph.nodes.some(n => n.id === dqGraph.start_node)) issues.push({ level: 'error', text: `error: start node '${dqGraph.start_node}' not found` })
  if (dqGraph.start_node && dqGraph.nodes.some(n => n.id === dqGraph.start_node)) {
    const seen = new Set()
    const queue = [dqGraph.start_node]
    while (queue.length) {
      const id = queue.shift()
      if (seen.has(id)) continue
      seen.add(id)
      const node = dqFindNode(id)
      if (node) for (const c of node.choices || []) if (c.target) queue.push(c.target)
    }
    for (const n of dqGraph.nodes) {
      if (n.id && !seen.has(n.id)) issues.push({ level: 'warning', text: `warning: node '${n.id}' is unreachable from start '${dqGraph.start_node}'` })
    }
  }
  return issues
}
function dqCollectFromEditor() {
  if (!dqGraph) return
  if ($('dqId')) dqGraph.id = $('dqId').value.trim()
  if ($('dqNpcId')) dqGraph.npc_id = $('dqNpcId').value.trim()
  if ($('dqNpcName')) dqGraph.npc_name = $('dqNpcName').value.trim()
  if ($('dqStartNode')) dqGraph.start_node = $('dqStartNode').value
  const node = dqFindNode(dqSelectedNode)
  if (node && $('dqNodeId')) {
    node.id = $('dqNodeId').value.trim() || node.id
    node.speaker = $('dqNodeSpeaker')?.value || ''
    node.text = $('dqNodeText')?.value || ''
    node.sound = $('dqNodeSound')?.value || ''
    node.typewriter_speed = Number($('dqNodeTw')?.value || 0) || 0
    node.text_color = $('dqNodeColor')?.value || ''
    node.font_size = Number($('dqNodeSize')?.value || 0) || 0
    if (dqGraph.start_node === dqSelectedNode) dqGraph.start_node = node.id
    dqSelectedNode = node.id
  }
}
function dqSceneNpcs() {
  const out = []
  const tab = scene && typeof scene === 'object' ? scene : null
  const entities = tab && Array.isArray(tab.entities) ? tab.entities : []
  for (const ent of entities) {
    const extras = Array.isArray(ent.extra) ? ent.extra : []
    const hit = extras.find(e => Array.isArray(e) && e[0] === 'npc')
    if (hit) out.push({ name: ent.name || '', id: (hit[1] && hit[1].id) || '' })
  }
  return out
}
function dqRefreshNpcSelect() {
  const sel = $('dqNpcSelect')
  if (!sel) return
  const npcs = dqSceneNpcs()
  const current = sel.value
  sel.replaceChildren(new Option(npcs.length ? 'NPC in scene…' : 'No scene NPCs yet', ''))
  for (const n of npcs) sel.append(new Option(`${n.name}${n.id ? ` (${n.id})` : ''}`, n.name))
  if (current && npcs.some(n => n.name === current)) sel.value = current
}
function dqRenderIssues(issues) {
  const wrap = $('dqIssues')
  if (!wrap) return
  if (!issues.length) {
    const ok = document.createElement('div')
    ok.className = 'dq-issue'
    ok.textContent = '✓ No problems — graph is ready to compile.'
    wrap.replaceChildren(ok)
    return
  }
  wrap.replaceChildren(...issues.map(i => {
    const d = document.createElement('div')
    d.className = 'dq-issue ' + i.level
    d.textContent = i.text
    return d
  }))
}
function dqRenderBoard() {
  const board = $('dqBoard')
  if (!board || !dqGraph) return
  if ($('dqCount')) $('dqCount').textContent = `${dqGraph.nodes.length} nodes · ${dqGraph.quests.length} quests`
  const startSel = $('dqStartNode')
  if (startSel) {
    const cur = startSel.value || dqGraph.start_node
    startSel.replaceChildren(...dqGraph.nodes.map(n => new Option(n.id, n.id)))
    if (dqGraph.nodes.some(n => n.id === cur)) startSel.value = cur
    else if (dqGraph.nodes.length) startSel.value = dqGraph.nodes[0].id
  }
  if (!dqGraph.nodes.length) {
    board.replaceChildren(Object.assign(document.createElement('div'), { className: 'dq-node-text', textContent: 'No nodes yet — click ＋ Add Node.' }))
    return
  }
  board.replaceChildren(...dqGraph.nodes.map(n => {
    const card = document.createElement('button')
    card.type = 'button'
    card.className = 'dq-node' + (n.id === dqSelectedNode ? ' selected' : '')
    const head = document.createElement('div'); head.className = 'dq-node-head'
    const idSpan = document.createElement('span'); idSpan.className = 'dq-node-id'; idSpan.textContent = n.id || '(no id)'
    const spk = document.createElement('span'); spk.className = 'dq-node-speaker'
    spk.textContent = (n.id === dqGraph.start_node ? 'START · ' : '') + (n.speaker || dqGraph.npc_name || 'NPC')
    head.append(idSpan, spk)
    const txt = document.createElement('div'); txt.className = 'dq-node-text'; txt.textContent = n.text || '—'
    card.append(head, txt)
    const styleHint = dqStyleText(n)
    if (styleHint) {
      const hint = document.createElement('div'); hint.className = 'dq-node-style'; hint.textContent = styleHint
      card.append(hint)
    }
    const wrap = document.createElement('div'); wrap.className = 'dq-node-choices'
    for (const c of n.choices || []) {
      const pill = document.createElement('span')
      const gated = !!c.condition_flag
      pill.className = 'dq-choice-pill' + (gated ? ' gated' : '') + (!c.target ? ' end' : '')
      const fx = dqChoiceEffects(c)
      pill.textContent = `“${c.text}” → ${c.target || 'END'}${fx ? ' · ' + fx : ''}`
      wrap.append(pill)
    }
    card.append(wrap)
    card.onclick = () => { dqCollectFromEditor(); dqSelectedNode = n.id; dqRenderAll() }
    return card
  }))
}
function dqField(labelText, initial, oninput, wide = false) {
  const label = document.createElement('label')
  if (wide) label.className = 'dq-wide'
  const span = document.createElement('span'); span.textContent = labelText
  const input = document.createElement('input')
  input.value = initial ?? ''
  input.oninput = () => { oninput(input.value); dqRenderBoard(); dqRenderIssues(dqValidateLocal()) }
  label.append(span, input)
  return label
}
function dqTargetSelect(choice, onchange) {
  const label = document.createElement('label')
  const span = document.createElement('span'); span.textContent = 'Next Node (blank = End)'
  const sel = document.createElement('select')
  sel.replaceChildren(new Option('(End conversation)', ''))
  for (const id of dqNodeIds()) sel.append(new Option(id, id))
  sel.value = choice.target || ''
  sel.onchange = () => { choice.target = sel.value; onchange() }
  label.append(span, sel)
  return label
}
function dqQuestSelect(choice, onchange) {
  const label = document.createElement('label')
  const span = document.createElement('span'); span.textContent = 'Advance Quest'
  const sel = document.createElement('select')
  sel.replaceChildren(new Option('(none)', ''))
  for (const q of dqGraph.quests) sel.append(new Option(`${q.id} — ${q.title || q.id}`, q.id))
  sel.value = choice.advance_quest || ''
  sel.onchange = () => { choice.advance_quest = sel.value; onchange() }
  label.append(span, sel)
  return label
}
function dqStepSelect(choice, onchange) {
  const label = document.createElement('label')
  const span = document.createElement('span'); span.textContent = 'Quest Step'
  const sel = document.createElement('select')
  sel.replaceChildren(new Option('(first step)', ''))
  const q = dqGraph.quests.find(x => x.id === choice.advance_quest)
  if (q) for (const s of q.steps) sel.append(new Option(`${s.id} — ${s.title || s.id}`, s.id))
  sel.value = choice.quest_step || ''
  sel.onchange = () => { choice.quest_step = sel.value; onchange() }
  label.append(span, sel)
  return label
}
function dqRenderChoices() {
  const wrap = $('dqChoices')
  if (!wrap) return
  const node = dqFindNode(dqSelectedNode)
  if (!node) { wrap.replaceChildren(); return }
  const cards = (node.choices || []).map((choice, idx) => {
    const card = document.createElement('div'); card.className = 'dq-choice-edit'
    const head = document.createElement('div'); head.className = 'dq-choice-edit-head'
    const title = document.createElement('span'); title.textContent = `CHOICE ${idx + 1}`
    const del = document.createElement('button'); del.type = 'button'; del.className = 'mini-btn'; del.textContent = 'Delete'
    del.onclick = () => { node.choices.splice(idx, 1); dqRenderAll() }
    head.append(title, del)
    const refresh = () => { dqRenderBoard(); dqRenderIssues(dqValidateLocal()); dqRenderPlay() }
    const form = document.createElement('div'); form.className = 'dq-form'
    form.append(
      dqField('Choice Text', choice.text, v => { choice.text = v }, true),
      dqTargetSelect(choice, refresh),
      dqField('Condition Flag (e.g. gold)', choice.condition_flag, v => { choice.condition_flag = v; refresh() }),
      dqField('Condition Op (==, !=, >=…)', choice.condition_op || '==', v => { choice.condition_op = v; refresh() }),
      dqField('Condition Value', choice.condition_value, v => { choice.condition_value = v; refresh() }),
      dqField('Set Flag', choice.set_flag, v => { choice.set_flag = v; refresh() }),
      dqField('Set Value', choice.set_value, v => { choice.set_value = v; refresh() }),
      dqField('Score/Gold Delta (e.g. -50)', choice.add_score ?? 0, v => { choice.add_score = Number(v) || 0; refresh() }),
      dqField('Score Flag (gold/score)', choice.score_flag, v => { choice.score_flag = v; refresh() }),
      dqQuestSelect(choice, () => { choice.quest_step = ''; dqRenderAll() }),
      dqStepSelect(choice, refresh),
      dqSoundSelect(choice.sound || '', v => { choice.sound = v; refresh() }),
    )
    card.append(head, form)
    return card
  })
  wrap.replaceChildren(...cards)
}
function dqRenderQuests() {
  const wrap = $('dqQuests')
  if (!wrap || !dqGraph) return
  if (!dqGraph.quests.length) {
    wrap.replaceChildren(Object.assign(document.createElement('div'), { className: 'dq-node-text', textContent: 'No quests yet — click ＋ Add Quest.' }))
    return
  }
  wrap.replaceChildren(...dqGraph.quests.map((q, qi) => {
    const card = document.createElement('div'); card.className = 'dq-quest-edit'
    const head = document.createElement('div'); head.className = 'dq-quest-edit-head'
    const title = document.createElement('span'); title.textContent = `QUEST ${qi + 1}`
    const del = document.createElement('button'); del.type = 'button'; del.className = 'mini-btn'; del.textContent = 'Delete'
    del.onclick = () => { dqCollectFromEditor(); dqGraph.quests.splice(qi, 1); dqRenderAll() }
    head.append(title, del)
    const form = document.createElement('div'); form.className = 'dq-form'
    form.append(
      dqField('Quest ID', q.id, v => { q.id = v; dqRenderChoices() }),
      dqField('Title', q.title, v => { q.title = v }),
      dqField('Description', q.description, v => { q.description = v }, true),
    )
    card.append(head, form)
    for (const [si, step] of (q.steps || []).entries()) {
      const row = document.createElement('div'); row.className = 'dq-step-row'
      const mk = (labelText, val, fn) => {
        const lab = document.createElement('label')
        const sp = document.createElement('span'); sp.textContent = labelText
        const inp = document.createElement('input'); inp.value = val ?? ''
        inp.oninput = () => fn(inp.value)
        lab.append(sp, inp)
        return lab
      }
      row.append(
        mk('Step ID', step.id, v => { step.id = v; dqRenderChoices() }),
        mk('Title', step.title, v => { step.title = v }),
        mk('Objective', step.objective, v => { step.objective = v }),
        mk('Complete Flag', step.complete_flag, v => { step.complete_flag = v }),
      )
      const sDel = document.createElement('button'); sDel.type = 'button'; sDel.className = 'mini-btn'; sDel.textContent = `Delete step ${si + 1}`
      sDel.onclick = () => { q.steps.splice(si, 1); dqRenderAll() }
      card.append(row, sDel)
    }
    const addStep = document.createElement('button'); addStep.type = 'button'; addStep.className = 'mini-btn'; addStep.textContent = '＋ Add Step'
    addStep.onclick = () => { q.steps.push({ id: `step_${q.steps.length + 1}`, title: '', objective: '', complete_flag: '' }); dqRenderAll() }
    card.append(addStep)
    return card
  }))
}
function dqRenderPlay() {
  const bubble = $('dqPlayBubble')
  const choicesWrap = $('dqPlayChoices')
  const flagsPre = $('dqPlayFlags')
  if (!bubble || !choicesWrap || !dqGraph) return
  if ($('dqPlayGold') && !dqPlayFlags.gold) dqPlayFlags.gold = String($('dqPlayGold').value || 0)
  if ($('dqPlayScore') && !dqPlayFlags.score) dqPlayFlags.score = String($('dqPlayScore').value || 0)
  const node = dqFindNode(dqPlayNode)
  const speaker = node && node.speaker ? node.speaker : (dqGraph.npc_name || 'NPC')
  if (dqTypeTimer) { clearInterval(dqTypeTimer); dqTypeTimer = null }
  if (node) {
    const full = `${speaker}: ${node.text}`
    bubble.style.color = node.text_color || ''
    bubble.style.fontSize = Number(node.font_size || 0) > 0 ? `${node.font_size}px` : ''
    const speed = Number(node.typewriter_speed || 0)
    if (speed > 0 && full.length > 1) {
      let shown = 0
      bubble.textContent = ''
      dqTypeTimer = setInterval(() => {
        shown = Math.min(full.length, shown + Math.max(1, Math.round(speed / 10)))
        bubble.textContent = full.slice(0, shown)
        if (shown >= full.length) { clearInterval(dqTypeTimer); dqTypeTimer = null }
      }, 100)
    } else {
      bubble.textContent = full
    }
  } else {
    bubble.textContent = 'Press a choice below to start talking.'
  }
  if (flagsPre) flagsPre.textContent = 'flags: ' + JSON.stringify(dqPlayFlags, null, 0) + (dqPlayLog.length ? '\n' + dqPlayLog.slice(-6).join('\n') : '')
  if (!node) { choicesWrap.replaceChildren(); return }
  choicesWrap.replaceChildren(...(node.choices || []).map((c, idx) => {
    const b = document.createElement('button')
    b.type = 'button'
    b.className = 'dq-play-choice'
    const available = dqChoiceAvailable(c, dqPlayFlags)
    const fx = dqChoiceEffects(c)
    b.textContent = `“${c.text}”${fx ? ' · ' + fx : ''}${available ? '' : ' (hidden)'}`
    b.disabled = !available
    b.onclick = () => dqPlayPick(idx)
    return b
  }))
}
function dqPlayPick(idx) {
  const node = dqFindNode(dqPlayNode)
  if (!node) return
  const choice = (node.choices || [])[idx]
  if (!choice || !dqChoiceAvailable(choice, dqPlayFlags)) return
  dqPlayLog.push(`PLAYER: ${choice.text}`)
  if (choice.sound) { dqPlayLog.push(`play sound ${choice.sound}`); dqPreviewSound(choice.sound) }
  if (choice.set_flag) {
    dqPlayFlags[choice.set_flag] = choice.set_value || 'true'
    dqPlayLog.push(`set ${choice.set_flag} = ${choice.set_value || 'true'}`)
  }
  const delta = Number(choice.add_score || 0)
  if (delta !== 0) {
    const key = choice.score_flag || 'score'
    const cur = Number(dqPlayFlags[key] || 0) || 0
    dqPlayFlags[key] = String(cur + delta)
    dqPlayLog.push(`${key} ${cur} ${delta > 0 ? '+' : ''}${delta}`)
    if (key === 'gold' && $('dqPlayGold')) $('dqPlayGold').value = dqPlayFlags[key]
    if (key === 'score' && $('dqPlayScore')) $('dqPlayScore').value = dqPlayFlags[key]
  }
  if (choice.advance_quest) {
    dqPlayLog.push(`quest ${choice.advance_quest} → ${choice.quest_step || ''}`)
    const q = dqGraph.quests.find(x => x.id === choice.advance_quest)
    const step = q && (q.steps || []).find(s => s.id === choice.quest_step)
    if (step && step.complete_flag) {
      dqPlayFlags[step.complete_flag] = 'true'
      dqPlayLog.push(`set ${step.complete_flag} = true`)
    }
  }
  if (choice.target && dqFindNode(choice.target)) {
    dqPlayNode = choice.target
  } else {
    dqPlayLog.push('END conversation')
    dqPlayNode = ''
  }
  dqRenderPlay()
}
function dqResetPlay() {
  dqPlayFlags = {}
  if ($('dqPlayGold')) dqPlayFlags.gold = String($('dqPlayGold').value || 0)
  if ($('dqPlayScore')) dqPlayFlags.score = String($('dqPlayScore').value || 0)
  dqPlayLog = []
  dqPlayNode = dqGraph ? dqGraph.start_node : ''
  dqRenderPlay()
}
function dqRenderAll() {
  if (!dqGraph) return
  if ($('dqId')) $('dqId').value = dqGraph.id || ''
  if ($('dqNpcId')) $('dqNpcId').value = dqGraph.npc_id || ''
  if ($('dqNpcName')) $('dqNpcName').value = dqGraph.npc_name || ''
  if (!dqFindNode(dqSelectedNode)) dqSelectedNode = dqGraph.start_node || dqGraph.nodes[0]?.id || ''
  const node = dqFindNode(dqSelectedNode)
  if ($('dqEditorTitle')) $('dqEditorTitle').textContent = node ? `Node Editor — ${node.id}` : 'Node Editor'
  if ($('dqNodeId')) $('dqNodeId').value = node?.id || ''
  if ($('dqNodeSpeaker')) $('dqNodeSpeaker').value = node?.speaker || ''
  if ($('dqNodeText')) $('dqNodeText').value = node?.text || ''
  const dqSoundSel = $('dqNodeSound')
  if (dqSoundSel) {
    const cur = node?.sound || ''
    dqSoundSel.replaceChildren(new Option('(none)', ''))
    for (const path of dqSounds) dqSoundSel.append(new Option(path, path))
    if (cur && !dqSounds.includes(cur)) dqSoundSel.append(new Option(cur, cur))
    dqSoundSel.value = cur
  }
  if ($('dqNodeTw')) $('dqNodeTw').value = node?.typewriter_speed || 0
  if ($('dqNodeColor')) $('dqNodeColor').value = node?.text_color || ''
  if ($('dqNodeSize')) $('dqNodeSize').value = node?.font_size || 0
  dqRenderBoard()
  dqRenderChoices()
  dqRenderQuests()
  dqRenderIssues(dqValidateLocal())
  dqRenderPlay()
}
function dqSetGraph(graph, presetName = '') {
  dqGraph = graph
  dqGraph.nodes = Array.isArray(graph.nodes) ? graph.nodes : []
  dqGraph.quests = Array.isArray(graph.quests) ? graph.quests : []
  for (const n of dqGraph.nodes) {
    n.choices = Array.isArray(n.choices) ? n.choices : []
    n.sound = n.sound || ''
    n.typewriter_speed = Number(n.typewriter_speed || 0)
    n.text_color = n.text_color || ''
    n.font_size = Number(n.font_size || 0)
    for (const c of n.choices) {
      c.condition_op = c.condition_op || '=='
      c.add_score = Number(c.add_score || 0)
      c.sound = c.sound || ''
    }
  }
  dqSelectedNode = dqGraph.start_node || dqGraph.nodes[0]?.id || ''
  if (presetName && $('dqPreset')) $('dqPreset').value = presetName
  dqLoaded = true
  dqRefreshNpcSelect()
  dqRenderAll()
  dqResetPlay()
}
async function loadDialogue(preset = '') {
  await dqLoadSounds()
  if (!preset && dqLoaded) { dqRefreshNpcSelect(); dqRenderAll(); return }
  const text = await invoke('dialogue_load', { path: DQ_PATH, preset: preset || null })
  dqSetGraph(JSON.parse(text), preset)
  if ($('dqStatus')) $('dqStatus').textContent = preset ? `Loaded preset “${preset}”` : 'Loaded saved dialogue'
}
async function saveDialogue() {
  dqCollectFromEditor()
  const saved = await invoke('dialogue_save', { path: DQ_PATH, jsonText: JSON.stringify(dqGraph) })
  dqRenderIssues(dqValidateLocal())
  if ($('dqStatus')) $('dqStatus').textContent = `Saved ${saved}`
  toast(`Saved dialogue to ${saved}`, 'ok')
  await refreshProject()
}
async function compileDialogue() {
  dqCollectFromEditor()
  const issues = dqValidateLocal()
  const errors = issues.filter(i => i.level === 'error')
  if (errors.length) {
    dqRenderIssues(issues)
    toast(`Fix ${errors.length} dialogue error(s) before compiling`, 'warn')
    return null
  }
  const res = JSON.parse(await invoke('dialogue_compile_triggers', { jsonText: JSON.stringify(dqGraph), path: DQ_TRIG_PATH }))
  const trigText = typeof res.triggers === 'string' ? res.triggers : JSON.stringify(res.triggers, null, 2)
  if ($('trigJson')) $('trigJson').value = trigText
  triggerGraphText = trigText
  renderTriggerGraph(trigText)
  const serverIssues = Array.isArray(res.issues) ? res.issues : []
  dqRenderIssues(serverIssues.map(t => ({ level: String(t).startsWith('error:') ? 'error' : 'warning', text: String(t) })))
  if ($('dqStatus')) $('dqStatus').textContent = `Compiled into TriggerGraph preview — click Save .triggers.json above to persist, or Apply to NPC to merge now`
  toast('Dialogue compiled to triggers', 'ok')
  return res
}
async function applyDialogueToNpc() {
  dqCollectFromEditor()
  const npcName = $('dqNpcSelect')?.value || dqGraph.npc_name || ''
  const res = JSON.parse(await invoke('dialogue_apply_to_npc', {
    jsonText: JSON.stringify(dqGraph),
    dialoguePath: DQ_PATH,
    triggerPath: DQ_TRIG_PATH,
    npcEntityName: npcName || null,
  }))
  if (res.scene_text) syncSceneTab(res.scene_path, res.scene_text)
  triggerLoaded = false
  await loadTriggers()
  await refreshProject()
  const serverIssues = Array.isArray(res.issues) ? res.issues : []
  dqRenderIssues(serverIssues.map(t => ({ level: String(t).startsWith('error:') ? 'error' : 'warning', text: String(t) })))
  if ($('dqStatus')) $('dqStatus').textContent = `${res.message} — ${res.dialogue_path} · ${res.compiled_nodes} trigger nodes merged into ${res.trigger_path}`
  toast(res.message || 'Dialogue applied to NPC', 'ok')
}
function dqPresetForRole(role, behavior) {
  const text = `${role || ''} ${behavior || ''}`.toLowerCase()
  if (text.includes('merchant') || text.includes('vendor') || text.includes('trade') || text.includes('shop')) return 'merchant'
  if (text.includes('guard') || text.includes('soldier') || text.includes('watch')) return 'guard'
  return 'quest_giver'
}
async function createStarterDialogueForNpc(entityName, npcId, role, behavior, dialogueLine) {
  const preset = dqPresetForRole(role, behavior)
  const text = await invoke('dialogue_load', { path: DQ_PATH, preset })
  const graph = JSON.parse(text)
  graph.npc_name = entityName || graph.npc_name
  graph.npc_id = npcId || graph.npc_id
  if (dialogueLine && graph.nodes && graph.nodes[0]) graph.nodes[0].text = dialogueLine
  const res = JSON.parse(await invoke('dialogue_apply_to_npc', {
    jsonText: JSON.stringify(graph),
    dialoguePath: DQ_PATH,
    triggerPath: DQ_TRIG_PATH,
    npcEntityName: entityName || null,
  }))
  if (res.scene_text) syncSceneTab(res.scene_path, res.scene_text)
  triggerLoaded = false
  dqSetGraph(graph, preset)
  return res
}
$('dqLoadPresetBtn')?.addEventListener('click', run(() => loadDialogue($('dqPreset').value)))
$('dqLoadBtn')?.addEventListener('click', run(async () => { dqLoaded = false; await loadDialogue() }))
$('dqSaveBtn')?.addEventListener('click', run(saveDialogue))
$('dqCompileBtn')?.addEventListener('click', run(compileDialogue))
$('dqApplyBtn')?.addEventListener('click', run(applyDialogueToNpc))
$('dqPlayResetBtn')?.addEventListener('click', run(async () => { dqCollectFromEditor(); dqResetPlay() }))
$('dqPlayGold')?.addEventListener('change', run(async () => { dqPlayFlags.gold = String($('dqPlayGold').value || 0); dqRenderPlay() }))
$('dqPlayScore')?.addEventListener('change', run(async () => { dqPlayFlags.score = String($('dqPlayScore').value || 0); dqRenderPlay() }))
$('dqNpcSelect')?.addEventListener('change', e => {
  const name = e.target.value
  if (!name || !dqGraph) return
  const hit = dqSceneNpcs().find(n => n.name === name)
  dqGraph.npc_name = name
  if (hit && hit.id) dqGraph.npc_id = hit.id
  if ($('dqNpcName')) $('dqNpcName').value = dqGraph.npc_name
  if ($('dqNpcId')) $('dqNpcId').value = dqGraph.npc_id || ''
  dqRenderBoard()
  dqRenderPlay()
})
for (const id of ['dqId', 'dqNpcId', 'dqNpcName', 'dqStartNode']) {
  $(id)?.addEventListener('change', () => { dqCollectFromEditor(); dqRenderBoard(); dqRenderPlay() })
}
$('dqNodeId')?.addEventListener('change', () => { dqCollectFromEditor(); dqRenderAll() })
$('dqNodeSpeaker')?.addEventListener('input', () => { dqCollectFromEditor(); dqRenderBoard() })
$('dqNodeText')?.addEventListener('input', () => { dqCollectFromEditor(); dqRenderBoard(); dqRenderIssues(dqValidateLocal()); dqRenderPlay() })
$('dqNodeSound')?.addEventListener('change', e => { dqCollectFromEditor(); dqRenderBoard(); dqRenderPlay(); if (e.target.value) dqPreviewSound(e.target.value) })
$('dqNodeTw')?.addEventListener('input', () => { dqCollectFromEditor(); dqRenderBoard(); dqRenderPlay() })
$('dqNodeColor')?.addEventListener('input', () => { dqCollectFromEditor(); dqRenderBoard(); dqRenderPlay() })
$('dqNodeSize')?.addEventListener('input', () => { dqCollectFromEditor(); dqRenderBoard(); dqRenderPlay() })
$('dqAddNodeBtn')?.addEventListener('click', run(async () => {
  dqCollectFromEditor()
  const base = 'node'
  let n = 1
  let id = `${base}_${n}`
  while (dqFindNode(id)) { n += 1; id = `${base}_${n}` }
  const node = dqBlankNode(id)
  node.x = 24 + dqGraph.nodes.length * 24
  node.y = 40 + dqGraph.nodes.length * 36
  dqGraph.nodes.push(node)
  if (!dqGraph.start_node) dqGraph.start_node = id
  dqSelectedNode = id
  dqRenderAll()
}))
$('dqDeleteNodeBtn')?.addEventListener('click', run(async () => {
  dqCollectFromEditor()
  if (!dqGraph || !dqSelectedNode) return
  dqGraph.nodes = dqGraph.nodes.filter(n => n.id !== dqSelectedNode)
  if (dqGraph.start_node === dqSelectedNode) dqGraph.start_node = dqGraph.nodes[0]?.id || ''
  dqSelectedNode = dqGraph.start_node
  dqRenderAll()
}))
$('dqAddChoiceBtn')?.addEventListener('click', run(async () => {
  dqCollectFromEditor()
  const node = dqFindNode(dqSelectedNode)
  if (!node) return
  node.choices.push(dqBlankChoice())
  dqRenderAll()
}))
$('dqAddQuestBtn')?.addEventListener('click', run(async () => {
  dqCollectFromEditor()
  const quest = { id: `quest_${dqGraph.quests.length + 1}`, title: 'New Quest', description: '', steps: [{ id: 'step_1', title: 'First step', objective: '', complete_flag: '' }] }
  dqGraph.quests.push(quest)
  dqRenderAll()
}))
/* NPC Creator (Ctrl+7) & Auto Playtest Agent (Ctrl+8) */
let npcPresets = []
let npcSelectedRole = 'guard'
let npcSourceMode = 'scratch_glb'
let npcLoaded = false

const npcHex = (rgb, fb = '#3b82f6') => Array.isArray(rgb) && rgb.length >= 3 ? rgbToHex(rgb.slice(0, 3)) : fb

function syncNpcSourceMode() {
  for (const b of document.querySelectorAll('#npcModeRow button[data-mode]')) {
    b.classList.toggle('active', b.dataset.mode === npcSourceMode)
  }
  if ($('npcImportBox')) $('npcImportBox').hidden = npcSourceMode !== 'import_glb'
  if ($('npcScratchBox')) $('npcScratchBox').hidden = npcSourceMode === 'import_glb'
}

function applyNpcPreset(role) {
  const p = npcPresets.find(x => x.role === role) || npcPresets[0]
  if (!p) return
  npcSelectedRole = p.role
  if ($('npcRoleBadge')) $('npcRoleBadge').textContent = p.role
  if ($('npcName')) $('npcName').value = p.label
  if ($('npcId')) $('npcId').value = ''
  if ($('npcBehavior')) $('npcBehavior').value = p.behavior || 'patrol'
  if ($('npcHealth')) $('npcHealth').value = String(p.health ?? 100)
  if ($('npcSpeed')) $('npcSpeed').value = String(p.speed ?? 2.5)
  if ($('npcAggro')) $('npcAggro').value = String(p.aggro_range ?? 8)
  if ($('npcDialogue')) $('npcDialogue').value = p.dialogue || ''
  const a = p.appearance || {}
  if ($('npcBodyType')) $('npcBodyType').value = a.body_type || 'humanoid'
  if ($('npcAccessory')) $('npcAccessory').value = a.accessory || 'none'
  if ($('npcWeapon')) $('npcWeapon').value = a.weapon || 'none'
  if ($('npcHeight')) $('npcHeight').value = Number(a.height ?? 1.8).toFixed(2)
  if ($('npcHeadScale')) $('npcHeadScale').value = Number(a.head_scale ?? 1.0).toFixed(2)
  if ($('npcShoulders')) $('npcShoulders').value = Number(a.shoulder_width ?? 1.0).toFixed(2)
  if ($('npcColor1')) $('npcColor1').value = npcHex(a.primary_color, '#3b82f6')
  if ($('npcColor2')) $('npcColor2').value = npcHex(a.secondary_color, '#334155')
  if ($('npcColor3')) $('npcColor3').value = npcHex(a.accent_color, '#f59e0b')
  for (const btn of document.querySelectorAll('.npc-preset-btn')) {
    btn.classList.toggle('active', btn.dataset.role === npcSelectedRole)
  }
}

function renderNpcPresets() {
  const grid = $('npcPresetGrid')
  if (!grid) return
  grid.replaceChildren(...npcPresets.map(p => {
    const b = document.createElement('button')
    b.type = 'button'
    b.className = 'npc-preset-btn' + (p.role === npcSelectedRole ? ' active' : '')
    b.dataset.role = p.role
    const title = document.createElement('strong')
    const sw = document.createElement('span')
    sw.className = 'npc-swatch'
    sw.style.background = npcHex(p.appearance?.primary_color)
    title.append(sw, document.createTextNode(p.label))
    const sub = document.createElement('span')
    sub.textContent = `${p.behavior} · ${p.health} HP · ${p.appearance?.body_type || 'humanoid'}`
    b.append(title, sub)
    b.onclick = () => applyNpcPreset(p.role)
    return b
  }))
}

async function refreshNpcGlbs() {
  const res = JSON.parse(await invoke('npc_list_glbs'))
  const list = Array.isArray(res.glbs) ? res.glbs : []
  const sel = $('npcGlbSelect')
  if (!sel) return
  if (!list.length) {
    sel.replaceChildren(new Option('No .glb files in project yet', ''))
  } else {
    sel.replaceChildren(...list.map(p => new Option(p, p)))
    if ($('npcGlbPath') && !$('npcGlbPath').value.trim()) $('npcGlbPath').value = list[0]
  }
}

async function initNpcPane() {
  if (typeof initPetPane === 'function') run(initPetPane)()
  if (!npcLoaded) {
    const res = JSON.parse(await invoke('npcs_presets'))
    npcPresets = Array.isArray(res.presets) ? res.presets : []
    npcLoaded = true
    renderNpcPresets()
    applyNpcPreset(npcSelectedRole)
  }
  syncNpcSourceMode()
  await refreshNpcGlbs()
}

async function inspectSelectedGlb() {
  const target = ($('npcGlbPath')?.value || '').trim() || ($('npcGlbSelect')?.value || '').trim()
  if (!target) {
    toast('Choose or enter a .glb path first', 'warn')
    return
  }
  const info = JSON.parse(await invoke('npc_inspect_glb', { path: target }))
  const kb = (Number(info.file_bytes || 0) / 1024).toFixed(1)
  const lo = (info.bounds_min || [0, 0, 0]).map(v => Number(v).toFixed(2)).join(', ')
  const hi = (info.bounds_max || [0, 0, 0]).map(v => Number(v).toFixed(2)).join(', ')
  $('npcGlbStats').textContent = [
    `File: ${info.path} (${kb} KB)`,
    `Meshes: ${info.mesh_count} · Nodes: ${info.node_count} · Skins: ${info.skin_count} · Animations: ${info.animation_count}`,
    `Vertices: ${info.vertex_count} · Triangles: ${info.triangle_count}`,
    `Bounds: [${lo}] → [${hi}]`,
    `Generator: ${info.generator || 'unknown'}`,
  ].join('\n')
}

function syncSceneTab(scenePath, sceneText) {
  if (!scenePath || !sceneText) return
  const tab = tabs.get(scenePath)
  if (tab) {
    tab.original = tab.text = sceneText
    if (active === tab) { editor.value = sceneText; highlight() }
    if (scene === tab) tabBar()
  }
}

async function createNpcFromPane() {
  const importPath = ($('npcGlbPath')?.value || '').trim() || ($('npcGlbSelect')?.value || '').trim()
  const spec = {
    role: npcSelectedRole,
    name: ($('npcName')?.value || '').trim(),
    id: ($('npcId')?.value || '').trim(),
    behavior: $('npcBehavior')?.value || 'patrol',
    health: Number($('npcHealth')?.value || 100),
    speed: Number($('npcSpeed')?.value || 2.5),
    aggro_range: Number($('npcAggro')?.value || 8),
    dialogue: $('npcDialogue')?.value || '',
    source_mode: npcSourceMode,
    import_glb_path: importPath,
    spawn_pos: [
      Number($('npcPosX')?.value || 0),
      Number($('npcPosY')?.value || 0),
      Number($('npcPosZ')?.value || 0),
    ],
    add_patrol: !!$('npcAddPatrol')?.checked,
    add_trigger: !!$('npcAddTrigger')?.checked,
    appearance: {
      body_type: $('npcBodyType')?.value || 'humanoid',
      height: Number($('npcHeight')?.value || 1.8),
      head_scale: Number($('npcHeadScale')?.value || 1.0),
      shoulder_width: Number($('npcShoulders')?.value || 1.0),
      primary_color: $('npcColor1')?.value || '#3b82f6',
      secondary_color: $('npcColor2')?.value || '#334155',
      accent_color: $('npcColor3')?.value || '#f59e0b',
      accessory: $('npcAccessory')?.value || 'none',
      weapon: $('npcWeapon')?.value || 'none',
    },
  }
  const res = JSON.parse(await invoke('npc_create_and_spawn', { specJson: JSON.stringify(spec) }))
  syncSceneTab(res.scene_path, res.scene_text)
  await refreshProject()
  await refreshNpcGlbs()
  if (res.trigger_added) triggerLoaded = false
  let dialogueRes = null
  if ($('npcAddDialogue')?.checked) {
    try {
      dialogueRes = await createStarterDialogueForNpc(
        res.entity_name,
        spec.id || res.entity_name,
        spec.role,
        spec.behavior,
        spec.dialogue,
      )
      triggerLoaded = false
    } catch (e) {
      dialogueRes = { error: String(e) }
    }
  }
  const box = $('npcResult')
  if (box) {
    box.hidden = false
    const lines = [
      `Spawned "${res.entity_name}" into ${res.scene_path}`,
      `Parts: ${res.part_count} · Triangles: ${res.triangle_count}`,
    ]
    if (res.glb_path) lines.push(`GLB: ${res.glb_path}`)
    if (res.model_path) lines.push(`Model: ${res.model_path}`)
    if (res.trigger_added) lines.push('Starter on_interact trigger added to logic/main.triggers.json')
    if (dialogueRes && dialogueRes.dialogue_path) lines.push(`Branching dialogue created: ${dialogueRes.dialogue_path} (${dialogueRes.compiled_nodes} trigger nodes compiled)`)
    if (dialogueRes && dialogueRes.error) lines.push(`Dialogue link failed: ${dialogueRes.error}`)
    const msg = document.createElement('div')
    msg.style.whiteSpace = 'pre-wrap'
    msg.textContent = lines.join('\n')
    const actionsRow = document.createElement('div')
    actionsRow.className = 'npc-result-actions'
    if (dialogueRes && dialogueRes.dialogue_path) {
      actionsRow.append(button('Edit Dialogue & Quests', async () => {
        switchPane('triggers')
        dqLoaded = true
        dqRefreshNpcSelect()
      }))
    }
    if (res.model_path) {
      actionsRow.append(button('Open in Studio', async () => {
        await open(res.model_path)
        switchPane('studio')
      }))
    }
    if (res.scene_path) {
      actionsRow.append(button('Open Scene', async () => {
        await open(res.scene_path)
        switchPane('scene')
      }))
    }
    box.replaceChildren(msg, actionsRow)
  }
  inspector()
  toast(`Created NPC "${res.entity_name}"`, 'ok')
}

function renderPlaytestReport(r) {
  if (!r) return
  if ($('ptScore')) $('ptScore').textContent = `${r.health_score ?? '--'}/100`
  if ($('ptErrors')) $('ptErrors').textContent = String(r.error_count ?? 0)
  if ($('ptWarnings')) $('ptWarnings').textContent = String(r.warning_count ?? 0)
  if ($('ptNpcs')) $('ptNpcs').textContent = String(r.npcs_checked ?? 0)
  if ($('ptTriggers')) $('ptTriggers').textContent = String(r.trigger_nodes_checked ?? 0)
  if ($('ptGoals')) $('ptGoals').textContent = String(r.goals_checked ?? 0)
  if ($('ptAvgMs')) $('ptAvgMs').textContent = r.avg_frame_ms > 0 ? `${Number(r.avg_frame_ms).toFixed(1)} ms` : '-- ms'
  if ($('ptP95Ms')) $('ptP95Ms').textContent = r.p95_frame_ms > 0 ? `${Number(r.p95_frame_ms).toFixed(1)} ms` : '-- ms'
  if ($('ptSummary')) $('ptSummary').textContent = r.summary || 'Playtest complete'
  if ($('ptScenePath') && r.scene_path) $('ptScenePath').textContent = r.scene_path

  const wrap = $('ptFindings')
  if (!wrap) return
  const list = Array.isArray(r.findings) ? r.findings : []
  if (!list.length) {
    const empty = document.createElement('div')
    empty.className = 'pt-item info'
    empty.textContent = 'No issues found — scene, NPCs, triggers, and Profiler frame times look clean.'
    wrap.replaceChildren(empty)
    return
  }
  wrap.replaceChildren(...list.map(f => {
    const card = document.createElement('div')
    const sev = f.severity || 'info'
    card.className = 'pt-item ' + sev
    const head = document.createElement('div'); head.className = 'pt-item-head'
    const meta = document.createElement('div'); meta.className = 'pt-item-meta'
    const bSev = document.createElement('span'); bSev.className = 'pt-badge ' + sev; bSev.textContent = sev
    const bCat = document.createElement('span'); bCat.className = 'pt-badge'; bCat.textContent = f.category || 'check'
    const tgt = document.createElement('strong'); tgt.textContent = f.target || 'scene'
    meta.append(bSev, bCat, tgt)
    head.append(meta)
    if (f.auto_fix_id) {
      const fixBtn = button('Auto-Fix', async () => {
        const res = JSON.parse(await invoke('playtest_auto_fix', { fixId: f.auto_fix_id }))
        if (res.scene_text) syncSceneTab(res.scene_path, res.scene_text)
        if (f.auto_fix_id === 'prune_dangling_edges' || f.auto_fix_id === 'add_key_trigger') triggerLoaded = false
        await refreshProject()
        if (res.report) {
          res.report.scene_path = res.scene_path
          renderPlaytestReport(res.report)
        }
        toast(res.message || 'Auto-fix applied', 'ok')
      })
      fixBtn.className = 'ins-chip active'
      head.append(fixBtn)
    }
    const msg = document.createElement('div'); msg.className = 'pt-msg'; msg.textContent = f.message || ''
    const fix = document.createElement('div'); fix.className = 'pt-fix'; fix.textContent = f.fix ? `Fix: ${f.fix}` : ''
    card.append(head, msg)
    if (f.fix) card.append(fix)
    return card
  }))
}

async function runPlaytest() {
  const ticks = Math.max(10, Math.min(600, Number($('ptTicks')?.value || 120)))
  const r = JSON.parse(await invoke('playtest_run', { simTicks: ticks }))
  renderPlaytestReport(r)
  status(r.summary || 'Playtest complete')
}

for (const b of document.querySelectorAll('#npcModeRow button[data-mode]')) {
  b.addEventListener('click', () => {
    npcSourceMode = b.dataset.mode
    syncNpcSourceMode()
  })
}
$('npcGlbSelect')?.addEventListener('change', e => {
  if (e.target.value && $('npcGlbPath')) $('npcGlbPath').value = e.target.value
})
$('npcRefreshBtn')?.addEventListener('click', run(refreshNpcGlbs))
$('npcInspectBtn')?.addEventListener('click', run(inspectSelectedGlb))
$('npcCreateBtn')?.addEventListener('click', run(createNpcFromPane))
$('ptRunBtn')?.addEventListener('click', run(runPlaytest))

/* AI Game Coding Agent — OpenAI-Compatible (Ctrl+9) */
const AI_CFG_KEY = 'neon.aiAgent.v1'
let aiReady = false
let aiBusy = false
let aiHistory = [] // [{ role, content, toolEvents?, touchedFiles?, model?, isError? }]

function loadAiConfig() {
  try {
    return JSON.parse(localStorage.getItem(AI_CFG_KEY) || '{}')
  } catch {
    return {}
  }
}

function saveAiConfig(silent = false) {
  const cfg = {
    baseUrl: ($('aiBaseUrl')?.value || '').trim() || 'https://api.openai.com/v1',
    apiKey: $('aiApiKey')?.value || '',
    model: ($('aiModel')?.value || '').trim() || 'gpt-4o-mini',
    autoApply: $('aiAutoApply') ? !!$('aiAutoApply').checked : true,
    temperature: Math.max(0, Math.min(2, Number($('aiTemp')?.value ?? 0.2))),
    effort: aiEffort,
    systemPrompt: $('aiSystemPrompt')?.value || '',
  }
  localStorage.setItem(AI_CFG_KEY, JSON.stringify(cfg))
  updateAiBadge(cfg)
  if (!silent) toast('AI Agent settings saved locally', 'ok')
  return cfg
}

let aiEffort = ''
function setAiEffort(effort, silentSave = true) {
  aiEffort = ['low', 'medium', 'high'].includes(String(effort || '').toLowerCase()) ? String(effort).toLowerCase() : ''
  for (const btn of document.querySelectorAll('#aiEffortRow button[data-effort]')) {
    btn.classList.toggle('active', (btn.dataset.effort || '') === aiEffort)
  }
  const hint = $('aiEffortHint')
  if (hint) {
    hint.textContent = aiEffort === 'low'
      ? 'Low: fast answers, 4 tool rounds, temp 0.1.'
      : aiEffort === 'medium'
        ? 'Medium: balanced, 8 tool rounds.'
        : aiEffort === 'high'
          ? 'High: deep work, 14 tool rounds, reasoning_effort sent to o-series/GPT-5 style models.'
          : 'Default = provider behavior. Low/Medium/High also enable subagent delegation depth.'
  }
  if (!silentSave) saveAiConfig(true)
}
function syncAiModelSelect(model) {
  const sel = $('aiModelSelect')
  if (!sel) return
  const value = model || $('aiModel')?.value?.trim() || ''
  if (value && ![...sel.options].some(o => o.value === value)) {
    sel.append(new Option(value, value))
  }
  sel.value = value
}

function updateAiBadge(cfg = loadAiConfig()) {
  const badge = $('aiStatusBadge')
  if (!badge) return
  const model = cfg.model || $('aiModel')?.value?.trim() || ''
  const base = cfg.baseUrl || $('aiBaseUrl')?.value?.trim() || ''
  const isLocal = /localhost|127\.0\.0\.1/i.test(base)
  const configured = !!model && (!!cfg.apiKey || isLocal)
  badge.textContent = configured ? model : 'Configure API'
  badge.className = 'pt-badge ' + (configured ? 'info' : 'warning')
}

function initAiPane() {
  if (aiReady) return
  aiReady = true
  const cfg = loadAiConfig()
  if ($('aiBaseUrl') && cfg.baseUrl) $('aiBaseUrl').value = cfg.baseUrl
  if ($('aiApiKey') && typeof cfg.apiKey === 'string') $('aiApiKey').value = cfg.apiKey
  if ($('aiModel') && cfg.model) $('aiModel').value = cfg.model
  if ($('aiAutoApply') && typeof cfg.autoApply === 'boolean') $('aiAutoApply').checked = cfg.autoApply
  if ($('aiTemp') && Number.isFinite(cfg.temperature)) $('aiTemp').value = String(cfg.temperature)
  if ($('aiSystemPrompt') && typeof cfg.systemPrompt === 'string') $('aiSystemPrompt').value = cfg.systemPrompt
  setAiEffort(cfg.effort || '', true)
  syncAiModelSelect(cfg.model || '')
  updateAiBadge(cfg)
  if ((cfg.apiKey || /localhost|127\.0\.0\.1/i.test(cfg.baseUrl || '')) && $('aiSettingsCard')) {
    $('aiSettingsCard').hidden = true
  }
}

function appendSafeMarkdown(container, text) {
  const parts = String(text || '').split(/```([a-zA-Z0-9_+-]*)\n?([\s\S]*?)```/g)
  for (let i = 0; i < parts.length; i += 3) {
    const prose = parts[i]
    if (prose) {
      for (const line of prose.split(/\n{2,}/)) {
        const trimmed = line.trim()
        if (!trimmed) continue
        const p = document.createElement('p')
        p.textContent = trimmed
        p.style.whiteSpace = 'pre-wrap'
        container.append(p)
      }
    }
    if (i + 2 < parts.length) {
      const lang = parts[i + 1] || 'code'
      const codeText = parts[i + 2].replace(/\n$/, '')
      const wrap = document.createElement('div')
      wrap.className = 'ai-code-wrap'
      const bar = document.createElement('div')
      bar.className = 'ai-code-bar'
      const lbl = document.createElement('span')
      lbl.textContent = lang
      const copyBtn = button('Copy', async () => {
        try { await navigator.clipboard.writeText(codeText); toast('Copied code block', 'ok') } catch {}
      })
      copyBtn.className = 'mini-btn'
      bar.append(lbl, copyBtn)
      const pre = document.createElement('pre')
      pre.textContent = codeText
      wrap.append(bar, pre)
      container.append(wrap)
    }
  }
}

function renderAiMessages() {
  const wrap = $('aiMessages')
  const empty = $('aiEmpty')
  if (!wrap) return
  if (empty) empty.hidden = aiHistory.length > 0
  wrap.replaceChildren(...aiHistory.map(m => {
    const card = document.createElement('div')
    card.className = 'ai-msg ' + (m.isError ? 'error' : m.role)
    const role = document.createElement('div')
    role.className = 'ai-msg-role'
    role.textContent = m.isError ? 'Error' : (m.role === 'user' ? 'You' : `NEON Agent${m.model ? ' · ' + m.model : ''}`)
    card.append(role)

    if (Array.isArray(m.toolEvents) && m.toolEvents.length) {
      const det = document.createElement('details')
      det.className = 'ai-tools'
      const sum = document.createElement('summary')
      sum.textContent = `Used ${m.toolEvents.length} IDE tool call(s)`
      det.append(sum)
      for (const ev of m.toolEvents) {
        const row = document.createElement('div')
        row.className = 'ai-tool-row ' + (ev.ok ? 'ok' : 'fail')
        const nm = document.createElement('strong')
        nm.textContent = ev.name === 'spawn_subagent' ? '🤖 subagent' : ev.name
        const detTxt = document.createElement('span')
        detTxt.textContent = `${ev.ok ? 'OK' : 'ERR'} · ${ev.preview || ev.args || ''}`
        row.append(nm, detTxt)
        det.append(row)
      }
      card.append(det)
    }

    const body = document.createElement('div')
    body.className = 'ai-msg-body'
    appendSafeMarkdown(body, m.content || (m.role === 'assistant' ? '(done)' : ''))
    card.append(body)

    if (Array.isArray(m.touchedFiles) && m.touchedFiles.length) {
      const row = document.createElement('div')
      row.className = 'ai-touched'
      const lbl = document.createElement('span')
      lbl.textContent = 'Modified:'
      row.append(lbl)
      for (const f of m.touchedFiles) {
        const b = button(`${f.action}: ${f.path}`, async () => {
          await open(f.path)
          switchPane('code')
        })
        b.className = 'ins-chip'
        row.append(b)
      }
      card.append(row)
    }
    return card
  }))
  wrap.parentElement?.scrollTo({ top: wrap.parentElement.scrollHeight, behavior: 'smooth' })
}

async function fetchAiModels() {
  const cfg = saveAiConfig(true)
  status('Fetching OpenAI-compatible models…')
  const res = JSON.parse(await invoke('ai_agent_models', {
    baseUrl: cfg.baseUrl,
    apiKey: cfg.apiKey,
  }))
  const list = $('aiModelList')
  const models = Array.isArray(res.models) ? res.models : []
  if (list) {
    list.replaceChildren(...models.map(id => {
      const opt = document.createElement('option')
      opt.value = id
      return opt
    }))
  }
  const sel = $('aiModelSelect')
  if (sel) {
    sel.replaceChildren(new Option(models.length ? '— Pick a model —' : 'No models returned', ''))
    for (const id of models) sel.append(new Option(id, id))
    sel.value = $('aiModel')?.value?.trim() || ''
  }
  if (models.length && !$('aiModel').value.trim()) $('aiModel').value = models[0]
  syncAiModelSelect($('aiModel')?.value || '')
  saveAiConfig(true)
  toast(`Loaded ${models.length} model(s) from ${res.base_url}`, 'ok')
  status(`Loaded ${models.length} model(s)`)
}

async function sendAiPrompt(overrideText = '') {
  if (aiBusy) return
  const input = $('aiPrompt')
  const text = (overrideText || input?.value || '').trim()
  if (!text) return
  const cfg = saveAiConfig(true)
  if (!cfg.model) {
    if ($('aiSettingsCard')) $('aiSettingsCard').hidden = false
    toast('Set a model name in API Settings first', 'warn')
    return
  }
  if (input && !overrideText) input.value = ''
  aiHistory.push({ role: 'user', content: text })
  renderAiMessages()

  aiBusy = true
  if ($('aiSendBtn')) $('aiSendBtn').disabled = true
  if ($('aiWorking')) { $('aiWorking').hidden = false; $('aiWorking').textContent = `Working with ${cfg.model}…` }
  try {
    const wire = aiHistory
      .filter(m => !m.isError && (m.role === 'user' || m.role === 'assistant'))
      .map(m => ({ role: m.role, content: m.content }))
    const res = JSON.parse(await invoke('ai_agent_chat', {
      baseUrl: cfg.baseUrl,
      apiKey: cfg.apiKey,
      model: cfg.model,
      systemPrompt: cfg.systemPrompt,
      messagesJson: JSON.stringify(wire),
      temperature: cfg.temperature,
      autoApply: cfg.autoApply,
      effort: cfg.effort || null,
    }))
    aiHistory.push({
      role: 'assistant',
      content: res.reply || '',
      toolEvents: res.tool_events || [],
      touchedFiles: res.touched_files || [],
      model: res.model || cfg.model,
    })
    renderAiMessages()
    if (Array.isArray(res.touched_files) && res.touched_files.length) {
      await refreshProject()
      for (const f of res.touched_files) {
        if (!f.path) continue
        try {
          const content = await invoke('open_file', { path: f.path })
          if (f.path.endsWith('.scene.json')) {
            syncSceneTab(f.path, content)
          } else if (tabs.has(f.path)) {
            const t = tabs.get(f.path)
            t.original = content
            t.text = content
            if (active === t) { editor.value = content; highlight() }
          }
        } catch {}
      }
      toast(`AI Agent updated ${res.touched_files.length} file(s)`, 'ok')
    }
    status(`AI Agent finished in ${res.rounds || 1} round(s)`)
  } catch (err) {
    aiHistory.push({ role: 'assistant', content: String(err?.message || err), isError: true })
    renderAiMessages()
    toast('AI Agent request failed — check Base URL / API key / model', 'err')
  } finally {
    aiBusy = false
    if ($('aiSendBtn')) $('aiSendBtn').disabled = false
    if ($('aiWorking')) $('aiWorking').hidden = true
  }
}

$('aiSettingsToggleBtn')?.addEventListener('click', () => {
  const card = $('aiSettingsCard')
  if (card) card.hidden = !card.hidden
})
$('aiSaveCfgBtn')?.addEventListener('click', () => saveAiConfig(false))
$('aiFetchModelsBtn')?.addEventListener('click', run(fetchAiModels))
for (const btn of document.querySelectorAll('#aiEffortRow button[data-effort]')) {
  btn.addEventListener('click', () => {
    setAiEffort(btn.dataset.effort || '', false)
    toast(`AI effort: ${aiEffort || 'default'}`, 'ok')
  })
}
$('aiModelSelect')?.addEventListener('change', e => {
  const value = e.target.value
  if (!value) return
  if ($('aiModel')) $('aiModel').value = value
  saveAiConfig(true)
  updateAiBadge(loadAiConfig())
  toast(`Model selected: ${value}`, 'ok')
})
$('aiModel')?.addEventListener('change', () => {
  syncAiModelSelect($('aiModel')?.value?.trim() || '')
  saveAiConfig(true)
})
$('aiKeyRevealBtn')?.addEventListener('click', () => {
  const inp = $('aiApiKey')
  if (!inp) return
  const show = inp.type === 'password'
  inp.type = show ? 'text' : 'password'
  $('aiKeyRevealBtn').textContent = show ? 'Hide' : 'Show'
})
$('aiKeyClearBtn')?.addEventListener('click', () => {
  if ($('aiApiKey')) $('aiApiKey').value = ''
  saveAiConfig(true)
  toast('API key cleared from local storage', 'ok')
})
for (const btn of document.querySelectorAll('#aiProviderPresets button[data-url]')) {
  btn.addEventListener('click', () => {
    if ($('aiBaseUrl')) $('aiBaseUrl').value = btn.dataset.url || ''
    if ($('aiModel')) $('aiModel').value = btn.dataset.model || ''
    saveAiConfig(true)
    toast(`Preset applied: ${btn.textContent}`, 'ok')
  })
}
for (const btn of document.querySelectorAll('.ai-starters button[data-prompt]')) {
  btn.addEventListener('click', () => sendAiPrompt(btn.dataset.prompt || ''))
}
$('aiClearBtn')?.addEventListener('click', () => {
  aiHistory = []
  renderAiMessages()
  status('AI chat cleared')
})
$('aiSendBtn')?.addEventListener('click', () => sendAiPrompt())
$('aiPrompt')?.addEventListener('keydown', e => {
  if (e.key === 'Enter' && !e.shiftKey) {
    e.preventDefault()
    sendAiPrompt()
  }
})

run(boot)()
