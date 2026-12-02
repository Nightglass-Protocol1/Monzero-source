<?php
declare(strict_types=1);
// Advent calendar prizes through the Monzero bot. Each day of December (UTC) from the start day to
// the 24th, a member of the community group with a public @handle opens t.me/BOT?start=adv-DAY
// (the door on monzero.org/advent/ links there) and wins a random amount of XMZ, drawn here on the
// server, until that day's budget is used up. One prize per Telegram account per day and per payout
// address per day; a door only works on its own day. The payout address is asked once and kept.
// Nothing is paid here: the owner exports a day's prizes and pays them with
// utils/website/airdrop_payout.py (its own ledger). Config: ~/monzero-private/advent-config.php,
// written by utils/website/advent.sh; without it the calendar takes no claims.
if (realpath($_SERVER['SCRIPT_FILENAME'] ?? '') === __FILE__) { http_response_code(404); exit; }
require_once __DIR__ . '/xmz-address.php';

const ADV_ATOMIC = 100000000000;
const ADV_ADDRESS_MINUTES = 30;
// Prize table: [XMZ, weight]. The 24th uses the Christmas Eve table.
const ADV_PRIZES = [[5, 450], [10, 300], [25, 150], [50, 70], [100, 25], [250, 5]];
const ADV_PRIZES_EVE = [[10, 400], [25, 300], [50, 180], [100, 80], [250, 30], [1000, 10]];

function advPrivateDir(): string { $d = getenv('MONZERO_PRIVATE_DIR'); return is_string($d) && $d !== '' ? $d : dirname(__DIR__, 2) . '/monzero-private'; }

function advConfig(): ?array {
    $path = advPrivateDir() . '/advent-config.php';
    $c = is_file($path) && !is_link($path) ? (static fn() => require $path)() : null;
    if (!is_array($c) || !is_int($c['year'] ?? null) || !is_array($c['budgets'] ?? null)) return null;
    $budgets = [];
    foreach ($c['budgets'] as $day => $xmz) {
        if (!is_int($day) || $day < 1 || $day > 24 || !is_int($xmz) || $xmz < 0 || $xmz > 100000) return null;
        $budgets[$day] = $xmz;
    }
    return ['year' => $c['year'], 'budgets' => $budgets, 'enabled' => ($c['enabled'] ?? false) === true];
}

function advDb(): PDO {
    static $db = null;
    if ($db) return $db;
    $path = advPrivateDir() . '/advent.sqlite';
    if (!is_dir(dirname($path))) @mkdir(dirname($path), 0700, true);
    $new = !file_exists($path);
    $db = new PDO('sqlite:' . $path, null, null, [PDO::ATTR_ERRMODE => PDO::ERRMODE_EXCEPTION, PDO::ATTR_DEFAULT_FETCH_MODE => PDO::FETCH_ASSOC]);
    if ($new) @chmod($path, 0600);
    $db->exec('PRAGMA busy_timeout = 5000;');
    $db->exec(<<<'SQL'
        CREATE TABLE IF NOT EXISTS players (user_id INTEGER PRIMARY KEY, handle TEXT NOT NULL, address TEXT NOT NULL, set_at INTEGER NOT NULL);
        CREATE TABLE IF NOT EXISTS prizes (year INTEGER NOT NULL, day INTEGER NOT NULL, user_id INTEGER NOT NULL, handle TEXT NOT NULL,
            address TEXT NOT NULL, amount_xmz INTEGER NOT NULL, won_at INTEGER NOT NULL,
            PRIMARY KEY (year, day, user_id), UNIQUE (year, day, address));
        CREATE TABLE IF NOT EXISTS sessions (user_id INTEGER PRIMARY KEY, day INTEGER NOT NULL, started_at INTEGER NOT NULL);
    SQL);
    return $db;
}

// Today's door (1-24) in UTC, or 0 outside 1-24 December of the calendar's year.
function advToday(array $c, int $now): int {
    if ((int)gmdate('Y', $now) !== $c['year'] || gmdate('n', $now) !== '12') return 0;
    $d = (int)gmdate('j', $now);
    return $d <= 24 ? $d : 0;
}

function advSpent(array $c, int $day): int {
    $s = advDb()->prepare('SELECT COALESCE(SUM(amount_xmz), 0) FROM prizes WHERE year = ? AND day = ?');
    $s->execute([$c['year'], $day]);
    return (int)$s->fetchColumn();
}

// The day's pot: its own budget plus everything earlier days left unclaimed (rolled over), so the
// whole calendar never gives more than the sum of its budgets.
function advPot(array $c, int $day): int {
    $budget = 0;
    foreach ($c['budgets'] as $d => $xmz) if ($d <= $day) $budget += $xmz;
    $s = advDb()->prepare('SELECT COALESCE(SUM(amount_xmz), 0) FROM prizes WHERE year = ? AND day < ?');
    $s->execute([$c['year'], $day]);
    return max(0, $budget - (int)$s->fetchColumn());
}

