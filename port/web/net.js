'use strict';
/**
 * GoldeneyeMP online play - the browser side (WebRTC mesh + signaling).
 *
 * Players connect to each other directly: every pair in a lobby (<= 4 players,
 * so <= 6 links) gets two WebRTC data channels:
 *   ctrl - reliable, ordered: lobby state, chat, settings, match start
 *   in   - unreliable, unordered: per-tick inputs (the game repeats recent
 *          frames in every packet, so a lost one costs nothing)
 * The server (net/server/server.js) only lists lobbies, passes the WebRTC
 * negotiation through, and relays a pair's packets when a direct link cannot
 * be made (strict NAT) - see RELAY_AFTER_MS.
 *
 * The game (port/src/net.c) drives this through a few EM_JS calls and polls
 * once per frame - nothing here calls into the game, which may be suspended
 * by ASYNCIFY at any moment:
 *   cmd(line)                 "connect <build> <name>" | "host <name>" | "join <id>" | "leave" | "list"
 *   nextEvent() -> string     one text event or null (see EVENTS below)
 *   send(to, ch, bytes)       to = peer id or 0 for everyone; ch 0 = ctrl, 1 = in
 *   recv() -> {from, ch, bytes} or null
 *
 * EVENTS (space-separated; names are last because they may contain spaces):
 *   welcome <myid>
 *   rooms <n>\n<id> <players> <max> <host name>|<lobby name>\n...   (one event, multi-line)
 *   joined <roomid> <myid> <hostid> <lobby name>
 *   peer <id> <name>            already in the lobby when you joined
 *   peer-join <id> <name>
 *   peer-leave <id>
 *   link <id> <direct|relay>    how the data reaches that peer now
 *   rtt <id> <ms>
 *   closed <reason>             the lobby is gone (host left / disconnected)
 *   error <message>
 */
