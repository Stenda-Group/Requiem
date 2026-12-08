// Requiem's launcher: the page. It asks the launcher (src/Bridge.cs) through WebView2's
// messages and draws what comes back, in the player's language (i18n.js). Opened in an
// ordinary browser, it runs on sample data.
'use strict';

const $ = (s, root = document) => root.querySelector(s);
const $$ = (s, root = document) => [...root.querySelectorAll(s)];
const NS = 'http://www.w3.org/2000/svg';
const RED = '#d7141e', WHITE = '#f2f2f2';

/* ================================================================== the bridge */

const host = window.chrome && window.chrome.webview;
const pending = new Map();
let nextId = 1;
const listeners = {};

// An error from the launcher is a code; its message is worded here.
class BridgeError extends Error {
  constructor(code, detail) { super(t('err.' + code)); this.code = code; this.detail = detail; }
}

function call(cmd, args = {}) {
  if (!host) return Sample.answer(cmd, args);
  const id = nextId++;
  return new Promise((resolve, reject) => {
    pending.set(id, { resolve, reject });
    host.postMessage({ id, cmd, args });
  });
}

if (host) {
  host.addEventListener('message', e => {
    const m = e.data;
    if (m.event) { (listeners[m.event] || []).forEach(f => f(m)); return; }
    const p = pending.get(m.id);
    if (!p) return;
    pending.delete(m.id);
    m.ok ? p.resolve(m.result) : p.reject(new BridgeError(m.error, m.detail));
  });
}
function on(event, f) { (listeners[event] = listeners[event] || []).push(f); }

// What a browser sees: one supported game, Requiem one version behind, no HD textures made yet.
const Sample = {
  settings: {},
  language: '',
  made: 0,
  mods: [{ name: 'ExampleMod', file: 'ExampleMod.dll', enabled: true, description: 'Requiem SDK example mod', version: '0.1.0' }],
  state() {
    return { launcher: '0.1.1', found: true, launch: 'steam', folder: 'C:\\Program Files (x86)\\Steam\\steamapps\\common\\Hitman Blood Money',
      store: 'Steam', number: 26089, supported: true, running: false, installed: '0.1.0', textures: this.made,
      language: this.language, systemLanguage: (navigator.language || 'en').slice(0, 2), hd: { busy: false, upscaler: this.made > 0, made: this.made } };
  },
  async progress(task, to = 1) {
    for (let i = 0; i <= 24; i++) {
      listeners.progress?.forEach(f => f({ task, stage: i < 20 ? 'downloading' : 'unpacking', value: to * i / 24 }));
      await new Promise(r => setTimeout(r, 80));
    }
  },
  async answer(cmd, args) {
    await new Promise(r => setTimeout(r, 120));
    switch (cmd) {
      case 'state': return this.state();
      case 'latest': return { version: '0.1.1', date: '2026-12-04T10:00:00Z', page: 'https://github.com/Stenda-Group/Requiem/releases', installable: true, size: 1200000, notes: '## What is new\n\n- **Launcher**: install, update and play from one window.\n- Borderless window fixed after a resolution change.' };
      case 'hdCheck': return { total: 6213, todo: 6213 - this.made, pack: { tag: 'textures-1', size: 2549928685, parts: 2, left: 2549928685 } };
      case 'hdDownload':
        for (let i = 0; i <= 40; i++) {
          const received = Math.round(2549928685 * i / 40);
          listeners.progress?.forEach(f => f({ task: 'hd', stage: i % 20 === 19 ? 'unpacking' : 'downloading', value: 0.97 * i / 40, received, size: 2549928685 }));
          await new Promise(r => setTimeout(r, 80));
        }
        this.made = 6213; return { unpacked: 6213, state: this.state() };
      case 'settings': return this.settings;
      case 'setSetting': this.settings[args.key] = args.value; return true;
      case 'setLanguage': this.language = args.language; return true;
      case 'shownLanguage': return true;
      case 'mods': return this.mods;
      case 'setMod': this.mods.find(m => m.file === args.name).enabled = args.enabled; return this.mods;
      case 'install': await this.progress('install'); return { ...this.state(), installed: '0.1.1' };
      case 'hdGenerate':
        for (let i = 0; i <= 40; i++) {
          const stage = i < 6 ? 'upscaler' : i < 8 ? 'scanning' : 'generating', done = Math.max(0, Math.round(6213 * (i - 8) / 32));
          listeners.progress?.forEach(f => f({ task: 'hd', stage, value: stage === 'generating' ? done / 6213 : i / 8, done, total: 6213, remaining: (40 - i) * 50 }));
          await new Promise(r => setTimeout(r, 80));
        }
        this.made = 6213; return { made: 6213, total: 6213, failed: 0, state: this.state() };
      default: return true;
    }
  },
};

/* ================================================================== the identity, drawn */
// The same geometry as tools/brand.py, cut into parts that can move.

function el(name, attrs = {}, parent) {
  const node = document.createElementNS(NS, name);
  for (const [k, v] of Object.entries(attrs)) node.setAttribute(k, v);
  if (parent) parent.appendChild(node);
  return node;
}

