'use strict';
/* ==========================================================================
   Arquivo 8 de 10: tela Efeitos (EQ paramétrico de 8 bandas e compressor).
   Limites iguais aos do ProjectCodec::validate. Os valores são salvos no projeto.
   Na prévia: o EQ soa com filtros "bell" do navegador (aproximação do motor);
   o compressor só tem valores e curva, o som não passa por ele.
   ========================================================================== */
const BAND_COL = ['#5ba8ff', '#35c9b8', '#a8db5a', '#e8c26a', '#e07a5f', '#ff8fb1', '#c58bff', '#7ad7f0'];
const fx = { err: '', cerr: '' };

/* Resposta em dB de um filtro "bell" (fórmulas RBJ), na taxa do projeto. */
function bellDb(b, f, fs) {
  const A = Math.pow(10, b.gain_db / 40), w0 = 2 * Math.PI * Math.min(b.frequency_hz, fs * .45) / fs, al = Math.sin(w0) / (2 * b.q), c = Math.cos(w0);
  const b0 = 1 + al * A, b1 = -2 * c, b2 = 1 - al * A, a0 = 1 + al / A, a1 = -2 * c, a2 = 1 - al / A, w = 2 * Math.PI * f / fs;
  const re = (x, y, z) => x + y * Math.cos(w) + z * Math.cos(2 * w), im = (y, z) => -y * Math.sin(w) - z * Math.sin(2 * w);
  const nr = re(b0, b1, b2), ni = im(b1, b2), dr = re(a0, a1, a2), di = im(a1, a2);
  return 10 * Math.log10((nr * nr + ni * ni) / (dr * dr + di * di));
}
/* Curva estática de compressor com joelho suave (forma padrão), mais o ganho de compensação. */
function compOut(x, c) {
  const T = c.threshold_db, R = c.ratio, W = c.knee_db; let y;
  if (2 * (x - T) < -W) y = x; else if (2 * Math.abs(x - T) <= W) y = x + (1 / R - 1) * Math.pow(x - T + W / 2, 2) / (2 * W); else y = T + (x - T) / R;
  return y + c.makeup_gain_db;
}
function sizeCanvas(cv) {
  const dpr = Math.min(2, window.devicePixelRatio || 1), w = cv.clientWidth, h = cv.clientHeight; if (!w || !h) return null;
  cv.width = Math.round(w * dpr); cv.height = Math.round(h * dpr); const g = cv.getContext('2d'); g.setTransform(dpr, 0, 0, dpr, 0, 0); g.clearRect(0, 0, w, h); return { g, w, h };
}
function drawEq(t) {
  const cv = $('#eqCv'); if (!cv) return; const z = sizeCanvas(cv); if (!z) return; const { g, w, h } = z, fs = projSr();
  const X = f => (Math.log10(f) - Math.log10(20)) / 3 * (w - 60) + 34, Y = d => 8 + (1 - (d + 24) / 48) * (h - 28);
  g.font = '11px ' + getComputedStyle(document.body).fontFamily; g.fillStyle = '#8a8a93'; g.strokeStyle = 'rgba(255,255,255,.07)'; g.lineWidth = 1;
  [-24, -12, 0, 12, 24].forEach(d => { g.beginPath(); g.moveTo(34, Math.round(Y(d)) + .5); g.lineTo(w - 6, Math.round(Y(d)) + .5); g.stroke(); g.textAlign = 'right'; g.fillText((d > 0 ? '+' : d < 0 ? '−' : '') + Math.abs(d), 28, Y(d) + 4); });
  [[20, '20'], [50, '50'], [100, '100'], [200, '200'], [500, '500'], [1000, '1k'], [2000, '2k'], [5000, '5k'], [10000, '10k'], [20000, '20k']].forEach(([f, l]) => { g.beginPath(); g.moveTo(Math.round(X(f)) + .5, 8); g.lineTo(Math.round(X(f)) + .5, h - 20); g.stroke(); g.textAlign = 'center'; g.fillText(l, X(f), h - 6); });
  const on = t.equalizer_bands.filter(b => b.enabled && b.gain_db !== 0), N = 240; g.beginPath();
  for (let i = 0; i <= N; i++) { const f = 20 * Math.pow(1000, i / N); let d = 0; on.forEach(b => d += bellDb(b, f, fs)); d = clamp(d, -24, 24); i ? g.lineTo(X(f), Y(d)) : g.moveTo(X(f), Y(d)); }
  g.strokeStyle = '#ffb547'; g.lineWidth = 2; g.stroke();
  g.lineTo(X(20000), Y(0)); g.lineTo(X(20), Y(0)); g.closePath(); g.fillStyle = 'rgba(255,181,71,.12)'; g.fill();
  t.equalizer_bands.forEach((b, i) => { if (!b.enabled) return; g.beginPath(); g.arc(X(clamp(b.frequency_hz, 20, 20000)), Y(clamp(b.gain_db, -24, 24)), 5, 0, 7); g.fillStyle = BAND_COL[i]; g.fill(); g.strokeStyle = '#0c0c0d'; g.lineWidth = 2; g.stroke(); });
  if (!t.equalizer_bands.some(b => b.enabled)) { g.fillStyle = '#a4a4ad'; g.textAlign = 'center'; g.font = '13px ' + getComputedStyle(document.body).fontFamily; g.fillText('Nenhuma banda ligada. Ligue uma banda abaixo.', w / 2, Y(0) - 12); }
}
function drawComp(t) {
  const cv = $('#cpCv'); if (!cv) return; const z = sizeCanvas(cv); if (!z) return; const { g, w, h } = z, c = t.compressor, lo = -60, hi = 12;
  const X = d => 30 + (d - lo) / (0 - lo) * (w - 40), Y = d => 8 + (1 - (clamp(d, lo, hi) - lo) / (hi - lo)) * (h - 28);
  g.font = '11px ' + getComputedStyle(document.body).fontFamily; g.fillStyle = '#8a8a93'; g.strokeStyle = 'rgba(255,255,255,.07)'; g.lineWidth = 1;
  [-60, -40, -20, 0].forEach(d => { g.beginPath(); g.moveTo(Math.round(X(d)) + .5, 8); g.lineTo(Math.round(X(d)) + .5, h - 20); g.stroke(); g.textAlign = d === lo ? 'left' : 'center'; g.fillText(d ? '−' + Math.abs(d) : '0', X(d) + (d === lo ? 4 : 0), h - 6); });
  [-60, -40, -20, 0, 12].forEach(d => { g.beginPath(); g.moveTo(30, Math.round(Y(d)) + .5); g.lineTo(w - 10, Math.round(Y(d)) + .5); g.stroke(); g.textAlign = 'right'; g.fillText(d > 0 ? '+' + d : d ? '−' + Math.abs(d) : '0', 24, Y(d) + 4); });
  g.setLineDash([4, 4]); g.strokeStyle = 'rgba(255,255,255,.25)'; g.beginPath(); g.moveTo(X(lo), Y(lo)); g.lineTo(X(0), Y(0)); g.stroke(); g.setLineDash([]);
  g.strokeStyle = 'rgba(255,181,71,.5)'; g.beginPath(); g.moveTo(X(c.threshold_db) + .5, 8); g.lineTo(X(c.threshold_db) + .5, h - 20); g.stroke();
  g.beginPath(); for (let x = lo; x <= 0.001; x += 1) { const y = compOut(x, c); x === lo ? g.moveTo(X(x), Y(y)) : g.lineTo(X(x), Y(y)); }
  g.strokeStyle = c.enabled ? '#ffb547' : '#6c6c75'; g.lineWidth = 2; g.stroke();
}
function band(i, b) {
  const col = BAND_COL[i];
  return `<tr data-i="${i}" class="${b.enabled ? 'on' : ''}"><td><button class="bandbtn" data-i="${i}" aria-pressed="${b.enabled}" aria-label="Banda ${i + 1}, ${b.enabled ? 'ligada' : 'desligada'}"><i style="background:${col}"></i>${i + 1}</button></td>
  <td><input class="num" data-k="frequency_hz" data-i="${i}" inputmode="decimal" aria-label="Frequência da banda ${i + 1} em Hz" value="${nf0.format(Math.round(b.frequency_hz * 10) / 10)}"></td>
  <td><input class="num" data-k="gain_db" data-i="${i}" inputmode="decimal" aria-label="Ganho da banda ${i + 1} em dB" value="${nf1.format(b.gain_db)}"></td>
  <td><input class="num" data-k="q" data-i="${i}" inputmode="decimal" aria-label="Q da banda ${i + 1}" value="${nf2.format(b.q)}"></td></tr>`;
}
const nf2 = new Intl.NumberFormat('pt-BR', { minimumFractionDigits: 2, maximumFractionDigits: 2 });
const CP = [
  ['threshold_db', 'Limiar', 'dB', LIMITS.compThr, nf1], ['ratio', 'Razão', ':1', LIMITS.compRatio, nf1], ['attack_ms', 'Ataque', 'ms', LIMITS.compAtk, nf1],
  ['release_ms', 'Liberação', 'ms', LIMITS.compRel, nf1], ['knee_db', 'Joelho suave', 'dB', LIMITS.compKnee, nf1], ['makeup_gain_db', 'Ganho de compensação', 'dB', LIMITS.compMakeup, nf1]
];
function renderFx() {
  const v = $('#v-fx'), p = S.project;
  if (!p.tracks.length) { v.innerHTML = `<div class="vh"><h1>Efeitos</h1><p>EQ paramétrico e compressor de cada faixa.</p></div><div class="empty-tl" style="position:static;padding:30px 34px"><h2>Nenhuma faixa ainda</h2><p>Adicione uma faixa no Editor para ajustar o EQ e o compressor dela.</p></div>`; return; }
  if (!S.sel || !track(S.sel)) S.sel = p.tracks[0].id; const t = track(S.sel);
  const nyq = Math.min(20000, p.settings.sample_rate * .45);
  v.innerHTML = `<div class="vh fxh"><div><h1>Efeitos</h1><p>EQ de 8 bandas e compressor da faixa. Os valores são salvos no projeto, com os limites do motor.</p></div>
    <label class="fxsel">Faixa <select id="fxTrack">${p.tracks.map(x => `<option value="${esc(x.id)}"${x.id === t.id ? ' selected' : ''}>${esc(x.name)}</option>`).join('')}</select></label></div>
  <div class="scroll"><div class="fx-grid">
    <section class="fxs" aria-labelledby="eqH"><h2 id="eqH">EQ paramétrico</h2>
      <canvas id="eqCv" role="img" aria-label="Curva de resposta do EQ da faixa ${esc(t.name)}"></canvas>
      <table class="fxt"><thead><tr><th>Banda</th><th>Frequência (Hz)</th><th>Ganho (dB)</th><th>Q</th></tr></thead><tbody>${t.equalizer_bands.map((b, i) => band(i, b)).join('')}</tbody></table>
      <div class="err" id="fxErr" role="alert"></div>
      <p class="note">Frequência de 20 a 20.000 Hz (uma banda ligada vai até ${nf0.format(nyq)} Hz nesta taxa de ${nf0.format(p.settings.sample_rate)} Hz), ganho de −24 a +24 dB, Q de 0,1 a 18. Na prévia o EQ usa filtros do navegador, uma aproximação do motor.</p></section>
    <section class="fxs" aria-labelledby="cpH"><h2 id="cpH">Compressor</h2>
      <canvas id="cpCv" role="img" aria-label="Curva de compressão da faixa ${esc(t.name)}"></canvas>
      <div class="pr"><span>Compressor</span><button class="btn" id="cpOn" aria-pressed="${t.compressor.enabled}">${t.compressor.enabled ? 'Ligado' : 'Desligado'}</button></div>
      ${CP.map(([k, lb, u, [a, b], nf]) => `<div class="pr"><label for="cp_${k}">${lb} <small>${nf0.format(a).replace('-', '−')} a ${nf0.format(b)} ${u}</small></label><input class="num" id="cp_${k}" data-k="${k}" inputmode="decimal" value="${nf.format(t.compressor[k])}"></div>`).join('')}
      <div class="err" id="cpErr" role="alert"></div>
      <p class="note">A curva é calculada dos valores. Na prévia o som não passa pelo compressor. No motor ele atua por faixa, depois do EQ e antes do mixer.</p></section>
  </div></div>`;
  $('#fxTrack').onchange = e => { selectTrack(e.target.value); renderFx(); };
  const eqRange = { frequency_hz: [LIMITS.eqFreqMin, LIMITS.eqFreqMax, 'A frequência da banda precisa ficar entre 20 e 20.000 Hz.'], gain_db: [-LIMITS.eqGainMax, LIMITS.eqGainMax, 'O ganho da banda precisa ficar entre −24 e +24 dB.'], q: [LIMITS.eqQMin, LIMITS.eqQMax, 'O Q da banda precisa ficar entre 0,1 e 18.'] };
  const patch = (obj, key, val) => { const old = obj[key]; obj[key] = val; const e = validateProject(S.project); if (e) obj[key] = old; return e; };
  const done = () => { applyAudio(); drawEq(t); drawComp(t); renderInspector(); };
  $$('.fxt input').forEach(inp => inp.onchange = () => {
    const i = +inp.dataset.i, k = inp.dataset.k, b = t.equalizer_bands[i], [lo, hi, msg] = eqRange[k], val = numIn(inp.value), er = $('#fxErr');
    if (!inR(val, lo, hi)) { inp.setAttribute('aria-invalid', 'true'); er.textContent = msg; return; }
    const e = patch(b, k, val); if (e) { inp.setAttribute('aria-invalid', 'true'); er.textContent = e; inp.value = k === 'q' ? nf2.format(b[k]) : nf1.format(b[k]); return; }
    inp.removeAttribute('aria-invalid'); er.textContent = ''; inp.value = k === 'q' ? nf2.format(val) : k === 'gain_db' ? nf1.format(val) : nf0.format(val); done();
  });
  $$('.bandbtn').forEach(btn => btn.onclick = () => {
    const b = t.equalizer_bands[+btn.dataset.i], er = $('#fxErr'), e = patch(b, 'enabled', !b.enabled);
    if (e) { er.textContent = `${e} Ajuste a frequência da banda ${+btn.dataset.i + 1} antes de ligar.`; return; }
    er.textContent = ''; btn.setAttribute('aria-pressed', String(b.enabled)); btn.closest('tr').classList.toggle('on', b.enabled); btn.setAttribute('aria-label', `Banda ${+btn.dataset.i + 1}, ${b.enabled ? 'ligada' : 'desligada'}`); done();
  });
  $('#cpOn').onclick = () => { t.compressor.enabled = !t.compressor.enabled; $('#cpOn').setAttribute('aria-pressed', String(t.compressor.enabled)); $('#cpOn').textContent = t.compressor.enabled ? 'Ligado' : 'Desligado'; applyAudio(); drawComp(t); renderInspector(); };
  CP.forEach(([k, lb, u, [a, b], nf]) => { const inp = $('#cp_' + k); inp.onchange = () => {
    const val = numIn(inp.value), er = $('#cpErr'); if (!inR(val, a, b)) { inp.setAttribute('aria-invalid', 'true'); er.textContent = `${lb}: use um valor de ${nf0.format(a).replace('-', '−')} a ${nf0.format(b)} ${u}.`; return; }
    inp.removeAttribute('aria-invalid'); er.textContent = ''; t.compressor[k] = val; inp.value = nf.format(val); applyAudio(); drawComp(t);
  }; });
  requestAnimationFrame(() => { drawEq(t); drawComp(t); });
}
