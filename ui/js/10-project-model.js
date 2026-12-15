'use strict';
/* ==========================================================================
   Arquivo 2 de 10: modelo do projeto.
   Espelha vmsound::projects::ProjectDocument e ProjectCodec (esquema 6) da
   main em 12/12/2026: src/projects/project_document.hpp e project_codec.cpp.
   Se o codec mudar no C++, este arquivo precisa mudar junto.
   ========================================================================== */

const HUES = ['#5ba8ff', '#35c9b8', '#a8db5a', '#e07a5f', '#7ad7f0', '#c58bff', '#e8c26a', '#ff8fb1'];

/* Limites. Os do codec valem para abrir e salvar arquivos; os do motor valem para tocar. */
const LIMITS = {
  schema: 6,
  gainMin: -90, gainMax: 12,                  // faixa, região e saída principal
  tempoMin: 20, tempoMax: 400, srMin: 8000, srMax: 384000,
  tracksFile: 512, assetsFile: 10000, regionsPerTrackFile: 10000, regionsFile: 100000,
  maxTimelineFrame: 2 ** 52,
  mixerTracks: 32,                            // stereo_mixer.hpp: maximum_mixer_channels
  engineRegionsPerTrack: 64,                  // audio_timeline_track_processor.hpp: maximum_regions
  eqBands: 8, eqFreqMin: 20, eqFreqMax: 20000, eqGainMax: 24, eqQMin: 0.1, eqQMax: 18,
  compThr: [-60, 0], compRatio: [1, 20], compAtk: [0.1, 100], compRel: [10, 1000], compKnee: [0, 24], compMakeup: [-24, 24],
  docBytes: 64 * 1024 * 1024
};

const S = {
  project: null,           // ProjectDocument (ver newProjectDoc)
  media: {},               // assetId -> áudio carregado nesta prévia (o motor lê do disco)
  hue: {},                 // trackId -> cor
  sel: null, selRegion: null,
  view: 'home', state: 'stopped', pos: 0, pps: 48, userZoom: false,
  mixOpen: true, nextTrack: 1, nextRegion: 1, nextAsset: 1
};

/* ---------- fábricas (valores padrão iguais aos structs do C++) ---------- */
const defaultEq = () => Array.from({ length: LIMITS.eqBands }, () => ({ enabled: false, frequency_hz: 1000, gain_db: 0, q: 0.70710678 }));
const defaultComp = () => ({ enabled: false, threshold_db: -18, ratio: 4, attack_ms: 10, release_ms: 100, knee_db: 6, makeup_gain_db: 0 });
const newTrackDef = (id, name) => ({ id, name, gain_db: 0, pan: 0, muted: false, solo: false, regions: [], equalizer_bands: defaultEq(), compressor: defaultComp() });
const newProjectDoc = (id, name) => ({
  schema_version: LIMITS.schema, id, name,
  settings: { sample_rate: 48000, tempo_bpm: 120 },
  master: { gain_db: 0, pan: 0, muted: false },
  tracks: [], assets: []
});

/* ---------- consultas ---------- */
const track = id => S.project.tracks.find(t => t.id === id);
const asset = id => S.project.assets.find(a => a.id === id);
const regionOf = (tid, rid) => { const t = track(tid); return t && t.regions.find(r => r.id === rid); };
const projSr = () => S.project.settings.sample_rate;
const regStart = r => r.timeline_start_frame / projSr();           // segundos na linha do tempo
const regLen = r => r.length_frames / projSr();
const regEnd = r => regStart(r) + regLen(r);
const regSrcStart = r => { const a = asset(r.asset_id); return a && a.source_sample_rate ? r.source_start_frame / a.source_sample_rate : 0; };
const duration = () => { if (window.__VM_NATIVE) return projectEnd(); let d = 0; S.project.tracks.forEach(t => t.regions.forEach(r => { if (S.media[r.asset_id]) d = Math.max(d, regEnd(r)); })); return d; };
const projectEnd = () => { let d = 0; S.project.tracks.forEach(t => t.regions.forEach(r => { d = Math.max(d, regEnd(r)); })); return d; };

