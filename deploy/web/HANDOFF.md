# GoldeneyeMP in the browser: hosting notes

For anyone hosting the browser build of GoldeneyeMP (the GoldenEye PC port),
on its own or inside another app. Everything needed to build, host and operate
it is in this folder; this document is what the scripts cannot tell you.

## What there is

| Piece | Source | What it does |
| --- | --- | --- |
| Engine | C → WebAssembly (Emscripten 7.0.1), `build_web/GEMP.{js,wasm}` | the game; ~3.7 MB `.wasm`, no game data in it |
| Page | `port/web/index.html` | boots the engine, ROM picker, IndexedDB filesystem, pointer lock |
| `port/web/net.js` | | browser side of online play: WebRTC mesh + signaling + relay |
| `port/web/touch.js` | | on-screen touch controls (phones, tablets) |
| `port/web/saves.js` | | durable saves, Save Data export / import |
| Lobby server | `net/server/server.js` (Node 22, one dependency: `ws`) | serves the page files, lists lobbies, passes WebRTC handshakes, relays packets for players who cannot connect directly |

The match runs peer to peer in deterministic lockstep; the server never runs
the game and keeps everything in memory (a restart closes open lobbies). CPU
and memory are tiny; the only real cost is relay traffic, a few KB/s per
relayed player.

Six files make a web root: `index.html net.js touch.js saves.js
GEMP.js GEMP.wasm`. Nothing else from `build_web/` belongs in
one (it holds CMake files, objects and a desktop-only shader list).

## Build, stage, deploy

```bash
deploy/web/build.sh                    # Docker only; builds the emsdk image once
deploy/web/stage.sh                    # -> deploy/web/stage/{www,server}
deploy/web/deploy.sh root@<host> <domain>
```

First time on a fresh Ubuntu host, as root on the host, from a copy of
`deploy/web/server/`:

```bash
CF_TOKEN=<Cloudflare token, DNS edit on the zone> ./provision.sh <domain> [<allowed ipv4> ...]
```

