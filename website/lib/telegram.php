<?php
declare(strict_types=1);
// Telegram alerts for pool miners. People message the bot privately with /watch <address>; the
// site checks the pool API (on each node check-in, at most every 5 minutes) and messages them when
// workers go offline, hashrate drops sharply or a payout is sent. It stores the chat ID and the
// watched addresses until /stop. Without ~/monzero-private/telegram-config.php everything is off.
if (realpath($_SERVER['SCRIPT_FILENAME'] ?? '') === __FILE__) { http_response_code(404); exit; }
require_once __DIR__ . '/xmz-address.php';
require_once __DIR__ . '/telegram-otc.php';

const TG_MAX_PER_CHAT = 5;
const TG_MAX_TOTAL = 5000;
const TG_CHECK_SECONDS = 300;
const TG_DEFAULT_DROP = 50;      // percent below the usual hashrate
const TG_DEFAULT_OFFLINE = 20;   // minutes with no hashrate
const TG_HELP = "Monzero pool alerts\n\n/watch ADDRESS [name] - alerts for a pool address (up to 5)\n/list - what you watch\n/stop ADDRESS or /stop all - stop alerts and delete the address\n/drop PERCENT - alert when hashrate falls this far below usual (10-90, now %d%%)\n/offline MINUTES - alert after this long with no hashrate (10-240, now %d)\n/offers - live offers on the Monzero DEX\n/supply - circulating and total XMZ\n/rate - new XMZ per block and per day\n\nThe website keeps this chat ID and the addresses you watch until you /stop. Alerts are best effort; the pool's own page is authoritative.";

function tgPrivateDir(): string { $d = getenv('MONZERO_PRIVATE_DIR'); return is_string($d) && $d !== '' ? $d : dirname(__DIR__, 2) . '/monzero-private'; }

function tgConfig(): ?array {
    $path = tgPrivateDir() . '/telegram-config.php';
    $c = is_file($path) && !is_link($path) ? (static fn() => require $path)() : null;
    if (!is_array($c) || !is_string($c['bot_token'] ?? null) || !preg_match('/\A\d{5,15}:[A-Za-z0-9_-]{30,60}\z/', $c['bot_token'])
        || !is_string($c['webhook_secret'] ?? null) || !preg_match('/\A[A-Za-z0-9_-]{32,256}\z/', $c['webhook_secret'])) return null;
    return ['bot_token' => $c['bot_token'], 'webhook_secret' => $c['webhook_secret'], 'bot_username' => is_string($c['bot_username'] ?? null) ? $c['bot_username'] : '',
        'api' => is_string($c['api'] ?? null) ? $c['api'] : 'https://api.telegram.org', 'pool_api' => is_string($c['pool_api'] ?? null) ? $c['pool_api'] : 'https://pool.monzero.org/api/miner',
        // Optional public feed: the community group or channel (@name or numeric id) the bot posts to.
        'feed_chat' => is_string($c['feed_chat'] ?? null) && preg_match('/\A(@[A-Za-z][A-Za-z0-9_]{4,31}|-?\d{5,20})\z/', $c['feed_chat']) ? $c['feed_chat'] : null,
        // Join requests for this group receive a one-time private Verify button.
        'verify_chat' => is_string($c['verify_chat'] ?? null) && preg_match('/\A(@[A-Za-z][A-Za-z0-9_]{4,31}|-?\d{5,20})\z/', $c['verify_chat']) ? $c['verify_chat'] : '@MonzeroOfficial',
        'feed_pin' => ($c['feed_pin'] ?? true) === true,
        'feed_pool_hours' => is_int($c['feed_pool_hours'] ?? null) && $c['feed_pool_hours'] >= 0 && $c['feed_pool_hours'] <= 168 ? $c['feed_pool_hours'] : 24,
        // Major news to the group: stories covered by at least this many outlets (0 = off), capped per day.
        'feed_news_min_outlets' => is_int($c['feed_news_min_outlets'] ?? null) && $c['feed_news_min_outlets'] >= 0 && $c['feed_news_min_outlets'] <= 30 ? $c['feed_news_min_outlets'] : 4,
        'feed_news_daily_max' => is_int($c['feed_news_daily_max'] ?? null) && $c['feed_news_daily_max'] >= 1 && $c['feed_news_daily_max'] <= 50 ? $c['feed_news_daily_max'] : 12,
        // Open DEX offers to the group: a summary every this many hours, only while offers are open (0 = off).
        'feed_dex_hours' => is_int($c['feed_dex_hours'] ?? null) && $c['feed_dex_hours'] >= 0 && $c['feed_dex_hours'] <= 168 ? $c['feed_dex_hours'] : 1,
        // OTC in the official group (verify_chat): /sell and /buy cards that settle on the DEX, and the filter
        // that removes free-form "selling XMZ, DM me" posts and mutes names that pass for staff.
        'otc_board' => ($c['otc_board'] ?? true) === true,
        'otc_filter' => ($c['otc_filter'] ?? true) === true,
        // Finished DEX trades to the feed as they happen (off unless set: the hourly DEX post was turned off 2026-11-30).
        'feed_dex_fills' => ($c['feed_dex_fills'] ?? false) === true,
        'supply_api' => is_string($c['supply_api'] ?? null) ? $c['supply_api'] : 'https://monzero.org/api/v1/supply/',
        'pool_stats' => is_string($c['pool_stats'] ?? null) ? $c['pool_stats'] : 'https://pool.monzero.org/api/stats'];
}

function tgDb(): PDO {
    static $db = null;
    if ($db) return $db;
    $path = tgPrivateDir() . '/telegram.sqlite';
    if (!is_dir(dirname($path))) @mkdir(dirname($path), 0700, true);
    $new = !file_exists($path);
    $db = new PDO('sqlite:' . $path, null, null, [PDO::ATTR_ERRMODE => PDO::ERRMODE_EXCEPTION, PDO::ATTR_DEFAULT_FETCH_MODE => PDO::FETCH_ASSOC]);
    if ($new) @chmod($path, 0600);
    $db->exec('PRAGMA busy_timeout = 5000;');
    $version = (int)$db->query('PRAGMA user_version')->fetchColumn();
    if ($version < 1) {
        $db->exec(<<<'SQL'
            BEGIN;
            CREATE TABLE chats (chat_id INTEGER PRIMARY KEY, drop_percent INTEGER NOT NULL, offline_minutes INTEGER NOT NULL, created_at INTEGER NOT NULL);
            CREATE TABLE watches (chat_id INTEGER NOT NULL REFERENCES chats(chat_id), address TEXT NOT NULL, name TEXT NOT NULL, state TEXT NOT NULL DEFAULT '{}', created_at INTEGER NOT NULL, PRIMARY KEY (chat_id, address));
            CREATE TABLE meta (key TEXT PRIMARY KEY, value TEXT NOT NULL);
            CREATE TABLE verifications (token_hash TEXT PRIMARY KEY, chat_id INTEGER NOT NULL, user_id INTEGER NOT NULL, created_at INTEGER NOT NULL, expires_at INTEGER NOT NULL, used_at INTEGER);
            PRAGMA user_version = 1;
            COMMIT;
        SQL);
    }
    if ($version < 2) {
        $db->exec('CREATE TABLE IF NOT EXISTS verifications (token_hash TEXT PRIMARY KEY, chat_id INTEGER NOT NULL, user_id INTEGER NOT NULL, created_at INTEGER NOT NULL, expires_at INTEGER NOT NULL, used_at INTEGER); PRAGMA user_version = 2;');
    }
    if ($version < 3) {
        $db->exec('CREATE TABLE IF NOT EXISTS warns (chat_id INTEGER NOT NULL, user_id INTEGER NOT NULL, count INTEGER NOT NULL DEFAULT 0, updated_at INTEGER NOT NULL, PRIMARY KEY (chat_id, user_id)); PRAGMA user_version = 3;');
    }
    if ($version < 4) {
        $db->exec('CREATE TABLE IF NOT EXISTS otc_cards (chat_id INTEGER NOT NULL, user_id INTEGER NOT NULL, message_id INTEGER NOT NULL, side TEXT NOT NULL, coin TEXT NOT NULL, xmz TEXT NOT NULL, price TEXT NOT NULL, created_at INTEGER NOT NULL, expires_at INTEGER NOT NULL, PRIMARY KEY (chat_id, user_id));'
            . ' CREATE TABLE IF NOT EXISTS otc_notices (chat_id INTEGER NOT NULL, user_id INTEGER NOT NULL, at INTEGER NOT NULL, PRIMARY KEY (chat_id, user_id)); PRAGMA user_version = 4;');
    }
    return $db;
}