/* ---------- validação (espelha ProjectCodec::validate) ---------- */
const inR = (v, a, b) => Number.isFinite(v) && v >= a && v <= b;
const isInt = v => Number.isInteger(v) && v >= 0;
function validateProject(d) {
  if (d.schema_version !== LIMITS.schema) return 'Este projeto usa uma versão de esquema que o motor não suporta.';
  if (!d.id || d.id.length > 128) return 'O identificador do projeto precisa ter entre 1 e 128 caracteres.';
  if (!d.name || d.name.length > 256) return 'O nome do projeto precisa ter entre 1 e 256 caracteres.';
  if (!(d.settings.sample_rate >= LIMITS.srMin && d.settings.sample_rate <= LIMITS.srMax)) return 'A taxa de amostragem do projeto precisa ficar entre 8.000 e 384.000 Hz.';
  if (!inR(d.settings.tempo_bpm, LIMITS.tempoMin, LIMITS.tempoMax)) return 'O andamento do projeto precisa ficar entre 20 e 400 BPM.';
  if (!inR(d.master.gain_db, LIMITS.gainMin, LIMITS.gainMax)) return 'O ganho da saída principal precisa ficar entre −90 e +12 dB.';
  if (!inR(d.master.pan, -1, 1)) return 'O pan da saída principal precisa ficar entre −1 e +1.';
  if (d.tracks.length > LIMITS.tracksFile) return 'Um projeto não pode ter mais de 512 faixas.';
  if (d.assets.length > LIMITS.assetsFile) return 'Um projeto não pode ter mais de 10.000 mídias.';
  const ids = new Set(), nyq = Math.min(20000, d.settings.sample_rate * 0.45);
  for (const t of d.tracks) {
    if (!t.id || t.id.length > 128) return 'Cada faixa precisa de um identificador de até 128 caracteres.';
    if (!t.name || t.name.length > 128) return 'Cada faixa precisa de um nome de até 128 caracteres.';
    if (ids.has(t.id)) return 'Os identificadores das faixas precisam ser únicos.';
    ids.add(t.id);
    if (!inR(t.gain_db, LIMITS.gainMin, LIMITS.gainMax)) return 'O ganho da faixa precisa ficar entre −90 e +12 dB.';
    if (!inR(t.pan, -1, 1)) return 'O pan da faixa precisa ficar entre −1 e +1.';
    for (const b of t.equalizer_bands) {
      if (!inR(b.frequency_hz, LIMITS.eqFreqMin, LIMITS.eqFreqMax) || !inR(b.gain_db, -LIMITS.eqGainMax, LIMITS.eqGainMax) || !inR(b.q, LIMITS.eqQMin, LIMITS.eqQMax)) return 'Frequência, ganho ou Q do EQ de uma faixa está fora do limite.';
      if (b.enabled && b.frequency_hz > nyq) return 'Uma banda de EQ ativa passa do limite de Nyquist seguro para a taxa deste projeto.';
    }
    const c = t.compressor;
    if (!inR(c.threshold_db, ...LIMITS.compThr) || !inR(c.ratio, ...LIMITS.compRatio) || !inR(c.attack_ms, ...LIMITS.compAtk) || !inR(c.release_ms, ...LIMITS.compRel) || !inR(c.knee_db, ...LIMITS.compKnee) || !inR(c.makeup_gain_db, ...LIMITS.compMakeup)) return 'Limiar, razão, tempos, joelho ou ganho do compressor de uma faixa está fora do limite.';
  }
  const aids = new Map();
  for (const a of d.assets) {
    if (!a.id || a.id.length > 128) return 'Cada mídia precisa de um identificador de até 128 caracteres.';
    if (aids.has(a.id)) return 'Os identificadores das mídias precisam ser únicos.';
    aids.set(a.id, a);
    const p = String(a.relative_path);
    if (!p || p.length > 1024 || /^([a-zA-Z]:|[\\/])/.test(p) || p.split(/[\\/]/).includes('..')) return 'O caminho de cada mídia precisa ser relativo e sem "..".';
    if (a.source_sample_rate > 384000 || a.channels > 64) return 'Os dados de áudio de uma mídia estão fora do limite.';
    if (!Number.isFinite(a.duration_seconds) || a.duration_seconds < 0 || a.duration_seconds > 4294967295) return 'A duração de uma mídia é inválida.';
  }
  const rids = new Set(); let total = 0;
  for (const t of d.tracks) {
    if (t.regions.length > LIMITS.regionsPerTrackFile) return 'Uma faixa não pode ter mais de 10.000 regiões.';
    for (const r of t.regions) {
      if (++total > LIMITS.regionsFile) return 'Um projeto não pode ter mais de 100.000 regiões.';
      if (!r.id || r.id.length > 128 || !r.asset_id || r.asset_id.length > 128) return 'Cada região precisa de identificador e mídia de até 128 caracteres.';
      if (rids.has(r.id)) return 'Os identificadores das regiões precisam ser únicos no projeto inteiro.';
      rids.add(r.id);
      if (!inR(r.gain_db, LIMITS.gainMin, LIMITS.gainMax)) return 'O ganho da região precisa ficar entre −90 e +12 dB.';
      if (r.fade_in_frames > r.length_frames || r.fade_out_frames > r.length_frames - r.fade_in_frames) return 'Os fades da região precisam caber na duração dela, sem se sobrepor.';
      if (r.length_frames === 0 || r.timeline_start_frame > LIMITS.maxTimelineFrame || r.length_frames > LIMITS.maxTimelineFrame - r.timeline_start_frame) return 'O intervalo da região na linha do tempo é inválido.';
      const a = aids.get(r.asset_id);
      if (!a) return 'Uma região aponta para uma mídia que não existe no projeto.';
      if (!a.source_sample_rate || !a.channels || !(a.duration_seconds > 0)) return 'Uma região aponta para uma mídia sem dados de áudio válidos.';
      const avail = a.duration_seconds * a.source_sample_rate, need = r.source_start_frame + r.length_frames * a.source_sample_rate / d.settings.sample_rate;
      if (r.source_start_frame >= avail || need > avail + 1e-6) return 'O trecho da região passa do fim da mídia que ela usa.';
    }
  }
  return null;
}

