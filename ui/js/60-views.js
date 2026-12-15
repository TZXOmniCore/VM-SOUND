'use strict';
/* ==========================================================================
   Arquivo 7 de 10: telas (navegação, projeto, editor, mixer, propriedades,
   mídia, estado do motor).
   ========================================================================== */

/* ---------- navegação ---------- */
const NAV = [['home', 'Projeto', 'home'], ['editor', 'Editor', 'editor'], ['mixer', 'Mixer', 'mixer'], ['media', 'Mídia', 'media'], ['fx', 'Efeitos', 'fx'], ['export', 'Exportar', 'export'], ['engine', 'Motor', 'engine']];
const SOON = [
  ['Separação por IA', 'ai', 'Ainda não existe no motor.'],
  ['Áudio espacial', 'spatial', 'Ainda não existe no motor.'],
  ['Masterização', 'master', 'Ainda não existe no motor.']
];
function buildRail() {
  const r = $('#rail');
  r.innerHTML = '<div class="nav-ind" id="navInd"></div>' + NAV.map(([id, lb, ic]) => `<button class="nav" data-v="${id}" aria-current="false">${svg(ICON[ic])}<span>${lb}</span></button>`).join('') +
    '<div class="rail-sep"></div><div class="soon-t">Em breve</div>' + SOON.map(([lb, ic, why]) => `<button class="soon" aria-disabled="true" aria-label="${lb} (em breve)" title="${lb}: ${why}">${svg(ICON[ic])}</button>`).join('');
  $$('.nav', r).forEach(b => b.onclick = () => goView(b.dataset.v));
  $$('.soon', r).forEach((b, i) => b.onclick = () => toast(`${SOON[i][0]}: ${SOON[i][2]}`));
}
function goView(v) {
  S.view = v; const ed = v === 'editor' || v === 'mixer';
  $$('.view').forEach(x => x.classList.remove('on'));
  const id = ed ? 'v-editor' : v === 'home' ? 'v-home' : v === 'media' ? 'v-media' : v === 'fx' ? 'v-fx' : v === 'export' ? 'v-export' : 'v-engine';
  $('#' + id).dataset.mode = v === 'mixer' ? 'mixer' : 'editor'; $('#' + id).classList.add('on');
  $$('.nav').forEach(b => { const on = b.dataset.v === v; b.setAttribute('aria-current', on ? 'page' : 'false'); if (on) $('#navInd').style.transform = `translateY(${b.offsetTop + 15}px)`; });
  if (v === 'home') drawRibbon(); if (ed) { requestAnimationFrame(() => { fitIfAuto(); renderWave(); }); }
  if (v === 'fx') renderFx(); if (v === 'export') renderExport();
  if (v === 'engine') $$('#v-engine .er').forEach(i => { i.style.animation = 'none'; void i.offsetWidth; i.style.animation = ''; });
  updateClock(); kick();
}

/* ---------- vista: projeto ---------- */
function renderHome() {
  const p = S.project, d = projectEnd(), n = p.tracks.length, nr = p.tracks.reduce((s, t) => s + t.regions.length, 0);
  const cfg = `${nf0.format(p.settings.tempo_bpm)} BPM, ${nf0.format(p.settings.sample_rate / 1000)} kHz`;
  const sum = n ? `${n} ${n === 1 ? 'faixa' : 'faixas'}, ${nr} ${nr === 1 ? 'região' : 'regiões'}${d ? ', ' + fmtDur(d) : ''}, ${cfg}.` : `Projeto vazio, ${cfg}.`;
  $('#v-home').innerHTML = `
  <div class="scroll"><div class="hero">
    <h1>${esc(p.name)}</h1><p class="sum">${sum}</p>
    <div class="acts"><button class="btn pri" id="hGo">${svg(ICON.editor)}Continuar no editor</button>
      <button class="btn" id="hDemo">Abrir a demonstração</button><button class="btn" id="hOpen">${svg(ICON.open)}Abrir projeto</button>
      <button class="btn" id="hNew">${svg(ICON.plus)}Novo projeto vazio</button><button class="btn ghost" id="hSave">${svg(ICON.save)}Salvar projeto</button></div>
    <div class="ribbon" id="ribbon" style="margin-left:-34px;margin-right:-34px"><canvas></canvas><div class="ph" id="ribPh"></div></div>
  </div>
  <div class="home-cols"><div><h2>O que o motor já oferece</h2><ul>
    <li><b>Projeto em JSON, esquema 6</b>, com migração dos esquemas 1 a 5 e salvamento seguro do arquivo.</li>
    <li><b>Até 32 faixas estéreo</b> com ganho, pan, mudo, solo e medidores de pico e RMS, mais a saída principal.</li>
    <li><b>Regiões na linha do tempo</b> (até 64 por faixa) com ganho e fades lineares.</li>
    <li><b>Importação de áudio</b>, saída no Windows (WASAPI) e exportação de WAV sem abrir a placa de som.</li>
    <li class="warn">Tudo isso está integrado, mas ainda sem build do Windows aprovado. <button class="linkbtn" id="hEng">Ver o estado do motor</button></li></ul></div>
    <div><h2>Controles conectados ao motor nativo</h2><ul><li>Faixas, regiões, ganho, pan, mudo e solo são enviados ao projeto C++.</li><li>Transporte, gravação WASAPI, importação de áudio e exportação WAV são executados no motor nativo.</li>
    <li>EQ paramétrico e compressor por faixa são aplicados pelo grafo de áudio C++.</li><li>Projetos e mídias são carregados e salvos pelo serviço nativo.</li>
    <li>Separação por IA, áudio espacial e masterização avançada ainda não estão disponíveis nesta beta.</li></ul></div></div></div>`;
  $('#hGo').onclick = () => goView('editor'); $('#hDemo').onclick = () => loadDemo(true); $('#hOpen').onclick = () => $('#fileJson').click();
  $('#hNew').onclick = newProject; $('#hSave').onclick = saveProject; $('#hEng').onclick = () => goView('engine');
}
function drawRibbon() {
  const r = $('#ribbon'); if (!r) return; const cv = $('canvas', r), w = r.clientWidth, h = r.clientHeight; if (!w) return;
  const ids = Object.values(S.media);
  if (!ids.length) { cv.getContext('2d').clearRect(0, 0, cv.width, cv.height); return; }
  const n = Math.max(...ids.map(m => m.peaks.n)), pk = new Float32Array(n), rms = new Float32Array(n);
  ids.forEach(m => { for (let i = 0; i < m.peaks.n; i++) { pk[i] = Math.min(1, Math.max(pk[i], m.peaks.pk[i])); rms[i] = Math.sqrt(rms[i] * rms[i] + m.peaks.rms[i] * m.peaks.rms[i]); } });
  drawWave(cv, { n, pk, rms }, w, h, '#5ba8ff'); cv.style.width = '100%';
}

