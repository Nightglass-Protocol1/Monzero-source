<?php
declare(strict_types=1);
// Sealed mail for the link between the DEX page on a computer and the Monzero Wallet app on a phone
// (dex-link-remote.js, "monzero-dex-link/1"). The page may only fetch its own origin (CSP), so this
// forwards its mailbox reads and writes to ONE of the open DEX relays (/v1/mail, unchanged relays).
// Nothing here is trusted: every message is end-to-end sealed between the page and the app; a relay
// (or this script) sees two random mailbox ids and sealed bytes. Relays come from
// monzero-private/dex-status.php, like relay.php.
//
//   GET  ?what=relay                      -> {"relay": "https://relay1.example.org"} (the first that answers)
//   GET  ?relay=<base>&to=0x<64>&since=N  -> the relay's {"to", "mail": [{"at", "sealed"}]}
//   POST ?relay=<base>  {"to","sealed"}   -> the relay's {"to", "kept": true}
//
// All writes from this site reach the relays from one address (theirs allow 120 per minute per
// address), so each visitor gets a small share and the site a ceiling below the relay's.
header('Content-Type: application/json; charset=utf-8');
header('X-Content-Type-Options: nosniff');
header('Cache-Control: no-store');

const MAIL_READS_PER_MINUTE = 90;     // a page polls every 2.5 s
const MAIL_WRITES_PER_MINUTE = 20;    // a page writes only when the user acts, and a keepalive every 2 min
const SITE_WRITES_PER_MINUTE = 100;   // below a relay's 120 per address
const MAX_SEALED_HEX = 32768;         // 16 KB: requests from the page are small

function mailFail(int $code, string $why): never {
    http_response_code($code);
    echo json_encode(['error' => $why]);
    exit;
}

function mailRelays(): array {
    $d = getenv('MONZERO_PRIVATE_DIR');
    $dir = is_string($d) && $d !== '' ? $d : dirname(__DIR__, 2) . '/monzero-private';
    $path = $dir . '/dex-status.php';
    if (!is_file($path) || is_link($path)) return [];
    $o = (static fn() => require $path)();
    if (!is_array($o) || !isset($o['relays']) || !is_array($o['relays'])) return [];
    return array_values(array_map(static fn($u) => rtrim($u, '/'), array_filter($o['relays'], static fn($u) =>
        is_string($u) && strlen($u) <= 200 && preg_match('#^https?://[A-Za-z0-9.\-]+(:\d{1,5})?(/[A-Za-z0-9._\-/]*)?$#', $u))));
}

// Counts per key and minute in the temp folder (flock); false when over the limit
function mailAllow(string $key, int $limit): bool {
    $dir = sys_get_temp_dir() . '/monzero-dex-mail';
    if (!is_dir($dir)) @mkdir($dir, 0700, true);
    $f = @fopen($dir . '/' . hash('sha256', $key) . '.cnt', 'c+');
    if (!$f) return true;
    flock($f, LOCK_EX);
    $minute = intdiv(time(), 60);
    [$at, $n] = array_map('intval', explode(' ', trim((string)stream_get_contents($f)) . ' 0 0'));
    $n = $at === $minute ? $n + 1 : 1;
    ftruncate($f, 0); rewind($f); fwrite($f, $minute . ' ' . $n);
    flock($f, LOCK_UN); fclose($f);
    return $n <= $limit;
}

function mailCall(string $url, ?string $post): array {
    $ch = curl_init($url);
    $opts = [
        CURLOPT_RETURNTRANSFER => true,
        CURLOPT_CONNECTTIMEOUT => 3,
        CURLOPT_TIMEOUT => 8,
        CURLOPT_FOLLOWLOCATION => false,
        CURLOPT_PROTOCOLS => CURLPROTO_HTTP | CURLPROTO_HTTPS,
        CURLOPT_USERAGENT => 'monzero.org-dex-link',
        CURLOPT_MAXFILESIZE => 4 * 1024 * 1024,
    ];
    if ($post !== null) $opts += [CURLOPT_POST => true, CURLOPT_POSTFIELDS => $post, CURLOPT_HTTPHEADER => ['Content-Type: application/json']];
    curl_setopt_array($ch, $opts);
    $body = curl_exec($ch);
    $code = (int)curl_getinfo($ch, CURLINFO_RESPONSE_CODE);
    curl_close($ch);
    return [$code, is_string($body) ? $body : ''];
}

