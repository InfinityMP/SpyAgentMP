#!/usr/bin/env bash
# One-time setup of a fresh Ubuntu (24.04+) host for the browser build, run ON
# the host as root, from a copy of deploy/web/server/:
#
#   CF_TOKEN=<Cloudflare API token with DNS edit on the zone> \
#     ./provision.sh <domain> [<allowed ipv4>...]
#
# - Node 22 (Ubuntu's own nodejs package), nginx, certbot + its Cloudflare plugin
# - /opt/gemp (server) and /opt/gemp/www (page files); deploy.sh fills them
# - gemp-server.service, the nginx TLS site, a Let's Encrypt certificate by
#   DNS-01 (so port 80 never has to open). The token is used once and deleted,
#   so renewal is manual: rerun the certbot line before the expiry.
# - ufw: 443 from the given IPv4s only, or from anywhere when none are given.
#   A cloud firewall (Vultr's, for one) in front must allow the same.
# Untested as a whole script: it is the steps the original host was set up
# with by hand, in order.
set -euo pipefail

DOMAIN="${1:?usage: CF_TOKEN=... provision.sh <domain> [allowed ipv4...]}"
shift
ALLOW=("$@")
HERE="$(cd "$(dirname "$0")" && pwd)"
: "${CF_TOKEN:?set CF_TOKEN (Cloudflare API token, DNS edit) for the certificate}"

export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq nodejs nginx python3-certbot-dns-cloudflare >/dev/null
node --version

mkdir -p /opt/gemp/www

# certificate by DNS-01: the token lives on disk only for this call
umask 077
printf 'dns_cloudflare_api_token = %s\n' "$CF_TOKEN" > /root/cf-certbot.ini
certbot certonly -n --agree-tos --register-unsafely-without-email \
  --dns-cloudflare --dns-cloudflare-credentials /root/cf-certbot.ini \
  --dns-cloudflare-propagation-seconds 20 -d "$DOMAIN"
shred -u /root/cf-certbot.ini
umask 022

install -m 644 "$HERE/gemp-server.service" /etc/systemd/system/gemp-server.service
sed "s/DOMAIN/$DOMAIN/g" "$HERE/nginx-site.conf" > /etc/nginx/sites-available/gemp
ln -sf /etc/nginx/sites-available/gemp /etc/nginx/sites-enabled/gemp
rm -f /etc/nginx/sites-enabled/default      # nothing on port 80
nginx -t
systemctl daemon-reload
systemctl enable --now nginx gemp-server
systemctl reload nginx

if command -v ufw >/dev/null && ufw status | grep -q "Status: active"; then
  if ((${#ALLOW[@]})); then
    for ip in "${ALLOW[@]}"; do ufw allow proto tcp from "$ip" to any port 443 comment gemp_https; done
  else
    ufw allow 443/tcp comment gemp_https
  fi
  ufw status | grep 443
else
  echo "!! ufw is not active: restrict 443 in the cloud firewall instead"
fi
echo ">> provisioned $DOMAIN - now run deploy.sh from the repository"
