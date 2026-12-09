<?php
declare(strict_types=1);
require dirname(__DIR__, 2) . '/lib.php';
v1Begin(15);
try { $o = v1NetworkObservation(); } catch (Throwable $e) { v1Unavailable(); }
$n = $o['value'];
try { $m = v1NetworkHashrate()['value']; } catch (Throwable $e) { $m = ['hashrate' => null]; }
$measured = $m['hashrate'] !== null;
v1Reply(['hashrate_estimate' => $measured ? $m['hashrate'] : round($n['difficulty'] / V1_TARGET_SECONDS, 2), 'unit' => 'H/s',
    'method' => $measured ? V1_HASHRATE_METHOD : 'next-block difficulty divided by the 120-second target (the newest blocks were unavailable); an estimate, not a measurement',
    'window_blocks' => $measured ? $m['blocks'] : null, 'window_seconds' => $measured ? $m['seconds'] : null,
    'difficulty_hashrate' => round($n['difficulty'] / V1_TARGET_SECONDS, 2),
    'height' => $n['height']], $o['observed_at'], V1_SOURCE);