function tgApi(array $config, string $method, array $params): ?array {
    // Link previews (the site's banner card under a message) are off unless a caller asks for one.
    // Telegram's current switch is link_preview_options; the older disable_web_page_preview is
    // sent in its place, never beside it.
    if ($method === 'sendMessage') {
        $params['link_preview_options'] = ['is_disabled' => ($params['disable_web_page_preview'] ?? true) !== false];
        unset($params['disable_web_page_preview']);
    }
    $context = stream_context_create(['http' => ['method' => 'POST', 'header' => 'Content-Type: application/json', 'timeout' => 8, 'ignore_errors' => true,
        'content' => json_encode($params, JSON_UNESCAPED_UNICODE)]]);
    $body = @file_get_contents(rtrim($config['api'], '/') . '/bot' . $config['bot_token'] . '/' . $method, false, $context, 0, 1048576);
    $data = is_string($body) ? json_decode($body, true) : null;
    return is_array($data) ? $data : null;
}

// $thread: the forum topic to answer in (a group with topics); a topic that is gone falls back to General.
function tgSend(array $config, int $chat, string $text, ?int $thread = null): bool {
    $params = ['chat_id' => $chat, 'text' => mb_substr($text, 0, 3500), 'disable_web_page_preview' => true];
    $r = tgApi($config, 'sendMessage', $thread ? $params + ['message_thread_id' => $thread] : $params);
    if ($thread && ($r['ok'] ?? false) !== true) $r = tgApi($config, 'sendMessage', $params);
    if (($r['ok'] ?? false) !== true && in_array($r['error_code'] ?? 0, [403, 400], true)) {
        // Blocked or deleted chat: forget it.
        tgDb()->prepare('DELETE FROM watches WHERE chat_id = ?')->execute([$chat]);
        tgDb()->prepare('DELETE FROM chats WHERE chat_id = ?')->execute([$chat]);
    }
    return ($r['ok'] ?? false) === true;
}

function tgChat(int $chat): array {
    $db = tgDb();
    $db->prepare('INSERT OR IGNORE INTO chats (chat_id, drop_percent, offline_minutes, created_at) VALUES (?, ?, ?, ?)')->execute([$chat, TG_DEFAULT_DROP, TG_DEFAULT_OFFLINE, time()]);
    $stmt = $db->prepare('SELECT * FROM chats WHERE chat_id = ?');
    $stmt->execute([$chat]);
    return $stmt->fetch();
}

function tgMeta(string $key, ?string $value = null): ?string {
    $db = tgDb();
    if ($value !== null) {
        $db->prepare('INSERT INTO meta (key, value) VALUES (?, ?) ON CONFLICT (key) DO UPDATE SET value = excluded.value')->execute([$key, $value]);
        return $value;
    }
    $stmt = $db->prepare('SELECT value FROM meta WHERE key = ?');
    $stmt->execute([$key]);
    $v = $stmt->fetchColumn();
    return $v === false ? null : (string)$v;
}

// Post to the public feed (community group or channel). Never includes miner addresses.
function tgFeedSend(array $config, string $text, bool $pin = false, bool $preview = false, ?int $thread = null): bool {
    if (!$config['feed_chat']) return false;
    $params = ['chat_id' => $config['feed_chat'], 'text' => mb_substr($text, 0, 3800), 'disable_web_page_preview' => !$preview];
    $r = tgApi($config, 'sendMessage', $thread ? $params + ['message_thread_id' => $thread] : $params);
    if ($thread && ($r['ok'] ?? false) !== true) $r = tgApi($config, 'sendMessage', $params);
    if (($r['ok'] ?? false) !== true) {
        tgMeta('feed_error', gmdate('Y-m-d H:i') . ' UTC: ' . mb_substr((string)($r['description'] ?? 'no answer from Telegram'), 0, 200));
        return false;
    }
    tgMeta('feed_ok', (string)time());
    if ($pin && isset($r['result']['message_id'])) tgApi($config, 'pinChatMessage', ['chat_id' => $config['feed_chat'], 'message_id' => $r['result']['message_id'], 'disable_notification' => false]);
    return true;
}

function tgFeedAnnouncementPosted(string $id): bool { $done = json_decode((string)tgMeta('feed_announcements'), true); return is_array($done) && isset($done[$id]); }

// Posts an announcement once; returns false (and posts nothing) if it was already posted.
// Recorded before sending, as for news; only a clear refusal from Telegram un-records it.
function tgFeedAnnouncement(array $config, object $post, string $site = 'https://monzero.org'): bool {
    if (!$config['feed_chat']) return false;
    $done = json_decode((string)tgMeta('feed_announcements'), true) ?: [];
    if (isset($done[$post->id])) return false;
    $done[$post->id] = time();
    tgMeta('feed_announcements', json_encode($done));
    $url = $post->url ?? null;
    $link = is_string($url) ? (str_starts_with($url, '/') ? $site . $url : $url) : $site . '/community/';
    $r = tgApi($config, 'sendMessage', ['chat_id' => $config['feed_chat'], 'text' => mb_substr("📢 {$post->title}\n\n{$post->body}\n\n$link", 0, 3800), 'disable_web_page_preview' => true]);
    if (($r['ok'] ?? false) === true) {
        tgMeta('feed_ok', (string)time());
        if ($config['feed_pin'] && isset($r['result']['message_id'])) tgApi($config, 'pinChatMessage', ['chat_id' => $config['feed_chat'], 'message_id' => $r['result']['message_id'], 'disable_notification' => false]);
        return true;
    }
    tgMeta('feed_error', gmdate('Y-m-d H:i') . ' UTC: ' . mb_substr((string)($r['description'] ?? 'no answer from Telegram; not retried, to avoid a duplicate'), 0, 200));
    if (is_array($r) && isset($r['description'])) { unset($done[$post->id]); tgMeta('feed_announcements', json_encode($done)); }
    return false;
}

// Pool update every feed_pool_hours: blocks found since the last update (from the pool's running
// total), latest height, hashrate and miner count. The first run only records a baseline.
function tgFeedPool(array $config, int $now): bool {
    if (!$config['feed_chat'] || $config['feed_pool_hours'] === 0) return false;
    $last = json_decode((string)tgMeta('feed_pool'), true);
    if (is_array($last) && $now - (int)$last['at'] < $config['feed_pool_hours'] * 3600) return false;
    $context = stream_context_create(['http' => ['timeout' => 6, 'ignore_errors' => true, 'follow_location' => 0]]);
    $stats = json_decode((string)@file_get_contents($config['pool_stats'], false, $context, 0, 4194304), true);
    $pool = $stats['pool'] ?? null;
    if (!is_array($pool) || !is_int($pool['totalBlocks'] ?? null) || !is_array($pool['blocks'] ?? null)) return false;
    $height = (int)($pool['blocks'][0]['height'] ?? 0);
    tgMeta('feed_pool', json_encode(['at' => $now, 'total' => $pool['totalBlocks'], 'height' => $height]));
    if (!is_array($last)) return false;
    $found = $pool['totalBlocks'] - (int)$last['total'];
    if ($found <= 0) return false;
    return tgFeedSend($config, tgPoolText($stats, $last, $found, $height, $now, $config['bot_username'] ?: 'Monzero_bot'));
}

// The pool update's text. totalBlocks counts shared (PPLNS) and solo blocks, so the hashrate and
// miners are both sides too (before 2026-12-09 only the shared side was shown).
function tgPoolText(array $stats, array $last, int $found, int $height, int $now, string $bot): string {
    $pool = $stats['pool'];
    $hours = max(1, (int)round(($now - (int)$last['at']) / 3600));
    $solo = ($stats['solo']['enabled'] ?? false) === true ? $stats['solo'] : [];
    $sharedRate = (float)($pool['hashrate'] ?? 0);
    $soloRate = (float)($solo['hashrate'] ?? 0);
    $rateText = static fn(float $r): string => $r >= 1e6 ? round($r / 1e6, 2) . ' MH/s' : ($r >= 1e3 ? round($r / 1e3, 1) . ' kH/s' : round($r) . ' H/s');
    $sharedMiners = (int)($pool['miners'] ?? 0);
    $soloMiners = (int)($solo['miners'] ?? 0);
    $rateLine = $solo
        ? 'Pool hashrate: ' . $rateText($sharedRate + $soloRate) . ' (shared ' . $rateText($sharedRate) . " from $sharedMiners miners, solo " . $rateText($soloRate) . " from $soloMiners)"
        : 'Pool hashrate: ' . $rateText($sharedRate) . " from $sharedMiners miners";
    $text = "⛏ Monzero pool update\n\nBlocks found in the last $hours hours: " . number_format($found) . ($height > (int)$last['height'] ? ' (heights ' . number_format((int)$last['height'] + 1) . '–' . number_format($height) . ')' : '')
        . "\n$rateLine"
        . "\n\nMine with the pool: https://pool.monzero.org/\nAlerts for your rigs: t.me/" . $bot;
    return $text;
}

