<?php
// The Telegram OTC board: order parsing, the card, the free-form trade filter, staff look-alike names
// and the finished-trade feed. Pure functions only; no Telegram, no database.
//   php tests/website/test_telegram_otc.php
declare(strict_types=1);
require __DIR__ . '/../../website/lib/telegram.php';
$n = 0;
function same($a, $b, string $what = ''): void { global $n; $n++; if ($a !== $b) { fwrite(STDERR, "FAIL $what\n got: " . var_export($a, true) . "\nwant: " . var_export($b, true) . "\n"); exit(1); } }

// ---- Parsing ----
same(tgOtcParse('5000 XMZ for USDT at 0.012'), ['xmz' => '5000', 'coin' => 'USDT', 'price' => '0.012'], 'the usage example');
same(tgOtcParse('2000 xmz for sol at 0.00009'), ['xmz' => '2000', 'coin' => 'SOL', 'price' => '0.00009']);
same(tgOtcParse('5,000.50 usdt-bsc 0.0120'), ['xmz' => '5000.5', 'coin' => 'USDT-BSC', 'price' => '0.012'], 'commas, short form, trailing zeros');
same(tgOtcParse('100 in bnb @ .00002'), ['xmz' => '100', 'coin' => 'BNB', 'price' => '0.00002']);
same(tgOtcParse('100 xmz for bep20 at 0.01 usdt per xmz'), ['xmz' => '100', 'coin' => 'USDT-BSC', 'price' => '0.01'], 'alias and a unit after the price');
same(tgOtcParse('1000 ethereum 0.000004 each'), ['xmz' => '1000', 'coin' => 'ETH', 'price' => '0.000004']);
same(isset(tgOtcParse('')['error']), true, 'empty shows the usage');
same(isset(tgOtcParse('5000 XMZ for BTC at 0.1')['error']), true, 'no BTC pair');
same(isset(tgOtcParse('0 XMZ for SOL at 0.1')['error']), true, 'zero amount');
same(isset(tgOtcParse('5000 XMZ for SOL at 0')['error']), true, 'zero price');
same(isset(tgOtcParse('-5 XMZ for SOL at 1')['error']), true, 'negative');
same(isset(tgOtcParse('1e5 XMZ for SOL at 1')['error']), true, 'exponent');
same(isset(tgOtcParse('5000000000 XMZ for SOL at 1')['error']), true, 'too much XMZ');
same(isset(tgOtcParse('5000 XMZ for SOL at 0.0000000000001')['error']), true, 'thirteen decimals');
same(isset(tgOtcParse('5000 XMZ for SOL at 0.01 dm me')['error']), true, 'no free text in a card');

// ---- Totals ----
same(tgOtcTotal('5000', '0.012'), '60');
same(tgOtcTotal('2000', '0.00009'), '0.18');
same(tgOtcTotal('1', '0.000004'), '0.000004');
same(tgOtcTotal('250000', '0.012'), '3,000');

// ---- The card ----
$user = ['id' => 7, 'first_name' => "Ali\u{202E}ce", 'last_name' => 'B', 'username' => 'alice_b'];
[$text, $markup] = tgOtcCard('sell', tgOtcParse('5000 XMZ for USDT at 0.012'), $user, 1795000000);
same(str_starts_with($text, "🟢 SELLING 5,000 XMZ\nPrice: 0.012 USDT per XMZ (≈ 60 USDT total)\nPair: XMZ/USDT (Solana)\nPosted by: Alice B (@alice_b)\n"), true, 'card head; the direction override is stripped');
same(str_contains($text, 'Never send coins to a person'), true, 'safety line');
same($markup['inline_keyboard'][0][0]['url'], 'https://monzero.org/dex/#pro-USDT', 'button opens the pair');
[$text] = tgOtcCard('buy', tgOtcParse('2000 XMZ for BNB at 0.00002'), ['id' => 8, 'first_name' => ''], 1795000000);
same(str_starts_with($text, "🔵 BUYING 2,000 XMZ\nPrice: 0.00002 BNB per XMZ"), true);
same(str_contains($text, 'Posted by: a member'), true, 'no name, no handle');
same(count(tgOtcPairButtons()['inline_keyboard']), 2, 'five pairs in two rows');

