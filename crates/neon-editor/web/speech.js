/* Speech Creator pane — ElevenLabs text-to-speech.
 *
 * The user's ElevenLabs API key is entered in this pane and kept only in
 * this IDE's local storage (same rule as the AI Coding Agent key): it is
 * passed to the editor's speech_generate / speech_voices commands at call
 * time and is never written into the project or the exported game.
 * Generated lines save as native MP3s under assets/audio/voice/ so the
 * Dialogue editor can attach them to lines and the native export ships
 * them like any other media.
 */
let spReady = false
const SP_CFG_KEY = 'neon.ide.elevenlabs'
const SP_MODELS = [
  ['eleven_multilingual_v2', 'Multilingual v2 — best quality, 29 languages'],
  ['eleven_flash_v2_5', 'Flash v2.5 — cheapest, lowest latency'],
  ['eleven_turbo_v2_5', 'Turbo v2.5 — fast, good quality'],
  ['eleven_v3', 'Eleven v3 — newest expressive model'],
]
const SP_VOICE_PRESETS = [
  ['Rachel (calm female)', '21m00Tcm4TlvDq8ikWAM'],
  ['Adam (deep male)', 'pNInz6obpgDQGcFmaJgB'],
  ['Bella (soft female)', 'EXAVITQu4vr4xnSDxMaL'],
  ['Antoni (well-rounded male)', 'ErXwobaYiN019PkySvjV'],
  ['Elli (young female)', 'MF3mGyEYCl7XYWbV9V6O'],
  ['Josh (deep male)', 'TxGEqnHWrfWFTfGW9XjX'],
  ['Arnold (strong male)', 'VR6AewLTigWG4xTheoiV'],
  ['Domi (strong female)', 'AZnzlk1XvdvUeBnXmld'],
  ['Glinda (witchy female)', 'z9fANrhRtQz0jTcxWbZg'],
]