// ---- New DEX offers ---------------------------------------------------------------------------
// The open relays this site reads (monzero-private/dex-status.php 'relays', as /dex/relay.php does).
function tgDexRelays(): array {
    $path = tgPrivateDir() . '/dex-status.php';
    if (!is_file($path) || is_link($path)) return [];
    $o = (static fn() => require $path)();
    if (!is_array($o) || !is_array($o['relays'] ?? null)) return [];
    return array_values(array_filter($o['relays'], static fn($u) =>
        is_string($u) && strlen($u) <= 200 && preg_match('#^https?://[A-Za-z0-9.\-]+(:\d{1,5})?(/[A-Za-z0-9._\-/]*)?$#', $u)));
}

// Makers whose offers the feed leaves out: the project's own liquidity bot (its trade accounts, from
// `liquidity_bot.py CONFIG accounts`), so its standing ladder never fills or re-triggers the feed.
function tgDexQuietMakers(): array {
    $path = tgPrivateDir() . '/dex-status.php';
    if (!is_file($path) || is_link($path)) return [];
    $o = (static fn() => require $path)();
    if (!is_array($o) || !is_array($o['quiet_makers'] ?? null)) return [];
    $out = [];
    foreach ($o['quiet_makers'] as $m) if (is_string($m) && preg_match('/\A0x[0-9a-fA-F]{40}\z/', $m)) $out[strtolower($m)] = true;
    return $out;
}

// The offers the feed may announce: everything but the quiet makers'
function tgDexAnnounced(array $listings, array $quiet): array {
    return array_values(array_filter(array_slice($listings, 0, 2000), static fn($s) =>
        is_array($s) && is_array($s['listing'] ?? null) && !isset($quiet[strtolower((string)($s['listing']['maker'] ?? ''))])));
}

// The main networks an offer is announced for: chain id => [coin, network name, decimals of its smallest unit]
const TG_DEX_CHAINS = [1 => ['ETH', 'Ethereum', 18], 56 => ['BNB', 'BNB Smart Chain', 18], 501000101 => ['SOL', 'Solana', 9]];

// A whole number of smallest units as a plain decimal ("12345", 3 places => "12.345"), at most
// $show places after the point, never in exponent form.
function tgDexAmount(int $units, int $places, int $show = 8): string {
    $whole = intdiv($units, 10 ** $places);
    $frac = rtrim(substr(str_pad((string)($units % (10 ** $places)), $places, '0', STR_PAD_LEFT), 0, $show), '0');
    return number_format($whole) . ($frac !== '' ? '.' . $frac : '');
}

// One offer as the feed shows it, or null when it is not announced (test networks, Monero pairs,
// expired, malformed or oversized amounts). Offers are maker-signed and checked by the relay.
function tgDexOffer(array $l, int $now): ?array {
    $chain = TG_DEX_CHAINS[$l['chainId'] ?? 0] ?? null;
    if (!$chain || ($l['xmzNetwork'] ?? '') !== 'mainnet' || ($l['pair'] ?? '') !== $chain[0] . '/XMZ') return null;
    if (!in_array($l['side'] ?? '', ['sell-xmz', 'buy-xmz'], true)) return null;
    if (!is_string($l['value'] ?? null) || !preg_match('/\A0x[0-9a-f]{1,15}\z/', $l['value'])) return null;
    if (!is_string($l['xmz'] ?? null) || !preg_match('/\A[1-9]\d{0,17}\z/', $l['xmz'])) return null;
    $left = (int)($l['expiresAt'] ?? 0) - $now;
    $value = (int)hexdec(substr($l['value'], 2));
    if ($left <= 0 || $value <= 0) return null;
    [$coin, , $places] = $chain;
    $xmz = (int)$l['xmz'];
    $price = ($value / 10 ** $places) / ($xmz / 1e11);   // coin per XMZ
    $selling = $l['side'] === 'sell-xmz';
    // Short on purpose: whole XMZ, the coin to 4 places, no per-XMZ price (it is all zeros)
    $line = ($selling ? '🟢 Sell ' : '🔵 Buy ') . tgDexAmount($xmz, 11, $xmz >= 100 * 10 ** 11 ? 0 : 2) . ' XMZ for ' . tgDexAmount($value, $places, 4) . " $coin"
        . ' (' . ($left >= 5400 ? round($left / 3600) . 'h' : max(1, (int)round($left / 60)) . 'm') . ')';
    // A partial offer: any part from its smallest may be taken
    if (is_string($l['minXmz'] ?? null) && preg_match('/\A[1-9]\d{0,17}\z/', $l['minXmz']) && (int)$l['minXmz'] < $xmz)
        $line .= ', from ' . tgDexAmount((int)$l['minXmz'], 11, 0) . ' XMZ';
    return ['coin' => $coin, 'selling' => $selling, 'xmz' => $xmz, 'price' => $price, 'line' => $line];
}

// The pairs whose finished trades the feed lists: pair => [coin as shown, decimals of its smallest unit]
const TG_DEX_TRADE_PAIRS = ['ETH/XMZ' => ['ETH', 18], 'BNB/XMZ' => ['BNB', 18], 'SOL/XMZ' => ['SOL', 9], 'USDT/XMZ' => ['USDT', 6], 'USDT-BSC/XMZ' => ['USDT', 18]];

// A hex amount ("0x989680") as a plain decimal with $places decimals, at most $show of them shown
// ("0.01"). In text, digit by digit: 25 USDT on BNB Smart Chain (18 decimals) is more than an int holds.
function tgDexHexAmount(string $hex, int $places, int $show = 4): ?string {
    if (!preg_match('/\A0x[0-9a-f]{1,40}\z/', $hex)) return null;
    $digits = [0];                                    // decimal digits, lowest first
    foreach (str_split(substr($hex, 2)) as $h) {
        $carry = hexdec($h);
        foreach ($digits as $i => $d) { $v = $d * 16 + $carry; $digits[$i] = $v % 10; $carry = intdiv($v, 10); }
        while ($carry > 0) { $digits[] = $carry % 10; $carry = intdiv($carry, 10); }
    }
    $text = str_pad(ltrim(implode('', array_reverse($digits)), '0'), $places + 1, '0', STR_PAD_LEFT);
    $whole = substr($text, 0, strlen($text) - $places);
    $frac = rtrim(substr(substr($text, strlen($text) - $places), 0, $show), '0');
    if (ltrim($whole, '0') === '' && $frac === '') return ltrim($text, '0') === '' ? null : '<0.' . str_repeat('0', max(0, $show - 1)) . '1';
    return preg_replace('/\B(?=(\d{3})+(?!\d))/', ',', $whole) . ($frac !== '' ? '.' . $frac : '');
}

// "5m ago", "3h ago", "2d ago"
function tgDexAgo(int $seconds): string {
    if ($seconds < 3600) return max(1, intdiv($seconds, 60)) . 'm ago';
    if ($seconds < 48 * 3600) return intdiv($seconds, 3600) . 'h ago';
    return intdiv($seconds, 86400) . 'd ago';
}

// The last finished trades as the feed shows them, newest first, at most $max lines (none: '').
// Prints come from the relay, which reads them from the chain: the coin amount of the claim and the
// XMZ of the maker-signed offer. Main-network XMZ pairs only; a trade two relays both report is
// listed once (same transaction).
function tgDexTrades(array $prints, int $now, int $max = 5): string {
    $trades = tgDexTradeList($prints, $now);
    if (!$trades) return '';
    $shown = array_slice($trades, 0, $max);
    return (count($shown) === 1 ? "Last trade\n" : 'Last ' . count($shown) . " trades\n") . implode("\n", array_column($shown, 'line')) . "\n";
}

// The finished trades as [['at', 'tx', 'line']], newest first (see tgDexTrades).
function tgDexTradeList(array $prints, int $now): array {
    $trades = []; $seen = [];
    foreach (array_slice($prints, 0, 5000) as $p) {
        if (!is_array($p)) continue;
        $pair = TG_DEX_TRADE_PAIRS[$p['pair'] ?? ''] ?? null;
        $at = $p['at'] ?? null; $tx = $p['tx'] ?? null;
        if (!$pair || !isset(TG_DEX_CHAINS[$p['chainId'] ?? 0]) || !is_int($at) || $at <= 0 || $at > $now + 600) continue;
        if (!is_string($tx) || $tx === '' || strlen($tx) > 120 || isset($seen[$tx])) continue;
        if (!is_string($p['xmz'] ?? null) || !preg_match('/\A[1-9]\d{0,17}\z/', $p['xmz'])) continue;
        $coin = is_string($p['value'] ?? null) ? tgDexHexAmount($p['value'], $pair[1]) : null;
        if ($coin === null) continue;
        $seen[$tx] = true;
        $xmz = (int)$p['xmz'];
        $trades[] = ['at' => $at, 'tx' => $tx,
            'line' => '✅ ' . tgDexAmount($xmz, 11, $xmz >= 100 * 10 ** 11 ? 0 : 2) . " XMZ for $coin {$pair[0]} · " . tgDexAgo(max(0, $now - $at))];
    }
    usort($trades, static fn($a, $b) => [$b['at'], $a['tx']] <=> [$a['at'], $b['tx']]);
    return $trades;
}

