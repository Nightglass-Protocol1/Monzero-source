<?php
declare(strict_types=1);
if (realpath($_SERVER['SCRIPT_FILENAME'] ?? '') === __FILE__) { http_response_code(404); exit; }
// Shared read-only API v1 helpers. Only fixed node methods are reachable; no caller input is
// forwarded except a validated height or count. Responses use one envelope and error shape.

const V1_SCHEMA = 'monzero-api-v1';
const V1_NODE_RPC = 'https://node.monzero.org';
const V1_SOURCE = 'node.monzero.org public node';
const V1_MAX_RESPONSE_BYTES = 1048576;
const V1_TARGET_SECONDS = 120;
const V1_CLIENT_LIMIT = 60;   // requests per client per minute
const V1_TOTAL_LIMIT = 1200;  // requests per deployment per minute
const V1_ALLOWED_METHODS = ['get_info', 'get_last_block_header', 'get_block_header_by_height', 'get_block_headers_range', 'hard_fork_info', 'get_block'];

function v1Headers(int $maxAge): void {
    header('Content-Type: application/json; charset=utf-8');
    header('X-Content-Type-Options: nosniff');
    header('Referrer-Policy: no-referrer');
    // Public, credential-free, read-only data: any origin may read it, nothing else is allowed.
    header('Access-Control-Allow-Origin: *');
    header('Access-Control-Allow-Methods: GET, HEAD, OPTIONS');
    header('Cache-Control: ' . ($maxAge > 0 ? "public, max-age=$maxAge" : 'no-store'));
}

function v1Error(string $code, string $message, int $status, int $retryAfter = 0): never {
    http_response_code($status);
    header('Cache-Control: no-store');
    if ($retryAfter > 0) header("Retry-After: $retryAfter");
    echo json_encode(['schema' => V1_SCHEMA, 'error' => ['code' => $code, 'message' => $message]], JSON_UNESCAPED_SLASHES);
    exit;
}

function v1Reply(array $data, ?int $observedAt = null, ?string $source = null): never {
    $body = ['schema' => V1_SCHEMA, 'data' => $data];
    if ($observedAt !== null) $body['observed_at'] = $observedAt;
    if ($source !== null) $body['source'] = $source;
    $json = json_encode($body, JSON_UNESCAPED_SLASHES | JSON_UNESCAPED_UNICODE | JSON_THROW_ON_ERROR);
    if (($_SERVER['REQUEST_METHOD'] ?? '') !== 'HEAD') echo $json;
    exit;
}

// Start every endpoint: method check, allowed query keys, then rate limit.
function v1Begin(int $maxAge, array $allowedQuery = []): void {
    v1Headers($maxAge);
    $method = $_SERVER['REQUEST_METHOD'] ?? '';
    if ($method === 'OPTIONS') { http_response_code(204); exit; }
    if ($method !== 'GET' && $method !== 'HEAD') { header('Allow: GET, HEAD, OPTIONS'); v1Error('method_not_allowed', 'Only GET is supported.', 405); }
    foreach (array_keys($_GET) as $key) {
        if (!in_array($key, $allowedQuery, true)) v1Error('invalid_parameter', 'Unknown query parameter.', 400);
        if (!is_string($_GET[$key])) v1Error('invalid_parameter', 'Query parameters must be single values.', 400);
    }
    v1Throttle();
}

function v1StateDirectory(): string {
    $directory = sys_get_temp_dir() . '/monzero-api-v1-' . substr(hash('sha256', __DIR__), 0, 16);
    if (!file_exists($directory)) @mkdir($directory, 0700);
    if (!is_dir($directory) || is_link($directory) || (fileperms($directory) & 0077) !== 0
        || (function_exists('posix_geteuid') && fileowner($directory) !== posix_geteuid()))
        v1Error('unavailable', 'The API is temporarily unavailable.', 503, 5);
    return $directory;
}

// Fixed one-minute window. Clients are keyed by an HMAC of the address with a salt that is
// replaced every window, so stored keys cannot be linked to visitors across minutes.
function v1Throttle(): void {
    $path = v1StateDirectory() . '/throttle.json';
    if (is_link($path)) v1Error('unavailable', 'The API is temporarily unavailable.', 503, 5);
    $file = @fopen($path, 'c+');
    if (!$file || !flock($file, LOCK_EX)) v1Error('unavailable', 'The API is temporarily unavailable.', 503, 2);
    try {
        @chmod($path, 0600);
        $state = json_decode((string)stream_get_contents($file, 4194305), true);
        $now = time();
        if (!is_array($state) || !is_string($state['salt'] ?? null) || !is_int($state['window'] ?? null)
            || $state['window'] > $now || $state['window'] <= $now - 60 || !is_array($state['clients'] ?? null))
            $state = ['salt' => bin2hex(random_bytes(16)), 'window' => $now, 'total' => 0, 'clients' => []];
        $client = hash_hmac('sha256', (string)($_SERVER['REMOTE_ADDR'] ?? 'unknown'), $state['salt']);
        $retry = max(1, $state['window'] + 60 - $now);
        if (($state['clients'][$client] ?? 0) >= V1_CLIENT_LIMIT || ($state['total'] ?? 0) >= V1_TOTAL_LIMIT)
            v1Error('rate_limited', 'Too many requests. Retry after the indicated delay.', 429, $retry);
        $state['clients'][$client] = ($state['clients'][$client] ?? 0) + 1;
        $state['total'] = ($state['total'] ?? 0) + 1;
        $bytes = json_encode($state);
        rewind($file);
        if (!ftruncate($file, 0) || fwrite($file, $bytes) !== strlen($bytes)) v1Error('unavailable', 'The API is temporarily unavailable.', 503, 2);
        fflush($file);
    } finally {
        flock($file, LOCK_UN);
        fclose($file);
    }
}

