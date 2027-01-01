<?php
// php utils/website/tests/supply_test.php : the supply walk and its cache, without the network
declare(strict_types=1);
// The API keeps its state under the temporary directory; give this run one of its own.
$tmp = rtrim(getenv('TMPDIR') ?: '/tmp', '/') . '/supply-test-' . bin2hex(random_bytes(6));
mkdir($tmp, 0700); putenv("TMPDIR=$tmp");
register_shutdown_function(static function () use ($tmp): void { array_map('unlink', glob("$tmp/*/*")); array_map('rmdir', glob("$tmp/*")); rmdir($tmp); });
require dirname(__DIR__, 3) . '/website/api/v1/lib.php';
$n = 0; function ok(bool $c, string $what): void { global $n; if (!$c) { fwrite(STDERR, "FAIL $what\n"); exit(1); } $n++; }

// A made-up chain. Every third block has a transaction and so a fee, every tenth mints a little
// less than it may. Blocks above $forkAt get other hashes, fees and amounts when $tag changes (a
// reorganisation), and $greedy names a block that mints more than it may.
function chain(int $length, string $tag = 'a', int $forkAt = PHP_INT_MAX, int $greedy = -1): array {
    $generated = gmp_init('1000000000000000000'); $cap = gmp_init(V1_MONEY_SUPPLY);
    $c = ['headers' => [], 'fees' => [], 'generated' => [0 => gmp_strval($generated)]];
    $c['headers'][0] = ['height' => 0, 'hash' => hash('sha256', 'a-0'), 'reward' => 0, 'num_txes' => 0];
    for ($h = 1; $h <= $length; $h++) {
        $side = $h > $forkAt ? $tag : 'a';
        $hash = hash('sha256', "$side-$h");
        $fee = $h % 3 === 0 ? 1000 + $h + ($side === 'a' ? 0 : 77) : 0;
        $minted = gmp_sub(gmp_div_q(gmp_sub($cap, $generated), gmp_pow(2, V1_SPEED_SHIFT)), ($h % 10 === 0 ? 5 : 0) + ($side === 'a' ? 0 : 9));
        if ($h === $greedy) $minted = gmp_add($minted, 6);
        $generated = gmp_add($generated, $minted);
        $c['headers'][$h] = ['height' => $h, 'hash' => $hash, 'reward' => gmp_intval($minted) + $fee, 'num_txes' => $fee > 0 ? 1 : 0];
        if ($fee > 0) $c['fees'][$hash] = $fee;
        $c['generated'][$h] = gmp_strval($generated);
    }
    return $c;
}
function start(array $c): array {
    return ['checkpoint' => ['height' => 0, 'generated' => $c['generated'][0], 'hash' => $c['headers'][0]['hash']], 'fees' => [], 'asked' => 0];
}
// One pass, as one request makes it. $failAt makes the node fail on that fee request.
function pass(array $c, int $tip, array &$state, int $failAt = 0): array {
    $state['asked'] = 0;
    return v1SupplyWalk($state['checkpoint'], $tip,
        static fn(int $height): ?array => $c['headers'][$height] ?? null,
        static function (string $hash) use ($c, &$state, $failAt): int {
            if ($state['asked'] + 1 === $failAt) throw new RuntimeException('Node request failed');
            $state['asked']++;
            return $c['fees'][$hash];
        },
        $state['fees'],
        static function (?array $next, array $fees) use (&$state): void { if ($next) $state['checkpoint'] = $next; $state['fees'] = $fees; });
}
function fails(callable $f, string $with): bool {
    try { $f(); } catch (RuntimeException $e) { return str_contains($e->getMessage(), $with); }
    return false;
}
// A pass that must end with this failure (the state is still updated, as on the server).
function stops(array $c, int $tip, array &$state, string $with, int $failAt = 0): bool {
    try { pass($c, $tip, $state, $failAt); } catch (RuntimeException $e) { return str_contains($e->getMessage(), $with); }
    return false;
}
$feeBlocks = static fn(int $from, int $to): int => intdiv($to, 3) - intdiv($from - 1, 3);

// A walk too long for one pass stops, keeps what it learned, and the next pass goes on.
$a = chain(1000); $s = start($a);
ok(stops($a, 500, $s, 'catching up') && $s['asked'] === V1_SUPPLY_STEP, 'a long walk stops at the fee budget');
ok($s['checkpoint']['height'] === 300 && $s['checkpoint']['generated'] === $a['generated'][300], 'and saves how far the final blocks got');
$r = pass($a, 500, $s);
ok($r === ['height' => 501, 'total_atomic' => $a['generated'][500], 'circulating_atomic' => $a['generated'][440]], 'the second pass has the totals');
ok($s['asked'] === $feeBlocks(1, 500) - V1_SUPPLY_STEP, 'having asked only for what the first pass had not');
ok(count($s['fees']) === $feeBlocks(301, 500), 'it remembers the fees of the newest 200 blocks and no others');

