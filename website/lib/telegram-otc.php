<?php
declare(strict_types=1);
// OTC in the Telegram group without anyone holding coins. The bot never touches funds or keys:
//  - /sell and /buy post a formatted order card (one per member, 24h) whose button opens that pair on
//    the DEX, where the trade is posted or taken from the trader's own wallet and settles as an atomic
//    swap (both sides paid, or both refunded). /cancel removes the card. /offers lists the live,
//    maker-signed offers on the relays.
//  - Free-form "selling XMZ, DM me" posts are deleted and pointed at /sell and /buy (admins exempt).
//  - Members whose name passes for staff ("Monzero Support", an admin's name with look-alike letters)
//    are muted when they join or post, and the mods are told; a mod can /unmute a false alarm.
//  - Optionally (feed_dex_fills), finished DEX trades are posted to the feed as they happen.
// Required by lib/telegram.php; the pure functions (parse, card, filters) have no I/O and are tested
// by tests/website/test_telegram_otc.php.
if (realpath($_SERVER['SCRIPT_FILENAME'] ?? '') === __FILE__) { http_response_code(404); exit; }

const TG_OTC_TTL = 86400;            // a card is removed after a day
const TG_OTC_REPOST_SECONDS = 600;   // a member may replace their card every 10 minutes
const TG_OTC_MAX_CARDS = 30;         // open cards per group
const TG_OTC_NOTICE_SECONDS = 600;   // at most one "use /sell" notice per member per 10 minutes
const TG_OTC_MAX_XMZ = 1000000000;   // more than will ever be traded at once
const TG_OTC_SITE = 'https://monzero.org';

// The XMZ pairs a card may name: code => [label, DEX page anchor]. Matches MARKETS.XMZ in website/dex/dex.js.
// code => [label, DEX page anchor, short button label]
const TG_OTC_COINS = [
    'ETH' => ['ETH', '#pro-ETH', 'ETH'], 'BNB' => ['BNB', '#pro-BNB', 'BNB'], 'SOL' => ['SOL', '#pro-SOL', 'SOL'],
    'USDT' => ['USDT (Solana)', '#pro-USDT', 'USDT·SOL'], 'USDT-BSC' => ['USDT (BNB Smart Chain)', '#pro-USDT-BSC', 'USDT·BSC'],
];
const TG_OTC_ALIASES = ['ETHEREUM' => 'ETH', 'BSC' => 'BNB', 'SOLANA' => 'SOL', 'USDT-SOL' => 'USDT', 'USDTSOL' => 'USDT', 'TETHER' => 'USDT',
    'USDTBSC' => 'USDT-BSC', 'BSC-USDT' => 'USDT-BSC', 'USDT-BEP20' => 'USDT-BSC', 'BEP20' => 'USDT-BSC', 'BSC-USD' => 'USDT-BSC'];

const TG_OTC_USAGE = "Post an OTC card:\n/sell 5000 XMZ for USDT at 0.012\n/buy 2000 XMZ for SOL at 0.00009\n\n"
    . "The price is per XMZ, in the coin you name: ETH, BNB, SOL, USDT (Solana) or USDT-BSC.\n"
    . "Your card stays 24h; /cancel removes it. /offers shows the live offers on the DEX.";

const TG_OTC_SAFETY = "⚠️ Settle ONLY on the Monzero DEX: post or take the offer in your own wallet. "
    . "Never send coins to a person, never trade in DMs. Admins never act as escrow.";

// "5,000.50" => "5000.5"; null unless a plain positive decimal with at most $places decimals.
function tgOtcDecimal(string $s, int $places): ?string {
    $s = str_replace([',', '_'], '', trim($s));
    if (!preg_match('/\A(\d{1,12})(?:\.(\d{1,' . $places . '}))?\z/', $s, $m) && !preg_match('/\A()\.(\d{1,' . $places . '})\z/', $s, $m)) return null;
    $whole = ltrim($m[1], '0'); $frac = rtrim($m[2] ?? '', '0');
    if ($whole === '' && $frac === '') return null;
    return ($whole === '' ? '0' : $whole) . ($frac !== '' ? '.' . $frac : '');
}

// "5000.5" => "5,000.5"
function tgOtcGroup(string $decimal): string {
    [$w, $f] = array_pad(explode('.', $decimal, 2), 2, '');
    return preg_replace('/\B(?=(\d{3})+(?!\d))/', ',', $w) . ($f !== '' ? '.' . $f : '');
}