// The summary of these open offers, or null when none is one the feed announces. Per coin, XMZ
// for sale first (cheapest first), then XMZ wanted (best paying first); at most $max lines.
// `$prints`: the relay's finished trades; the last five are listed first, above the open offers.
function tgDexSummary(array $listings, int $now, int $max = 12, array $prints = []): ?string {
    $offers = [];
    foreach (array_slice($listings, 0, 2000) as $signed) {
        $o = is_array($signed) && is_array($signed['listing'] ?? null) ? tgDexOffer($signed['listing'], $now) : null;
        if ($o) $offers[] = $o;
    }
    if (!$offers) return null;
    $order = array_flip(array_column(TG_DEX_CHAINS, 0));
    usort($offers, static fn($a, $b) => [$order[$a['coin']], !$a['selling'], $a['selling'] ? $a['price'] : -$a['price']] <=> [$order[$b['coin']], !$b['selling'], $b['selling'] ? $b['price'] : -$b['price']]);
    $n = count($offers);
    $trades = tgDexTrades($prints, $now);
    $open = $n . ($n === 1 ? ' open trade' : ' open trades');
    // Without finished trades the post is as it always was
    $text = $trades === '' ? "📊 Monzero DEX: $open\n" : "📊 Monzero DEX\n\n$trades\n📋 $open\n";
    $coin = null;
    foreach (array_slice($offers, 0, $max) as $o) {
        if ($o['coin'] !== $coin) {
            $coin = $o['coin'];
            $text .= "\n$coin\n";
        }
        $text .= $o['line'] . "\n";
    }
    if ($n > $max) $text .= '+ ' . ($n - $max) . " more\n";
    $text .= "\n👉 monzero.org/dex";
    return $text;
}

// The open offers and the finished trades of the last 30 days from the first relay that answers
// (['listings' => [...], 'prints' => [...]]), or null when none does. Without $listings only the trades.
function tgDexFetch(int $now, bool $listings = true): ?array {
    $context = stream_context_create(['http' => ['timeout' => 5, 'ignore_errors' => true, 'follow_location' => 0]]);
    foreach (tgDexRelays() as $base) {
        $data = $listings ? json_decode((string)@file_get_contents(rtrim($base, '/') . '/v1/listings?partial=1', false, $context, 0, 4194304), true) : ['listings' => []];
        if (!is_array($data) || !is_array($data['listings'] ?? null)) continue;
        $done = json_decode((string)@file_get_contents(rtrim($base, '/') . '/v1/prints?since=' . ($now - 30 * 86400), false, $context, 0, 4194304), true);
        $prints = is_array($done) && is_array($done['prints'] ?? null) ? $done['prints'] : null;
        if (!$listings && $prints === null) continue;   // only the trades were asked for: try the next relay
        return ['listings' => $data['listings'], 'prints' => $prints ?? []];
    }
    return null;
}

// A summary of the open offers at most every feed_dex_hours, only while there are any, and only when
// they changed since the last summary (the same board is never posted twice). The project's own
// liquidity offers are left out. With nothing new, or no relay answering, nothing is posted.
function tgFeedDex(array $config, int $now): bool {
    if (!$config['feed_chat'] || $config['feed_dex_hours'] === 0) return false;
    if ($now - (int)tgMeta('feed_dex_at') < $config['feed_dex_hours'] * 3600 - 60) return false;
    $text = null; $board = '';
    $got = tgDexFetch($now);
    if ($got !== null) {
        $shown = tgDexAnnounced($got['listings'], tgDexQuietMakers());
        $text = tgDexSummary($shown, $now, 12, $got['prints']);
        $ids = [];
        foreach ($shown as $sl) if (tgDexOffer($sl['listing'], $now)) $ids[] = (string)($sl['listing']['id'] ?? '');
        sort($ids);
        $board = hash('sha256', implode(',', $ids));
    }
    if ($text === null || $board === (string)tgMeta('feed_dex_board')) return false;
    tgMeta('feed_dex_at', (string)$now);   // before sending: a failed send is not repeated within the hour
    tgMeta('feed_dex_board', $board);
    return tgFeedSend($config, $text);
}

// Title words used to recognise the same story (mirrors utils/news/news_collector.py tokens()).
const TG_STOP = ['a','an','and','are','as','at','be','been','but','by','for','from','has','have','how','in','into','is','it','its','new','of','on','or','over','says','that','the',
    'their','this','to','up','was','were','what','when','why','will','with','after','amid','against','about','out','more','than','first','now','could','would','may','might',
    'just','today','week','year','report','reports','news','update','live'];
const TG_ALIASES = ['btc' => 'bitcoin', 'eth' => 'ethereum', 'ether' => 'ethereum', 'xrp' => 'ripple', 'sol' => 'solana', 'etfs' => 'etf', 'doge' => 'dogecoin', 'xmr' => 'monero',
    'stablecoins' => 'stablecoin', 'exchanges' => 'exchange', 'hackers' => 'hack', 'hacked' => 'hack', 'exploit' => 'hack', 'exploited' => 'hack', "sec's" => 'sec'];

function tgTitleTokens(string $title): array {
    preg_match_all("/[a-z0-9$][a-z0-9'$.-]*[a-z0-9]|[a-z0-9]/", mb_strtolower($title), $m);
    $out = [];
    foreach ($m[0] as $w) {
        $w = trim($w, ".'");
        $w = TG_ALIASES[$w] ?? $w;
        if (strlen($w) >= 3 && !in_array($w, TG_STOP, true)) $out[$w] = true;
    }
    return array_keys($out);
}

function tgSimilarTitles(array $a, array $b): bool {
    $shared = count(array_intersect($a, $b));
    $union = count(array_unique(array_merge($a, $b))) ?: 1;
    return $shared / $union >= 0.4 || ($shared >= 4 && $shared / $union >= 0.25);
}

// Called after each news upload (under the news ingest lock, so runs never overlap): post stories
// that reached feed_news_min_outlets, at most 3 per upload and feed_news_daily_max per UTC day.
// No duplicates: a story is skipped when any of its article links, or a similar headline, was
// posted in the last 3 days. A story is recorded before sending, so a lost reply from Telegram can
// never cause a second post; only a clear refusal from Telegram un-records it. The first call only
// records the current stories so the group is not flooded with old news.
function tgFeedNews(array $config, array $news, int $now): int {
    if (!$config['feed_chat'] || $config['feed_news_min_outlets'] === 0) return 0;
    $state = json_decode((string)tgMeta('feed_news'), true);
    $fresh = !is_array($state);
    $state = is_array($state) ? $state : [];
    $state['posted'] = array_filter((array)($state['posted'] ?? []), fn($at) => is_int($at) && $at > $now - 3 * 86400);
    $state['titles'] = array_values(array_filter((array)($state['titles'] ?? []), fn($t) => is_array($t) && (int)($t['at'] ?? 0) > $now - 3 * 86400));
    if (($state['day'] ?? '') !== gmdate('Y-m-d', $now)) { $state['day'] = gmdate('Y-m-d', $now); $state['count'] = 0; }
    // By reference: an arrow function would capture (and keep saving) the state as it was here.
    $save = function () use (&$state) { tgMeta('feed_news', json_encode($state, JSON_UNESCAPED_SLASHES | JSON_UNESCAPED_UNICODE)); };
    $remember = function (array $urls, array $tokens) use (&$state, $now) {
        foreach ($urls as $u) $state['posted'][$u] = $state['posted'][$u] ?? $now;
        $state['titles'][] = ['at' => $now, 'tokens' => $tokens];
    };
    $sent = 0;
    foreach ($news['stories'] ?? [] as $story) {
        $urls = array_values(array_unique(array_merge([$story['url']], array_column($story['also'] ?? [], 'url'))));
        $tokens = tgTitleTokens((string)$story['title']);
        $known = (bool)array_intersect_key(array_flip($urls), $state['posted']);
        foreach ($state['titles'] as $t) if (!$known && tgSimilarTitles($tokens, (array)$t['tokens'])) $known = true;
        if ($known) { foreach ($urls as $u) $state['posted'][$u] = $state['posted'][$u] ?? $now; continue; }   // new articles about a posted story
        if ((int)$story['outlets'] < $config['feed_news_min_outlets']) continue;
        if ($fresh) { $remember($urls, $tokens); continue; }
        if ($sent >= 3 || $state['count'] >= $config['feed_news_daily_max']) break;
        // Record first, then send: a missing reply must not lead to a second post later.
        $remember($urls, $tokens);
        $state['count']++;
        $save();
        $text = "📰 {$story['title']}\n{$story['source']} · covered by {$story['outlets']} outlets\n{$story['url']}\n\nMore top stories: https://monzero.org/news/";
        $r = tgApi($config, 'sendMessage', ['chat_id' => $config['feed_chat'], 'text' => mb_substr($text, 0, 3800), 'disable_web_page_preview' => false]);
        if (($r['ok'] ?? false) === true) { $sent++; tgMeta('feed_ok', (string)$now); continue; }
        if (is_array($r) && isset($r['description'])) {   // Telegram clearly refused: nothing was posted, so it may be tried again
            foreach ($urls as $u) if (($state['posted'][$u] ?? null) === $now) unset($state['posted'][$u]);
            array_pop($state['titles']);
            $state['count']--;
            tgMeta('feed_error', gmdate('Y-m-d H:i') . ' UTC: ' . mb_substr((string)$r['description'], 0, 200));
        }
        break;   // stop this run on any problem; the next upload continues
    }
    $save();
    return $sent;
}

