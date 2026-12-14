'use strict';
/* ==========================================================================
   Arquivo 3 de 10: áudio de demonstração e picos de forma de onda.
   O áudio de demonstração é sintetizado aqui; não existe arquivo de som.
   ========================================================================== */
/* =========================================================================
   Áudio de demonstração (gerado aqui, sem arquivos)
   ========================================================================= */
function synthDemo() {
  const sr = 48000, bpm = 120, beat = 60 / bpm, bars = 8, len = Math.round(sr * beat * 4 * bars), TAU = Math.PI * 2;
  let seed = 7; const rnd = () => { seed |= 0; seed = seed + 0x6D2B79F5 | 0; let t = Math.imul(seed ^ seed >>> 15, 1 | seed); t = t + Math.imul(t ^ t >>> 7, 61 | t) ^ t; return ((t ^ t >>> 14) >>> 0) / 4294967296; };
  const mk = () => [new Float32Array(len), new Float32Array(len)];
  const T = { drums: mk(), bass: mk(), chords: mk(), lead: mk() };
  const add = (tr, t0, n, fn, gl = 1, gr = 1) => { const a = Math.round(t0 * sr); for (let i = 0; i < n && a + i < len; i++) { const v = fn(i / sr, i); tr[0][a + i] += v * gl; tr[1][a + i] += v * gr; } };
  const D = T.drums;
  for (let b = 0; b < bars; b++) for (let k = 0; k < 4; k++) {
    const t0 = (b * 4 + k) * beat; let ph = 0;
    add(D, t0, sr * .42, (t) => { ph += TAU * (45 + 95 * Math.exp(-t * 32)) / sr; return Math.sin(ph) * Math.exp(-t * 8) * .95; });
    if (k === 1 || k === 3) add(D, t0, sr * .26, (t) => (rnd() * 2 - 1) * Math.exp(-t * 20) * .45 + Math.sin(TAU * 185 * t) * Math.exp(-t * 17) * .4, .95, 1.05);
    for (let h = 0; h < 2; h++) { let prev = 0; add(D, t0 + h * beat / 2, sr * .07, (t) => { const n = rnd() * 2 - 1, hp = n - prev; prev = n; return hp * Math.exp(-t * 70) * (h ? .3 : .17); }, .8, 1.1); }
  }
  const roots = [55, 43.65, 65.41, 49], chords = [[220, 261.63, 329.63], [174.61, 220, 261.63], [261.63, 329.63, 392], [196, 246.94, 293.66]];
  for (let b = 0; b < bars; b++) {
    const root = roots[b % 4], ch = chords[b % 4], bt = b * 4 * beat;
    [[0, 1], [1.5, 1], [2, 2], [3, 1.5]].forEach(([st, m]) => { const f = root * m; add(T.bass, bt + st * beat, sr * .42, (t) => (Math.sin(TAU * f * t) + .5 * Math.sin(TAU * 2 * f * t) + .22 * Math.sin(TAU * 3 * f * t)) * Math.min(1, t / .006) * Math.exp(-t * 4.2) * .6); });
    const dur = 4 * beat;
    ch.forEach(f => { add(T.chords, bt, Math.round(dur * sr), (t) => { const e = Math.min(1, t / .3) * Math.min(1, (dur - t) / .45); return (Math.sin(TAU * f * (1 - .0016) * t) + .35 * Math.sin(TAU * 2 * f * t)) * e * .12; }, 1, .0); add(T.chords, bt, Math.round(dur * sr), (t) => { const e = Math.min(1, t / .3) * Math.min(1, (dur - t) / .45); return (Math.sin(TAU * f * (1 + .0016) * t) + .35 * Math.sin(TAU * 2 * f * t)) * e * .12; }, 0, 1); });
    if (b >= 2) for (let s = 0; s < 32; s++) { const f = ch[[0, 1, 2, 1][s % 4]] * (s % 8 < 4 ? 2 : 4), l = s % 2 ? .85 : .5, r = s % 2 ? .5 : .85; add(T.lead, bt + s * beat / 8, sr * .34, (t) => (Math.sin(TAU * f * t) + .3 * Math.sin(TAU * 2 * f * t)) * Math.min(1, t / .004) * Math.exp(-t * 9) * .32, l, r); }
  }
  const gains = [-2, -4, -8, -7].map(dbToLin), names = Object.keys(T); let pk = 0;
  for (let i = 0; i < len; i++) for (let c = 0; c < 2; c++) { let s = 0; names.forEach((n, k) => s += T[n][c][i] * gains[k]); pk = Math.max(pk, Math.abs(s)); }
  const norm = .84 / pk; names.forEach(n => { T[n][0].forEach((v, i) => T[n][0][i] = v * norm); T[n][1].forEach((v, i) => T[n][1][i] = v * norm); });
  return { sr, T };
}

function buildPeaks(L, R) {
  const B = 256, n = Math.ceil(L.length / B), pk = new Float32Array(n), rms = new Float32Array(n);
  for (let i = 0; i < n; i++) {
    let m = 0, s = 0; const a = i * B, b = Math.min(L.length, a + B);
    for (let j = a; j < b; j++) { const x = L[j], y = R[j], ax = x < 0 ? -x : x, ay = y < 0 ? -y : y, mm = ax > ay ? ax : ay; if (mm > m) m = mm; s += x * x + y * y; }
    pk[i] = m; rms[i] = Math.sqrt(s / ((b - a) * 2));
  }
  return { n, B, pk, rms };
}
function makeMedia(name, L, R, sr, kind, chOrig, srOrig) {
  const buf = new AudioBuffer({ numberOfChannels: 2, length: L.length, sampleRate: sr });
  buf.copyToChannel(L, 0); buf.copyToChannel(R, 1);
  return { name, L, R, sr, kind, buffer: buf, duration: L.length / sr, peaks: buildPeaks(L, R), ch: chOrig || 2, srOrig: srOrig || sr };
}