function tgOtcCoin(string $s): ?string {
    $c = strtoupper(trim($s));
    $c = TG_OTC_ALIASES[$c] ?? $c;
    return isset(TG_OTC_COINS[$c]) ? $c : null;
}

// "/sell 5000 XMZ for USDT at 0.012" (also "5000 usdt 0.012", "5,000 xmz in sol @ 0.0001") =>
// ['xmz' => '5000', 'coin' => 'USDT', 'price' => '0.012'] or ['error' => text].
function tgOtcParse(string $arg): array {
    $arg = trim((string)preg_replace('/\s+/', ' ', $arg));
    if ($arg === '') return ['error' => TG_OTC_USAGE];
    if (!preg_match('/\A([\d.,_]+) ?(?:xmz )?(?:(?:for|in|to|with) )?([a-z][a-z0-9-]{1,11}) ?(?:(?:at|@|price) ?)?([\d.,_]+)(?: ?[a-z][a-z0-9-]{1,11})?(?: ?(?:per|\/|each) ?xmz| each)?\z/i', $arg, $m))
        return ['error' => "I could not read that.\n\n" . TG_OTC_USAGE];
    $xmz = tgOtcDecimal($m[1], 4);
    if ($xmz === null || (float)$xmz > TG_OTC_MAX_XMZ) return ['error' => 'The XMZ amount must be a number above 0 with at most 4 decimals, up to ' . tgOtcGroup((string)TG_OTC_MAX_XMZ) . '.'];
    $coin = tgOtcCoin($m[2]);
    if ($coin === null) return ['error' => "Name the coin you want: ETH, BNB, SOL, USDT (Solana) or USDT-BSC.\n\n" . TG_OTC_USAGE];
    $price = tgOtcDecimal($m[3], 12);
    if ($price === null || (float)$price > 1000000) return ['error' => 'The price is per XMZ, in ' . $coin . ': a number above 0 with at most 12 decimals.'];
    return ['xmz' => $xmz, 'coin' => $coin, 'price' => $price];
}

// The approximate total, shown with "≈": enough significant figures to read, never in exponent form.
function tgOtcTotal(string $xmz, string $price): string {
    $t = (float)$xmz * (float)$price;
    if ($t >= 1000) return number_format($t, 0, '.', ',');
    $places = $t >= 1 ? 4 : min(12, max(4, 3 - (int)floor(log10(max($t, 1e-12)))));
    $s = rtrim(rtrim(number_format($t, $places, '.', ''), '0'), '.');
    return $s === '0' ? '<' . number_format(10 ** -$places, $places, '.', '') : tgOtcGroup($s);
}

// A display name without control or direction characters, at most 40 characters.
function tgOtcCleanName(string $s): string {
    $s = trim((string)preg_replace('/[\p{Cc}\p{Cf}\p{Zl}\p{Zp}]+/u', '', $s));
    return preg_match('/\A.{0,40}/us', $s, $m) ? $m[0] : '';
}

function tgOtcPoster(array $user): string {
    $name = tgOtcCleanName(trim((string)($user['first_name'] ?? '') . ' ' . (string)($user['last_name'] ?? '')));
    $handle = is_string($user['username'] ?? null) && preg_match('/\A[A-Za-z0-9_]{4,32}\z/', $user['username']) ? '@' . $user['username'] : '';
    if ($name === '') return $handle !== '' ? $handle : 'a member';
    return $handle !== '' ? "$name ($handle)" : $name;
}

function tgOtcPairUrl(string $coin): string { return TG_OTC_SITE . '/dex/' . TG_OTC_COINS[$coin][1]; }

// The card as posted: [text, reply_markup].
function tgOtcCard(string $side, array $order, array $user, int $expiresAt): array {
    $label = TG_OTC_COINS[$order['coin']][0];
    $symbol = str_starts_with($order['coin'], 'USDT') ? 'USDT' : $order['coin'];
    $text = ($side === 'sell' ? '🟢 SELLING ' : '🔵 BUYING ') . tgOtcGroup($order['xmz']) . " XMZ\n"
        . 'Price: ' . tgOtcGroup($order['price']) . " $symbol per XMZ (≈ " . tgOtcTotal($order['xmz'], $order['price']) . " $symbol total)\n"
        . "Pair: XMZ/$label\n"
        . 'Posted by: ' . tgOtcPoster($user) . "\n"
        . 'Until ' . gmdate('M j, H:i', $expiresAt) . " UTC · /cancel removes it\n\n"
        . TG_OTC_SAFETY;
    $markup = ['inline_keyboard' => [
        [['text' => "📈 Open XMZ/$label on the DEX", 'url' => tgOtcPairUrl($order['coin'])]],
        [['text' => 'How a swap works', 'url' => TG_OTC_SITE . '/swaps/']],
    ]];
    return [$text, $markup];
}