function tgShort(string $address): string { return substr($address, 0, 8) . '…' . substr($address, -6); }

const TG_VERIFY_TTL = 600;

function tgVerifyChatMatches(array $config, array $chat): bool {
    $target = $config['verify_chat'];
    if (preg_match('/\A-?\d+\z/', $target)) return (string)$chat['id'] === $target;
    return isset($chat['username']) && strcasecmp(ltrim((string)$chat['username'], '@'), ltrim($target, '@')) === 0;
}

function tgVerifyButton(array $config, array $request): void {
    $chat = $request['chat'] ?? [];
    $user = $request['from'] ?? [];
    $userId = $user['id'] ?? null;
    $chatId = $chat['id'] ?? null;
    if (!is_int($userId) || !is_int($chatId) || !tgVerifyChatMatches($config, $chat)) return;
    $token = bin2hex(random_bytes(24));
    $db = tgDb();
    $db->prepare('DELETE FROM verifications WHERE expires_at < ? OR used_at IS NOT NULL')->execute([time()]);
    $db->prepare('INSERT INTO verifications (token_hash, chat_id, user_id, created_at, expires_at) VALUES (?, ?, ?, ?, ?)')
        ->execute([hash('sha256', $token), $chatId, $userId, time(), time() + TG_VERIFY_TTL]);
    tgApi($config, 'sendMessage', ['chat_id' => $userId, 'text' => 'Tap Verify to join MonzeroOfficial. This button expires in 10 minutes.',
        'reply_markup' => ['inline_keyboard' => [[['text' => '✅ Verify', 'callback_data' => 'verify:' . $token]]]]]);
}

function tgVerifyCallback(array $config, array $query): void {
    $data = $query['data'] ?? '';
    $from = $query['from']['id'] ?? null;
    if (!is_string($data) || !preg_match('/\Averify:([a-f0-9]{48})\z/', $data) || !is_int($from)) return;
    $db = tgDb();
    $stmt = $db->prepare('SELECT rowid, chat_id, user_id FROM verifications WHERE token_hash = ? AND expires_at >= ? AND used_at IS NULL');
    $stmt->execute([hash('sha256', substr($data, 7)), time()]);
    $row = $stmt->fetch();
    $ok = is_array($row) && (int)$row['user_id'] === $from;
    if ($ok) {
        $reply = tgApi($config, 'approveChatJoinRequest', ['chat_id' => (int)$row['chat_id'], 'user_id' => $from]);
        $ok = ($reply['ok'] ?? false) === true;
        if ($ok) $db->prepare('UPDATE verifications SET used_at = ? WHERE rowid = ?')->execute([time(), $row['rowid']]);
    }
    tgApi($config, 'answerCallbackQuery', ['callback_query_id' => (string)($query['id'] ?? ''), 'text' => $ok ? 'Verified — welcome to MonzeroOfficial.' : 'This verification link is invalid or expired.', 'show_alert' => !$ok]);
    if ($ok && isset($query['message']['chat']['id'], $query['message']['message_id'])) tgApi($config, 'editMessageText', ['chat_id' => $query['message']['chat']['id'], 'message_id' => $query['message']['message_id'], 'text' => '✅ Verified. Your join request was accepted.']);
}

// Handle one webhook update; returns the reply text (or null for nothing to say).

// ---- Group moderator + info commands (the bot must be a group admin with ban/restrict/delete rights) ----

const TG_WARN_LIMIT = 3;               // auto-mute after this many warnings
const TG_WARN_MUTE_SECONDS = 86400;    // auto-mute length when the limit is hit

const TG_MODHELP = "Moderator commands (admins only; reply to the user's message)\n"
    . "/ban - ban the user\n"
    . "/kick - remove the user (they can rejoin)\n"
    . "/mute [30m|2h|1d] - mute; no time = until /unmute\n"
    . "/unmute - lift a mute\n"
    . "/warn [reason] - warn; auto-mute 24h at " . TG_WARN_LIMIT . " warns\n"
    . "/unwarn - remove one warning\n"
    . "/del - delete the replied message\n"
    . "/pin - pin the replied message\n"
    . "/tradetopic - (in a topic) OTC cards go to this topic; /tradetopic off - back to where they are asked\n\n"
    . "Info commands anyone can use: /rules /scam /faq /mining /wallet /dex /pool /explorer /security /links /price /supply /rate\n"
    . "OTC (anyone): /offers /sell /buy /cancel. Free-form buy/sell posts are deleted; names that pass for staff are muted (/unmute a false alarm).";

function tgInfoResponses(): array {
    $rules = "Monzero group rules\n\n1. Be civil. No spam, no flooding, no NSFW.\n2. No price talk, pumping or shilling other coins.\n3. No scams, fake support or fake giveaways/\"airdrops\". The only official airdrop is https://monzero.org/airdrop/\n4. No referral or invite-farming links.\n5. English in the main group so mods can moderate.\n6. Admins never DM you first.\n7. Buying or selling XMZ: only with /sell, /buy and /offers. Trades settle on the DEX from your own wallet; never send coins to a person.\n\nFull community info: https://monzero.org/community/";
    $scam = "⚠️ Stay safe\n\n- Admins and \"support\" NEVER DM you first. Anyone who does is a scammer.\n- The ONLY official airdrop is at https://monzero.org/airdrop/ and it never asks for your seed, keys or any payment. Any other \"airdrop\" is a scam.\n- There is NO Monzero token on other chains (no ETH/BSC/SOL token).\n- Never share your 25-word seed or private keys. No one needs them.\n- Only trust links to monzero.org (and its subdomains like pool.monzero.org).\n- Report scammers to the mods with /report (reply to their message).";
    $links = "Official Monzero links\n\n- Website: https://monzero.org\n- Downloads: https://monzero.org/download/\n- Web wallet: https://wallet.monzero.org\n- Mining: https://monzero.org/mining/\n- Pool: https://pool.monzero.org\n- Explorer: https://monzero.org/explorer/\n- DEX: https://monzero.org/dex/\n- Source: https://github.com/Nightglass-Protocol1/Monzero-source\n- Telegram: https://t.me/MonzeroOfficial  X: https://x.com/MonzeroXMZ\n\nAnything not under monzero.org is unofficial.";
    return [
        '/rules' => $rules,
        '/scam' => $scam, '/scams' => $scam, '/safety' => $scam,
        '/links' => $links, '/official' => $links,
        '/faq' => "FAQ: https://monzero.org/#faq\nAsk the mods if it isn't answered there.",
        '/mining' => "Mine XMZ with any CPU (RandomX).\nGuide: https://monzero.org/mining/\nPool: https://pool.monzero.org  (point XMRig at pool.monzero.org:3333, your XMZ address as the username).",
        '/pool' => "Monzero mining pool: https://pool.monzero.org\nXMRig: xmrig -o pool.monzero.org:3333 -u YOUR_XMZ_ADDRESS -p worker -a rx/0",
        '/wallet' => "Wallets: desktop, Android and web.\nDownloads: https://monzero.org/download/\nWeb wallet: https://wallet.monzero.org\nWrite your 25-word seed on paper and never share it.",
        '/dex' => "Monzero DEX (atomic swaps, no custody): https://monzero.org/dex/\nSwaps run in your own wallet: both sides get paid or both refund.\n/offers - live offers · /sell or /buy - post an OTC card",
        '/explorer' => "Block explorer: https://monzero.org/explorer/",
        '/security' => "Report security issues privately: security@monzero.org\nDetails: https://monzero.org/security/",
        '/website' => "https://monzero.org", '/site' => "https://monzero.org",
        '/price' => "XMZ trades against USDT on NoirTrade. Live price, order book and trades: https://monzero.org/markets/\n\nAnyone offering to sell you XMZ in DMs is a scammer.",
    ];
}

// /supply and /rate: live figures from the site's own supply API. "Rate" is the emission rate
// (new coins per block), not a price; /price covers the markets.
const TG_SUPPLY_COMMANDS = ['/supply' => 'supply', '/circulating' => 'supply', '/rate' => 'rate', '/emission' => 'rate'];

