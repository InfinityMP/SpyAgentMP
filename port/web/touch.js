'use strict';
/**
 * On-screen touch controls for the browser build.
 *
 * Shown on touch devices (or with ?touch=1, hidden with ?touch=0). The page
 * owns every gesture and hands the game one state per frame through
 * port_touch.c (portTouchSet / portTouchLook / portTouchState), which merges it
 * into player 1's pad like a controller - so it also works in online matches.
 *
 * Layout (modelled on the usual mobile-shooter conventions):
 *   left   floating Move stick (appears under the thumb; drag far up = auto-run),
 *          Aim above it (hold; slide the finger out across the screen to move the
 *          crosshair, lift to stop), weapon switch above that
 *   right  the fire stick: push it to look (speed by how far), tap it to fire
 *          once, hold it still to keep firing (and push while holding to turn
 *          while shooting); drag anywhere else = direct look, a quick tap
 *          there = Use (doors, switches); Reload, Use and Crouch around it;
 *          while Aim is held, L / R peek toggles above the fire stick (lean
 *          left / right: C-left / C-right in aim mode, as on the N64; one tap
 *          leans, another stands straight, the other side switches; letting
 *          go of Aim ends the lean)
 *   top    pause (the watch), settings, fullscreen
 * Front-end menus get an analog stick for the folder crosshair (fixed, on the
 * left), A / B and Start; the watch and the MP menu get a D-pad and A / B; taps on
 * a menu itself still work (input_pc.c puts the cursor under the finger).
 * Cutscenes and death get A and pause.
 */