// The buttons under /offers: one per XMZ pair.
function tgOtcPairButtons(): array {
    $rows = []; $row = [];
    foreach (TG_OTC_COINS as $code => [, , $short]) {
        $row[] = ['text' => 'XMZ/' . $short, 'url' => tgOtcPairUrl($code)];
        if (count($row) === 3) { $rows[] = $row; $row = []; }
    }
    if ($row) $rows[] = $row;
    return ['inline_keyboard' => $rows];
}

// ---- Look-alike text ----------------------------------------------------------------------------
// Lower-case ASCII with common look-alike letters (Cyrillic, Greek, full-width, digits for letters)
// folded, so "Monzer0 Аdmin" and "monzero admin" compare equal. Anything else becomes a space.
function tgOtcFold(string $s, bool $digits = true): string {
    static $map = null;
    $map ??= [
        'а' => 'a', 'А' => 'a', 'е' => 'e', 'Е' => 'e', 'о' => 'o', 'О' => 'o', 'р' => 'p', 'Р' => 'p', 'с' => 'c', 'С' => 'c', 'у' => 'y', 'У' => 'y',
        'х' => 'x', 'Х' => 'x', 'і' => 'i', 'І' => 'i', 'ј' => 'j', 'Ј' => 'j', 'ѕ' => 's', 'Ѕ' => 's', 'ԁ' => 'd', 'ӏ' => 'l', 'Ӏ' => 'l', 'м' => 'm',
        'М' => 'm', 'н' => 'h', 'Н' => 'h', 'т' => 't', 'Т' => 't', 'в' => 'b', 'В' => 'b', 'к' => 'k', 'К' => 'k', 'п' => 'n', 'г' => 'r', 'ԛ' => 'q', 'ԝ' => 'w',
        'α' => 'a', 'Α' => 'a', 'β' => 'b', 'Β' => 'b', 'ε' => 'e', 'Ε' => 'e', 'ι' => 'i', 'Ι' => 'i', 'κ' => 'k', 'Κ' => 'k', 'ο' => 'o', 'Ο' => 'o',
        'ρ' => 'p', 'Ρ' => 'p', 'τ' => 't', 'Τ' => 't', 'υ' => 'u', 'Υ' => 'y', 'χ' => 'x', 'Χ' => 'x', 'ν' => 'v', 'Μ' => 'm', 'Ν' => 'n', 'Ζ' => 'z', 'Η' => 'h',
        'ɑ' => 'a', 'ɡ' => 'g', 'ı' => 'i', 'ℓ' => 'l', 'Ⅰ' => 'i', 'ⅰ' => 'i',
        '0' => 'o', '1' => 'i', '3' => 'e', '4' => 'a', '5' => 's', '7' => 't', '8' => 'b', '@' => 'a', '$' => 's', '|' => 'i', '!' => 'i',
    ];
    // Full-width ASCII (Ａ..ｚ, ０..９) to ASCII
    $s = (string)preg_replace_callback('/[\x{FF01}-\x{FF5E}]/u', static fn($m) => chr(tgOtcOrd($m[0]) - 0xFEE0), $s);
    // Without $digits, a lone digit inside a word is still a letter ("S3LLING"); numbers ("2000xmz") are not
    if (!$digits) $s = (string)preg_replace(['/(?<![0-9a-z])[0-9](?![0-9a-z])|[0-9]{2,}/i'], ' ', $s);
    $s = strtolower(strtr($s, $map));
    $s = (string)preg_replace('/[^a-z]+/', ' ', $s);
    // l and i look the same in many fonts; rn passes for m
    return trim(str_replace(['l', 'rn'], ['i', 'm'], $s));
}