`provision.sh` installs Node 22 (Ubuntu's `nodejs`), nginx and certbot. It gets
a Let's Encrypt certificate by DNS-01, so port 80 never opens, then installs
`gemp-server.service` and the nginx site and opens 443 in ufw. The Cloudflare
token is written to disk for the certbot call and shredded after it, so
**renewal is manual** (90 days): rerun the certbot line from the script.
`provision.sh` and `deploy.sh` record the steps the live host was set up with
by hand. They were never run as scripts, so read them before the first use.

The layout the scripts produce:

| Thing | Value |
| --- | --- |
| Files | `/opt/gemp/{server.js,package.json,node_modules}`, page files in `/opt/gemp/www` |
| Service | `gemp-server` (systemd, `DynamicUser`, 256 MB cap), `node server.js 8077 /opt/gemp/www` |
| TLS | nginx on 443 → `127.0.0.1:8077`, WebSocket upgrade on every path |
| DNS | Cloudflare, an **unproxied** A record, so the host firewall sees real client addresses |
| Firewall | 443 open (or limited to given IPv4s) in ufw and any cloud firewall in front; 8077 closed |

An earlier setup used a Cloudflare Tunnel instead of nginx:
no open ports, and TLS and WebSockets came from Cloudflare. It works, but a
tunnel goes around any host-level IP allowlist, so it was removed once the ROM
went into the web root.

### Hosting it inside another app

`net.js` connects to `wss://<page host>/signal`, or `ws://` over plain HTTP.
`?signal=<url>` in the page address overrides that. An app that serves the page
itself must therefore either proxy `/signal` (with WebSocket upgrade) to a
running `server.js`, or pass `?signal=`. Other requirements:
- Serve `.wasm` as `application/wasm`.
- Send `Cache-Control: no-store` (server.js does), or version the file names.
  Players only see lobbies of the **exact same build**: the build id carries
  the compile date and time, so a stale cached page splits the lobby list.
- No cross-origin isolation headers are needed (the build uses no threads).
- Every file is fetched relative to the page, so any path prefix works.
- Browsers allow pointer lock (mouse capture) and persistent storage only on a
  secure origin: HTTPS, or `localhost`.

## The ROM

The build ships **no** game data. Each player picks their own US cart image
(`baserom.u.z64`, sha1 `abe01e4aeb033b6c0836819f549c791b26cfde83`) on the first
visit. The page stores it in that browser (IndexedDB, `/gemp/Data`) and it
never leaves the machine. The `.wasm` contains nothing of Rare's: CMake forces
`GE_ROMDATA_FALLBACK=OFF` for Emscripten.

Never put a ROM in the web root: serving it means distributing the game.
`deploy.sh` refuses to upload a stage that holds a cart image.

## Features a host app inherits

All in the page and the engine. A new host only has to serve the files.

**Touch controls** (`touch.js`, engine side `port/src/port_touch.c`):
- **Shown when:** on a coarse-pointer device or after the first touch. `?touch=1`
  forces them on, which lets a desktop mouse stand in for a finger, and
  `?touch=0` forces them off. Real mouse movement hides them on a hybrid device.
- **Gameplay:**
  - Left side: a floating Move stick; push it far up for auto-run. Above it,
    Aim (hold; the finger can slide out across the screen to move the
    crosshair), and the weapon switcher (‹ ›) above that.
  - Right side: the **fire stick**. Push it to look; a quick tap (<180 ms,
    <24 px of travel) fires one shot, and holding it still fires until release.
    Each tap is queued as its own press (60 ms down, 50 ms up). Reload, Use and
    Crouch sit around it.
  - While Aim is held, **L / R peek** toggles appear. They press C-left /
    C-right, the N64 aim-mode lean, and letting go of Aim ends the lean.
  - Dragging empty space on the right looks directly, and a quick tap there
    means Use.
- **Other screens:**
  - Front-end menus: a fixed analog stick drives the folder crosshair, plus
    A / B / Start.
  - The watch (pause) and the MP menu: a D-pad, A / B.
  - Cutscenes and death: A and Pause.
  - A tap on any menu clicks where the finger is (`input_pc.c`
    `s_PointerIsTouch`: the browser ignores pointer warps, so the menu cursor
    otherwise tracks deltas).
- **Settings** (gear button, saved in `localStorage` key `gemp.touch`): look
  sensitivity, opacity, tap-to-use.
- **Engine interface:** the page drives touch through four exports:
  `_portTouchSet(buttons, actions, x, y)`, `_portTouchLook(dx, dy)`,
  `_portTouchState()` and `_portTouchEnd()`. Input merges into player 1's pad
  like a controller, so touch works in online matches with no net code.
- **Auto-Aim:** a touch player gets Auto-Aim on by default.
  - The page sets env `GE_TOUCH=1` before `main`.
  - The engine seeds Auto-Aim on for a touch player, and the mouse's
    Auto-Aim block skips it.
  - A browser that already has settings gets the touch defaults once
    (`localStorage` `gemp.touch.defaults`). After that it is the player's to
    change.

**Saves** (`saves.js`):
- **Storage:** everything the game writes lives under `/gemp`, an IndexedDB
  filesystem (IDBFS). That covers `Data/Saves/eeprom.bin`, `gemp.ini`,
  profiles, MP stats, weapon sets and devices.
- **Persistence:**
  - The runtime's `FS.close` / `rename` / `unlink` are wrapped, so a written
    file reaches IndexedDB ~250 ms later.
  - All syncs go through one queue (IDBFS must never run two at once), and a
    5 s safety net goes through the same queue.
  - The page asks `navigator.storage.persist()`.
- **Save Data panel:** Export writes `/gemp` minus the ROM and logs as a
  `.gempsave` file. That's JSON: `{format:"gemp-save", version:1, files:{path: base64}}`.
  Import checks one, replaces those files and reloads the page.
  - Open it with **SAVE DATA** (shown while the mouse is free, and on the ROM
    screen), or from touch settings → Save data….
  - Script API: `window.GempSaves`.
- **Caveat:** Safari deletes a site's storage after 7 days without a visit
  unless the site is on the Home Screen; Export is the safety net.

**Online play** (`port/src/net/`, `port/web/net.js`, `net/server/server.js`):
- **Lockstep:** a match steps exactly one field per tick, at 60 Hz, whatever
  the frame-rate setting. Input delay is 4 ticks (67 ms), chosen by the host
  and sent in the match start, so every machine uses the same value.
- **Late input:** a tick whose input is late waits up to 4 ms within the frame
  before giving the frame up. Before that change, a slightly late input held the
  picture for a whole frame: 140 frozen frames in 10 s at 52 ms of lag, down to
  17 now. Both were measured with the loopback test below.
- **Connections:** WebRTC data channels between players, with STUN from Google
  and Cloudflare and no TURN. A pair that can't connect directly is relayed
  through the lobby server's WebSocket automatically.
- **Server limits** (top of `server.js`): 200 lobbies, 4 players, 16 KB
  messages, 400 messages/s per client.
- **Unmeasured:** a match between two real devices on different networks.

## Testing without a phone or a second player

Serve a stage locally (`node deploy/web/stage/server/server.js 8088
deploy/web/stage/www`) and open `http://localhost:8088/` with any of these:

| Address part | Effect |
| --- | --- |
| `#log` | the game's log on the page (also the online stall counter, every 10 s) |
| `?env=GE_STAGE=dam&env=GE_DIFF=0` | straight into Dam (any `GE_*` variable works this way) |
| `?touch=1` | touch controls with a mouse |
| `?env=GE_CONCMD=net loop 52;net auto 2` | an online match against a simulated player with 52 ms lag |
| `?env=GE_NETDELAY=3` | input delay in ticks (the host's pick) |
| `?env=GE_NETWAIT=0` | the in-frame wait off (the old behaviour), for A/B tests |

The page also exposes test hooks:
- **Match ticks:** `Module._portNetDebugTick()` gives the current tick, so a
  per-frame sampler can count frozen frames (a tick held over 25 ms).
- **Synthetic touches:** dispatching `PointerEvent`s (`pointerType: 'touch'`)
  on the controls drives touch.js. A `TouchEvent` on `Module.canvas` drives the
  game's own touch handling.

Display frame times don't show lockstep stutter (the browser keeps drawing at
the display rate); sample the tick.

## Known issues and next steps

- **`server.js` crashes on a file it cannot read** (an unhandled EACCES on its
  read stream). systemd restarts it, but every open lobby closes. Keep the web
  root world-readable (`stage.sh` and `deploy.sh` do); the real fix is an error
  handler on the stream.
- **Adaptive input delay:** the delay is fixed. Above ~67 ms one-way, stalls
  come back. Measure the RTT in the lobby and pick the delay from it.
- **Untested on real devices:** two-thumb touch (moving while looking), iOS
  Safari, portrait layout, haptics, and the touch tuning numbers (look speed
  2000 counts/s at full push, sensitivity 0.3°/px).
- **Desktop builds:** the Windows/Linux builds were not compiled after
  `port/src/net/net_api.c`, `net_match.c` and `port_touch.c` changed. The net
  changes are platform-neutral apart from an `#ifdef __EMSCRIPTEN__` sleep.
- **Mixed lobbies:** desktop (LAN/UDP) and browser (WebRTC) players cannot
  share one.
- **Older notes:** `docs/port/web-deploy.md`, the first handoff (LAN-verified,
  before touch, saves and the netcode changes).