function advWinners(array $c, int $day): int {
    $s = advDb()->prepare('SELECT COUNT(*) FROM prizes WHERE year = ? AND day = ?');
    $s->execute([$c['year'], $day]);
    return (int)$s->fetchColumn();
}

function advPrizeOf(array $c, int $day, int $user): ?array {
    $s = advDb()->prepare('SELECT * FROM prizes WHERE year = ? AND day = ? AND user_id = ?');
    $s->execute([$c['year'], $day, $user]);
    return $s->fetch() ?: null;
}

function advPlayer(int $user): ?array {
    $s = advDb()->prepare('SELECT * FROM players WHERE user_id = ?');
    $s->execute([$user]);
    return $s->fetch() ?: null;
}

// A prize drawn with the system's secure random source. $left: what is still in today's budget; a
// prize bigger than that is cut down to it; nothing left (or less than the smallest prize) gives 0.
function advDraw(int $day, int $left): int {
    $table = $day === 24 ? ADV_PRIZES_EVE : ADV_PRIZES;
    if ($left < $table[0][0]) return 0;
    $total = array_sum(array_column($table, 1));
    $r = random_int(1, $total);
    foreach ($table as [$xmz, $weight]) { if (($r -= $weight) <= 0) return min($xmz, $left); }
    return min($table[0][0], $left);
}

function advHandle(array $from): string { return is_string($from['username'] ?? null) && preg_match('/\A[A-Za-z0-9_]{4,32}\z/', $from['username']) ? '@' . $from['username'] : ''; }
function advShort(string $a): string { return substr($a, 0, 8) . '…' . substr($a, -6); }

function advWonText(array $prize): string {
    if ((int)$prize['amount_xmz'] === 0) return "🎄 Door {$prize['day']}: today's prizes were all taken before you. Come back tomorrow, a new door opens at 00:00 UTC.";
    return "🎉 Door {$prize['day']}: you won {$prize['amount_xmz']} XMZ!\nIt will be sent to " . advShort($prize['address'])
        . " (linked to {$prize['handle']}) in the next daily payout. A new door opens tomorrow at 00:00 UTC.";
}

// Why door $day takes no claim now, or null.
function advClosedReason(?array $c, int $day, int $now): ?string {
    if (!$c || !$c['enabled']) return 'The advent calendar is not running right now. See https://monzero.org/advent/';
    $today = advToday($c, $now);
    if ($today === 0) return 'The advent calendar runs from 1 to 24 December. See https://monzero.org/advent/';
    if ($day > $today) return "Door $day opens on $day December at 00:00 UTC. Today's door is $today.";
    if ($day < $today) return "Door $day was yesterday's or earlier: only today's door ($today) has prizes. Open https://monzero.org/advent/";
    if (!isset($c['budgets'][$day]) || $c['budgets'][$day] === 0) return "Door $day has no prizes. Today's door is the next one with prizes; see https://monzero.org/advent/";
    return null;
}

// Draws and records today's prize for a player whose address is known. Returns the prize row.
function advAward(array $c, int $day, array $from, string $address, int $now): array {
    $user = (int)$from['id'];
    $db = advDb();
    $db->exec('BEGIN IMMEDIATE');   // budget check, draw and insert as one step: never over the budget
    try {
        if ($mine = advPrizeOf($c, $day, $user)) { $db->exec('COMMIT'); return $mine; }
        $dup = $db->prepare('SELECT 1 FROM prizes WHERE year = ? AND day = ? AND address = ?');
        $dup->execute([$c['year'], $day, $address]);
        if ($dup->fetchColumn()) { $db->exec('ROLLBACK'); return ['error' => 'That payout address already won a prize today with another Telegram account. One prize per address per day.']; }
        $amount = advDraw($day, advPot($c, $day) - advSpent($c, $day));
        $db->prepare('INSERT INTO prizes (year, day, user_id, handle, address, amount_xmz, won_at) VALUES (?, ?, ?, ?, ?, ?, ?)')
            ->execute([$c['year'], $day, $user, advHandle($from), $address, $amount, $now]);
        $db->prepare('DELETE FROM sessions WHERE user_id = ?')->execute([$user]);
        $db->exec('COMMIT');
    } catch (Throwable $e) { if ($db->inTransaction()) $db->exec('ROLLBACK'); throw $e; }
    return advPrizeOf($c, $day, $user);
}

