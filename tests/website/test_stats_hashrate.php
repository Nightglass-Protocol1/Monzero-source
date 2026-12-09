<?php
// Stats fixes 2026-12-09: the Telegram pool update counts solo miners too, and the network
// hashrate is measured from the newest blocks instead of difficulty / 120.
//   php tests/website/test_stats_hashrate.php
declare(strict_types=1);
$_SERVER['SCRIPT_FILENAME'] = __FILE__;
require __DIR__ . '/../../website/lib/telegram.php';
require __DIR__ . '/../../website/api/v1/lib.php';
$n = 0;
function same($a, $b, string $what = ''): void { global $n; $n++; if ($a !== $b) { fwrite(STDERR, "FAIL $what\n got: " . var_export($a, true) . "\nwant: " . var_export($b, true) . "\n"); exit(1); } }
function has(string $text, string $part, string $what): void { global $n; $n++; if (!str_contains($text, $part)) { fwrite(STDERR, "FAIL $what\n missing: $part\n in: $text\n"); exit(1); } }

// --- Telegram pool update (numbers from the live pool, 2026-12-09)
$now = 1796843000;
$stats = ['pool' => ['hashrate' => 627451.55, 'miners' => 32, 'totalBlocks' => 31299, 'blocks' => [['height' => 48392]]],
          'solo' => ['enabled' => true, 'hashrate' => 580592.02, 'miners' => 3]];
$last = ['at' => $now - 86400, 'total' => 30581, 'height' => 47672];
$t = tgPoolText($stats, $last, 718, 48392, $now, 'Monzero_bot');
has($t, 'Blocks found in the last 24 hours: 718 (heights 47,673–48,392)', 'blocks line');
has($t, 'Pool hashrate: 1.21 MH/s (shared 627.5 kH/s from 32 miners, solo 580.6 kH/s from 3)', 'shared + solo');
has($t, 't.me/Monzero_bot', 'bot link');
$off = tgPoolText(['pool' => $stats['pool'], 'solo' => ['enabled' => false]], $last, 5, 48392, $now, 'b');
has($off, 'Pool hashrate: 627.5 kH/s from 32 miners', 'solo disabled: shared only');
$none = tgPoolText(['pool' => $stats['pool']], $last, 5, 48392, $now, 'b');
has($none, 'Pool hashrate: 627.5 kH/s from 32 miners', 'older pool without a solo block');

// --- Measured hashrate: work of blocks 2..N over the span
$h = static fn(int $height, int $ts, int $diff) => ['height' => $height, 'timestamp' => $ts, 'difficulty' => (string)$diff];
same(v1HashrateFromHeaders([$h(1, 1000, 999), $h(2, 1120, 120000), $h(3, 1240, 120000)]), 1000.0, 'steady 120 s blocks');
same(v1HashrateFromHeaders([$h(3, 1000, 1), $h(1, 0, 1), $h(2, 500, 1000)]), 1001.0 / 1000, 'sorted by height first');
same(v1HashrateFromHeaders([$h(1, 1000, 5)]), null, 'one header: no span');
same(v1HashrateFromHeaders([$h(1, 1000, 5), $h(2, 1000, 5)]), null, 'zero span');
same(v1HashrateFromHeaders([$h(1, 1000, 5), $h(2, 900, 5)]), null, 'timestamps backwards over the window');
// Slow blocks at a high difficulty: difficulty / 120 overstates, the measurement does not
same(round(v1HashrateFromHeaders([$h(1, 0, 360000000), $h(2, 514, 360000000)]) / 1e3), 700.0, '514 s block at 360M');

echo "ok ($n checks)\n";
