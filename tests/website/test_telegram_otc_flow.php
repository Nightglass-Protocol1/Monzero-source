<?php
// The Telegram OTC board end to end: webhook updates through tgHandle against a fake Telegram API
// (a php -S server on 127.0.0.1 that logs each call) and a throwaway database. Needs pdo_sqlite and
// mbstring, as the site does; skipped without them.
//   php tests/website/test_telegram_otc_flow.php
//   docker run --rm -v "$PWD":/src -w /src php:8.4-cli php tests/website/test_telegram_otc_flow.php
declare(strict_types=1);
if (!extension_loaded('pdo_sqlite') || !extension_loaded('mbstring')) { echo "telegram otc flow: skipped (needs pdo_sqlite and mbstring)\n"; exit(0); }

$dir = sys_get_temp_dir() . '/tg-otc-' . bin2hex(random_bytes(4));
mkdir($dir, 0700);
$log = "$dir/calls.jsonl";
$port = 38000 + random_int(0, 999);
// The fake API: every call is logged; a few methods answer like Telegram.
file_put_contents("$dir/router.php", <<<'PHP'
<?php
$method = basename(parse_url($_SERVER['REQUEST_URI'], PHP_URL_PATH));
$body = json_decode((string)file_get_contents('php://input'), true) ?: [];
file_put_contents(getenv('TG_LOG'), json_encode(['m' => $method, 'p' => $body]) . "\n", FILE_APPEND);
static $admins = [1];
$r = ['ok' => true, 'result' => true];
if ($method === 'sendMessage') $r['result'] = ['message_id' => random_int(1000, 999999)];
if ($method === 'getChatMember') $r['result'] = ['status' => in_array($body['user_id'] ?? 0, $admins, true) ? 'administrator' : 'member'];
if ($method === 'getChatAdministrators') $r['result'] = [['status' => 'creator', 'user' => ['id' => 1, 'first_name' => 'Nightglass', 'username' => 'nightglassdev']]];
header('Content-Type: application/json'); echo json_encode($r);
PHP);
$server = proc_open([PHP_BINARY, '-S', "127.0.0.1:$port", "$dir/router.php"], [['pipe', 'r'], ['file', '/dev/null', 'w'], ['file', '/dev/null', 'w']], $pipes, null, ['TG_LOG' => $log]);
register_shutdown_function(static function () use ($server, $dir) { proc_terminate($server); array_map('unlink', glob("$dir/*")); @rmdir($dir); });
for ($i = 0; $i < 50 && !@fsockopen('127.0.0.1', $port); $i++) usleep(100000);

$chatId = -1001234567890;
file_put_contents("$dir/telegram-config.php", '<?php return ' . var_export(['bot_token' => '12345678:' . str_repeat('A', 35), 'webhook_secret' => str_repeat('s', 40),
    'bot_username' => 'MonzeroBot', 'api' => "http://127.0.0.1:$port", 'verify_chat' => (string)$chatId, 'feed_chat' => (string)$chatId], true) . ';');
putenv("MONZERO_PRIVATE_DIR=$dir");
require __DIR__ . '/../../website/lib/telegram.php';

$n = 0;
function same($a, $b, string $what = ''): void { global $n; $n++; if ($a !== $b) { fwrite(STDERR, "FAIL $what\n got: " . var_export($a, true) . "\nwant: " . var_export($b, true) . "\n"); exit(1); } }
function calls(): array { global $log; $c = is_file($log) ? array_map(fn($l) => json_decode($l, true), file($log, FILE_IGNORE_NEW_LINES)) : []; @unlink($log); return $c; }
function methods(array $calls): array { return array_column($calls, 'm'); }
$mid = 1;
function msg(array $from, string $text, ?int $chat = null, string $type = 'supergroup'): array {
    global $chatId, $mid;
    return ['message' => ['message_id' => $mid++, 'chat' => ['id' => $chat ?? $chatId, 'type' => $type], 'from' => $from, 'text' => $text]];
}
$alice = ['id' => 7, 'first_name' => 'Alice', 'username' => 'alice_b'];
$bob = ['id' => 8, 'first_name' => 'Bob'];
$admin = ['id' => 1, 'first_name' => 'Nightglass'];

