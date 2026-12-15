'use strict';
/* ==========================================================================
   Arquivo 10 de 10: ações de projeto (demonstração, novo, abrir, salvar,
   importar WAV), eventos globais e início.
   ========================================================================== */

function refreshAll(opts = {}) {
  stopPlayback(); stopSources(); S.userZoom = false; S.sel = S.project.tracks[0] ? S.project.tracks[0].id : null; S.selRegion = null;
  S.project.tracks.forEach((t, i) => { if (!S.hue[t.id]) S.hue[t.id] = HUES[i % HUES.length]; });
  $('#projName').textContent = S.project.name; $('#clkBpm').textContent = nf0.format(S.project.settings.tempo_bpm) + ' BPM'; $('#clkSr').textContent = nf0.format(S.project.settings.sample_rate / 1000) + ' kHz';
  renderHome(); renderEditor(); renderMedia(); renderInspector(); if (S.view === 'home') drawRibbon(); else fitIfAuto(); updateClock();
  applyAudio();
  if (opts.ignite) requestAnimationFrame(() => requestAnimationFrame(ignite));
}
function resetCounters() {
  const n = (arr, p) => arr.reduce((m, x) => { const k = /^(?:[a-z]+)-(\d+)$/.exec(x.id); return k ? Math.max(m, +k[1]) : m; }, 0) + 1;
  S.nextTrack = n(S.project.tracks); S.nextAsset = n(S.project.assets);
  S.nextRegion = n(S.project.tracks.flatMap(t => t.regions));
}
function uniqueId(prefix, exists) { let id; do { id = prefix + '-' + (prefix === 'track' ? S.nextTrack++ : prefix === 'asset' ? S.nextAsset++ : S.nextRegion++); } while (exists(id)); return id; }
const regionDef = (aid, start, src, len, extra = {}) => ({ id: uniqueId('region', i => S.project.tracks.some(t => t.regions.some(r => r.id === i))), asset_id: aid, timeline_start_frame: start, source_start_frame: src, length_frames: len, gain_db: 0, fade_in_frames: 0, fade_out_frames: 0, ...extra });

function loadDemo(show) {
  const { sr: rate, T } = synthDemo(), defs = [['drums', 'Bateria', -2, 0], ['bass', 'Baixo', -4, -.15], ['chords', 'Acordes', -8, 0], ['lead', 'Melodia', -7, .2]];
  S.project = newProjectDoc('demo-vmsound', 'Demonstração VM SOUND'); S.media = {}; S.hue = {}; S.nextTrack = S.nextAsset = S.nextRegion = 1;
  defs.forEach(([k, nm, g, pan], i) => {
    const tid = 'track-' + (i + 1), aid = 'asset-' + (i + 1), file = k + '.wav', m = makeMedia(file, T[k][0], T[k][1], rate, 'demo');
    const t = newTrackDef(tid, nm); t.gain_db = g; t.pan = pan; S.project.tracks.push(t); S.hue[tid] = HUES[i]; S.media[aid] = m;
    S.project.assets.push({ id: aid, relative_path: 'media/' + file, source_sample_rate: rate, channels: 2, duration_seconds: m.duration });
  });
  const full = rate * 16, tr = S.project.tracks;
  /* Quatro faixas, cinco regiões: o baixo tem uma pausa de 2 s, os acordes têm fades e a melodia entra no compasso 3. */
  tr[0].regions.push(regionDef('asset-1', 0, 0, full));
  tr[1].regions.push(regionDef('asset-2', 0, 0, rate * 8), regionDef('asset-2', rate * 10, rate * 10, rate * 6));
  tr[2].regions.push(regionDef('asset-3', 0, 0, full, { fade_in_frames: Math.round(rate * .75), fade_out_frames: Math.round(rate * 1.5) }));
  tr[3].regions.push(regionDef('asset-4', rate * 4, rate * 4, rate * 12, { gain_db: -1.5 }));
  const err = validateProject(S.project); if (err) console.warn('Demonstração inválida:', err);
  refreshAll({ ignite: true }); if (show) { goView('editor'); toast('Demonstração aberta: quatro faixas e cinco regiões, com áudio gerado no navegador.'); }
}
function newProject() {
  S.project = newProjectDoc('proj-' + Date.now().toString(36), 'Projeto sem título'); S.media = {}; S.hue = {}; S.nextTrack = S.nextAsset = S.nextRegion = 1;
  refreshAll(); goView('editor');
}
function addTrack(name) {
  if (S.project.tracks.length >= LIMITS.mixerTracks) { toast('O mixer do motor suporta 32 faixas. Remova uma antes de adicionar outra.', 'warn'); return null; }
  const id = uniqueId('track', i => !!track(i)), t = newTrackDef(id, name || 'Faixa ' + (S.project.tracks.length + 1));
  S.project.tracks.push(t); S.hue[id] = HUES[(S.project.tracks.length - 1) % HUES.length]; S.sel = id; S.selRegion = null; afterTracksChanged(); return t;
}
function afterTracksChanged() { renderHome(); buildTimeline(); buildMixer(); renderMedia(); renderInspector(); applyAudio(); updateClock(); }

