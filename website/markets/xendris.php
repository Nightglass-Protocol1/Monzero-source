<?php
/**
 * XMZ market price, as traded on Xendris (XMZ/USDT). The companion of xmz.php (NoirTrade), with
 * the same names for the same figures; each file speaks for one exchange only.
 *
 * Reads Xendris's public market-data API (no key) at most once a minute. Nothing is estimated: if
 * the exchange cannot be reached, the last figures are served with the time they were read, and
 * "stale" set once they are older than 15 minutes.
 *
 *   GET /markets/xendris.php
 */
header('Content-Type: application/json; charset=utf-8');
header('X-Content-Type-Options: nosniff');
header('Access-Control-Allow-Origin: *');
header('Access-Control-Allow-Methods: GET, OPTIONS');
header('Cache-Control: public, max-age=30');
if (($_SERVER['REQUEST_METHOD'] ?? 'GET') === 'OPTIONS') { http_response_code(204); exit; }

const XD_API = 'https://xendris.com/api/public/v1';
const XD_PAIR = 'XMZ_USDT';
const XD_TTL = 60;
const XD_STALE_AFTER = 900;
const XD_KEEP_TRADES = 5000;

$cacheFile = sys_get_temp_dir() . '/monzero-xmz-xendris.json';
$tradesFile = sys_get_temp_dir() . '/monzero-xmz-xendris-trades.json';
$held = is_file($cacheFile) && !is_link($cacheFile) ? json_decode((string) file_get_contents($cacheFile), true) : null;
if (!is_array($held)) { $held = null; }

function reply(array $d): void {
    $age = time() - (int) ($d['fetchedUnix'] ?? 0);
    unset($d['triedUnix']);
    echo json_encode($d + ['ageSeconds' => $age, 'stale' => $age > XD_STALE_AFTER], JSON_UNESCAPED_SLASHES);
    exit;
}
function xd(array $paths): array {
    $multi = curl_multi_init(); $all = [];
    foreach ($paths as $k => $path) {
        $ch = curl_init(XD_API . $path);
        curl_setopt_array($ch, [CURLOPT_RETURNTRANSFER => true, CURLOPT_CONNECTTIMEOUT => 4, CURLOPT_TIMEOUT => 8, CURLOPT_FOLLOWLOCATION => false,
            CURLOPT_PROTOCOLS => CURLPROTO_HTTPS, CURLOPT_USERAGENT => 'monzero.org-markets', CURLOPT_HTTPHEADER => ['Accept: application/json'], CURLOPT_MAXFILESIZE => 2097152]);
        curl_multi_add_handle($multi, $ch); $all[$k] = $ch;
    }
    do { $s = curl_multi_exec($multi, $running); if ($running) { curl_multi_select($multi, 0.5); } } while ($running && $s === CURLM_OK);
    $out = [];
    foreach ($all as $k => $ch) {
        $d = curl_getinfo($ch, CURLINFO_RESPONSE_CODE) === 200 ? json_decode((string) curl_multi_getcontent($ch), true) : null;
        $out[$k] = is_array($d) ? $d : null;
        curl_multi_remove_handle($multi, $ch); curl_close($ch);
    }
    curl_multi_close($multi);
    return $out;
}
/** A finite number above zero (or zero, if allowed), or null. */
function num(mixed $v, bool $zero = false): ?float {
    if (!is_int($v) && !is_float($v) && !(is_string($v) && preg_match('/^\d{1,20}(\.\d{1,20})?$/', $v))) { return null; }
    $v = (float) $v;
    return is_finite($v) && ($v > 0 || ($zero && $v == 0)) ? $v : null;
}