// ---- Free-form trade posts ----
foreach (['selling 5000 xmz dm me', 'WTS 10k XMZ, pm', 'Buying Monzero 0.01 usdt each', 'S3LLING XMZ inbox me', 'sеlling xmz @dealer_bob',
          'I offer escrow for XMZ trades', 'otc desk open, message me', 'buy xmz cheap t.me/scamdesk', 'sold 2000xmz yesterday, more available dm'] as $t)
    same(tgOtcIsFreeformTrade($t), true, "caught: $t");
foreach (['where can I buy XMZ?', 'how do I sell xmz on the dex', 'mining 5 kh/s on xmz now', 'price of xmz is up today', 'use /sell 5000 XMZ for USDT at 0.012',
          'buying a new GPU, 3090 for 500', 'anyone dm me the pool address?', 'the escrow on the DEX is a smart contract right?'] as $t)
    same(tgOtcIsFreeformTrade($t), false, "left alone: $t");

// ---- Names that pass for staff ----
$admins = [['id' => 1, 'names' => ['Luke M', 'monzero_luke', 'Founder']], ['id' => 2, 'names' => ['Nightglass', 'nightglassdev']]];
foreach ([['Monzero Support', ''], ['Support', ''], ['XMZ Team', ''], ['Monzer0 Аdmin', ''], ['Help Desk', ''], ['Bob', 'monzero_luke'], ['Night glass', ''],
          ['NightgIass', ''], ['Monzero Mods', ''], ['Escrow Service', ''], ['ＡＤＭＩＮ', '']] as [$name, $handle])
    same(tgOtcLooksLikeStaff($name, $handle, $admins, 99), true, "staff look-alike: $name $handle");
foreach ([['Alice', ''], ['XMZ supporter', ''], ['Monzero fan', ''], ['Modern Miner', ''], ['Lucas', 'lucas_mines'], ['Teamwork Tim', '']] as [$name, $handle])
    same(tgOtcLooksLikeStaff($name, $handle, $admins, 99), false, "ordinary: $name $handle");
same(tgOtcLooksLikeStaff('Nightglass', '', $admins, 2), false, 'the admin themself');

// ---- Finished trades for the feed ----
$now = 1795000000;
$p = static fn(string $tx, int $ago) => ['pair' => 'SOL/XMZ', 'chainId' => 501000101, 'tx' => $tx, 'at' => $now - $ago, 'value' => '0x989680', 'xmz' => '100000000000000'];
[$text, $seen] = tgDexNewFills([$p('a', 60)], null, $now);
same([$text, $seen], [null, ['a']], 'the first run only records');
[$text, $seen] = tgDexNewFills([$p('a', 120), $p('b', 60), $p('old', 3 * 86400)], $seen, $now);
same($text, "✅ Filled on the Monzero DEX\n✅ 1,000 XMZ for 0.01 SOL · 1m ago\n\n👉 /offers · monzero.org/dex", 'only the new one; an old one is not posted');
same(in_array('old', $seen, true) && in_array('b', $seen, true), true, 'both recorded');
same(tgDexNewFills([$p('a', 120), $p('b', 60)], $seen, $now)[0], null, 'nothing new, nothing posted');

// ---- The official group, named by @username or by id ----
$cfg = ['verify_chat' => '@MonzeroOfficial'];
same(tgVerifyChatMatches($cfg, ['id' => -1004347179699, 'username' => 'MonzeroOfficial']), true, 'by @username');
same(tgVerifyChatMatches($cfg, ['id' => -1004347179699, 'username' => 'monzeroofficial']), true, 'any case');
same(tgVerifyChatMatches($cfg, ['id' => -100111, 'username' => 'MonzeroOfficialFake']), false, 'another group');
same(tgVerifyChatMatches($cfg, ['id' => -100111]), false, 'a private group');
same(tgVerifyChatMatches(['verify_chat' => '-1004347179699'], ['id' => -1004347179699]), true, 'by id');

echo "telegram otc: $n checks passed\n";
