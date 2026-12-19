'use strict';
/* ==========================================================================
   Arquivo 4 de 10: áudio da prévia (Web Audio) e transporte.
   Só existe para a página soar no navegador. No app instalado, quem toca é o
   motor C++ (WASAPI). Aqui: região -> ganho/fades -> EQ -> faixa (ganho, pan)
   -> saída principal (ganho, pan, mudo). O compressor NÃO é aplicado.
   ========================================================================== */
const A = { ctx: null, master: null, mpan: null, mAL: null, mAR: null, nodes: {}, sources: [], t0: 0, buf: new Float32Array(1024) };
function ensureCtx() {
  if (A.ctx) return A.ctx;
  const c = A.ctx = new (window.AudioContext || window.webkitAudioContext)({ latencyHint: 'interactive' });
  A.master = c.createGain(); A.mpan = c.createStereoPanner(); A.master.connect(A.mpan); A.mpan.connect(c.destination);
  const sp = c.createChannelSplitter(2); A.mAL = c.createAnalyser(); A.mAR = c.createAnalyser(); A.mAL.fftSize = A.mAR.fftSize = 1024;
  A.mpan.connect(sp); sp.connect(A.mAL, 0); sp.connect(A.mAR, 1);
  $('#outTxt').innerHTML = `Saída do navegador<br>${nf0.format(c.sampleRate)} Hz`;
  return c;
}
function ensureNodes(t) {
  if (A.nodes[t.id]) return A.nodes[t.id];
  const c = ensureCtx(), g = c.createGain(), p = c.createStereoPanner(), sp = c.createChannelSplitter(2), aL = c.createAnalyser(), aR = c.createAnalyser();
  /* EQ: 8 filtros "bell" em série, antes do ganho da faixa (aproximação do EQ do motor com filtros do navegador). */
  const eq = Array.from({ length: LIMITS.eqBands }, () => { const f = c.createBiquadFilter(); f.type = 'peaking'; return f; });
  eq.forEach((f, i) => { if (i) eq[i - 1].connect(f); }); eq[eq.length - 1].connect(g);
  aL.fftSize = aR.fftSize = 1024; g.connect(p); p.connect(A.master); p.connect(sp); sp.connect(aL, 0); sp.connect(aR, 1);
  return A.nodes[t.id] = { g, p, aL, aR, eq, in: eq[0] };
}
function applyAudio() {
  if (window.__VM_NATIVE) { if (window.vmNativeScheduleSync) window.vmNativeScheduleSync(); return; }
  if (!A.ctx) return;
  const anySolo = S.project.tracks.some(t => t.solo), now = A.ctx.currentTime, m = S.project.master;
  S.project.tracks.forEach(t => {
    const n = ensureNodes(t), on = !t.muted && (!anySolo || t.solo);
    n.g.gain.setTargetAtTime(on ? dbToLin(t.gain_db) : 0, now, .015); n.p.pan.setTargetAtTime(t.pan, now, .015);
    const nyq = A.ctx.sampleRate * .45;
    t.equalizer_bands.forEach((b, i) => { const f = n.eq[i]; f.frequency.setTargetAtTime(Math.min(b.frequency_hz, nyq), now, .015); f.Q.setTargetAtTime(b.q, now, .015); f.gain.setTargetAtTime(b.enabled ? b.gain_db : 0, now, .015); });
  });
  A.master.gain.setTargetAtTime(m.muted ? 0 : dbToLin(m.gain_db), now, .015); A.mpan.pan.setTargetAtTime(m.pan, now, .015);
}
function stopSources() { A.sources.forEach(s => { try { s.stop(); } catch { } s.disconnect(); }); A.sources = []; }

/* Uma região vira uma fonte com seu próprio ganho: ganho da região e fades lineares
   (mesma ideia do motor: ganho e fade-in/fade-out em frames, sem automação avançada). */