(function () {
  const RELAY_AFTER_MS = 8000;   // a link not open by then uses the server relay
  const PING_MS = 1000;
  const IN_GAME = 1, IN_PING = 2, IN_PONG = 3;   // first byte of every 'in' message

  const events = [];
  const inbox = [];
  let ws = null, wsReady = false, pendingOut = [];
  let myId = 0, hostId = 0, roomId = '', iceServers = [];
  let hello = null;
  const peers = new Map();   // id -> {name, pc, ctrl, inp, link, cands, remoteSet, timer, rtt}

  const ev = (s) => { events.push(s); if (events.length > 4096) events.shift(); };

  function signalUrl() {
    const q = new URLSearchParams(location.search).get('signal');
    if (q) return q;
    return (location.protocol === 'https:' ? 'wss://' : 'ws://') + location.host + '/signal';
  }

  function wsSend(msg) {
    const s = JSON.stringify(msg);
    if (wsReady) ws.send(s); else pendingOut.push(s);
  }

  function connect(build, name) {
    hello = { t: 'hello', build, name };
    if (ws && ws.readyState <= 1) { wsSend(hello); return; }
    wsReady = false;
    ws = new WebSocket(signalUrl());
    ws.onopen = () => {
      wsReady = true;
      ws.send(JSON.stringify(hello));
      for (const s of pendingOut) ws.send(s);
      pendingOut = [];
    };
    ws.onclose = () => {
      wsReady = false;
      if (roomId) { dropAll(); roomId = ''; ev('closed connection to the server lost'); }
      else ev('error cannot reach the lobby server');
    };
    ws.onmessage = (e) => { let m; try { m = JSON.parse(e.data); } catch { return; } onServer(m); };
  }

  function onServer(m) {
    switch (m.t) {
      case 'welcome':
        myId = m.id; iceServers = m.ice || [];
        ev(`welcome ${myId}`);
        break;
      case 'rooms':
        ev(`rooms ${m.rooms.length}` + m.rooms.map((r) =>
          `\n${r.id} ${r.players} ${r.max} ${String(r.host).replace(/\|/g, '/')}|${r.name}`).join(''));
        break;
      case 'joined':
        dropAll();
        roomId = m.room.id; hostId = m.host; myId = m.you;
        ev(`joined ${roomId} ${myId} ${hostId} ${m.room.name}`);
        for (const p of m.peers) { ev(`peer ${p.id} ${p.name}`); addPeer(p.id, p.name, true); }
        break;
      case 'peer-join':
        ev(`peer-join ${m.id} ${m.name}`);
        addPeer(m.id, m.name, false);
        break;
      case 'peer-leave':
        dropPeer(m.id);
        ev(`peer-leave ${m.id}`);
        break;
      case 'room-closed':
        dropAll(); roomId = '';
        ev(`closed ${m.why || 'the host left'}`);
        break;
      case 'signal':
        onSignal(m.from, m.data);
        break;
      case 'relay': {
        const p = peers.get(m.from);
        if (!p) break;
        const bytes = Uint8Array.from(atob(m.d), (ch) => ch.charCodeAt(0));
        if (m.ch === 1) onIn(p, m.from, bytes); else inbox.push({ from: m.from, ch: 0, bytes });
        break;
      }
      case 'error':
        ev(`error ${m.msg}`);
        break;
    }
  }

  // ---- the mesh ---------------------------------------------------------------
  function setLink(id, p, link) {
    if (p.link === link) return;
    p.link = link;
    ev(`link ${id} ${link}`);
  }

  function wireChannel(id, p, dc) {
    dc.binaryType = 'arraybuffer';
    if (dc.label === 'ctrl') {
      p.ctrl = dc;
      dc.onmessage = (e) => inbox.push({ from: id, ch: 0, bytes: new Uint8Array(e.data) });
    } else {
      p.inp = dc;
      dc.onmessage = (e) => onIn(p, id, new Uint8Array(e.data));
    }
    dc.onopen = () => {
      if (p.ctrl && p.ctrl.readyState === 'open' && p.inp && p.inp.readyState === 'open') {
        clearTimeout(p.timer);
        setLink(id, p, 'direct');
      }
    };
    dc.onclose = () => { if (peers.get(id) === p) setLink(id, p, 'relay'); };
  }

  function addPeer(id, name, initiator) {
    dropPeer(id);
    const p = { name, pc: null, ctrl: null, inp: null, link: 'connecting', cands: [], remoteSet: false, timer: 0, rtt: -1 };
    peers.set(id, p);
    // no direct link in time (or ever): the server carries this pair's packets
    p.timer = setTimeout(() => { if (p.link !== 'direct') setLink(id, p, 'relay'); }, RELAY_AFTER_MS);
    let pc;
    try {
      pc = new RTCPeerConnection({ iceServers });
    } catch (e) {
      setLink(id, p, 'relay');
      return;
    }
    p.pc = pc;
    pc.onicecandidate = (e) => { if (e.candidate) wsSend({ t: 'signal', to: id, data: { cand: e.candidate } }); };
    pc.onconnectionstatechange = () => {
      if (pc.connectionState === 'failed' || pc.connectionState === 'closed') setLink(id, p, 'relay');
    };
    pc.ondatachannel = (e) => wireChannel(id, p, e.channel);
    if (initiator) {
      // the newcomer opens both channels and makes the offer
      wireChannel(id, p, pc.createDataChannel('ctrl', { ordered: true }));
      wireChannel(id, p, pc.createDataChannel('in', { ordered: false, maxRetransmits: 0 }));
      pc.createOffer()
        .then((o) => pc.setLocalDescription(o))
        .then(() => wsSend({ t: 'signal', to: id, data: { sdp: pc.localDescription } }))
        .catch(() => setLink(id, p, 'relay'));
    }
  }

  async function onSignal(from, data) {
    const p = peers.get(from);
    if (!p || !p.pc || !data) return;
    const pc = p.pc;
    try {
      if (data.sdp) {
        await pc.setRemoteDescription(data.sdp);
        p.remoteSet = true;
        for (const c of p.cands) await pc.addIceCandidate(c).catch(() => {});
        p.cands = [];
        if (data.sdp.type === 'offer') {
          await pc.setLocalDescription(await pc.createAnswer());
          wsSend({ t: 'signal', to: from, data: { sdp: pc.localDescription } });
        }
      } else if (data.cand) {
        if (p.remoteSet) await pc.addIceCandidate(data.cand).catch(() => {});
        else p.cands.push(data.cand);
      }
    } catch (e) {
      setLink(from, p, 'relay');
    }
  }

  function dropPeer(id) {
    const p = peers.get(id);
    if (!p) return;
    clearTimeout(p.timer);
    try { if (p.pc) p.pc.close(); } catch (e) {}
    peers.delete(id);
  }

  function dropAll() { for (const id of [...peers.keys()]) dropPeer(id); }

  function onIn(p, id, bytes) {
    if (bytes.length < 1) return;
    const kind = bytes[0];
    if (kind === IN_GAME) {
      inbox.push({ from: id, ch: 1, bytes: bytes.subarray(1) });
    } else if (kind === IN_PING) {
      const pong = bytes.slice(); pong[0] = IN_PONG;
      sendRaw(id, p, 1, pong);
    } else if (kind === IN_PONG && bytes.length >= 9) {
      const sent = new DataView(bytes.buffer, bytes.byteOffset + 1, 8).getFloat64(0, true);
      const rtt = Math.max(0, Math.round(performance.now() - sent));
      p.rtt = p.rtt < 0 ? rtt : Math.round(p.rtt * 0.7 + rtt * 0.3);
      ev(`rtt ${id} ${p.rtt}`);
    }
  }

  function b64(bytes) {
    let s = '';
    for (let i = 0; i < bytes.length; i++) s += String.fromCharCode(bytes[i]);
    return btoa(s);
  }

  function sendRaw(id, p, ch, bytes) {
    const dc = ch === 1 ? p.inp : p.ctrl;
    if (p.link === 'direct' && dc && dc.readyState === 'open') {
      try { dc.send(bytes); return; } catch (e) { /* fall through to the relay */ }
    }
    if (p.link !== 'connecting' || ch === 0) {
      // ctrl data must arrive even while a link is still being set up
      wsSend({ t: 'relay', to: id, ch, d: b64(bytes) });
    }
  }

  setInterval(() => {
    const buf = new Uint8Array(9);
    buf[0] = IN_PING;
    new DataView(buf.buffer).setFloat64(1, performance.now(), true);
    for (const [id, p] of peers) if (p.link !== 'connecting') sendRaw(id, p, 1, buf);
  }, PING_MS);

  // ---- the game's interface -------------------------------------------------
  window.GempNet = {
    cmd(line) {
      const sp = line.indexOf(' ');
      const verb = sp < 0 ? line : line.slice(0, sp);
      const rest = sp < 0 ? '' : line.slice(sp + 1);
      switch (verb) {
        case 'connect': {
          const s2 = rest.indexOf(' ');
          connect(s2 < 0 ? rest : rest.slice(0, s2), s2 < 0 ? 'Agent' : rest.slice(s2 + 1));
          return 1;
        }
        case 'host': wsSend({ t: 'host', name: rest, max: 4 }); return 1;
        case 'join': wsSend({ t: 'join', room: rest.trim() }); return 1;
        case 'list': wsSend({ t: 'list' }); return 1;
        case 'info': wsSend({ t: 'info', info: rest }); return 1;
        case 'leave': wsSend({ t: 'leave' }); dropAll(); roomId = ''; return 1;
      }
      return 0;
    },
    nextEvent() { return events.length ? events.shift() : null; },
    send(to, ch, bytes) {
      if (ch === 1) {
        const b = new Uint8Array(bytes.length + 1);
        b[0] = IN_GAME; b.set(bytes, 1);
        bytes = b;
      } else {
        bytes = bytes.slice();
      }
      if (to) { const p = peers.get(to); if (p) sendRaw(to, p, ch, bytes); }
      else for (const [id, p] of peers) sendRaw(id, p, ch, bytes);
    },
    recv() { return inbox.length ? inbox.shift() : null; },
  };
})();