/* ---------- abrir: aceita esquemas 1 a 6 e completa o que faltar como o motor ---------- */
function decodeProject(text) {
  if (text.length > LIMITS.docBytes) return { err: 'O projeto passa do limite de 64 MiB.' };
  let r; try { r = JSON.parse(text); } catch { return { err: 'O arquivo não é um JSON válido.' }; }
  try {
    if (!r || typeof r !== 'object' || !('schema_version' in r)) return { err: 'Faltam a raiz do projeto ou o campo schema_version.' };
    const v = r.schema_version;
    if (!Number.isInteger(v) || v < 1 || v > LIMITS.schema) return { err: 'Este projeto foi gravado com uma versão de esquema que o motor não suporta.' };
    const d = newProjectDoc(r.project.id, r.project.name);
    d.settings = { sample_rate: r.settings.sample_rate, tempo_bpm: r.settings.tempo_bpm };
    if (v >= 3) d.master = { gain_db: r.master.gain_db, pan: r.master.pan, muted: !!bool(r.master.muted) };
    d.tracks = r.tracks.map(t => {
      const o = newTrackDef(t.id, t.name); o.gain_db = t.gain_db; o.pan = t.pan; o.muted = bool(t.muted); o.solo = bool(t.solo);
      if (v >= 5) {
        if (!Array.isArray(t.eq_bands) || t.eq_bands.length !== LIMITS.eqBands) throw new ParseErr('Faixas do esquema 5 ou maior precisam ter exatamente 8 bandas de EQ.');
        o.equalizer_bands = t.eq_bands.map(b => ({ enabled: bool(b.enabled), frequency_hz: b.frequency_hz, gain_db: b.gain_db, q: b.q }));
      }
      if (v >= 6) {
        if (!t.compressor || typeof t.compressor !== 'object') throw new ParseErr('Faixas do esquema 6 precisam ter os ajustes do compressor.');
        const c = t.compressor; o.compressor = { enabled: bool(c.enabled), threshold_db: c.threshold_db, ratio: c.ratio, attack_ms: c.attack_ms, release_ms: c.release_ms, knee_db: c.knee_db, makeup_gain_db: c.makeup_gain_db };
      }
      (t.regions || []).forEach(g => {
        const reg = { id: g.id, asset_id: g.asset_id, timeline_start_frame: g.timeline_start_frame, source_start_frame: g.source_start_frame, length_frames: g.length_frames, gain_db: 0, fade_in_frames: 0, fade_out_frames: 0 };
        if (v >= 4) { reg.gain_db = g.gain_db; reg.fade_in_frames = g.fade_in_frames; reg.fade_out_frames = g.fade_out_frames; }
        if (![reg.timeline_start_frame, reg.source_start_frame, reg.length_frames, reg.fade_in_frames, reg.fade_out_frames].every(isInt)) throw new ParseErr('Os valores de frames de uma região precisam ser inteiros não negativos.');
        o.regions.push(reg);
      });
      return o;
    });
    d.assets = r.assets.map(a => ({ id: a.id, relative_path: a.relative_path, source_sample_rate: a.source_sample_rate, channels: a.channels, duration_seconds: a.duration_seconds }));
    if (typeof d.id !== 'string' || typeof d.name !== 'string') return { err: 'O arquivo não parece um projeto do VM SOUND.' };
    const e = validateProject(d); return e ? { err: e } : { doc: d, from: v };
  } catch (e) { return { err: e instanceof ParseErr ? e.message : 'O arquivo não parece um projeto do VM SOUND: há campos ausentes ou com tipo errado.' }; }
}
class ParseErr extends Error { }
const bool = v => { if (typeof v !== 'boolean') throw new ParseErr('Um campo que deveria ser verdadeiro ou falso tem outro tipo.'); return v; };