function drawEmblem(svg) {
  const defs = el('defs', {}, svg);
  const red = el('linearGradient', { id: 'rq-red', x1: 0, y1: 0, x2: 1, y2: 1 }, defs);
  el('stop', { offset: 0, 'stop-color': '#f0222c' }, red); el('stop', { offset: 1, 'stop-color': '#a50c14' }, red);
  const white = el('linearGradient', { id: 'rq-white', x1: 0, y1: 0, x2: 0, y2: 1 }, defs);
  el('stop', { offset: 0, 'stop-color': '#ffffff' }, white); el('stop', { offset: 1, 'stop-color': '#d9d9dc' }, white);

  const r = 214, rad = a => a * Math.PI / 180;
  for (const [a0, a1] of [[-80, -10], [10, 80], [100, 170], [190, 260]]) {
    const p = a => [256 + r * Math.cos(rad(a)), 256 + r * Math.sin(rad(a))].map(v => v.toFixed(1)).join(' ');
    el('path', { class: 'ring', d: `M${p(a0)} A${r} ${r} 0 0 1 ${p(a1)}`, fill: 'none', stroke: 'url(#rq-white)', 'stroke-width': 12 }, svg);
  }
  el('rect', { class: 'tick t', x: 250, y: 12, width: 12, height: 62, fill: RED }, svg);
  el('rect', { class: 'tick b', x: 250, y: 438, width: 12, height: 62, fill: WHITE }, svg);
  el('rect', { class: 'tick l', x: 12, y: 250, width: 62, height: 12, fill: WHITE }, svg);
  el('rect', { class: 'tick r', x: 438, y: 250, width: 62, height: 12, fill: WHITE }, svg);
  el('circle', { class: 'inner', cx: 256, cy: 256, r: 188, fill: 'none', stroke: WHITE, 'stroke-width': 2, style: '--o:.28' }, svg);
  [300, 314, 328, 342, 356, 370].forEach((y, i) => {
    const w = i % 2 ? 10 : 18;
    el('rect', { class: 'grad', x: 404 - w, y, width: w, height: 3, fill: WHITE, style: `--o:.45; animation-delay:${0.6 + i * 0.05}s` }, svg);
  });
  const code = el('g', { class: 'barcode' }, svg);
  let x = 152;
  [[14, 5], [4, 4], [8, 6], [3, 4], [10, 5], [5, 0]].forEach(([w, g], i) => {
    el('rect', { x, y: 128, width: w, height: 264, fill: 'url(#rq-white)', style: `animation-delay:${0.55 + i * 0.06}s` }, code);
    x += w + g;
  });
  el('path', { class: 'bowl', d: 'M222 128 H290 A66 66 0 0 1 290 260 H222 V226 H288 A32 32 0 0 0 288 162 H222 Z', fill: 'url(#rq-white)' }, svg);
  const tie = el('g', { class: 'tie' }, svg);
  const turned = el('g', { transform: 'rotate(-24 262 262)' }, tie);
  el('path', { d: 'M244 258 H284 L278 290 H250 Z', fill: '#9e0b12' }, turned);
  el('path', { d: 'M250 292 H278 L300 376 L264 414 L228 376 Z', fill: 'url(#rq-red)' }, turned);
  el('path', { d: 'M264 292 L270 300 L264 400 L258 300 Z', fill: '#000', 'fill-opacity': .16 }, turned);
}

const LETTERS = {
  R: [66, ['M0 0 H36 A27 27 0 0 1 40 53.5 L66 100 H46 L23 56 H18 V100 H0 Z M18 16 V40 H35 A12 12 0 0 0 35 16 Z']],
  E: [56, ['M0 0 H56 V16 H18 V42 H48 V58 H18 V84 H56 V100 H0 Z']],
  Q: [66, ['M22 0 H44 A22 22 0 0 1 66 22 V78 A22 22 0 0 1 44 100 H22 A22 22 0 0 1 0 78 V22 A22 22 0 0 1 22 0 Z M24 16 A6 6 0 0 0 18 22 V78 A6 6 0 0 0 24 84 H42 A6 6 0 0 0 48 78 V22 A6 6 0 0 0 42 16 Z'], ['M38 68 H56 L78 110 H60 Z']],
  U: [66, ['M0 0 H18 V72 A12 12 0 0 0 30 84 H36 A12 12 0 0 0 48 72 V0 H66 V74 A26 26 0 0 1 40 100 H26 A26 26 0 0 1 0 74 Z']],
  I: [18, ['M0 0 H18 V100 H0 Z']],
  M: [84, ['M0 0 H22 L42 56 L62 0 H84 V100 H66 V42 L49 88 H35 L18 42 V100 H0 Z']],
};

function drawWordmark(svg, text = 'REQUIEM', gap = 16) {
  let x = 0;
  [...text].forEach((ch, i) => {
    const [width, paths, red] = LETTERS[ch];
    const g = el('g', { class: 'letter', style: `--i:${i}` }, svg);
    el('path', { d: paths.join(' '), transform: `translate(${x} 0)`, 'fill-rule': 'evenodd', fill: '#f2f2f2' }, g);
    if (red) el('path', { d: red.join(' '), transform: `translate(${x} 0)`, fill: RED }, g);
    x += width + gap;
  });
  const width = x - gap + 12; // the Q's tail goes past its letter
  svg.setAttribute('viewBox', `0 0 ${width} 110`);
  svg.style.aspectRatio = `${width} / 110`;
}

$$('svg.emblem').forEach(drawEmblem);
$$('svg.wordmark').forEach(s => drawWordmark(s));
$$('svg.wordmark.small').forEach(s => s.classList.add('static'));

/* ================================================================== the living background */

