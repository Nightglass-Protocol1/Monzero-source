#!/usr/bin/env bash
# Owner runs this. Publishes the Xendris countdown pages and the exchange + ecosystem lists.
#   bash publish.sh         show the plan, ask, publish
#   bash publish.sh live    after opening: mark Xendris as live (refuses until its order book exists)
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd); SITE=$HERE/../../../website; HOST=monzero-webspace
EXPECT="exchanges/index.html ecosystem/index.html ecosystem/ecosystem.mjs ecosystem/catalog.mjs lib/catalogs.php admin/content.php index.html assets/listing/countdown.js assets/listing/countdown.css"
OLD_EX=f7d96bc833bb2e391af169bb8a7ce5782e0353ead9e65f660247230a54da8b53; OLD_ECO=6ba5c4b3757ff2066232157f958d779afd37093469aec66f8ad8ae6867a5512c
hash() { sha256sum "$1" | cut -c1-64; }
# put LOCAL REMOTE_PATH ALLOWED_HASH...: replace a live list only if nobody has edited it since
put() {
  local file=$1 path=$2; shift 2
  ssh -o BatchMode=yes "$HOST" "bash -c '
    set -euo pipefail; f=\$(ls ~/*/admin/bootstrap.php); [ \$(echo \"\$f\" | wc -l) = 1 ]; cd \"\$(dirname \"\$(dirname \"\$f\")\")\"
    now=\$(sha256sum $path | cut -c1-64); case \" $* $(hash "$file") \" in *\" \$now \"*) ;; *) echo \"$path was edited on the site since this was prepared; not touched\" >&2; exit 1;; esac
    B=~/Monzero-backups/lists-\$(date -u +%Y%m%dT%H%M%SZ); mkdir -p \$B; cp $path \$B/\$(echo $path | tr / _)
    cat > $path.new; [ \$(sha256sum $path.new | cut -c1-64) = $(hash "$file") ]; chmod 644 $path.new; mv $path.new $path; echo \"updated $path (backup \$B)\"'" < "$file"
}
if [ "${1:-}" = live ]; then
  curl -fsS -m 20 'https://xendris.com/api/public/v1/orderbook/XMZ_USDT?depth=10' 2>/dev/null | python3 -Ic 'import json,sys; t=sys.stdin.read(); b=json.loads(t) if t else {}; sys.exit(0 if b.get("bids") or b.get("asks") else 1)' \
    || { echo "Xendris does not show an open XMZ/USDT order book yet. Nothing changed."; exit 1; }
  curl -fsS -m 20 https://xendris.com/api/public/v1/assets | python3 -Ic 'import json,sys; x=json.load(sys.stdin)["XMZ"]; sys.exit(0 if x["can_deposit"] and x["can_withdraw"] else 1)' \
    || { echo "Xendris has XMZ deposits or withdrawals closed. Nothing changed."; exit 1; }
  put "$HERE/exchanges-live.json" exchanges/catalog.json "$(hash "$SITE/exchanges/catalog.json")"
  echo "Xendris is now marked Live on monzero.org/exchanges/"; exit 0
fi
PLAN=$(python3 "$HERE/../deploy.py") || { echo "$PLAN"; exit 1; }
echo "$PLAN"
for p in $(echo "$PLAN" | awk '$1=="new"||$1=="changed"{print $2}'); do
  case " $EXPECT " in *" $p "*) ;; *) echo "STOP: $p was not meant to change. Nothing published."; exit 1;; esac
done
read -rp "Publish these files and the two lists? Type yes: " a; [ "$a" = yes ] || { echo "Nothing published."; exit 1; }
python3 "$HERE/../deploy.py" --apply
put "$SITE/exchanges/catalog.json" exchanges/catalog.json "$OLD_EX"
put "$SITE/ecosystem/catalog.json" ecosystem/catalog.json "$OLD_ECO"
echo "Done: https://monzero.org/ecosystem/"
