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
  if (typeof spProvider !== 'undefined' && spProvider === 'local') {
    badge.textContent = 'Local OmniVoice (your PC)'
    badge.className = 'pt-badge info'
    return
  }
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
      row.querySelector('small').textContent = `${kb} KB audio — attach it to a dialogue line in the Dialogue editor`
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
  spInitLocalPane(cfg)
  spUpdateBadge(cfg)
  $('spSaveKey')?.addEventListener('click', () => spSaveConfig())
  $('spLoadVoicesBtn')?.addEventListener('click', () => spLoadVoices())
  $('spGenerateBtn')?.addEventListener('click', () => spGenerate())
  $('spRefreshBtn')?.addEventListener('click', () => spRefreshList())
  $('spVoicePreset')?.addEventListener('change', () => { spSyncCustomVoice(); spSaveConfig(true) })
  $('spText')?.addEventListener('input', () => {
    const name = $('spFileName')
    const text = ($('spText')?.value || '').trim()
    if (name && !name.dataset.touched && text) name.placeholder = `assets/audio/voice/${spSlug(text.slice(0, 40))}.${spProvider === 'local' ? 'wav' : 'mp3'}`
  })
  $('spFileName')?.addEventListener('input', e => { e.target.dataset.touched = '1' })
  for (const btn of document.querySelectorAll('#speech [data-prompt]')) {
    btn.addEventListener('click', () => spApplyPrompt(btn.dataset.prompt || ''))
  }
  spRefreshList()
}
/* --- Local OmniVoice provider -------------------------------------------
 * The user runs the demo themselves on their own machine:
 *   1. pip install omnivoice
 *   2. omnivoice-demo --share
 * The IDE drives that local Gradio demo (Voice Design tab) through the
 * speech_local_status / speech_local_generate commands and saves the WAV
 * into the project like ElevenLabs audio. Before the local controls unlock,
 * the pane shows the CPU/GPU warning and waits for an explicit
 * acknowledgement.
 */
const SP_OMNI_WARNING = "It's danger for your CPU / GPU"
const SP_OMNI_DEFAULT_URL = 'http://127.0.0.1:7860'
const SP_OMNI_CATEGORIES = [
  ['spOmniGender', ['Male / 男', 'Female / 女']],
  ['spOmniAge', ['Child / 儿童', 'Teenager / 少年', 'Young Adult / 青年', 'Middle-aged / 中年', 'Elderly / 老年']],
  ['spOmniPitch', ['Very Low Pitch / 极低音调', 'Low Pitch / 低音调', 'Moderate Pitch / 中音调', 'High Pitch / 高音调', 'Very High Pitch / 极高音调']],
  ['spOmniStyle', ['Whisper / 耳语']],
  ['spOmniAccent', ['American Accent / 美式口音', 'Australian Accent / 澳大利亚口音', 'British Accent / 英国口音', 'Chinese Accent / 中国口音', 'Canadian Accent / 加拿大口音', 'Indian Accent / 印度口音', 'Korean Accent / 韩国口音', 'Portuguese Accent / 葡萄牙口音', 'Russian Accent / 俄罗斯口音', 'Japanese Accent / 日本口音']],
  ['spOmniDialect', ['Henan Dialect / 河南话', 'Shaanxi Dialect / 陕西话', 'Sichuan Dialect / 四川话', 'Guizhou Dialect / 贵州话', 'Yunnan Dialect / 云南话', 'Guilin Dialect / 桂林话', 'Jinan Dialect / 济南话', 'Shijiazhuang Dialect / 石家庄话', 'Gansu Dialect / 甘肃话', 'Ningxia Dialect / 宁夏话', 'Qingdao Dialect / 青岛话', 'Northeast Dialect / 东北话']],
]
let spProvider = 'elevenlabs'
let spOmniAcked = false