function v1Transport(string $body, string $path = '/json_rpc'): array {
    if (!in_array($path, ['/json_rpc', '/get_transactions'], true)) throw new LogicException('Path not allowed');
    $url = V1_NODE_RPC . $path;
    if (function_exists('curl_init')) {
        // One handle for the whole request: calls after the first reuse the connection to the node.
        static $curl = null;
        $curl ??= curl_init();
        $response = '';
        curl_setopt_array($curl, [
            CURLOPT_URL => $url, CURLOPT_POST => true, CURLOPT_POSTFIELDS => $body,
            CURLOPT_HTTPHEADER => ['Content-Type: application/json'],
            CURLOPT_FOLLOWLOCATION => false, CURLOPT_PROTOCOLS => CURLPROTO_HTTPS,
            CURLOPT_WRITEFUNCTION => static function ($handle, string $chunk) use (&$response): int {
                if (strlen($response) + strlen($chunk) > V1_MAX_RESPONSE_BYTES) return 0;
                $response .= $chunk;
                return strlen($chunk);
            },
            CURLOPT_CONNECTTIMEOUT => 2, CURLOPT_TIMEOUT => 5,
        ]);
        $ok = curl_exec($curl);
        $status = curl_getinfo($curl, CURLINFO_RESPONSE_CODE);
        return [$ok === false ? false : $response, $status];
    }
    $context = stream_context_create(['http' => [
        'method' => 'POST', 'header' => "Content-Type: application/json\r\nConnection: close\r\n",
        'content' => $body, 'timeout' => 5, 'ignore_errors' => true, 'follow_location' => 0,
    ]]);
    $deadline = microtime(true) + 5;
    $stream = @fopen($url, 'rb', false, $context);
    if (!$stream) return [false, 0];
    $response = '';
    try {
        while (!feof($stream)) {
            $remaining = $deadline - microtime(true);
            if ($remaining <= 0) return [false, 0];
            stream_set_timeout($stream, (int)$remaining, max(1, (int)(($remaining - (int)$remaining) * 1000000)));
            $chunk = fread($stream, 8192);
            if ($chunk === false || stream_get_meta_data($stream)['timed_out']
                || strlen($response) + strlen($chunk) > V1_MAX_RESPONSE_BYTES) return [false, 0];
            $response .= $chunk;
        }
    } finally { fclose($stream); }
    preg_match('/^HTTP\/\S+\s+(\d{3})\b/', $http_response_header[0] ?? '', $match);
    return [$response, isset($match[1]) ? (int)$match[1] : 0];
}

function v1Rpc(string $method, array $params = []): array {
    if (!in_array($method, V1_ALLOWED_METHODS, true)) throw new LogicException('Method not allowed');
    $payload = ['jsonrpc' => '2.0', 'id' => 'api-v1', 'method' => $method];
    if ($params) $payload['params'] = $params;
    [$response, $status] = v1Transport(json_encode($payload));
    $data = is_string($response) ? json_decode($response, true) : null;
    $result = $status === 200 && is_array($data) ? ($data['result'] ?? null) : null;
    if (!is_array($result) || ($result['status'] ?? null) !== 'OK') throw new RuntimeException('Node request failed');
    return $result;
}

