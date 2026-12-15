'use strict';

/* Native adapter for VM SOUND Beta 0.1.0.
   The UI remains in /ui. All transport, import, recording, persistence and
   export commands cross WebView2 and execute in AudioApplication (C++). */

window.__VM_NATIVE = !!(window.chrome && window.chrome.webview);

const VM_NATIVE = {
  nextId: 1,
  pending: new Map(),
  ready: false,
  syncing: false,
  dirty: false,
  syncTimer: 0,
  pollTimer: 0,
  polling: false,
  lastPoll: 0,
  recordButton: null
};

function vmNativeCall(command, args = {}) {
  return new Promise((resolve, reject) => {
    if (!window.chrome || !chrome.webview) {
      reject(new Error('A ponte WebView2 não está disponível.'));
      return;
    }
    const id = VM_NATIVE.nextId++;
    const timeout = window.setTimeout(() => {
      VM_NATIVE.pending.delete(id);
      reject(new Error('O motor nativo não respondeu ao comando: ' + command));
    }, command === 'exportWav' ? 300000 : 60000);
    VM_NATIVE.pending.set(id, { resolve, reject, timeout });
    try {
      chrome.webview.postMessage(JSON.stringify({ id, command, args }));
    } catch (error) {
      window.clearTimeout(timeout);
      VM_NATIVE.pending.delete(id);
      reject(error);
    }
  });
}

function vmNativeHandleMessage(event) {
  const response = event.data;
  if (!response || typeof response !== 'object' || !Number.isInteger(response.id)) return;
  const pending = VM_NATIVE.pending.get(response.id);
  if (!pending) return;
  VM_NATIVE.pending.delete(response.id);
  window.clearTimeout(pending.timeout);
  if (response.ok) pending.resolve(response.data);
  else pending.reject(new Error(response.error || 'O motor nativo informou uma falha.'));
}

function vmNativeSetProject(project, state = null) {
  const decoded = decodeProject(JSON.stringify(project));
  if (decoded.err) throw new Error('O motor devolveu um projeto inválido: ' + decoded.err);
  S.project = decoded.doc;
  S.media = {};
  S.hue = {};
  S.sel = S.project.tracks[0] ? S.project.tracks[0].id : null;
  S.selRegion = null;
  resetCounters();
  S.project.tracks.forEach((track, index) => {
    S.hue[track.id] = HUES[index % HUES.length];
  });
  const sr = S.project.settings.sample_rate;
  S.pos = state && Number.isFinite(state.position_frames)
    ? state.position_frames / sr
    : 0;
  $('#projName').textContent = S.project.name;
  renderHome();
  $('#hDemo')?.setAttribute('hidden', 'hidden');
  renderEditor();
  renderMedia();
  renderInspector();
  fitIfAuto();
  updateClock();
}

function vmNativeProjectState(state) {
  if (state && state.project) vmNativeSetProject(state.project, state);
  $('#hDemo')?.setAttribute('hidden', 'hidden');
  if (state && Number.isFinite(state.position_frames)) {
    S.pos = clamp(state.position_frames / S.project.settings.sample_rate, 0, duration());
  }
  updateClock();
}

function vmNativeScheduleSync() {
  if (!VM_NATIVE.ready) return;
  VM_NATIVE.dirty = true;
  window.clearTimeout(VM_NATIVE.syncTimer);
  VM_NATIVE.syncTimer = window.setTimeout(() => {
    vmNativeFlushSync().catch(error => toast('Não foi possível sincronizar com o motor: ' + error.message, 'err'));
  }, 110);
}

async function vmNativeFlushSync() {
  if (!VM_NATIVE.ready) return;
  window.clearTimeout(VM_NATIVE.syncTimer);
  VM_NATIVE.syncTimer = 0;
  if (VM_NATIVE.syncing) {
    VM_NATIVE.dirty = true;
    while (VM_NATIVE.syncing) {
      await new Promise(resolve => window.setTimeout(resolve, 20));
    }
  }
  if (!VM_NATIVE.dirty) return;
  VM_NATIVE.dirty = false;
  VM_NATIVE.syncing = true;
  try {
    const snapshot = JSON.parse(encodeProject());
    await vmNativeCall('syncSettings', { project: snapshot });
  } finally {
    VM_NATIVE.syncing = false;
  }
  if (VM_NATIVE.dirty) await vmNativeFlushSync();
}

async function vmNativeStartPlayback() {
  try {
    await vmNativeFlushSync();
    if (S.state === 'playing') {
      await vmNativeCall('pause');
      setState('paused');
    } else {
      await vmNativeCall('play');
      setState('playing');
    }
    kick();
  } catch (error) {
    setState('stopped');
    toast(error.message, 'err');
  }
}

async function vmNativeStopPlayback() {
  try {
    await vmNativeCall('stop');
    S.pos = 0;
    setState('stopped');
    updateClock();
  } catch (error) {
    toast(error.message, 'err');
  }
}