// The bot link t.me/BOT?start=adv-DAY. $isMember(int $userId): bool checks the community group.
function advStart(int $day, array $from, callable $isMember, int $now): string {
    $c = advConfig();
    $user = (int)$from['id'];
    if ($c && ($mine = advPrizeOf($c, $day, $user))) return advWonText($mine);
    if ($why = advClosedReason($c, $day, $now)) return $why;
    if (advHandle($from) === '') return "You need a public Telegram username (@handle) to win, so your prize is linked to you.\nSet one in Telegram: Settings → Username. Then open today's door again.";
    if (!$isMember($user)) return "Join https://t.me/MonzeroOfficial first, then open today's door again.";
    $player = advPlayer($user);
    if ($player) {
        $prize = advAward($c, $day, $from, $player['address'], $now);
        return isset($prize['error']) ? $prize['error'] : advWonText($prize);
    }
    advDb()->prepare('INSERT INTO sessions (user_id, day, started_at) VALUES (?, ?, ?) ON CONFLICT (user_id) DO UPDATE SET day = excluded.day, started_at = excluded.started_at')
        ->execute([$user, $day, $now]);
    return "🎄 Monzero advent calendar, door $day.\n\nReply with your Monzero (XMZ) payout address, your main wallet address starting with F. "
        . "It is kept for the following days too, and your prizes are linked to " . advHandle($from) . '.';
}

function advHasSession(int $user, int $now): bool {
    $s = advDb()->prepare('SELECT started_at FROM sessions WHERE user_id = ?');
    $s->execute([$user]);
    $t = $s->fetchColumn();
    return $t !== false && $now - (int)$t <= ADV_ADDRESS_MINUTES * 60;
}

// The address reply after advStart.
function advClaim(string $text, array $from, callable $isMember, int $now): string {
    $user = (int)$from['id'];
    $s = advDb()->prepare('SELECT day FROM sessions WHERE user_id = ?');
    $s->execute([$user]);
    $day = $s->fetchColumn();
    if ($day === false || !advHasSession($user, $now)) return "Open today's door again at https://monzero.org/advent/";
    $day = (int)$day;
    $c = advConfig();
    if ($why = advClosedReason($c, $day, $now)) return $why;
    $handle = advHandle($from);
    if ($handle === '') return 'You need a public Telegram username (@handle). Set one in Settings → Username, then open the door again.';
    $parsed = xmzParseAddress($text);
    if (isset($parsed['error'])) return $parsed['error'] . ' Reply with your XMZ payout address.';
    if ($parsed['network'] !== 'mainnet') return 'That is not a mainnet address. Reply with your mainnet XMZ address (it starts with F).';
    if ($parsed['kind'] === 'integrated') return 'Please use your main wallet address, not an integrated (payment ID) address. Exchange deposit addresses are not accepted.';
    if (!$isMember($user)) return 'Join https://t.me/MonzeroOfficial first, then send your address again.';
    advDb()->prepare('INSERT INTO players (user_id, handle, address, set_at) VALUES (?, ?, ?, ?) ON CONFLICT (user_id) DO NOTHING')
        ->execute([$user, $handle, $parsed['address'], $now]);
    $player = advPlayer($user);
    $prize = advAward($c, $day, $from, $player['address'], $now);
    return isset($prize['error']) ? $prize['error'] : advWonText($prize);
}

// For the page: today's door and how its prizes stand (no names or addresses).
function advPublicState(int $now): array {
    $c = advConfig();
    if (!$c) return ['running' => false];
    $today = advToday($c, $now);
    $out = ['running' => $c['enabled'] && $today > 0, 'year' => $c['year'], 'today' => $today, 'serverTime' => $now,
            'days' => []];
    foreach ($c['budgets'] as $day => $budget) {
        if ($day > $today) { $out['days'][] = ['day' => $day, 'budget' => $budget]; continue; }
        $spent = advSpent($c, $day);
        // budget: the day's pot (with what earlier days left over); base: its own share
        $out['days'][] = ['day' => $day, 'budget' => advPot($c, $day), 'base' => $budget, 'given' => $spent, 'winners' => advWinners($c, $day)];
    }
    $out['total'] = array_sum($c['budgets']);
    return $out;
}

// Owner tools (run with php on the webspace by utils/website/advent.sh). Prizes of 0 are not paid.
// Every prize from the first door up to $uptoDay: airdrop_payout.py adds the rows per address and,
// with ONE ledger for the whole calendar, pays only what is still owed, so a daily export through
// yesterday never pays anyone twice and never misses a repeat winner.
function advExportCsv(array $c, int $uptoDay): string {
    $s = advDb()->prepare('SELECT day, handle, user_id, address, amount_xmz, won_at FROM prizes WHERE year = ? AND day <= ? AND amount_xmz > 0 ORDER BY day, won_at');
    $s->execute([$c['year'], $uptoDay]);
    $out = "kind,address,atomic,xmz,day,telegram_username,telegram_id,won_utc\n";
    foreach ($s->fetchAll() as $r)
        $out .= implode(',', ['advent', $r['address'], (string)((int)$r['amount_xmz'] * ADV_ATOMIC), (string)$r['amount_xmz'], (string)$r['day'],
            ltrim($r['handle'], '@'), (string)$r['user_id'], gmdate('Y-m-d H:i:s', (int)$r['won_at'])]) . "\n";
    return $out;
}