const Field = (() => {
  const canvas = $('#field'), ctx = canvas.getContext('2d');
  let w, h, dpr, dust = [], t0 = performance.now(), mouse = { x: .7, y: .3 };
  function size() {
    dpr = Math.min(window.devicePixelRatio || 1, 2);
    w = canvas.width = innerWidth * dpr; h = canvas.height = innerHeight * dpr;
    dust = Array.from({ length: 90 }, () => ({
      x: Math.random() * w, y: Math.random() * h, r: (Math.random() * 1.4 + .3) * dpr,
      v: (Math.random() * .25 + .05) * dpr, a: Math.random() * .5 + .1, red: Math.random() < .12,
    }));
  }
  function frame(now) {
    const time = (now - t0) / 1000;
    ctx.clearRect(0, 0, w, h);
    // the great reticle, slowly turning, off to the right and following the mouse a little
    const cx = w * (.74 + (mouse.x - .5) * .04), cy = h * (.42 + (mouse.y - .5) * .04), R = Math.min(w, h) * .46;
    ctx.save();
    ctx.translate(cx, cy); ctx.rotate(time * .03);
    ctx.strokeStyle = 'rgba(255,255,255,.035)'; ctx.lineWidth = 2 * dpr;
    for (let i = 0; i < 4; i++) { ctx.beginPath(); ctx.arc(0, 0, R, (i * 90 + 10) * Math.PI / 180, (i * 90 + 80) * Math.PI / 180); ctx.stroke(); }
    ctx.strokeStyle = 'rgba(255,255,255,.025)'; ctx.lineWidth = 1 * dpr;
    ctx.beginPath(); ctx.arc(0, 0, R * .82, 0, Math.PI * 2); ctx.stroke();
    for (let i = 0; i < 72; i++) {
      const a = i * 5 * Math.PI / 180, l = i % 6 ? 8 : 18;
      ctx.beginPath(); ctx.moveTo(Math.cos(a) * (R * .82), Math.sin(a) * (R * .82)); ctx.lineTo(Math.cos(a) * (R * .82 - l * dpr), Math.sin(a) * (R * .82 - l * dpr)); ctx.stroke();
    }
    ctx.restore();
    ctx.strokeStyle = 'rgba(215,20,30,.10)'; ctx.lineWidth = 1 * dpr;
    ctx.beginPath(); ctx.moveTo(cx - R * 1.3, cy); ctx.lineTo(cx + R * 1.3, cy); ctx.moveTo(cx, cy - R * 1.3); ctx.lineTo(cx, cy + R * 1.3); ctx.stroke();
    // a scan line going down now and then
    const scan = ((time * .12) % 1.4) * h;
    const grad = ctx.createLinearGradient(0, scan - 120 * dpr, 0, scan);
    grad.addColorStop(0, 'rgba(215,20,30,0)'); grad.addColorStop(1, 'rgba(215,20,30,.05)');
    ctx.fillStyle = grad; ctx.fillRect(0, scan - 120 * dpr, w, 120 * dpr);
    // dust
    for (const p of dust) {
      p.y -= p.v; p.x += Math.sin(time * .6 + p.y * .01) * .15 * dpr;
      if (p.y < -5) { p.y = h + 5; p.x = Math.random() * w; }
      ctx.fillStyle = p.red ? `rgba(240,34,44,${p.a})` : `rgba(255,255,255,${p.a * .5})`;
      ctx.beginPath(); ctx.arc(p.x, p.y, p.r, 0, Math.PI * 2); ctx.fill();
    }
    if (!document.hidden) requestAnimationFrame(frame);
  }
  addEventListener('resize', size);
  document.addEventListener('visibilitychange', () => { if (!document.hidden) requestAnimationFrame(frame); });
  addEventListener('mousemove', e => {
    mouse = { x: e.clientX / innerWidth, y: e.clientY / innerHeight };
    $('#glow').style.setProperty('--gx', e.clientX + 'px');
    $('#glow').style.setProperty('--gy', e.clientY + 'px');
  });
  return { start() { size(); requestAnimationFrame(frame); } };
})();

// cards light up where the mouse is
document.addEventListener('mousemove', e => {
  const card = e.target.closest && e.target.closest('.card');
  if (!card) return;
  const r = card.getBoundingClientRect();
  card.style.setProperty('--mx', (e.clientX - r.left) + 'px');
  card.style.setProperty('--my', (e.clientY - r.top) + 'px');
});

/* ================================================================== intro */

function intro() {
  const box = $('#intro'), emblem = $('#intro-emblem'), word = $('#intro-word');
  return new Promise(resolve => {
    let finished = false;
    const finish = () => {
      if (finished) return;
      finished = true;
      box.classList.add('done');
      document.body.classList.add('ready');
      setTimeout(() => box.remove(), 900);
      resolve();
    };
    requestAnimationFrame(() => emblem.classList.add('play'));
    setTimeout(() => emblem.classList.add('lock'), 1900);
    setTimeout(() => word.classList.add('play'), 1650);
    setTimeout(() => box.classList.add('lined'), 2050);
    setTimeout(finish, 3000);
    box.addEventListener('click', finish);
    addEventListener('keydown', finish, { once: true });
  });
}

/* ================================================================== helpers */

function toast(text, kind = '', action) {
  const n = document.createElement('div');
  n.className = 'toast ' + kind;
  const span = document.createElement('span'); span.textContent = text; n.appendChild(span);
  const close = () => { n.classList.add('out'); setTimeout(() => n.remove(), 400); };
  if (action) {
    const b = document.createElement('button'); b.className = 'link'; b.textContent = action.label;
    b.onclick = () => { action.run(); close(); }; n.appendChild(b);
  }
  $('#toasts').appendChild(n);
  setTimeout(close, action ? 12000 : 5200);
}

function countTo(node, value) {
  const from = Number(node.dataset.value || 0);
  node.dataset.value = value;
  const fmt = v => Math.round(v).toLocaleString(I18n.locale());
  if (from === value) { node.textContent = fmt(value); return; }
  const start = performance.now(), dur = 1100;
  const step = now => {
    const k = Math.min(1, (now - start) / dur), e = 1 - Math.pow(1 - k, 4);
    node.textContent = fmt(from + (value - from) * e);
    if (k < 1) requestAnimationFrame(step);
  };
  requestAnimationFrame(step);
}