/* ---------- salvar: sempre no esquema atual (6), mesma ordem de campos do codec ---------- */
function encodeProject() {
  const p = S.project;
  return JSON.stringify({
    schema_version: LIMITS.schema, project: { id: p.id, name: p.name },
    settings: { sample_rate: p.settings.sample_rate, tempo_bpm: p.settings.tempo_bpm },
    master: { gain_db: p.master.gain_db, pan: p.master.pan, muted: p.master.muted },
    tracks: p.tracks.map(t => ({
      id: t.id, name: t.name, gain_db: t.gain_db, pan: t.pan, muted: t.muted, solo: t.solo,
      regions: t.regions.map(r => ({ id: r.id, asset_id: r.asset_id, timeline_start_frame: r.timeline_start_frame, source_start_frame: r.source_start_frame, length_frames: r.length_frames, gain_db: r.gain_db, fade_in_frames: r.fade_in_frames, fade_out_frames: r.fade_out_frames })),
      eq_bands: t.equalizer_bands.map(b => ({ enabled: b.enabled, frequency_hz: b.frequency_hz, gain_db: b.gain_db, q: b.q })),
      compressor: { enabled: t.compressor.enabled, threshold_db: t.compressor.threshold_db, ratio: t.compressor.ratio, attack_ms: t.compressor.attack_ms, release_ms: t.compressor.release_ms, knee_db: t.compressor.knee_db, makeup_gain_db: t.compressor.makeup_gain_db }
    })),
    assets: p.assets.map(a => ({ id: a.id, relative_path: a.relative_path, source_sample_rate: a.source_sample_rate, channels: a.channels, duration_seconds: a.duration_seconds }))
  }, null, 2);
}
