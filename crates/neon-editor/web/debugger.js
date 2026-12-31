/* Visual Debugger with Breakpoints — inside the Triggers pane (Ctrl+6).
   Pause TriggerGraph / dialogue / quest logic, step node-by-node, set
   breakpoints on board nodes, and inspect/edit live variables (flags, gold,
   NPC state) without debug-print logs. Sessions are stateless JSON handled
   by the Rust neon-core visual_debugger model. */
let dbgReady = false
let dbgSession = null
let dbgBreakpoints = new Map() // nodeId -> {enabled, condition}
let dbgTraceLines = []
const DBG_CFG_KEY = 'neon-debugger-config-v1'

function dbgEl(id) { return document.getElementById(id) }

function dbgPersistLocal() {
  try {
    localStorage.setItem(DBG_CFG_KEY, JSON.stringify({
      breakpoints: [...dbgBreakpoints.entries()].map(([node_id, b]) => ({ node_id, enabled: b.enabled, condition: b.condition || '' })),
      watches: (dbgEl('dbgWatches')?.value || '').split(',').map(s => s.trim()).filter(Boolean),
    }))
  } catch { /* localStorage is best-effort */ }
}

function dbgLoadLocal() {
  try {
    const raw = JSON.parse(localStorage.getItem(DBG_CFG_KEY) || '{}')
    if (Array.isArray(raw.breakpoints)) {
      dbgBreakpoints = new Map(raw.breakpoints.map(b => [b.node_id, { enabled: b.enabled !== false, condition: b.condition || '' }]))
    }
    if (Array.isArray(raw.watches) && raw.watches.length && dbgEl('dbgWatches')) {
      dbgEl('dbgWatches').value = raw.watches.join(',')
    }
  } catch { /* ignore */ }
}

function dbgBreakpointList() {
  return [...dbgBreakpoints.entries()].map(([node_id, b]) => ({ node_id, enabled: b.enabled, condition: b.condition || '' }))
}

function dbgApplyBoardDecorations() {
  const board = dbgEl('trigBoard')
  if (!board) return
  const current = dbgSession?.current_node || ''
  for (const card of board.querySelectorAll('.trig-node')) {
    const idEl = card.querySelector('.trig-node-id')
    const nodeId = idEl?.textContent || ''
    card.classList.toggle('dbg-current', !!current && nodeId === current)
    card.classList.toggle('dbg-executed', !!(dbgSession?.executed || []).includes(nodeId))
    const head = card.querySelector('.trig-node-head')
    if (!head || head.querySelector('.dbg-dot')) continue
    const dot = document.createElement('button')
    dot.type = 'button'
    dot.className = 'dbg-dot' + (dbgBreakpoints.has(nodeId) ? ' on' : '')
    dot.title = 'Toggle breakpoint on this node'
    dot.textContent = dbgBreakpoints.has(nodeId) ? '●' : '○'
    dot.onclick = ev => {
      ev.stopPropagation()
      if (dbgBreakpoints.has(nodeId)) dbgBreakpoints.delete(nodeId)
      else dbgBreakpoints.set(nodeId, { enabled: true, condition: '' })
      dbgPersistLocal()
      dbgApplyBoardDecorations()
      if (dbgSession?.session) dbgSyncBreakpoints()
    }
    head.prepend(dot)
  }
}

async function dbgInvoke(name, args) {
  const res = await invoke(name, args)
  return typeof res === 'string' ? JSON.parse(res) : res
}