function chip(key, kind) { return `<span class="chip ${kind}">${escapeHtml(t(key))}</span>`; }
function escapeHtml(s) { return String(s).replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c])); }

function newer(a, b) {
  const x = String(a).match(/\d+/g) || [], y = String(b).match(/\d+/g) || [];
  for (let i = 0; i < Math.max(x.length, y.length); i++) {
    const p = Number(x[i] || 0), q = Number(y[i] || 0);
    if (p !== q) return p > q;
  }
  return false;
}

/* ================================================================== language */

function drawLanguages() {
  const box = $('#languages');
  box.innerHTML = '';
  for (const code of Object.keys(LANGUAGES)) {
    const b = document.createElement('button');
    b.textContent = code.toUpperCase();
    b.title = LANGUAGES[code];
    b.classList.toggle('on', code === I18n.lang);
    b.onclick = async () => {
      if (code === I18n.lang) return;
      try { await call('setLanguage', { language: code }); } catch (e) { /* the choice still applies now */ }
      I18n.pick(code, code);
      translate();
    };
    box.appendChild(b);
  }
}

// Everything that shows words, drawn again in the language chosen.
function translate() {
  I18n.apply();
  drawLanguages();
  $('#crumb').textContent = t('nav.' + current);
  renderState();
  renderNotes();
  renderHd();
  if (current === 'settings') buildSettings();
  if (current === 'mods') renderMods(mods);
}

/* ================================================================== pages */

const PAGES = ['home', 'settings', 'textures', 'mods', 'news'];
let current = 'home';

function show(page) {
  if (!PAGES.includes(page)) page = 'home';
  current = page;
  $$('.page').forEach(p => p.classList.toggle('on', p.id === 'page-' + page));
  const link = $(`nav a[data-page="${page}"]`);
  $$('nav a').forEach(a => a.classList.toggle('on', a === link));
  $('#nav-mark').style.transform = `translateY(${link.offsetTop}px)`;
  $('#crumb').textContent = t('nav.' + page);
  // replay the entrance of the page's blocks
  const blocks = $$(`#page-${page} > *, #page-${page} .cards > *, #page-${page} .tex-grid > *, #page-${page} .list > *`)
    .filter(n => !n.matches('.cards, .tex-grid, #settings, .list'));
  blocks.forEach((n, i) => { n.classList.remove('reveal'); void n.offsetWidth; n.style.setProperty('--i', i); n.classList.add('reveal'); });
  if (page === 'home') { const w = $('.wordmark.big'); w.classList.remove('play'); void w.getBoundingClientRect(); w.classList.add('play'); }
  if (page === 'settings') loadSettings();
  if (page === 'mods') loadMods();
  if (page === 'textures') loadHd();
}
$$('nav a').forEach((a, i) => a.style.setProperty('--i', i));
addEventListener('hashchange', () => show(location.hash.slice(1)));

/* ================================================================== state */

let state = {}, latest = null, hd = null, busy = false;

async function refresh() {
  try { state = await call('state'); } catch (e) { return; }
  renderState();
  renderHd();
}

function renderState() {
  const s = state, foot = $('#foot-status');
  $('#foot-version').textContent = t('foot.launcher', { v: s.launcher || '' });
  const footText = foot.lastElementChild;
  foot.className = '';
  let status = 'foot.looking';
  const chips = [];
  if (s.found === false) {
    $('#game-build').textContent = t('game.notFound');
    $('#game-folder').textContent = t('game.noLibrary');
    foot.classList.add('bad'); status = 'foot.notFound';
  } else if (s.found) {
    $('#game-build').textContent = s.number ? t('game.build', { store: s.store, number: s.number })
      : s.store ? t('game.storeUnknownBuild', { store: s.store }) : t('game.unknownBuild');
    $('#game-folder').textContent = s.folder;
    // an executable Requiem does not know is not refused: "untested", its hash in launcher.log
    chips.push(s.supported ? chip('chip.supported', 'green') : s.untested ? chip('chip.untested', 'amber') : chip('chip.unsupported', 'red'));
    if (s.running) chips.push(chip('chip.running', 'amber'));
    if (!playable(s)) { foot.classList.add('bad'); status = 'foot.unsupported'; }
    else if (s.running) { foot.classList.add('warn'); status = 'foot.running'; }
    else if (!s.installed) { foot.classList.add('warn'); status = 'foot.notInstalled'; }
    else if (s.untested) { foot.classList.add('warn'); status = 'foot.untested'; }
    else { foot.classList.add('ok'); status = 'foot.ready'; }
  }
  footText.textContent = t(status);
  $('#game-chips').innerHTML = chips.join('');
  $('#game-chips').title = s.hash ? 'SHA-256 ' + s.hash : '';

  $('#rq-version').textContent = s.installed ? t('rq.version', { v: s.installed }) : t('rq.notInstalled');
  countTo($('#stat-textures'), s.textures || 0);

  const play = $('#play');
  play.disabled = busy || !s.found || !playable(s) || !s.installed || s.running;
  // how the game starts: through Steam, else straight from its folder (GOG)
  $('#play-hint').textContent = s.running ? t('home.running') : s.launch === 'direct' ? (s.store || t('home.direct')) : t('home.viaSteam');
  $('#settings-lock').classList.toggle('hidden', !s.running);
  $('#settings').classList.toggle('locked', !!s.running);
  renderRelease();
}

// The known build, or one Requiem does not know yet (GOG's, a retail copy): tried, not refused.
const playable = s => !!(s.supported || s.untested);
// A generation runs in the launcher, whoever started it (this page may have been reloaded).
const hdBusy = () => !!(state.hd && state.hd.busy);
const hdMissing = () => !!(hd && !hd.error && hd.todo > 0);
// The pack to download (GitHub): the only way to get them.
const hdPack = () => (hd && !hd.error && hd.pack) || null;
const bytes = n => {
  const gb = n >= 1e9, v = n / (gb ? 1e9 : 1e6);
  return v.toLocaleString(I18n.locale(), { maximumFractionDigits: gb ? 1 : 0 }) + '\u00a0' + t(gb ? 'unit.gb' : 'unit.mb');
};

