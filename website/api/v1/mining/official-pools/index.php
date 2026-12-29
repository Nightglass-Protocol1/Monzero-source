<?php
declare(strict_types=1);
// The Monzero project's own mining pools and whether each answers right now. There can be several,
// on different servers; each counts and pays what is mined on it. See v1PoolsObserve in ../../lib.php.
// (/api/v1/mining/pools is the wider catalogue of pools for Monzero, whoever runs them.)
require dirname(__DIR__, 2) . '/lib.php';
v1Begin(60);
try { $o = v1Pools(); }
catch (Throwable $e) { v1Unavailable(); }
$pools = $o['value']['pools'];
$online = array_values(array_filter($pools, static fn(array $p): bool => $p['online']));
v1Reply(['pools' => $pools, 'online' => count($online),
    'note' => 'Each pool is complete in itself: what is mined on a pool is counted and paid by that pool. A miner can name them all, and mines on the first one that answers.'],
    $o['observed_at'], 'each pool\'s own /api/stats');