function spFillOmniCategories(cfg = {}) {
  for (const [id, choices] of SP_OMNI_CATEGORIES) {
    const sel = $(id)
    if (!sel) continue
    sel.replaceChildren()
    sel.append(new Option('Auto (any voice)', 'Auto'))
    for (const c of choices) sel.append(new Option(c, c))
    if (cfg[id] && [...sel.options].some(o => o.value === cfg[id])) sel.value = cfg[id]
  }
}
function spOmniAttrs() {
  return SP_OMNI_CATEGORIES.map(([id]) => $(id)?.value || 'Auto')
}
function spOmniSettingsJson() {
  const duration = spNum($('spOmniDuration')?.value, 0)
  return JSON.stringify({
    num_step: spNum($('spOmniSteps')?.value, 32),
    guidance_scale: spNum($('spOmniGuidance')?.value, 2),
    denoise: $('spOmniDenoise') ? !!$('spOmniDenoise').checked : true,
    speed: spNum($('spOmniSpeed')?.value, 1),
    duration: duration > 0 ? duration : 0,
    preprocess_prompt: $('spOmniPreprocess') ? !!$('spOmniPreprocess').checked : true,
    postprocess_output: $('spOmniPostprocess') ? !!$('spOmniPostprocess').checked : true,
  })
}
function spSaveLocalConfig() {
  const cfg = spLoadConfig()
  cfg.provider = spProvider
  cfg.omniAcked = spOmniAcked
  cfg.omniBaseUrl = ($('spOmniBaseUrl')?.value || '').trim() || SP_OMNI_DEFAULT_URL
  cfg.omniLanguage = ($('spOmniLanguage')?.value || '').trim()
  cfg.omniSteps = spNum($('spOmniSteps')?.value, 32)
  cfg.omniGuidance = spNum($('spOmniGuidance')?.value, 2)
  cfg.omniSpeed = spNum($('spOmniSpeed')?.value, 1)
  cfg.omniDuration = spNum($('spOmniDuration')?.value, 0)
  cfg.omniDenoise = $('spOmniDenoise') ? !!$('spOmniDenoise').checked : true
  cfg.omniPreprocess = $('spOmniPreprocess') ? !!$('spOmniPreprocess').checked : true
  cfg.omniPostprocess = $('spOmniPostprocess') ? !!$('spOmniPostprocess').checked : true
  for (const [id] of SP_OMNI_CATEGORIES) cfg[id] = $(id)?.value || 'Auto'
  try { localStorage.setItem(SP_CFG_KEY, JSON.stringify(cfg)) } catch {}
  return cfg
}
function spSetProvider(provider, silent = false) {
  spProvider = provider === 'local' ? 'local' : 'elevenlabs'
  const local = spProvider === 'local'
  const elevenBtn = $('spProviderEleven')
  const localBtn = $('spProviderLocal')
  if (elevenBtn) elevenBtn.className = 'mini-btn' + (local ? '' : ' primary')
  if (localBtn) localBtn.className = 'mini-btn' + (local ? ' primary' : '')
  if ($('spElevenSection')) $('spElevenSection').hidden = local
  if ($('spLocalSection')) $('spLocalSection').hidden = !local
  if ($('spGenerateBtn')) $('spGenerateBtn').hidden = local
  if ($('spGenerateLocalBtn')) $('spGenerateLocalBtn').hidden = !local
  if (local) {
    // The danger warning always shows first; local controls unlock only
    // after the user acknowledges it (remembered across sessions).
    if ($('spOmniWarning')) $('spOmniWarning').hidden = spOmniAcked
    if ($('spLocalControls')) $('spLocalControls').hidden = !spOmniAcked
    if (!silent) spStatus(`${SP_OMNI_WARNING} — local generation runs a full AI speech model on your own PC. Acknowledge the warning to continue.`)
  } else if (!silent) {
    spStatus('ElevenLabs selected. Paste your API key, pick a voice, write a line, and generate.')
  }
  spUpdateBadge()
  spSaveLocalConfig()
}
async function spCheckLocal() {
  const base = ($('spOmniBaseUrl')?.value || '').trim() || SP_OMNI_DEFAULT_URL
  const badge = $('spOmniStatusBadge')
  if (badge) { badge.textContent = 'Checking…'; badge.className = 'pt-badge warning' }
  spStatus(`Checking your local OmniVoice demo at ${base}…`)
  try {
    const raw = await invoke('speech_local_status', { baseUrl: base })
    const st = spParse(raw)
    if (st && st.ok) {
      if (badge) { badge.textContent = 'Local demo connected'; badge.className = 'pt-badge info' }
      spStatus(`Local OmniVoice demo connected at ${st.base_url} (${st.endpoint_count} endpoints, Voice Design ready). Write a line and click “Generate speech (Local OmniVoice)”.`)
    } else {
      if (badge) { badge.textContent = 'No Voice Design endpoint'; badge.className = 'pt-badge warning' }
      spStatus(`Reached ${base}, but no Voice Design endpoint was found. Make sure this is the OmniVoice demo: ${st?.launch_cmd || 'omnivoice-demo --share'}`, true)
    }
  } catch (e) {
    if (badge) { badge.textContent = 'Not reachable'; badge.className = 'pt-badge warning' }
    spStatus(`${e}\nTip: ${SP_OMNI_WARNING} — the demo loads a large model on your own CPU/GPU, so the first start can take a while.`, true)
  }
  spSaveLocalConfig()
}
async function spGenerateLocal() {
  if (!spOmniAcked) {
    spStatus(`${SP_OMNI_WARNING} — click “I understand — continue” first.`, true)
    return
  }
  const text = ($('spText')?.value || '').trim()
  if (!text) {
    spStatus('Write the line of dialogue to speak first.', true)
    $('spText')?.focus()
    return
  }
  spSaveLocalConfig()
  const btn = $('spGenerateLocalBtn')
  if (btn) btn.disabled = true
  const base = ($('spOmniBaseUrl')?.value || '').trim() || SP_OMNI_DEFAULT_URL
  spStatus(`${SP_OMNI_WARNING} Generating locally with OmniVoice on your own PC — this can take a while…`)
  const fileName = ($('spFileName')?.value || '').trim()
  const outRaw = ($('spOutPath')?.value || '').trim()
  const outPath = outRaw ? outRaw.replace(/\.mp3$/i, '.wav') : null
  try {
    const raw = await invoke('speech_local_generate', {
      baseUrl: base,
      text,
      language: ($('spOmniLanguage')?.value || '').trim() || null,
      settingsJson: spOmniSettingsJson(),
      attrsJson: JSON.stringify(spOmniAttrs()),
      fileName: fileName || null,
      outPath,
    })
    const saved = spParse(raw)
    const kb = Math.max(1, Math.round((Number(saved.bytes) || 0) / 1024))
    spStatus(`Saved local speech to ${saved.path} (${kb} KB). Attach it to a dialogue line in the Dialogue editor — it ships in the native export as media.`)
    toast('Local speech generated', 'ok')
    const audio = $('spPreviewAudio')
    if (audio) {
      audio.src = saved.path
      audio.hidden = false
      audio.play().catch(() => {})
    }
    await spRefreshList()
    if (typeof dqLoadSounds === 'function') dqLoadSounds().catch(() => {})
  } catch (e) {
    spStatus(`Local speech generation failed: ${e}`, true)
  } finally {
    if (btn) btn.disabled = false
  }
}
function spInitLocalPane(cfg) {
  spFillOmniCategories(cfg)
  if ($('spOmniBaseUrl') && cfg.omniBaseUrl) $('spOmniBaseUrl').value = cfg.omniBaseUrl
  if ($('spOmniLanguage') && typeof cfg.omniLanguage === 'string') $('spOmniLanguage').value = cfg.omniLanguage
  if ($('spOmniSteps') && Number.isFinite(cfg.omniSteps)) $('spOmniSteps').value = String(cfg.omniSteps)
  if ($('spOmniGuidance') && Number.isFinite(cfg.omniGuidance)) $('spOmniGuidance').value = String(cfg.omniGuidance)
  if ($('spOmniSpeed') && Number.isFinite(cfg.omniSpeed)) $('spOmniSpeed').value = String(cfg.omniSpeed)
  if ($('spOmniDuration') && Number.isFinite(cfg.omniDuration) && cfg.omniDuration > 0) $('spOmniDuration').value = String(cfg.omniDuration)
  if ($('spOmniDenoise') && typeof cfg.omniDenoise === 'boolean') $('spOmniDenoise').checked = cfg.omniDenoise
  if ($('spOmniPreprocess') && typeof cfg.omniPreprocess === 'boolean') $('spOmniPreprocess').checked = cfg.omniPreprocess
  if ($('spOmniPostprocess') && typeof cfg.omniPostprocess === 'boolean') $('spOmniPostprocess').checked = cfg.omniPostprocess
  spOmniAcked = cfg.omniAcked === true
  $('spProviderEleven')?.addEventListener('click', () => spSetProvider('elevenlabs'))
  $('spProviderLocal')?.addEventListener('click', () => spSetProvider('local'))
  $('spOmniAckBtn')?.addEventListener('click', () => {
    spOmniAcked = true
    if ($('spOmniWarning')) $('spOmniWarning').hidden = true
    if ($('spLocalControls')) $('spLocalControls').hidden = false
    spSaveLocalConfig()
    spStatus(`${SP_OMNI_WARNING} Understood. Now: 1) pip install omnivoice  2) omnivoice-demo --share — then Check connection.`)
  })
  $('spOmniBackBtn')?.addEventListener('click', () => spSetProvider('elevenlabs'))
  $('spOmniCheckBtn')?.addEventListener('click', () => spCheckLocal())
  $('spGenerateLocalBtn')?.addEventListener('click', () => spGenerateLocal())
  spSetProvider(cfg.provider === 'local' ? 'local' : 'elevenlabs', true)
}