function spNum(v, d) {
  const n = Number(v)
  return Number.isFinite(n) ? n : d
}
function spParse(raw) {
  return typeof raw === 'string' ? JSON.parse(raw) : raw
}
function spStatus(msg, isError) {
  const el = $('spStatus')
  if (!el) return
  el.textContent = msg
  el.className = 'gs-preview' + (isError ? ' sp-error' : '')
}
function spLoadConfig() {
  try {
    return JSON.parse(localStorage.getItem(SP_CFG_KEY) || '{}')
  } catch {
    return {}
  }
}
function spSaveConfig(silent = false) {
  const cfg = {
    apiKey: $('spApiKey')?.value || '',
    baseUrl: ($('spBaseUrl')?.value || '').trim() || 'https://api.elevenlabs.io/v1',
    voiceId: spCurrentVoiceId(),
    modelId: $('spModel')?.value || '',
    stability: spNum($('spStability')?.value, 0.5),
    similarity: spNum($('spSimilarity')?.value, 0.75),
    style: spNum($('spStyle')?.value, 0),
    speed: spNum($('spSpeed')?.value, 1),
    speakerBoost: $('spBoost') ? !!$('spBoost').checked : true,
  }
  try { localStorage.setItem(SP_CFG_KEY, JSON.stringify(cfg)) } catch {}
  spUpdateBadge(cfg)
  if (!silent) toast('ElevenLabs settings saved locally (key stays in this IDE)', 'ok')
  return cfg
}
function spUpdateBadge(cfg = spLoadConfig()) {
  const badge = $('spBadge')
  if (!badge) return
  const key = (cfg.apiKey || $('spApiKey')?.value || '').trim()
  badge.textContent = key ? 'ElevenLabs connected' : 'Paste API key'
  badge.className = 'pt-badge ' + (key ? 'info' : 'warning')
}
function spCurrentVoiceId() {
  const preset = $('spVoicePreset')?.value || ''
  if (preset) return preset
  const custom = ($('spVoiceCustom')?.value || '').trim()
  if (custom) return custom
  return ($('spVoiceId')?.value || '').trim()
}
function spSyncCustomVoice() {
  const custom = $('spVoiceCustom')
  const preset = $('spVoicePreset')
  if (!custom || !preset) return
  custom.hidden = preset.value !== ''
  if (preset.value === '') custom.focus()
}
function spSlug(name) {
  const s = String(name || '')
    .toLowerCase()
    .replace(/[^a-z0-9]+/g, '-')
    .replace(/^-+|-+$/g, '')
  return s || 'voice'
}
function spSettingsJson() {
  return JSON.stringify({
    stability: spNum($('spStability')?.value, 0.5),
    similarity_boost: spNum($('spSimilarity')?.value, 0.75),
    style: spNum($('spStyle')?.value, 0),
    use_speaker_boost: $('spBoost') ? !!$('spBoost').checked : true,
    speed: spNum($('spSpeed')?.value, 1),
  })
}
async function spLoadVoices() {
  const key = ($('spApiKey')?.value || '').trim()
  if (!key) {
    spStatus('Paste your ElevenLabs API key above first, then click Load my voices.', true)
    return
  }
  spSaveConfig(true)
  spStatus('Loading your ElevenLabs voice library…')
  try {
    const raw = await invoke('speech_voices', {
      apiKey: key,
      baseUrl: ($('spBaseUrl')?.value || '').trim() || null,
    })
    const parsed = spParse(raw)
    const voices = Array.isArray(parsed.voices) ? parsed.voices : []
    const sel = $('spVoicePreset')
    if (sel) {
      const keep = sel.value
      sel.replaceChildren()
      for (const [name, id] of SP_VOICE_PRESETS) sel.append(new Option(name, id))
      sel.append(new Option('— Your ElevenLabs voices —', '__sep__'))
      for (const v of voices) {
        const label = v.category ? `${v.name} (${v.category})` : v.name
        sel.append(new Option(label, v.id))
      }
      sel.append(new Option('Custom voice id…', ''))
      sel.value = keep
      if (![...sel.options].some(o => o.value === sel.value)) sel.value = SP_VOICE_PRESETS[0][1]
    }
    spSyncCustomVoice()
    spStatus(`Loaded ${voices.length} voice(s) from your ElevenLabs library.`)
  } catch (e) {
    spStatus(`Could not load voices: ${e}`, true)
  }
}
async function spRefreshList() {
  const el = $('spSavedList')
  if (!el) return
  try {
    const raw = await invoke('speech_list')
    const parsed = spParse(raw)
    const files = Array.isArray(parsed.files) ? parsed.files : []
    el.replaceChildren()
    if (!files.length) {
      el.textContent = 'No speech files yet — generate a line below and it will appear here (and in the Dialogue editor Sound dropdown).'
      return
    }
    for (const f of files) {
      const row = document.createElement('div')
      row.className = 'gs-sys'
      const kb = Math.max(1, Math.round((Number(f.bytes) || 0) / 1024))
      row.innerHTML = `<span><strong></strong> <small></small></span>`
      row.querySelector('strong').textContent = f.path
      row.querySelector('small').textContent = `${kb} KB MP3 — attach it to a dialogue line in the Dialogue editor`
      const play = document.createElement('button')
      play.className = 'mini-btn'
      play.textContent = 'Play'
      play.onclick = () => {
        try { new Audio(f.path).play().catch(() => {}) } catch {}
      }
      row.append(play)
      el.append(row)
    }
  } catch {
    el.textContent = 'No speech files listed yet.'
  }
}
async function spGenerate() {
  const key = ($('spApiKey')?.value || '').trim()
  const text = ($('spText')?.value || '').trim()
  const voiceId = spCurrentVoiceId()
  if (!key) {
    spStatus('Paste your ElevenLabs API key above first — it is stored only in this IDE and never ships with your game.', true)
    $('spApiKey')?.focus()
    return
  }
  if (!text) {
    spStatus('Write the line of dialogue to speak first.', true)
    $('spText')?.focus()
    return
  }
  if (!voiceId) {
    spStatus('Choose a voice, load your ElevenLabs voices, or paste a custom voice id.', true)
    return
  }
  spSaveConfig(true)
  const btn = $('spGenerateBtn')
  if (btn) btn.disabled = true
  spStatus('Generating speech with ElevenLabs…')
  const fileName = ($('spFileName')?.value || '').trim()
  const outPath = ($('spOutPath')?.value || '').trim()
  try {
    const raw = await invoke('speech_generate', {
      apiKey: key,
      baseUrl: ($('spBaseUrl')?.value || '').trim() || null,
      voiceId,
      modelId: $('spModel')?.value || null,
      text,
      settingsJson: spSettingsJson(),
      fileName: fileName || null,
      outPath: outPath || null,
    })
    const saved = spParse(raw)
    const kb = Math.max(1, Math.round((Number(saved.bytes) || 0) / 1024))
    spStatus(`Saved speech to ${saved.path} (${kb} KB, ${saved.chars} characters). Attach it to a dialogue line in the Dialogue editor — it ships in the native export as media.`)
    toast('Speech generated', 'ok')
    const audio = $('spPreviewAudio')
    if (audio) {
      audio.src = saved.path
      audio.hidden = false
      audio.play().catch(() => {})
    }
    await spRefreshList()
    if (typeof dqLoadSounds === 'function') dqLoadSounds().catch(() => {})
  } catch (e) {
    spStatus(`Speech generation failed: ${e}`, true)
  } finally {
    if (btn) btn.disabled = false
  }
}
function spApplyPrompt(prompt) {
  const ta = $('spText')
  if (ta) ta.value = prompt
  ta?.focus()
}
function initSpeechPane() {
  if (spReady) return
  spReady = true
  const cfg = spLoadConfig()
  if ($('spApiKey') && typeof cfg.apiKey === 'string') $('spApiKey').value = cfg.apiKey
  if ($('spBaseUrl') && cfg.baseUrl) $('spBaseUrl').value = cfg.baseUrl
  const modelSel = $('spModel')
  if (modelSel) {
    modelSel.replaceChildren()
    for (const [id, label] of SP_MODELS) modelSel.append(new Option(label, id))
    if (cfg.modelId && ![...modelSel.options].some(o => o.value === cfg.modelId)) {
      modelSel.append(new Option(cfg.modelId, cfg.modelId))
    }
    if (cfg.modelId) modelSel.value = cfg.modelId
  }
  const preset = $('spVoicePreset')
  if (preset) {
    preset.replaceChildren()
    for (const [name, id] of SP_VOICE_PRESETS) preset.append(new Option(name, id))
    preset.append(new Option('Custom voice id…', ''))
    if (cfg.voiceId && [...preset.options].some(o => o.value === cfg.voiceId)) preset.value = cfg.voiceId
    else if (cfg.voiceId) {
      preset.value = ''
      const custom = $('spVoiceCustom')
      if (custom) custom.value = cfg.voiceId
    }
  }
  if ($('spStability') && Number.isFinite(cfg.stability)) $('spStability').value = String(cfg.stability)
  if ($('spSimilarity') && Number.isFinite(cfg.similarity)) $('spSimilarity').value = String(cfg.similarity)
  if ($('spStyle') && Number.isFinite(cfg.style)) $('spStyle').value = String(cfg.style)
  if ($('spSpeed') && Number.isFinite(cfg.speed)) $('spSpeed').value = String(cfg.speed)
  if ($('spBoost') && typeof cfg.speakerBoost === 'boolean') $('spBoost').checked = cfg.speakerBoost
  spSyncCustomVoice()
  spUpdateBadge(cfg)
  $('spSaveKey')?.addEventListener('click', () => spSaveConfig())
  $('spLoadVoicesBtn')?.addEventListener('click', () => spLoadVoices())
  $('spGenerateBtn')?.addEventListener('click', () => spGenerate())
  $('spRefreshBtn')?.addEventListener('click', () => spRefreshList())
  $('spVoicePreset')?.addEventListener('change', () => { spSyncCustomVoice(); spSaveConfig(true) })
  $('spText')?.addEventListener('input', () => {
    const name = $('spFileName')
    const text = ($('spText')?.value || '').trim()
    if (name && !name.dataset.touched && text) name.placeholder = `assets/audio/voice/${spSlug(text.slice(0, 40))}.mp3`
  })
  $('spFileName')?.addEventListener('input', e => { e.target.dataset.touched = '1' })
  for (const btn of document.querySelectorAll('#speech [data-prompt]')) {
    btn.addEventListener('click', () => spApplyPrompt(btn.dataset.prompt || ''))
  }
  spRefreshList()
}