function renderRelease() {
  const s = state, primary = $('#primary'), withPack = $('#with-pack'), rq = [];
  if (!latest) { $('#rq-chips').innerHTML = ''; primary.classList.add('hidden'); withPack.classList.add('hidden'); return; }
  if (latest.error) {
    $('#rq-latest').textContent = t('err.' + latest.error);
  } else {
    $('#rq-latest').textContent = t('rq.latest', { v: latest.version });
    if (s.installed && !newer(latest.version, s.installed)) rq.push(chip('chip.upToDate', 'green'));
    if (s.installed && newer(latest.version, s.installed)) rq.push(chip('chip.update', 'amber'));
  }
  $('#rq-chips').innerHTML = rq.join('');
  let label = null, task = null;
  if (s.found && playable(s) && !latest.error && latest.installable) {
    if (!s.installed) { label = t('home.install', { v: latest.version }); task = 'install'; }
    else if (newer(latest.version, s.installed)) { label = t('home.update', { v: latest.version }); task = 'install'; }
  }
  if (!label && s.found && playable(s) && s.installed && hdMissing() && hdPack() && !hdBusy()) { label = t('home.download'); task = 'hd'; }
  primary.dataset.task = task || '';
  primary.classList.toggle('hidden', !label);
  primary.classList.toggle('accent', !!label);
  primary.disabled = busy || hdBusy();
  if (label) primary.textContent = label;
  // installing Requiem goes on with the HD textures, unless the box is unticked
  withPack.classList.toggle('hidden', !(task === 'install' && hdMissing() && hdPack() && !hdBusy()));
  if (hdMissing() && hdPack()) withPack.querySelector('span').textContent = t('home.withDownload', { size: bytes(hdPack().left) });
}

async function loadLatest() {
  try { latest = await call('latest'); } catch (e) { latest = { error: e.code || 'github_unreachable' }; }
  renderRelease();
  renderNotes();
}

function renderNotes() {
  if (!latest || latest.error) {
    $('#news').innerHTML = `<p>${escapeHtml(latest ? t('err.' + latest.error) : t('news.reading'))}</p>`;
    return;
  }
  $('#news-title').textContent = 'Requiem ' + latest.version;
  $('#news-date').textContent = latest.date
    ? t('news.published', { date: new Date(latest.date).toLocaleDateString(I18n.locale(), { day: 'numeric', month: 'long', year: 'numeric' }) }) : '';
  $('#news').innerHTML = markdown(latest.notes || '');
}