function dbgRenderState(res) {
  dbgSession = res
  const state = dbgEl('dbgState')
  if (state) {
    state.textContent = res.finished
      ? `finished · ${res.steps_executed} steps`
      : res.paused
        ? (res.at_breakpoint ? `⏸ breakpoint · ${res.node_id}` : `⏸ paused · ${res.node_id}`)
        : 'running'
  }
  const running = !!res.session && !res.finished
  for (const id of ['dbgStepBtn', 'dbgContinueBtn', 'dbgStopBtn']) {
    const b = dbgEl(id)
    if (b) b.disabled = !running
  }
  if (dbgEl('dbgStartBtn')) dbgEl('dbgStartBtn').disabled = running

  const watches = dbgEl('dbgWatchesOut')
  if (watches) {
    watches.replaceChildren()
    for (const w of res.watches || []) {
      const chip = document.createElement('span')
      chip.className = 'dbg-watch-chip'
      chip.textContent = `${w.key} = ${w.value}`
      watches.append(chip)
    }
  }

  const vars = dbgEl('dbgVars')
  if (vars) {
    vars.replaceChildren()
    const rows = res.variables || []
    if (!rows.length) vars.textContent = 'No variables yet — flags appear here live.'
    for (const v of rows) {
      const row = document.createElement('div')
      row.className = 'dbg-var-row'
      const k = document.createElement('span'); k.className = 'dbg-var-key'; k.textContent = v.key
      const val = document.createElement('span'); val.className = 'dbg-var-val'; val.textContent = v.value
      const edit = document.createElement('button')
      edit.type = 'button'; edit.className = 'mini-btn'; edit.textContent = 'edit'
      edit.onclick = () => {
        if (dbgEl('dbgVarKey')) dbgEl('dbgVarKey').value = v.key
        if (dbgEl('dbgVarVal')) { dbgEl('dbgVarVal').value = v.value; dbgEl('dbgVarVal').focus() }
      }
      row.append(k, val, edit)
      vars.append(row)
    }
  }

  if (dbgEl('dbgTrace')) {
    dbgEl('dbgTrace').textContent = dbgTraceLines.length ? dbgTraceLines.join('\n') : 'No debug run yet.'
  }
  dbgApplyBoardDecorations()
}

function dbgNoteStep(res, verb) {
  if (res.finished) {
    dbgTraceLines.push(`■ finished after ${res.steps_executed} steps${res.cycle_guard_hit ? ' (cycle guard)' : ''}`)
  } else if (res.paused) {
    const acts = (res.actions || []).map(a => `${a.action}(${a.target})${a.value ? ' ' + a.value : ''}`).join('; ')
    const branch = res.branch ? ` branch=${res.branch}` : ''
    dbgTraceLines.push(`${verb} → ${res.node_id} (${res.kind})${branch}${res.at_breakpoint ? ' ⏸ BREAKPOINT' : ''}${acts ? ' · ' + acts : ''}`)
  }
}

async function dbgSyncBreakpoints() {
  if (!dbgSession?.session) return
  const res = await dbgInvoke('debugger_set_breakpoints', {
    sessionJson: JSON.stringify(dbgSession.session),
    breakpointsJson: JSON.stringify(dbgBreakpointList()),
  })
  dbgRenderState(res)
}

async function dbgStart() {
  dbgTraceLines = []
  const flagsText = dbgEl('dbgFlags')?.value || '{}'
  let flags = {}
  try { flags = JSON.parse(flagsText) } catch { /* fall back to checkbox flag */ }
  if (dbgEl('trigFlagKey')?.checked) flags.has_key = 'true'
  const watches = (dbgEl('dbgWatches')?.value || '').split(',').map(s => s.trim()).filter(Boolean)
  const res = await dbgInvoke('debugger_start', {
    jsonText: dbgEl('trigJson')?.value || '',
    eventKind: dbgEl('trigEvent')?.value.trim() || 'on_interact',
    target: dbgEl('trigTarget')?.value.trim() || '',
    flagsJson: JSON.stringify(flags),
    breakpointsJson: JSON.stringify(dbgBreakpointList()),
    watchesJson: JSON.stringify(watches),
  })
  dbgPersistLocal()
  dbgTraceLines.push(`▶ start ${res.node_id} (${res.kind}) — paused before first node`)
  dbgRenderState(res)
}

async function dbgStep() {
  if (!dbgSession?.session) return
  const res = await dbgInvoke('debugger_step', { sessionJson: JSON.stringify(dbgSession.session) })
  dbgNoteStep(res, '⏭ step')
  dbgRenderState(res)
}

async function dbgContinue() {
  if (!dbgSession?.session) return
  const res = await dbgInvoke('debugger_continue', { sessionJson: JSON.stringify(dbgSession.session) })
  dbgNoteStep(res, '▶▶ continue')
  dbgRenderState(res)
}