// Cache a node observation under a fixed name; concurrent misses wait on one refresher.
// With $staleFor, a refresh that fails answers with the last good value for that many seconds
// past its normal life (its own observed_at says how old it is) instead of failing the request.
function v1Cached(string $name, int $ttl, callable $fetch, int $staleFor = 0): array {
    if (!preg_match('/\A[a-z0-9-]{1,64}\z/', $name)) throw new LogicException('Invalid cache name');
    $path = v1StateDirectory() . "/cache-$name.json";
    if (is_link($path)) throw new RuntimeException('Cache unavailable');
    $file = @fopen($path, 'c+');
    if (!$file || !flock($file, LOCK_EX)) throw new RuntimeException('Cache unavailable');
    try {
        @chmod($path, 0600);
        $cached = json_decode((string)stream_get_contents($file, 2 * V1_MAX_RESPONSE_BYTES), true);
        $now = time();
        $age = is_array($cached) && is_int($cached['observed_at'] ?? null) && $cached['observed_at'] <= $now
            && is_array($cached['value'] ?? null) ? $now - $cached['observed_at'] : null;
        if ($age !== null && $age < $ttl) return $cached;
        try { $value = $fetch(); }
        catch (Throwable $e) {
            if ($age === null || $age >= $ttl + $staleFor) throw $e;
            error_log("Monzero API v1: $name not refreshed, answering with the value from $age seconds ago: " . $e->getMessage());
            return $cached;
        }
        $entry = ['observed_at' => $now, 'value' => $value];
        $bytes = json_encode($entry, JSON_THROW_ON_ERROR | JSON_UNESCAPED_SLASHES);
        rewind($file);
        if (ftruncate($file, 0) && fwrite($file, $bytes) === strlen($bytes)) fflush($file);
        return $entry;
    } finally {
        flock($file, LOCK_UN);
        fclose($file);
    }
}

function v1Hash(mixed $value): bool { return is_string($value) && preg_match('/\A[0-9a-f]{64}\z/', $value) === 1; }
function v1Uint(mixed $value): bool { return is_int($value) && $value >= 0; }

// Normalise one header; anything malformed makes the whole observation unavailable.
function v1Header(mixed $h): array {
    if (!is_array($h) || !v1Uint($h['height'] ?? null) || !v1Hash($h['hash'] ?? null) || !v1Hash($h['prev_hash'] ?? null)
        || !v1Uint($h['timestamp'] ?? null) || !v1Uint($h['difficulty'] ?? null) || $h['difficulty'] === 0
        || !v1Uint($h['reward'] ?? null) || !v1Uint($h['num_txes'] ?? null) || !v1Uint($h['block_size'] ?? null)
        || !v1Uint($h['depth'] ?? null) || !is_bool($h['orphan_status'] ?? null) || !v1Uint($h['major_version'] ?? null))
        throw new RuntimeException('Invalid block header');
    return [
        'height' => $h['height'], 'hash' => $h['hash'], 'prev_hash' => $h['prev_hash'], 'timestamp' => $h['timestamp'],
        'difficulty' => (string)$h['difficulty'], 'reward_atomic' => (string)$h['reward'],
        'transactions' => $h['num_txes'], 'size_bytes' => $h['block_size'],
        'weight' => v1Uint($h['block_weight'] ?? null) ? $h['block_weight'] : null,
        'depth' => $h['depth'], 'orphan' => $h['orphan_status'], 'major_version' => $h['major_version'],
    ];
}

// get_info plus the matching tip header; mismatched or non-mainnet observations are refused.
function v1NetworkObservation(): array {
    return v1Cached('network', 15, static function (): array {
        $info = v1Rpc('get_info');
        $tip = v1Rpc('get_last_block_header');
        $header = v1Header($tip['block_header'] ?? null);
        if (($info['nettype'] ?? null) !== 'mainnet' || !v1Uint($info['height'] ?? null) || !v1Uint($info['difficulty'] ?? null)
            || $info['difficulty'] === 0 || !is_bool($info['synchronized'] ?? null)
            || $header['height'] !== $info['height'] - 1 || !hash_equals((string)($info['top_block_hash'] ?? ''), $header['hash']))
            throw new RuntimeException('Inconsistent network observation');
        return ['height' => $info['height'], 'difficulty' => $info['difficulty'], 'synchronized' => $info['synchronized'],
            'tx_pool_size' => v1Uint($info['tx_pool_size'] ?? null) ? $info['tx_pool_size'] : null, 'tip' => $header];
    });
}

// Network hashrate measured from the chain: the work of the newest V1_HASHRATE_BLOCKS blocks (sum of
// their difficulties) over the time they took. Difficulty / 120 s alone lags badly when miners join
// or leave (2026-12-09: it read 3.15 MH/s while blocks came every ~8 minutes at ~1 MH/s).
const V1_HASHRATE_BLOCKS = 30;   // about an hour at the 120-second target

function v1HashrateFromHeaders(array $headers): ?float {
    if (count($headers) < 2) return null;
    usort($headers, static fn($a, $b) => $a['height'] <=> $b['height']);
    $span = $headers[count($headers) - 1]['timestamp'] - $headers[0]['timestamp'];
    if ($span <= 0) return null;
    $work = 0.0;
    foreach (array_slice($headers, 1) as $h) $work += (float)$h['difficulty'];
    return $work / $span;
}

// ['hashrate' => H/s or null, 'blocks' => headers used, 'seconds' => their span]; cached 60 s.
function v1NetworkHashrate(): array {
    return v1Cached('network-hashrate', 60, static function (): array {
        $tip = v1NetworkObservation()['value']['tip']['height'];
        $start = max(0, $tip - V1_HASHRATE_BLOCKS);
        $range = v1Rpc('get_block_headers_range', ['start_height' => $start, 'end_height' => $tip]);
        $headers = array_map('v1Header', $range['headers'] ?? []);
        if (count($headers) !== $tip - $start + 1) throw new RuntimeException('Missing block headers');
        $rate = v1HashrateFromHeaders($headers);
        return ['hashrate' => $rate === null ? null : round($rate, 2), 'blocks' => count($headers) - 1,
            'seconds' => max(array_column($headers, 'timestamp')) - min(array_column($headers, 'timestamp')), 'height' => $tip + 1];
    });
}