/* ---------- vista: editor (linha do tempo + mixer) ---------- */
function renderEditor() {
  $('#v-editor').innerHTML = `
  <div class="tb"><button class="btn" id="bAddTrack">${svg(ICON.plus)}Adicionar faixa</button><button class="btn" id="bImport">${svg(ICON.wav)}Importar áudio</button><span class="sp"></span>
    <div class="grp zoomg"><span class="lbl">Zoom</span><button class="btn ghost" id="zOut" aria-label="Reduzir zoom">${svg(ICON.minus)}</button><span class="zoomv" id="zVal"></span><button class="btn ghost" id="zIn" aria-label="Aumentar zoom">${svg(ICON.plus)}</button><button class="btn ghost" id="zFit" title="Ajustar a duração à janela">${svg(ICON.fit)}Ajustar</button></div>
    <button class="btn" id="btnMixTgl" aria-pressed="true">${svg(ICON.mixtg)}Mixer</button></div>
  <div class="tl" id="tl"><div class="tl-scroll" id="tlScroll"><div class="tl-inner" id="tlInner"></div></div></div>
  <div class="mix" id="mix"><div class="strips" id="strips"></div><div class="master"><div class="strip" id="masterStrip"></div></div></div>`;
  $('#bAddTrack').onclick = () => addTrack(); $('#bImport').onclick = () => { S.importTarget = null; S.linkAsset = null; $('#fileAudio').click(); };
  $('#zIn').onclick = () => zoom(1.25); $('#zOut').onclick = () => zoom(.8); $('#zFit').onclick = () => { S.userZoom = false; fitIfAuto(); };
  $('#btnMixTgl').onclick = () => { S.mixOpen = !S.mixOpen; $('#mix').classList.toggle('closed', !S.mixOpen); $('#btnMixTgl').setAttribute('aria-pressed', String(S.mixOpen)); };
  $('#mix').classList.toggle('closed', !S.mixOpen); $('#btnMixTgl').setAttribute('aria-pressed', String(S.mixOpen));
  buildTimeline(); buildMixer();
}
const MIN_PPS = .02, MAX_VIEW_PX = 1.5e6, MAX_VIEW_S = 86400;   // a prévia mostra até 24 h de linha do tempo
const maxPps = () => { const d = Math.max(projectEnd(), 1); return Math.max(8, 15000 / (d * Math.min(2, window.devicePixelRatio || 1))); };
function fitIfAuto() {
  const sc = $('#tlScroll'); if (!sc || S.userZoom) { renderWave(); return; }
  const d = Math.max(projectEnd(), 8), w = sc.clientWidth - hdrW() - 36;
  if (w > 60) S.pps = clamp(w / d, MIN_PPS, maxPps()); renderWave();
}
function zoom(f) { S.userZoom = true; S.pps = clamp(S.pps * f, MIN_PPS, maxPps()); renderWave(); }
const openWavPicker = id => { S.importTarget = id || null; S.linkAsset = null; $('#fileAudio').click(); };
function buildTimeline() {
  const inner = $('#tlInner'), tracks = S.project.tracks;
  inner.innerHTML = `<div class="tl-top"><div class="tl-corner">Faixas</div><div class="ruler" id="ruler"></div></div><div id="rows"></div><div class="ph" id="ph" style="left:var(--hdr)"><div class="hd"></div></div>`;
  const rows = $('#rows');
  tracks.forEach((t, i) => {
    if (!S.hue[t.id]) S.hue[t.id] = HUES[i % HUES.length];
    const r = document.createElement('div'); r.className = 'row' + (S.sel === t.id ? ' sel' : ''); r.dataset.id = t.id; r.style.setProperty('--c', S.hue[t.id]);
    r.innerHTML = `<div class="th"><div class="th-n"><b title="${esc(t.name)}">${esc(t.name)}</b></div><div class="hm h"><i></i></div><div class="th-b"><button class="ms m" aria-label="Mudo: ${esc(t.name)}" aria-pressed="${t.muted}">M</button><button class="ms s" aria-label="Solo: ${esc(t.name)}" aria-pressed="${t.solo}">S</button><span class="th-db">${fmtGain(t.gain_db)} dB</span></div></div><div class="lane"></div>`;
    $('.ms.m', r).onclick = e => { e.stopPropagation(); setParam(t.id, 'muted', !t.muted); };
    $('.ms.s', r).onclick = e => { e.stopPropagation(); setParam(t.id, 'solo', !t.solo); };
    r.onpointerdown = e => {
      if (e.target.closest('.ms') || e.target.closest('.ruler')) return;
      const rg = e.target.closest('.region'); if (rg) selectRegion(t.id, rg.dataset.rid); else { selectTrack(t.id); }
    };
    r.addEventListener('dragover', e => { e.preventDefault(); r.classList.add('drop'); }); r.addEventListener('dragleave', () => r.classList.remove('drop'));
    r.addEventListener('drop', e => { e.preventDefault(); e.stopPropagation(); r.classList.remove('drop'); $('#dropall').classList.remove('on'); const f = e.dataTransfer.files[0]; if (f) importAudio(f, t.id); });
    rows.appendChild(r);
  });
  if (!tracks.length) { inner.insertAdjacentHTML('beforeend', `<div class="empty-tl"><h2>Nenhuma faixa ainda</h2><p>Importe um arquivo de áudio para criar uma faixa com uma região de áudio, ou adicione uma faixa vazia para ajustar depois.</p><div class="acts"><button class="btn pri" id="eImp">${svg(ICON.wav)}Importar áudio</button><button class="btn" id="eAdd">${svg(ICON.plus)}Adicionar faixa vazia</button><button class="btn ghost" id="eDemo">Abrir a demonstração</button></div></div>`); $('#eImp').onclick = () => openWavPicker(null); $('#eAdd').onclick = () => addTrack(); $('#eDemo').onclick = () => loadDemo(true); }
  const ruler = $('#ruler'); const seekEv = e => { const rc = ruler.getBoundingClientRect(); seek((e.clientX - rc.left) / S.pps); };
  ruler.onpointerdown = e => { ruler.setPointerCapture(e.pointerId); seekEv(e); ruler.onpointermove = seekEv; }; ruler.onpointerup = () => ruler.onpointermove = null;
  renderWave();
}
const dbLbl = v => (v > 0 ? '+' : '') + nf1.format(v).replace('-', '−') + ' dB';
const MIN_REGION_S = .005;
/* Aplica uma mudança numa região e confere com a mesma validação do codec; se não passar, volta atrás. */
function tryRegion(r, patch) {
  const old = {}; Object.keys(patch).forEach(k => { old[k] = r[k]; r[k] = patch[k]; });
  const err = validateProject(S.project); if (err) Object.assign(r, old); return err;
}
function fitFades(n) { n.fade_in_frames = Math.min(n.fade_in_frames, n.length_frames); n.fade_out_frames = Math.min(n.fade_out_frames, n.length_frames - n.fade_in_frames); return n; }
function fillRegion(c, t, r) {
  const a = asset(r.asset_id), m = S.media[r.asset_id], w = Math.max(2, Math.round(regLen(r) * S.pps));
  c.className = 'region' + (m ? '' : window.__VM_NATIVE ? ' native' : ' missing') + (S.selRegion === r.id ? ' sel' : '') + (c.classList.contains('ignite') ? ' ignite' : '') + (c.classList.contains('drag') ? ' drag' : '');
  c.style.left = Math.round(regStart(r) * S.pps) + 'px'; c.style.width = w + 'px';
  const nm = a ? a.relative_path.split('/').pop() : r.asset_id;
  c.title = (m ? `${nm}, de ${fmtTime(regStart(r))} a ${fmtTime(regEnd(r))}` : window.__VM_NATIVE ? `${nm}: áudio carregado pelo motor nativo; forma de onda não exibida nesta beta.` : `${nm}: o arquivo de áudio não está carregado nesta prévia. Use Vincular arquivo na aba Mídia.`) + '. Arraste para mover; arraste as bordas para cortar.';
  c.setAttribute('aria-label', `Região ${nm} na faixa ${t.name}, início ${fmtTime(regStart(r))}, duração ${fmtSec(regLen(r))}. Setas movem a região.`);
  c.innerHTML = `<span class="cn">${esc(nm)}${m && m.kind === 'demo' ? ' (demonstração)' : ''}${r.gain_db ? `<i class="rg">${dbLbl(r.gain_db)}</i>` : ''}</span>` +
    (m ? '<canvas></canvas>' : window.__VM_NATIVE ? '<span class="miss">Áudio no motor • forma de onda indisponível nesta beta</span>' : '<span class="miss">Mídia não carregada</span>') +
    (r.fade_in_frames ? `<span class="fade in" style="width:${r.fade_in_frames / projSr() * S.pps}px"></span>` : '') + (r.fade_out_frames ? `<span class="fade out" style="width:${r.fade_out_frames / projSr() * S.pps}px"></span>` : '') +
    '<span class="rh l" aria-hidden="true"></span><span class="rh r" aria-hidden="true"></span>';
  if (m) { const B = m.peaks.B, i0 = Math.min(m.peaks.n - 1, Math.floor(regSrcStart(r) * m.sr / B)), n = Math.max(1, Math.min(m.peaks.n - i0, Math.ceil(regLen(r) * m.sr / B))); const cv = $('canvas', c), cw = Math.max(2, w - 2); drawWave(cv, { n, pk: m.peaks.pk.subarray(i0, i0 + n), rms: m.peaks.rms.subarray(i0, i0 + n) }, Math.min(cw, 8000), (c.clientHeight || 84) - 2, S.hue[t.id]); cv.style.width = cw + 'px'; }
}
/* Mover e cortar. Só altera o modelo do projeto; o motor exige o transporte parado para mudar regiões,
   então o som é refeito ao soltar o mouse. */
