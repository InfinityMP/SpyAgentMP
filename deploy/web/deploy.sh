#!/usr/bin/env bash
# Upload deploy/web/stage/ (stage.sh) to a provisioned host and check the result.
#
#   deploy/web/deploy.sh <ssh target, e.g. root@host> <domain>
#
# - www/ replaces /opt/gemp/www (rsync --delete), server/ goes to /opt/gemp
# - restarts gemp-server only when the server code changed; page files are
#   served with Cache-Control: no-store, so a reload picks them up at once
# - compares every live file with the staged one over https
# A stage holding a cart image is refused: a ROM never goes in a web root.
set -euo pipefail

HOST="${1:?usage: deploy.sh <ssh target> <domain>}"
DOMAIN="${2:?usage: deploy.sh <ssh target> <domain>}"
STAGE="$(cd "$(dirname "$0")" && pwd)/stage"
test -d "$STAGE/www" || { echo "nothing staged - run deploy/web/stage.sh" >&2; exit 1; }

if find "$STAGE/www" -type f \( -iname '*.z64' -o -iname '*.v64' -o -iname '*.n64' \) | grep -q .; then
  echo "REFUSED: the stage holds a cart image; a ROM never goes in a web root" >&2
  exit 1
fi

before="$(ssh "$HOST" 'cat /opt/gemp/server.js /opt/gemp/package.json 2>/dev/null | sha1sum' || true)"
rsync -a --delete "$STAGE/www/" "$HOST:/opt/gemp/www/"
rsync -a "$STAGE/server/" "$HOST:/opt/gemp/"
ssh "$HOST" 'chmod -R a+rX /opt/gemp'
after="$(ssh "$HOST" 'cat /opt/gemp/server.js /opt/gemp/package.json | sha1sum')"
if [[ "$before" != "$after" ]]; then
  ssh "$HOST" 'systemctl restart gemp-server && sleep 1 && systemctl is-active gemp-server'
fi

fail=0
for f in "$STAGE"/www/*; do
  name="$(basename "$f")"
  live="$(curl -fsS "https://$DOMAIN/$name" | shasum | cut -c1-12 || echo none)"
  want="$(shasum "$f" | cut -c1-12)"
  [[ "$live" == "$want" ]] && echo "ok   $name" || { echo "DIFF $name (live $live, staged $want)"; fail=1; }
done
exit $fail