function tgOtcOrd(string $c): int {
    if (function_exists('mb_ord')) return (int)mb_ord($c, 'UTF-8');
    $u = unpack('N', (string)iconv('UTF-8', 'UCS-4BE', $c));
    return is_array($u) ? (int)$u[1] : 0;
}

// Staff words a member's name may not carry (folded the same way as names).
function tgOtcStaffPatterns(): array {
    static $p = null;
    return $p ??= array_map(static fn($w) => str_replace(' ', '', tgOtcFold($w)),
        ['admin', 'administrator', 'official', 'helpdesk', 'help desk', 'customer care', 'customer service', 'moderator', 'monzero team', 'monzero dev', 'xmz team', 'monzero support', 'xmz support', 'escrow']);
}

// True when a name (display name plus @username) passes for staff: it carries a staff word ("Support"
// on its own counts, "supporter" does not; "mod" only as a word), or it reads as one of the admins'
// names. $admins: [['id' => int, 'names' => [string, ...]], ...]; the member's own id is skipped.
function tgOtcLooksLikeStaff(string $name, string $username, array $admins, int $userId): bool {
    $folded = tgOtcFold($name . ' ' . $username);
    if ($folded === '') return false;
    $joined = str_replace(' ', '', $folded);
    // "...er" is a fan, not staff: "XMZ supporter"
    foreach (tgOtcStaffPatterns() as $p) if ($p !== '' && preg_match('/' . preg_quote($p, '/') . '(?!er)/', $joined)) return true;
    if (preg_match('/(\A|\s)(mod|mods|support|team)(\s|\z)/', $folded) && str_contains($joined, 'monzero')) return true;
    if (preg_match('/supp?ort(?!er)/', $joined) && preg_match('/(\A|\s)(supp?ort|suppor?t)(\s|\z)|support(team|desk|center|centre)/', $folded)) return true;
    foreach ($admins as $a) {
        if ((int)($a['id'] ?? 0) === $userId) continue;
        foreach ($a['names'] ?? [] as $n) {
            $an = str_replace(' ', '', tgOtcFold((string)$n));
            if (strlen($an) >= 5 && ($joined === $an || str_contains($joined, $an))) return true;
        }
    }
    return false;
}

// True for a free-form OTC post the group should not carry: buying or selling XMZ with an amount,
// a price or "DM me"; any "escrow" offer; "OTC" with "DM me" or a link. A question such as "where can
// I buy XMZ?" is left alone.
function tgOtcIsFreeformTrade(string $text): bool {
    $t = ' ' . tgOtcFold($text, false) . ' ';
    $raw = strtolower($text);
    if (preg_match('#(^|\s)/(sell|buy|offers)\b#', $raw)) return false;   // explaining the bot's own commands
    $digits = preg_match('/\d/', $text) === 1;
    $trade = preg_match('/\s(wts|wtb|seiiing|seii|buying|buy|buys|otc|seiier|buyer|seiis|soid|offioad|deai)\s/', $t) === 1;
    $coin = preg_match('/\s(xmz|monzero|monzeros)\s/', $t) === 1;
    $contact = preg_match('/\s(dm|pm|inbox|dms)\s|\s(message|msg|contact|write|text) me\s|\shit me up\s/', $t) === 1 || str_contains($raw, 't.me/') || preg_match('/(^|\s)@[a-z0-9_]{4,}/', $raw) === 1;
    if (preg_match('/\sescrow\s/', $t) && ($coin || $contact || $digits)) return true;
    if (preg_match('/\sotc\s/', $t) && $contact) return true;
    return $trade && $coin && ($digits || $contact);
}

// ---- Finished trades for the feed -----------------------------------------------------------------
// The trades not posted yet, as the feed text, and the set of transactions now known. The first run
// ($seen === null) only records what is there. Trades older than a day are recorded, not posted.
function tgDexNewFills(array $prints, ?array $seen, int $now, int $max = 5): array {
    $list = tgDexTradeList($prints, $now);
    $known = array_flip($seen ?? []);
    $fresh = $seen === null ? [] : array_values(array_filter($list, static fn($t) => !isset($known[$t['tx']]) && $t['at'] >= $now - 86400));
    $all = array_values(array_unique(array_merge(array_column($list, 'tx'), $seen ?? [])));
    $all = array_slice($all, 0, 500);
    if (!$fresh) return [null, $all];
    $lines = array_column(array_slice($fresh, 0, $max), 'line');
    $text = '✅ Filled on the Monzero DEX' . "\n" . implode("\n", $lines) . "\n";
    if (count($fresh) > $max) $text .= '+ ' . (count($fresh) - $max) . " more\n";
    return [$text . "\n👉 /offers · monzero.org/dex", $all];
}