function bindRegion(c, t, r) {
  c.tabIndex = 0; c.setAttribute('role', 'button');
  c.addEventListener('pointerdown', e => {
    if (e.button !== 0) return;
    const h = e.target.closest('.rh'), mode = h ? (h.classList.contains('l') ? 'trimL' : 'trimR') : 'move';
    selectRegion(t.id, r.id); c.setPointerCapture(e.pointerId); c.classList.add('drag');
    const x0 = e.clientX, o = { ...r }, a = asset(r.asset_id), ratio = a && projSr() ? a.source_sample_rate / projSr() : 1, minLen = Math.max(1, Math.round(MIN_REGION_S * projSr()));
    c.onpointermove = ev => {
      const df = Math.round((ev.clientX - x0) / S.pps * projSr()); let n = {};
      if (mode === 'move') n = { timeline_start_frame: clamp(o.timeline_start_frame + df, 0, Math.max(0, MAX_VIEW_S * projSr() - o.length_frames)) };
      else if (mode === 'trimL') {
        const d = clamp(df, Math.max(-o.timeline_start_frame, ratio ? -Math.floor(o.source_start_frame / ratio) : 0), o.length_frames - minLen);
        n = fitFades({ timeline_start_frame: o.timeline_start_frame + d, source_start_frame: Math.max(0, o.source_start_frame + Math.round(d * ratio)), length_frames: o.length_frames - d, fade_in_frames: o.fade_in_frames, fade_out_frames: o.fade_out_frames });
      } else {
        const room = a ? Math.floor((a.duration_seconds * a.source_sample_rate - o.source_start_frame) / ratio + 1e-6) : o.length_frames;
        n = fitFades({ length_frames: clamp(o.length_frames + df, minLen, Math.max(minLen, room)), fade_in_frames: o.fade_in_frames, fade_out_frames: o.fade_out_frames });
      }
      if (!tryRegion(r, n)) fillRegion(c, t, r);
    };
    const end = () => { c.onpointermove = null; c.onpointerup = null; c.onpointercancel = null; c.classList.remove('drag'); fitIfAuto(); renderInspector(); renderHome(); applyAudio(); restartIfPlaying(); };
    c.onpointerup = end; c.onpointercancel = end;
  });
  c.addEventListener('keydown', e => {
    const d = { ArrowLeft: -1, ArrowRight: 1 }[e.key]; if (!d) return; e.preventDefault(); e.stopPropagation();
    const step = Math.round((e.shiftKey ? .1 : .01) * projSr());
    if (!tryRegion(r, { timeline_start_frame: clamp(r.timeline_start_frame + d * step, 0, LIMITS.maxTimelineFrame - r.length_frames) })) { renderWave(); renderInspector(); restartIfPlaying(); const el = $(`.region[data-rid="${CSS.escape(r.id)}"]`); if (el) el.focus(); }
  });
}
function regionEl(t, r) { const c = document.createElement('div'); c.dataset.rid = r.id; bindRegion(c, t, r); c._fill = () => fillRegion(c, t, r); return c; }
function renderWave() {
  const inner = $('#tlInner'); if (!inner || !$('#ruler')) return;
  const d = Math.max(projectEnd(), 8); if (d * S.pps > MAX_VIEW_PX) S.pps = MAX_VIEW_PX / d;
  const W = Math.ceil(d * S.pps) + 60, bpm = S.project.settings.tempo_bpm, beatPx = 60 / bpm * S.pps;
  $('#ruler').style.width = W + 'px'; $('#zVal').textContent = Math.round(S.pps / 48 * 100) + '%';
  const steps = [.25, .5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 1800]; const step = steps.find(s => s * S.pps >= 78) || 3600; let h = '';
  for (let t = 0; t * S.pps < W; t += step) h += `<div class="rt" style="left:${t * S.pps}px">${Math.floor(t / 60)}:${pad(Math.floor(t % 60))}${t % 1 ? ',' + String(Math.round((t % 1) * 100)).padStart(2, '0') : ''}</div>`;
  if (step >= 1) { const mn = step / 4; for (let t = 0; t * S.pps < W; t += mn) if (Math.abs(t % step) > 1e-6) h += `<div class="rt mn" style="left:${t * S.pps}px"></div>`; }
  $('#ruler').innerHTML = h;
  $$('.row', inner).forEach(r => {
    const t = track(r.dataset.id), lane = $('.lane', r); if (!t) return; lane.style.width = W + 'px'; lane.style.setProperty('--beat', beatPx >= 7 ? beatPx + 'px' : '9999px');
    lane.innerHTML = '';
    if (!t.regions.length) lane.innerHTML = '<div class="empty-lane">Sem regiões. Solte um arquivo de áudio aqui ou use Importar áudio no painel.</div>';
    t.regions.forEach(rg => { const el = regionEl(t, rg); lane.appendChild(el); el._fill(); });
  });
  $('#tlInner').style.width = `calc(var(--hdr) + ${W}px)`; updateClock();
}
function ignite() {
  if (reduced || S.view === 'home') return;
  const inner = $('#tlInner'); if (!inner) return;
  $$('.region', inner).forEach(c => c.classList.add('ignite')); const sw = document.createElement('div'); sw.className = 'sweep'; inner.appendChild(sw);
  const W = Math.ceil(projectEnd() * S.pps);
  sw.animate([{ transform: 'translateX(0)', opacity: 0 }, { opacity: 1, offset: .08 }, { transform: `translateX(${W + 90}px)`, opacity: 0 }], { duration: 1600, easing: 'cubic-bezier(.25,.7,.2,1)' }).onfinish = () => { sw.remove(); $$('.region', inner).forEach(c => c.classList.remove('ignite')); };
  const lg = $('.logo'); $$('rect', lg).forEach((r, i) => r.animate([{ transform: 'scaleY(.15)' }, { transform: 'scaleY(1)' }], { duration: 700, delay: 120 + i * 90, easing: 'cubic-bezier(.3,1.4,.4,1)', fill: 'backwards' }));
}