async function vmNativeSeek(seconds) {
  const target = clamp(Number(seconds) || 0, 0, duration());
  S.pos = target;
  updateClock();
  try {
    await vmNativeCall('seek', { seconds: target });
  } catch (error) {
    toast(error.message, 'err');
  }
}

function vmNativeUpdateMeters(state) {
  if (!state) return;
  const sr = Number(state.sample_rate) || S.project.settings.sample_rate;
  if (Number.isFinite(state.position_frames)) {
    S.pos = clamp(state.position_frames / sr, 0, duration());
  }
  const now = performance.now();
  const dt = VM_NATIVE.lastPoll ? Math.min(0.25, (now - VM_NATIVE.lastPoll) / 1000) : 0.1;
  VM_NATIVE.lastPoll = now;
  for (const trackState of (state.tracks || [])) {
    const left = ball(trackState.id + 'L', toDb(Number(trackState.peak) || 0), dt);
    const right = ball(trackState.id + 'R', toDb(Number(trackState.peak) || 0), dt);
    paintStrip(trackState.id, left, right);
  }
  const masterPeak = Number(state.master_peak) || 0;
  const masterRms = Number(state.master_rms) || 0;
  paintMaster(
    ball('mL', toDb(masterPeak), dt),
    ball('mR', toDb(masterPeak), dt),
    toDb(masterPeak),
    toDb(masterRms)
  );
  const recording = !!state.recording;
  if (VM_NATIVE.recordButton) {
    VM_NATIVE.recordButton.classList.toggle('recording', recording);
    VM_NATIVE.recordButton.setAttribute('aria-pressed', String(recording));
    VM_NATIVE.recordButton.title = recording ? 'Finalizar gravação' : 'Gravar entrada de áudio';
  }
  const playing = !!state.playing;
  if (playing && S.state !== 'playing') setState('playing');
  if (!playing && S.state === 'playing' && !recording) {
    if (state.position_frames >= state.duration_frames && state.duration_frames > 0) {
      S.pos = duration();
    }
    setState('stopped');
  }
  updateClock();
}

async function vmNativePoll() {
  if (!VM_NATIVE.ready || VM_NATIVE.syncing || VM_NATIVE.polling) return;
  VM_NATIVE.polling = true;
  try {
    const state = await vmNativeCall('getMeters');
    vmNativeUpdateMeters(state);
  } catch (error) {
    if (VM_NATIVE.ready) toast('Falha de comunicação com o motor: ' + error.message, 'err');
  } finally {
    VM_NATIVE.polling = false;
  }
}

async function vmNativeSaveProject() {
  try {
    await vmNativeFlushSync();
    const result = await vmNativeCall('saveProject');
    toast('Projeto salvo em ' + result.path);
  } catch (error) {
    toast('Falha ao salvar: ' + error.message, 'err');
  }
}

async function vmNativeOpenProject() {
  try {
    // Flush and persist the current document before the native open dialog can
    // replace it, so the last fader/EQ/clip edits are not silently discarded.
    await vmNativeFlushSync();
    await vmNativeCall('saveProject');
    const state = await vmNativeCall('openProject');
    if (state && !state.cancelled) {
      vmNativeProjectState(state);
      setState('stopped');
      goView('editor');
      toast('Projeto aberto pelo motor nativo.');
    }
  } catch (error) {
    toast('Falha ao abrir projeto: ' + error.message, 'err');
  }
}

async function vmNativeNewProject() {
  try {
    await vmNativeFlushSync();
    await vmNativeCall('saveProject');
    const state = await vmNativeCall('newProject');
    if (state && !state.cancelled) {
      vmNativeProjectState(state);
      setState('stopped');
      goView('editor');
      toast('Novo projeto criado e salvo.');
    }
  } catch (error) {
    toast('Falha ao criar projeto: ' + error.message, 'err');
  }
}

async function vmNativeImportAudio(trackId = S.sel) {
  try {
    await vmNativeFlushSync();
    const sampleRate = Number(S.project && S.project.settings && S.project.settings.sample_rate);
    const timelineStartFrame = Number.isFinite(S.pos) && Number.isFinite(sampleRate) && sampleRate > 0
      ? Math.max(0, Math.floor(S.pos * sampleRate))
      : 0;
    const state = await vmNativeCall('importAudio', {
      track_id: typeof trackId === 'string' ? trackId : '',
      timeline_start_frame: timelineStartFrame
    });
    if (state && !state.cancelled) {
      vmNativeProjectState(state);
      setState('stopped');
      toast('Áudio importado na faixa selecionada, na posição do cursor.');
    }
  } catch (error) {
    toast('Falha ao importar áudio: ' + error.message, 'err');
  }
}

async function vmNativeExportWav() {
  try {
    await vmNativeFlushSync();
    const format = $('#xFmt') ? $('#xFmt').value : 'pcm24';
    const result = await vmNativeCall('exportWav', { format });
    if (result && result.cancelled) return;
    toast('Exportação WAV concluída: ' + result.path);
  } catch (error) {
    toast('Falha na exportação nativa: ' + error.message, 'err');
  }
}

