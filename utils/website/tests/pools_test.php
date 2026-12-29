<?php
// php utils/website/tests/pools_test.php : adding up the pools, without the network
declare(strict_types=1);
$site = dirname(__DIR__, 3) . '/website';
require "$site/mining/dashboard/contract.php"; require "$site/api/v1/lib.php";
$n = 0; function ok(bool $c, string $what): void { global $n; if (!$c) { fwrite(STDERR, "FAIL $what\n"); exit(1); } $n++; }
$addr = str_repeat('F', 95); $tx = static fn(string $c): string => str_repeat($c, 64);
$stats = ['config' => ['coin' => 'monzero', 'coinUnits' => 100000000000], 'pool' => ['hashrate' => 1000.0]];
$miner = static fn(int $pending, int $paid, float $rate, array $pays, array $rigs) => ['address' => $addr, 'pending' => $pending, 'paid' => $paid, 'hashrate' => $rate,
    'workers' => array_map(static fn($r) => ['name' => $r, 'difficulty' => 5], $rigs), 'payments' => $pays];
$one = poolMinerView($miner(5, 9000000000000000000, 100.0, [['txid' => $tx('a'), 'timestamp' => 10, 'amount' => 3]], ['r1']), $stats, $addr, 99);
$two = poolMinerView($miner(7, 9000000000000000000, 50.0, [['txid' => $tx('b'), 'timestamp' => 20, 'amount' => 4]], ['r2', 'r3']), $stats, $addr, 99);
$single = poolCombinedView(['pool.monzero.org' => $one], ['pool.monzero.org' => 1000.0]);
foreach ($one as $k => $v) { if (in_array($k, ['workers', 'payments'], true)) continue; ok($single[$k] == $v, "one pool alone: $k is what it was"); }
$both = poolCombinedView(['pool.monzero.org' => $one, 'pool2.monzero.org' => $two], ['pool.monzero.org' => 1000.0, 'pool2.monzero.org' => 500.0]);
ok($both['pending_atomic'] === '12' && $both['paid_atomic'] === '18000000000000000000', 'amounts add up exactly, past 64 bits');
ok($both['hashrate_hps'] == 150.0 && $both['pool_share_percent'] == 10.0 && $both['active_workers'] === 3 && $both['complete'], 'rates and workers');
ok(array_column($both['payments'], 'pool') === ['Pool 2', 'Pool 1'], 'payments newest first, with their pool');
ok(array_column($both['workers'], 'name') === ['Worker connection 1', 'Worker connection 2', 'Worker connection 3'], 'workers numbered through');
$part = poolCombinedView(['pool.monzero.org' => null, 'pool2.monzero.org' => $two], ['pool.monzero.org' => null, 'pool2.monzero.org' => 500.0]);
ok(!$part['complete'] && $part['pending_atomic'] === '7' && $part['pools'][0] === ['name' => 'Pool 1', 'host' => 'pool.monzero.org', 'online' => false], 'a pool that is down is said');
try { poolCombinedView(['pool.monzero.org' => null], []); ok(false, 'none answers'); } catch (UnexpectedValueException) { ok(true, ''); }
$live = ['config' => ['fee' => 1.0, 'paymentsEnabled' => true, 'ports' => [['port' => 3333, 'solo' => false], ['port' => 4444, 'solo' => true]]], 'network' => ['height' => 9],
    'pool' => ['hashrate' => 10.0, 'miners' => 2, 'workers' => 3, 'totalBlocks' => 8, 'lastBlockFound' => 5000], 'solo' => ['enabled' => true, 'hashrate' => 5.0, 'miners' => 1, 'workers' => 1, 'totalBlocks' => 3, 'lastBlockFound' => 9000]];
$a = v1PoolState('pool.monzero.org', $live); $b = v1PoolState('pool2.monzero.org', $live); $c = v1PoolState('pool3.monzero.org', null);
ok($a['blocks_found'] === 8 && $a['last_block_at'] === 9 && $a['ports'] === ['shared' => [3333], 'solo' => [4444]], 'solo blocks are not counted twice');
$sum = v1PoolsCombined([$a, $b, $c]);
ok($sum['hashrate'] == 30.0 && $sum['miners'] === 6 && $sum['blocks_found'] === 16 && $sum['online'] === 2 && $sum['pools'] === 3 && !$sum['complete'], 'combined');
ok(v1PoolsCombined([$c])['last_block_at'] === null && v1PoolState('pool.monzero.org', ['pool' => 'x'])['online'] === false, 'nothing answers, nonsense answers');
echo "ok, $n checks\n";
