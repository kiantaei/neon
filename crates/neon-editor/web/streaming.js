/* Open-World Streaming pane — split large maps into chunks.
 *
 * A big scene is split into square XZ chunks (chunk_0_0.scene.json, …)
 * plus a world manifest (assets/world/world.json). At runtime the native
 * engine (WorldStreamer) keeps only the chunks around the player loaded
 * and unloads the ones behind, so a huge world stays smooth on 8 GB
 * laptops. This pane previews that residency for a player position and
 * runs the split; tunables are kept only in this IDE's local storage.
 */
let stReady = false
const ST_CFG_KEY = 'neon.ide.streaming'

function stNum(v, d) {
  const n = Number(v)
  return Number.isFinite(n) ? n : d
}
function stParse(raw) {
  return typeof raw === 'string' ? JSON.parse(raw) : raw
}
function stStatus(msg, isError) {
  const el = $('stStatus')
  if (!el) return
  el.textContent = msg
  el.className = 'gs-preview' + (isError ? ' sp-error' : '')
}
function stLoadConfig() {
  try {
    return JSON.parse(localStorage.getItem(ST_CFG_KEY) || '{}')
  } catch {
    return {}
  }
}
function stReadConfig() {
  return {
    chunk_size: stNum($('stChunkSize')?.value, 64),
    load_radius: stNum($('stLoadRadius')?.value, 96),
    unload_radius: stNum($('stUnloadRadius')?.value, 144),
    max_loads_per_update: Math.max(1, Math.round(stNum($('stBudget')?.value, 2))),
    max_entities: Math.max(0, Math.round(stNum($('stMaxEntities')?.value, 20000))),
    max_resident_chunks: Math.max(0, Math.round(stNum($('stMaxChunks')?.value, 0))),
  }
}
function stSaveConfig() {
  try {
    localStorage.setItem(ST_CFG_KEY, JSON.stringify(stReadConfig()))
  } catch {
    /* storage unavailable */
  }
}
function stApplyConfig(cfg) {
  const set = (id, v) => {
    const el = $(id)
    if (el && Number.isFinite(v)) el.value = String(v)
  }
  set('stChunkSize', cfg.chunk_size)
  set('stLoadRadius', cfg.load_radius)
  set('stUnloadRadius', cfg.unload_radius)
  set('stBudget', cfg.max_loads_per_update)
  set('stMaxEntities', cfg.max_entities)
  set('stMaxChunks', cfg.max_resident_chunks)
}
function stCoordLabel(c) {
  return `chunk (${c.x}, ${c.z})`
}
async function stRefresh() {
  const px = stNum($('stPlayerX')?.value, 0)
  const pz = stNum($('stPlayerZ')?.value, 0)
  stSaveConfig()
  try {
    const raw = await invoke('streaming_status', {
      playerX: px,
      playerZ: pz,
      configJson: JSON.stringify(stReadConfig()),
    })
    const res = stParse(raw)
    const badge = $('stBadge')
    if (badge) {
      badge.textContent = res.chunk_count
        ? `${res.chunk_count} chunks · ${res.wanted_count} wanted`
        : 'No world yet'
      badge.className = 'pt-badge' + (res.chunk_count ? '' : ' warning')
    }
    const list = $('stChunkList')
    if (list) {
      if (!res.chunks?.length) {
        list.textContent = 'No streaming world yet. Split a scene to create assets/world/world.json, then preview residency here.'
      } else {
        const rows = res.chunks.map(c => {
          const state = c.load_now ? 'loads now' : c.pending ? 'pending (budget)' : c.wanted ? 'wanted' : 'unloaded'
          return `${stCoordLabel(c)} — ${c.scene || 'placements'} · ${c.placements} placements · ${Math.round(c.distance)} m · ${state}`
        })
        list.textContent = rows.join('\n')
      }
    }
    stStatus(
      res.chunk_count
        ? `Manifest ${res.manifest}: ${res.chunk_count} chunks, player in ${stCoordLabel(res.player_chunk)}. Next update loads ${res.load_now.length} chunk(s) within budget, ${res.pending.length} stay pending (nearest-first).`
        : 'No world manifest found yet — split a scene below to create one.',
    )
  } catch (err) {
    stStatus(`Streaming preview failed: ${err}`, true)
  }
}
async function stSplit() {
  const pathInput = ($('stScenePath')?.value || '').trim()
  const scenePath = pathInput || (typeof active !== 'undefined' && active?.path?.endsWith('.scene.json') ? active.path : '')
  if (!scenePath) {
    stStatus('Open a .scene.json file first (or type its project path), then split it into chunks.', true)
    return
  }
  stSaveConfig()
  try {
    const raw = await invoke('streaming_split', {
      scenePath,
      configJson: JSON.stringify(stReadConfig()),
    })
    const res = stParse(raw)
    stStatus(
      `Split ${scenePath}: wrote ${res.chunks_written} chunk file(s) and ${res.entities_placed} entities under assets/world/ (${res.entities_skipped} skipped — no transform). Manifest: ${res.manifest}. The native export ships the streaming system like any other game file.`,
    )
    await stRefresh()
  } catch (err) {
    stStatus(`Split failed: ${err}`, true)
  }
}
async function stSaveManifest() {
  stSaveConfig()
  try {
    const raw = await invoke('streaming_save_manifest', {
      configJson: JSON.stringify(stReadConfig()),
    })
    const res = stParse(raw)
    stStatus(`Saved streaming settings to ${res.manifest} (${res.chunk_count} chunks). Load radius ${res.config.load_radius} m, unload radius ${res.config.unload_radius} m (hysteresis keeps border crossings from thrashing).`)
    await stRefresh()
  } catch (err) {
    stStatus(`Saving manifest failed: ${err}`, true)
  }
}
function initStreamingPane() {
  if (stReady) return
  stReady = true
  stApplyConfig(stLoadConfig())
  $('stRefreshBtn')?.addEventListener('click', stRefresh)
  $('stSplitBtn')?.addEventListener('click', stSplit)
  $('stSaveBtn')?.addEventListener('click', stSaveManifest)
  for (const id of ['stChunkSize', 'stLoadRadius', 'stUnloadRadius', 'stBudget', 'stMaxEntities', 'stMaxChunks']) {
    $(id)?.addEventListener('change', stSaveConfig)
  }
  $('stPlayerX')?.addEventListener('change', stRefresh)
  $('stPlayerZ')?.addEventListener('change', stRefresh)
  stRefresh()
}