function tgSupplyReply(array $config, string $view): string {
    $context = stream_context_create(['http' => ['timeout' => 8, 'ignore_errors' => true, 'follow_location' => 0]]);
    $body = @file_get_contents($config['supply_api'], false, $context, 0, 65536);
    return tgSupplyText(is_string($body) ? json_decode($body, true) : null, $view)
        ?? "The supply figures are not available right now. Try again in a minute, or see https://monzero.org/explorer/";
}

// The message for one API answer, or null when the answer is not usable.
function tgSupplyText(mixed $answer, string $view): ?string {
    $d = is_array($answer) && ($answer['schema'] ?? null) === 'monzero-api-v1' ? ($answer['data'] ?? null) : null;
    if (!is_array($d) || !is_int($d['height'] ?? null) || $d['height'] <= 0) return null;
    foreach (['total_atomic', 'circulating_atomic'] as $k)
        if (!is_string($d[$k] ?? null) || !preg_match('/\A[1-9]\d{0,24}\z/', $d[$k])) return null;
    // Reward of the next block, before any penalty: (100,000,000 XMZ - mined so far) / 2^19, never under 3.26 XMZ
    $reward = gmp_div_q(gmp_sub('10000000000000000000', $d['total_atomic']), gmp_pow(2, 19));
    $tail = gmp_cmp($reward, '326000000000') <= 0;
    if ($tail) $reward = gmp_init('326000000000');
    $whole = static fn(string $atomic): string => number_format((int)gmp_strval(gmp_div_q($atomic, '100000000000')));   // rounded down
    $each = (float)gmp_strval($reward) / 1e11;
    $day = $each * 720;
    $block = number_format($d['height']);
    if ($view === 'supply')
        return "XMZ supply at block $block\n\nCirculating: " . $whole($d['circulating_atomic']) . " XMZ\nTotal mined: " . $whole($d['total_atomic']) . " XMZ\nMaximum: none (3.26 XMZ per block forever once the curve ends)\n\n"
            . 'New coins: about ' . number_format($each, 2) . ' XMZ per block, ' . number_format($day) . " XMZ per day\n\nCirculating leaves out the newest 60 blocks' rewards, which are still locked.\nNo premine, no ICO: every coin was mined.";
    return "XMZ emission rate at block $block\n\nPer block: about " . number_format($each, 2) . " XMZ (one block every 2 minutes)\nPer day: about " . number_format($day) . ' XMZ, '
        . number_format($day / ((float)$d['total_atomic'] / 1e11) * 100, 2) . "% of the total mined so far\n\n"
        . ($tail ? 'The reward has reached its floor and stays at 3.26 XMZ per block.' : 'The reward falls a little with every block until it reaches 3.26 XMZ, then stays there.');
}

function tgUserName(array $u): string {
    $n = trim((string)($u['first_name'] ?? '') . ' ' . (string)($u['last_name'] ?? ''));
    if ($n === '' && is_string($u['username'] ?? null)) $n = '@' . $u['username'];
    return $n !== '' ? mb_substr($n, 0, 40) : 'the user';
}

function tgIsGroupAdmin(array $config, int $chat, int $user): bool {
    if ($user <= 0) return false;
    $r = tgApi($config, 'getChatMember', ['chat_id' => $chat, 'user_id' => $user]);
    $status = $r['result']['status'] ?? '';
    return $status === 'creator' || $status === 'administrator';
}

function tgMuteDuration(string $s): array {   // [untilUnix, label]; untilUnix 0 = until /unmute
    if (preg_match('/\A(\d{1,4})\s*([mhdw])\z/i', trim($s), $m)) {
        $mult = ['m' => 60, 'h' => 3600, 'd' => 86400, 'w' => 604800][strtolower($m[2])];
        $sec = max(60, min(366 * 86400, (int)$m[1] * $mult));
        return [time() + $sec, $m[1] . strtolower($m[2])];
    }
    return [0, 'until a mod unmutes them'];
}

function tgMutePerms(bool $allow): array {
    $k = ['can_send_messages', 'can_send_audios', 'can_send_documents', 'can_send_photos', 'can_send_videos',
        'can_send_video_notes', 'can_send_voice_notes', 'can_send_polls', 'can_send_other_messages', 'can_add_web_page_previews'];
    return array_fill_keys($k, $allow);
}

function tgGroupHandle(array $config, array $message): ?string {
    $chat = (int)$message['chat']['id'];
    // Joins: a name that passes for staff is muted at the door
    if (is_array($message['new_chat_members'] ?? null)) {
        $notes = [];
        foreach (array_slice($message['new_chat_members'], 0, 20) as $u) if (is_array($u) && ($n = tgOtcCheckName($config, $chat, $u)) !== null) $notes[] = $n;
        return $notes ? implode("\n\n", $notes) : null;
    }
    $text = trim((string)($message['text'] ?? ''));
    if ($text === '' || $text[0] !== '/') return tgOtcModerate($config, $message);
    $chat = (int)$message['chat']['id'];
    $parts = preg_split('/\s+/', $text, 2) ?: [''];
    $command = strtolower((string)preg_replace('/@.*\z/', '', $parts[0]));
    $arg = trim($parts[1] ?? '');
    $fromId = is_int($message['from']['id'] ?? null) ? (int)$message['from']['id'] : 0;

    if ($command === '/help' || $command === '/start' || $command === '/commands') return TG_MODHELP;
    if (in_array($command, ['/sell', '/buy', '/cancel', '/offers'], true)) return tgOtcCommand($config, $message, $command, $arg);
    $info = tgInfoResponses();
    if (isset($info[$command])) return $info[$command];
    if (isset(TG_SUPPLY_COMMANDS[$command])) return tgSupplyReply($config, TG_SUPPLY_COMMANDS[$command]);

    // /report: any member can flag a message to the mods
    if ($command === '/report') {
        $r = $message['reply_to_message'] ?? null;
        if (!is_array($r)) return 'Reply to the message you want to report with /report.';
        return '🚩 Reported to the moderators. Thanks - never DM anyone your seed or keys.';
    }

    $mod = ['/ban', '/kick', '/mute', '/unmute', '/warn', '/unwarn', '/del', '/pin', '/modhelp', '/tradetopic'];
    if (!in_array($command, $mod, true)) return null;                 // ignore unknown group commands
    if (!tgIsGroupAdmin($config, $chat, $fromId)) return null;        // non-admins: ignore silently

    if ($command === '/modhelp') return TG_MODHELP;
    if ($command === '/tradetopic') return tgOtcSetTopic($config, $message, $arg);

    $reply = $message['reply_to_message'] ?? null;
    if ($command === '/del') {
        if (is_array($reply) && is_int($reply['message_id'] ?? null)) tgApi($config, 'deleteMessage', ['chat_id' => $chat, 'message_id' => $reply['message_id']]);
        if (is_int($message['message_id'] ?? null)) tgApi($config, 'deleteMessage', ['chat_id' => $chat, 'message_id' => $message['message_id']]);
        return null;
    }
    if ($command === '/pin') {
        if (is_array($reply) && is_int($reply['message_id'] ?? null)) { tgApi($config, 'pinChatMessage', ['chat_id' => $chat, 'message_id' => $reply['message_id'], 'disable_notification' => true]); return '📌 Pinned.'; }
        return 'Reply to a message with /pin.';
    }

    $target = (is_array($reply) && is_array($reply['from'] ?? null) && is_int($reply['from']['id'] ?? null)) ? $reply['from'] : null;
    if (!$target) return "Reply to the user's message with $command.";
    $tid = (int)$target['id'];
    $name = tgUserName($target);
    if (($target['is_bot'] ?? false) === true) return "I won't act on a bot.";
    if (tgIsGroupAdmin($config, $chat, $tid)) return "$name is an admin - I won't act on them.";

    $db = tgDb();
    switch ($command) {
        case '/ban':
            tgApi($config, 'banChatMember', ['chat_id' => $chat, 'user_id' => $tid]);
            return "🔨 Banned $name." . ($arg !== '' ? " ($arg)" : '');
        case '/kick':
            tgApi($config, 'banChatMember', ['chat_id' => $chat, 'user_id' => $tid]);
            tgApi($config, 'unbanChatMember', ['chat_id' => $chat, 'user_id' => $tid, 'only_if_banned' => true]);
            return "👢 Removed $name (they can rejoin).";
        case '/mute':
            [$until, $label] = tgMuteDuration($arg);
            $p = ['chat_id' => $chat, 'user_id' => $tid, 'permissions' => tgMutePerms(false)];
            if ($until > 0) $p['until_date'] = $until;
            tgApi($config, 'restrictChatMember', $p);
            return "🔇 Muted $name $label.";
        case '/unmute':
            tgApi($config, 'restrictChatMember', ['chat_id' => $chat, 'user_id' => $tid, 'permissions' => tgMutePerms(true)]);
            return "🔈 Unmuted $name.";
        case '/unwarn':
            $db->prepare('UPDATE warns SET count = MAX(0, count - 1), updated_at = ? WHERE chat_id = ? AND user_id = ?')->execute([time(), $chat, $tid]);
            $c = $db->prepare('SELECT count FROM warns WHERE chat_id = ? AND user_id = ?'); $c->execute([$chat, $tid]);
            return "Removed a warning from $name (now " . (int)$c->fetchColumn() . "/" . TG_WARN_LIMIT . ").";
        case '/warn':
            $db->prepare('INSERT INTO warns (chat_id, user_id, count, updated_at) VALUES (?, ?, 1, ?) ON CONFLICT (chat_id, user_id) DO UPDATE SET count = count + 1, updated_at = excluded.updated_at')->execute([$chat, $tid, time()]);
            $c = $db->prepare('SELECT count FROM warns WHERE chat_id = ? AND user_id = ?'); $c->execute([$chat, $tid]);
            $count = (int)$c->fetchColumn();
            $reason = $arg !== '' ? "\nReason: " . mb_substr($arg, 0, 200) : '';
            if ($count >= TG_WARN_LIMIT) {
                tgApi($config, 'restrictChatMember', ['chat_id' => $chat, 'user_id' => $tid, 'permissions' => tgMutePerms(false), 'until_date' => time() + TG_WARN_MUTE_SECONDS]);
                $db->prepare('UPDATE warns SET count = 0, updated_at = ? WHERE chat_id = ? AND user_id = ?')->execute([time(), $chat, $tid]);
                return "⚠️ $name hit $count/" . TG_WARN_LIMIT . " warnings and is muted for 24h.$reason";
            }
            return "⚠️ Warned $name ($count/" . TG_WARN_LIMIT . ").$reason";
    }
    return null;
}