// The measured rate, else difficulty / target when the chain gives no usable span.
function v1HashrateOrFallback(int|string $difficulty): float {
    try { $m = v1NetworkHashrate()['value']['hashrate']; } catch (Throwable $e) { $m = null; }
    return $m !== null ? (float)$m : (float)$difficulty / V1_TARGET_SECONDS;
}

const V1_HASHRATE_METHOD = 'work of the newest 30 blocks (sum of their difficulties) divided by the seconds they took; an estimate from the chain, not a count of miners';

// Reviewed site catalogs are read from disk with a size bound; they never contain secrets.
function v1Catalog(string $relative, string $schema): array {
    $path = dirname(__DIR__, 2) . '/' . $relative;
    $bytes = @file_get_contents($path, false, null, 0, 4194305);
    $data = is_string($bytes) && strlen($bytes) <= 4194304 ? json_decode($bytes, true) : null;
    if (!is_array($data) || ($data['schema'] ?? null) !== $schema || !is_array($data['records'] ?? null)
        || !is_string($data['updated_at'] ?? null)) v1Error('unavailable', 'This catalog is temporarily unavailable.', 503, 30);
    return $data;
}

function v1Unavailable(): never {
    error_log('Monzero API v1: node observation unavailable');
    v1Error('node_unavailable', 'Mainnet data is temporarily unavailable. Please retry.', 502, 5);
}

// --- Supply, computed exactly from the chain ---
// Each block mints its coinbase minus its transaction fees (what the core counts as generated
// coins). Starting from a checkpoint audited on 2026-10-20 (all 13,148 blocks from genesis checked:
// none minted more than the emission rule allows), new blocks are added as they come; a block that
// mints more than allowed stops the calculation. The checkpoint moves to 200 blocks below the tip
// and is checked against the block hash, so a reorganisation cannot leave a wrong total.
// Walked from the previous seed (block 33,804) on 1 Jan 2027 with the same per-block emission check
const V1_SUPPLY_SEED = ['height' => 63230, 'generated' => '1136146721004250097', 'hash' => 'a488e3649c366dece12ccdb24d39c5afa537bfae2b17c6068f8a44090c486520'];
const V1_MONEY_SUPPLY = '10000000000000000000';
const V1_TAIL_REWARD = 326000000000;
const V1_SPEED_SHIFT = 19;
const V1_UNLOCK_BLOCKS = 60;
const V1_SUPPLY_DEPTH = 200;   // blocks this deep are final: walked once, then the checkpoint moves past them
const V1_SUPPLY_STEP = 150;    // blocks whose fees are asked of the node per request at most (see v1SupplyWalk)
const V1_SUPPLY_STALE = 3600;  // a failed refresh answers with the last total for up to this long (see v1Cached)

// Fees of one block, asked by hash so the answer can only belong to that block.
function v1BlockFees(string $hash): int {
    $block = v1Rpc('get_block', ['hash' => $hash]);
    if (($block['block_header']['hash'] ?? null) !== $hash) throw new RuntimeException('Wrong block');
    $hashes = $block['tx_hashes'] ?? [];
    if (!is_array($hashes) || !$hashes) return 0;
    foreach ($hashes as $h) if (!v1Hash($h)) throw new RuntimeException('Bad transaction hash');
    // Pruned: the fee is in the part that is never pruned, and a block of large payouts would
    // otherwise exceed V1_MAX_RESPONSE_BYTES (blocks 33,420 and 33,955 are about 1.1 MB in full)
    [$response, $status] = v1Transport(json_encode(['txs_hashes' => array_values($hashes), 'decode_as_json' => true, 'prune' => true]), '/get_transactions');
    $data = is_string($response) ? json_decode($response, true) : null;
    if ($status !== 200 || ($data['status'] ?? null) !== 'OK' || count($data['txs'] ?? []) !== count($hashes)) throw new RuntimeException('Transactions unavailable');
    $fees = 0;
    foreach ($data['txs'] as $tx) {
        $json = json_decode((string)($tx['as_json'] ?? ''), true);
        $fee = $json['rct_signatures']['txnFee'] ?? null;
        if (!is_int($fee) || $fee < 0) throw new RuntimeException('Unknown fee');
        $fees += $fee;
    }
    return $fees;
}

