'use strict';
/**
 * GoldeneyeMP lobby + signaling server.
 *
 * The only server-side piece of online play. Players connect to each other
 * directly (WebRTC data channels, port/web/net.js); this process just:
 *   - serves the game files (the browser build) with no caching,
 *   - lists lobbies and lets players host / join them,
 *   - passes WebRTC offers / answers / ICE candidates between players,
 *   - relays a player's packets for the few connections that cannot go
 *     direct (strict NATs) - a few KB/s per player, instead of running TURN.
 * It never runs the game and keeps everything in memory.
 *
 * Protocol: JSON text frames on ws(s)://<host>/signal.
 *   client -> server
 *     {t:'hello', build, name}              first message; build must match to share a lobby
 *     {t:'list'}                            -> {t:'rooms', rooms:[...]}
 *     {t:'host', name, max}                 create a lobby, become its host
 *     {t:'join', room}                      join a lobby by id
 *     {t:'leave'}
 *     {t:'info', players, info}             host: what the lobby list shows
 *     {t:'signal', to, data}                WebRTC negotiation, passed through
 *     {t:'relay', to, ch, d}                fallback data path; to = id or 0 (everyone)
 *   server -> client
 *     {t:'welcome', id, ice}                your id, ICE servers to use
 *     {t:'joined', room, you, host, peers}  you are in a lobby; peers = [{id,name}]
 *     {t:'peer-join', id, name} / {t:'peer-leave', id}
 *     {t:'room-closed', why}                the host left
 *     {t:'signal', from, data} / {t:'relay', from, ch, d}
 *     {t:'error', msg}
 *
 * Run: node server.js [port] [webroot]   (defaults 8077, ../../build_web)
 */
const http = require('http');
const fs = require('fs');
const path = require('path');
const { WebSocketServer } = require('ws');

const PORT = Number(process.argv[2] || process.env.PORT || 8077);
const ROOT = path.resolve(process.argv[3] || process.env.WEBROOT || path.join(__dirname, '../../build_web'));
const MAX_ROOMS = 200;
const MAX_PLAYERS = 4;
const MAX_MSG = 16 * 1024;           // bytes per frame
const RATE_MSGS_PER_SEC = 400;       // relay at 120 Hz to 3 peers stays well under this
const ICE = [{ urls: ['stun:stun.l.google.com:19302', 'stun:stun.cloudflare.com:3478'] }];

const MIME = {
  '.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.wasm': 'application/wasm',
  '.json': 'application/json', '.png': 'image/png', '.ico': 'image/x-icon', '.txt': 'text/plain',
  '.css': 'text/css', '.data': 'application/octet-stream',
};

// ---- static files ----------------------------------------------------------
const server = http.createServer((req, res) => {
  let p = decodeURIComponent((req.url || '/').split('?')[0]);
  if (p.endsWith('/')) p += 'index.html';
  const file = path.join(ROOT, path.normalize(p));
  if (!file.startsWith(ROOT)) { res.writeHead(403).end(); return; }
  fs.stat(file, (err, st) => {
    if (err || !st.isFile()) { res.writeHead(404).end('not found'); return; }
    res.writeHead(200, {
      'Content-Type': MIME[path.extname(file)] || 'application/octet-stream',
      'Content-Length': st.size,
      'Cache-Control': 'no-store',
    });
    fs.createReadStream(file).pipe(res);
  });
});

// ---- lobbies ---------------------------------------------------------------
let nextClientId = 1;
const clients = new Map();   // id -> client
const rooms = new Map();     // roomId -> room

const ROOM_ALPHABET = 'ABCDEFGHJKLMNPQRSTUVWXYZ23456789';
function newRoomId() {
  for (;;) {
    let id = '';
    for (let i = 0; i < 5; i++) id += ROOM_ALPHABET[Math.floor(Math.random() * ROOM_ALPHABET.length)];
    if (!rooms.has(id)) return id;
  }
}

const clean = (s, n) => String(s == null ? '' : s).replace(/[\u0000-\u001f]/g, '').slice(0, n);

function send(c, msg) {
  if (c.ws.readyState === 1) c.ws.send(JSON.stringify(msg));
}

function roomSummary(r) {
  const host = clients.get(r.host);
  return { id: r.id, name: r.name, host: host ? host.name : '?', players: r.members.size, max: r.max, info: r.info };
}

function leaveRoom(c, why) {
  const r = c.room && rooms.get(c.room);
  c.room = null;
  if (!r) return;
  r.members.delete(c.id);
  if (r.host === c.id) {
    // The host owns the lobby (LAN-style): it closes with them.
    rooms.delete(r.id);
    for (const id of r.members) {
      const m = clients.get(id);
      if (m) { m.room = null; send(m, { t: 'room-closed', why: why || 'host left' }); }
    }
    console.log(`room ${r.id} closed (${why || 'host left'})`);
  } else {
    for (const id of r.members) {
      const m = clients.get(id);
      if (m) send(m, { t: 'peer-leave', id: c.id });
    }
  }
}

