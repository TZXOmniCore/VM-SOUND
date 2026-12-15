'use strict';
/* ==========================================================================
   Arquivo 9 de 10: tela Exportar áudio (WAV estéreo).
   Na prévia a mixagem é feita pelo navegador (OfflineAudioContext) e o arquivo
   é baixado. No app, quem exporta é o WavProjectExporter do motor C++.
   Aplica: ganho e fades das regiões, EQ da faixa, ganho/pan/mudo/solo e a saída
   principal. NÃO aplica o compressor.
   ========================================================================== */
const XF = [['pcm16', 'PCM 16 bits', 2, 16, 1], ['pcm24', 'PCM 24 bits', 3, 24, 1], ['pcm32', 'PCM 32 bits', 4, 32, 1], ['f32', 'Float32', 4, 32, 3]];
const EXPORT_MAX_S = 600;
const X = { fmt: 'pcm24', name: '', busy: false, cancel: false, frac: 0, done: null, err: '' };

function exportPlan() {
  const p = S.project, sr = p.settings.sample_rate, dur = duration(), frames = Math.ceil(dur * sr);
  let loaded = 0, missing = 0;
  p.tracks.forEach(t => t.regions.forEach(r => window.__VM_NATIVE || S.media[r.asset_id] ? loaded++ : missing++));
  return { sr, dur, frames, loaded, missing };
}
function safeName(s) { return (String(s).normalize('NFC').replace(/[^\p{L}\p{N} ._-]/gu, '').replace(/\s+/g, ' ').trim().replace(/^\.+/, '') || 'exportacao'); }

function renderExport() {
  const v = $('#v-export'), p = S.project, pl = exportPlan(), f = XF.find(x => x[0] === X.fmt);
  if (!X.name) X.name = safeName(p.name);
  const bytes = 44 + pl.frames * 2 * f[2], tooLong = !window.__VM_NATIVE && pl.dur > EXPORT_MAX_S;
  const can = pl.loaded > 0 && pl.frames > 0 && !tooLong && !X.busy;
  v.innerHTML = `<div class="vh"><h1>Exportar áudio</h1><p>Mixa o projeto em um arquivo WAV estéreo, com o ganho das regiões, fades, EQ, faixas e saída principal.</p></div>
  <div class="scroll"><div class="xp-grid">
    <section class="fxs" aria-labelledby="xH"><h2 id="xH">Arquivo</h2>
      <div class="pr"><label for="xName">Nome</label><span class="xname"><input class="num wide" id="xName" value="${esc(X.name)}" maxlength="80" ${X.busy ? 'disabled' : ''}><small>.wav</small></span></div>
      <div class="pr"><label for="xFmt">Formato</label><select id="xFmt" class="sel" ${X.busy ? 'disabled' : ''}>${XF.map(x => `<option value="${x[0]}"${x[0] === X.fmt ? ' selected' : ''}>${x[1]}${x[0] === 'pcm24' ? ' (padrão)' : ''}</option>`).join('')}</select></div>
      <div class="pr"><span>Canais</span><span class="v">Estéreo</span></div>
      <div class="pr"><span>Taxa de amostragem</span><span class="v">${nf0.format(pl.sr)} Hz (a do projeto)</span></div>
      <div class="pr"><span>Duração</span><span class="v">${pl.frames ? fmtDur(pl.dur) : '—'}</span></div>
      <div class="pr"><span>Tamanho estimado</span><span class="v">${pl.frames ? (bytes / 1048576 >= 1 ? nf1.format(bytes / 1048576) + ' MB' : nf1.format(bytes / 1024) + ' KB') : '—'}</span></div>
      <div class="xact"><button class="btn pri" id="xGo" ${can ? '' : 'disabled'}>${svg(ICON.export)}Exportar WAV</button><button class="btn" id="xCancel" ${X.busy || window.__VM_NATIVE ? 'disabled' : ''}>Cancelar</button></div>
      <div class="err" id="xErr" role="alert">${esc(X.err || (!p.tracks.length ? '' : pl.loaded ? '' : 'Nenhuma região tem áudio carregado. Abra a demonstração, importe um WAV ou vincule as mídias na tela Mídia.') || (tooLong ? `Esta prévia exporta até ${EXPORT_MAX_S / 60} minutos por arquivo. O projeto tem ${fmtDur(pl.dur)}.` : ''))}</div>
      ${pl.missing && pl.loaded ? `<p class="note warnt">${pl.missing} região(ões) sem áudio carregado ficam em silêncio no arquivo.</p>` : ''}
    </section>
    <section class="fxs" aria-labelledby="xpH"><h2 id="xpH">Progresso</h2>
      <div class="xbar" role="progressbar" aria-valuemin="0" aria-valuemax="100" aria-valuenow="${Math.round(X.frac * 100)}" aria-label="Progresso da exportação"><i id="xBar" style="transform:scaleX(${X.frac})"></i></div>
      <div class="pr"><span>Quadros renderizados</span><span class="v" id="xFr">${nf0.format(Math.round(X.frac * pl.frames))} de ${nf0.format(pl.frames)}</span></div>
      <div class="pr"><span>Andamento</span><span class="v" id="xPct">${nf1.format(X.frac * 100)}%</span></div>
      <div id="xRes">${X.done ? `<div class="pr"><span>Último arquivo</span><span class="v">${esc(X.done.name)}</span></div><div class="pr"><span>Tamanho</span><span class="v">${nf1.format(X.done.size / 1048576)} MB</span></div><div class="pr"><span>Quadros</span><span class="v">${nf0.format(X.done.frames)}</span></div><div class="pr"><span>Pico</span><span class="v">${fmtDb(20 * Math.log10(X.done.peak || 1e-9))} dBFS</span></div>` : '<p class="note">Nenhuma exportação feita nesta sessão.</p>'}</div>
      <p class="note">${window.__VM_NATIVE ? 'A exportação é feita pelo WavProjectExporter em C++, usando a configuração de áudio e os processadores ativos do projeto.' : 'Prévia: a mixagem é feita pelo navegador e o arquivo é baixado. O EQ usa filtros do navegador e o compressor não é aplicado.'}</p>
    </section></div></div>`;
  $('#xCancel').onclick = () => { X.cancel = true; if (X.abort) X.abort(); };
  if (X.busy) return;
  $('#xName').onchange = e => { X.name = safeName(e.target.value); e.target.value = X.name; };
  $('#xFmt').onchange = e => { X.fmt = e.target.value; renderExport(); };
  $('#xGo').onclick = runExport;
}
function xProgress(fr, total) {
  X.frac = total ? fr / total : 0; const b = $('#xBar'); if (!b) return;
  b.style.transform = `scaleX(${X.frac})`; b.parentElement.setAttribute('aria-valuenow', Math.round(X.frac * 100));
  $('#xFr').textContent = `${nf0.format(fr)} de ${nf0.format(total)}`; $('#xPct').textContent = nf1.format(X.frac * 100) + '%';
}
function setBusy(b) { X.busy = b; const g = $('#xGo'), c = $('#xCancel'); if (g) g.disabled = b; if (c) c.disabled = !b; ['xName', 'xFmt'].forEach(i => { const e = $('#' + i); if (e) e.disabled = b; }); }

