'use strict';
/* ==========================================================================
   VM SOUND - interface (prévia).  Arquivo 1 de 10: utilidades e ícones.
   Os 10 arquivos de js/ são scripts comuns (não módulos) para a página abrir
   com duplo clique, sem servidor. A ordem de carga está em index.html.
   ========================================================================== */
const $ = (s, r = document) => r.querySelector(s);
const $$ = (s, r = document) => [...r.querySelectorAll(s)];
const clamp = (v, a, b) => Math.min(b, Math.max(a, v));
const reduced = matchMedia('(prefers-reduced-motion: reduce)').matches;
const nf1 = new Intl.NumberFormat('pt-BR', { minimumFractionDigits: 1, maximumFractionDigits: 1 });
const nf0 = new Intl.NumberFormat('pt-BR');
const nf3 = new Intl.NumberFormat('pt-BR', { minimumFractionDigits: 3, maximumFractionDigits: 3 });
const fmtDb = d => (d <= -90 || !isFinite(d)) ? '−∞' : nf1.format(d).replace('-', '−');
const fmtGain = d => d <= -89.95 ? '−∞' : (d > 0 ? '+' : '') + nf1.format(d).replace('-', '−');
const fmtPan = p => { const v = Math.round(Math.abs(p) * 100); return v === 0 ? 'C' : (p < 0 ? 'E' : 'D') + v; };
const pad = (n, l = 2) => String(n).padStart(l, '0');
const fmtTime = s => { s = Math.max(0, s); const m = Math.floor(s / 60), r = s - m * 60; return pad(m) + ':' + pad(Math.floor(r)) + '.' + pad(Math.floor((r % 1) * 1000), 3); };
const fmtDur = s => s >= 60 ? Math.floor(s / 60) + ' min ' + pad(Math.round(s % 60)) + ' s' : nf1.format(s) + ' s';
const dbToLin = d => d <= -89.95 ? 0 : Math.pow(10, d / 20);
const esc = s => String(s).replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
const svg = (d, extra = '') => `<svg class="i" viewBox="0 0 24 24" aria-hidden="true" ${extra}>${d}</svg>`;

const ICON = {
  home: '<path d="M3 7.5A1.5 1.5 0 0 1 4.5 6H9l2 2h8.5A1.5 1.5 0 0 1 21 9.5v8a1.5 1.5 0 0 1-1.5 1.5h-15A1.5 1.5 0 0 1 3 17.5z"/>',
  editor: '<path d="M4 7h8M4 12h13M4 17h6"/><path d="M15.5 4v16"/>',
  mixer: '<path d="M7 4v16M12 4v16M17 4v16"/><circle cx="7" cy="14" r="1.9" fill="#121214"/><circle cx="12" cy="8" r="1.9" fill="#121214"/><circle cx="17" cy="15.5" r="1.9" fill="#121214"/>',
  media: '<path d="M4 12h.01M7 9v6M10 5v14M13 8v8M16 10v4M19.5 12h.01"/>',
  engine: '<path d="M4.5 16a8 8 0 1 1 15 0"/><path d="M12 14.2l3.6-4.6"/><path d="M8 19h8"/>',
  fx: '<path d="M3 15c3 0 3-6 6-6s3 6 6 6 3-6 6-6"/>',
  ai: '<path d="M12 4l1.8 4.7 4.7 1.8-4.7 1.8L12 17l-1.8-4.7L5.5 10.5l4.7-1.8z"/><path d="M18.5 16.5l.7 1.8 1.8.7-1.8.7-.7 1.8-.7-1.8-1.8-.7 1.8-.7z"/>',
  spatial: '<circle cx="12" cy="12" r="2.6"/><circle cx="12" cy="12" r="8" stroke-dasharray="2.2 3"/>',
  master: '<path d="M5 19V10M10 19V5M15 19v-6M20 19V8"/>',
  export: '<path d="M12 4v11M7.5 10.5L12 15l4.5-4.5M5 19h14"/>',
  plus: '<path d="M12 5v14M5 12h14"/>', wav: '<path d="M12 4v11M7.5 9.5L12 5l4.5 4.5M5 19h14"/>',
  open: '<path d="M3 7.5A1.5 1.5 0 0 1 4.5 6H9l2 2h8.5A1.5 1.5 0 0 1 21 9.5V11"/><path d="M3 17.5l2-6.5h17l-2 6.5a1.5 1.5 0 0 1-1.5 1.1H4.5A1.5 1.5 0 0 1 3 17.5z"/>',
  save: '<path d="M5 4.5h11l3.5 3.5v11a.5.5 0 0 1-.5.5H5a.5.5 0 0 1-.5-.5V5a.5.5 0 0 1 .5-.5z"/><path d="M8 4.5v5h7v-5M8 19.5v-6h8v6"/>',
  minus: '<path d="M5 12h14"/>', fit: '<path d="M4 12h5M15 12h5M7 9l-3 3 3 3M17 9l3 3-3 3"/>',
  mixtg: '<path d="M4 5h16M4 19h16"/><path d="M8 9v6M12 9v6M16 9v6"/>'
};
const fmtSec = v => nf1.format(v) + ' s';
const numIn = s => parseFloat(String(s).replace(',', '.'));
