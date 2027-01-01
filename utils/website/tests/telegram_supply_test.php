<?php
// php utils/website/tests/telegram_supply_test.php : the bot's /supply and /rate, without the network
declare(strict_types=1);
$tmp = sys_get_temp_dir() . '/tg-supply-test-' . bin2hex(random_bytes(6));
mkdir($tmp, 0700); putenv("MONZERO_PRIVATE_DIR=$tmp");
register_shutdown_function(static function () use ($tmp): void { array_map('unlink', glob("$tmp/*")); rmdir($tmp); });
require dirname(__DIR__, 3) . '/website/lib/telegram.php';
$n = 0; function ok(bool $c, string $what): void { global $n; if (!$c) { fwrite(STDERR, "FAIL $what\n"); exit(1); } $n++; }
$answer = ['schema' => 'monzero-api-v1', 'data' => ['height' => 64206, 'total_atomic' => '1152615215994804248', 'circulating_atomic' => '1151602654254703122']];
$api = "$tmp/api.json"; file_put_contents($api, json_encode($answer));
file_put_contents("$tmp/telegram-config.php", '<?php return ' . var_export(['bot_token' => '123456:' . str_repeat('a', 35), 'webhook_secret' => str_repeat('b', 40), 'api' => 'http://127.0.0.1:9', 'supply_api' => $api], true) . ';');
$say = static fn(string $type, string $text): ?string => tgHandle(['message' => ['chat' => ['id' => $type === 'private' ? 5 : -100, 'type' => $type], 'from' => ['id' => 5, 'first_name' => 'Ann'], 'text' => $text]]);
foreach (['private', 'group', 'supergroup'] as $type) {
    $t = $say($type, '/supply');
    ok(str_contains($t, 'Circulating: 11,516,026 XMZ') && str_contains($t, 'Total mined: 11,526,152 XMZ') && str_contains($t, '168.75 XMZ per block'), "$type /supply");
    ok($say($type, '/supply@SomeBot') === $t && $say($type, '/circulating') === $t, "$type other spellings");
    $r = $say($type, '/rate');
    ok(str_contains($r, '168.75 XMZ') && str_contains($r, '121,500 XMZ, 1.05%') && $say($type, '/emission') === $r, "$type /rate");
}
ok(str_contains($say('group', '/help'), '/supply /rate') && str_contains($say('private', '/help'), '/rate - new XMZ'), 'both helps name them');
ok(str_contains($say('group', '/price'), 'NoirTrade'), '/price is unchanged');
$late = $answer; $late['data']['total_atomic'] = '9999000000000000000';
ok(str_contains(tgSupplyText($late, 'rate'), 'about 3.26 XMZ') && str_contains(tgSupplyText($late, 'rate'), 'reached its floor'), 'the floor');
$late['data']['total_atomic'] = '10900000000000000000';
ok(str_contains(tgSupplyText($late, 'supply'), '109,000,000 XMZ'), 'past 100 million and 64 bits');
foreach ([null, [], ['schema' => 'monzero-api-v1', 'error' => []], ['schema' => 'x'] + $answer] as $bad) ok(tgSupplyText($bad, 'supply') === null, 'unusable answer');
unlink($api);
ok(str_contains($say('group', '/supply'), 'not available right now'), 'API down: says so, no invented number');
echo "ok, $n checks\n\n", tgSupplyText($answer, 'supply'), "\n\n", tgSupplyText($answer, 'rate'), "\n";