async function vmNativeToggleRecording() {
  const button = VM_NATIVE.recordButton;
  if (!button) return;
  try {
    if (button.classList.contains('recording')) {
      const state = await vmNativeCall('stopRecording');
      if (state && state.project) vmNativeProjectState(state);
      toast('Gravação finalizada e inserida na linha do tempo.');
    } else {
      await vmNativeFlushSync();
      const result = await vmNativeCall('startRecording', { track_id: S.sel || '' });
      if (result.recording) toast('Gravação iniciada pela entrada WASAPI.');
    }
    await vmNativePoll();
  } catch (error) {
    toast('Falha na gravação: ' + error.message, 'err');
  }
}

function vmNativeInstallRecordButton() {
  if (VM_NATIVE.recordButton || !$('#bPlay')) return;
  const button = document.createElement('button');
  button.type = 'button';
  button.id = 'bRec';
  button.className = 'tbn vm-rec';
  button.setAttribute('aria-label', 'Gravar entrada de áudio');
  button.setAttribute('aria-pressed', 'false');
  button.title = 'Gravar entrada de áudio';
  button.innerHTML = '<svg viewBox="0 0 24 24" aria-hidden="true"><circle cx="12" cy="12" r="5.2"/></svg>';
  $('#bPlay').parentElement.insertBefore(button, $('#bPlay'));
  button.addEventListener('click', vmNativeToggleRecording);
  VM_NATIVE.recordButton = button;
}

function vmNativeCaptureClick(event) {
  const target = event.target && event.target.closest
    ? event.target.closest('#hOpen,#hNew,#hSave,#hDemo,#bImport,#mImp,#eImp,#eDemo,#inImp,#xGo,#bPlay,#bStop,#bStart,.lnk')
    : null;
  if (!target) return;
  event.preventDefault();
  event.stopImmediatePropagation();
  switch (target.id) {
    case 'hOpen': vmNativeOpenProject(); break;
    case 'hNew': vmNativeNewProject(); break;
    case 'hSave': vmNativeSaveProject(); break;
    case 'hDemo': toast('A demonstração de navegador foi desativada na versão conectada ao motor nativo.'); break;
    case 'bImport':
    case 'mImp':
    case 'eImp':
    case 'inImp': vmNativeImportAudio(S.sel || ''); break;
    case 'eDemo': toast('A demonstração de navegador foi desativada nesta versão conectada ao motor nativo.'); break;
    case 'xGo': vmNativeExportWav(); break;
    case 'bPlay': vmNativeStartPlayback(); break;
    case 'bStop': vmNativeStopPlayback(); break;
    case 'bStart': vmNativeSeek(0); break;
    default:
      if (target.classList.contains('lnk')) {
        toast('As mídias do projeto são carregadas pelo motor nativo ao abrir o projeto. Não é necessário vinculá-las novamente.');
      }
  }
}

function vmNativeDisableBrowserDrop(event) {
  if (!event.dataTransfer || !Array.from(event.dataTransfer.types || []).includes('Files')) return;
  event.preventDefault();
  event.stopImmediatePropagation();
  if (event.type === 'drop') {
    toast('Para importar com segurança, use Importar WAV. A seleção abre o diálogo nativo do Windows.');
  }
}

function vmNativeInitialize() {
  if (!window.chrome || !chrome.webview) {
    toast('WebView2 não detectado. Abra esta interface pelo executável VM SOUND Beta.', 'err');
    return;
  }
  chrome.webview.addEventListener('message', vmNativeHandleMessage);
  document.addEventListener('click', vmNativeCaptureClick, true);
  window.addEventListener('dragenter', vmNativeDisableBrowserDrop, true);
  window.addEventListener('dragover', vmNativeDisableBrowserDrop, true);
  window.addEventListener('drop', vmNativeDisableBrowserDrop, true);

  const titleStatus = $('.title-center .pill');
  if (titleStatus) {
    titleStatus.textContent = 'Motor C++ conectado';
    titleStatus.title = 'Transporte e processamento executados pelo motor nativo WASAPI.';
  }
  $('#outTxt').textContent = 'Motor de áudio C++ • WASAPI';
  $('#hDemo')?.setAttribute('hidden', 'hidden');

  vmNativeInstallRecordButton();

  vmNativeCall('getProject').then(state => {
    vmNativeProjectState(state);
    VM_NATIVE.ready = true;
    VM_NATIVE.pollTimer = window.setInterval(vmNativePoll, 120);
    vmNativePoll();
    toast('VM SOUND Beta 0.1.0 conectado ao motor de áudio nativo.');
  }).catch(error => {
    toast('Não foi possível carregar o projeto nativo: ' + error.message, 'err');
  });
}

window.vmNativeScheduleSync = vmNativeScheduleSync;
window.vmNativeStartPlayback = vmNativeStartPlayback;
window.vmNativeStopPlayback = vmNativeStopPlayback;
window.vmNativeSeek = vmNativeSeek;

vmNativeInitialize();