/* ---------- salvar e abrir ---------- */
function saveProject() {
  const err = validateProject(S.project); if (err) { toast('Não foi possível salvar: ' + err, 'err'); return; }
  const blob = new Blob([encodeProject()], { type: 'application/json' }), a = document.createElement('a');
  a.href = URL.createObjectURL(blob); a.download = (S.project.name.replace(/[^\p{L}\p{N} ._-]/gu, '').trim() || 'projeto') + '.json'; document.body.appendChild(a); a.click(); a.remove(); setTimeout(() => URL.revokeObjectURL(a.href), 1000);
  toast(`Projeto salvo no formato do motor (esquema versão ${LIMITS.schema}). As mídias ficam fora do arquivo.`);
}
async function openProject(file) {
  if (file.size > LIMITS.docBytes) { toast('Esse arquivo passa do limite de 64 MiB de um projeto do VM SOUND.', 'err'); return; }
  const r = decodeProject(await file.text()); if (r.err) { toast(r.err, 'err'); return; }
  S.project = r.doc; S.media = {}; S.hue = {}; resetCounters(); refreshAll(); goView('editor');
  const missing = r.doc.assets.length;
  toast(`Projeto “${r.doc.name}” aberto${r.from < LIMITS.schema ? ` (esquema ${r.from}, será salvo como esquema ${LIMITS.schema})` : ''}. ${missing ? 'Vincule os arquivos de áudio na aba Mídia para ouvir as regiões.' : ''}`.trim());
  if (r.doc.tracks.length > LIMITS.mixerTracks) toast(`O projeto tem ${r.doc.tracks.length} faixas. O mixer do motor suporta ${LIMITS.mixerTracks}.`, 'warn');
  const big = r.doc.tracks.find(t => t.regions.length > LIMITS.engineRegionsPerTrack);
  if (big) toast(`A faixa “${big.name}” tem mais de ${LIMITS.engineRegionsPerTrack} regiões. O motor toca no máximo ${LIMITS.engineRegionsPerTrack} por faixa.`, 'warn');
}