// One pass from a checkpoint to the tip. $headerAt(height) gives a block header and $feesOf(hash)
// a block's fees: the costly part, two node requests for each block that has transactions.
//   * Blocks at least V1_SUPPLY_DEPTH deep are final. They are walked once; the checkpoint then
//     moves past them.
//   * The newer blocks are walked on every pass, because a reorganisation can still replace them.
//     Their fees are remembered by block hash ($known), so a pass asks the node only about blocks
//     it has not seen, and a replaced block (another hash) is asked again.
//   * A pass asks for at most V1_SUPPLY_STEP blocks' fees. A long walk (a new deployment, a
//     cleared temporary directory) stops there and asks for a retry; what it learned is saved.
// $persist(checkpoint or null, fees) saves progress: every 25 blocks asked, and when the pass
// ends, however it ends.
function v1SupplyWalk(array $checkpoint, int $tip, callable $headerAt, callable $feesOf, array $known, callable $persist): array {
    $generated = gmp_init($checkpoint['generated']);
    $cap = gmp_init(V1_MONEY_SUPPLY);
    $final = $tip - V1_SUPPLY_DEPTH;
    $next = null;
    $atUnlock = null;
    $recent = [];
    $asked = 0;
    $unsaved = 0;
    $complete = false;
    try {
        for ($height = $checkpoint['height'] + 1; $height <= $tip; $height++) {
            $h = $headerAt($height);
            if (!is_array($h) || !is_int($h['reward'] ?? null) || !v1Hash($h['hash'] ?? null)) throw new RuntimeException('Missing block header');
            $fees = 0;
            if ((int)($h['num_txes'] ?? 0) > 0) {
                $fees = $known[$h['hash']] ?? null;
                if (!is_int($fees) || $fees < 0) {
                    if ($asked >= V1_SUPPLY_STEP) throw new RuntimeException('Supply is catching up with the chain; retry shortly');
                    $fees = $feesOf($h['hash']);
                    $asked++;
                    $unsaved++;
                }
                if ($height > $final) $recent[$h['hash']] = $fees;
            }
            $allowed = gmp_div_q(gmp_sub($cap, $generated), gmp_pow(2, V1_SPEED_SHIFT));
            if (gmp_cmp($allowed, V1_TAIL_REWARD) < 0) $allowed = gmp_init(V1_TAIL_REWARD);
            $minted = gmp_sub(gmp_init($h['reward']), $fees);
            if (gmp_cmp($minted, $allowed) > 0) throw new RuntimeException("Block $height minted more than allowed");
            $generated = gmp_add($generated, $minted);
            if ($height === $tip - V1_UNLOCK_BLOCKS) $atUnlock = gmp_strval($generated);
            if ($height <= $final) $next = ['height' => $height, 'generated' => gmp_strval($generated), 'hash' => $h['hash']];
            if ($unsaved >= 25) { $persist($next, $recent + $known); $unsaved = 0; }
        }
        $complete = true;
    } finally {
        // A finished pass keeps only the fees of blocks that can still change; an unfinished one
        // keeps everything it knew as well, for the passes that follow.
        $persist($next, $complete ? $recent : $recent + $known);
    }
    return ['height' => $tip + 1, 'total_atomic' => gmp_strval($generated), 'circulating_atomic' => $atUnlock ?? gmp_strval($generated)];
}

function v1Supply(): array {
    return v1Cached('supply', 300, static function (): array {
        $directory = v1StateDirectory();
        $path = "$directory/supply-checkpoint.json";
        $feesPath = "$directory/supply-fees.json";
        $saved = json_decode((string)@file_get_contents($path), true);
        $checkpoint = is_array($saved) && is_int($saved['height'] ?? null) && $saved['height'] >= V1_SUPPLY_SEED['height'] ? $saved : V1_SUPPLY_SEED;
        $known = json_decode((string)@file_get_contents($feesPath), true);
        $info = v1Rpc('get_info');
        $tip = (int)$info['height'] - 1;
        if ($tip < $checkpoint['height']) throw new RuntimeException('The node is behind the saved checkpoint');
        // Headers come 1,000 at a time, as the walk reaches them.
        $byHeight = [];
        $headerAt = static function (int $height) use ($tip, &$byHeight): ?array {
            if (!isset($byHeight[$height])) {
                $byHeight = [];
                $range = v1Rpc('get_block_headers_range', ['start_height' => $height, 'end_height' => min($tip, $height + 999)]);
                foreach ($range['headers'] ?? [] as $h) $byHeight[(int)$h['height']] = $h;
            }
            return $byHeight[$height] ?? null;
        };
        if (($headerAt($checkpoint['height'])['hash'] ?? null) !== $checkpoint['hash']) {
            if ($checkpoint !== V1_SUPPLY_SEED) { @unlink($path); throw new RuntimeException('Checkpoint left the main chain; recomputing from the audited seed'); }
            throw new RuntimeException('Audited checkpoint is not on this chain');
        }
        $persist = static function (?array $next, array $fees) use ($path, $feesPath): void {
            if ($next) @file_put_contents($path, json_encode($next), LOCK_EX);
            @file_put_contents($feesPath, json_encode((object)array_slice($fees, 0, 1000, true)), LOCK_EX);
        };
        return v1SupplyWalk($checkpoint, $tip, $headerAt, 'v1BlockFees', is_array($known) ? $known : [], $persist);
    }, V1_SUPPLY_STALE);
}