/* ---------- mixer ---------- */
function buildMixer() {
  const st = $('#strips'); st.innerHTML = '';
  if (!S.project.tracks.length) st.innerHTML = '<div class="mix-empty">Sem faixas para mixar. Adicione uma faixa ou importe um arquivo de áudio.</div>';
  S.project.tracks.forEach(t => {
    const s = document.createElement('div'); s.className = 'strip' + (S.sel === t.id ? ' sel' : ''); s.dataset.id = t.id; s.style.setProperty('--c', S.hue[t.id]);
    s.innerHTML = `<div class="sn" title="${esc(t.name)}">${esc(t.name)}</div>`;
    const knob = makeKnob(() => t.pan, v => setParam(t.id, 'pan', v), `Pan de ${t.name}`); s.appendChild(knob);
    s.insertAdjacentHTML('beforeend', `<div class="kv">${fmtPan(t.pan)}</div>`);
    const mid = document.createElement('div'); mid.className = 'smid';
    mid.appendChild(makeFader(() => t.gain_db, v => setParam(t.id, 'gain_db', v), `Ganho de ${t.name}`));
    mid.insertAdjacentHTML('beforeend', '<div class="mt"><div class="mb"><i></i><em></em></div><div class="mb"><i></i><em></em></div></div>'); s.appendChild(mid);
    s.insertAdjacentHTML('beforeend', `<div class="strip-b"><button class="ms m" aria-label="Mudo: ${esc(t.name)}" aria-pressed="${t.muted}">M</button><button class="ms s" aria-label="Solo: ${esc(t.name)}" aria-pressed="${t.solo}">S</button></div><div class="sdb">${fmtGain(t.gain_db)}</div>`);
    $('.ms.m', s).onclick = e => { e.stopPropagation(); setParam(t.id, 'muted', !t.muted); }; $('.ms.s', s).onclick = e => { e.stopPropagation(); setParam(t.id, 'solo', !t.solo); };
    s.onpointerdown = () => selectTrack(t.id); st.appendChild(s);
  });
  const m = S.project.master, ms = $('#masterStrip'); ms.innerHTML = '<div class="sn">Saída principal</div>';
  ms.appendChild(makeKnob(() => S.project.master.pan, v => setMaster('pan', v), 'Pan da saída principal')); ms.insertAdjacentHTML('beforeend', `<div class="kv">${fmtPan(m.pan)}</div>`);
  const mid = document.createElement('div'); mid.className = 'smid'; mid.appendChild(makeFader(() => S.project.master.gain_db, v => setMaster('gain_db', v), 'Ganho da saída principal'));
  mid.insertAdjacentHTML('beforeend', '<div class="mt"><div class="mb"><i></i><em></em></div><div class="mb"><i></i><em></em></div></div>'); ms.appendChild(mid);
  ms.insertAdjacentHTML('beforeend', `<div class="strip-b"><button class="ms m" aria-label="Mudo: saída principal" aria-pressed="${m.muted}">M</button></div><div class="pk">pico <b id="mxPk">−∞</b> dB</div><div class="sdb" id="mxDb">${fmtGain(m.gain_db)}</div>`);
  $('.ms.m', ms).onclick = () => setMaster('muted', !S.project.master.muted);
}

