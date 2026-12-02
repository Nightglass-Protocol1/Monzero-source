<?php
declare(strict_types=1);
// Advent calendar state for monzero.org/advent/: today's door and, per door, the prize budget, what
// was given and how many won. No names, handles or addresses.
require_once __DIR__ . '/../lib/advent.php';
header('Content-Type: application/json');
header('Cache-Control: public, max-age=30');
header('X-Content-Type-Options: nosniff');
try {
    $state = advPublicState(time());
    $tg = @(static fn() => is_file(advPrivateDir() . '/telegram-config.php') ? require advPrivateDir() . '/telegram-config.php' : [])();
    $bot = is_array($tg) && is_string($tg['bot_username'] ?? null) && preg_match('/\A[A-Za-z0-9_]{5,32}\z/', $tg['bot_username']) ? $tg['bot_username'] : 'Monzero_bot';
    echo json_encode($state + ['bot' => $bot]);
} catch (Throwable $e) {
    http_response_code(503);
    echo json_encode(['running' => false, 'error' => 'unavailable']);
}
