'use strict';
/**
 * Save data for the browser build: keeping it, and moving it.
 *
 * Everything the game writes lives under /gemp (IDBFS, index.html mounts it):
 * the save file (Data/Saves/eeprom.bin), gemp.ini, profiles, MP stats, weapon
 * sets, device settings. This file makes that durable and portable:
 *   - PERSISTENT STORAGE: asks the browser not to evict the site's storage
 *     under pressure (navigator.storage.persist).
 *   - SAVE ON WRITE: wraps the runtime's FS.close, so a file the game wrote
 *     under /gemp reaches IndexedDB ~1/4 s later instead of at the next
 *     5-second tick. Every IndexedDB write goes through sync(), one at a time
 *     (IDBFS must not run two syncs at once).
 *   - EXPORT / IMPORT: the whole of /gemp minus the ROM and logs, as one
 *     .gempsave file (JSON, base64 per file), to back up or move progress to
 *     another browser or device. Importing replaces those files and reloads.
 * The Save Data panel opens from a button that shows while the mouse is free
 * (keyboard and mouse: Escape releases it), from the ROM screen, and from the
 * touch controls' settings (touch.js).
 */
(() => {
  const ROOT = '/gemp';
  const FORMAT = 'gemp-save';
  const VERSION = 1;
  const MAX_FILE = 4 * 1048576;                 // saves are KBs; anything this big is not one
  const SKIP_NAME = /^baserom|\.(z64|n64|v64)$/i; // never the ROM, under any name we know
  const SKIP_DIR = /^Data\/Logs(\/|$)/i;

  const say = (t) => { if (typeof log === 'function') log(t); else console.log(t); };
  const fs = () => (typeof Module !== 'undefined' && Module.FS) || null;

  /* ---- writing to IndexedDB, one sync at a time --------------------------------- */

  let busy = false, again = false, timer = 0;
  const waiters = [];

  function sync(done) {
    const FS = fs();
    if (done) waiters.push(done);
    if (!FS || !FS.syncfs) { while (waiters.length) waiters.shift()(null); return; }
    if (busy) { again = true; return; }
    busy = true;
    const mine = waiters.splice(0);
    FS.syncfs(false, (err) => {
      busy = false;
      if (err) say('storage: ' + err);
      for (const w of mine) w(err);
      if (again || waiters.length) { again = false; sync(); }
    });
  }
  function syncSoon(ms = 250) {
    /* only once the game runs: before that, writes are the initial load from
     * IndexedDB itself, and the ROM install / an import sync on their own */
    if (!document.body.classList.contains('running')) return;
    clearTimeout(timer);
    timer = setTimeout(() => sync(), ms);
  }

  /* SAVE ON WRITE: the runtime's own close, wrapped. C's fclose ends here for every
   * file the game writes, so no writer needs to know about the browser. */
  function hookFs() {
    const FS = fs();
    if (!FS || FS.__gempHooked) return;
    FS.__gempHooked = true;
    const wrap = (name, wrote) => {
      const orig = FS[name];
      if (typeof orig !== 'function') return;
      FS[name] = function (...args) {
        const r = orig.apply(this, args);
        try { if (wrote(...args)) syncSoon(); } catch (e) {}
        return r;
      };
    };
    const under = (p) => typeof p === 'string' && p.startsWith(ROOT + '/');
    wrap('close', (stream) => stream && (stream.flags & 3) !== 0 && under(stream.path)); // O_WRONLY / O_RDWR
    wrap('rename', (from, to) => under(from) || under(to));
    wrap('unlink', (p) => under(p));
  }

  /* PERSISTENT STORAGE: granted silently by most browsers for a site in use;
   * Safari's 7-day rule still applies unless the page is on the Home Screen. */
  async function persist() {
    try {
      if (!navigator.storage || !navigator.storage.persist) return;
      const already = navigator.storage.persisted ? await navigator.storage.persisted() : false;
      const ok = already || await navigator.storage.persist();
      say('storage: ' + (ok ? 'persistent (the browser will not evict saves)' : 'best-effort (the browser may evict saves when space runs low)'));
    } catch (e) {}
  }

  if (typeof Module !== 'undefined') {
    const prev = Module.onRuntimeInitialized;
    Module.onRuntimeInitialized = function (...args) {
      hookFs();
      return prev ? prev.apply(this, args) : undefined;
    };
  }
  persist();
  addEventListener('pagehide', () => sync());
  document.addEventListener('visibilitychange', () => { if (document.hidden) sync(); });

  /* ---- export / import ------------------------------------------------------------ */

  function walk(dir, rel, out) {
    const FS = fs();
    for (const name of FS.readdir(dir)) {
      if (name === '.' || name === '..') continue;
      const path = dir + '/' + name;
      const r = rel ? rel + '/' + name : name;
      const st = FS.stat(path);
      if (FS.isDir(st.mode)) {
        if (!SKIP_DIR.test(r)) walk(path, r, out);
      } else if (FS.isFile(st.mode) && !SKIP_NAME.test(name) && st.size <= MAX_FILE) {
        out.push(r);
      }
    }
    return out;
  }

  const toB64 = (u8) => { let s = ''; for (let i = 0; i < u8.length; i += 0x8000) s += String.fromCharCode.apply(null, u8.subarray(i, i + 0x8000)); return btoa(s); };
  const fromB64 = (b) => { const s = atob(b); const u8 = new Uint8Array(s.length); for (let i = 0; i < s.length; i++) u8[i] = s.charCodeAt(i); return u8; };
  const safeRel = (r) => typeof r === 'string' && r.length < 200 && /^[A-Za-z0-9_. \-\/]+$/.test(r)
    && !r.startsWith('/') && !r.split('/').some((p) => p === '' || p === '.' || p === '..')
    && !SKIP_NAME.test(r.split('/').pop()) && !SKIP_DIR.test(r);

  function exportSave() {
    const FS = fs();
    if (!FS) throw new Error('the game is not running yet');
    const files = {};
    for (const r of walk(ROOT, '', [])) files[r] = toB64(FS.readFile(ROOT + '/' + r));
    const doc = { format: FORMAT, version: VERSION, exported: new Date().toISOString(), files };
    const blob = new Blob([JSON.stringify(doc)], { type: 'application/json' });
    const a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = 'gemp-save-' + new Date().toISOString().slice(0, 10) + '.gempsave';
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(a.href), 5000);
    return Object.keys(files).length;
  }

  /** Read and check a .gempsave; returns its file list, writes nothing. */
  async function readBackup(file) {
    let doc;
    try { doc = JSON.parse(await file.text()); } catch (e) { throw new Error('not a GoldeneyeMP save file'); }
    if (!doc || doc.format !== FORMAT || typeof doc.files !== 'object') throw new Error('not a GoldeneyeMP save file');
    if (doc.version > VERSION) throw new Error('this save comes from a newer version of the game');
    const names = Object.keys(doc.files).filter(safeRel);
    if (!names.length) throw new Error('the file holds no save data');
    return { doc, names };
  }

  /** Write a checked backup over /gemp, store it, and restart the game on it. */
  function applyBackup({ doc, names }) {
    const FS = fs();
    for (const r of names) {
      const parts = r.split('/');
      parts.pop();
      if (parts.length) FS.mkdirTree(ROOT + '/' + parts.join('/'));
      FS.writeFile(ROOT + '/' + r, fromB64(doc.files[r]));
    }
    sync(() => location.reload());
  }

  /* ---- the Save Data panel ------------------------------------------------------- */

  const css = `
  #savebtn { position: fixed; top: 12px; right: 12px; z-index: 9; display: none; padding: 7px 12px; border-radius: 6px;
             border: 1px solid #e8c766; background: #000c; color: #e8c766; font: 600 12px/1 system-ui, sans-serif;
             letter-spacing: .08em; cursor: pointer; }
  #savebtn:hover { background: #e8c76622; }
  body.running:not(.locked):not(.touch) #savebtn, body:not(.running) #savebtn { display: block; }
  #savepanel { position: fixed; inset: 0; z-index: 20; display: none; align-items: center; justify-content: center; background: #0009; }
  #savepanel.open { display: flex; }
  #savepanel .card { width: min(88vw, 440px); padding: 18px 22px; border-radius: 10px; background: #0b0b0bf2; border: 1px solid #e8c76699;
                     font: 14px/1.45 system-ui, sans-serif; color: #ccc; }
  #savepanel h2 { margin: 0 0 8px; font-size: 15px; letter-spacing: .08em; color: #e8c766; }
  #savepanel p { margin: 6px 0; }
  #savepanel .row { display: flex; gap: 10px; margin-top: 14px; }
  #savepanel button { flex: 1; padding: 10px; border-radius: 6px; border: 1px solid #e8c766; background: transparent; color: #e8c766;
                      font: inherit; cursor: pointer; }
  #savepanel button.danger { border-color: #e07a5f; color: #f0a48c; }
  #savepanel button:hover { background: #e8c76622; }
  #savepanel .msg { min-height: 1.4em; margin-top: 10px; color: #9c9; }
  #savepanel .msg.err { color: #f0a48c; }
  #savepanel input { display: none; }
  `;
  const style = document.createElement('style');
  style.textContent = css;
  document.head.appendChild(style);

  const btn = document.createElement('button');
  btn.id = 'savebtn';
  btn.textContent = 'SAVE DATA';
  const panel = document.createElement('div');
  panel.id = 'savepanel';
  panel.innerHTML = `
    <div class="card">
      <h2>SAVE DATA</h2>
      <p>Your progress, settings and profiles are kept in this browser. Export them to back up, or to carry on in another browser or device.</p>
      <div class="row"><button data-act="export">Export</button><button data-act="import">Import…</button></div>
      <div class="confirm" style="display:none">
        <p class="what"></p>
        <div class="row"><button class="danger" data-act="replace">Replace and restart</button><button data-act="cancel">Cancel</button></div>
      </div>
      <div class="msg"></div>
      <div class="row"><button data-act="close">Close</button></div>
      <input type="file" accept=".gempsave,application/json">
    </div>`;
  document.body.appendChild(btn);
  document.body.appendChild(panel);

  const msg = panel.querySelector('.msg');
  const confirmBox = panel.querySelector('.confirm');
  const input = panel.querySelector('input');
  let pending = null;
  const note = (t, err) => { msg.textContent = t; msg.classList.toggle('err', !!err); };

  function open() {
    if (document.exitPointerLock && document.pointerLockElement) document.exitPointerLock();
    note('');
    confirmBox.style.display = 'none';
    pending = null;
    panel.classList.add('open');
  }
  function close() { panel.classList.remove('open'); }

  btn.addEventListener('click', open);
  panel.addEventListener('click', (e) => { if (e.target === panel) close(); });
  panel.addEventListener('click', (e) => {
    const act = e.target.dataset && e.target.dataset.act;
    if (!act) return;
    if (act === 'close') close();
    else if (act === 'export') {
      try { note('Exported ' + exportSave() + ' files.'); } catch (err) { note('Could not export: ' + err.message, true); }
    } else if (act === 'import') {
      if (!fs()) { note('Start the game first.', true); return; }
      input.value = '';
      input.click();
    } else if (act === 'replace' && pending) {
      note('Importing…');
      try { applyBackup(pending); } catch (err) { note('Could not import: ' + err.message, true); }
    } else if (act === 'cancel') {
      pending = null;
      confirmBox.style.display = 'none';
      note('');
    }
  });
  input.addEventListener('change', async () => {
    const f = input.files && input.files[0];
    if (!f) return;
    try {
      pending = await readBackup(f);
      const when = pending.doc.exported ? ' (exported ' + pending.doc.exported.slice(0, 10) + ')' : '';
      panel.querySelector('.what').textContent = `${f.name}${when}: ${pending.names.length} files. This replaces the progress and settings in this browser, then restarts the game.`;
      confirmBox.style.display = '';
      note('');
    } catch (err) {
      pending = null;
      note(err.message, true);
    }
  });
  /* keys typed here are not the game's */
  panel.addEventListener('keydown', (e) => { e.stopPropagation(); if (e.key === 'Escape') close(); });

  window.GempSaves = { sync, syncSoon, open, exportSave, readBackup, applyBackup };
})();