function handle(c, msg) {
  switch (msg.t) {
    case 'hello':
      c.build = clean(msg.build, 64);
      c.name = clean(msg.name, 20) || 'Agent';
      send(c, { t: 'welcome', id: c.id, ice: ICE });
      return;
    case 'list':
      send(c, { t: 'rooms', rooms: [...rooms.values()].filter((r) => r.build === c.build).map(roomSummary) });
      return;
    case 'host': {
      if (!c.build) return send(c, { t: 'error', msg: 'say hello first' });
      if (rooms.size >= MAX_ROOMS) return send(c, { t: 'error', msg: 'server full' });
      leaveRoom(c);
      const r = {
        id: newRoomId(), name: clean(msg.name, 24) || `${c.name}'s game`, host: c.id, build: c.build,
        max: Math.min(MAX_PLAYERS, Math.max(2, Number(msg.max) || MAX_PLAYERS)),
        members: new Set([c.id]), info: '',
      };
      rooms.set(r.id, r);
      c.room = r.id;
      send(c, { t: 'joined', room: roomSummary(r), you: c.id, host: c.id, peers: [] });
      console.log(`room ${r.id} "${r.name}" hosted by ${c.name}#${c.id}`);
      return;
    }
    case 'join': {
      const r = rooms.get(clean(msg.room, 8).toUpperCase());
      if (!r) return send(c, { t: 'error', msg: 'lobby not found' });
      if (r.build !== c.build) return send(c, { t: 'error', msg: 'that lobby runs a different game version' });
      if (r.members.size >= r.max) return send(c, { t: 'error', msg: 'lobby is full' });
      leaveRoom(c);
      const peers = [...r.members].map((id) => ({ id, name: clients.get(id).name }));
      r.members.add(c.id);
      c.room = r.id;
      send(c, { t: 'joined', room: roomSummary(r), you: c.id, host: r.host, peers });
      for (const p of peers) send(clients.get(p.id), { t: 'peer-join', id: c.id, name: c.name });
      return;
    }
    case 'leave':
      leaveRoom(c);
      return;
    case 'info': {
      const r = c.room && rooms.get(c.room);
      if (r && r.host === c.id) r.info = clean(msg.info, 64);
      return;
    }
    case 'signal':
    case 'relay': {
      const r = c.room && rooms.get(c.room);
      if (!r) return;
      const targets = msg.to ? [msg.to] : [...r.members].filter((id) => id !== c.id);
      for (const id of targets) {
        if (!r.members.has(id) || id === c.id) continue;   // only within the same lobby
        const m = clients.get(id);
        if (!m) continue;
        if (msg.t === 'signal') send(m, { t: 'signal', from: c.id, data: msg.data });
        else send(m, { t: 'relay', from: c.id, ch: msg.ch | 0, d: String(msg.d || '') });
      }
      return;
    }
    default:
      send(c, { t: 'error', msg: 'unknown message' });
  }
}

const wss = new WebSocketServer({ noServer: true, maxPayload: MAX_MSG });
server.on('upgrade', (req, sock, head) => {
  if ((req.url || '').split('?')[0] !== '/signal') { sock.destroy(); return; }
  wss.handleUpgrade(req, sock, head, (ws) => wss.emit('connection', ws, req));
});

wss.on('connection', (ws) => {
  const c = { id: nextClientId++, ws, name: 'Agent', build: '', room: null, tokens: RATE_MSGS_PER_SEC, last: Date.now() };
  clients.set(c.id, c);
  ws.on('message', (data, isBinary) => {
    // token bucket: a misbehaving client cannot flood a lobby
    const now = Date.now();
    c.tokens = Math.min(RATE_MSGS_PER_SEC, c.tokens + ((now - c.last) / 1000) * RATE_MSGS_PER_SEC);
    c.last = now;
    if (c.tokens < 1) return;
    c.tokens -= 1;
    if (isBinary) return;
    let msg;
    try { msg = JSON.parse(data.toString()); } catch { return; }
    if (msg && typeof msg.t === 'string') handle(c, msg);
  });
  ws.on('close', () => { leaveRoom(c, 'host disconnected'); clients.delete(c.id); });
  ws.on('error', () => {});
});

// keep idle connections alive through proxies
setInterval(() => { for (const c of clients.values()) if (c.ws.readyState === 1) c.ws.ping(); }, 25000);

server.listen(PORT, () => console.log(`gemp server on :${PORT}, serving ${ROOT}`));