/* ---------- importação de WAV (aceita o mesmo que o decodificador do motor) ---------- */
function wavInfo(ab) {
  const v = new DataView(ab); if (ab.byteLength < 44) return { err: 'O arquivo é pequeno demais para ser um WAV.' };
  const tag = o => String.fromCharCode(v.getUint8(o), v.getUint8(o + 1), v.getUint8(o + 2), v.getUint8(o + 3));
  if (tag(0) !== 'RIFF' || tag(8) !== 'WAVE') return { err: 'Esse arquivo não é um WAV (RIFF/WAVE).' };
  let o = 12, fmt = null; while (o + 8 <= ab.byteLength) { const id = tag(o), sz = v.getUint32(o + 4, true); if (id === 'fmt ' && o + 8 + 16 <= ab.byteLength) { fmt = { tag: v.getUint16(o + 8, true), ch: v.getUint16(o + 10, true), sr: v.getUint32(o + 12, true), bits: v.getUint16(o + 22, true) }; if (fmt.tag === 0xFFFE && sz >= 26) fmt.tag = v.getUint16(o + 8 + 24, true); break; } o += 8 + sz + (sz & 1); }
  if (!fmt) return { err: 'O WAV não tem o bloco de formato (fmt).' };
  const okPcm = fmt.tag === 1 && [8, 16, 24, 32].includes(fmt.bits), okFlt = fmt.tag === 3 && fmt.bits === 32;
  if (!okPcm && !okFlt) return { err: 'Esse WAV usa um formato que o motor não lê. Use PCM de 8, 16, 24 ou 32 bits, ou Float32.' };
  if (fmt.ch > 2) return { err: 'O motor toca clipes mono ou estéreo. Este arquivo tem ' + fmt.ch + ' canais.' };
  return { fmt };
}
async function importAudio(file, targetId) {
  const link = S.linkAsset; S.linkAsset = null;
  if (/\.aiff?$/i.test(file.name)) { toast('O motor lê AIFF, mas esta prévia ainda não abre esse formato. Use um WAV aqui.', 'err'); return; }
  if (!/\.wav$/i.test(file.name)) { toast(`“${file.name}” não é um WAV. Esta prévia abre WAV.`, 'err'); return; }
  if (file.size > 512 * 1024 * 1024) { toast('Esse WAV passa do limite de 512 MB por arquivo.', 'err'); return; }
  try {
    const ab = await file.arrayBuffer(), info = wavInfo(ab); if (info.err) { toast(info.err, 'err'); return; }
    const c = ensureCtx(), dec = await c.decodeAudioData(ab.slice(0)); const L = dec.getChannelData(0), R = dec.numberOfChannels > 1 ? dec.getChannelData(1) : L;
    const media = makeMedia(file.name, L, R, dec.sampleRate, 'import', info.fmt.ch, info.fmt.sr);
    if (link) return linkMedia(link, media, info.fmt, file.name);
    let t = targetId && track(targetId); if (!t) t = addTrack(file.name.replace(/\.wav$/i, '').slice(0, 60)); if (!t) return;
    const old = t.regions.map(r => r.asset_id); t.regions = [];
    const aid = uniqueId('asset', i => !!asset(i));
    S.project.assets.push({ id: aid, relative_path: 'media/' + file.name.replace(/[\\/:*?"<>|]/g, '_'), source_sample_rate: info.fmt.sr, channels: info.fmt.ch, duration_seconds: media.duration });
    S.media[aid] = media; t.regions.push(regionDef(aid, 0, 0, Math.floor(media.duration * projSr() + 1e-9)));
    old.forEach(id => { if (!S.project.tracks.some(x => x.regions.some(r => r.asset_id === id))) { S.project.assets = S.project.assets.filter(a => a.id !== id); delete S.media[id]; } });
    S.sel = t.id; S.selRegion = t.regions[0].id; renderHome(); buildTimeline(); buildMixer(); renderMedia(); renderInspector(); fitIfAuto(); applyAudio(); restartIfPlaying();
    toast(`“${file.name}” importado em ${t.name}.`); if (!reduced && S.view === 'editor') requestAnimationFrame(ignite);
  } catch (e) { toast('Não consegui decodificar esse WAV. O arquivo pode estar corrompido.', 'err'); }
}
/* Vincular: o arquivo precisa bater com o registro da mídia no projeto (taxa, canais, duração),
   como o carregador de mídia do motor confere. */
function linkMedia(aid, media, fmt, fname) {
  const a = asset(aid); if (!a) return;
  if (fmt.sr !== a.source_sample_rate || fmt.ch !== a.channels) { toast(`“${fname}” não bate com o projeto: o projeto espera ${nf0.format(a.source_sample_rate)} Hz e ${a.channels} ${a.channels === 1 ? 'canal' : 'canais'}, o arquivo tem ${nf0.format(fmt.sr)} Hz e ${fmt.ch} ${fmt.ch === 1 ? 'canal' : 'canais'}.`, 'err'); return; }
  if (Math.abs(media.duration - a.duration_seconds) > 0.01) { toast(`“${fname}” tem ${nf1.format(media.duration)} s, mas o projeto espera ${nf1.format(a.duration_seconds)} s para essa mídia.`, 'err'); return; }
  S.media[aid] = media; renderHome(); renderWave(); renderMedia(); renderInspector(); if (S.view === 'home') drawRibbon(); applyAudio(); restartIfPlaying();
  toast(`“${fname}” vinculado a ${a.relative_path}.`);
}

/* =========================================================================
   Eventos globais
   ========================================================================= */
function wire() {
  $('#bPlay').onclick = startPlayback; $('#bStop').onclick = stopPlayback; $('#bStart').onclick = () => seek(0);
  $('#btnInsp').onclick = () => { const off = $('#app').classList.toggle('insp-off'); $('#btnInsp').setAttribute('aria-pressed', String(!off)); setTimeout(() => { fitIfAuto(); drawRibbon(); }, 50); };
  $('#fileJson').onchange = e => { const f = e.target.files[0]; if (f) openProject(f); e.target.value = ''; };
  $('#fileWav').onchange = e => { const f = e.target.files[0]; if (f) importAudio(f, S.importTarget || null); e.target.value = ''; S.importTarget = null; };
  document.addEventListener('keydown', e => {
    const tg = e.target; if (tg.matches('input,textarea,select') || e.ctrlKey || e.metaKey || e.altKey) return;
    if (e.code === 'Space' && !tg.closest('button')) { e.preventDefault(); startPlayback(); }
    else if (e.key === 'Home' && !tg.closest('[role=slider]')) { e.preventDefault(); seek(0); }
  });
  let dc = 0; addEventListener('dragenter', e => { if ([...(e.dataTransfer?.types || [])].includes('Files')) { dc++; $('#dropall').classList.add('on'); } });
  addEventListener('dragleave', () => { dc = Math.max(0, dc - 1); if (!dc) $('#dropall').classList.remove('on'); });
  addEventListener('dragover', e => e.preventDefault());
  addEventListener('drop', e => { e.preventDefault(); dc = 0; $('#dropall').classList.remove('on'); [...e.dataTransfer.files].forEach(f => /\.json$/i.test(f.name) ? openProject(f) : importAudio(f, null)); });
  addEventListener('wheel', e => { if (e.ctrlKey && e.target.closest && e.target.closest('#tlScroll')) { e.preventDefault(); zoom(e.deltaY < 0 ? 1.12 : .89); } }, { passive: false });
  new ResizeObserver(() => { if (S.view === 'editor' || S.view === 'mixer') fitIfAuto(); if (S.view === 'home') drawRibbon(); const a = $('.nav[aria-current=page]'); if (a) $('#navInd').style.transform = `translateY(${a.offsetTop + 15}px)`; }).observe($('#main'));
}

/* =========================================================================
   Início
   ========================================================================= */
buildRail(); wire();
renderEngine();
if (window.__VM_NATIVE) {
  // Do not synthesize preview audio inside the desktop app. The native bridge
  // replaces this transient empty document with AudioApplication's project.
  S.project = newProjectDoc('native-bootstrap', 'Conectando ao motor nativo');
  S.media = {};
  S.hue = {};
  refreshAll();
  $('#outTxt').textContent = 'Conectando ao motor C++ • WASAPI';
  goView('editor');
  setState('stopped');
} else {
  $('#outTxt').innerHTML = 'Saída do navegador<br>(prévia)';
  loadDemo(false);
  goView('editor');
  setState('stopped');
}
window.__vm = { S, play: startPlayback, stop: stopPlayback, seek, go: goView, validateProject, decodeProject, encodeProject };