// The reported fault: new blocks since the last pass must not make the next one give up.
$r = pass($a, 503, $s);
ok($r['total_atomic'] === $a['generated'][503] && $r['circulating_atomic'] === $a['generated'][443], 'three new blocks: one pass, right totals');
ok($s['asked'] === 1 && $s['checkpoint']['height'] === 303 && $s['checkpoint']['hash'] === $a['headers'][303]['hash'], 'one block asked, checkpoint moved up three');
$r = pass($a, 503, $s);
ok($s['asked'] === 0 && $r['total_atomic'] === $a['generated'][503], 'no new block: nothing asked of the node');
for ($tip = 504; $tip <= 700; $tip += 7) { $r = pass($a, $tip, $s); ok($r['total_atomic'] === $a['generated'][$tip] && $s['asked'] <= 3, "tip $tip in one pass"); }

// From nothing: every pass but the last stops at the budget, none asks twice for a block.
$s = start($a); $passes = 0; $asked = 0; $r = null;
while ($r === null && $passes < 10) { $passes++; try { $r = pass($a, 1000, $s); } catch (RuntimeException) {} $asked += $s['asked']; }
ok($passes === 3 && $asked === $feeBlocks(1, 1000) && $r['total_atomic'] === $a['generated'][1000] && $r['circulating_atomic'] === $a['generated'][940], 'a fresh start ends in three passes');

// A reorganisation of the newest ten blocks: the new blocks are asked about, the old fees are not reused.
$b = chain(1000, 'b', 990);
$r = pass($b, 1000, $s);
ok($r['total_atomic'] === $b['generated'][1000] && $r['total_atomic'] !== $a['generated'][1000] && $s['asked'] === $feeBlocks(991, 1000), 'totals follow the new chain');
ok(!array_intersect_key($s['fees'], array_flip(array_map(fn($h) => $a['headers'][$h]['hash'], range(991, 1000)))), 'fees of replaced blocks are dropped');

// A node request that fails part-way costs nothing already learned.
$s = start($a);
ok(stops($a, 400, $s, 'Node request failed', 40) && $s['asked'] === 39, 'a failing node request ends the pass');
$r = pass($a, 400, $s);
ok($r['total_atomic'] === $a['generated'][400] && $s['asked'] === $feeBlocks(1, 400) - 39, 'the next pass asks only for the rest');

// A block that mints more than the rule allows is never counted.
$g = chain(1000, 'a', PHP_INT_MAX, 700); $s = start($g);
for ($i = 0; $i < 6; $i++) ok(stops($g, 1000, $s, $i < 1 ? 'catching up' : 'Block 700 minted more than allowed'), "over-minting block, pass $i");
ok($s['checkpoint']['height'] === 699, 'the checkpoint stops below it');
$g = chain(1000, 'a', PHP_INT_MAX, 950); $s = start($g); $r = null;
for ($i = 0; $i < 6; $i++) try { $r = pass($g, 1000, $s); } catch (RuntimeException) {}
ok($r === null && $s['checkpoint']['height'] === 800, 'also when it is among the newest blocks');

// Missing or malformed headers end the pass.
$short = chain(100); $s = start($short);
ok(stops($short, 101, $s, 'Missing block header'), 'a header the node did not give');

// The cache: a failed refresh answers with the last value for a while, then fails.
$calls = 0;
$good = static function () use (&$calls): array { $calls++; return ['v' => $calls]; };
$bad = static function (): array { throw new RuntimeException('Node request failed'); };
$file = v1StateDirectory() . '/cache-test-supply.json';
$age = static function (int $seconds) use ($file): void { $e = json_decode(file_get_contents($file), true); $e['observed_at'] = time() - $seconds; file_put_contents($file, json_encode($e)); };
ini_set('error_log', '/dev/null');
ok(v1Cached('test-supply', 300, $good, 3600)['value'] === ['v' => 1] && v1Cached('test-supply', 300, $bad, 3600)['value'] === ['v' => 1] && $calls === 1, 'fresh: no refresh');
$age(400);
$stale = v1Cached('test-supply', 300, $bad, 3600);
ok($stale['value'] === ['v' => 1] && time() - $stale['observed_at'] >= 400, 'failed refresh: the last value, with its own time');
ok(fails(fn() => v1Cached('test-supply', 300, $bad), 'Node request failed'), 'callers that did not ask for it still get the failure');
ok(v1Cached('test-supply', 300, $good, 3600)['value'] === ['v' => 2], 'a refresh that works replaces it');
$age(3901);
ok(fails(fn() => v1Cached('test-supply', 300, $bad, 3600), 'Node request failed'), 'too old: the failure');

echo "ok, $n checks\n";