function dbgStop() {
  dbgSession = null
  dbgTraceLines.push('⏹ stopped')
  dbgRenderState({ finished: true, paused: false, at_breakpoint: false, node_id: '', kind: '', steps_executed: 0, variables: [], watches: [], executed: [] })
  if (dbgEl('dbgState')) dbgEl('dbgState').textContent = 'stopped'
  if (dbgEl('dbgStartBtn')) dbgEl('dbgStartBtn').disabled = false
  dbgApplyBoardDecorations()
}

async function dbgSetVariable() {
  if (!dbgSession?.session) { toast('Start a debug run first', 'warn'); return }
  const key = dbgEl('dbgVarKey')?.value.trim() || ''
  const value = dbgEl('dbgVarVal')?.value ?? ''
  if (!key) { toast('Enter a variable key', 'warn'); return }
  const res = await dbgInvoke('debugger_set_variable', {
    sessionJson: JSON.stringify(dbgSession.session),
    key,
    value,
  })
  dbgTraceLines.push(`✎ ${key} = ${value} (while paused)`)
  dbgRenderState(res)
}

async function dbgSaveConfig() {
  const watches = (dbgEl('dbgWatches')?.value || '').split(',').map(s => s.trim()).filter(Boolean)
  const cfg = { format: 'neon.debug.v1', breakpoints: dbgBreakpointList(), watches }
  const saved = await invoke('debugger_save_config', { path: 'logic/debug.json', jsonText: JSON.stringify(cfg) })
  dbgPersistLocal()
  toast(`Saved ${saved}`, 'ok')
}

async function dbgLoadConfig() {
  const raw = await invoke('debugger_load_config', { path: 'logic/debug.json' })
  const cfg = typeof raw === 'string' ? JSON.parse(raw) : raw
  dbgBreakpoints = new Map((cfg.breakpoints || []).map(b => [b.node_id, { enabled: b.enabled !== false, condition: b.condition || '' }]))
  if (Array.isArray(cfg.watches) && dbgEl('dbgWatches')) dbgEl('dbgWatches').value = cfg.watches.join(',')
  dbgPersistLocal()
  dbgApplyBoardDecorations()
  if (dbgSession?.session) await dbgSyncBreakpoints()
  toast('Loaded logic/debug.json', 'ok')
}

async function dbgCombat() {
  const res = await dbgInvoke('debugger_combat_snapshot', {
    fighterId: dbgEl('dbgFighter')?.value.trim() || 'cellar_boss',
    hpFraction: Number(dbgEl('dbgHp')?.value || 1),
    flagsJson: JSON.stringify(dbgSession?.flags || {}),
  })
  if (dbgEl('dbgCombat')) {
    dbgEl('dbgCombat').textContent = res.error
      ? String(res.error)
      : `${res.name || res.fighter} · HP ${res.health}/${res.max_health} · phase ${res.phase_name || res.phase || '(none)'}${res.phase_message ? ' — ' + res.phase_message : ''}\nweapons: ${(res.weapons || []).map(w => `${w.id} dmg ${w.damage} cd ${w.cooldown}`).join(', ') || '(none)'}\nabilities: ${(res.abilities || []).map(a => a.id).join(', ') || '(none)'}`
  }
}

function initDebuggerPane() {
  if (dbgReady) return
  dbgReady = true
  dbgLoadLocal()
  dbgEl('dbgStartBtn')?.addEventListener('click', run(dbgStart))
  dbgEl('dbgStepBtn')?.addEventListener('click', run(dbgStep))
  dbgEl('dbgContinueBtn')?.addEventListener('click', run(dbgContinue))
  dbgEl('dbgStopBtn')?.addEventListener('click', run(dbgStop))
  dbgEl('dbgSetVarBtn')?.addEventListener('click', run(dbgSetVariable))
  dbgEl('dbgSaveCfgBtn')?.addEventListener('click', run(dbgSaveConfig))
  dbgEl('dbgLoadCfgBtn')?.addEventListener('click', run(dbgLoadConfig))
  dbgEl('dbgCombatBtn')?.addEventListener('click', run(dbgCombat))
  dbgEl('dbgVarVal')?.addEventListener('keydown', e => { if (e.key === 'Enter') run(dbgSetVariable)() })
  dbgApplyBoardDecorations()
}