/* ---------- painel de propriedades ---------- */
function field(id, label, value, unit) { return `<div class="pr"><label for="${id}">${label}</label><input class="num" id="${id}" inputmode="decimal" value="${value}"${unit ? ` aria-label="${label} em ${unit}"` : ''}></div>`; }
function renderInspector() {
  const p = S.project, t = S.sel && track(S.sel), rg = t && S.selRegion && regionOf(t.id, S.selRegion);
  const rgAsset = rg && asset(rg.asset_id), m = rgAsset && S.media[rgAsset.id];
  let h = '';
  if (t) {
    const bands = t.equalizer_bands.filter(b => b.enabled).length;
    h += `<div class="ip ip-track" style="--c:${S.hue[t.id]}"><h3><span class="dot"></span>${esc(t.name)}</h3>
    <div class="pr"><label for="inGain">Ganho (dB)</label><input class="num" id="inGain" inputmode="decimal" value="${nf1.format(t.gain_db)}"></div>
    <div class="pr"><label for="inPan">Pan (−1 a +1)</label><input class="num" id="inPan" inputmode="decimal" value="${String(t.pan).replace('.', ',')}"></div>
    <div class="pr"><span>Mudo e solo</span><span class="th-b"><button class="ms m" aria-label="Mudo" aria-pressed="${t.muted}">M</button><button class="ms s" aria-label="Solo" aria-pressed="${t.solo}">S</button></span></div>
    <div class="err" id="inErr" role="alert"></div></div>`;
    if (rg) {
      h += `<div class="ip ip-region"><h3>Região</h3>
      ${field('rgStart', 'Início (s)', nf3.format(regStart(rg)))}${field('rgLen', 'Duração (s)', nf3.format(regLen(rg)))}
      <div class="pr"><span>Início na mídia</span><span class="v">${nf3.format(regSrcStart(rg))} s</span></div>
      ${field('rgGain', 'Ganho (dB)', nf1.format(rg.gain_db))}${field('rgFi', 'Fade-in (s)', nf1.format(rg.fade_in_frames / projSr()))}${field('rgFo', 'Fade-out (s)', nf1.format(rg.fade_out_frames / projSr()))}
      <div class="err" id="rgErr" role="alert"></div><p class="note">Arraste a região para mover e as bordas para cortar. Setas movem a região selecionada (Shift move mais).</p></div>`;
    } else if (t.regions.length) h += '<div class="ip"><h3>Região</h3><p class="note">Clique em uma região na linha do tempo para ver e ajustar ganho e fades.</p></div>';
    h += `<div class="ip"><h3>Efeitos da faixa</h3>
      <div class="pr"><span>EQ paramétrico</span><span class="v">${bands} de ${LIMITS.eqBands} bandas ativas</span></div>
      <div class="pr"><span>Compressor</span><span class="v">${t.compressor.enabled ? 'Ligado' : 'Desligado'}</span></div>
      <div class="pr"><span></span><button class="btn" id="inFx">${svg(ICON.fx)}Abrir Efeitos</button></div>
      <p class="note">${window.__VM_NATIVE ? 'EQ paramétrico de 8 bandas e compressor são processados pelo motor C++ nesta beta.' : 'Na prévia o EQ soa por filtros do navegador. O compressor guarda os valores, mas o som não passa por ele.'}</p></div>`;
    const lbl = rgAsset ? 'Mídia da região' : 'Mídia da faixa', a0 = rgAsset || (t.regions[0] && asset(t.regions[0].asset_id)), m0 = a0 && S.media[a0.id];
    h += `<div class="ip"><h3>${lbl}</h3>${a0 ? `<div class="pr"><span>Arquivo</span><span class="v" title="${esc(a0.relative_path)}">${esc(shortName(a0.relative_path.split('/').pop(), 22))}</span></div><div class="pr"><span>Duração</span><span class="v">${fmtDur(a0.duration_seconds)}</span></div><div class="pr"><span>Canais</span><span class="v">${a0.channels === 1 ? 'Mono' : a0.channels === 2 ? 'Estéreo' : a0.channels + ' canais'}</span></div><div class="pr"><span>Taxa original</span><span class="v">${nf0.format(a0.source_sample_rate)} Hz</span></div>${m0 && m0.kind === 'demo' ? '<p class="note">Áudio de demonstração, gerado no navegador.</p>' : m0 ? '' : '<p class="note">Arquivo ainda não carregado nesta prévia.</p>'}` : '<p class="note">Esta faixa ainda não tem áudio.</p>'}
    <div class="pr"><span></span><button class="btn" id="inImp">${svg(ICON.wav)}${a0 ? 'Trocar áudio' : 'Importar áudio'}</button></div></div>`;
  } else h += '<div class="ip"><h3>Faixa</h3><p class="note">Selecione uma faixa na linha do tempo ou no mixer para ver e ajustar suas propriedades.</p></div>';
  h += `<div class="ip"><h3>Projeto</h3>
    <div class="pr"><span>Nome</span><span class="v" title="${esc(p.name)}">${esc(shortName(p.name, 24))}</span></div>
    ${field('inBpm', 'Andamento (BPM)', String(p.settings.tempo_bpm).replace('.', ','))}
    <div class="pr"><span>Taxa do projeto</span><span class="v">${nf0.format(p.settings.sample_rate)} Hz</span></div>
    <div class="pr"><span>Esquema do arquivo</span><span class="v">versão ${LIMITS.schema}</span></div>
    <div class="pr"><span>Faixas</span><span class="v">${p.tracks.length} de ${LIMITS.mixerTracks}</span></div><div class="err" id="pjErr" role="alert"></div>
    <p class="note">O mixer do motor suporta ${LIMITS.mixerTracks} faixas e cada faixa toca até ${LIMITS.engineRegionsPerTrack} regiões.</p></div>`;
  $('#insp').innerHTML = h;
  if (t) {
    const g = $('#inGain'), pn = $('#inPan'), er = $('#inErr');
    g.onchange = () => { const v = numIn(g.value); if (!inR(v, LIMITS.gainMin, LIMITS.gainMax)) { g.setAttribute('aria-invalid', 'true'); er.textContent = 'O ganho da faixa precisa ficar entre −90 e +12 dB.'; return; } g.removeAttribute('aria-invalid'); er.textContent = ''; setParam(t.id, 'gain_db', v, g); g.value = nf1.format(t.gain_db); };
    pn.onchange = () => { const v = numIn(pn.value); if (!inR(v, -1, 1)) { pn.setAttribute('aria-invalid', 'true'); er.textContent = 'O pan da faixa precisa ficar entre −1 e +1.'; return; } pn.removeAttribute('aria-invalid'); er.textContent = ''; setParam(t.id, 'pan', v, pn); };
    $('#insp .ip-track .ms.m').onclick = () => setParam(t.id, 'muted', !t.muted); $('#insp .ip-track .ms.s').onclick = () => setParam(t.id, 'solo', !t.solo);
    $('#inImp').onclick = () => openWavPicker(t.id); $('#inFx').onclick = () => goView('fx');
    if (rg) wireRegionFields(t, rg);
  }
  const b = $('#inBpm'); b.onchange = () => { const v = numIn(b.value), er = $('#pjErr'); if (!inR(v, LIMITS.tempoMin, LIMITS.tempoMax)) { b.setAttribute('aria-invalid', 'true'); er.textContent = 'O andamento do projeto precisa ficar entre 20 e 400 BPM.'; return; } b.removeAttribute('aria-invalid'); er.textContent = ''; S.project.settings.tempo_bpm = v; $('#clkBpm').textContent = nf0.format(v) + ' BPM'; renderWave(); applyAudio(); };
}
const shortName = (s, n) => s.length > n ? s.slice(0, n - 2) + '…' : s;
function wireRegionFields(t, rg) {
  const g = $('#rgGain'), fi = $('#rgFi'), fo = $('#rgFo'), er = $('#rgErr');
  const bad = (el, msg) => { el.setAttribute('aria-invalid', 'true'); er.textContent = msg; };
  const ok = () => { [g, fi, fo, $('#rgStart'), $('#rgLen')].forEach(e => e.removeAttribute('aria-invalid')); er.textContent = ''; };
  const apply = () => { fitIfAuto(); renderInspector(); renderHome(); applyAudio(); restartIfPlaying(); };
  const st = $('#rgStart'), ln = $('#rgLen');
  st.onchange = () => { const v = numIn(st.value); if (!Number.isFinite(v) || v < 0 || v > MAX_VIEW_S) return bad(st, 'O início precisa ficar entre 0 e 86.400 s (24 h), que é o que esta tela mostra.'); const e = tryRegion(rg, { timeline_start_frame: Math.round(v * projSr()) }); if (e) return bad(st, e); ok(); apply(); };
  ln.onchange = () => { const v = numIn(ln.value); if (!Number.isFinite(v) || v <= 0 || v > MAX_VIEW_S) return bad(ln, 'A duração precisa ficar entre 0 e 86.400 s (24 h), que é o que esta tela mostra.'); const e = tryRegion(rg, fitFades({ length_frames: Math.round(v * projSr()), fade_in_frames: rg.fade_in_frames, fade_out_frames: rg.fade_out_frames })); if (e) return bad(ln, e); ok(); apply(); };
  g.onchange = () => { const v = numIn(g.value); if (!inR(v, LIMITS.gainMin, LIMITS.gainMax)) return bad(g, 'O ganho da região precisa ficar entre −90 e +12 dB.'); ok(); rg.gain_db = v; g.value = nf1.format(v); apply(); };
  const fade = (el, key, other) => () => {
    const v = numIn(el.value); if (!Number.isFinite(v) || v < 0) return bad(el, 'O fade precisa ser um número maior ou igual a zero.');
    const f = Math.round(v * projSr());
    if (f + rg[other] > rg.length_frames) return bad(el, 'Os fades precisam caber na duração da região, sem se sobrepor.');
    ok(); rg[key] = f; el.value = nf1.format(f / projSr()); apply();
  };
  fi.onchange = fade(fi, 'fade_in_frames', 'fade_out_frames'); fo.onchange = fade(fo, 'fade_out_frames', 'fade_in_frames');
}
function selectTrack(id) {
  if (S.sel === id && !S.selRegion) return; S.sel = id; S.selRegion = null; markSel(); renderInspector();
}
function selectRegion(tid, rid) {
  if (S.sel === tid && S.selRegion === rid) return; S.sel = tid; S.selRegion = rid; markSel(); renderInspector();
}
function markSel() {
  $$('.row').forEach(r => r.classList.toggle('sel', r.dataset.id === S.sel)); $$('.strip[data-id]').forEach(s => s.classList.toggle('sel', s.dataset.id === S.sel));
  $$('.region').forEach(r => r.classList.toggle('sel', r.dataset.rid === S.selRegion));
}