/* Mesma cadeia da reprodução, mas em OfflineAudioContext. */
function buildOffline(pl) {
  const p = S.project, oc = new OfflineAudioContext(2, pl.frames, pl.sr), m = p.master;
  const mg = oc.createGain(), mp = oc.createStereoPanner(); mg.gain.value = m.muted ? 0 : dbToLin(m.gain_db); mp.pan.value = m.pan; mg.connect(mp); mp.connect(oc.destination);
  const anySolo = p.tracks.some(t => t.solo), nyq = pl.sr * .45;
  p.tracks.forEach(t => {
    const on = !t.muted && (!anySolo || t.solo), g = oc.createGain(), pn = oc.createStereoPanner(); g.gain.value = on ? dbToLin(t.gain_db) : 0; pn.pan.value = t.pan; g.connect(pn); pn.connect(mg);
    const eq = t.equalizer_bands.map(b => { const f = oc.createBiquadFilter(); f.type = 'peaking'; f.frequency.value = Math.min(b.frequency_hz, nyq); f.Q.value = b.q; f.gain.value = b.enabled ? b.gain_db : 0; return f; });
    eq.forEach((f, i) => { if (i) eq[i - 1].connect(f); }); eq[7].connect(g);
    t.regions.forEach(r => {
      const md = S.media[r.asset_id]; if (!md) return;
      const rs = regStart(r) , len = regLen(r), f1 = r.fade_in_frames / pl.sr, f2 = r.fade_out_frames / pl.sr, top = dbToLin(r.gain_db), at = rs;
      const rg = oc.createGain(); rg.gain.setValueAtTime(f1 ? 0 : top, at);
      if (f1) rg.gain.linearRampToValueAtTime(top, at + f1);
      if (f2) { rg.gain.setValueAtTime(top, at + len - f2); rg.gain.linearRampToValueAtTime(0, at + len); }
      const s = oc.createBufferSource(); s.buffer = md.buffer; s.connect(rg); rg.connect(eq[0]); s.start(at, regSrcStart(r), len);
    });
  });
  return oc;
}
function encodeWav(buf, f, onChunk) {
  const [, , bps, bits, code] = f, ch = [buf.getChannelData(0), buf.getChannelData(1)], n = buf.length, ba = 2 * bps, dataLen = n * ba, sr = buf.sampleRate;
  const fact = code === 3, hdr = new DataView(new ArrayBuffer(44 + (fact ? 12 : 0))); let o = 0;
  const w4 = s => { for (let i = 0; i < 4; i++) hdr.setUint8(o++, s.charCodeAt(i)); };
  w4('RIFF'); hdr.setUint32(o, 36 + (fact ? 12 : 0) + dataLen, true); o += 4; w4('WAVE'); w4('fmt '); hdr.setUint32(o, 16, true); o += 4; hdr.setUint16(o, code, true); o += 2; hdr.setUint16(o, 2, true); o += 2;
  hdr.setUint32(o, sr, true); o += 4; hdr.setUint32(o, sr * ba, true); o += 4; hdr.setUint16(o, ba, true); o += 2; hdr.setUint16(o, bits, true); o += 2;
  if (fact) { w4('fact'); hdr.setUint32(o, 4, true); o += 4; hdr.setUint32(o, n, true); o += 4; }
  w4('data'); hdr.setUint32(o, dataLen, true);
  const parts = [hdr.buffer], CH = 65536; let peak = 0;
  for (let s = 0; s < n; s += CH) {
    const m = Math.min(CH, n - s), dv = new DataView(new ArrayBuffer(m * ba)); let q = 0;
    for (let i = 0; i < m; i++) for (let c = 0; c < 2; c++) {
      let x = ch[c][s + i]; if (!(x === x)) x = 0; const ax = Math.abs(x); if (ax > peak) peak = ax;
      if (code === 3) dv.setFloat32(q, x, true);
      else { x = clamp(x, -1, 1);
        if (bits === 16) dv.setInt16(q, Math.round(x < 0 ? x * 32768 : x * 32767), true);
        else if (bits === 24) { const v = Math.round(x < 0 ? x * 8388608 : x * 8388607); dv.setUint8(q, v & 255); dv.setUint8(q + 1, (v >> 8) & 255); dv.setUint8(q + 2, (v >> 16) & 255); }
        else dv.setInt32(q, Math.round(x < 0 ? x * 2147483648 : x * 2147483647), true); }
      q += bps;
    }
    parts.push(dv.buffer);
  }
  return { blob: new Blob(parts, { type: 'audio/wav' }), peak };
}
async function runExport() {
  const pl = exportPlan(), f = XF.find(x => x[0] === X.fmt); X.err = ''; X.cancel = false; X.frac = 0; $('#xErr').textContent = '';
  if (stopPlayback && S.state === 'playing') stopPlayback();
  setBusy(true); xProgress(0, pl.frames);
  try {
    const oc = buildOffline(pl), step = Math.max(1, Math.round(pl.sr / 128) * 128); /* marcas de ~1 s, múltiplo de 128 quadros */
    for (let fr = step; fr < pl.frames; fr += step) oc.suspend(fr / pl.sr).then(() => { if (X.cancel) return; xProgress(fr, pl.frames); return oc.resume(); });
    const out = await Promise.race([oc.startRendering(), new Promise(res => { X.abort = () => res(null); })]);
    if (X.cancel || !out) { X.err = 'Exportação cancelada. Nenhum arquivo foi gerado.'; X.frac = 0; return; }
    xProgress(pl.frames, pl.frames);
    const { blob, peak } = encodeWav(out, f), name = X.name + '.wav', a = document.createElement('a'), url = URL.createObjectURL(blob);
    a.href = url; a.download = name; document.body.appendChild(a); a.click(); a.remove(); setTimeout(() => URL.revokeObjectURL(url), 60000);
    X.done = { name, size: blob.size, frames: out.length, peak }; toast(`Exportado: ${name}`);
  } catch (e) { X.err = 'Não foi possível exportar: ' + (e && e.message ? e.message : e); X.frac = 0; }
  finally { X.busy = false; X.abort = null; renderExport(); }
}