// Atomic units to a decimal XMZ string (11 decimals, trailing zeros trimmed).
function v1Xmz(string $atomic): string {
    $padded = str_pad($atomic, 12, '0', STR_PAD_LEFT);
    $fraction = rtrim(substr($padded, -11), '0');
    return substr($padded, 0, -11) . ($fraction !== '' ? '.' . $fraction : '');
}

// --- Blocks found outside the official pool (solo miners or other pools) ---
// The pool's public API lists its newest 50 blocks. Each call remembers them, so as long as the
// endpoint is called at least once in every 50 pool blocks the window grows to V1_SOLO_WINDOW
// blocks; if a gap appears, the window starts again from what the pool lists now. A chain block
// whose hash is not one of the pool's was found by someone else. Nothing is guessed: the response
// gives the exact heights it covers.
const V1_POOL_STATS = 'https://pool.monzero.org/api/stats';
const V1_POOL_BLOCKS = 'https://pool.monzero.org/api/blocks?limit=1000';   // newer pools: a whole day at once
const V1_SOLO_WINDOW = 720;    // blocks, about a day at the 120-second target

final class V1PoolUnavailable extends RuntimeException {}

function v1PoolGet(string $url): ?array {
    $ch = curl_init($url);
    curl_setopt_array($ch, [CURLOPT_RETURNTRANSFER => true, CURLOPT_CONNECTTIMEOUT => 3, CURLOPT_TIMEOUT => 8,
        CURLOPT_FOLLOWLOCATION => false, CURLOPT_PROTOCOLS => CURLPROTO_HTTPS, CURLOPT_USERAGENT => 'monzero.org-api-v1',
        CURLOPT_MAXFILESIZE => V1_MAX_RESPONSE_BYTES]);
    $body = curl_exec($ch);
    $ok = is_string($body) && curl_getinfo($ch, CURLINFO_RESPONSE_CODE) === 200 && strlen($body) <= V1_MAX_RESPONSE_BYTES;
    curl_close($ch);
    $data = $ok ? json_decode($body, true) : null;
    return is_array($data) ? $data : null;
}

// The official pool's found blocks (height => hash) and its reported hashrate. /api/blocks lists
// up to a day's worth; a pool without it still lists its newest 50 in /api/stats.
function v1PoolBlocks(): array {
    $stats = v1PoolGet(V1_POOL_STATS);
    $long = v1PoolGet(V1_POOL_BLOCKS);
    $list = is_array($long['blocks'] ?? null) && $long['blocks'] ? $long['blocks'] : ($stats['pool']['blocks'] ?? null);
    if (!is_array($list) || !$list) throw new V1PoolUnavailable('Pool data unavailable');
    $data = $stats ?? [];
    $blocks = [];
    foreach ($list as $b) {
        if (!is_array($b) || !v1Uint($b['height'] ?? null) || !v1Hash($b['hash'] ?? null)) throw new V1PoolUnavailable('Pool data malformed');
        $blocks[$b['height']] = $b['hash'];
    }
    // The block list holds shared (PPLNS) and solo blocks, so the hashrate is both sides together
    $num = static fn($v): ?float => is_int($v) || is_float($v) ? max(0.0, (float)$v) : null;
    $shared = $num($data['pool']['hashrate'] ?? null);
    $solo = ($data['solo']['enabled'] ?? false) === true ? $num($data['solo']['hashrate'] ?? null) : 0.0;
    return ['blocks' => $blocks, 'hashrate' => $shared === null ? null : $shared + ($solo ?? 0.0)];
}

// --- The Monzero pools: several, on different servers, each complete in itself (own node, wallet,
// balances and payouts), so that one being down leaves the others mining. Each pool's own API
// (https://<host>/api/stats and the rest) speaks for that pool alone and is what other sites read:
// it does not change. Only here are the pools put side by side and added up.
const V1_POOLS = ['pool.monzero.org' => 'Pool 1', 'pool2.monzero.org' => 'Pool 2', 'pool3.monzero.org' => 'Pool 3'];
const V1_POOL_FIRST = 'pool.monzero.org';

