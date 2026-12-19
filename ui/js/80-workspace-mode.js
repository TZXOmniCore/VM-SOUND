'use strict';

/* VM SOUND 1.6 — presentation mode.
   Both modes operate on the same project and the same controls. Beginner mode
   changes visual density and wording only; it never removes an effect/tool. */
(() => {
  const KEY = 'vmsound.workspace.mode';
  const valid = value => value === 'expert' ? 'expert' : 'beginner';
  let mode = 'beginner';

  try { mode = valid(localStorage.getItem(KEY)); } catch { /* use safe default */ }

  const titleRight = document.querySelector('.title-right');
  if (!titleRight) return;

  const group = document.createElement('div');
  group.className = 'workspace-mode';
  group.setAttribute('role', 'group');
  group.setAttribute('aria-label', 'Modo de interface');
  group.innerHTML = [
    '<span class="workspace-mode-label">Interface</span>',
    '<button type="button" data-workspace-mode="beginner" aria-pressed="false" title="Controles visuais e diretos">Iniciante</button>',
    '<button type="button" data-workspace-mode="expert" aria-pressed="false" title="Parâmetros técnicos detalhados">Expert</button>'
  ].join('');
  titleRight.prepend(group);

  const buttons = [...group.querySelectorAll('[data-workspace-mode]')];

  function apply(next, persist = true) {
    mode = valid(next);
    document.documentElement.dataset.workspaceMode = mode;
    document.body.dataset.workspaceMode = mode;
    buttons.forEach(button => {
      const selected = button.dataset.workspaceMode === mode;
      button.setAttribute('aria-pressed', String(selected));
    });
    if (persist) {
      try { localStorage.setItem(KEY, mode); } catch { /* session still works */ }
    }
    window.dispatchEvent(new CustomEvent('vmsound:workspace-mode-changed', {
      detail: { mode }
    }));
  }

  buttons.forEach(button => button.addEventListener('click', () => apply(button.dataset.workspaceMode)));
  apply(mode, false);
  window.__vmWorkspaceMode = { get mode() { return mode; }, setMode: apply };
})();