function tgHandle(array $update): ?string {
    $config = tgConfig();
    if ($config && is_array($update['chat_join_request'] ?? null)) { tgVerifyButton($config, $update['chat_join_request']); return null; }
    if ($config && is_array($update['callback_query'] ?? null)) { tgVerifyCallback($config, $update['callback_query']); return null; }
    $message = $update['message'] ?? null;
    if (!is_array($message) || !is_int($message['chat']['id'] ?? null)) return null;
    $chatType = $message['chat']['type'] ?? '';
    // Groups also see captions (a photo "selling XMZ") and joins, which carry no text
    if ($chatType === 'group' || $chatType === 'supergroup') return $config ? tgGroupHandle($config, $message) : null;
    if (!is_string($message['text'] ?? null)) return null;
    if ($chatType !== 'private') return null;
    $chat = $message['chat']['id'];
    $parts = preg_split('/\s+/', trim($message['text']), 3) ?: [''];
    $command = strtolower((string)preg_replace('/@.*\z/', '', $parts[0]));
    $db = tgDb();
    $settings = tgChat($chat);
    // Advent calendar: today's door t.me/bot?start=adv-DAY, then (the first time) the payout address as a plain reply.
    if (is_array($message['from'] ?? null) && is_int($message['from']['id'] ?? null)) {
        $advDay = $command === '/start' && preg_match('/\\Aadv-([1-9]|1[0-9]|2[0-4])\\z/', trim($parts[1] ?? ''), $adv) ? (int)$adv[1] : 0;
        $advReply = $advDay === 0 && $command !== '' && $command[0] !== '/';
        if ($advDay > 0 || $advReply) {
            require_once __DIR__ . '/advent.php';
            $from = $message['from'];
            $isMember = function (int $user) use ($config): bool {
                $verifyChat = $config['verify_chat'] ?? null;
                if (!is_string($verifyChat) || $verifyChat === '') return false;   // fail closed
                $m = tgApi($config, 'getChatMember', ['chat_id' => $verifyChat, 'user_id' => $user]);
                return in_array($m['result']['status'] ?? 'left', ['member', 'administrator', 'creator', 'restricted'], true);
            };
            if ($advDay > 0) return $config ? advStart($advDay, $from, $isMember, time()) : null;
            // A plain reply is the advent address only while an advent door waits for it and no giveaway does
            $gwWaiting = false;
            if (is_file(__DIR__ . '/giveaway.php')) { require_once __DIR__ . '/giveaway.php'; $gwWaiting = gwHasSession($from['id'], time()); }
            if (!$gwWaiting && advHasSession($from['id'], time())) return $config ? advClaim(trim($message['text']), $from, $isMember, time()) : null;
        }
    }
    // Giveaway: the link t.me/bot?start=gw-CODE, then the payout address as a plain reply (or /claim ADDRESS).
    $gwText = null;
    if ($command === '/start' && preg_match('/\\Agw-([A-Za-z0-9]{6,32})\\z/', trim($parts[1] ?? ''), $gw)) $gwText = '';
    elseif ($command === '/claim' || ($command !== '' && $command[0] !== '/')) $gwText = $command === '/claim' ? trim($parts[1] ?? '') : trim($message['text']);
    if ($gwText !== null && is_array($message['from'] ?? null) && is_int($message['from']['id'] ?? null)) {
        require_once __DIR__ . '/giveaway.php';
        $from = $message['from'];
        $isMember = function (int $user) use ($config): bool {
            $verifyChat = $config['verify_chat'] ?? null;
            if (!is_string($verifyChat) || $verifyChat === '') return false;   // fail closed
            $m = tgApi($config, 'getChatMember', ['chat_id' => $verifyChat, 'user_id' => $user]);
            return in_array($m['result']['status'] ?? 'left', ['member', 'administrator', 'creator', 'restricted'], true);
        };
        if ($gwText === '' && isset($gw)) return $config ? gwStart($gw[1], $from, $isMember, time()) : null;
        if ($command === '/claim' || gwHasSession($from['id'], time())) {
            if (!$config) return null;
            [$reply, $filled] = gwClaim($gwText, $from, $isMember, time());
            if ($filled && ($c = gwConfig())) tgFeedSend($config, "🎁 {$c['title']}: all {$c['slots']} places are claimed. Thank you everyone! Payouts of {$c['amount_xmz']} XMZ each go out shortly.");
            return $reply;
        }
    }
    // Airdrop deep link (t.me/bot?start=CODE) arrives as /start CODE.
    if ($command === '/start' && preg_match('/\\A[a-f0-9]{32}\\z/', strtolower(trim($parts[1] ?? '')))) { $command = '/airdrop'; $parts[1] = strtolower(trim($parts[1])); }
    switch ($command) {
        case '/start':
        case '/help':
            return sprintf(TG_HELP, $settings['drop_percent'], $settings['offline_minutes']);
        case '/supply':
        case '/circulating':
        case '/rate':
        case '/emission':
            return $config ? tgSupplyReply($config, TG_SUPPLY_COMMANDS[$command]) : null;
        case '/offers':
            if ($config) tgOtcSendOffers($config, $chat, time());
            return null;
        case '/sell':
        case '/buy':
            return "OTC cards are posted in the group: https://t.me/MonzeroOfficial\n\n" . TG_OTC_USAGE . "\n\nAnyone who DMs you to trade is a scammer.";
        case '/watch':
            $parsed = xmzParseAddress($parts[1] ?? '');
            if (isset($parsed['error'])) return $parsed['error'] . ' Send: /watch ADDRESS [name]';
            if ($parsed['network'] !== 'mainnet' || $parsed['kind'] === 'integrated') return 'Use your main mainnet address, the one your miner uses for the pool.';
            $given = mb_substr(trim((string)preg_replace('/[\p{Cc}\p{Cf}]/u', '', $parts[2] ?? '')), 0, 32);
            $name = $given ?: tgShort($parsed['address']);
            $count = $db->prepare('SELECT COUNT(*) FROM watches WHERE chat_id = ?');
            $count->execute([$chat]);
            $exists = $db->prepare('SELECT 1 FROM watches WHERE chat_id = ? AND address = ?');
            $exists->execute([$chat, $parsed['address']]);
            if (!$exists->fetchColumn()) {
                if ((int)$count->fetchColumn() >= TG_MAX_PER_CHAT) return 'You already watch ' . TG_MAX_PER_CHAT . ' addresses. /stop one first.';
                if ((int)$db->query('SELECT COUNT(*) FROM watches')->fetchColumn() >= TG_MAX_TOTAL) return 'Alerts are full right now. Please try again later.';
            }
            // Watching again keeps the earlier name unless a new one is given.
            $db->prepare('INSERT INTO watches (chat_id, address, name, created_at) VALUES (?, ?, ?, ?) ON CONFLICT (chat_id, address) DO UPDATE SET name = CASE WHEN ? THEN excluded.name ELSE watches.name END')
                ->execute([$chat, $parsed['address'], $name, time(), $given !== '' ? 1 : 0]);
            $current = $db->prepare('SELECT name FROM watches WHERE chat_id = ? AND address = ?');
            $current->execute([$chat, $parsed['address']]);
            $name = (string)$current->fetchColumn();
            return "Watching $name (" . tgShort($parsed['address']) . "). You will hear about offline workers, hashrate drops below {$settings['drop_percent']}% of usual and payouts.";
        case '/list':
            $rows = $db->prepare('SELECT address, name FROM watches WHERE chat_id = ? ORDER BY created_at');
            $rows->execute([$chat]);
            $list = array_map(fn($r) => '- ' . $r['name'] . ' (' . tgShort($r['address']) . ')', $rows->fetchAll());
            return $list ? "You watch:\n" . implode("\n", $list) . "\nDrop alert: {$settings['drop_percent']}%. Offline alert: {$settings['offline_minutes']} min." : 'You do not watch any address. Send /watch ADDRESS.';
        case '/stop':
            $target = $parts[1] ?? '';
            if (strtolower($target) === 'all') {
                $db->prepare('DELETE FROM watches WHERE chat_id = ?')->execute([$chat]);
                $db->prepare('DELETE FROM chats WHERE chat_id = ?')->execute([$chat]);
                return 'Stopped. This chat and all its addresses were deleted.';
            }
            $stmt = $db->prepare('DELETE FROM watches WHERE chat_id = ? AND (address = ? OR name = ?)');
            $stmt->execute([$chat, $target, $target]);
            return $stmt->rowCount() ? 'Stopped and deleted that address.' : 'Not found. Send /list to see what you watch, or /stop all.';
        case '/drop':
        case '/offline':
            $value = filter_var($parts[1] ?? null, FILTER_VALIDATE_INT);
            [$min, $max, $column] = $command === '/drop' ? [10, 90, 'drop_percent'] : [10, 240, 'offline_minutes'];
            if ($value === false || $value < $min || $value > $max) return "Send $command followed by a number from $min to $max.";
            $db->prepare("UPDATE chats SET $column = ? WHERE chat_id = ?")->execute([$value, $chat]);
            return $command === '/drop' ? "You will be alerted when hashrate falls $value% below usual." : "You will be alerted after $value minutes with no hashrate.";
        case '/airdrop':
            require_once __DIR__ . '/airdrop.php';
            $token = strtolower(trim($parts[1] ?? ''));
            if (!preg_match('/\\A[a-f0-9]{32}\\z/', $token)) return 'Send: /airdrop YOUR-CODE  (press "Verify on Telegram" on https://monzero.org/airdrop/ after you register your XMZ address).';
            if (!adLive()) return 'The airdrop is not open right now. See https://monzero.org/airdrop/';
            $pt = adParticipantByTelegramCode($token);
            if (!$pt) return 'That airdrop code has expired or is not recognised. Open https://monzero.org/airdrop/ and press "Verify on Telegram" again.';
            if (($pt['status'] ?? 'active') !== 'active') return 'This airdrop entry has been disqualified.';
            $verifyChat = $config['verify_chat'] ?? null;
            // Fail closed: without a chat to check membership against, nothing is verified.
            if (!is_string($verifyChat) || $verifyChat === '') return 'Airdrop Telegram verification is not set up yet. Please try again later.';
            {
                $m = tgApi($config, 'getChatMember', ['chat_id' => $verifyChat, 'user_id' => $chat]);
                $status = $m['result']['status'] ?? 'left';
                if (!in_array($status, ['member', 'administrator', 'creator', 'restricted'], true))
                    return 'Join https://t.me/MonzeroOfficial first, then send /airdrop ' . $token . ' again.';
            }
            $used = adDb()->prepare('SELECT 1 FROM participants WHERE telegram_id = ? AND id != ?');
            $used->execute([$chat, $pt['id']]);
            if ($used->fetchColumn()) return 'This Telegram account is already linked to another airdrop entry. One entry per Telegram account.';
            adDb()->prepare('UPDATE participants SET telegram_id = ? WHERE id = ?')->execute([$chat, $pt['id']]);
            adAward((int)$pt['id'], 'telegram');
            return 'Telegram task complete ✅ Your rewards are updated — see them at https://monzero.org/airdrop/';
        default:
            return 'Send /help to see the commands.';
    }
}