// ---- Glue (Telegram API and the bot's database) ------------------------------------------------------

function tgOtcEnabled(array $config, array $chat): bool { return $config['otc_board'] && tgVerifyChatMatches($config, $chat); }

// The forum topic a message was posted in, or null (General, or a group without topics).
function tgOtcThread(array $message): ?int {
    return ($message['is_topic_message'] ?? false) === true && is_int($message['message_thread_id'] ?? null) && $message['message_thread_id'] > 0 ? $message['message_thread_id'] : null;
}

// The topic OTC cards (and fill notices) go to, set by an admin with /tradetopic; null = where asked.
function tgOtcTopic(): ?int { $t = (int)tgMeta('otc_topic'); return $t > 0 ? $t : null; }

// /tradetopic (admins, already checked): typed in a topic of the official group, makes it the OTC topic.
function tgOtcSetTopic(array $config, array $message, string $arg): string {
    if (!tgVerifyChatMatches($config, $message['chat'])) return 'The OTC board is in the official group only.';
    if (strtolower(trim($arg)) === 'off') { tgMeta('otc_topic', '0'); return 'OTC cards now go where /sell or /buy is typed.'; }
    $thread = tgOtcThread($message);
    if ($thread === null) return 'Type /tradetopic inside the topic the OTC cards should go to (not in General).';
    tgMeta('otc_topic', (string)$thread);
    return '✅ OTC cards from /sell and /buy now go to this topic.' . (($config['feed_dex_fills'] ?? false) ? ' Finished DEX trades too.' : '');
}