(() => {
  const ST = { STAGE: 1, LIVE: 2, WATCH: 4, MPMENU: 8, AIM: 16, CROUCH: 32, DEAD: 64 };
  const BTN = { A: 0x8000, B: 0x4000, Z: 0x2000, START: 0x1000, UP: 0x0800, DOWN: 0x0400, LEFT: 0x0200, RIGHT: 0x0100, R: 0x0010,
                 CLEFT: 0x0002, CRIGHT: 0x0001 };
  /* bit i = port_touch.c sTouchActNames[i] */
  const ACT = { reload: 1 << 0, use: 1 << 1, prev_weapon: 1 << 2, next_weapon: 1 << 3, crouch: 1 << 4,
                watch_prev: 1 << 5, watch_next: 1 << 6, watch_up: 1 << 7, watch_down: 1 << 8, next_inventory: 1 << 9 };
  const PULSE_MS = 90;          // a tap holds its bit at least this long, so a poll always sees it
  const TAP_MS = 220, TAP_PX = 12;
  const LOOK_COUNTS_PER_PX = 3; // x sensitivity; 3 counts = 0.3 degrees per CSS pixel
  /* FIRE STICK: full push turns this many counts per second (0.1 degree each), x the
   * sensitivity setting; pitch at RSTICK_PITCH of yaw. Its origin is where the
   * finger lands, not its centre (a thumb rarely lands dead centre). A touch that
   * ends within RSTICK_TAP_MS and never travels RSTICK_TAP_PX is one shot, finger
   * wobble and all; one held that still for RSTICK_TAP_MS fires until release.
   * Every tap is queued as its own press (SHOT_PRESS_MS down, SHOT_GAP_MS up), so
   * fast taps are separate shots and never merge into one held trigger. */
  const RSTICK_COUNTS_PER_SEC = 2000;
  const RSTICK_PITCH = 0.7;
  const RSTICK_DEAD_PX = 10;
  const RSTICK_TAP_MS = 180;
  const RSTICK_TAP_PX = 24;
  const SHOT_PRESS_MS = 60, SHOT_GAP_MS = 50;

  const SETTINGS_KEY = 'gemp.touch';
  const settings = Object.assign({ sens: 1, opacity: 0.6, tapUse: true }, (() => {
    try { return JSON.parse(localStorage.getItem(SETTINGS_KEY)) || {}; } catch (e) { return {}; }
  })());
  const saveSettings = () => { try { localStorage.setItem(SETTINGS_KEY, JSON.stringify(settings)); } catch (e) {} };

  const query = new URLSearchParams(location.search).get('touch');
  const coarse = matchMedia('(pointer: coarse)').matches;
  let enabled = query === '1' ? true : query === '0' ? false : coarse;

  /* ---- DOM ------------------------------------------------------------------ */

  const ICON = {
    fire: '<path d="M9 20V10c0-4 3-7 3-7s3 3 3 7v10z" fill="currentColor"/><path d="M7.5 21h9" stroke-width="2"/>',
    aim: '<circle cx="12" cy="12" r="7"/><path d="M12 2v5M12 17v5M2 12h5M17 12h5"/><circle cx="12" cy="12" r="1" fill="currentColor"/>',
    reload: '<path d="M19.5 12a7.5 7.5 0 1 1-2.2-5.3"/><path d="M19.5 4v4.5H15"/>',
    use: '<rect x="6" y="3" width="12" height="18" rx="1"/><circle cx="14.6" cy="12" r="1.3" fill="currentColor"/>',
    crouch: '<path d="M12 3v10M7 8.5l5 5 5-5M5 20h14"/>',
    gun: '<path d="M3 8h16l1.5-1.5H22V11h-7l-1.2 2.2h-2.6L10 18H6.5l1.4-5H3z" fill="currentColor" stroke="none"/>',
    left: '<path d="M15 5l-7 7 7 7"/>', right: '<path d="M9 5l7 7-7 7"/>',
    up: '<path d="M5 15l7-7 7 7"/>', down: '<path d="M5 9l7 7 7-7"/>',
    pause: '<path d="M8 5v14M16 5v14" stroke-width="3"/>',
    full: '<path d="M4 9V4h5M20 9V4h-5M4 15v5h5M20 15v5h-5"/>',
    gear: '<circle cx="12" cy="12" r="3"/><path d="M12 2v3M12 19v3M2 12h3M19 12h3M4.9 4.9l2.1 2.1M17 17l2.1 2.1M4.9 19.1L7 17M17 7l2.1-2.1"/>',
    lock: '<rect x="6" y="11" width="12" height="9" rx="1.5"/><path d="M8.5 11V8a3.5 3.5 0 0 1 7 0v3"/>',
  };
  const svg = (name) => `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">${ICON[name]}</svg>`;

  const css = `
  #touch { position: fixed; inset: 0; z-index: 5; pointer-events: none; display: none;
           --op: 0.6; --sl: env(safe-area-inset-left, 0px); --sr: env(safe-area-inset-right, 0px);
           --sb: env(safe-area-inset-bottom, 0px); --st: env(safe-area-inset-top, 0px);
           -webkit-user-select: none; user-select: none; -webkit-touch-callout: none; touch-action: none;
           font: 600 2.1vmin/1 system-ui, sans-serif; color: #f4e6b8; }
  body.touch #touch { display: block; }
  body.touch.running #lockhint { display: none !important; }
  #touch.mode-play { pointer-events: auto; }
  #touch .g { display: none; }
  #touch.mode-play .g-play, #touch.mode-nav .g-nav, #touch.mode-cine .g-cine,
  #touch.mode-menu .g-menu, #touch:not(.mode-menu) .g-stage { display: block; }
  #touch .tb { position: absolute; width: var(--d); height: var(--d); border-radius: 50%;
               pointer-events: auto; touch-action: none; box-sizing: border-box;
               background: rgba(12, 12, 12, 0.38); border: 0.35vmin solid rgba(232, 199, 102, 0.7);
               opacity: var(--op); transition: transform 60ms, background 60ms, opacity 120ms;
               display: flex; flex-direction: column; align-items: center; justify-content: center; gap: 0.6vmin; }
  #touch .tb svg { width: 52%; height: 52%; }
  #touch .tb span { font-size: max(9px, 1.7vmin); letter-spacing: 0.08em; opacity: 0.85; }
  #touch .tb.small svg { width: 46%; height: 46%; }
  #touch .tb.on { background: rgba(232, 199, 102, 0.42); transform: var(--tf) scale(0.92); opacity: 1; }
  #touch .tb.lit { background: rgba(232, 199, 102, 0.85); color: #141006; opacity: 1; }
  #touch .peek { display: none !important; }
  #touch.aiming .peek { display: flex !important; }
  #touch .peek b { font-size: 3.6vmin; line-height: 1; }
  #touch .rstick { position: absolute; width: 27vmin; height: 27vmin; border-radius: 50%; pointer-events: auto; touch-action: none;
                   right: calc(var(--sr) + 22vmin); bottom: calc(var(--sb) + 30vmin); transform: translate(50%, 50%);
                   border: 0.45vmin solid rgba(255, 140, 110, 0.75); background: rgba(12, 12, 12, 0.25); opacity: var(--op); }
  #touch .rstick.active { opacity: 1; }
  #touch .rknob { position: absolute; left: 50%; top: 50%; width: 13vmin; height: 13vmin; margin: -6.5vmin 0 0 -6.5vmin; border-radius: 50%;
                  display: flex; align-items: center; justify-content: center; color: #ffe3d8;
                  background: rgba(150, 28, 20, 0.6); box-shadow: 0 0 2vmin rgba(0, 0, 0, .5); }
  #touch .rknob svg { width: 55%; height: 55%; }
  #touch .rstick.firing { border-color: rgba(255, 90, 60, 1); }
  #touch .rstick.firing .rknob { background: rgba(230, 50, 35, 0.92); box-shadow: 0 0 3vmin rgba(255, 60, 40, .7); }
  #touch .L { left: calc(var(--sl) + var(--x)); bottom: calc(var(--sb) + var(--y)); --tf: translate(-50%, 50%); transform: var(--tf); }
  #touch .R { right: calc(var(--sr) + var(--x)); bottom: calc(var(--sb) + var(--y)); --tf: translate(50%, 50%); transform: var(--tf); }
  #touch .T { top: calc(var(--st) + var(--y)); --tf: translate(-50%, -50%); transform: var(--tf); }
  #touch .pill { position: absolute; display: flex; pointer-events: auto; border-radius: 6vmin; overflow: hidden;
                 border: 0.35vmin solid rgba(232, 199, 102, 0.7); background: rgba(12, 12, 12, 0.38); opacity: var(--op);
                 height: 11vmin; transform: translate(-50%, 50%); left: calc(var(--sl) + 22vmin); bottom: calc(var(--sb) + 70vmin); }
  #touch .pill > div { width: 11vmin; display: flex; align-items: center; justify-content: center; touch-action: none; }
  #touch .pill > div svg { width: 55%; height: 55%; }
  #touch .pill > .mid { width: 9vmin; opacity: 0.75; pointer-events: none; }
  #touch .pill > div.on { background: rgba(232, 199, 102, 0.42); }
  #touch .stick { position: absolute; width: 27vmin; height: 27vmin; margin: -13.5vmin 0 0 -13.5vmin; border-radius: 50%;
                  border: 0.35vmin solid rgba(232, 199, 102, 0.45); background: rgba(12, 12, 12, 0.22);
                  opacity: calc(var(--op) * 0.8); pointer-events: none; transition: opacity 150ms; }
  #touch .stick.rest { left: calc(var(--sl) + 22vmin) !important; top: calc(100% - var(--sb) - 25vmin) !important; }
  #touch .stick.active { opacity: 1; transition: none; }
  #touch.mode-menu .stick { pointer-events: auto; touch-action: none; opacity: var(--op); }
  #touch .knob { position: absolute; left: 50%; top: 50%; width: 12vmin; height: 12vmin; margin: -6vmin 0 0 -6vmin;
                 border-radius: 50%; background: rgba(232, 199, 102, 0.55); box-shadow: 0 0 2vmin rgba(0,0,0,.5); }
  #touch .runlock { position: absolute; left: 50%; top: -12vmin; width: 9vmin; height: 9vmin; margin-left: -4.5vmin;
                    border-radius: 50%; display: none; align-items: center; justify-content: center;
                    border: 0.35vmin dashed rgba(232, 199, 102, 0.8); color: #f4e6b8; }
  #touch .runlock svg { width: 55%; height: 55%; }
  #touch .stick.dragging .runlock { display: flex; }
  #touch .stick.armed .runlock { background: rgba(232, 199, 102, 0.85); color: #141006; border-style: solid; }
  #touch .autorun { position: absolute; left: calc(var(--sl) + 22vmin); bottom: calc(var(--sb) + 42vmin); transform: translateX(-50%);
                    padding: 1vmin 2vmin; border-radius: 3vmin; background: rgba(232, 199, 102, 0.85); color: #141006;
                    font-size: max(10px, 2vmin); letter-spacing: 0.1em; display: none; pointer-events: none; }
  #touch.autorun-on .autorun { display: block; }
  #touch.autorun-on .stick .knob { transform: translateY(-13.5vmin); }
  #touch .ripple { position: absolute; width: 10vmin; height: 10vmin; margin: -5vmin 0 0 -5vmin; border-radius: 50%;
                   border: 0.5vmin solid rgba(232, 199, 102, 0.9); pointer-events: none; animation: tripple 380ms ease-out forwards; }
  @keyframes tripple { from { transform: scale(0.4); opacity: 1; } to { transform: scale(1.5); opacity: 0; } }
  #touch .panel { position: absolute; left: 50%; top: 50%; transform: translate(-50%, -50%); pointer-events: auto;
                  min-width: min(80vw, 420px); padding: 18px 22px; border-radius: 10px; background: rgba(10, 10, 10, 0.94);
                  border: 1px solid rgba(232, 199, 102, 0.6); font: 14px/1.4 system-ui, sans-serif; color: #ddd; display: none; z-index: 2; }
  #touch .panel.open { display: block; }
  #touch .panel h2 { margin: 0 0 12px; font-size: 15px; letter-spacing: 0.08em; color: #e8c766; }
  #touch .panel label { display: flex; align-items: center; justify-content: space-between; gap: 14px; margin: 12px 0; }
  #touch .panel input[type=range] { flex: 1; max-width: 55%; accent-color: #e8c766; }
  #touch .panel input[type=checkbox] { width: 22px; height: 22px; accent-color: #e8c766; }
  #touch .panel button { margin-top: 8px; width: 100%; padding: 10px; border-radius: 6px; border: 1px solid #e8c766;
                         background: transparent; color: #e8c766; font: inherit; }
  body.touch { touch-action: none; overscroll-behavior: none; -webkit-user-select: none; user-select: none; }
  body.touch.portrait canvas { object-position: 50% 0; }
  `;

  const root = document.createElement('div');
  root.id = 'touch';
  root.className = 'mode-menu';
  /* data-k: what the control does; --x/--y: centre from its anchor corner */
  root.innerHTML = `
    <div class="g g-play g-menu">
      <div class="stick rest"><div class="runlock">${svg('lock')}</div><div class="knob"></div></div>
    </div>
    <div class="g g-play">
      <div class="autorun">AUTO-RUN</div>
      <div class="tb L" data-k="aim" style="--d:14vmin;--x:22vmin;--y:50vmin">${svg('aim')}<span>AIM</span></div>
      <div class="pill"><div data-k="prev_weapon">${svg('left')}</div><div class="mid">${svg('gun')}</div><div data-k="next_weapon">${svg('right')}</div></div>
      <div class="rstick"><div class="rknob">${svg('fire')}</div></div>
      <div class="tb R small" data-k="reload" style="--d:12.5vmin;--x:42vmin;--y:50vmin">${svg('reload')}<span>RELOAD</span></div>
      <div class="tb R small" data-k="use" style="--d:12.5vmin;--x:46vmin;--y:24vmin">${svg('use')}<span>USE</span></div>
      <div class="tb R small" data-k="crouch" style="--d:12.5vmin;--x:9vmin;--y:72vmin">${svg('crouch')}<span>CROUCH</span></div>
      <div class="tb R small peek" data-k="peek_l" style="--d:11.5vmin;--x:31vmin;--y:53vmin"><b>L</b><span>PEEK</span></div>
      <div class="tb R small peek" data-k="peek_r" style="--d:11.5vmin;--x:13vmin;--y:53vmin"><b>R</b><span>PEEK</span></div>
    </div>
    <div class="g g-nav">
      <div class="tb L small" data-k="d_up" style="--d:12vmin;--x:22vmin;--y:40vmin">${svg('up')}</div>
      <div class="tb L small" data-k="d_down" style="--d:12vmin;--x:22vmin;--y:14vmin">${svg('down')}</div>
      <div class="tb L small" data-k="d_left" style="--d:12vmin;--x:9vmin;--y:27vmin">${svg('left')}</div>
      <div class="tb L small" data-k="d_right" style="--d:12vmin;--x:35vmin;--y:27vmin">${svg('right')}</div>
    </div>
    <div class="g g-nav g-menu">
      <div class="tb R small" data-k="b" style="--d:13vmin;--x:36vmin;--y:40vmin"><span style="font-size:4vmin">B</span></div>
    </div>
    <div class="g g-nav g-cine g-menu">
      <div class="tb R" data-k="a" style="--d:17vmin;--x:16vmin;--y:24vmin"><span style="font-size:5vmin">A</span></div>
    </div>
    <div class="g g-stage">
      <div class="tb T small" data-k="pause" style="--d:10vmin;--y:7vmin;left:50%">${svg('pause')}</div>
    </div>
    <div class="g g-menu">
      <div class="tb T small" data-k="start" style="--d:12vmin;--y:8vmin;left:50%"><span style="font-size:2.4vmin">START</span></div>
    </div>
    <div class="tb T small" data-k="settings" style="--d:9vmin;--y:7vmin;left:calc(100% - var(--sr) - 19vmin)">${svg('gear')}</div>
    <div class="tb T small" data-k="full" style="--d:9vmin;--y:7vmin;left:calc(100% - var(--sr) - 7vmin)">${svg('full')}</div>
    <div class="panel">
      <h2>TOUCH CONTROLS</h2>
      <label>Look sensitivity <input type="range" name="sens" min="0.3" max="3" step="0.05"></label>
      <label>Button opacity <input type="range" name="opacity" min="0.2" max="1" step="0.05"></label>
      <label>Tap the screen to Use <input type="checkbox" name="tapUse"></label>
      <button data-k="saves">Save data…</button>
      <button data-k="close">Done</button>
    </div>`;

  const style = document.createElement('style');
  style.textContent = css;
  document.head.appendChild(style);
  document.body.appendChild(root);

  const stickEl = root.querySelector('.stick');
  const knobEl = root.querySelector('.knob');
  const panel = root.querySelector('.panel');
  const fullBtn = root.querySelector('[data-k=full]');
  const canFull = !!(document.fullscreenEnabled || document.webkitFullscreenEnabled);
  if (!canFull) fullBtn.style.display = 'none';

  function applySettings() {
    root.style.setProperty('--op', settings.opacity);
    for (const el of panel.querySelectorAll('input')) {
      if (el.type === 'checkbox') el.checked = !!settings[el.name]; else el.value = settings[el.name];
    }
  }
  panel.addEventListener('input', (e) => {
    const el = e.target;
    settings[el.name] = el.type === 'checkbox' ? el.checked : parseFloat(el.value);
    saveSettings();
    root.style.setProperty('--op', settings.opacity);
  });
  applySettings();

  /* ---- input state ------------------------------------------------------------ */

  const held = new Map();       // control key -> count of fingers on it
  const pulseUntil = new Map(); // control key -> time its bit may drop
  const pointers = new Map();   // pointerId -> { kind, ... }
  let stickX = 0, stickY = 0, autoRun = false;
  let lookRemX = 0, lookRemY = 0;
  const rstickEl = root.querySelector('.rstick');
  const rknobEl = root.querySelector('.rknob');
  let lastFrame = 0;
  let mode = 'menu', state = 0;

  const now = () => performance.now();
  const isDown = (k) => (held.get(k) || 0) > 0 || (pulseUntil.get(k) || 0) > now();
  const buzz = () => { if (navigator.vibrate) navigator.vibrate(8); };

  let peek = 0; // lean while aiming: -1 left, 1 right, 0 straight

  function press(k, el) {
    if (k === 'peek_l' || k === 'peek_r') {   /* toggles, not held */
      const side = k === 'peek_l' ? -1 : 1;
      peek = peek === side ? 0 : side;
      buzz();
      return;
    }
    held.set(k, (held.get(k) || 0) + 1);
    pulseUntil.set(k, now() + PULSE_MS);
    if (el) el.classList.add('on');
    buzz();
  }
  function release(k, el) {
    held.set(k, Math.max(0, (held.get(k) || 0) - 1));
    if (el && !held.get(k)) el.classList.remove('on');
  }

  function look(dx, dy) {
    if (!Module._portTouchLook) return;
    const k = LOOK_COUNTS_PER_PX * settings.sens;
    lookRemX += dx * k;
    lookRemY += dy * k;
    const ix = Math.trunc(lookRemX), iy = Math.trunc(lookRemY);
    lookRemX -= ix;
    lookRemY -= iy;
    if (ix || iy) Module._portTouchLook(ix, iy);
  }

  function stickRadius() { return 0.135 * Math.min(innerWidth, innerHeight); }

  /* play: the stick floats to the thumb. Menus (p.fixed): it stays put and the
   * thumb pushes it from its own centre, like a real stick on the folder cursor. */
  function stickStart(p, x, y) {
    const r = stickRadius();
    autoRun = false;
    root.classList.remove('autorun-on');
    if (p.fixed) {
      const b = stickEl.getBoundingClientRect();
      p.cx = b.x + b.width / 2;
      p.cy = b.y + b.height / 2;
      stickEl.classList.add('active');
    } else {
      p.cx = Math.min(Math.max(x, r + 4), innerWidth - r - 4);
      p.cy = Math.min(Math.max(y, r + 4), innerHeight - r - 4);
      stickEl.classList.remove('rest');
      stickEl.classList.add('active', 'dragging');
      stickEl.style.left = p.cx + 'px';
      stickEl.style.top = p.cy + 'px';
    }
    stickMove(p, x, y);
  }
  function stickMove(p, x, y) {
    const r = stickRadius();
    const dx = x - p.cx, dy = y - p.cy;
    const d = Math.hypot(dx, dy) || 1;
    const m = Math.min(d, r);
    knobEl.style.transform = `translate(${(dx / d) * m}px, ${(dy / d) * m}px)`;
    let v = Math.min(d / r, 1);
    v = v < 0.12 ? 0 : (v - 0.12) / 0.88;
    stickX = Math.round((dx / d) * v * 85);
    stickY = Math.round((-dy / d) * v * 85);
    p.armed = !p.fixed && dy < -1.6 * r && Math.abs(dx) < r;
    stickEl.classList.toggle('armed', p.armed);
  }
  function stickEnd(p) {
    stickEl.classList.remove('active', 'dragging', 'armed');
    stickEl.classList.add('rest');
    stickEl.style.left = stickEl.style.top = '';
    knobEl.style.transform = '';
    stickX = stickY = 0;
    if (p && p.armed) {
      autoRun = true;
      root.classList.add('autorun-on');
      buzz();
    }
  }
  function cancelAutoRun() {
    autoRun = false;
    root.classList.remove('autorun-on');
  }

  function ripple(x, y) {
    const r = document.createElement('div');
    r.className = 'ripple';
    r.style.left = x + 'px';
    r.style.top = y + 'px';
    root.appendChild(r);
    setTimeout(() => r.remove(), 420);
  }

  /* which side of the screen a free touch belongs to */
  function zoneAt(x, y) {
    const portrait = innerHeight > innerWidth;
    if (x < innerWidth * 0.45 && (!portrait || y > innerHeight * 0.4)) return 'move';
    return 'look';
  }

  function toggleFullscreen() {
    const d = document;
    if (d.fullscreenElement || d.webkitFullscreenElement) {
      (d.exitFullscreen || d.webkitExitFullscreen).call(d);
    } else {
      const el = d.documentElement;
      const req = el.requestFullscreen || el.webkitRequestFullscreen;
      if (req) Promise.resolve(req.call(el, { navigationUI: 'hide' })).catch(() => {});
    }
  }

  /* ---- pointer handling ------------------------------------------------------- */

  root.addEventListener('pointerdown', (e) => {
    if (!enabled) return;
    const ctl = e.target.closest('[data-k]');
    if (e.target.closest('.panel') && !ctl) return; // sliders and boxes work as usual
    e.preventDefault();
    const capEl = ctl || root;
    try { capEl.setPointerCapture(e.pointerId); } catch (err) {}
    if (!ctl && mode === 'play' && e.target.closest('.rstick')) {
      for (const p of pointers.values()) if (p.kind === 'rstick') return; // one finger on it
      const b = rstickEl.getBoundingClientRect();
      const p = { kind: 'rstick', cx: b.x + b.width / 2, cy: b.y + b.height / 2, r: b.width / 2,
                  ox: e.clientX, oy: e.clientY, t0: now(), travel: 0, firing: false, vx: 0, vy: 0 };
      pointers.set(e.pointerId, p);
      rstickEl.classList.add('active');
      rstickMove(p, e.clientX, e.clientY);
      buzz();
      return;
    }
    if (!ctl && mode === 'menu' && e.target.closest('.stick')) {
      for (const p of pointers.values()) if (p.kind === 'stick') return;
      const p = { kind: 'stick', fixed: true };
      pointers.set(e.pointerId, p);
      stickStart(p, e.clientX, e.clientY);
      buzz();
      return;
    }
    if (ctl) {
      const k = ctl.dataset.k;
      if (k === 'settings') { panel.classList.toggle('open'); applySettings(); return; }
      if (k === 'close') { panel.classList.remove('open'); return; }
      if (k === 'saves') { panel.classList.remove('open'); if (window.GempSaves) GempSaves.open(); return; }
      if (k === 'full') { toggleFullscreen(); return; }
      pointers.set(e.pointerId, { kind: 'btn', k, el: ctl, x: e.clientX, y: e.clientY });
      press(k, ctl);
      return;
    }
    if (mode !== 'play' || panel.classList.contains('open')) return;
    if (zoneAt(e.clientX, e.clientY) === 'move') {
      for (const p of pointers.values()) if (p.kind === 'stick') return; // one stick finger
      const p = { kind: 'stick' };
      pointers.set(e.pointerId, p);
      stickStart(p, e.clientX, e.clientY);
    } else {
      pointers.set(e.pointerId, { kind: 'look', x: e.clientX, y: e.clientY, x0: e.clientX, y0: e.clientY, t0: now(), moved: 0 });
    }
  });

  root.addEventListener('pointermove', (e) => {
    const p = pointers.get(e.pointerId);
    if (!p) return;
    e.preventDefault();
    if (p.kind === 'stick') { stickMove(p, e.clientX, e.clientY); return; }
    if (p.kind === 'rstick') { rstickMove(p, e.clientX, e.clientY); return; }
    /* the Aim finger steers too: hold Aim, slide out across the screen, aim */
    if (p.kind === 'look' || (p.kind === 'btn' && p.k === 'aim')) {
      const dx = e.clientX - p.x, dy = e.clientY - p.y;
      p.x = e.clientX;
      p.y = e.clientY;
      p.moved = (p.moved || 0) + Math.abs(dx) + Math.abs(dy);
      if (mode === 'play') look(dx, dy);
    }
  });

  function pointerEnd(e) {
    const p = pointers.get(e.pointerId);
    if (!p) return;
    pointers.delete(e.pointerId);
    if (p.kind === 'stick') stickEnd(e.type === 'pointerup' ? p : null);
    else if (p.kind === 'rstick') rstickEnd(p, e.type === 'pointerup');
    else if (p.kind === 'btn') release(p.k, p.el);
    else if (p.kind === 'look' && e.type === 'pointerup' && settings.tapUse
             && now() - p.t0 < TAP_MS && Math.hypot(e.clientX - p.x0, e.clientY - p.y0) < TAP_PX) {
      pulseUntil.set('use', now() + PULSE_MS);
      ripple(e.clientX, e.clientY);
      buzz();
    }
  }
  root.addEventListener('pointerup', pointerEnd);
  root.addEventListener('pointercancel', pointerEnd);
  root.addEventListener('lostpointercapture', pointerEnd);
  root.addEventListener('contextmenu', (e) => e.preventDefault());
  /* no synthetic mouse clicks, scrolling or zooming from touches on the controls */
  root.addEventListener('touchstart', (e) => { if (e.target !== root || mode === 'play') e.preventDefault(); }, { passive: false });

  /* FIRE STICK: deflection from where the finger landed, past a dead zone in
   * pixels; the knob sits under the finger */
  function rstickMove(p, x, y) {
    const dx = x - p.ox, dy = y - p.oy;
    const d = Math.hypot(dx, dy);
    p.travel = Math.max(p.travel, d);
    const kx = Math.max(-p.r, Math.min(p.r, x - p.cx)), ky = Math.max(-p.r, Math.min(p.r, y - p.cy));
    rknobEl.style.transform = `translate(${kx}px, ${ky}px)`;
    let v = d <= RSTICK_DEAD_PX ? 0 : Math.min((d - RSTICK_DEAD_PX) / (p.r - RSTICK_DEAD_PX), 1);
    v *= 0.35 + 0.65 * v;           // gentle near the origin, full speed a stick-radius away
    p.vx = d ? (dx / d) * v : 0;
    p.vy = d ? (dy / d) * v : 0;
  }
  function rstickEnd(p, tapped) {
    rstickEl.classList.remove('active', 'firing');
    rknobEl.style.transform = '';
    if (tapped && !p.firing && now() - p.t0 < RSTICK_TAP_MS && p.travel < RSTICK_TAP_PX) {
      shotsQueued = Math.min(shotsQueued + 1, 3); // one shot per tap
    }
  }
  /* queued taps: each one a separate press and release the game can see */
  let shotsQueued = 0, shotPhase = 0, shotUntil = 0; // phase 0 idle, 1 pressed, 2 released gap
  function shotTick(t) {
    if (shotPhase === 1 && t >= shotUntil) { shotPhase = 2; shotUntil = t + SHOT_GAP_MS; }
    else if (shotPhase === 2 && t >= shotUntil) { shotPhase = 0; }
    if (shotPhase === 0 && shotsQueued > 0) { shotsQueued--; shotPhase = 1; shotUntil = t + SHOT_PRESS_MS; }
    return shotPhase === 1;
  }
  /* per frame: hold-still-to-fire and the look rate */
  function rstickTick(dt) {
    for (const p of pointers.values()) {
      if (p.kind !== 'rstick') continue;
      if (!p.firing && p.travel < RSTICK_TAP_PX && now() - p.t0 >= RSTICK_TAP_MS) {
        p.firing = true;
        buzz();
      }
      rstickEl.classList.toggle('firing', p.firing || shotPhase === 1);
      if (p.vx || p.vy) {
        const k = RSTICK_COUNTS_PER_SEC * dt / LOOK_COUNTS_PER_PX; // look() applies counts/px x sensitivity
        look(p.vx * k, p.vy * k * RSTICK_PITCH);
      }
      return p.firing;
    }
    rstickEl.classList.toggle('firing', shotPhase === 1);
    return false;
  }

  function releaseAll() {
    peek = 0;
    root.classList.remove('aiming');
    shotsQueued = 0;
    shotPhase = 0;
    rstickEl.classList.remove('active', 'firing');
    rknobEl.style.transform = '';
    for (const p of pointers.values()) if (p.kind === 'btn') p.el.classList.remove('on');
    pointers.clear();
    held.clear();
    pulseUntil.clear();
    stickEnd(null);
    cancelAutoRun();
  }

  /* ---- per frame: mode, lights, and the state the game reads ------------------ */

  function frame() {
    requestAnimationFrame(frame);
    if (!enabled || typeof Module === 'undefined' || !Module._portTouchState || !document.body.classList.contains('running')) return;

    if (Module._portTouchDefaults && localStorage.getItem(DEFAULTS_KEY) !== DEFAULTS_VER) {
      /* once per browser: Auto-Aim on (port_touch.c); after that it is the player's to change */
      Module._portTouchDefaults();
      try { localStorage.setItem(DEFAULTS_KEY, DEFAULTS_VER); } catch (e) {}
    }
    state = Module._portTouchState();
    const next = !(state & ST.STAGE) ? 'menu'
               : (state & ST.LIVE) ? 'play'
               : (state & (ST.WATCH | ST.MPMENU)) ? 'nav' : 'cine';
    if (next !== mode) {
      if (mode === 'play' || mode === 'menu') releaseAll();
      mode = next;
      root.className = 'mode-' + mode + (autoRun ? ' autorun-on' : '');
      if (mode !== 'play') panel.classList.remove('open');
    }

    let buttons = 0, acts = 0, sx = 0, sy = 0;
    const watch = (state & ST.WATCH) !== 0;
    const t = now();
    const dt = lastFrame ? Math.min((t - lastFrame) / 1000, 0.1) : 0;
    lastFrame = t;
    if (mode === 'play') {
      const holdFire = rstickTick(dt);
      if (shotTick(t) || holdFire) buttons |= BTN.Z;
      const aiming = (held.get('aim') || 0) > 0; // only while the Aim finger is down
      if (aiming) buttons |= BTN.R;
      if (!aiming) peek = 0;                    // letting go of Aim ends the lean
      if (peek < 0) buttons |= BTN.CLEFT;
      if (peek > 0) buttons |= BTN.CRIGHT;
      root.classList.toggle('aiming', aiming);
      root.querySelector('[data-k=peek_l]').classList.toggle('lit', peek < 0);
      root.querySelector('[data-k=peek_r]').classList.toggle('lit', peek > 0);
      if (isDown('reload')) acts |= ACT.reload;
      if (isDown('use')) acts |= ACT.use;
      if (isDown('crouch')) acts |= ACT.crouch;
      if (isDown('prev_weapon')) acts |= ACT.prev_weapon;
      if (isDown('next_weapon')) acts |= ACT.next_weapon;
      sx = stickX;
      sy = autoRun ? 85 : stickY;
      root.querySelector('[data-k=aim]').classList.toggle('lit', aiming);
      root.querySelector('[data-k=crouch]').classList.toggle('lit', (state & ST.CROUCH) !== 0);
    } else if (mode === 'menu') {
      sx = stickX; // the folder crosshair
      sy = stickY;
      if (isDown('a')) buttons |= BTN.A;
      if (isDown('b')) buttons |= BTN.B;
      if (isDown('start')) buttons |= BTN.START;
    } else if (mode === 'nav') {
      if (watch) {
        if (isDown('d_up')) acts |= ACT.watch_up;
        if (isDown('d_down')) acts |= ACT.watch_down;
        if (isDown('d_left')) acts |= ACT.watch_prev;
        if (isDown('d_right')) acts |= ACT.watch_next;
      } else {
        if (isDown('d_up')) buttons |= BTN.UP;
        if (isDown('d_down')) buttons |= BTN.DOWN;
        if (isDown('d_left')) buttons |= BTN.LEFT;
        if (isDown('d_right')) buttons |= BTN.RIGHT;
      }
      if (isDown('a')) buttons |= BTN.A;
      if (isDown('b')) buttons |= BTN.B;
    } else if (mode === 'cine') {
      if (isDown('a')) buttons |= BTN.A;
    }
    if (mode !== 'menu' && isDown('pause')) buttons |= BTN.START;
    Module._portTouchSet(buttons, acts, sx, sy);
  }

  /* ---- on / off ----------------------------------------------------------------- */

  function setEnabled(on) {
    if (on === enabled && document.body.classList.contains('touch') === on) return;
    enabled = on;
    document.body.classList.toggle('touch', on);
    if (!on) {
      releaseAll();
      if (typeof Module !== 'undefined' && Module._portTouchEnd) Module._portTouchEnd();
    }
  }
  function orient() { document.body.classList.toggle('portrait', innerHeight > innerWidth); }
  addEventListener('resize', orient);
  orient();

  /* a touch turns the controls on; real mouse movement turns them off on a
   * device that also has a mouse (unless ?touch= forces a choice) */
  addEventListener('touchstart', () => { if (query === null && !enabled) setEnabled(true); }, { capture: true, passive: true });
  addEventListener('pointermove', (e) => {
    if (query === null && enabled && !coarse && e.pointerType === 'mouse'
        && Math.abs(e.movementX) + Math.abs(e.movementY) > 8) setEnabled(false);
  }, { capture: true, passive: true });
  /* leaving the page mid-gesture must not leave a finger "down" */
  addEventListener('blur', () => { if (enabled) releaseAll(); });
  document.addEventListener('visibilitychange', () => { if (document.hidden && enabled) releaseAll(); });

  /* the engine treats a touch player like a pad (Auto-Aim seeded on, never the
   * mouse's Auto-Aim block): tell it before main when this is a touch device */
  if (typeof Module !== 'undefined') {
    (Module.preRun = Module.preRun || []).push(() => { if (enabled) Module.ENV.GE_TOUCH = '1'; });
  }
  const DEFAULTS_KEY = 'gemp.touch.defaults'; // bump the value to re-apply new touch defaults once
  const DEFAULTS_VER = '1';

  window.GempTouch = { get active() { return enabled; }, setEnabled };
  setEnabled(enabled);
  requestAnimationFrame(frame);
})();
