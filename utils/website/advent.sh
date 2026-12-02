#!/bin/bash
# Monzero advent calendar prizes through the Monzero bot (website/lib/advent.php, page /advent/).
# Each day a group member with a public @handle opens that day's door and wins a random XMZ prize,
# drawn on the server, until the day's budget is used up. Run from the owner's PC:
#   bash utils/website/advent.sh open [TOTAL_XMZ] [FIRST_DAY]   # default 25000 XMZ from today (UTC) to the 24th
#   bash utils/website/advent.sh status                          # budget, given and winners per day
#   bash utils/website/advent.sh export [UPTO_DAY]               # every prize up to that day (default: yesterday)
#   bash utils/website/advent.sh close                           # stop taking claims
# Budget: TOTAL is split over FIRST_DAY..24, the 24th gets 2.5 times a normal day. What a day does
# not give away rolls over into the next day's pot, so no more than TOTAL is ever given.
# Paying (daily): export through yesterday, then airdrop_payout.py with ONE ledger for the whole
# calendar; the export holds all prizes so far and the ledger pays only what is still owed.
set -euo pipefail
WEB=${WEB_HOST:-monzero-webspace}
MODE=${1:-}
case "$MODE" in
  open)
    TOTAL=${2:-25000}; FIRST=${3:-$(date -u +%-d)}; YEAR=$(date -u +%Y)
    [[ "$TOTAL" =~ ^[0-9]+$ && "$TOTAL" -ge 100 && "$TOTAL" -le 1000000 ]] || { echo "total must be 100-1000000 XMZ"; exit 2; }
    [[ "$FIRST" =~ ^[0-9]+$ && "$FIRST" -ge 1 && "$FIRST" -le 24 ]] || { echo "first day must be 1-24"; exit 2; }
    # normal day rounded down to 10 XMZ; the 24th takes the rest (about 2.5 normal days)
    DAYS=$((25 - FIRST))
    if [ "$DAYS" -eq 1 ]; then NORMAL=0; else NORMAL=$(( (TOTAL * 10 / (10 * (DAYS - 1) + 25)) / 10 * 10 )); fi
    EVE=$((TOTAL - NORMAL * (DAYS - 1)))
    BUDGETS=""
    for d in $(seq "$FIRST" 23); do BUDGETS+="$d=$NORMAL,"; done
    BUDGETS+="24=$EVE"
    echo "Opening the $YEAR advent calendar: $TOTAL XMZ, doors $FIRST-24, $NORMAL XMZ a day, $EVE XMZ on the 24th"
    ;;
  status|close) ;;
  export)
    UPTO=${2:-$(( $(date -u +%-d) - 1 ))}
    [[ "$UPTO" =~ ^[0-9]+$ && "$UPTO" -ge 1 && "$UPTO" -le 24 ]] || { echo "export needs a day 1-24 (default: yesterday)"; exit 2; }
    ;;
  *) sed -n '2,12p' "$0"; exit 2;;
esac

remote() {   # runs PHP on the webspace with the site's advent library
  ssh -o BatchMode=yes "$WEB" "$(printf 'MODE=%q YEAR=%q BUDGETS=%q UPTO=%q bash -s' "$MODE" "${YEAR:-}" "${BUDGETS:-}" "${UPTO:-}")" <<'REMOTE'
set -euo pipefail
cd ~/monzero-private
f=$(ls ~/*/admin/bootstrap.php); [ "$(echo "$f" | wc -l)" = 1 ] || { echo "!! cannot find the document root" >&2; exit 1; }
LIB="$(dirname "$(dirname "$f")")/lib/advent.php"
[ -f "$LIB" ] || { echo "!! lib/advent.php is not on the server yet: deploy the site first" >&2; exit 1; }
umask 077
ADVLIB="$LIB" php -r '
require getenv("ADVLIB");
$f = "advent-config.php";
$c = is_file($f) ? (require $f) : [];
if (!is_array($c)) $c = [];
$mode = getenv("MODE");
$save = function (array $c) use ($f) {
  if (is_file($f)) copy($f, $f . ".bak-" . gmdate("Ymd\THis\Z"));
  file_put_contents($f . ".tmp", "<?php\n// Written by advent.sh " . gmdate("c") . "\nreturn " . var_export($c, true) . ";\n");
  chmod($f . ".tmp", 0600); rename($f . ".tmp", $f);
};
if ($mode === "open") {
  $b = [];
  foreach (explode(",", getenv("BUDGETS")) as $p) { [$d, $x] = explode("=", $p); $b[(int)$d] = (int)$x; }
  // Doors already given keep their budget (re-opening never shrinks a past day)
  foreach (($c["budgets"] ?? []) as $d => $x) if (!isset($b[$d])) $b[$d] = $x;
  ksort($b);
  $save(["enabled" => true, "year" => (int)getenv("YEAR"), "budgets" => $b, "created_at" => time()]);
  echo "open: " . array_sum($b) . " XMZ over doors " . implode(",", array_keys($b)) . "\n"; exit;
}
$a = advConfig();
if (!$a) { fwrite(STDERR, "!! the advent calendar is not set up (run: advent.sh open)\n"); exit(1); }
if ($mode === "close") { $c["enabled"] = false; $save($c); echo "closed: no more prizes\n"; exit; }
if ($mode === "export") { echo advExportCsv($a, (int)getenv("UPTO")); exit; }
$s = advPublicState(time());
echo ($a["enabled"] ? "OPEN" : "CLOSED") . "  year " . $a["year"] . "  today door " . $s["today"] . "  total budget " . $s["total"] . " XMZ\n";
$given = 0;
foreach ($s["days"] as $d) {
  if (!isset($d["given"])) { printf("  door %2d  budget %5d\n", $d["day"], $d["budget"]); continue; }
  $given += $d["given"];
  printf("  door %2d  pot %6d (own %5d)  given %5d  winners %4d\n", $d["day"], $d["budget"], $d["base"], $d["given"], $d["winners"]);
}
echo "given so far: $given XMZ\n";
'
REMOTE
}

case "$MODE" in
  export)
    DIR=~/monzero-giveaways; mkdir -p "$DIR"
    OUT="$DIR/advent-$(date -u +%Y)-upto-day$UPTO-$(date -u +%Y%m%dT%H%M%SZ).csv"
    remote > "$OUT"
    echo "Saved $(($(wc -l < "$OUT") - 1)) prizes (doors up to $UPTO) to $OUT"
    echo "Pay what is still owed (dry run first; add --send to pay). Always the SAME ledger for the whole calendar:"
    echo "  python3 $(cd "$(dirname "$0")" && pwd)/airdrop_payout.py --csv $OUT --ledger $DIR/advent-$(date -u +%Y)-ledger.jsonl --wallet-rpc http://127.0.0.1:18090 --rpc-login USER:PASS"
    ;;
  *) remote;;
esac