/* ---------- mídia ---------- */
function renderMedia() {
  const p = S.project; const rows = p.assets.map(a => {
    const m = S.media[a.id], users = p.tracks.filter(t => t.regions.some(r => r.asset_id === a.id)), hue = users[0] && S.hue[users[0].id];
    const st = window.__VM_NATIVE
      ? `<span class="tag ok">Carregado pelo motor</span>`
      : m ? `<span class="tag ok">${m.kind === 'demo' ? 'Demonstração' : 'Carregado'}</span>`
      : `<span class="tag wait">Falta vincular</span> <button class="btn ghost lnk" data-aid="${esc(a.id)}">Vincular arquivo</button>`;
    return `<tr style="--c:${hue || 'var(--bg4)'}"><td><span class="chip"></span>${esc(a.relative_path)}</td><td>${users.length ? esc(users.map(t => t.name).join(', ')) : 'Nenhuma faixa'}</td><td>${fmtDur(a.duration_seconds)}</td><td>${a.channels === 1 ? 'Mono' : a.channels === 2 ? 'Estéreo' : a.channels + ' canais'}</td><td>${nf0.format(a.source_sample_rate)} Hz</td><td>${st}</td></tr>`;
  });
  $('#v-media').innerHTML = `<div class="vh"><h1>Mídia</h1><p>Importe WAV, AIFF, MP3, AAC, M4A, WMA, FLAC e contêineres compatíveis reconhecidos pelo Windows Media Foundation. A disponibilidade de FLAC e alguns codecs depende dos componentes do Windows instalados.</p></div>
  <div class="dropzone" id="dz">${svg(ICON.wav)}<div><b>Importe um arquivo de áudio</b><br><span>Os arquivos importados são copiados para a pasta de mídia e decodificados pelo motor nativo.</span></div><span style="flex:1"></span><button class="btn pri" id="mImp">Importar áudio</button></div>
  <div class="scroll pad">${rows.length ? `<table class="tbl"><thead><tr><th>Arquivo</th><th>Usado em</th><th>Duração</th><th>Canais</th><th>Taxa</th><th>Situação</th></tr></thead><tbody>${rows.join('')}</tbody></table>` : '<p class="note" style="padding-top:22px">Nenhuma mídia no projeto ainda.</p>'}</div>`;
  $('#mImp').onclick = () => openWavPicker(null);
  $$('#v-media .lnk').forEach(b => b.onclick = () => { S.linkAsset = b.dataset.aid; S.importTarget = null; $('#fileAudio').click(); });
  const dz = $('#dz'); dz.addEventListener('dragover', e => { e.preventDefault(); dz.classList.add('drop'); }); dz.addEventListener('dragleave', () => dz.classList.remove('drop'));
  dz.addEventListener('drop', e => { e.preventDefault(); e.stopPropagation(); dz.classList.remove('drop'); $('#dropall').classList.remove('on'); [...e.dataTransfer.files].forEach(f => importAudio(f, null)); });
}