function tgPool(array $config, string $address): ?array {
    $context = stream_context_create(['http' => ['timeout' => 6, 'ignore_errors' => true, 'follow_location' => 0]]);
    $body = @file_get_contents($config['pool_api'] . '?address=' . rawurlencode($address), false, $context, 0, 1048576);
    $data = is_string($body) ? json_decode($body, true) : null;
    return is_array($data) && ($data['address'] ?? null) === $address && is_numeric($data['hashrate'] ?? null) && is_array($data['payments'] ?? null) ? $data : null;
}

function tgXmz(mixed $atomic): string { return rtrim(rtrim(number_format((float)$atomic / 1e11, 8, '.', ''), '0'), '.') . ' XMZ'; }

// Evaluate every watch; returns the number of messages sent. Rate limited unless $force.
function tgCheckAll(int $now, bool $force = false): int {
    $config = tgConfig();
    if (!$config) return 0;
    $db = tgDb();
    $last = (int)($db->query("SELECT value FROM meta WHERE key = 'checked_at'")->fetchColumn() ?: 0);
    if (!$force && $now - $last < TG_CHECK_SECONDS) return 0;
    $db->prepare("INSERT INTO meta (key, value) VALUES ('checked_at', ?) ON CONFLICT (key) DO UPDATE SET value = excluded.value")->execute([(string)$now]);
    try { tgFeedPool($config, $now); } catch (Throwable $e) { error_log('Monzero telegram feed: ' . $e->getMessage()); }
    // The automatic DEX post (open offers + last trades) is off at the owner's request (2026-11-30); /dex still answers.
    try { tgOtcExpire($config, $now); } catch (Throwable $e) { error_log('Monzero telegram otc: ' . $e->getMessage()); }
    try { tgFeedDexFills($config, $now); } catch (Throwable $e) { error_log('Monzero telegram fills: ' . $e->getMessage()); }
    $pool = [];
    $sent = 0;
    $started = microtime(true);
    foreach ($db->query('SELECT w.*, c.drop_percent, c.offline_minutes FROM watches w JOIN chats c ON c.chat_id = w.chat_id ORDER BY w.created_at')->fetchAll() as $w) {
        if (microtime(true) - $started > 45) break;   // keep the node check-in request short; the rest wait for the next run
        $stats = $pool[$w['address']] ??= tgPool($config, $w['address']);
        if (!$stats) continue;   // pool unreachable: say nothing rather than guess
        $state = json_decode($w['state'], true) ?: [];
        $rate = (float)$stats['hashrate'];
        $messages = [];
        // Payouts: announce payment txids not seen before (the first check only records them).
        $seen = $state['payments'] ?? null;
        $txids = array_column($stats['payments'], 'txid');
        if (is_array($seen)) foreach ($stats['payments'] as $p) if (is_string($p['txid'] ?? null) && !in_array($p['txid'], $seen, true))
            $messages[] = "Payout to {$w['name']}: " . tgXmz($p['amount'] ?? 0) . ' (tx ' . substr($p['txid'], 0, 16) . '…).';
        $state['payments'] = array_slice($txids, 0, 50);
        // Offline: no hashrate for the chosen minutes.
        if ($rate > 0) {
            if (!empty($state['offline_alerted'])) $messages[] = "{$w['name']} is mining again (" . round($rate) . ' H/s).';
            $state['offline_alerted'] = false;
            $state['online_at'] = $now;
            // Usual hashrate: slow moving average while online.
            $usual = (float)($state['usual'] ?? $rate);
            $threshold = $usual * (1 - $w['drop_percent'] / 100);
            if ($rate < $threshold && empty($state['drop_alerted']) && ($state['samples'] ?? 0) >= 3) {
                $messages[] = "{$w['name']} hashrate dropped to " . round($rate) . ' H/s from about ' . round($usual) . ' H/s.';
                $state['drop_alerted'] = true;
            } elseif ($rate >= $usual * 0.9 && !empty($state['drop_alerted'])) {
                $messages[] = "{$w['name']} hashrate recovered to " . round($rate) . ' H/s.';
                $state['drop_alerted'] = false;
            }
            if (empty($state['drop_alerted'])) $state['usual'] = round($usual * 0.8 + $rate * 0.2, 2);
            $state['samples'] = ($state['samples'] ?? 0) + 1;
        } elseif (isset($state['online_at']) && empty($state['offline_alerted']) && $now - (int)$state['online_at'] >= $w['offline_minutes'] * 60) {
            $messages[] = "{$w['name']} has had no hashrate on the pool for " . intdiv($now - (int)$state['online_at'], 60) . ' minutes.';
            $state['offline_alerted'] = true;
        }
        foreach ($messages as $m) if (tgSend($config, (int)$w['chat_id'], $m)) $sent++;
        $db->prepare('UPDATE watches SET state = ? WHERE chat_id = ? AND address = ?')->execute([json_encode($state), $w['chat_id'], $w['address']]);
    }
    return $sent;
}