// Several pools asked at the same moment, so one that is down costs its own wait once, not in turn.
function v1PoolGetAll(array $urls): array {
    $multi = curl_multi_init(); $handles = [];
    foreach ($urls as $key => $url) {
        $ch = curl_init($url);
        curl_setopt_array($ch, [CURLOPT_RETURNTRANSFER => true, CURLOPT_CONNECTTIMEOUT => 3, CURLOPT_TIMEOUT => 8,
            CURLOPT_FOLLOWLOCATION => false, CURLOPT_PROTOCOLS => CURLPROTO_HTTPS, CURLOPT_USERAGENT => 'monzero.org-api-v1',
            CURLOPT_MAXFILESIZE => V1_MAX_RESPONSE_BYTES]);
        curl_multi_add_handle($multi, $ch); $handles[$key] = $ch;
    }
    do { $state = curl_multi_exec($multi, $running); if ($running) curl_multi_select($multi, 0.5); } while ($running && $state === CURLM_OK);
    $answers = [];
    foreach ($handles as $key => $ch) {
        $body = (string)curl_multi_getcontent($ch);
        $data = curl_getinfo($ch, CURLINFO_RESPONSE_CODE) === 200 && curl_errno($ch) === 0 && strlen($body) <= V1_MAX_RESPONSE_BYTES ? json_decode($body, true) : null;
        $answers[$key] = is_array($data) ? $data : null;
        curl_multi_remove_handle($multi, $ch); curl_close($ch);
    }
    curl_multi_close($multi);
    return $answers;
}

// One pool's state as its own /api/stats gives it (null: it did not answer)
function v1PoolState(string $host, ?array $s): array {
    $num = static fn($v): ?float => (is_int($v) || is_float($v)) && is_finite((float)$v) ? max(0.0, (float)$v) : null;
    $int = static fn($v): ?int => is_int($v) && $v >= 0 ? $v : null;
    $state = ['name' => V1_POOLS[$host], 'host' => $host, 'url' => "https://$host/", 'online' => false];
    if (!is_array($s) || !is_array($s['pool'] ?? null) || !is_array($s['config'] ?? null)) return $state;
    $solo = ($s['solo']['enabled'] ?? false) === true ? $s['solo'] : [];
    $ports = ['shared' => [], 'solo' => []];
    foreach (is_array($s['config']['ports'] ?? null) ? $s['config']['ports'] : [] as $p) {
        if (!is_array($p) || !is_int($p['port'] ?? null) || $p['port'] < 1 || $p['port'] > 65535) continue;
        $ports[($p['solo'] ?? false) === true ? 'solo' : 'shared'][] = $p['port'];
    }
    $last = max($int($s['pool']['lastBlockFound'] ?? null) ?? 0, $int($solo['lastBlockFound'] ?? null) ?? 0);
    $sharedRate = $num($s['pool']['hashrate'] ?? null) ?? 0.0; $soloRate = $num($solo['hashrate'] ?? null) ?? 0.0;
    return ['online' => true,
        'miners' => ($int($s['pool']['miners'] ?? null) ?? 0) + ($int($solo['miners'] ?? null) ?? 0),
        'workers' => ($int($s['pool']['workers'] ?? null) ?? 0) + ($int($solo['workers'] ?? null) ?? 0),
        'hashrate' => round($sharedRate + $soloRate, 2), 'hashrate_shared' => round($sharedRate, 2), 'hashrate_solo' => round($soloRate, 2),
        // pool.totalBlocks counts shared and solo blocks together
        'blocks_found' => $int($s['pool']['totalBlocks'] ?? null) ?? 0,
        'height' => $int($s['network']['height'] ?? null),
        'last_block_at' => $last > 0 ? intdiv($last, 1000) : null,
        'fee_percent' => $num($s['config']['fee'] ?? null),
        'payments_enabled' => ($s['config']['paymentsEnabled'] ?? null) === true,
        'ports' => $ports] + $state;
}

// The pools that answer, added up. A miner connected to two pools counts on both.
function v1PoolsCombined(array $pools): array {
    $up = array_values(array_filter($pools, static fn(array $p): bool => $p['online']));
    $sum = static fn(string $key): int|float => array_sum(array_column($up, $key));
    $last = array_filter(array_column($up, 'last_block_at'));
    return ['pools' => count($pools), 'online' => count($up), 'complete' => count($up) === count($pools),
        'hashrate' => round($sum('hashrate'), 2), 'hashrate_shared' => round($sum('hashrate_shared'), 2), 'hashrate_solo' => round($sum('hashrate_solo'), 2),
        'miners' => $sum('miners'), 'workers' => $sum('workers'), 'blocks_found' => $sum('blocks_found'),
        'last_block_at' => $last ? max($last) : null];
}

// A pool is listed from the first time it answers; after that it stays listed when it is down.
function v1PoolsSeen(): array {
    $saved = json_decode((string)@file_get_contents(v1StateDirectory() . '/pools-seen.json'), true);
    return is_array($saved) ? array_values(array_filter(array_keys(V1_POOLS), static fn(string $h): bool => in_array($h, $saved, true))) : [];
}

function v1PoolsObserve(): array {
    $seen = v1PoolsSeen(); $urls = []; $pools = [];
    foreach (V1_POOLS as $host => $_) $urls[$host] = "https://$host/api/stats";
    foreach (v1PoolGetAll($urls) as $host => $stats) {
        $state = v1PoolState($host, $stats);
        if ($state['online'] || $host === V1_POOL_FIRST || in_array($host, $seen, true)) $pools[] = $state;
    }
    $now = array_column($pools, 'host');
    if ($now !== $seen) @file_put_contents(v1StateDirectory() . '/pools-seen.json', json_encode($now), LOCK_EX);
    return ['pools' => $pools, 'combined' => v1PoolsCombined($pools)];
}