// /sell posts a card with the pair button and removes the command
same(tgHandle(msg($alice, '/sell 5000 XMZ for USDT at 0.012')), null, 'no text reply: the bot posted the card itself');
$c = calls();
same(methods($c), ['sendMessage', 'deleteMessage'], 'card, then the command removed');
same(str_starts_with($c[0]['p']['text'], "🟢 SELLING 5,000 XMZ"), true);
same($c[0]['p']['reply_markup']['inline_keyboard'][0][0]['url'], 'https://monzero.org/dex/#pro-USDT');
$card = (int)tgDb()->query('SELECT message_id FROM otc_cards WHERE user_id = 7')->fetchColumn();
same($card > 0, true, 'card stored');

// A bad order explains; a quick replacement waits; /cancel removes the card
same(str_contains((string)tgHandle(msg($alice, '/sell lots')), 'could not read'), true);
same(str_contains((string)tgHandle(msg($alice, '/buy 10 XMZ for SOL at 0.1')), 'min from now'), true, 'replace after 10 minutes');
calls();
same(tgHandle(msg($alice, '/cancel')), null);
$c = calls();
same($c[0], ['m' => 'deleteMessage', 'p' => ['chat_id' => $chatId, 'message_id' => $card]], 'the card is deleted');
same((int)tgDb()->query('SELECT COUNT(*) FROM otc_cards')->fetchColumn(), 0);
same(tgHandle(msg($alice, '/cancel')), 'You have no open OTC card.');

// Another group: no cards there
same(str_contains((string)tgHandle(msg($alice, '/sell 1 XMZ for SOL at 1', -100999)), 'official group only'), true);
// Private chat: pointed at the group
same(str_contains((string)tgHandle(msg($alice, '/sell 1 XMZ for SOL at 1', 7, 'private')), 'posted in the group'), true);
calls();

// An expired card is removed by the regular check
tgHandle(msg($bob, '/buy 2000 XMZ for BNB at 0.00002'));
calls();
tgDb()->exec('UPDATE otc_cards SET expires_at = 1');
same(tgOtcExpire(tgConfig(), time()), 1);
same(methods(calls()), ['deleteMessage']);

// A free-form trade post is deleted with one notice; a second within 10 minutes only deleted
same(str_contains((string)tgHandle(msg($bob, 'selling 5000 xmz dm me')), '/sell 5000 XMZ'), true, 'notice');
same(in_array('deleteMessage', methods(calls()), true), true, 'post deleted');
same(tgHandle(msg($bob, 'WTS 10k xmz pm me')), null, 'no second notice');
same(in_array('deleteMessage', methods(calls()), true), true);
// An ordinary question and an admin's post are left alone
same(tgHandle(msg($bob, 'where can I buy XMZ?')), null);
same(in_array('deleteMessage', methods(calls()), true), false);
same(tgHandle(msg($admin, 'selling 5000 xmz dm me')), null);
same(in_array('deleteMessage', methods(calls()), true), false, 'admin exempt');

// A name that passes for staff is muted on joining, and when posting
$fake = ['id' => 66, 'first_name' => 'Nightgіass', 'last_name' => 'Support'];
$join = ['message' => ['message_id' => $mid++, 'chat' => ['id' => $chatId, 'type' => 'supergroup'], 'from' => $fake, 'new_chat_members' => [$fake]]];
same(str_starts_with((string)tgHandle($join), '🚩 Muted Nightgіass Support'), true, 'muted at the door');
same(in_array('restrictChatMember', methods(calls()), true), true);
same(tgHandle(['message' => ['message_id' => $mid++, 'chat' => ['id' => $chatId, 'type' => 'supergroup'], 'from' => $bob, 'new_chat_members' => [$bob]]]), null, 'ordinary join');
same(in_array('restrictChatMember', methods(calls()), true), false);
same(str_starts_with((string)tgHandle(msg(['id' => 67, 'first_name' => 'Monzero Admin'], 'hi all')), '🚩 Muted'), true, 'renamed after joining');
calls();
// A caption counts as text
same(str_contains((string)tgHandle(['message' => ['message_id' => $mid++, 'chat' => ['id' => $chatId, 'type' => 'supergroup'], 'from' => ['id' => 9, 'first_name' => 'Cy'], 'caption' => 'buying xmz 0.01 each, inbox']]), '/sell'), true, 'caption');
calls();

// Switched off in the config: nothing is filtered
file_put_contents("$dir/telegram-config.php", str_replace("'feed_chat'", "'otc_filter' => false, 'feed_chat'", (string)file_get_contents("$dir/telegram-config.php")));
same(tgHandle(msg(['id' => 10, 'first_name' => 'Dee'], 'selling 5000 xmz dm me')), null);
same(calls(), [], 'off: no API call');

echo "telegram otc flow: $n checks passed\n";