if ($held && time() - (int) ($held['triedUnix'] ?? 0) < XD_TTL) {
    if (isset($held['last'])) { reply($held); }
    http_response_code(503); echo '{"error":"The exchange could not be reached and no earlier figures are held."}'; exit;
}
$got = xd(['ticker' => '/ticker', 'book' => '/orderbook/' . XD_PAIR . '?depth=10', 'trades' => '/trades/' . XD_PAIR, 'summary' => '/summary']);
$t = $got['ticker'][XD_PAIR] ?? null;
$last = is_array($t) && empty($t['isFrozen']) ? num($t['last_price'] ?? null) : null;
if ($last === null) {   // no answer, or trading is stopped: what was read before, which goes stale
    $held = ['triedUnix' => time()] + ($held ?? []);
    @file_put_contents($cacheFile, json_encode($held), LOCK_EX);
    if (isset($held['last'])) { reply($held); }
    http_response_code(503); echo '{"error":"The exchange could not be reached and no earlier figures are held."}'; exit;
}
$levels = static function (mixed $rows, int $direction): array {
    $out = [];
    foreach (is_array($rows) ? $rows : [] as $r) {
        if (is_array($r) && ($p = num($r[0] ?? null)) !== null && ($a = num($r[1] ?? null)) !== null) { $out[] = [$p, $a]; }
    }
    usort($out, static fn($a, $b) => $direction * ($a[0] <=> $b[0]));
    return array_slice($out, 0, 10);
};
$bids = $levels($got['book']['bids'] ?? null, -1); $asks = $levels($got['book']['asks'] ?? null, 1);
$bid = $bids[0][0] ?? null; $ask = $asks[0][0] ?? null;
$day = [];
foreach (is_array($got['summary']) ? $got['summary'] : [] as $r) { if (is_array($r) && ($r['trading_pairs'] ?? null) === XD_PAIR) { $day = $r; } }

// Trades: every one we have seen is kept, so the chart does not lose its start when their list rolls over.
$known = is_file($tradesFile) && !is_link($tradesFile) ? json_decode((string) file_get_contents($tradesFile), true) : null;
if (!is_array($known)) { $known = []; }
foreach (is_array($got['trades']) ? $got['trades'] : [] as $r) {
    if (!is_array($r) || !is_int($r['trade_id'] ?? null) || !is_int($r['timestamp'] ?? null) || $r['timestamp'] <= 0) { continue; }
    $p = num($r['price'] ?? null); $x = num($r['base_volume'] ?? null); $u = num($r['quote_volume'] ?? null);
    if ($p === null || $x === null || $u === null || !in_array($r['type'] ?? null, ['buy', 'sell'], true)) { continue; }
    $known[(string) $r['trade_id']] = [$r['timestamp'], $p, $x, $u, $r['type']];
}
uksort($known, static fn($a, $b) => $known[$a][0] <=> $known[$b][0] ?: (int) $a <=> (int) $b);
if (count($known) > XD_KEEP_TRADES) { $known = array_slice($known, -XD_KEEP_TRADES, null, true); }
@file_put_contents($tradesFile, json_encode($known), LOCK_EX);
$trades = array_values($known);

// 24-hour change, worked out as in xmz.php: against the last trade made before the 24 hours began;
// none while the market is younger than that.
$ref = null;
foreach ($trades as $r) { if ($r[0] <= (time() - 86400) * 1000) { $ref = $r[1]; } }
$lastTrade = $trades ? intdiv($trades[count($trades) - 1][0], 1000) : null;
$volume = num($t['base_volume'] ?? null, true);

$payload = [
    'updated' => gmdate('c'), 'fetchedUnix' => time(),
    'exchange' => ['name' => 'Xendris', 'url' => 'https://xendris.com', 'tradeUrl' => 'https://xendris.com/trade/XMZ-USDT'],
    'pair' => 'XMZ/USDT',
    'note' => 'Last trade price of XMZ on Xendris, in USDT. One exchange; not an average of several.',
    'last' => $last, 'bid' => $bid, 'ask' => $ask,
    'spreadPercent' => $bid && $ask && $ask >= $bid ? ($ask - $bid) / (($ask + $bid) / 2) * 100 : null,
    'change24hPercent' => $ref ? ($last / $ref - 1) * 100 : null,
    'volume24hXmz' => $volume, 'volume24hUsdt' => num($t['quote_volume'] ?? null, true),
    'high24h' => $volume ? num($day['highest_price_24h'] ?? null) : null, 'low24h' => $volume ? num($day['lowest_price_24h'] ?? null) : null,
    'lastTradeAt' => $lastTrade ? gmdate('c', $lastTrade) : null,
    'book' => ['bids' => $bids, 'asks' => $asks],   // [price USDT, amount XMZ]
    'trades' => $trades,                             // [time ms, price USDT, XMZ, USDT, side], oldest first
    'triedUnix' => time(),
];
@file_put_contents($cacheFile, json_encode($payload, JSON_UNESCAPED_SLASHES), LOCK_EX);
reply($payload);
