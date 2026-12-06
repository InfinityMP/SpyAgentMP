#!/usr/bin/env bash
# Build the browser version (WebAssembly + WebGL2) into build_web/.
# Needs Docker only; no ROM (the .wasm carries no game data). Run from anywhere.
#
#   deploy/web/build.sh            # incremental
#   deploy/web/build.sh --clean    # from scratch
set -euo pipefail

REPO="$(cd "$(dirname "$0")/../.." && pwd)"
IMAGE="gemp-emsdk:7.0.1"

if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
  echo ">> building the toolchain image $IMAGE (once)"
  docker build -t "$IMAGE" - < "$REPO/deploy/web/emsdk.Dockerfile"
fi
if [[ "${1:-}" == "--clean" ]]; then
  rm -rf "$REPO/build_web"
fi

docker run --rm -v "$REPO":/src -w /src "$IMAGE" bash -c '
  set -e
  [ -f build_web/CMakeCache.txt ] || emcmake cmake -B build_web -DCMAKE_BUILD_TYPE=Release -DGE_VIDEO=ON
  cmake --build build_web -j"$(nproc)"'

# The post-build step copies the page files next to the engine; list what a deploy ships.
for f in index.html net.js touch.js saves.js GEMP.js GEMP.wasm; do
  test -s "$REPO/build_web/$f" || { echo "missing build_web/$f" >&2; exit 1; }
done
echo ">> build_web ready:"
ls -la "$REPO/build_web"/{index.html,net.js,touch.js,saves.js,GEMP.js,GEMP.wasm}
