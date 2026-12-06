#!/usr/bin/env bash
# Gather exactly what a web root may hold into deploy/web/stage/ (git-ignored):
#   www/     the six page files from build_web/ (never anything else from it)
#   server/  the lobby server (net/server) with its node_modules
#
#   deploy/web/stage.sh       # players pick their own ROM in the page
set -euo pipefail

REPO="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="$REPO/deploy/web/stage"

for f in index.html net.js touch.js saves.js GEMP.js GEMP.wasm; do
  test -s "$REPO/build_web/$f" || { echo "build_web/$f missing - run deploy/web/build.sh" >&2; exit 1; }
done

rm -rf "$OUT"
mkdir -p "$OUT/www" "$OUT/server"
cp "$REPO/build_web"/{index.html,net.js,touch.js,saves.js,GEMP.js,GEMP.wasm} "$OUT/www/"
cp "$REPO/net/server"/{server.js,package.json} "$OUT/server/"
(cd "$OUT/server" && npm install --omit=dev --no-audit --no-fund >/dev/null)

# the lobby server runs as a systemd DynamicUser: everything must be world-readable,
# or a request for an unreadable file crashes server.js (EACCES, HANDOFF.md "Known issues")
chmod -R a+rX "$OUT"
echo ">> staged in $OUT"
ls -la "$OUT/www"