// Only this site's own pages: another site must not use it to write to the relays
$site = $_SERVER['HTTP_SEC_FETCH_SITE'] ?? '';
if ($site !== '' && $site !== 'same-origin') mailFail(403, 'same-origin only');
$origin = $_SERVER['HTTP_ORIGIN'] ?? '';
$host = (string)($_SERVER['HTTP_HOST'] ?? '');
if ($origin !== '' && $origin !== 'null' && parse_url($origin, PHP_URL_HOST) . (parse_url($origin, PHP_URL_PORT) ? ':' . parse_url($origin, PHP_URL_PORT) : '') !== $host) mailFail(403, 'same-origin only');

$relays = mailRelays();
if (!$relays) mailFail(503, 'no relay');
$ip = (string)($_SERVER['REMOTE_ADDR'] ?? '');
$method = $_SERVER['REQUEST_METHOD'] ?? 'GET';

if ($method === 'GET' && ($_GET['what'] ?? '') === 'relay') {
    $cache = sys_get_temp_dir() . '/monzero-dex-mail-relay.json';
    if (is_file($cache) && time() - filemtime($cache) < 60) { readfile($cache); exit; }
    foreach ($relays as $base) {
        [$code, $body] = mailCall($base . '/v1/info', null);
        if ($code !== 200 || !is_array(json_decode($body, true))) continue;
        $out = json_encode(['relay' => $base], JSON_UNESCAPED_SLASHES);
        @file_put_contents($cache . '.tmp', $out) && @rename($cache . '.tmp', $cache);
        echo $out;
        exit;
    }
    mailFail(503, 'no relay answered');
}

$relay = rtrim((string)($_GET['relay'] ?? ''), '/');
if (!in_array($relay, $relays, true)) mailFail(400, 'unknown relay');

if ($method === 'GET') {
    $to = (string)($_GET['to'] ?? '');
    if (!preg_match('/^0x[0-9a-f]{64}$/', $to)) mailFail(400, 'to');
    $since = max(0, (int)($_GET['since'] ?? 0));
    if (!mailAllow('r ' . $ip, MAIL_READS_PER_MINUTE)) mailFail(429, 'too many reads; slow down');
    [$code, $body] = mailCall($relay . '/v1/mail?' . http_build_query(['to' => $to, 'since' => $since]), null);
    $data = json_decode($body, true);
    if ($code !== 200 || !is_array($data) || !isset($data['mail']) || !is_array($data['mail'])) mailFail(502, 'the relay did not answer');
    echo json_encode(['to' => $to, 'mail' => array_values(array_filter($data['mail'], static fn($m) =>
        is_array($m) && is_int($m['at'] ?? null) && is_string($m['sealed'] ?? null)))], JSON_UNESCAPED_SLASHES);
    exit;
}

if ($method !== 'POST') mailFail(405, 'GET or POST');
$len = (int)($_SERVER['CONTENT_LENGTH'] ?? 0);
if ($len <= 0 || $len > MAX_SEALED_HEX + 200) mailFail(413, 'too large');
$in = json_decode((string)file_get_contents('php://input', false, null, 0, MAX_SEALED_HEX + 200), true);
if (!is_array($in) || count($in) !== 2) mailFail(400, 'body');
$to = $in['to'] ?? '';
$sealed = $in['sealed'] ?? '';
if (!is_string($to) || !preg_match('/^0x[0-9a-f]{64}$/', $to)) mailFail(400, 'to');
if (!is_string($sealed) || !preg_match('/^0x(?:[0-9a-f]{2}){48,}$/', $sealed) || strlen($sealed) > MAX_SEALED_HEX + 2) mailFail(400, 'sealed');
if (!mailAllow('w ' . $ip, MAIL_WRITES_PER_MINUTE)) mailFail(429, 'too many messages; wait a minute');
if (!mailAllow('site ' . $relay, SITE_WRITES_PER_MINUTE)) mailFail(429, 'the link is busy; try again in a minute');
[$code, $body] = mailCall($relay . '/v1/mail', json_encode(['to' => $to, 'sealed' => $sealed], JSON_UNESCAPED_SLASHES));
$data = json_decode($body, true);
if ($code !== 200 || !is_array($data)) mailFail($code === 429 ? 429 : 502, $code === 429 ? 'the relay is busy; try again in a minute' : 'the relay did not take the message');
echo json_encode(['to' => $to, 'kept' => ($data['kept'] ?? false) === true]);
