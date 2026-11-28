<?php
// The group feed's DEX post: the last finished trades first, then the open offers.
//   php tests/website/test_telegram_dex.php
declare(strict_types=1);
require __DIR__ . '/../../website/lib/telegram.php';
$n = 0;
function same($a, $b, string $what = ''): void { global $n; $n++; if ($a !== $b) { fwrite(STDERR, "FAIL $what\n got: " . var_export($a, true) . "\nwant: " . var_export($b, true) . "\n"); exit(1); } }
$now = 1795000000;

// Amounts from hex, in text (no overflow)
same(tgDexHexAmount('0x989680', 9), '0.01', 'lamports');
same(tgDexHexAmount('0x' . dechex(1500000), 6), '1.5', 'USDT on Solana');
same(tgDexHexAmount('0x15af1d78b58c40000', 18), '25', '25 USDT on BNB Smart Chain: more than 64 bits');
same(tgDexHexAmount('0x3635c9adc5dea00000', 18), '1,000', 'a thousand, with the comma');
same(tgDexHexAmount('0x1', 18), '<0.0001', 'dust is not shown as 0');
same(tgDexHexAmount('0x0', 18), null); same(tgDexHexAmount('989680', 9), null); same(tgDexHexAmount('0xZZ', 9), null);
same(tgDexAgo(30), '1m ago'); same(tgDexAgo(3599), '59m ago'); same(tgDexAgo(7200), '2h ago'); same(tgDexAgo(3 * 86400), '3d ago');

$print = static fn(string $pair, int $chain, string $tx, int $ago, string $value, string $xmz) =>
    ['pair' => $pair, 'chainId' => $chain, 'tx' => $tx, 'at' => $now - $ago, 'value' => $value, 'xmz' => $xmz, 'listing' => '0x' . str_repeat('ab', 32)];
$prints = [
    $print('SOL/XMZ', 501000101, 'solA', 7200, '0x989680', '100000000000000'),          // 1,000 XMZ for 0.01 SOL
    $print('BNB/XMZ', 56, '0xb1', 600, '0x' . dechex(2000000000000000), '50000000000'), // 0.5 XMZ for 0.002 BNB
    $print('USDT-BSC/XMZ', 56, '0xb2', 90000, '0x15af1d78b58c40000', '2500000000000000'),
    $print('USDT/XMZ', 501000101, 'solB', 4 * 86400, '0x' . dechex(1500000), '150000000000000'),
    $print('ETH/XMZ', 1, '0xe1', 10 * 86400, '0x' . dechex(5000000000000000), '500000000000000'),
    $print('SOL/XMZ', 501000101, 'solC', 20 * 86400, '0x989680', '100000000000000'),    // the sixth: not shown
    $print('SOL/XMZ', 501000101, 'solA', 7200, '0x989680', '100000000000000'),          // the same trade from another relay
    $print('SOL/XMR', 501000101, 'solX', 60, '0x989680', '1000000000000'),              // a Monero pair: not listed
    $print('SOL/XMZ', 11155111, 'test', 60, '0x989680', '100000000000000'),             // a test network
    $print('SOL/XMZ', 501000101, 'future', -86400, '0x989680', '100000000000000'),      // dated in the future
    ['pair' => 'SOL/XMZ'], 'junk', $print('SOL/XMZ', 501000101, 'bad', 60, 'zz', '1'), $print('SOL/XMZ', 501000101, 'bad2', 60, '0x1', '0'),
];
$trades = tgDexTrades($prints, $now);
same($trades, "Last 5 trades\n"
    . "✅ 0.5 XMZ for 0.002 BNB · 10m ago\n"
    . "✅ 1,000 XMZ for 0.01 SOL · 2h ago\n"
    . "✅ 25,000 XMZ for 25 USDT · 25h ago\n"
    . "✅ 1,500 XMZ for 1.5 USDT · 4d ago\n"
    . "✅ 5,000 XMZ for 0.005 ETH · 10d ago\n", 'the last five, newest first');
same(tgDexTrades([$prints[0]], $now), "Last trade\n✅ 1,000 XMZ for 0.01 SOL · 2h ago\n");
same(tgDexTrades([], $now), ''); same(tgDexTrades(['x', []], $now), '');

$offer = ['listing' => ['chainId' => 501000101, 'xmzNetwork' => 'mainnet', 'pair' => 'SOL/XMZ', 'side' => 'sell-xmz', 'value' => '0x989680',
    'xmz' => '100000000000000', 'expiresAt' => $now + 7200, 'maker' => '0x' . str_repeat('1', 40), 'id' => '0x' . str_repeat('2', 64)]];
// Without finished trades the post is as it always was
same(tgDexSummary([$offer], $now), "📊 Monzero DEX: 1 open trade\n\nSOL\n🟢 Sell 1,000 XMZ for 0.01 SOL (2h)\n\n👉 monzero.org/dex", 'unchanged without trades');
// With them: the trades come first, the open offers after
$text = tgDexSummary([$offer], $now, 12, $prints);
same($text, "📊 Monzero DEX\n\n" . $trades . "\n📋 1 open trade\n\nSOL\n🟢 Sell 1,000 XMZ for 0.01 SOL (2h)\n\n👉 monzero.org/dex", 'trades above the open offers');
same(strpos($text, 'Last 5 trades') < strpos($text, 'open trade'), true);
// No open offer: nothing is posted, trades or not (the feed posts only while offers are open)
same(tgDexSummary([], $now, 12, $prints), null);
echo "telegram dex feed: $n checks passed\n";