// The little of Markdown the release notes use (they are written in English).
function markdown(text) {
  const inline = s => escapeHtml(s)
    .replace(/`([^`]+)`/g, '<code>$1</code>')
    .replace(/\*\*([^*]+)\*\*/g, '<strong>$1</strong>')
    .replace(/\[([^\]]+)\]\([^)]+\)/g, '$1');
  const out = []; let list = false, para = [];
  const flush = () => { if (para.length) out.push(`<p>${inline(para.join(' '))}</p>`); para = []; };
  for (const raw of text.split(/\r?\n/)) {
    const line = raw.trim();
    const item = line.match(/^[-*] (.*)/);
    if (item) { flush(); if (!list) { out.push('<ul>'); list = true; } out.push(`<li>${inline(item[1])}</li>`); continue; }
    if (list) { out.push('</ul>'); list = false; }
    const head = line.match(/^#{1,6} (.*)/);
    if (head) { flush(); out.push(`<h3>${inline(head[1])}</h3>`); continue; }
    if (!line) { flush(); continue; }
    para.push(line);
  }
  flush(); if (list) out.push('</ul>');
  return out.join('');
}

/* ================================================================== progress */

const bars = { install: '#install-progress', hd: '#hd-progress' };
on('progress', m => {
  const box = $(bars[m.task]);
  if (!box) return;
  const stage = t('stage.' + m.stage);
  const fill = (b, text) => {
    b.classList.remove('hidden');
    b.querySelector('.stage').textContent = text;
    b.querySelector('.value').textContent = Math.floor(m.value * 100) + ' %';
    b.querySelector('.fill').style.width = (m.value * 100) + '%';
  };
  fill(box, stage);
  if (m.task === 'hd') {
    if (state.hd && !state.hd.busy) { state.hd.busy = true; renderRelease(); }
    hdRun = m;
    renderHd();
    // the overview follows the textures too, with room for the count
    let line = t('nav.textures') + ' · ' + stage;
    if (m.stage === 'downloading' && m.size) line += ` · ${bytes(m.received)} / ${bytes(m.size)}`;
    fill($('#install-progress'), line);
  }
});
// The last progress of a download, shown in the card.
let hdRun = null;
function hideBars() { setTimeout(() => Object.values(bars).forEach(s => $(s).classList.add('hidden')), 1200); }

/* ================================================================== actions */

// Play: the HD textures offered first when they are missing and a pack is published, unless
// the player said not to ask again.
$('#play').addEventListener('click', async () => {
  const play = $('#play');
  play.classList.remove('fired'); void play.offsetWidth; play.classList.add('fired');
  if (hdMissing() && hdPack() && !hdBusy() && localStorage.getItem('requiem.askHd') !== 'never') {
    const answer = await askHd();
    if (answer === 'cancel') return;
    if (answer === 'yes') { if (!(await makeHd())) return; }
  }
  await startGame();
});

// The question of the textures: 'yes', 'no' (play without) or 'cancel' (closed).
function askHd() {
  const box = $('#ask'), never = $('#ask-never input');
  $('#ask-size').textContent = t('ask.hd.size', { size: bytes(hdPack().left) });
  never.checked = false;
  box.classList.remove('hidden');
  return new Promise(done => {
    const end = answer => {
      box.classList.add('hidden');
      if (answer === 'no' && never.checked) localStorage.setItem('requiem.askHd', 'never');
      box.onclick = $('#ask-yes').onclick = $('#ask-no').onclick = document.onkeydown = null;
      done(answer);
    };
    $('#ask-yes').onclick = () => end('yes');
    $('#ask-no').onclick = () => end('no');
    box.onclick = e => { if (e.target === box) end('cancel'); };
    document.onkeydown = e => { if (e.key === 'Escape') end('cancel'); };
  });
}

async function startGame() {
  const play = $('#play');
  try {
    await call('play');
    toast(t(state.launch === 'direct' ? 'toast.startingDirect' : 'toast.starting'), 'good');
    play.disabled = true;
    setTimeout(refresh, 4000);
  } catch (e) { toast(e.message); }
}

async function installRequiem() {
  busy = true; renderState();
  try {
    state = await call('install');
    toast(t('toast.installed', { v: state.installed }), 'good');
    if (state.restartNeeded) toast(t('toast.launcherUpdated'), 'good', { label: t('toast.restart'), run: () => call('restart') });
    busy = false;
    if ($('#with-pack input').checked && hdMissing()) { hideBars(); renderState(); await makeHd(); return; }
  } catch (e) {
    toast(e.message);
  }
  busy = false;
  hideBars();
  renderState();
}

// The published pack, downloaded and put in place. True when it went to its end.
async function makeHd() {
  if (hdBusy() || !hdPack()) return false;
  let ok = false;
  if (state.hd) state.hd.busy = true;
  renderState(); renderHd();
  try {
    const end = await call('hdDownload');
    state = end.state;
    toast(t('toast.hdDownloaded'), 'good');
    ok = true;
  } catch (e) {
    toast(e.message, e.code === 'cancelled' ? 'good' : '');
    await refresh();
  }
  if (state.hd) state.hd.busy = false;
  hdRun = null;
  hideBars();
  hd = null;
  await loadHd(true);
  renderState();
  return ok;
}

$('#primary').addEventListener('click', () => ($('#primary').dataset.task === 'hd' ? makeHd() : installRequiem()));
$('#pack-go').addEventListener('click', () => makeHd());
$('#hd-cancel').addEventListener('click', () => call('hdCancel'));

$('#choose-folder').addEventListener('click', async () => {
  try { state = await call('pickFolder'); renderState(); } catch (e) { toast(e.message); }
});

document.addEventListener('click', e => {
  const n = e.target.closest('[data-cmd],[data-folder],[data-url]');
  if (!n) return;
  if (n.dataset.cmd) call(n.dataset.cmd);
  if (n.dataset.folder) call('openFolder', { which: n.dataset.folder });
  if (n.dataset.url) call('openUrl', { url: n.dataset.url });
});
$('#news-page').addEventListener('click', () => latest && latest.page && call('openUrl', { url: latest.page }));

// Fallback for runtimes without "app-region: drag": the title bar moves the window by hand.
$('#titlebar .drag').addEventListener('mousedown', e => { if (e.button === 0) call('drag'); });

/* ================================================================== the HD textures */

// What is still to make: the launcher reads the game's archives (a few seconds) and compares
// them with what was made, and with which recipe.
let hdLoading = null;
async function loadHd(force) {
  if (hd && !hd.error && !force) { renderHd(); return; }
  if (!state.found) { renderHd(); return; }
  if (hdLoading) return hdLoading;
  hdLoading = (async () => {
    try { hd = await call('hdCheck'); } catch (e) { hd = { error: e.code || 'unexpected' }; }
    hdLoading = null;
    renderHd();
    renderRelease();
  })();
  return hdLoading;
}

function renderHd() {
  const name = $('#hd-name'), size = $('#hd-size'), get = $('#pack-go'), chips = [];
  const running = hdBusy(), pack = hdPack(), n = v => v.toLocaleString(I18n.locale());
  size.textContent = '';
  if (!state.found) {
    name.textContent = t('game.notFound');
  } else if (running && hdRun && hdRun.stage === 'downloading' && hdRun.size) {
    name.textContent = `${bytes(hdRun.received)} / ${bytes(hdRun.size)}`;
  } else if (!hd) {
    name.textContent = t('tex.scanning');
  } else if (hd.error) {
    name.textContent = t('err.' + hd.error);
  } else if (hd.todo === 0) {
    name.textContent = t('tex.allIn', { total: n(hd.total) });
    chips.push(chip('chip.installed', 'green'));
  } else {
    const made = hd.total - hd.todo;
    name.textContent = made > 0 ? t('tex.missing', { todo: n(hd.todo), total: n(hd.total) }) : t('tex.toGet', { total: n(hd.total) });
    size.textContent = pack ? t('tex.packSize', { size: bytes(pack.left) }) : t('tex.noPack');
    if (made > 0) chips.push(chip('chip.partial', 'amber'));
  }
  get.textContent = t(pack && pack.left < pack.size ? 'tex.resume' : 'tex.download');
  get.classList.toggle('hidden', running || !hdMissing() || !pack);
  get.disabled = busy || !state.found;
  $('#hd-chips').innerHTML = chips.join('');
  $('#hd-cancel').classList.toggle('hidden', !running);
}

/* ================================================================== settings */

const KEYS = {};
for (let i = 1; i <= 12; i++) KEYS['F' + i] = 0x6F + i;
for (let c = 65; c <= 90; c++) KEYS['Key' + String.fromCharCode(c)] = c;
for (let d = 0; d <= 9; d++) { KEYS['Digit' + d] = 0x30 + d; KEYS['Numpad' + d] = 0x60 + d; }
Object.assign(KEYS, {
  Insert: 0x2D, Delete: 0x2E, Home: 0x24, End: 0x23, PageUp: 0x21, PageDown: 0x22, Pause: 0x13, ScrollLock: 0x91,
  Backquote: 0xC0, Tab: 0x09, NumpadMultiply: 0x6A, NumpadAdd: 0x6B, NumpadSubtract: 0x6D, NumpadDecimal: 0x6E, NumpadDivide: 0x6F,
});
function keyName(vk) {
  const code = Object.keys(KEYS).find(k => KEYS[k] === Number(vk));
  if (!code) return '#' + vk;
  return code.replace(/^Key|^Digit/, '').replace(/^Numpad(\d)$/, 'Num $1').replace(/^Numpad/, 'Num ');
}

// [ini key, control, words, default, choices]. Choice labels starting with "@" are words.
const SCHEMA = [
  ['display', [
    ['Display.borderless', 'toggle', 'borderless', '1'],
    ['Display.hor_plus', 'toggle', 'horplus', '1'],
    ['Display.ui_scale', 'segments', 'uiscale', '0.00', [['0.00', '@settings.auto'], ['1.00', '1×'], ['1.50', '1.5×'], ['2.00', '2×']]],
  ]],
  ['graphics', [
    ['Graphics.antialiasing', 'toggle', 'fxaa', '1'],
    ['Graphics.ambient_occlusion', 'toggle', 'ssao', '1'],
    ['Graphics.colour_grading', 'toggle', 'grading', '1'],
    ['Graphics.level_filter_percent', 'range', 'levelfilter', '50', [0, 100, 10, '%']],
    ['Graphics.tone', 'toggle', 'tone', '1'],
    ['Graphics.bloom', 'toggle', 'bloom', '1'],
    ['Graphics.sharpen', 'toggle', 'sharpen', '1'],
    ['Graphics.engine_blur', 'toggle', 'engineblur', '1'],
    ['Graphics.anisotropy', 'segments', 'aniso', '16', [['0', '@settings.off'], ['4', '4×'], ['8', '8×'], ['16', '16×']]],
    ['Graphics.shadow_resolution', 'segments', 'shadows', '1024', [['256', '256'], ['512', '512'], ['1024', '1K'], ['2048', '2K']]],
    ['Graphics.detail_distance_percent', 'range', 'detail', '200', [100, 400, 25, '%']],
  ]],
  ['textures', [
    ['Textures.replace', 'toggle', 'replace', '1'],
    ['Textures.video_budget_mb', 'segments', 'budget', '2048', [['1024', '1 GB'], ['2048', '2 GB'], ['3072', '3 GB'], ['4096', '4 GB']]],
  ]],
  ['sound', [
    ['Sound.spatial', 'toggle', 'spatial', '1'],
    ['Sound.hrtf', 'segments', 'hrtf', 'auto', [['auto', '@settings.auto'], ['on', '@settings.on'], ['off', '@settings.off']]],
  ]],
  ['controller', [
    ['Gamepad.enabled', 'toggle', 'pad', '1'],
    ['Gamepad.look_speed_percent', 'range', 'look', '100', [25, 300, 5, '%']],
    ['Gamepad.invert_y', 'toggle', 'invert', '0'],
  ]],
  ['game', [
    ['Videos.skip', 'video', 'videos', ''],
    ['Game.run_in_background', 'toggle', 'background', '0'],
    ['Game.auto_profile', 'toggle', 'profile', '1'],
    ['Game.unlock_missions', 'toggle', 'unlock', '0'],
    ['Game.free_saves', 'toggle', 'saves', '1'],
    ['Game.unlock_weapons', 'toggle', 'arsenal', '1'],
    ['Game.trespass_hud', 'toggle', 'trespass', '1'],
    ['Game.escort', 'toggle', 'escort', '1'],
    ['Game.suspicion_hud', 'toggle', 'suspicion', '1'],
    ['Game.rating_hud', 'toggle', 'rating', '1'],
    ['Game.objectives_hud', 'toggle', 'objectives', '1'],
  ]],
  ['requiem', [
    ['Overlay.key', 'key', 'menukey', '120'],
    ['Screenshot.key', 'key', 'shotkey', '123'],
    ['Overlay.show_fps', 'toggle', 'fps', '0'],
    ['Overlay.scale', 'segments', 'menuscale', '0.00', [['0.00', '@settings.auto'], ['1.00', '1×'], ['1.25', '1.25×'], ['1.50', '1.5×']]],
    ['Update.check', 'toggle', 'updates', '1'],
  ]],
];

let values = {};

async function save(row, key, value) {
  const before = values[key];
  values[key] = value;
  try {
    await call('setSetting', { key, value });
    row.querySelector('.name').dataset.saved = t('settings.saved');
    row.classList.remove('saved'); void row.offsetWidth; row.classList.add('saved');
    return true;
  } catch (e) {
    values[key] = before;
    toast(e.message);
    return false;
  }
}

function value(key, fallback) { return values[key] !== undefined ? values[key] : fallback; }
function same(a, b) { return Number(a) === Number(b) || a === b; }
function label(text) { return text.startsWith('@') ? t(text.slice(1)) : text; }

function buildSettings() {
  const root = $('#settings');
  root.innerHTML = '';
  const columns = [0, 1].map(() => { const c = document.createElement('div'); c.className = 'column'; root.appendChild(c); return c; });
  const heights = [0, 0];
  SCHEMA.forEach(([title, rows], g) => {
    const group = document.createElement('section'); group.className = 'group reveal';
    group.style.setProperty('--i', g + 1);
    group.innerHTML = `<h3>${escapeHtml(t('group.' + title))}</h3>`;
    for (const [key, type, words, def, extra] of rows) {
      const row = document.createElement('div'); row.className = 'setting';
      const help = t(`set.${words}.help`);
      row.innerHTML = `<div class="what"><div class="name">${escapeHtml(t('set.' + words))}</div>${help ? `<div class="help">${escapeHtml(help)}</div>` : ''}</div>`;
      row.appendChild(control(row, key, type, def, extra));
      group.appendChild(row);
    }
    // the shorter column takes it, counted in rows (a title is worth one)
    const k = heights[0] <= heights[1] ? 0 : 1;
    heights[k] += rows.length + 1;
    columns[k].appendChild(group);
  });
}

function control(row, key, type, def, extra) {
  const v = value(key, def);
  if (type === 'toggle' || type === 'video') {
    const on = type === 'video' ? v === '*' : v !== '0';
    const b = document.createElement('button'); b.className = 'toggle' + (on ? ' on' : '');
    if (type === 'video' && v && v !== '*') b.title = v;
    b.onclick = async () => {
      const now = !b.classList.contains('on');
      if (await save(row, key, type === 'video' ? (now ? '*' : '') : (now ? '1' : '0'))) b.classList.toggle('on', now);
    };
    return b;
  }
  if (type === 'segments') {
    const box = document.createElement('div'); box.className = 'segments';
    const knob = document.createElement('i'); knob.className = 'knob'; box.appendChild(knob);
    const place = () => {
      const on = box.querySelector('button.on');
      knob.style.opacity = on ? 1 : 0;
      if (on) { knob.style.left = on.offsetLeft + 'px'; knob.style.width = on.offsetWidth + 'px'; }
    };
    for (const [val, text] of extra) {
      const b = document.createElement('button'); b.textContent = label(text);
      if (same(v, val)) b.classList.add('on');
      b.onclick = async () => {
        if (await save(row, key, val)) { box.querySelectorAll('button').forEach(x => x.classList.toggle('on', x === b)); place(); }
      };
      box.appendChild(b);
    }
    requestAnimationFrame(place);
    new ResizeObserver(place).observe(box);
    return box;
  }
  if (type === 'range') {
    const [min, max, step, unit] = extra;
    const box = document.createElement('div'); box.className = 'slider';
    const input = document.createElement('input');
    Object.assign(input, { type: 'range', min, max, step, value: Number(v) });
    const out = document.createElement('output');
    const paint = () => { input.style.setProperty('--p', ((input.value - min) / (max - min) * 100) + '%'); out.textContent = input.value + ' ' + unit; };
    input.oninput = paint;
    input.onchange = () => save(row, key, String(input.value));
    paint();
    box.append(input, out);
    return box;
  }
  if (type === 'key') {
    const b = document.createElement('button'); b.className = 'keycap'; b.textContent = keyName(v);
    b.onclick = () => {
      b.classList.add('listening'); b.textContent = t('settings.pressKey');
      const take = async e => {
        e.preventDefault(); e.stopPropagation();
        removeEventListener('keydown', take, true);
        b.classList.remove('listening');
        const vk = KEYS[e.code];
        if (e.code === 'Escape' || !vk) { b.textContent = keyName(value(key, def)); if (!vk && e.code !== 'Escape') toast(t('settings.badKey')); return; }
        b.textContent = keyName(await save(row, key, String(vk)) ? vk : value(key, def));
      };
      addEventListener('keydown', take, true);
    };
    return b;
  }
  return document.createElement('span');
}

async function loadSettings() {
  try { values = await call('settings'); } catch (e) { values = {}; }
  buildSettings();
}

/* ================================================================== mods */

let mods = [];

async function loadMods() {
  try { mods = await call('mods'); } catch (e) { toast(e.message); }
  renderMods(mods);
}

function renderMods(list) {
  mods = list;
  const box = $('#mods-list');
  countTo($('#stat-mods'), list.filter(m => m.enabled).length);
  if (!list.length) { box.innerHTML = `<div class="empty">${escapeHtml(t('mods.empty'))}</div>`; return; }
  box.innerHTML = '';
  list.forEach((m, i) => {
    const row = document.createElement('div');
    row.className = 'mod reveal' + (m.enabled ? '' : ' off');
    row.style.setProperty('--i', i + 1);
    row.innerHTML = `<div class="icon">${escapeHtml(m.name.slice(0, 2).toUpperCase())}</div>
      <div class="what"><div class="name">${escapeHtml(m.name)}</div>
      <div class="help">${escapeHtml(m.description || m.file)}${m.version ? ' · ' + escapeHtml(m.version) : ''}</div></div>`;
    const b = document.createElement('button'); b.className = 'toggle' + (m.enabled ? ' on' : '');
    b.onclick = async () => {
      try { renderMods(await call('setMod', { name: m.file, enabled: !m.enabled })); } catch (e) { toast(e.message); }
    };
    row.appendChild(b);
    box.appendChild(row);
  });
}

/* ================================================================== start */

(async () => {
  Field.start();
  // the language is known with the first state, before the intro ends
  const first = refresh().then(() => {
    I18n.pick(state.language, state.systemLanguage); I18n.apply(); drawLanguages();
    call('shownLanguage', { language: I18n.lang }).catch(() => {}); // the game's HUD speaks it too
  });
  await intro();
  await first;
  show(location.hash.slice(1) || 'home');
  renderState();
  loadLatest();
  loadHd();
  call('mods').then(renderMods).catch(() => {});
  setInterval(refresh, 3000);
})();
