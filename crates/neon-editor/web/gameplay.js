/* Game Systems pane: combat & boss designer, inventory/shop/crafting,
   adaptive music, destructible props & vehicles, achievements/profiles/saves.
   Loaded after app.js + director.js; uses $, invoke, run, toast, dirParse. */
'use strict'
const GS_CB_PATH = 'logic/combat.json'
const GS_INV_PATH = 'logic/inventory.json'
const GS_MUS_PATH = 'logic/music.json'
const GS_DES_PATH = 'logic/destructibles.json'
const GS_PROG_PATH = 'logic/progression.json'
let gsLoaded = false
let gsCb = null, gsCbFighterId = ''
let gsInv = null, gsInvShopId = ''
let gsMus = null
let gsDes = null
let gsProg = null, gsProgProfileId = ''

const gsNum = (v, d = 0) => { const n = parseFloat(v); return Number.isFinite(n) ? n : d }
const gsInt = (v, d = 0) => Math.trunc(gsNum(v, d))
const gsStr = (v, d = '') => (v === null || v === undefined ? d : String(v))
const gsEsc = s => String(s ?? '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]))
const gsParse = raw => (typeof raw === 'string' ? JSON.parse(raw) : raw)
const gsEl = id => document.getElementById(id)
function gsStatus(msg) { const el = gsEl('gsStatus'); if (el) el.textContent = msg }
function gsIssues(elId, issues) {
  const el = gsEl(elId)
  if (!el) return
  el.innerHTML = (issues || []).map(i => `<div class="${i.startsWith('error:') ? 'gs-err' : 'gs-warn'}">${gsEsc(i)}</div>`).join('')
}
function gsValidate(cfg) {
  // Client-side mirror of the Rust validate() so issues show before saving.
  const issues = []
  const seen = new Set()
  for (const f of cfg.fighters || []) {
    if (!f.id) issues.push('error: fighter without an id')
    else if (seen.has(f.id)) issues.push(`error: duplicate fighter id '${f.id}'`)
    seen.add(f.id)
    if (gsNum(f.max_health, 0) <= 0) issues.push(`warning: fighter '${f.id}' has no health`)
    if (f.role === 'boss' && !(f.phases || []).length) issues.push(`warning: boss '${f.id}' has no phases`)
  }
  const itemIds = new Set((cfg.items || []).map(i => i.id))
  for (const sh of cfg.shops || []) for (const st of sh.stock || []) {
    if (!itemIds.has(st.item)) issues.push(`warning: shop '${sh.id}' stocks unknown item '${st.item}'`)
  }
  for (const r of cfg.recipes || []) {
    if (!itemIds.has(r.result)) issues.push(`warning: recipe '${r.id}' result '${r.result}' is not in the catalog`)
    for (const ing of r.ingredients || []) if (!itemIds.has(ing.item)) issues.push(`warning: recipe '${r.id}' needs unknown item '${ing.item}'`)
  }
  const layerIds = new Set((cfg.layers || []).map(l => l.id))
  for (const m of cfg.mixes || []) for (const id of m.layers || []) {
    if (!layerIds.has(id)) issues.push(`warning: ${m.state} mix references unknown layer '${id}'`)
  }
  for (const a of cfg.achievements || []) {
    if (!a.flag && !a.quest) issues.push(`warning: achievement '${a.id}' watches nothing`)
  }
  return issues
}
function gsFlagsFromText(text) {
  const out = {}
  for (const line of String(text || '').split('\n')) {
    const t = line.trim()
    if (!t) continue
    const eq = t.indexOf('=')
    if (eq > 0) out[t.slice(0, eq).trim()] = t.slice(eq + 1).trim()
  }
  return out
}
function gsLines(text) {
  return String(text || '').split('\n').map(s => s.trim()).filter(Boolean)
}
function gsCountsFromText(text) {
  const out = {}
  for (const line of String(text || '').split('\n')) {
    const t = line.trim()
    if (!t) continue
    const eq = t.indexOf('=')
    if (eq > 0) out[t.slice(0, eq).trim()] = gsNum(t.slice(eq + 1), 0)
  }
  return out
}
function gsEntry(title, fieldsHtml, onDelete) {
  const wrap = document.createElement('div')
  wrap.className = 'gs-entry'
  wrap.innerHTML = `<button class="ins-chip gs-del" title="Remove">✕</button><div class="gs-grid">${fieldsHtml}</div>`
  wrap.querySelector('.gs-del').onclick = () => { onDelete(); wrap.remove() }
  return wrap
}
function gsField(label, inner) { return `<label>${label}${inner}</label>` }
function gsText(v, ph = '') { return `<input type="text" value="${gsEsc(v)}" placeholder="${gsEsc(ph)}">` }
function gsNumIn(v, step = 'any') { return `<input type="number" step="${step}" value="${gsNum(v, 0)}">` }
function gsCheck(v) { return `<input type="checkbox" ${v ? 'checked' : ''}>` }
function gsSel(options, v) {
  return `<select>${options.map(o => `<option value="${gsEsc(o)}" ${o === v ? 'selected' : ''}>${gsEsc(o)}</option>`).join('')}</select>`
}
function gsReadEntry(wrap) {
  const inputs = wrap.querySelectorAll('input, select, textarea')
  return [...inputs].map(el => (el.type === 'checkbox' ? el.checked : el.value))
}

// ------------------------------------------------------------ lazy init
async function initGameplayPane() {
  if (gsLoaded) return
  gsLoaded = true
  gsStatus('Loading game systems…')
  const results = await Promise.allSettled([
    invoke('combat_load', { path: GS_CB_PATH }).then(gsParse),
    invoke('inventory_load', { path: GS_INV_PATH }).then(gsParse),
    invoke('music_load', { path: GS_MUS_PATH }).then(gsParse),
    invoke('destructibles_load', { path: GS_DES_PATH }).then(gsParse),
    invoke('progression_load', { path: GS_PROG_PATH }).then(gsParse),
  ])
  const [cb, inv, mus, des, prog] = results.map(r => (r.status === 'fulfilled' ? r.value : null))
  if (cb) { gsCb = cb; gsCbRenderFighters() }
  if (inv) { gsInv = inv; gsInvRenderAll() }
  if (mus) { gsMus = mus; gsMusRenderAll() }
  if (des) { gsDes = des; gsDesRenderAll() }
  if (prog) { gsProg = prog; gsProgRenderAll() }
  gsStatus('Ready')
}

// ------------------------------------------------------------ combat
function gsCbCurrent() { return (gsCb.fighters || []).find(f => f.id === gsCbFighterId) || null }
function gsCbRenderFighters() {
  const sel = gsEl('gsCbFighter')
  sel.innerHTML = ''
  for (const f of gsCb.fighters || []) {
    const o = document.createElement('option')
    o.value = f.id
    o.textContent = `${f.name || f.id} (${f.role || 'npc'})`
    sel.appendChild(o)
  }
  if (!gsCbCurrent()) gsCbFighterId = (gsCb.fighters || [])[0]?.id || ''
  sel.value = gsCbFighterId
  gsCbRenderFighter()
  gsCbRenderGlobal()
}
function gsCbRenderGlobal() {
  gsEl('gsCbDmgNums').checked = !!gsCb.damage_numbers
  gsEl('gsCbDmgColor').value = gsCb.damage_color || '#ffd166'
  gsEl('gsCbCritColor').value = gsCb.crit_color || '#ff5964'
  gsEl('gsCbHealColor').value = gsCb.heal_color || '#7bd88f'
  gsEl('gsCbFontSize').value = gsNum(gsCb.damage_font_size, 20)
  gsEl('gsCbHitStop').value = gsNum(gsCb.hit_stop, 0.05)
  gsEl('gsCbShake').value = gsNum(gsCb.screen_shake, 0.15)
  gsEl('gsCbHitFx').value = gsCb.hit_effect || ''
  gsEl('gsCbCritChance').value = gsNum(gsCb.crit_chance, 0.1)
  gsEl('gsCbCritMult').value = gsNum(gsCb.crit_mult, 2)
}
function gsCbRenderFighter() {
  const f = gsCbCurrent()
  const weaponsBox = gsEl('gsCbWeapons'), abilitiesBox = gsEl('gsCbAbilities')
  const comboBox = gsEl('gsCbCombo'), phasesBox = gsEl('gsCbPhases')
  if (!f) {
    gsEl('gsCbName').value = ''
    weaponsBox.innerHTML = abilitiesBox.innerHTML = comboBox.innerHTML = phasesBox.innerHTML = ''
    return
  }
  gsEl('gsCbName').value = f.name || ''
  gsEl('gsCbRole').value = f.role || 'npc'
  gsEl('gsCbHealth').value = gsNum(f.max_health, 100)
  gsEl('gsCbSpeed').value = gsNum(f.move_speed, 4)
  gsEl('gsCbRange').value = gsNum(f.attack_range, 2)
  gsEl('gsCbNpc').value = f.npc_id || ''
  gsEl('gsCbIdle').value = f.idle_state || 'idle'
  gsEl('gsCbMove').value = f.move_state || 'run'
  gsEl('gsCbHurt').value = f.hurt_state || 'hurt'
  gsEl('gsCbDeath').value = f.death_state || 'death'
  weaponsBox.innerHTML = ''
  for (const w of f.weapons || []) {
    weaponsBox.appendChild(gsEntry(w.id, `
      ${gsField('Id', gsText(w.id))}
      ${gsField('Name', gsText(w.name))}
      ${gsField('Kind', gsSel(['melee', 'ranged'], w.kind || 'melee'))}
      ${gsField('Damage', gsNumIn(w.damage))}
      ${gsField('Cooldown (s)', gsNumIn(w.cooldown, '0.05'))}
      ${gsField('Range', gsNumIn(w.range, '0.1'))}
      ${gsField('Anim state', gsText(w.anim_state))}
      ${gsField('Sound', gsText(w.sound))}
      ${gsField('Projectile (ranged)', gsText(w.projectile))}
      ${gsField('Ammo', gsText(w.ammo))}`, () => { f.weapons = f.weapons.filter(x => x !== w) }))
  }
  abilitiesBox.innerHTML = ''
  for (const a of f.abilities || []) {
    abilitiesBox.appendChild(gsEntry(a.id, `
      ${gsField('Id', gsText(a.id))}
      ${gsField('Name', gsText(a.name))}
      ${gsField('Cooldown (s)', gsNumIn(a.cooldown, '0.1'))}
      ${gsField('Damage', gsNumIn(a.damage))}
      ${gsField('Effect', gsSel(['damage', 'heal', 'buff', 'dash', 'stun'], a.effect || 'damage'))}
      ${gsField('Duration (s)', gsNumIn(a.duration, '0.1'))}
      ${gsField('Anim state', gsText(a.anim_state))}
      ${gsField('Sound', gsText(a.sound))}
      ${gsField('Sets flag', gsText(a.sets_flag))}`, () => { f.abilities = f.abilities.filter(x => x !== a) }))
  }
  comboBox.innerHTML = ''
  for (const c of f.combo || []) {
    comboBox.appendChild(gsEntry('step', `
      ${gsField('Input', gsText(c.input, 'attack'))}
      ${gsField('Damage', gsNumIn(c.damage))}
      ${gsField('Anim state', gsText(c.anim_state))}
      ${gsField('Finisher', gsCheck(c.finisher))}`, () => { f.combo = f.combo.filter(x => x !== c) }))
  }
  phasesBox.innerHTML = ''
  for (const p of f.phases || []) {
    phasesBox.appendChild(gsEntry(p.id, `
      ${gsField('Id', gsText(p.id))}
      ${gsField('Name', gsText(p.name))}
      ${gsField('HP below (0–1)', gsNumIn(p.hp_below, '0.05'))}
      ${gsField('Attack ×', gsNumIn(p.attack_mult, '0.1'))}
      ${gsField('Speed ×', gsNumIn(p.speed_mult, '0.1'))}
      ${gsField('Abilities (comma list)', gsText((p.abilities || []).join(', ')))}
      ${gsField('Message', gsText(p.message))}
      ${gsField('Sets flag', gsText(p.sets_flag))}`, () => { f.phases = f.phases.filter(x => x !== p) }))
  }
}
function gsCbCollect() {
  const f = gsCbCurrent()
  if (f) {
    f.name = gsEl('gsCbName').value.trim() || f.id
    f.role = gsEl('gsCbRole').value
    f.max_health = gsNum(gsEl('gsCbHealth').value, 100)
    f.move_speed = gsNum(gsEl('gsCbSpeed').value, 4)
    f.attack_range = gsNum(gsEl('gsCbRange').value, 2)
    f.npc_id = gsEl('gsCbNpc').value.trim()
    f.idle_state = gsEl('gsCbIdle').value.trim() || 'idle'
    f.move_state = gsEl('gsCbMove').value.trim() || 'run'
    f.hurt_state = gsEl('gsCbHurt').value.trim() || 'hurt'
    f.death_state = gsEl('gsCbDeath').value.trim() || 'death'
    f.weapons = [...gsEl('gsCbWeapons').querySelectorAll('.gs-entry')].map(wrap => {
      const [id, name, kind, damage, cooldown, range, anim_state, sound, projectile, ammo] = gsReadEntry(wrap)
      return { id: gsStr(id), name: gsStr(name), kind: gsStr(kind, 'melee'), damage: gsNum(damage, 10), cooldown: gsNum(cooldown, 0.5), range: gsNum(range, 2), anim_state: gsStr(anim_state), sound: gsStr(sound), projectile: gsStr(projectile), ammo: gsStr(ammo) }
    })
    f.abilities = [...gsEl('gsCbAbilities').querySelectorAll('.gs-entry')].map(wrap => {
      const [id, name, cooldown, damage, effect, duration, anim_state, sound, sets_flag] = gsReadEntry(wrap)
      return { id: gsStr(id), name: gsStr(name), cooldown: gsNum(cooldown, 5), damage: gsNum(damage, 0), effect: gsStr(effect, 'damage'), duration: gsNum(duration, 0), anim_state: gsStr(anim_state), sound: gsStr(sound), sets_flag: gsStr(sets_flag) }
    })
    f.combo = [...gsEl('gsCbCombo').querySelectorAll('.gs-entry')].map(wrap => {
      const [input, damage, anim_state, finisher] = gsReadEntry(wrap)
      return { input: gsStr(input, 'attack'), damage: gsNum(damage, 10), anim_state: gsStr(anim_state), finisher: !!finisher }
    })
    f.phases = [...gsEl('gsCbPhases').querySelectorAll('.gs-entry')].map(wrap => {
      const [id, name, hp_below, attack_mult, speed_mult, abilities, message, sets_flag] = gsReadEntry(wrap)
      return { id: gsStr(id), name: gsStr(name), hp_below: gsNum(hp_below, 1), attack_mult: gsNum(attack_mult, 1), speed_mult: gsNum(speed_mult, 1), abilities: gsStr(abilities).split(',').map(s => s.trim()).filter(Boolean), message: gsStr(message), sets_flag: gsStr(sets_flag) }
    })
  }
  gsCb.damage_numbers = gsEl('gsCbDmgNums').checked
  gsCb.damage_color = gsEl('gsCbDmgColor').value
  gsCb.crit_color = gsEl('gsCbCritColor').value
  gsCb.heal_color = gsEl('gsCbHealColor').value
  gsCb.damage_font_size = gsNum(gsEl('gsCbFontSize').value, 20)
  gsCb.hit_stop = gsNum(gsEl('gsCbHitStop').value, 0.05)
  gsCb.screen_shake = gsNum(gsEl('gsCbShake').value, 0.15)
  gsCb.hit_effect = gsEl('gsCbHitFx').value.trim()
  gsCb.crit_chance = gsNum(gsEl('gsCbCritChance').value, 0.1)
  gsCb.crit_mult = gsNum(gsEl('gsCbCritMult').value, 2)
}
async function gsCbSimulate() {
  gsCbCollect()
  gsIssues('gsCbIssues', gsValidate(gsCb))
  const raw = await invoke('combat_simulate', {
    jsonText: JSON.stringify(gsCb),
    fighterId: gsCbFighterId,
    hpFraction: gsNum(gsEl('gsCbHpFrac').value, 1),
    flagsJson: JSON.stringify(gsFlagsFromText(gsEl('gsCbFlags').value)),
  })
  const out = gsParse(raw)
  const box = gsEl('gsCbPreview')
  if (out.error) { box.textContent = out.error; return }
  const weapons = (out.weapons || []).map(w => `• ${w.name} (${w.kind}) — ${gsNum(w.damage)} dmg, ${gsNum(w.cooldown)}s cd, range ${gsNum(w.range)}${w.projectile ? `, projectile ${w.projectile}` : ''}`).join('\n')
  const abilities = (out.abilities || []).map(a => `• ${a.name} — ${gsNum(a.damage)} dmg, ${gsNum(a.cooldown)}s cd (${a.effect})${a.sets_flag ? `, sets ${a.sets_flag}` : ''}`).join('\n')
  const combo = (out.combo || []).map(c => `${c.finisher ? '★' : '·'} ${c.input} → ${gsNum(c.damage)} dmg`).join('\n')
  const pct = Math.round(gsNum(out.hp_fraction, 0) * 100)
  box.innerHTML = `<strong>${gsEsc(out.name)} (${gsEsc(out.role)})</strong> — ${gsNum(out.health)} / ${gsNum(out.max_health)} HP (${pct}%)<div class="gs-phase-bar"><div class="gs-phase-fill" style="width:${pct}%"></div></div>` +
    (out.phase ? `<strong>Phase: ${gsEsc(out.phase_name)}</strong> — attack ×${gsNum(out.attack_mult)}, move speed ${gsNum(out.move_speed)}\n${gsEsc(out.phase_message || '')}\n` : '') +
    `Anims: idle=${gsEsc(out.idle_state)} move=${gsEsc(out.move_state)} hurt=${gsEsc(out.hurt_state)} death=${gsEsc(out.death_state)}\n` +
    (weapons ? `Weapons:\n${weapons}\n` : '') + (abilities ? `Abilities:\n${abilities}\n` : '') +
    (combo ? `Combo:\n${combo}\n` : '') +
    `Damage numbers: ${out.damage_numbers ? 'on' : 'off'} · hit effect: ${gsEsc(out.hit_effect || 'none')} · crit ${Math.round(gsNum(out.crit_chance, 0) * 100)}% ×${gsNum(out.crit_mult, 2)}`
}
async function gsCbSave() {
  gsCbCollect()
  gsIssues('gsCbIssues', gsValidate(gsCb))
  const saved = await invoke('combat_save', { path: GS_CB_PATH, jsonText: JSON.stringify(gsCb) })
  gsStatus(`Combat saved → ${saved}`)
  toast(`Combat saved to ${saved}`, 'ok')
  if (typeof refreshProject === 'function') refreshProject()
}

// ------------------------------------------------------------ inventory
const GS_RARITIES = ['common', 'uncommon', 'rare', 'epic', 'legendary']
const GS_SLOTS = ['none', 'weapon', 'shield', 'helmet', 'armor', 'boots', 'amulet', 'ring']
function gsInvRenderAll() {
  gsEl('gsInvCols').value = gsInt(gsInv.grid_columns, 6)
  gsEl('gsInvRows').value = gsInt(gsInv.grid_rows, 4)
  gsEl('gsInvGoldFlag').value = gsInv.gold_flag || 'gold'
  gsEl('gsInvGold').value = gsNum(gsInv.starting_gold, 50)
  gsEl('gsInvRarityColors').checked = gsInv.show_rarity_colors !== false
  gsEl('gsInvItemNames').checked = gsInv.show_item_names !== false
  gsEl('gsInvConfirmRare').checked = gsInv.confirm_sell_rare !== false
  gsInvRenderItems()
  gsInvRenderShopSel()
  gsInvRenderRecipes()
}
function gsInvRenderItems() {
  const box = gsEl('gsInvItems')
  box.innerHTML = ''
  for (const it of gsInv.items || []) {
    box.appendChild(gsEntry(it.id, `
      ${gsField('Id', gsText(it.id))}
      ${gsField('Name', gsText(it.name))}
      ${gsField('Icon', gsText(it.icon, '⚔'))}
      ${gsField('Rarity', gsSel(GS_RARITIES, it.rarity || 'common'))}
      ${gsField('Color (custom)', `<input type="color" value="${gsEsc(it.color || '#9aa3ad')}">`)}
      ${gsField('Kind', gsSel(['weapon', 'armor', 'consumable', 'material', 'quest', 'misc'], it.kind || 'misc'))}
      ${gsField('Buy price', gsNumIn(it.buy_price))}
      ${gsField('Sell price', gsNumIn(it.sell_price))}
      ${gsField('Stackable', gsCheck(it.stackable))}
      ${gsField('Max stack', gsNumIn(it.max_stack))}
      ${gsField('Equip slot', gsSel(GS_SLOTS, it.equip_slot || 'none'))}
      ${gsField('Attack', gsNumIn(it.attack))}
      ${gsField('Defense', gsNumIn(it.defense))}
      ${gsField('Sets flag', gsText(it.sets_flag))}
      ${gsField('Description', gsText(it.description))}`, () => { gsInv.items = gsInv.items.filter(x => x !== it); gsInvCollect(false); gsInvRenderItems() }))
  }
  gsInvRenderGrid()
}
function gsInvRenderGrid() {
  const cols = Math.max(1, gsInt(gsEl('gsInvCols').value, gsInt(gsInv.grid_columns, 6)))
  const rows = Math.max(1, gsInt(gsEl('gsInvRows').value, gsInt(gsInv.grid_rows, 4)))
  const cells = cols * rows
  const items = gsInv.items || []
  let html = ''
  for (let i = 0; i < cells; i++) {
    const it = items[i]
    if (it) {
      const color = it.color || { common: '#9aa3ad', uncommon: '#7bd88f', rare: '#6db3f2', epic: '#c792ea', legendary: '#ffb84d' }[it.rarity] || '#9aa3ad'
      html += `<div class="gs-cell" style="border-color:${gsEsc(color)}" title="${gsEsc(it.description || it.name)}">${gsEsc(it.icon || '•')}<small>${gsEsc(it.name)}</small></div>`
    } else {
      html += `<div class="gs-cell" style="opacity:.35">·</div>`
    }
  }
  const grid = gsEl('gsInvGridPreview')
  grid.style.gridTemplateColumns = `repeat(${cols}, 1fr)`
  grid.innerHTML = html
}
function gsInvRenderShopSel() {
  const sel = gsEl('gsInvShopSel')
  sel.innerHTML = ''
  for (const sh of gsInv.shops || []) {
    const o = document.createElement('option')
    o.value = sh.id
    o.textContent = sh.name || sh.id
    sel.appendChild(o)
  }
  if (!(gsInv.shops || []).some(s => s.id === gsInvShopId)) gsInvShopId = (gsInv.shops || [])[0]?.id || ''
  sel.value = gsInvShopId
  gsInvRenderShopEditor()
}
function gsInvShopCurrent() { return (gsInv.shops || []).find(s => s.id === gsInvShopId) || null }
function gsInvRenderShopEditor() {
  const box = gsEl('gsInvShopEditor')
  box.innerHTML = ''
  const sh = gsInvShopCurrent()
  if (!sh) return
  const wrap = gsEntry(sh.id, `
    ${gsField('Shop id', gsText(sh.id))}
    ${gsField('Name', gsText(sh.name))}
    ${gsField('Merchant NPC id', gsText(sh.npc_id, 'bram'))}
    ${gsField('Buy markup ×', gsNumIn(sh.markup, '0.05'))}
    ${gsField('Sell rate (0–1)', gsNumIn(sh.sell_rate, '0.05'))}
    ${gsField('Requires flag', gsText(sh.requires_flag))}
    ${gsField('Op', gsSel(['==', '!=', '<', '<=', '>', '>='], sh.requires_op || '=='))}
    ${gsField('Value', gsText(sh.requires_value))}
    ${gsField('Stock (item=count per line, -1 = ∞)', `<textarea rows="3">${gsEsc((sh.stock || []).map(st => `${st.item}=${st.stock}`).join('\n'))}</textarea>`)}`,
    () => { gsInv.shops = gsInv.shops.filter(x => x !== sh); gsInvShopId = ''; gsInvCollect(false); gsInvRenderShopSel() })
  box.appendChild(wrap)
}
function gsInvRenderRecipes() {
  const box = gsEl('gsInvRecipes')
  box.innerHTML = ''
  for (const r of gsInv.recipes || []) {
    box.appendChild(gsEntry(r.id, `
      ${gsField('Recipe id', gsText(r.id))}
      ${gsField('Result item', gsText(r.result))}
      ${gsField('Result count', gsNumIn(r.result_count))}
      ${gsField('Ingredients (item=count per line)', `<textarea rows="2">${gsEsc((r.ingredients || []).map(i => `${i.item}=${i.count}`).join('\n'))}</textarea>`)}
      ${gsField('Station flag', gsText(r.station_flag, 'at_alchemy_table'))}
      ${gsField('Craft time (s)', gsNumIn(r.craft_time, '0.1'))}`, () => { gsInv.recipes = gsInv.recipes.filter(x => x !== r); gsInvCollect(false); gsInvRenderRecipes() }))
  }
}
function gsInvCollect(render = true) {
  gsInv.grid_columns = gsInt(gsEl('gsInvCols').value, 6)
  gsInv.grid_rows = gsInt(gsEl('gsInvRows').value, 4)
  gsInv.gold_flag = gsEl('gsInvGoldFlag').value.trim() || 'gold'
  gsInv.starting_gold = gsNum(gsEl('gsInvGold').value, 50)
  gsInv.show_rarity_colors = gsEl('gsInvRarityColors').checked
  gsInv.show_item_names = gsEl('gsInvItemNames').checked
  gsInv.confirm_sell_rare = gsEl('gsInvConfirmRare').checked
  gsInv.items = [...gsEl('gsInvItems').querySelectorAll('.gs-entry')].map(wrap => {
    const v = gsReadEntry(wrap)
    return { id: gsStr(v[0]), name: gsStr(v[1]), icon: gsStr(v[2]), rarity: gsStr(v[3], 'common'), color: gsStr(v[4]), kind: gsStr(v[5], 'misc'), buy_price: gsNum(v[6], 0), sell_price: gsNum(v[7], 0), stackable: !!v[8], max_stack: gsNum(v[9], 1), equip_slot: gsStr(v[10], 'none'), attack: gsNum(v[11], 0), defense: gsNum(v[12], 0), sets_flag: gsStr(v[13]), description: gsStr(v[14]) }
  })
  const sh = gsInvShopCurrent()
  const shWrap = gsEl('gsInvShopEditor').querySelector('.gs-entry')
  if (sh && shWrap) {
    const v = gsReadEntry(shWrap)
    sh.id = gsStr(v[0]); sh.name = gsStr(v[1]); sh.npc_id = gsStr(v[2])
    sh.markup = gsNum(v[3], 1); sh.sell_rate = gsNum(v[4], 0.5)
    sh.requires_flag = gsStr(v[5]); sh.requires_op = gsStr(v[6], '=='); sh.requires_value = gsStr(v[7])
    sh.stock = gsLines(v[8]).map(line => {
      const eq = line.indexOf('=')
      return eq > 0 ? { item: line.slice(0, eq).trim(), stock: gsNum(line.slice(eq + 1), -1) } : { item: line, stock: -1 }
    })
    gsInvShopId = sh.id
  }
  gsInv.recipes = [...gsEl('gsInvRecipes').querySelectorAll('.gs-entry')].map(wrap => {
    const v = gsReadEntry(wrap)
    return {
      id: gsStr(v[0]), result: gsStr(v[1]), result_count: gsNum(v[2], 1),
      ingredients: gsLines(v[3]).map(line => {
        const eq = line.indexOf('=')
        return eq > 0 ? { item: line.slice(0, eq).trim(), count: gsNum(line.slice(eq + 1), 1) } : { item: line, count: 1 }
      }),
      station_flag: gsStr(v[4]), craft_time: gsNum(v[5], 0),
    }
  })
  if (render) { gsInvRenderGrid(); gsInvRenderShopSel() }
}
async function gsInvShelf() {
  gsInvCollect(false)
  gsIssues('gsInvIssues', gsValidate(gsInv))
  const raw = await invoke('inventory_shop_shelf', {
    jsonText: JSON.stringify(gsInv),
    shopId: gsInvShopId,
    flagsJson: JSON.stringify(gsFlagsFromText(gsEl('gsInvShopFlags').value)),
  })
  const out = gsParse(raw)
  const box = gsEl('gsInvShelfPreview')
  if (out.error) { box.textContent = out.error; return }
  const rows = (out.items || []).map(it => `<div class="gs-shelf-item"><span class="gs-ico">${gsEsc(it.icon || '•')}</span><span><strong style="color:${gsEsc(it.color)}">${gsEsc(it.name)}</strong> <small>(${gsEsc(it.rarity)}${it.equip_slot && it.equip_slot !== 'none' ? ` · ${gsEsc(it.equip_slot)}` : ''}${gsNum(it.attack) ? ` · ⚔${gsNum(it.attack)}` : ''}${gsNum(it.defense) ? ` · ⛨${gsNum(it.defense)}` : ''})</small><br><small>${gsEsc(it.description || '')}</small></span><span class="gs-price">${gsNum(it.stock) < 0 ? '∞' : gsNum(it.stock)} in stock · 💰${gsNum(it.price)}</span></div>`).join('')
  box.innerHTML = `<strong>${gsEsc(out.name)}</strong> — ${out.open ? 'OPEN' : '🔒 locked (flag not met)'} · buy ×${gsNum(out.markup, 1)} · sell rate ${gsNum(out.sell_rate, 0.5)}\n` + rows
}
async function gsInvCraftCheck() {
  gsInvCollect(false)
  const sel = gsEl('gsInvRecipes').querySelector('.gs-entry input[type="text"]')
  const recipeId = sel ? sel.value.trim() : ''
  if (!recipeId) { gsEl('gsInvCraftPreview').textContent = 'Add a recipe first.'; return }
  const raw = await invoke('inventory_craft_check', {
    jsonText: JSON.stringify(gsInv),
    recipeId,
    inventoryJson: JSON.stringify(gsCountsFromText(gsEl('gsInvHave').value)),
    flagsJson: JSON.stringify(gsFlagsFromText(gsEl('gsInvCraftFlags').value)),
  })
  const out = gsParse(raw)
  const box = gsEl('gsInvCraftPreview')
  if (out.error) { box.textContent = out.error; return }
  const missing = (out.missing || []).map(m => `✗ ${m.item}: need ${gsNum(m.need)}, have ${gsNum(m.have)}`).join('\n')
  box.textContent = `${out.can_craft ? '✅ Can craft' : '🚫 Cannot craft'} → ${out.result} ×${gsNum(out.result_count, 1)}` +
    (out.station_flag ? `\nStation '${out.station_flag}': ${out.station_ok ? 'ready' : 'NOT ready'}` : '') +
    (missing ? `\nMissing:\n${missing}` : '\nAll ingredients available.')
}
async function gsInvSave() {
  gsInvCollect(false)
  gsIssues('gsInvIssues', gsValidate(gsInv))
  const saved = await invoke('inventory_save', { path: GS_INV_PATH, jsonText: JSON.stringify(gsInv) })
  gsStatus(`Inventory saved → ${saved}`)
  toast(`Inventory saved to ${saved}`, 'ok')
  if (typeof refreshProject === 'function') refreshProject()
}

// ------------------------------------------------------------ music
function gsMusRenderAll() {
  gsEl('gsMusMaster').value = gsNum(gsMus.master_volume, 0.85)
  gsEl('gsMusStream').value = gsMus.stream_mode || 'stream'
  gsEl('gsMusIdle').checked = gsMus.stop_when_idle !== false
  gsEl('gsMusCombatDmg').checked = gsMus.combat_on_damage !== false
  gsEl('gsMusCalm').value = gsNum(gsMus.exploration_on_calm_seconds, 8)
  gsMusRenderLayers()
  gsMusRenderMixes()
}
function gsMusRenderLayers() {
  const box = gsEl('gsMusLayers')
  box.innerHTML = ''
  for (const l of gsMus.layers || []) {
    box.appendChild(gsEntry(l.id, `
      ${gsField('Id', gsText(l.id))}
      ${gsField('Sound file', gsText(l.sound, 'assets/sounds/music/theme.wav'))}
      ${gsField('Volume (0–1)', gsNumIn(l.volume, '0.05'))}
      ${gsField('Fade in (s)', gsNumIn(l.fade_in, '0.1'))}
      ${gsField('Fade out (s)', gsNumIn(l.fade_out, '0.1'))}
      ${gsField('Reverb (0–1)', gsNumIn(l.reverb, '0.05'))}
      ${gsField('Tempo ×', gsNumIn(l.tempo, '0.05'))}
      ${gsField('Loop', gsCheck(l.loop_track))}`, () => { gsMus.layers = gsMus.layers.filter(x => x !== l); gsMusCollect(false); gsMusRenderLayers() }))
  }
}
function gsMusRenderMixes() {
  const box = gsEl('gsMusMixes')
  box.innerHTML = ''
  for (const m of gsMus.mixes || []) {
    box.appendChild(gsEntry(m.state, `
      ${gsField('State', gsSel(['exploration', 'dialogue', 'combat', 'boss', 'menu', 'victory'], m.state))}
      ${gsField('Scene (empty = all)', gsText(m.scene))}
      ${gsField('Crossfade (s)', gsNumIn(m.crossfade, '0.1'))}
      ${gsField('Layers (comma list)', gsText((m.layers || []).join(', ')))}`, () => { gsMus.mixes = gsMus.mixes.filter(x => x !== m); gsMusCollect(false); gsMusRenderMixes() }))
  }
}
function gsMusCollect(render = true) {
  gsMus.master_volume = gsNum(gsEl('gsMusMaster').value, 0.85)
  gsMus.stream_mode = gsEl('gsMusStream').value
  gsMus.stop_when_idle = gsEl('gsMusIdle').checked
  gsMus.combat_on_damage = gsEl('gsMusCombatDmg').checked
  gsMus.exploration_on_calm_seconds = gsNum(gsEl('gsMusCalm').value, 8)
  gsMus.layers = [...gsEl('gsMusLayers').querySelectorAll('.gs-entry')].map(wrap => {
    const v = gsReadEntry(wrap)
    return { id: gsStr(v[0]), sound: gsStr(v[1]), volume: gsNum(v[2], 0.8), fade_in: gsNum(v[3], 2), fade_out: gsNum(v[4], 2), reverb: gsNum(v[5], 0.25), tempo: gsNum(v[6], 1), loop: !!v[7] }
  })
  gsMus.mixes = [...gsEl('gsMusMixes').querySelectorAll('.gs-entry')].map(wrap => {
    const v = gsReadEntry(wrap)
    return { state: gsStr(v[0]), scene: gsStr(v[1]), crossfade: gsNum(v[2], 2), layers: gsStr(v[3]).split(',').map(s => s.trim()).filter(Boolean) }
  })
  if (render) { gsMusRenderLayers(); gsMusRenderMixes() }
}
async function gsMusResolve() {
  gsMusCollect(false)
  gsIssues('gsMusIssues', gsValidate(gsMus))
  const raw = await invoke('music_resolve', {
    jsonText: JSON.stringify(gsMus),
    musicState: gsEl('gsMusState').value,
    scene: gsEl('gsMusScene').value.trim(),
  })
  const out = gsParse(raw)
  const box = gsEl('gsMusPreview')
  if (!out.found) { box.textContent = `No ${out.state} mix defined — silence (or last mix keeps playing, per “stop when idle”).`; return }
  const rows = (out.layers || []).map(l => `• ${l.id} — ${l.sound}\n  volume ${gsNum(l.volume).toFixed(2)} · fade ${gsNum(l.fade_in)}s/${gsNum(l.fade_out)}s · reverb ${gsNum(l.reverb)} · tempo ×${gsNum(l.tempo, 1)} · ${l.loop ? 'loop' : 'once'}`).join('\n')
  box.textContent = `${out.state} mix${out.scene ? ` (scene: ${out.scene})` : ''} — crossfade ${gsNum(out.crossfade)}s · ${out.stream_mode} · master ${gsNum(out.master_volume, 0.85)}\n${rows}`
}
async function gsMusSave() {
  gsMusCollect(false)
  gsIssues('gsMusIssues', gsValidate(gsMus))
  const saved = await invoke('music_save', { path: GS_MUS_PATH, jsonText: JSON.stringify(gsMus) })
  gsStatus(`Music saved → ${saved}`)
  toast(`Music saved to ${saved}`, 'ok')
  if (typeof refreshProject === 'function') refreshProject()
}

// ------------------------------------------------------------ destructibles
function gsDesRenderAll() {
  gsEl('gsDesBudget').value = gsNum(gsDes.debris_budget, 160)
  gsEl('gsDesGravity').value = gsNum(gsDes.debris_gravity, 9.8)
  gsDesRenderProps()
  gsDesRenderVehicles()
  gsDesFillTestSelects()
}
function gsDesRenderProps() {
  const box = gsEl('gsDesProps')
  box.innerHTML = ''
  for (const p of gsDes.props || []) {
    box.appendChild(gsEntry(p.id, `
      ${gsField('Id', gsText(p.id))}
      ${gsField('Prefab', gsText(p.prefab, 'crate'))}
      ${gsField('Health', gsNumIn(p.max_health))}
      ${gsField('Damage stages', gsNumIn(p.stages))}
      ${gsField('Broken prefab', gsText(p.broken_prefab))}
      ${gsField('Debris (prefab=count per line)', `<textarea rows="2">${gsEsc((p.debris || []).map(d => `${d.prefab}=${d.count}`).join('\n'))}</textarea>`)}
      ${gsField('Debris pool', gsNumIn(p.debris_pool))}
      ${gsField('Break sound', gsText(p.break_sound))}
      ${gsField('Hit sound', gsText(p.hit_sound))}
      ${gsField('Drops item', gsText(p.drops_item))}
      ${gsField('Drops count', gsNumIn(p.drops_count))}
      ${gsField('Sets flag', gsText(p.sets_flag))}
      ${gsField('Explosive', gsCheck(p.explosive))}
      ${gsField('Explosion radius', gsNumIn(p.explosion_radius, '0.5'))}
      ${gsField('Explosion damage', gsNumIn(p.explosion_damage))}`, () => { gsDes.props = gsDes.props.filter(x => x !== p); gsDesCollect(false); gsDesRenderProps(); gsDesFillTestSelects() }))
  }
}
function gsDesRenderVehicles() {
  const box = gsEl('gsDesVehicles')
  box.innerHTML = ''
  for (const v of gsDes.vehicles || []) {
    box.appendChild(gsEntry(v.id, `
      ${gsField('Id', gsText(v.id))}
      ${gsField('Name', gsText(v.name))}
      ${gsField('Prefab', gsText(v.prefab))}
      ${gsField('Kind', gsSel(['car', 'cart', 'boat', 'bike'], v.kind || 'car'))}
      ${gsField('Max speed', gsNumIn(v.max_speed, '0.5'))}
      ${gsField('Acceleration', gsNumIn(v.acceleration, '0.5'))}
      ${gsField('Turn rate', gsNumIn(v.turn_rate, '0.1'))}
      ${gsField('Grip (0–1)', gsNumIn(v.grip, '0.05'))}
      ${gsField('Mass', gsNumIn(v.mass))}
      ${gsField('Camera distance', gsNumIn(v.camera_distance, '0.5'))}
      ${gsField('Engine sound', gsText(v.engine_sound))}
      ${gsField('Drive action', gsText(v.drive_action, 'move'))}
      ${gsField('Brake action', gsText(v.brake_action, 'brake'))}`, () => { gsDes.vehicles = gsDes.vehicles.filter(x => x !== v); gsDesCollect(false); gsDesRenderVehicles(); gsDesFillTestSelects() }))
  }
}
function gsDesFillTestSelects() {
  const ps = gsEl('gsDesTestProp'), vs = gsEl('gsDesTestVehicle')
  const pVal = ps.value, vVal = vs.value
  ps.innerHTML = (gsDes.props || []).map(p => `<option value="${gsEsc(p.id)}">${gsEsc(p.id)} (${gsEsc(p.prefab)})</option>`).join('')
  vs.innerHTML = (gsDes.vehicles || []).map(v => `<option value="${gsEsc(v.id)}">${gsEsc(v.name || v.id)}</option>`).join('')
  if ([...ps.options].some(o => o.value === pVal)) ps.value = pVal
  if ([...vs.options].some(o => o.value === vVal)) vs.value = vVal
}
function gsDesCollect(render = true) {
  gsDes.debris_budget = gsNum(gsEl('gsDesBudget').value, 160)
  gsDes.debris_gravity = gsNum(gsEl('gsDesGravity').value, 9.8)
  gsDes.props = [...gsEl('gsDesProps').querySelectorAll('.gs-entry')].map(wrap => {
    const v = gsReadEntry(wrap)
    return {
      id: gsStr(v[0]), prefab: gsStr(v[1]), max_health: gsNum(v[2], 30), stages: gsNum(v[3], 1),
      broken_prefab: gsStr(v[4]),
      debris: gsLines(v[5]).map(line => {
        const eq = line.indexOf('=')
        return eq > 0 ? { prefab: line.slice(0, eq).trim(), count: gsNum(line.slice(eq + 1), 3), spread: 1.5, lifetime: 4 } : { prefab: line, count: 3, spread: 1.5, lifetime: 4 }
      }),
      debris_pool: gsNum(v[6], 24), break_sound: gsStr(v[7]), hit_sound: gsStr(v[8]),
      drops_item: gsStr(v[9]), drops_count: gsNum(v[10], 1), sets_flag: gsStr(v[11]),
      explosive: !!v[12], explosion_radius: gsNum(v[13], 5), explosion_damage: gsNum(v[14], 60),
    }
  })
  gsDes.vehicles = [...gsEl('gsDesVehicles').querySelectorAll('.gs-entry')].map(wrap => {
    const v = gsReadEntry(wrap)
    return { id: gsStr(v[0]), name: gsStr(v[1]), prefab: gsStr(v[2]), kind: gsStr(v[3], 'car'), max_speed: gsNum(v[4], 18), acceleration: gsNum(v[5], 8), turn_rate: gsNum(v[6], 1.8), grip: gsNum(v[7], 0.85), mass: gsNum(v[8], 900), camera_distance: gsNum(v[9], 8), engine_sound: gsStr(v[10]), drive_action: gsStr(v[11], 'move'), brake_action: gsStr(v[12]) }
  })
  if (render) { gsDesRenderProps(); gsDesRenderVehicles(); gsDesFillTestSelects() }
}
async function gsDesBreak() {
  gsDesCollect(false)
  gsIssues('gsDesIssues', gsValidate(gsDes))
  const raw = await invoke('destructibles_simulate_break', {
    jsonText: JSON.stringify(gsDes),
    propId: gsEl('gsDesTestProp').value,
    damage: gsNum(gsEl('gsDesDamage').value, 99),
  })
  const out = gsParse(raw)
  const box = gsEl('gsDesBreakPreview')
  if (out.error) { box.textContent = out.error; return }
  const debris = (out.debris || []).map(d => `• ${d.prefab} ×${gsNum(d.count)} (spread ${gsNum(d.spread)}, ${gsNum(d.lifetime)}s)`).join('\n')
  box.textContent = `${out.prefab}: ${gsNum(out.health_before)} → ${gsNum(out.health_after)} HP · stage ${gsNum(out.stage)} · ${out.destroyed ? 'DESTROYED' : 'still standing'}` +
    (out.destroyed ? `\nBroken prefab: ${out.broken_prefab || '(gone)'}\nDebris pooled: ${gsNum(out.debris_pooled)}\n${debris}` : '') +
    (out.destroyed && out.drops_item ? `\nDrops: ${out.drops_item} ×${gsNum(out.drops_count, 1)}` : '') +
    (out.destroyed && out.sets_flag ? `\nSets flag: ${out.sets_flag}` : '') +
    (out.explosive ? `\n💥 EXPLOSION — radius ${gsNum(out.explosion_radius)}, damage ${gsNum(out.explosion_damage)} (chains to nearby props)` : '') +
    `\nSounds: ${out.destroyed ? gsEsc(out.break_sound || '—') : gsEsc(out.hit_sound || '—')}`
}
async function gsDesDrive() {
  gsDesCollect(false)
  const raw = await invoke('destructibles_drive_preview', {
    jsonText: JSON.stringify(gsDes),
    vehicleId: gsEl('gsDesTestVehicle').value,
    seconds: gsNum(gsEl('gsDesSeconds').value, 5),
  })
  const out = gsParse(raw)
  const box = gsEl('gsDesDrivePreview')
  if (out.error) { box.textContent = out.error; return }
  box.textContent = `${out.name} (${out.kind}) — after ${gsNum(out.seconds)}s full throttle: ${gsNum(out.speed).toFixed(1)} m/s (${gsNum(out.speed_kmh).toFixed(0)} km/h), travelled ${gsNum(out.distance).toFixed(1)} m\nTurn ${gsNum(out.turn_rate)} rad/s · grip ${gsNum(out.grip)} · mass ${gsNum(out.mass)} kg · camera ${gsNum(out.camera_distance)} m behind`
}
async function gsDesSave() {
  gsDesCollect(false)
  gsIssues('gsDesIssues', gsValidate(gsDes))
  const saved = await invoke('destructibles_save', { path: GS_DES_PATH, jsonText: JSON.stringify(gsDes) })
  gsStatus(`Destructibles saved → ${saved}`)
  toast(`Destructibles saved to ${saved}`, 'ok')
  if (typeof refreshProject === 'function') refreshProject()
}

// ------------------------------------------------------------ progression
function gsProgRenderAll() {
  gsEl('gsProgPopupOn').checked = gsProg.popup_enabled !== false
  gsEl('gsProgPopupColor').value = gsProg.popup_color || '#ffd166'
  gsEl('gsProgPopupSecs').value = gsNum(gsProg.popup_seconds, 4)
  gsEl('gsProgPopupSound').value = gsProg.popup_sound || ''
  gsEl('gsProgSecretHints').checked = !!gsProg.show_secret_hints
  gsEl('gsProgMaxSlots').value = gsInt(gsProg.max_slots_per_profile, 6)
  gsEl('gsProgSaveDir').value = gsProg.save_dir || 'saves'
  gsProgRenderAch()
  gsProgRenderProfileSel()
}
function gsProgRenderAch() {
  const box = gsEl('gsProgAch')
  box.innerHTML = ''
  for (const a of gsProg.achievements || []) {
    box.appendChild(gsEntry(a.id, `
      ${gsField('Id', gsText(a.id))}
      ${gsField('Title', gsText(a.title))}
      ${gsField('Icon', gsText(a.icon, '🏆'))}
      ${gsField('Color', `<input type="color" value="${gsEsc(a.color || '#ffd166')}">`)}
      ${gsField('Watch flag', gsText(a.flag))}
      ${gsField('Op', gsSel(['==', '!=', '<', '<=', '>', '>='], a.op || '=='))}
      ${gsField('Value', gsText(a.value))}
      ${gsField('Quest id (optional)', gsText(a.quest))}
      ${gsField('Reward XP', gsNumIn(a.reward_xp))}
      ${gsField('Sound', gsText(a.sound))}
      ${gsField('Secret', gsCheck(a.secret))}
      ${gsField('Description', gsText(a.description))}`, () => { gsProg.achievements = gsProg.achievements.filter(x => x !== a); gsProgCollect(false); gsProgRenderAch() }))
  }
}
function gsProgRenderProfileSel() {
  const sel = gsEl('gsProgProfileSel')
  sel.innerHTML = ''
  for (const p of gsProg.profiles || []) {
    const o = document.createElement('option')
    o.value = p.id
    o.textContent = p.name || p.id
    sel.appendChild(o)
  }
  if (!(gsProg.profiles || []).some(p => p.id === gsProgProfileId)) gsProgProfileId = (gsProg.profiles || [])[0]?.id || ''
  sel.value = gsProgProfileId
  gsProgRenderSlots()
}
function gsProgCurrent() { return (gsProg.profiles || []).find(p => p.id === gsProgProfileId) || null }
function gsProgRenderSlots() {
  const box = gsEl('gsProgSlots')
  box.innerHTML = ''
  const p = gsProgCurrent()
  if (!p) { box.innerHTML = '<p>Add a profile to manage save slots.</p>'; return }
  for (const sl of p.slots || []) {
    const empty = !sl.saved_at
    const mins = Math.round(gsNum(sl.playtime_seconds, 0) / 60)
    const card = document.createElement('div')
    card.className = `gs-slot${empty ? ' empty' : ''}${sl.id === p.active_slot ? ' active' : ''}`
    card.innerHTML = `<div class="gs-thumb">${sl.thumbnail ? `<img src="${gsEsc(sl.thumbnail)}" alt="" style="max-width:100%;max-height:100%">` : (empty ? '＋' : '🖼')}</div>` +
      `<strong>${gsEsc(sl.label || sl.id)}</strong>${sl.id === p.active_slot ? ' ★ active' : ''}<br>` +
      (empty ? 'Empty slot' : `${gsEsc(sl.saved_at)} · Lv ${gsNum(sl.player_level, 1)} · ${mins} min played`) +
      `<br><small>${gsEsc(sl.scene || '')}</small><br><small>${gsEsc(sl.notes || '')}</small>` +
      `<div class="gs-row"><button class="ins-chip" data-act="active">Set active</button><button class="ins-chip gs-del-slot">Delete</button></div>`
    card.querySelector('[data-act="active"]').onclick = () => { gsProgCollect(false); p.active_slot = sl.id; gsProgRenderSlots() }
    card.querySelector('.gs-del-slot').onclick = () => { p.slots = (p.slots || []).filter(x => x !== sl); gsProgCollect(false); gsProgRenderSlots() }
    box.appendChild(card)
  }
}
function gsProgCollect(render = true) {
  gsProg.popup_enabled = gsEl('gsProgPopupOn').checked
  gsProg.popup_color = gsEl('gsProgPopupColor').value
  gsProg.popup_seconds = gsNum(gsEl('gsProgPopupSecs').value, 4)
  gsProg.popup_sound = gsEl('gsProgPopupSound').value.trim()
  gsProg.show_secret_hints = gsEl('gsProgSecretHints').checked
  gsProg.max_slots_per_profile = gsInt(gsEl('gsProgMaxSlots').value, 6)
  gsProg.save_dir = gsEl('gsProgSaveDir').value.trim() || 'saves'
  gsProg.achievements = [...gsEl('gsProgAch').querySelectorAll('.gs-entry')].map(wrap => {
    const v = gsReadEntry(wrap)
    return { id: gsStr(v[0]), title: gsStr(v[1]), icon: gsStr(v[2]), color: gsStr(v[3]), flag: gsStr(v[4]), op: gsStr(v[5], '=='), value: gsStr(v[6]), quest: gsStr(v[7]), reward_xp: gsNum(v[8], 0), sound: gsStr(v[9]), secret: !!v[10], description: gsStr(v[11]) }
  })
  if (render) { gsProgRenderAch(); gsProgRenderProfileSel() }
}
async function gsProgEval() {
  gsProgCollect(false)
  gsIssues('gsProgIssues', gsValidate(gsProg))
  const raw = await invoke('progression_evaluate', {
    jsonText: JSON.stringify(gsProg),
    flagsJson: JSON.stringify(gsFlagsFromText(gsEl('gsProgFlags').value)),
    activeQuestsJson: JSON.stringify(gsLines(gsEl('gsProgQuests').value)),
    alreadyJson: JSON.stringify(gsLines(gsEl('gsProgAlready').value)),
  })
  const out = gsParse(raw)
  const box = gsEl('gsProgPreview')
  const unlocked = (out.unlocked || []).map(u => `🏆 ${u.icon || ''} ${u.title} (+${gsNum(u.reward_xp)} XP)`).join('\n')
  const fresh = (out.newly_unlocked || []).map(u => `<div class="gs-popup-demo" style="border-color:${gsEsc(u.color || '#ffd166')}">🏆 <strong>${gsEsc(u.title)}</strong> — ${gsEsc(u.description || '')} <small>(+${gsNum(u.reward_xp)} XP · popup ${gsNum(u.popup_seconds, 4)}s)</small></div>`).join('')
  box.innerHTML = `<strong>${gsNum(out.unlocked_count, 0)} / ${gsNum(out.total, 0)} achievements</strong> · ${gsNum(out.total_xp, 0)} XP${out.popup_enabled ? '' : ' · popups OFF'}\n` +
    (unlocked || 'No achievements unlocked yet — set some flags above.') + fresh
}
async function gsProgSave() {
  gsProgCollect(false)
  gsIssues('gsProgIssues', gsValidate(gsProg))
  const saved = await invoke('progression_save', { path: GS_PROG_PATH, jsonText: JSON.stringify(gsProg) })
  gsStatus(`Progression saved → ${saved}`)
  toast(`Progression saved to ${saved}`, 'ok')
  if (typeof refreshProject === 'function') refreshProject()
}

// ------------------------------------------------------------ wiring
function gsWire() {
  const on = (id, fn) => { const el = gsEl(id); if (el) el.onclick = run(fn) }
  const onInput = (id, fn) => { const el = gsEl(id); if (el) el.addEventListener('input', fn) }
  // Combat
  on('gsCbFighter', () => {}) // select uses change below
  const cbSel = gsEl('gsCbFighter')
  if (cbSel) cbSel.addEventListener('change', () => { gsCbCollect(); gsCbFighterId = cbSel.value; gsCbRenderFighter() })
  on('gsCbAddFighter', () => {
    gsCbCollect()
    const n = (gsCb.fighters || []).length + 1
    const f = { id: `fighter_${n}`, name: `Fighter ${n}`, role: 'npc', max_health: 100, move_speed: 4, attack_range: 2, npc_id: '', idle_state: 'idle', move_state: 'run', hurt_state: 'hurt', death_state: 'death', weapons: [], abilities: [], combo: [], phases: [] }
    gsCb.fighters.push(f); gsCbFighterId = f.id; gsCbRenderFighters()
  })
  on('gsCbPresetBoss', async () => { gsCb = gsParse(await invoke('combat_load', { preset: 'boss' })); gsCbFighterId = ''; gsCbRenderFighters(); toast('Boss preset loaded — Save to keep it', 'info') })
  on('gsCbPresetHero', async () => { gsCb = gsParse(await invoke('combat_load', { preset: 'default' })); gsCbFighterId = ''; gsCbRenderFighters(); toast('Hero preset loaded — Save to keep it', 'info') })
  on('gsCbAddWeapon', () => { const f = gsCbCurrent(); if (!f) return; gsCbCollect(); f.weapons.push({ id: 'weapon', name: 'Weapon', kind: 'melee', damage: 10, cooldown: 0.5, range: 2, anim_state: 'attack', sound: '', projectile: '', ammo: '' }); gsCbRenderFighter() })
  on('gsCbAddAbility', () => { const f = gsCbCurrent(); if (!f) return; gsCbCollect(); f.abilities.push({ id: 'ability', name: 'Ability', cooldown: 5, damage: 0, effect: 'damage', duration: 0, anim_state: '', sound: '', sets_flag: '' }); gsCbRenderFighter() })
  on('gsCbAddCombo', () => { const f = gsCbCurrent(); if (!f) return; gsCbCollect(); f.combo.push({ input: 'attack', damage: 10, anim_state: 'attack', finisher: false }); gsCbRenderFighter() })
  on('gsCbAddPhase', () => { const f = gsCbCurrent(); if (!f) return; gsCbCollect(); f.phases.push({ id: 'phase', name: 'Phase', hp_below: 0.5, attack_mult: 1.5, speed_mult: 1.2, abilities: [], message: '', sets_flag: '' }); gsCbRenderFighter() })
  on('gsCbSimulate', gsCbSimulate)
  on('gsCbSave', gsCbSave)
  // Inventory
  on('gsInvPreset', async () => { gsInv = gsParse(await invoke('inventory_load', { preset: 'default' })); gsInvShopId = ''; gsInvRenderAll(); toast('Preset catalog loaded — Save to keep it', 'info') })
  on('gsInvSave', gsInvSave)
  on('gsInvAddItem', () => { gsInvCollect(false); const n = (gsInv.items || []).length + 1; gsInv.items.push({ id: `item_${n}`, name: `Item ${n}`, icon: '•', color: '', rarity: 'common', description: '', kind: 'misc', buy_price: 10, sell_price: 3, stackable: true, max_stack: 99, equip_slot: 'none', attack: 0, defense: 0, sets_flag: '' }); gsInvRenderItems() })
  on('gsInvAddShop', () => { gsInvCollect(false); const n = (gsInv.shops || []).length + 1; const sh = { id: `shop_${n}`, name: `Shop ${n}`, npc_id: '', markup: 1, sell_rate: 0.5, requires_flag: '', requires_op: '==', requires_value: '', stock: [] }; gsInv.shops.push(sh); gsInvShopId = sh.id; gsInvRenderShopSel() })
  const invShopSel = gsEl('gsInvShopSel')
  if (invShopSel) invShopSel.addEventListener('change', () => { gsInvCollect(false); gsInvShopId = invShopSel.value; gsInvRenderShopEditor() })
  on('gsInvAddRecipe', () => { gsInvCollect(false); const n = (gsInv.recipes || []).length + 1; gsInv.recipes.push({ id: `recipe_${n}`, result: '', result_count: 1, ingredients: [], station_flag: '', craft_time: 0 }); gsInvRenderRecipes() })
  on('gsInvShelf', gsInvShelf)
  on('gsInvCraftCheck', gsInvCraftCheck)
  onInput('gsInvCols', () => gsInvRenderGrid())
  onInput('gsInvRows', () => gsInvRenderGrid())
  // Music
  on('gsMusPreset', async () => { gsMus = gsParse(await invoke('music_load', { preset: 'default' })); gsMusRenderAll(); toast('Preset soundtrack loaded — Save to keep it', 'info') })
  on('gsMusSave', gsMusSave)
  on('gsMusAddLayer', () => { gsMusCollect(false); const n = (gsMus.layers || []).length + 1; gsMus.layers.push({ id: `layer_${n}`, sound: 'assets/sounds/music/layer.wav', volume: 0.8, fade_in: 2, fade_out: 2, reverb: 0.25, tempo: 1, loop: true }); gsMusRenderLayers() })
  on('gsMusAddMix', () => { gsMusCollect(false); gsMus.mixes.push({ state: 'exploration', scene: '', crossfade: 2, layers: [] }); gsMusRenderMixes() })
  on('gsMusResolve', gsMusResolve)
  // Destructibles
  on('gsDesPreset', async () => { gsDes = gsParse(await invoke('destructibles_load', { preset: 'default' })); gsDesRenderAll(); toast('Preset props & vehicles loaded — Save to keep it', 'info') })
  on('gsDesSave', gsDesSave)
  on('gsDesAddProp', () => { gsDesCollect(false); const n = (gsDes.props || []).length + 1; gsDes.props.push({ id: `prop_${n}`, prefab: 'prop', max_health: 30, stages: 1, broken_prefab: '', debris: [], debris_pool: 24, break_sound: '', hit_sound: '', drops_item: '', drops_count: 1, sets_flag: '', explosive: false, explosion_radius: 5, explosion_damage: 60 }); gsDesRenderProps(); gsDesFillTestSelects() })
  on('gsDesAddVehicle', () => { gsDesCollect(false); const n = (gsDes.vehicles || []).length + 1; gsDes.vehicles.push({ id: `vehicle_${n}`, name: `Vehicle ${n}`, prefab: 'vehicle', kind: 'car', max_speed: 18, acceleration: 8, turn_rate: 1.8, grip: 0.85, mass: 900, camera_distance: 8, engine_sound: '', drive_action: 'move', brake_action: 'brake' }); gsDesRenderVehicles(); gsDesFillTestSelects() })
  on('gsDesBreak', gsDesBreak)
  on('gsDesDrive', gsDesDrive)
  // Progression
  on('gsProgPreset', async () => { gsProg = gsParse(await invoke('progression_load', { preset: 'default' })); gsProgProfileId = ''; gsProgRenderAll(); toast('Preset set loaded — Save to keep it', 'info') })
  on('gsProgSave', gsProgSave)
  on('gsProgAddAch', () => { gsProgCollect(false); const n = (gsProg.achievements || []).length + 1; gsProg.achievements.push({ id: `achievement_${n}`, title: `Achievement ${n}`, icon: '🏆', color: '', flag: '', op: '==', value: 'true', quest: '', reward_xp: 0, sound: '', secret: false, description: '' }); gsProgRenderAch() })
  const progSel = gsEl('gsProgProfileSel')
  if (progSel) progSel.addEventListener('change', () => { gsProgCollect(false); gsProgProfileId = progSel.value; gsProgRenderSlots() })
  on('gsProgAddProfile', () => { gsProgCollect(false); const n = (gsProg.profiles || []).length + 1; const p = { id: `profile_${n}`, name: `Player ${n}`, active_slot: '', slots: [] }; gsProg.profiles.push(p); gsProgProfileId = p.id; gsProgRenderProfileSel() })
  on('gsProgAddSlot', () => {
    gsProgCollect(false)
    const p = gsProgCurrent()
    if (!p) return
    const n = (p.slots || []).length + 1
    const sl = { id: `slot_${n}`, label: '— Empty Slot —', scene: 'assets/level.scene.json', thumbnail: '', saved_at: '', playtime_seconds: 0, player_level: 1, notes: '' }
    p.slots.push(sl)
    if (!p.active_slot) p.active_slot = sl.id
    gsProgRenderSlots()
  })
  on('gsProgEval', gsProgEval)
}
gsWire()
