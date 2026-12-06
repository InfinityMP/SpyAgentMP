# Deploying the browser build (online play)

> **Superseded by [`deploy/web/HANDOFF.md`](../../deploy/web/HANDOFF.md)** and the
> scripts beside it (build, stage, provision, deploy), which also cover the touch
> controls, saves and the netcode changes made after this note. Kept for its
> LAN-verification notes.

Handoff notes for whoever puts GoldeneyeMP on the web. Everything below was
verified on a LAN (2026-11-30): a MacBook and a Windows PC played a
full match together in their browsers against the server described here.

## What gets deployed

One small Node process, nothing else:

| Piece | Where it comes from | What it does |
|---|---|---|
| Browser build | `build_web/` (Emscripten, below) | the game: `index.html`, `net.js`, `GEMP.js`, `GEMP.wasm` |
| Lobby server | `net/server/` (`server.js`, Node 22, one dependency: `ws`) | serves those four files, lists lobbies, passes WebRTC handshakes, relays packets for players who cannot connect directly |

The match itself runs peer to peer (WebRTC data channels between the players'
browsers, lockstep). The server never runs the game and keeps all state in
memory: a restart just closes the open lobbies. CPU and memory needs are tiny;
the only real cost is the relay fallback, a few KB/s per relayed player.

## The ROM: never on the server

The game ships with **no** game data. Each player picks their own ROM file on
their first visit; the page stores it in that browser (IndexedDB, `/gemp/Data`)
and it never leaves their machine.

- The `.wasm` carries none of Rare's data: the browser build forces
  `GE_ROMDATA_FALLBACK=OFF` (CMake refuses the other setting for Emscripten).
- Building needs no ROM either (since commit "Browser build compiles from a
  clean checkout"). Do **not** run `scripts/extract_baserom.u.sh` on the build
  machine; it is only for the desktop build.
- Never place a ROM, or anything extracted from one, in the web root. The
  server serves every file under its web root, so deploy only the four files
  listed above into a dedicated folder (see Deploy).

## Build

Toolchain used and tested: Emscripten **7.0.1** in Docker (what
`emscripten/emsdk:latest` was on 2026-11-30; pin it), with the SDL2 and
WebGL2 ports prebuilt into the image (they are otherwise fetched on the first
build, which needs network access):

```bash
docker build -t gemp-emsdk - <<'EOF'
FROM emscripten/emsdk:7.0.1
RUN embuilder build sdl2 libGL-webgl2-full_es3
EOF
```

From the repository root:

```bash
docker run --rm -v "$PWD":/src -w /src gemp-emsdk bash -c '
  emcmake cmake -B build_web -DCMAKE_BUILD_TYPE=Release -DGE_VIDEO=ON &&
  cmake --build build_web -j"$(nproc)"'
```

Output, in `build_web/`: `GEMP.js`, `GEMP.wasm` (about 3.7 MB),
plus `index.html` and `net.js` copied from `port/web/`. A warning about
`strcpy` "prototype-less function" is expected. Everything else in
`build_web/` (CMake files, objects, `Data/shaders_base.txt`, a desktop shader
warm-up list the browser never loads) stays out of the web root.

## Deploy

```bash
# the web root: the four game files only
mkdir -p /srv/gemp/www
cp build_web/{index.html,net.js,GEMP.js,GEMP.wasm} /srv/gemp/www/

# the server
cp -r net/server /srv/gemp/server
cd /srv/gemp/server && npm install --omit=dev
node server.js 8077 /srv/gemp/www        # args: [port] [webroot]; or env PORT / WEBROOT
```

Run it under whatever supervises processes on the host (systemd, or Docker:
`node:22-slim`, `--restart unless-stopped`). In Docker it runs as:

```bash
docker run -d --name gemp-server --restart unless-stopped --network host \
  -v /path/to/server-and-www:/app -w /app/net/server node:22-slim \
  sh -c 'npm install --omit=dev && exec node server.js 8077 /app/www'
```

### HTTPS is required on the internet

Put a TLS reverse proxy in front (Caddy, nginx, Traefik) and expose only 443:

- The page picks `wss://<same host>/signal` automatically when it is loaded over
  `https://` (`port/web/net.js`, `signalUrl`), so it needs no configuration.
- The proxy must forward WebSocket upgrades on `/signal`. Idle connections get a
  server ping every 25 s, so default proxy timeouts (60 s or more) are fine.
- Browsers only allow pointer lock (mouse capture) and other features on a
  secure origin; plain `http://` works only on a LAN address or localhost.

Caddy, complete config:

```
gemp.example.com {
    reverse_proxy 127.0.0.1:8077
}
```

nginx needs the usual upgrade headers on `/signal`
(`proxy_http_version 1.1; proxy_set_header Upgrade $http_upgrade;
proxy_set_header Connection "upgrade";`).

### Firewall

Inbound TCP only: 443 behind a proxy (or the server's port, 8077 by default,
without one). No UDP needs opening on the server: match traffic flows between
the players, and when it cannot, it is relayed over the same WebSocket.

On nftables, `nft -f /etc/nftables.conf` usually begins with `flush ruleset`,
which also deletes Docker's own rules: restart Docker after reloading it.

## Operational notes

- **Versions must match.** Players only see and join lobbies of the exact same
  build (the build id includes the compile date and time). After a redeploy,
  players with the old page open must reload it; nothing else is needed. Files
  are served with `Cache-Control: no-store`, so a reload always gets the new
  build.
- **No direct connection, still playable.** NAT traversal uses public STUN
  (Google, Cloudflare: `ICE` in `server.js`). When two players cannot connect
  directly, their packets go through the server's relay automatically (the log
  says "link to X is relayed"). No TURN server is needed; add one to `ICE` only
  if relay bandwidth ever becomes a problem.
- **Limits** (constants at the top of `server.js`): 200 lobbies, 4 players per
  lobby, 16 KB per message, 400 messages per second per client.
- **Logs:** the server prints one line per hosted or closed lobby. The game's
  own log is on the page: open it with `#log` at the end of the URL.
- **Debug switches** reach the game from the URL, as environment variables do on
  desktop: `?env=GE_STAGE=dam&env=GE_DIFF=0`.

## Known gaps (not blockers)

- Only tested on fast machines. In lockstep the slowest player sets the pace
  for the whole match; a weak machine stalls everyone. See "Performance" in the
  project notes: a benchmark mode and a per-lobby tick rate (120 or 60 Hz) are
  the planned answers.
- Browser mouse: one click captures the pointer (pointer lock); in menus the
  crosshair then follows the mouse's motion. Escape releases it.
- Desktop (LAN, UDP) and browser (WebRTC) players cannot share a lobby yet.