// /sell, /buy, /cancel, /offers in a group. Returns the reply text, or null when the bot replied itself.
function tgOtcCommand(array $config, array $message, string $command, string $arg): ?string {
    $chat = (int)$message['chat']['id'];
    $from = is_array($message['from'] ?? null) ? $message['from'] : [];
    $userId = is_int($from['id'] ?? null) ? $from['id'] : 0;
    if ($command === '/offers') { tgOtcSendOffers($config, $chat, time(), tgOtcThread($message)); return null; }
    if (!tgOtcEnabled($config, $message['chat'])) return 'OTC cards are posted in the official group only: https://t.me/MonzeroOfficial';
    if ($userId <= 0 || ($from['is_bot'] ?? false) === true) return null;
    $db = tgDb();
    $mine = $db->prepare('SELECT * FROM otc_cards WHERE chat_id = ? AND user_id = ?');
    $mine->execute([$chat, $userId]);
    $card = $mine->fetch() ?: null;
    $tidy = static function () use ($config, $chat, $message) {   // the command itself is removed; the card says it all
        if (is_int($message['message_id'] ?? null)) tgApi($config, 'deleteMessage', ['chat_id' => $chat, 'message_id' => $message['message_id']]);
    };
    if ($command === '/cancel') {
        if (!$card) return 'You have no open OTC card.';
        tgApi($config, 'deleteMessage', ['chat_id' => $chat, 'message_id' => (int)$card['message_id']]);
        $db->prepare('DELETE FROM otc_cards WHERE chat_id = ? AND user_id = ?')->execute([$chat, $userId]);
        $tidy();
        return null;
    }
    $order = tgOtcParse($arg);
    if (isset($order['error'])) return $order['error'];
    $now = time();
    if ($card && $now - (int)$card['created_at'] < TG_OTC_REPOST_SECONDS)
        return 'You can replace your card ' . (int)ceil((TG_OTC_REPOST_SECONDS - ($now - (int)$card['created_at'])) / 60) . ' min from now, or /cancel it.';
    $db->prepare('DELETE FROM otc_cards WHERE expires_at <= ?')->execute([$now]);
    $open = $db->prepare('SELECT COUNT(*) FROM otc_cards WHERE chat_id = ?');
    $open->execute([$chat]);
    if (!$card && (int)$open->fetchColumn() >= TG_OTC_MAX_CARDS) return 'The board is full right now. Use /offers and the DEX directly, or try later.';
    [$text, $markup] = tgOtcCard($command === '/sell' ? 'sell' : 'buy', $order, $from, $now + TG_OTC_TTL);
    $params = ['chat_id' => $chat, 'text' => $text, 'reply_markup' => $markup, 'disable_web_page_preview' => true];
    $topic = tgOtcTopic();
    $sent = tgApi($config, 'sendMessage', $topic ? $params + ['message_thread_id' => $topic] : $params);
    if ($topic && !is_int($sent['result']['message_id'] ?? null)) { $topic = null; $sent = tgApi($config, 'sendMessage', $params); }   // topic gone: General
    $id = $sent['result']['message_id'] ?? null;
    if (!is_int($id)) return 'Telegram did not take the card. Please try again.';
    if ($card) tgApi($config, 'deleteMessage', ['chat_id' => $chat, 'message_id' => (int)$card['message_id']]);
    $db->prepare('INSERT INTO otc_cards (chat_id, user_id, message_id, side, coin, xmz, price, created_at, expires_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT (chat_id, user_id) DO UPDATE SET message_id = excluded.message_id, side = excluded.side, coin = excluded.coin, xmz = excluded.xmz,
        price = excluded.price, created_at = excluded.created_at, expires_at = excluded.expires_at')
        ->execute([$chat, $userId, $id, $command === '/sell' ? 'sell' : 'buy', $order['coin'], $order['xmz'], $order['price'], $now, $now + TG_OTC_TTL]);
    $tidy();
    // Asked elsewhere: say where the card went
    return $topic && $topic !== tgOtcThread($message) ? tgOtcPoster($from) . ', your card is in the Trading topic.' : null;
}

// Removes cards past their day (called from tgCheckAll).
function tgOtcExpire(array $config, int $now): int {
    $db = tgDb();
    $rows = $db->prepare('SELECT chat_id, user_id, message_id FROM otc_cards WHERE expires_at <= ? LIMIT 50');
    $rows->execute([$now]);
    $n = 0;
    foreach ($rows->fetchAll() as $r) {
        tgApi($config, 'deleteMessage', ['chat_id' => (int)$r['chat_id'], 'message_id' => (int)$r['message_id']]);
        $db->prepare('DELETE FROM otc_cards WHERE chat_id = ? AND user_id = ?')->execute([$r['chat_id'], $r['user_id']]);
        $n++;
    }
    return $n;
}

// /offers: the live offers on the relays (cached a minute so a busy group does not hammer them).
function tgOtcSendOffers(array $config, int $chat, int $now, ?int $thread = null): void {
    $cache = json_decode((string)tgMeta('otc_offers_cache'), true);
    if (is_array($cache) && is_string($cache['text'] ?? null) && $now - (int)($cache['at'] ?? 0) < 60) $text = $cache['text'];
    else {
        $got = tgDexFetch($now);
        if ($got === null) $text = 'The DEX relays are not answering right now. The order book is at https://monzero.org/dex/#pro';
        else $text = tgDexSummary(tgDexAnnounced($got['listings'], []), $now, 15, $got['prints'])
            ?? "📊 Monzero DEX: no open XMZ offers right now.\nPost one from your wallet: monzero.org/dex";
        $text .= "\n\nTake an offer or post your own in your wallet; the swap settles on-chain or refunds both sides.";
        tgMeta('otc_offers_cache', json_encode(['at' => $now, 'text' => $text], JSON_UNESCAPED_UNICODE));
    }
    $params = ['chat_id' => $chat, 'text' => $text, 'reply_markup' => tgOtcPairButtons(), 'disable_web_page_preview' => true];
    $r = tgApi($config, 'sendMessage', $thread ? $params + ['message_thread_id' => $thread] : $params);
    if ($thread && ($r['ok'] ?? false) !== true) tgApi($config, 'sendMessage', $params);
}

// The group's admins as [['id', 'names']], cached for an hour.
function tgOtcAdmins(array $config, int $chat, int $now): array {
    $key = 'otc_admins:' . $chat;
    $c = json_decode((string)tgMeta($key), true);
    if (is_array($c) && is_array($c['admins'] ?? null) && $now - (int)($c['at'] ?? 0) < 3600) return $c['admins'];
    $r = tgApi($config, 'getChatAdministrators', ['chat_id' => $chat]);
    if (($r['ok'] ?? false) !== true || !is_array($r['result'] ?? null)) return is_array($c['admins'] ?? null) ? $c['admins'] : [];
    $admins = [];
    foreach ($r['result'] as $m) {
        $u = $m['user'] ?? [];
        if (!is_int($u['id'] ?? null) || ($u['is_bot'] ?? false) === true) continue;
        $names = array_values(array_filter([trim((string)($u['first_name'] ?? '') . ' ' . (string)($u['last_name'] ?? '')), (string)($u['username'] ?? ''), (string)($m['custom_title'] ?? '')]));
        $admins[] = ['id' => $u['id'], 'names' => $names];
    }
    tgMeta($key, json_encode(['at' => $now, 'admins' => $admins], JSON_UNESCAPED_UNICODE));
    return $admins;
}

// Mutes a member whose name passes for staff; returns the notice for the group, or null.
function tgOtcCheckName(array $config, int $chat, array $user): ?string {
    if (!$config['otc_filter'] || !is_int($user['id'] ?? null) || ($user['is_bot'] ?? false) === true) return null;
    $name = trim((string)($user['first_name'] ?? '') . ' ' . (string)($user['last_name'] ?? ''));
    $username = (string)($user['username'] ?? '');
    $admins = tgOtcAdmins($config, $chat, time());
    if (in_array($user['id'], array_column($admins, 'id'), true)) return null;
    if (!tgOtcLooksLikeStaff($name, $username, $admins, $user['id'])) return null;
    if (tgIsGroupAdmin($config, $chat, $user['id'])) return null;
    $r = tgApi($config, 'restrictChatMember', ['chat_id' => $chat, 'user_id' => $user['id'], 'permissions' => tgMutePerms(false)]);
    if (($r['ok'] ?? false) !== true) return null;
    return '🚩 Muted ' . tgOtcPoster($user) . ": the name looks like staff. Admins never DM you first and never hold funds.\nMods: reply /unmute to their message if this is a mistake.";
}

// A non-command message in a group: free-form OTC posts are removed with a pointer to /sell and /buy.
function tgOtcModerate(array $config, array $message): ?string {
    if (!$config['otc_filter']) return null;
    $chat = (int)$message['chat']['id'];
    $from = is_array($message['from'] ?? null) ? $message['from'] : [];
    if (!is_int($from['id'] ?? null) || ($from['is_bot'] ?? false) === true) return null;
    $name = tgOtcCheckName($config, $chat, $from);
    if ($name !== null) return $name;
    $text = (string)($message['text'] ?? $message['caption'] ?? '');
    if ($text === '' || !tgOtcIsFreeformTrade($text)) return null;
    if (tgIsGroupAdmin($config, $chat, $from['id'])) return null;
    if (is_int($message['message_id'] ?? null)) tgApi($config, 'deleteMessage', ['chat_id' => $chat, 'message_id' => $message['message_id']]);
    $db = tgDb();
    $last = $db->prepare('SELECT at FROM otc_notices WHERE chat_id = ? AND user_id = ?');
    $last->execute([$chat, $from['id']]);
    $at = $last->fetchColumn();
    if ($at !== false && time() - (int)$at < TG_OTC_NOTICE_SECONDS) return null;
    $db->prepare('INSERT INTO otc_notices (chat_id, user_id, at) VALUES (?, ?, ?) ON CONFLICT (chat_id, user_id) DO UPDATE SET at = excluded.at')->execute([$chat, $from['id'], time()]);
    return tgOtcPoster($from) . ", buy and sell offers go through the bot so they settle on the DEX:\n/sell 5000 XMZ for USDT at 0.012\n/buy 2000 XMZ for SOL at 0.00009\n/offers - live offers\n\nAnyone asking you to DM or to send coins first is a scammer.";
}

// New finished DEX trades to the feed (config feed_dex_fills; off unless set). Called from tgCheckAll.
function tgFeedDexFills(array $config, int $now): bool {
    if (!$config['feed_chat'] || !$config['feed_dex_fills']) return false;
    $got = tgDexFetch($now, false);
    if ($got === null) return false;
    $seen = json_decode((string)tgMeta('feed_dex_fills_seen'), true);
    [$text, $all] = tgDexNewFills($got['prints'], is_array($seen) ? $seen : null, $now);
    tgMeta('feed_dex_fills_seen', json_encode($all));
    // Into the OTC topic when the feed is the official group
    $thread = $config['feed_chat'] === $config['verify_chat'] ? tgOtcTopic() : null;
    return $text !== null && tgFeedSend($config, $text, false, false, $thread);
}
