/* Plugins pane: native C++ plugin DLLs (plugins/ folder + logic/plugins.json).
   Loaded after app.js + director.js + gameplay.js; uses $, invoke, run, toast. */
'use strict'
const PL_PATH = 'logic/plugins.json'
let plLoaded = false
let plCfg = null
let plScanFiles = []
const plNum = (v, d = 0) => { const n = parseFloat(v); return Number.isFinite(n) ? n : d }
const plStr = (v, d = '') => (v === null || v === undefined ? d : String(v))
const plEsc = s => String(s ?? '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]))
const plParse = raw => (typeof raw === 'string' ? JSON.parse(raw) : raw)
const plEl = id => document.getElementById(id)
function plStatus(msg) { const el = plEl('plStatus'); if (el) el.textContent = msg }
function plIssues(issues) {
  const el = plEl('plIssues')
  if (!el) return
  el.innerHTML = (issues || []).map(i => `<div class="${i.startsWith('error:') ? 'gs-err' : 'gs-warn'}">${plEsc(i)}</div>`).join('')
}
function plValidate(cfg) {
  const issues = []
  const seen = new Set()
  for (const p of cfg.plugins || []) {
    if (!p.id) issues.push('error: plugin entry without an id')
    else if (seen.has(p.id)) issues.push(`error: duplicate plugin id '${p.id}'`)
    seen.add(p.id)
    if (!p.file) issues.push(`warning: plugin '${p.id}' has no DLL file name`)
    else if (!/\.(dll|so|dylib)$/i.test(p.file)) issues.push(`warning: plugin '${p.id}' file '${p.file}' is not a .dll/.so/.dylib library`)
  }
  for (const id of cfg.load_order || []) {
    if (!seen.has(id)) issues.push(`warning: load_order references unknown plugin '${id}'`)
  }
  return issues
}
function plReadForm() {
  const wrap = plEl('plList')
  if (!wrap || !plCfg) return
  const cards = wrap.querySelectorAll('.gs-entry')
  cards.forEach((card, i) => {
    const p = (plCfg.plugins || [])[i]
    if (!p) return
    const inputs = card.querySelectorAll('input, select, textarea')
    // Order matches plRenderList fields: enabled, id, name, file, category, author, version, description
    const vals = [...inputs].map(el => (el.type === 'checkbox' ? el.checked : el.value))
    if (vals.length >= 8) {
      p.enabled = !!vals[0]
      p.id = plStr(vals[1]).trim()
      p.name = plStr(vals[2])
      p.file = plStr(vals[3]).trim()
      p.category = plStr(vals[4]) || 'gameplay'
      p.author = plStr(vals[5])
      p.version = plStr(vals[6]) || '1.0.0'
      p.description = plStr(vals[7])
    }
  })
}
function plFilePresent(file) {
  if (!file) return null
  const base = file.split(/[\\/]/).pop().toLowerCase()
  return plScanFiles.some(f => String(f.file || '').toLowerCase() === base)
}
function plRenderList() {
  const wrap = plEl('plList')
  if (!wrap) return
  wrap.innerHTML = ''
  const plugins = plCfg?.plugins || []
  if (!plugins.length) {
    wrap.innerHTML = '<div class="gs-preview">No plugins yet. Load the example preset or add your own below, then build the DLL into plugins/.</div>'
    return
  }
  plugins.forEach((p, i) => {
    const present = plFilePresent(p.file)
    const badge = present === null ? '' : present
      ? '<span class="gs-warn" style="color:#7bd88f">DLL found in plugins/</span>'
      : '<span class="gs-warn">DLL not built yet — build it into plugins/</span>'
    const card = document.createElement('div')
    card.className = 'gs-entry'
    card.innerHTML = `
      <button class="ins-chip gs-del" title="Remove">✕</button>
      <div class="gs-grid">
        <label>Enabled<input type="checkbox" ${p.enabled ? 'checked' : ''}></label>
        <label>Plugin id<input type="text" value="${plEsc(p.id)}"></label>
        <label>Name<input type="text" value="${plEsc(p.name || '')}"></label>
        <label>DLL file<input type="text" value="${plEsc(p.file || '')}" placeholder="double_jump.dll"></label>
        <label>Category<select>${['gameplay', 'physics', 'tool', 'audio', 'other'].map(c => `<option value="${c}" ${c === p.category ? 'selected' : ''}>${c}</option>`).join('')}</select></label>
        <label>Author<input type="text" value="${plEsc(p.author || '')}"></label>
        <label>Version<input type="text" value="${plEsc(p.version || '1.0.0')}"></label>
        <label>Description<input type="text" value="${plEsc(p.description || '')}"></label>
      </div>
      <div>${badge}</div>`
    card.querySelector('.gs-del').onclick = () => {
      plReadForm()
      plCfg.plugins.splice(i, 1)
      plRenderList()
      plIssues(plValidate(plCfg))
      plStatus('Plugin removed — save to apply')
    }
    card.querySelectorAll('input, select').forEach(el => {
      el.addEventListener('change', () => { plReadForm(); plIssues(plValidate(plCfg)) })
    })
    wrap.appendChild(card)
  })
}
async function plScanFolder() {
  try {
    const raw = await invoke('plugins_scan', {})
    const scan = plParse(raw)
    plScanFiles = scan.files || []
    const out = plEl('plScanOut')
    if (!out) return
    if (!plScanFiles.length) {
      out.textContent = 'plugins/ folder is empty (or missing). Build a plugin DLL and put it in plugins/ — see docs/PLUGINS.md.'
    } else {
      out.innerHTML = plScanFiles.map(f => `${plEsc(f.file)} (${plEsc(f.size)} bytes)`).join('<br>')
    }
    plRenderList()
  } catch (e) {
    const out = plEl('plScanOut')
    if (out) out.textContent = `Scan failed: ${e}`
  }
}
async function initPluginsPane() {
  if (plLoaded) return
  plLoaded = true
  plStatus('Loading plugins…')
  const bind = (id, fn) => { const el = plEl(id); if (el) el.onclick = () => run(fn)() }
  bind('plPreset', async () => {
    const raw = await invoke('plugins_load', { preset: 'examples' })
    plCfg = plParse(raw)
    plRenderList()
    plIssues(plValidate(plCfg))
    plStatus('Example preset loaded — Save to write logic/plugins.json')
  })
  bind('plScan', plScanFolder)
  bind('plSave', async () => {
    plReadForm()
    const issues = plValidate(plCfg)
    plIssues(issues)
    if (issues.some(i => i.startsWith('error:'))) { plStatus('Fix errors before saving'); return }
    await invoke('plugins_save', { path: PL_PATH, json_text: JSON.stringify(plCfg) })
    plStatus('Saved logic/plugins.json')
    if (typeof toast === 'function') toast('Saved logic/plugins.json — plugins export beside the exe')
  })
  bind('plAdd', () => {
    plReadForm()
    const id = plStr(plEl('plNewId')?.value).trim()
    const file = plStr(plEl('plNewFile')?.value).trim()
    if (!id || !file) { plStatus('Enter a plugin id and DLL file name first'); return }
    plCfg.plugins = plCfg.plugins || []
    plCfg.plugins.push({
      id,
      name: plStr(plEl('plNewName')?.value).trim() || id,
      file,
      category: plStr(plEl('plNewCat')?.value) || 'gameplay',
      enabled: true,
      description: '',
      author: '',
      version: '1.0.0',
    })
    plRenderList()
    plIssues(plValidate(plCfg))
    plStatus(`Added ${id} — Save plugins.json to apply`)
  })
  bind('plSimulate', async () => {
    plReadForm()
    const frame = {
      speed: plNum(plEl('plSimSpeed')?.value, 6),
      jump: plNum(plEl('plSimJump')?.value, 8.2),
      gravity: plNum(plEl('plSimGravity')?.value, 22),
      pickup_radius: plNum(plEl('plSimRadius')?.value, 0.8),
      points_per_pickup: plNum(plEl('plSimPoints')?.value, 10),
      pickups: plNum(plEl('plSimPickups')?.value, 0),
      grounded: plNum(plEl('plSimGrounded')?.value, 1),
      jump_pressed: plNum(plEl('plSimJumpPressed')?.value, 0),
    }
    const raw = await invoke('plugins_simulate', { json_text: JSON.stringify(plCfg), frame_json: JSON.stringify(frame) })
    const out = plParse(raw)
    const el = plEl('plSimOut')
    if (el) {
      el.innerHTML = `speed=${plEsc(out.speed)} · jump=${plEsc(out.jump)} · gravity=${plEsc(out.gravity)} · radius=${plEsc(out.pickup_radius)} · points=${plEsc(out.points_per_pickup)}<br>Enabled plugins this tick: ${plEsc((out.enabled || []).join(', ') || 'none')}`
    }
  })
  try {
    const raw = await invoke('plugins_load', { path: PL_PATH })
    plCfg = plParse(raw)
  } catch (e) {
    plCfg = { format: 'neon.plugins.v1', id: 'plugins', plugins: [], load_order: [] }
  }
  plRenderList()
  plIssues(plValidate(plCfg))
  plStatus('Ready')
  await plScanFolder()
}
