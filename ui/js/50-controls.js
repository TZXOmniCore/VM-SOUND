'use strict';
/* ==========================================================================
   Arquivo 6 de 10: controles (fader, knob), avisos e a "fonte única de verdade"
   dos parâmetros de faixa e da saída principal.
   O knob hoje gira arrastando na vertical. A opção de trocar entre girar e
   arrastar, que você pediu, fica para depois.
   ========================================================================== */

/* Fader: posição 0 = −∞ (−90 dB), 0,01..0,75 = −60..0 dB, 0,75..1 = 0..+12 dB. */
const faderPos = db => db <= -89.95 ? 0 : db >= 0 ? .75 + db / 12 * .25 : db <= -60 ? .01 : .01 + (db + 60) / 60 * .74;
const faderDb = p => p >= .75 ? (p - .75) / .25 * 12 : p <= .005 ? -90 : -60 + (p - .01) / .74 * 60;
const r1 = v => Math.round(v * 10) / 10;
function makeFader(get, set, label) {
  const f = document.createElement('div'); f.className = 'fader'; f.tabIndex = 0; f.setAttribute('role', 'slider');
  f.setAttribute('aria-label', label); f.setAttribute('aria-orientation', 'vertical'); f.setAttribute('aria-valuemin', String(LIMITS.gainMin)); f.setAttribute('aria-valuemax', String(LIMITS.gainMax));
  f.innerHTML = '<div class="fgroove"></div>' + [12, 6, 0, -6, -12, -24, -40, -90].map(d => `<div class="ftick${d === 0 ? ' z' : ''}" style="bottom:calc(${faderPos(d)}*(100% - 22px) + 11px)"><span>${d === -90 ? '−∞' : (d > 0 ? '+' : d < 0 ? '−' : '') + Math.abs(d)}</span></div>`).join('') + '<div class="cap"></div>';
  const upd = () => { const d = get(); f.style.setProperty('--p', faderPos(d)); f.setAttribute('aria-valuenow', r1(d)); f.setAttribute('aria-valuetext', d <= -89.95 ? 'menos infinito' : fmtGain(d) + ' dB'); };
  const fromY = e => { const r = f.getBoundingClientRect(); const p = clamp(1 - (e.clientY - r.top - 11) / (r.height - 22), 0, 1); set(r1(faderDb(p))); };
  f.addEventListener('pointerdown', e => { e.stopPropagation(); f.setPointerCapture(e.pointerId); fromY(e); f.onpointermove = fromY; });
  f.addEventListener('pointerup', () => { f.onpointermove = null; });
  f.addEventListener('dblclick', () => set(0));
  f.addEventListener('keydown', e => { const k = { ArrowUp: .5, ArrowRight: .5, ArrowDown: -.5, ArrowLeft: -.5, PageUp: 3, PageDown: -3 }[e.key]; if (k) { e.preventDefault(); set(r1(clamp(get() + k, LIMITS.gainMin, LIMITS.gainMax))); } else if (e.key === 'Home') { e.preventDefault(); set(LIMITS.gainMin); } else if (e.key === 'End') { e.preventDefault(); set(LIMITS.gainMax); } else if (e.key === '0') set(0); });
  f.sync = upd; upd(); return f;
}
function makeKnob(get, set, label) {
  const k = document.createElement('div'); k.className = 'knob'; k.tabIndex = 0; k.setAttribute('role', 'slider'); k.setAttribute('aria-label', label);
  k.setAttribute('aria-valuemin', '-100'); k.setAttribute('aria-valuemax', '100');
  const upd = () => { const p = get(); k.style.setProperty('--a', (p * 135) + 'deg'); k.setAttribute('aria-valuenow', Math.round(p * 100)); k.setAttribute('aria-valuetext', fmtPan(p)); k.title = 'Pan: ' + fmtPan(p) + ' (duplo clique zera)'; };
  let y0 = 0, p0 = 0;
  k.addEventListener('pointerdown', e => { e.stopPropagation(); k.setPointerCapture(e.pointerId); y0 = e.clientY; p0 = get(); k.onpointermove = ev => set(Math.round(clamp(p0 + (y0 - ev.clientY) / 90, -1, 1) * 100) / 100); });
  k.addEventListener('pointerup', () => k.onpointermove = null);
  k.addEventListener('dblclick', () => set(0));
  k.addEventListener('keydown', e => { const d = { ArrowUp: .05, ArrowRight: .05, ArrowDown: -.05, ArrowLeft: -.05 }[e.key]; if (d) { e.preventDefault(); set(Math.round(clamp(get() + d, -1, 1) * 100) / 100); } else if (e.key === 'Home') set(-1); else if (e.key === 'End') set(1); });
  k.sync = upd; upd(); return k;
}

/* =========================================================================
   Parâmetros de faixa e da saída principal (um só lugar atualiza tudo)
   ========================================================================= */
function setParam(id, key, val, src) {
  const t = track(id); if (!t) return;
  if (key === 'gain_db') val = clamp(val, LIMITS.gainMin, LIMITS.gainMax);
  if (key === 'pan') val = clamp(val, -1, 1);
  t[key] = val; applyAudio(); syncTrack(id, src);
}
function syncTrack(id, src) {
  const t = track(id); if (!t) return;
  const row = $(`.row[data-id="${CSS.escape(id)}"]`);
  if (row) { $('.th-db', row).textContent = fmtGain(t.gain_db) + ' dB'; $$('.ms', row).forEach(b => b.setAttribute('aria-pressed', String(b.classList.contains('m') ? t.muted : t.solo))); }
  const s = $(`.strip[data-id="${CSS.escape(id)}"]`);
  if (s) { $('.fader', s).sync(); $('.knob', s).sync(); $('.kv', s).textContent = fmtPan(t.pan); $('.sdb', s).textContent = fmtGain(t.gain_db); $$('.ms', s).forEach(b => b.setAttribute('aria-pressed', String(b.classList.contains('m') ? t.muted : t.solo))); }
  if (S.sel === id) {
    const g = $('#inGain'), p = $('#inPan');
    if (g && g !== src && document.activeElement !== g) g.value = nf1.format(t.gain_db);
    if (p && p !== src && document.activeElement !== p) p.value = String(t.pan).replace('.', ',');
    $$('#insp .ip-track .ms').forEach(b => b.setAttribute('aria-pressed', String(b.classList.contains('m') ? t.muted : t.solo)));
  }
}
function setMaster(key, val) {
  const m = S.project.master;
  if (key === 'gain_db') val = clamp(val, LIMITS.gainMin, LIMITS.gainMax);
  if (key === 'pan') val = clamp(val, -1, 1);
  m[key] = val; applyAudio(); syncMaster();
}
function syncMaster() {
  const s = $('#masterStrip'); if (!s) return; const m = S.project.master;
  $('.fader', s).sync(); $('.knob', s).sync(); $('.kv', s).textContent = fmtPan(m.pan); $('#mxDb').textContent = fmtGain(m.gain_db);
  $('.ms.m', s).setAttribute('aria-pressed', String(m.muted));
}

/* =========================================================================
   Aviso rápido
   ========================================================================= */
function toast(msg, kind = '') {
  const t = document.createElement('div'); t.className = 'toast ' + kind; t.textContent = msg; $('#toasts').appendChild(t);
  setTimeout(() => { t.classList.add('out'); setTimeout(() => t.remove(), 320); }, kind === 'err' ? 7000 : 4200);
}
