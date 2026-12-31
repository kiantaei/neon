/* Shader Graph pane: visual node editor compiling to native PBR materials.
   Graphs save to logic/shaders/<id>.shadergraph.json and ship with the game.
   Loaded after app.js + director.js + gameplay.js + plugins.js; uses $, invoke, run, toast. */
'use strict'
let sgLoaded = false
let sgGraph = null
let sgPendingFrom = null // {id, port} output waiting for an input click
let sgPreviewTimer = null
const sgNum = (v, d = 0) => { const n = parseFloat(v); return Number.isFinite(n) ? n : d }
const sgStr = (v, d = '') => (v === null || v === undefined ? d : String(v))
const sgEsc = s => String(s ?? '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]))
const sgParse = raw => (typeof raw === 'string' ? JSON.parse(raw) : raw)
const sgEl = id => document.getElementById(id)
function sgStatus(msg) { const el = sgEl('sgStatus'); if (el) el.textContent = msg }
function sgIssues(issues) {
  const el = sgEl('sgIssues')
  if (!el) return
  el.innerHTML = (issues || []).map(i => `<div class="${String(i).startsWith('error:') ? 'gs-err' : 'gs-warn'}">${sgEsc(i)}</div>`).join('')
}
const SG_PORTS = {
  constant: { in: [], out: ['value'] },
  color: { in: [], out: ['rgb'] },
  time: { in: [], out: ['t'] },
  noise: { in: ['scale', 'offset'], out: ['value'] },
  voronoi: { in: ['scale', 'offset'], out: ['value', 'edge'] },
  wave: { in: ['scale', 'speed'], out: ['value'] },
  checker: { in: ['scale'], out: ['value'] },
  grid: { in: ['scale', 'width'], out: ['line', 'cell'] },
  ramp: { in: ['t', 'a', 'b'], out: ['rgb'] },
  mix: { in: ['a', 'b', 't'], out: ['value'] },
  multiply: { in: ['a', 'b'], out: ['value'] },
  add: { in: ['a', 'b'], out: ['value'] },
  power: { in: ['base', 'exp'], out: ['value'] },
  clamp: { in: ['value', 'min', 'max'], out: ['value'] },
  fresnel: { in: ['power'], out: ['value'] },
  output: { in: ['base_color', 'roughness', 'metallic', 'clearcoat', 'emissive'], out: [] },
}
const SG_KINDS = Object.keys(SG_PORTS)
const SG_PATTERNS = ['solid', 'grid_tile', 'brushed_metal', 'asphalt', 'carbon_weave', 'marble']
function sgNodeById(id) { return (sgGraph?.nodes || []).find(n => n.id === id) }
function sgColorHex(c) {
  const ch = v => Math.max(0, Math.min(255, Math.round(sgNum(v, 0) * 255))).toString(16).padStart(2, '0')
  const a = Array.isArray(c) ? c : [1, 1, 1]
  return `#${ch(a[0])}${ch(a[1])}${ch(a[2])}`
}
function sgHexToRgb(hex) {
  const m = /^#?([0-9a-f]{6})$/i.exec(sgStr(hex))
  if (!m) return [1, 1, 1]
  const n = parseInt(m[1], 16)
  return [((n >> 16) & 255) / 255, ((n >> 8) & 255) / 255, (n & 255) / 255]
}
function sgParamInputs(node) {
  const p = node.params || {}
  const rows = []
  const numRow = (key, label, step = '0.05') => {
    const v = p[key] !== undefined ? p[key] : ''
    rows.push(`<label>${label}<input type="number" step="${step}" data-param="${key}" value="${sgEsc(v)}" placeholder="auto"></label>`)
  }
  const colRow = (key, label) => {
    const v = Array.isArray(p[key]) ? p[key] : (key === 'rgb' ? [1, 1, 1] : [0, 0, 0])
    rows.push(`<label>${label}<input type="color" data-param="${key}" value="${sgColorHex(v)}"></label>`)
  }
  switch (node.kind) {
    case 'constant': numRow('value', 'Value', '0.05'); break
    case 'color': colRow('rgb', 'Colour'); break
    case 'noise': numRow('scale', 'Scale'); numRow('offset', 'Offset'); numRow('octaves', 'Octaves', '1'); break
    case 'voronoi': numRow('scale', 'Scale'); numRow('offset', 'Offset'); break
    case 'wave': numRow('scale', 'Scale'); numRow('speed', 'Speed'); break
    case 'checker': numRow('scale', 'Scale'); break
    case 'grid': numRow('scale', 'Scale'); numRow('width', 'Line width', '0.01'); break
    case 'ramp': colRow('a', 'From'); colRow('b', 'To'); numRow('t', 'T fallback'); break
    case 'mix': numRow('t', 'T fallback'); numRow('a', 'A fallback'); numRow('b', 'B fallback'); break
    case 'multiply': numRow('a', 'A fallback'); numRow('b', 'B fallback'); break
    case 'add': numRow('a', 'A fallback'); numRow('b', 'B fallback'); break
    case 'power': numRow('base', 'Base fallback'); numRow('exp', 'Exponent'); break
    case 'clamp': numRow('value', 'Value fallback'); numRow('min', 'Min'); numRow('max', 'Max'); break
    case 'fresnel': numRow('power', 'Power'); break
    default: break
  }
  return rows.join('')
}
function sgReadNodeForm(card, node) {
  card.querySelectorAll('[data-param]').forEach(input => {
    const key = input.dataset.param
    node.params = node.params || {}
    if (input.type === 'color') {
      node.params[key] = sgHexToRgb(input.value)
    } else if (input.value === '' || input.value === null) {
      delete node.params[key]
    } else {
      node.params[key] = sgNum(input.value, 0)
    }
  })
}
function sgReadForm() {
  if (!sgGraph) return
  const board = sgEl('sgBoard')
  if (!board) return
  board.querySelectorAll('.sg-node').forEach(card => {
    const node = sgNodeById(card.dataset.nodeId)
    if (node) sgReadNodeForm(card, node)
  })
  const base = sgEl('sgBaseColor')
  if (base) sgGraph.base_color = sgHexToRgb(base.value)
  const setNum = (id, key) => { const el = sgEl(id); if (el && el.value !== '') sgGraph[key] = sgNum(el.value, sgGraph[key] ?? 0) }
  setNum('sgRoughness', 'roughness'); setNum('sgMetallic', 'metallic')
  setNum('sgClearcoat', 'clearcoat'); setNum('sgEmissive', 'emissive')
  const pat = sgEl('sgPattern')
  if (pat) sgGraph.pattern = pat.value
  const idEl = sgEl('sgGraphId')
  if (idEl && idEl.value.trim()) sgGraph.id = idEl.value.trim()
  const nmEl = sgEl('sgGraphName')
  if (nmEl) sgGraph.name = nmEl.value
}
function sgSyncHeader() {
  if (!sgGraph) return
  const set = (id, v) => { const el = sgEl(id); if (el) el.value = v }
  set('sgGraphId', sgGraph.id || '')
  set('sgGraphName', sgGraph.name || '')
  const base = sgEl('sgBaseColor')
  if (base) base.value = sgColorHex(sgGraph.base_color || [0.72, 0.76, 0.82])
  set('sgRoughness', sgGraph.roughness ?? 0.42)
  set('sgMetallic', sgGraph.metallic ?? 0)
  set('sgClearcoat', sgGraph.clearcoat ?? 0)
  set('sgEmissive', sgGraph.emissive ?? 0)
  const pat = sgEl('sgPattern')
  if (pat) pat.value = sgGraph.pattern || 'solid'
}
function sgPortPos(node, port, isOut) {
  // Node cards are 190px wide; ports sit on the left/right edges.
  const x = sgNum(node.x, 0)
  const y = sgNum(node.y, 0)
  const ports = isOut ? (SG_PORTS[node.kind]?.out || []) : (SG_PORTS[node.kind]?.in || [])
  const idx = Math.max(0, ports.indexOf(port))
  return { x: x + (isOut ? 190 : 0), y: y + 34 + idx * 22 }
}
function sgRenderBoard() {
  const board = sgEl('sgBoard')
  const wires = sgEl('sgWires')
  if (!board || !sgGraph) return
  board.querySelectorAll('.sg-node').forEach(el => el.remove())
  if (wires) wires.innerHTML = ''
  for (const node of sgGraph.nodes || []) {
    const card = document.createElement('div')
    card.className = 'sg-node' + (node.kind === 'output' ? ' sg-output' : '')
    card.dataset.nodeId = node.id
    card.style.left = `${sgNum(node.x, 0)}px`
    card.style.top = `${sgNum(node.y, 0)}px`
    const ports = SG_PORTS[node.kind] || { in: [], out: [] }
    const inHtml = ports.in.map(p => `<button type="button" class="sg-port sg-in" data-port="${p}" title="Input ${p} — click after an output port">${p}</button>`).join('')
    const outHtml = ports.out.map(p => `<button type="button" class="sg-port sg-out" data-port="${p}" title="Output ${p} — click, then click an input port">● ${p}</button>`).join('')
    card.innerHTML = `
      <div class="sg-node-head" title="Drag to move">
        <span class="sg-node-kind">${sgEsc(node.kind)}</span>
        <span class="sg-node-id">${sgEsc(node.id)}</span>
        <button type="button" class="ins-chip sg-del" title="Remove node">✕</button>
      </div>
      <div class="sg-ports"><div class="sg-port-col">${inHtml}</div><div class="sg-port-col sg-right">${outHtml}</div></div>
      <div class="gs-grid sg-params">${sgParamInputs(node)}</div>`
    card.querySelector('.sg-del').onclick = () => {
      sgReadForm()
      sgGraph.nodes = (sgGraph.nodes || []).filter(n => n.id !== node.id)
      sgGraph.edges = (sgGraph.edges || []).filter(e => e.from !== node.id && e.to !== node.id)
      sgRenderBoard(); sgSchedulePreview()
      sgStatus(`Removed ${node.id}`)
    }
    card.querySelectorAll('[data-param]').forEach(input => {
      input.addEventListener('change', () => { sgReadForm(); sgSchedulePreview() })
    })
    card.querySelectorAll('.sg-out').forEach(btn => {
      btn.onclick = ev => {
        ev.stopPropagation()
        sgPendingFrom = { id: node.id, port: btn.dataset.port }
        sgStatus(`Wiring ${node.id}.${btn.dataset.port} → click an input port (or press Esc)`)
        board.querySelectorAll('.sg-pending').forEach(el => el.classList.remove('sg-pending'))
        btn.classList.add('sg-pending')
      }
    })
    card.querySelectorAll('.sg-in').forEach(btn => {
      btn.onclick = ev => {
        ev.stopPropagation()
        if (!sgPendingFrom) { sgStatus('Click an output port (●) first, then an input port'); return }
        if (sgPendingFrom.id === node.id) { sgStatus('Cannot wire a node to itself'); return }
        sgReadForm()
        sgGraph.edges = sgGraph.edges || []
        sgGraph.edges = sgGraph.edges.filter(e => !(e.to === node.id && e.to_port === btn.dataset.port))
        sgGraph.edges.push({ from: sgPendingFrom.id, from_port: sgPendingFrom.port, to: node.id, to_port: btn.dataset.port })
        sgPendingFrom = null
        sgRenderBoard(); sgSchedulePreview()
        sgStatus(`Wired ${node.id}.${btn.dataset.port}`)
      }
    })
    const head = card.querySelector('.sg-node-head')
    head.onpointerdown = ev => {
      if (ev.target.closest('.sg-del')) return
      ev.preventDefault()
      const startX = ev.clientX, startY = ev.clientY
      const origX = sgNum(node.x, 0), origY = sgNum(node.y, 0)
      const move = e2 => {
        node.x = Math.max(0, origX + (e2.clientX - startX))
        node.y = Math.max(0, origY + (e2.clientY - startY))
        card.style.left = `${node.x}px`
        card.style.top = `${node.y}px`
        sgDrawWires()
      }
      const up = () => {
        window.removeEventListener('pointermove', move)
        window.removeEventListener('pointerup', up)
        sgSchedulePreview()
      }
      window.addEventListener('pointermove', move)
      window.addEventListener('pointerup', up)
    }
    board.appendChild(card)
  }
  sgDrawWires()
  const count = sgEl('sgCount')
  if (count) count.textContent = `${(sgGraph.nodes || []).length} nodes · ${(sgGraph.edges || []).length} edges`
}
function sgDrawWires() {
  const wires = sgEl('sgWires')
  const board = sgEl('sgBoard')
  if (!wires || !board || !sgGraph) return
  const W = Math.max(board.scrollWidth, board.clientWidth, 900)
  const H = Math.max(board.scrollHeight, board.clientHeight, 420)
  wires.setAttribute('viewBox', `0 0 ${W} ${H}`)
  wires.style.width = `${W}px`
  wires.style.height = `${H}px`
  const NS = 'http://www.w3.org/2000/svg'
  while (wires.firstChild) wires.removeChild(wires.firstChild)
  for (const e of sgGraph.edges || []) {
    const a = sgNodeById(e.from), b = sgNodeById(e.to)
    if (!a || !b) continue
    const p1 = sgPortPos(a, e.from_port, true)
    const p2 = sgPortPos(b, e.to_port, false)
    const bend = Math.max(40, Math.abs(p2.x - p1.x) * 0.45)
    const path = document.createElementNS(NS, 'path')
    path.setAttribute('d', `M ${p1.x} ${p1.y} C ${p1.x + bend} ${p1.y}, ${p2.x - bend} ${p2.y}, ${p2.x} ${p2.y}`)
    path.setAttribute('class', 'sg-wire')
    wires.appendChild(path)
  }
}
function sgCtx() {
  return {
    position: [0, 0, 0],
    normal: [0, 1, 0],
    uv: [0, 0],
    time: sgNum(sgEl('sgTime')?.value, 0),
    view_dir: [0.45, 0.62, 0.64],
  }
}
function sgSchedulePreview() {
  if (sgPreviewTimer) clearTimeout(sgPreviewTimer)
  sgPreviewTimer = setTimeout(() => run(sgRefreshPreview)(), 160)
}
async function sgRefreshPreview() {
  if (!sgGraph) return
  sgReadForm()
  const text = JSON.stringify(sgGraph)
  try {
    const compiledRaw = await invoke('shadergraph_compile', { json_text: text, ctx_json: JSON.stringify(sgCtx()) })
    const compiled = sgParse(compiledRaw)
    sgIssues(compiled.issues || [])
    const c = compiled.compiled || {}
    const out = sgEl('sgCompiled')
    if (out && c.color) {
      out.innerHTML = `Compiled native material — colour <span style="display:inline-block;width:12px;height:12px;border-radius:3px;background:${sgColorHex(c.color)};vertical-align:-1px"></span> rgb(${c.color.map(v => sgNum(v, 0).toFixed(2)).join(', ')}) · roughness ${sgNum(c.roughness, 0).toFixed(2)} · metallic ${sgNum(c.metallic, 0).toFixed(2)} · clearcoat ${sgNum(c.clearcoat, 0).toFixed(2)} · emissive ${sgNum(c.emissive, 0).toFixed(2)} · pattern ${sgEsc(c.pattern || 'solid')}`
    }
  } catch (e) { sgIssues([`error: ${e}`]) }
  try {
    const raw = await invoke('shadergraph_preview', { json_text: text, ctx_json: JSON.stringify(sgCtx()), size: 24 })
    const prev = sgParse(raw)
    const canvas = sgEl('sgPreviewCanvas')
    if (canvas && prev.colors) {
      const n = prev.size || 24
      canvas.width = n; canvas.height = n
      const g = canvas.getContext('2d')
      const img = g.createImageData(n, n)
      prev.colors.forEach((col, i) => {
        const em = Math.min(2.5, sgNum(prev.emissive?.[i], 0))
        img.data[i * 4] = Math.max(0, Math.min(255, sgNum(col[0], 0) * 255 + em * 60))
        img.data[i * 4 + 1] = Math.max(0, Math.min(255, sgNum(col[1], 0) * 255 + em * 45))
        img.data[i * 4 + 2] = Math.max(0, Math.min(255, sgNum(col[2], 0) * 255 + em * 30))
        img.data[i * 4 + 3] = 255
      })
      g.putImageData(img, 0, 0)
    }
  } catch (e) { /* preview is best-effort; compile issues already shown */ }
}
async function sgListSaved() {
  const out = sgEl('sgSavedList')
  if (!out) return
  try {
    const raw = await invoke('shadergraph_list', {})
    const scan = sgParse(raw)
    const files = scan.files || []
    if (!files.length) {
      out.textContent = 'No saved graphs yet — build one and Save. They live in logic/shaders/.'
      return
    }
    out.innerHTML = ''
    for (const f of files) {
      const row = document.createElement('div')
      row.className = 'gs-shelf-item'
      row.innerHTML = `<span>${sgEsc(f.name || f.id || f.file)}</span><small>${sgEsc(f.file)} · ${sgEsc(f.nodes)} nodes</small><button type="button" class="ins-chip">Open</button>`
      row.querySelector('button').onclick = () => run(async () => {
        const loaded = sgParse(await invoke('shadergraph_load', { path: f.path }))
        sgGraph = loaded
        sgSyncHeader(); sgRenderBoard(); await sgRefreshPreview()
        sgStatus(`Opened ${f.path}`)
      })()
      out.appendChild(row)
    }
  } catch (e) {
    out.textContent = `List failed: ${e}`
  }
}
function sgUniqueId(base) {
  const ids = new Set((sgGraph.nodes || []).map(n => n.id))
  if (!ids.has(base)) return base
  let i = 2
  while (ids.has(`${base}${i}`)) i++
  return `${base}${i}`
}
async function initShaderGraphPane() {
  if (sgLoaded) return
  sgLoaded = true
  sgStatus('Loading shader graph…')
  const bind = (id, fn) => { const el = sgEl(id); if (el) el.onclick = () => run(fn)() }
  bind('sgPreset', async () => {
    const name = sgEl('sgPresetName')?.value || 'water'
    sgGraph = sgParse(await invoke('shadergraph_load', { preset: name }))
    sgSyncHeader(); sgRenderBoard(); await sgRefreshPreview()
    sgStatus(`${sgGraph.name || name} preset loaded — tweak it, then Save`)
  })
  bind('sgAddNode', () => {
    sgReadForm()
    const kind = sgEl('sgNewKind')?.value || 'noise'
    if (!SG_KINDS.includes(kind)) { sgStatus(`Unknown node kind ${kind}`); return }
    const id = sgUniqueId(kind.replace(/[^a-z0-9_]/gi, '') || 'node')
    sgGraph.nodes = sgGraph.nodes || []
    const idx = sgGraph.nodes.length
    sgGraph.nodes.push({ id, kind, x: 40 + (idx % 4) * 60, y: 40 + (idx % 5) * 54, params: {} })
    sgRenderBoard(); sgSchedulePreview()
    sgStatus(`Added ${kind} node '${id}' — wire its ports`)
  })
  bind('sgClearWires', () => {
    sgReadForm()
    sgGraph.edges = []
    sgPendingFrom = null
    sgRenderBoard(); sgSchedulePreview()
    sgStatus('All wires cleared')
  })
  bind('sgRefresh', async () => { await sgRefreshPreview(); sgStatus('Preview refreshed') })
  bind('sgListSavedBtn', sgListSaved)
  bind('sgSave', async () => {
    sgReadForm()
    if (!sgGraph.id || !/^[a-zA-Z0-9_-]+$/.test(sgGraph.id)) { sgStatus('Graph id must be letters, numbers, _ or -'); return }
    const path = `logic/shaders/${sgGraph.id}.shadergraph.json`
    const saved = await invoke('shadergraph_save', { path, json_text: JSON.stringify(sgGraph) })
    await sgRefreshPreview()
    await sgListSaved()
    sgStatus(`Saved ${saved}`)
    if (typeof toast === 'function') toast(`Saved ${saved} — reference it from a level block with "shader_graph": "${sgGraph.id}"`)
  })
  ;['sgBaseColor', 'sgRoughness', 'sgMetallic', 'sgClearcoat', 'sgEmissive', 'sgPattern', 'sgTime'].forEach(id => {
    sgEl(id)?.addEventListener('change', () => { sgReadForm(); sgSchedulePreview() })
  })
  window.addEventListener('keydown', ev => {
    if (ev.key === 'Escape' && sgPendingFrom) {
      sgPendingFrom = null
      sgEl('sgBoard')?.querySelectorAll('.sg-pending').forEach(el => el.classList.remove('sg-pending'))
      sgStatus('Wiring cancelled')
    }
  })
  try {
    sgGraph = sgParse(await invoke('shadergraph_load', { preset: 'water' }))
  } catch (e) {
    sgGraph = { format: 'neon.shadergraph.v1', id: 'material', name: 'Material', nodes: [{ id: 'out', kind: 'output', x: 320, y: 160, params: {} }], edges: [], pattern: 'solid', base_color: [0.72, 0.76, 0.82], roughness: 0.42, metallic: 0, clearcoat: 0, emissive: 0 }
  }
  sgSyncHeader()
  sgRenderBoard()
  await sgRefreshPreview()
  await sgListSaved()
  sgStatus('Ready — drag nodes, click ● output then an input to wire')
}