function v1Pools(): array { return v1Cached('official-pools', 60, 'v1PoolsObserve'); }

// The blocks and hashrate of the pools after the first one, for the comparison below. One that does
// not answer adds nothing now; what it listed before is remembered with the rest.
function v1OtherPoolBlocks(): array {
    $urls = [];
    foreach (V1_POOLS as $host => $_) if ($host !== V1_POOL_FIRST) { $urls["$host stats"] = "https://$host/api/stats"; $urls["$host blocks"] = "https://$host/api/blocks?limit=1000"; }
    $blocks = []; $rate = 0.0;
    foreach (v1PoolGetAll($urls) as $key => $data) {
        [$host, $what] = explode(' ', $key);
        if ($what === 'stats') $rate += v1PoolState($host, $data)['hashrate'] ?? 0.0;
        else foreach (is_array($data['blocks'] ?? null) ? $data['blocks'] : [] as $b)
            if (is_array($b) && v1Uint($b['height'] ?? null) && v1Hash($b['hash'] ?? null)) $blocks[$b['height']][] = $b['hash'];
    }
    return ['blocks' => $blocks, 'hashrate' => $rate];
}

function v1SoloMining(): array {
    // Its own cache file name (the first one could not be opened on the live server); if the
    // cache still cannot be used, the window is computed for this request alone
    try { return v1Cached('solo-window', 120, 'v1SoloCompute'); }
    catch (RuntimeException $e) {
        if ($e->getMessage() !== 'Cache unavailable') throw $e;
        return ['observed_at' => time(), 'value' => v1SoloCompute()];
    }
}

function v1SoloCompute(): array {
    return (static function (): array {
        $network = v1NetworkObservation()['value'];
        $tip = $network['tip']['height'];
        $pool = v1PoolBlocks();
        $path = v1StateDirectory() . '/pool-blocks.json';
        $saved = json_decode((string)@file_get_contents($path), true);
        $known = is_array($saved['blocks'] ?? null) ? $saved['blocks'] : [];
        $listFrom = min(array_keys($pool['blocks']));
        // The pool's list holds every block it found from its oldest entry up; joined to what was
        // remembered only when the two cover the heights in between
        $from = is_int($saved['covered_from'] ?? null) && is_int($saved['covered_to'] ?? null) && $listFrom <= $saved['covered_to'] + 1
            ? min($saved['covered_from'], $listFrom) : $listFrom;
        $from = max($from, $tip - V1_SOLO_WINDOW + 1);
        $blocks = [];
        foreach ($known as $h => $hash) if ((int)$h >= $from && v1Hash($hash)) $blocks[(int)$h] = $hash;
        foreach ($pool['blocks'] as $h => $hash) if ($h >= $from) $blocks[$h] = $hash;
        // The project's other pools are the official pool too, not outside miners. Two pools can
        // each have found a block at one height; the one on the chain counts (checked by hash)
        $others = v1OtherPoolBlocks(); $more = [];
        foreach (is_array($saved['others'] ?? null) ? $saved['others'] : [] as $h => $hashes) if ((int)$h >= $from && is_array($hashes)) $more[(int)$h] = array_values(array_filter($hashes, 'v1Hash'));
        foreach ($others['blocks'] as $h => $hashes) if ($h >= $from) $more[$h] = array_values(array_unique(array_merge($more[$h] ?? [], $hashes)));
        @file_put_contents($path, json_encode(['covered_from' => $from, 'covered_to' => $tip, 'blocks' => $blocks, 'others' => $more]), LOCK_EX);

        // In chunks: one 720-header answer is about 0.6 MB, slow over the website's link to the node
        $headers = [];
        for ($start = $from; $start <= $tip; $start += 240) {
            $range = v1Rpc('get_block_headers_range', ['start_height' => $start, 'end_height' => min($tip, $start + 239)]);
            foreach ($range['headers'] ?? [] as $h) $headers[] = v1Header($h);
        }
        if (count($headers) !== $tip - $from + 1) throw new RuntimeException('Missing block headers');
        $poolCount = 0; $outside = [];
        foreach ($headers as $h) {
            if (($blocks[$h['height']] ?? null) === $h['hash'] || in_array($h['hash'], $more[$h['height']] ?? [], true)) $poolCount++;
            else $outside[] = ['height' => $h['height'], 'hash' => $h['hash'], 'timestamp' => $h['timestamp'], 'reward_atomic' => $h['reward_atomic']];
        }
        return ['from' => $from, 'to' => $tip, 'pool_blocks' => $poolCount, 'outside' => $outside,
            'difficulty' => $network['difficulty'], 'reward_atomic' => $network['tip']['reward_atomic'],
            'pool_hashrate' => $pool['hashrate'] === null ? null : $pool['hashrate'] + $others['hashrate'], 'height' => $network['height']];
    })();
}
