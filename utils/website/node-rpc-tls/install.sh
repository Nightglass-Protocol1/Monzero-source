#!/bin/bash
# HTTPS for node.monzero.org, so the website reads chain data over an authenticated connection.
# Run on monzero-eu, BEFORE deploying the website that uses https://node.monzero.org:
#   scp -r utils/website/node-rpc-tls monzero-eu:  &&  ssh -t monzero-eu sudo bash node-rpc-tls/install.sh
# Adds one site block to /etc/caddy/Caddyfile (a backup is kept), checks it, reloads Caddy without
# stopping the relay, and puts the old file back if anything fails. Safe to run again.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
F=${CADDYFILE:-/etc/caddy/Caddyfile}
# monzero-eu runs its own Caddy build; the packaged one cannot read its Caddyfile (rate_limit)
CADDY=${CADDY:-/usr/local/bin/caddy-ratelimit}
[ -x "$CADDY" ] || CADDY=$(command -v caddy)
RPC='{"jsonrpc":"2.0","id":0,"method":"get_info"}'
ask() { curl -fsS -m 10 -H 'Content-Type: application/json' -d "$RPC" "$1/json_rpc" | grep -q '"status": *"OK"'; }

ask http://127.0.0.1:6175 || { echo "!! the node does not answer on 127.0.0.1:6175; nothing changed" >&2; exit 1; }
if grep -q '^# BEGIN monzero node-rpc' "$F"; then
  echo "already in $F"
else
  ! grep -qE '^[^#]*node\.monzero\.org' "$F" || { echo "!! $F already has a node.monzero.org block; add the snippet by hand" >&2; exit 1; }
  B="$F.before-node-rpc-$(date -u +%Y%m%dT%H%M%SZ)"; cp -p "$F" "$B"
  restore() { cp -p "$B" "$F"; systemctl reload caddy || true; echo "!! failed; the old Caddyfile is back" >&2; exit 1; }
  { echo; cat "$HERE/Caddyfile.snippet"; } >> "$F"
  "$CADDY" validate --config "$F" --adapter caddyfile >/dev/null 2>&1 || restore
  systemctl reload caddy || restore
  echo "added (backup $B)"
fi
for _ in $(seq 30); do   # the first certificate takes a few seconds
  if ask https://node.monzero.org 2>/dev/null; then echo "ok: https://node.monzero.org answers with a valid certificate"; exit 0; fi
  sleep 2
done
echo "!! https://node.monzero.org does not answer yet (see journalctl -u caddy). Do NOT deploy the website change until it does." >&2
exit 1