/* ---------- estado do motor (fonte: docs/STATUS.md, 12/12/2026) ---------- */
/* O STATUS.md atual descreve cada área por estado e limite, sem percentuais.
   Por isso esta tela mostra o estado escrito no documento e não inventa números. */
const ENGINE = [
  ['Mixer', 'dev', 'Núcleo integrado; falta validar e ligar à interface'],
  ['Equalizador paramétrico', 'dev', '8 bandas por faixa, salvo no projeto; faltam automação e tela'],
  ['Compressor estéreo', 'dev', 'Por faixa, salvo no projeto; faltam automação e tela'],
  ['Grafo de áudio', 'dev', 'Até 32 faixas estéreo; sem buses nem sends avançados'],
  ['Reprodução e transporte', 'dev', 'Integrados; ainda sem teste físico de ponta a ponta'],
  ['Importação de áudio', 'dev', 'Decodificação de arquivos de mídia no motor nativo'],
  ['Formatos de áudio', 'dev', 'Matriz de codecs e formatos em expansão'],
  ['Projetos e persistência', 'dev', 'Esquema 6 com migração dos esquemas 1 a 5; falta o fluxo visual completo'],
  ['Linha do tempo e regiões', 'dev', 'Até 64 regiões por faixa; mudanças estruturais exigem o motor parado'],
  ['Ganho e fades de região', 'dev', 'Fades lineares; sem automação avançada'],
  ['Forma de onda', 'dev', 'Análise, cache e geometria prontas; falta o desenho na tela do app'],
  ['Diagnóstico da saída WASAPI', 'dev', 'Falhas e troca de dispositivo classificadas; hardware ainda não validado'],
  ['Exportação de WAV', 'dev', 'Renderizador offline integrado; falta build, teste e tela'],
  ['Gravação', 'todo', 'A captura e o fluxo de gravação ainda não foram entregues'],
  ['Interface do app', 'todo', 'O layout existe, mas ainda não está conectado ao motor'],
  ['Executável do produto', 'todo', 'Ainda não existe o VM SOUND.exe para o usuário final'],
  ['Instalador', 'todo', 'Ainda não existe o VM-SOUND-Setup.exe']
];
function renderEngine() {
  const grp = [['Em desenvolvimento', 'dev', 'Código integrado na main, ainda sem validação completa'], ['Ainda não iniciado', 'todo', 'Nada entregue até agora']]; let k = 0;
  $('#v-engine').innerHTML = `<div class="vh"><h1>Estado do motor</h1><p>Cada área aparece como o STATUS.md do projeto a descreve: o que está no código e o que ainda falta. Código integrado não significa validado.</p></div><div class="scroll"><div class="eng-g">` +
    grp.map(([t, f, sub]) => { const rs = ENGINE.filter(r => r[1] === f); return `<h2>${t}<small>${rs.length} ${rs.length === 1 ? 'área' : 'áreas'}. ${sub}.</small></h2>` + rs.map(r => `<div class="er ${f}" style="--k:${k++}"><div class="nm">${r[0]}<small>${r[2]}</small></div><span class="tag ${f === 'dev' ? 'wait' : ''}">${f === 'dev' ? 'Em desenvolvimento' : 'Não iniciado'}</span></div>`).join(''); }).join('') +
    `</div><p class="src">Fonte: docs/STATUS.md, atualizado em 12/12/2026. A última execução de CI registrada ali (commit ea519d7) terminou com falha no Windows e no Linux, e a causa ainda não foi diagnosticada; por isso não há build aprovado confirmado. Quando o STATUS.md mudar, esta lista precisa mudar junto.</p></div>`;
}
