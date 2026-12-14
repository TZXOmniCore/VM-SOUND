'use strict';
/* ==========================================================================
   Arquivo 5 de 10: medidores (pico e RMS reais, lidos do Web Audio) e forma de
   onda em mapa de calor (cor da faixa -> brasa -> âmbar -> branco quente).
   ========================================================================== */
/* =========================================================================
   Medidores
   ========================================================================= */
const M = new Map(); // elemento-chave -> estado
function meterState(key) { let m = M.get(key); if (!m) M.set(key, m = { v: 0, hold: 0, holdT: 0, clip: false, pk: -90, rms: -90 }); return m; }
function readAnalyser(an) {
  an.getFloatTimeDomainData(A.buf); let p = 0, s = 0;
  for (let i = 0; i < 1024; i++) { const x = A.buf[i], a = x < 0 ? -x : x; if (a > p) p = a; s += x * x; }
  return { pk: p, rms: Math.sqrt(s / 1024) };
}
const toDb = x => x <= 1e-5 ? -90 : 20 * Math.log10(x);
function ball(key, db, dt) {
  const m = meterState(key); const target = clamp((db + 60) / 60, 0, 1);
  m.v = target > m.v ? target : Math.max(target, m.v - dt * .55);
  if (target >= m.hold) { m.hold = target; m.holdT = 1.3; } else { m.holdT -= dt; if (m.holdT <= 0) m.hold = Math.max(target, m.hold - dt * .4); }
  if (db >= -0.1) m.clip = true;
  return m;
}
let lastT = performance.now(), raf = 0, idleFrames = 0;
function kick() { idleFrames = 0; if (!raf) { lastT = performance.now(); raf = requestAnimationFrame(frame); } }
function frame(now) {
  raf = 0; const dt = Math.min(.1, (now - lastT) / 1000); lastT = now; let alive = S.state === 'playing';
  if (S.state === 'playing') {
    const p = curPos(); if (p >= duration()) { stopPlayback(); alive = false; } else {
      updateClock();
      const sc = $('.tl-scroll'); if (sc && S.view === 'editor' && $('#v-editor').dataset.mode === 'editor') { const x = S.pps * p + hdrW(); if (x > sc.scrollLeft + sc.clientWidth - 40) sc.scrollLeft = x - 280; }
    }
  }
  if (A.ctx) {
    S.project.tracks.forEach(t => {
      const n = A.nodes[t.id]; if (!n) return;
      const l = readAnalyser(n.aL), r = readAnalyser(n.aR);
      paintStrip(t.id, ball(t.id + 'L', toDb(l.pk), dt), ball(t.id + 'R', toDb(r.pk), dt));
    });
    const l = readAnalyser(A.mAL), r = readAnalyser(A.mAR), pl = toDb(Math.max(l.pk, r.pk)), rm = toDb(Math.max(l.rms, r.rms));
    const mL = ball('mL', toDb(l.pk), dt), mR = ball('mR', toDb(r.pk), dt);
    paintMaster(mL, mR, pl, rm);
    for (const m of M.values()) if (m.v > .004 || m.hold > .004) alive = true;
  }
  if (alive || idleFrames++ < 40) kick();
}
function setClipPath(elm, v, vertical = true) { elm.style.clipPath = vertical ? `inset(${(1 - v) * 100}% 0 0 0)` : `inset(0 ${(1 - v) * 100}% 0 0)`; }
function paintStrip(id, L, R) {
  const s = $(`.strip[data-id="${CSS.escape(id)}"]`);
  if (s) { const bars = $$('.mb', s); [L, R].forEach((m, i) => { setClipPath($('i', bars[i]), m.v); $('em', bars[i]).style.bottom = `calc(${m.hold * 100}% - 2px)`; bars[i].classList.toggle('clipping', m.clip); }); }
  const h = $(`.row[data-id="${CSS.escape(id)}"] .hm i`); if (h) setClipPath(h, Math.max(L.v, R.v), false);
}
let mpk = -90, mrms = -90;
function paintMaster(L, R, pk, rms) {
  setClipPath($('#mmL i'), L.v, false); setClipPath($('#mmR i'), R.v, false);
  mpk = Math.max(pk, mpk - .6); mrms = rms;
  $('#mmPk').textContent = fmtDb(mpk); $('#mmRms').textContent = fmtDb(mrms);
  const s = $('.master .strip'); if (s) { const bars = $$('.mb', s); [L, R].forEach((m, i) => { setClipPath($('i', bars[i]), m.v); $('em', bars[i]).style.bottom = `calc(${m.hold * 100}% - 2px)`; }); const p = $('#mxPk'); if (p) p.textContent = fmtDb(mpk); }
  const g = $('#glow'); if (g) g.style.opacity = clamp((Math.max(L.v, R.v) - .5) * 1.6, 0, .6);
}

/* =========================================================================
   Forma de onda como mapa de calor
   ========================================================================= */
const LUTS = {};
const hex = h => [parseInt(h.slice(1, 3), 16), parseInt(h.slice(3, 5), 16), parseInt(h.slice(5, 7), 16)];
const mixc = (a, b, t) => a.map((v, i) => Math.round(v + (b[i] - v) * t));
function lut(base) {
  if (LUTS[base]) return LUTS[base];
  const b = hex(base), dark = mixc(b, [12, 12, 13], .62), amber = [255, 181, 71], ember = [255, 122, 69], hot = [255, 241, 214], out = [];
  for (let i = 0; i < 256; i++) {
    const a = i / 255; let c;
    if (a < .42) c = mixc(dark, b, a / .42); else if (a < .72) c = mixc(b, ember, (a - .42) / .3); else if (a < .9) c = mixc(ember, amber, (a - .72) / .18); else c = mixc(amber, hot, (a - .9) / .1);
    out.push(`rgb(${c[0]},${c[1]},${c[2]})`);
  }
  return LUTS[base] = out;
}
function drawWave(cv, pk, w, h, base) {
  const dpr = Math.min(2, window.devicePixelRatio || 1);
  cv.width = Math.max(1, Math.round(w * dpr)); cv.height = Math.max(1, Math.round(h * dpr)); cv.style.width = w + 'px'; cv.style.height = h + 'px';
  const g = cv.getContext('2d'); g.setTransform(dpr, 0, 0, dpr, 0, 0); g.clearRect(0, 0, w, h);
  const L = lut(base), mid = h / 2, n = pk.n, amp = h * .46;
  for (let x = 0; x < w; x++) {
    const i0 = Math.floor(x / w * n), i1 = Math.max(i0 + 1, Math.ceil((x + 1) / w * n)); let m = 0, r = 0, c = 0;
    for (let i = i0; i < i1 && i < n; i++) { if (pk.pk[i] > m) m = pk.pk[i]; r += pk.rms[i]; c++; }
    r = c ? r / c : 0; const ph = Math.max(1, m * amp), rh = Math.max(.6, Math.min(m, r * 1.7) * amp);
    g.globalAlpha = .5; g.fillStyle = L[Math.min(255, Math.floor(m * 255))]; g.fillRect(x, mid - ph, 1, ph * 2);
    g.globalAlpha = 1; g.fillStyle = L[Math.min(255, Math.floor(Math.min(1, r * 2.1) * 255))]; g.fillRect(x, mid - rh, 1, rh * 2);
  }
  g.globalAlpha = .25; g.fillStyle = '#fff1d6'; g.fillRect(0, mid, w, 1);
}

const hdrW = () => parseInt(getComputedStyle(document.documentElement).getPropertyValue('--hdr')) || 236;