function startRegion(c, when, pos, t, r) {
  const m = S.media[r.asset_id], a = asset(r.asset_id); if (!m || !a) return;
  const rs = regStart(r), len = regLen(r); if (pos >= rs + len) return;
  const q = Math.max(0, pos - rs), remain = len - q, delay = Math.max(0, rs - pos);
  const f1 = r.fade_in_frames / projSr(), f2 = r.fade_out_frames / projSr();
  const g = c.createGain(), top = dbToLin(r.gain_db), at = when + delay;
  const mult = x => Math.min(f1 ? x / f1 : 1, f2 ? (len - x) / f2 : 1, 1);
  g.gain.setValueAtTime(top * Math.max(0, mult(q)), at);
  if (f1 && q < f1) g.gain.linearRampToValueAtTime(top, at + (f1 - q));
  if (f2 && len - f2 > q) { g.gain.setValueAtTime(top, at + (len - f2 - q)); }
  if (f2) g.gain.linearRampToValueAtTime(0, at + remain);
  const s = c.createBufferSource(); s.buffer = m.buffer; s.connect(g); g.connect(ensureNodes(t).in);
  s.start(at, regSrcStart(r) + q, remain); A.sources.push(s);
}
function startSources(pos) {
  stopSources(); const c = ensureCtx(); applyAudio();
  const when = c.currentTime + .04; A.t0 = when - pos;
  S.project.tracks.forEach(t => t.regions.forEach(r => startRegion(c, when, pos, t, r)));
}
const curPos = () => window.__VM_NATIVE ? S.pos : (S.state === 'playing' ? Math.max(S.pos, A.ctx.currentTime - A.t0) : S.pos);

/* =========================================================================
   Transporte (estados iguais ao PlaybackStateChangedEvent: Stopped/Playing/Paused)
   ========================================================================= */
const ST_TXT = { stopped: 'Parado', playing: 'Tocando', paused: 'Pausado' };
function setState(st) {
  S.state = st; document.body.classList.toggle('playing', st === 'playing');
  const b = $('#bPlay'); b.setAttribute('aria-label', st === 'playing' ? 'Pausar' : 'Tocar'); b.title = st === 'playing' ? 'Pausar (Espaço)' : 'Tocar (Espaço)';
  $('#icPlay').innerHTML = st === 'playing' ? '<path d="M7.5 5h3.2v14H7.5zM13.3 5h3.2v14h-3.2z"/>' : '<path d="M8 5.2v13.6a.9.9 0 0 0 1.38.76l10.5-6.8a.9.9 0 0 0 0-1.52L9.38 4.44A.9.9 0 0 0 8 5.2z"/>';
  $('#clkSt').textContent = ST_TXT[st]; kick();
}
function startPlayback() {
  if (window.__VM_NATIVE) { if (window.vmNativeStartPlayback) window.vmNativeStartPlayback(); return; }
  if (!duration()) { toast('Nenhuma região tem áudio carregado. Importe um WAV, vincule as mídias do projeto ou abra a demonstração.', 'warn'); return; }
  ensureCtx().resume();
  if (S.state === 'playing') { S.pos = curPos(); stopSources(); setState('paused'); return; }
  if (S.pos >= duration() - .01) S.pos = 0;
  startSources(S.pos); setState('playing');
}
function stopPlayback() { if (window.__VM_NATIVE) { if (window.vmNativeStopPlayback) window.vmNativeStopPlayback(); return; } stopSources(); S.pos = 0; setState('stopped'); updateClock(); }
function seek(t) {
  if (window.__VM_NATIVE) { if (window.vmNativeSeek) window.vmNativeSeek(t); return; }
  S.pos = clamp(t, 0, duration() || 0);
  if (S.state === 'playing') startSources(S.pos);
  updateClock();
}
/* Mudanças que o motor só aceita com ele parado (regiões) refazem as fontes aqui. */
function restartIfPlaying() { if (window.__VM_NATIVE) return; if (S.state === 'playing') { S.pos = curPos(); startSources(S.pos); } }
function updateClock() {
  const p = S.state === 'playing' ? curPos() : S.pos, d = duration();
  $('#clkMain').textContent = fmtTime(p); $('#clkTot').textContent = '/ ' + fmtTime(d);
  $('#prog i').style.transform = `scaleX(${d ? clamp(p / d, 0, 1) : 0})`;
  const x = p * S.pps; const ph = $('#ph'); if (ph) ph.style.transform = `translateX(${x}px)`;
  const hp = $('#ribPh'); if (hp) hp.style.transform = `translateX(${d ? p / d * hp.parentElement.clientWidth : 0}px)`;
}
