<?php
declare(strict_types=1);
// Server-side Monzero public address validation, mirroring get_account_address_from_str
// (src/cryptonote_basic/cryptonote_basic_impl.cpp) and payments/request/address.mjs.
// Needs the gmp extension for the ed25519 point check.
if (realpath($_SERVER['SCRIPT_FILENAME'] ?? '') === __FILE__) { http_response_code(404); exit; }

const XMZ_PREFIXES = [
    'mainnet' => ['standard' => 86, 'integrated' => 87, 'subaddress' => 88],
    'testnet' => ['standard' => 111, 'integrated' => 112, 'subaddress' => 113],
    'stagenet' => ['standard' => 131, 'integrated' => 132, 'subaddress' => 133],
];
const XMZ_BASE58 = '123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz';
const XMZ_BLOCK_SIZES = [0, 2, 3, 5, 6, 7, 9, 10, 11];

function xmzRotl(int $x, int $n): int {
    if ($n === 0) return $x;
    // PHP's >> is arithmetic, so mask the bits shifted in from the sign.
    return ($x << $n) | (($x >> (64 - $n)) & ((1 << $n) - 1));
}

// Original Keccak-256 (cn_fast_hash): padding byte 0x01, not NIST SHA3's 0x06.
function xmzKeccak256(string $input): string {
    static $rc = null;
    if ($rc === null) {
        $rc = [];
        foreach (['0000000000000001', '0000000000008082', '800000000000808a', '8000000080008000', '000000000000808b', '0000000080000001',
            '8000000080008081', '8000000000008009', '000000000000008a', '0000000000000088', '0000000080008009', '000000008000000a',
            '000000008000808b', '800000000000008b', '8000000000008089', '8000000000008003', '8000000000008002', '8000000000000080',
            '000000000000800a', '800000008000000a', '8000000080008081', '8000000000008080', '0000000080000001', '8000000080008008'] as $hex)
            $rc[] = unpack('J', hex2bin($hex))[1];
    }
    $rot = [0, 1, 62, 28, 27, 36, 44, 6, 55, 20, 3, 10, 43, 25, 39, 41, 45, 15, 21, 8, 18, 2, 61, 56, 14];
    $rate = 136;
    $padded = $input . "\x01";
    $padded .= str_repeat("\x00", (($rate - strlen($padded) % $rate) % $rate));
    $padded[strlen($padded) - 1] = chr(ord($padded[strlen($padded) - 1]) | 0x80);
    $s = array_fill(0, 25, 0);
    foreach (str_split($padded, $rate) as $block) {
        $lanes = array_values(unpack('P17', $block));
        for ($i = 0; $i < 17; $i++) $s[$i] ^= $lanes[$i];
        for ($round = 0; $round < 24; $round++) {
            $c = [];
            for ($x = 0; $x < 5; $x++) $c[$x] = $s[$x] ^ $s[$x + 5] ^ $s[$x + 10] ^ $s[$x + 15] ^ $s[$x + 20];
            for ($x = 0; $x < 5; $x++) {
                $d = $c[($x + 4) % 5] ^ xmzRotl($c[($x + 1) % 5], 1);
                for ($y = 0; $y < 25; $y += 5) $s[$x + $y] ^= $d;
            }
            $b = [];
            for ($x = 0; $x < 5; $x++) for ($y = 0; $y < 5; $y++) $b[$y + 5 * ((2 * $x + 3 * $y) % 5)] = xmzRotl($s[$x + 5 * $y], $rot[$x + 5 * $y]);
            for ($x = 0; $x < 5; $x++) for ($y = 0; $y < 5; $y++) $s[$x + 5 * $y] = $b[$x + 5 * $y] ^ ((~$b[($x + 1) % 5 + 5 * $y]) & $b[($x + 2) % 5 + 5 * $y]);
            $s[0] ^= $rc[$round];
        }
    }
    return substr(pack('P4', $s[0], $s[1], $s[2], $s[3]), 0, 32);
}

function xmzBase58Decode(string $text): ?string {
    $full = intdiv(strlen($text), 11);
    $lastSize = array_search(strlen($text) % 11, XMZ_BLOCK_SIZES, true);
    if ($text === '' || $lastSize === false) return null;
    $out = '';
    foreach (str_split($text, 11) as $index => $chunk) {
        $size = $index < $full ? 8 : $lastSize;
        $value = gmp_init(0);
        foreach (str_split($chunk) as $ch) {
            $digit = strpos(XMZ_BASE58, $ch);
            if ($digit === false) return null;
            $value = gmp_add(gmp_mul($value, 58), $digit);
        }
        if (gmp_cmp($value, gmp_pow(2, 8 * $size)) >= 0) return null;
        $out .= str_pad(gmp_export($value, 1, GMP_MSW_FIRST | GMP_BIG_ENDIAN), $size, "\x00", STR_PAD_LEFT);
    }
    return $out;
}

function xmzReadVarint(string $bytes): ?array {
    $value = 0;
    for ($i = 0; $i < min(strlen($bytes), 9); $i++) {
        $byte = ord($bytes[$i]);
        $value |= ($byte & 0x7f) << (7 * $i);
        if (!($byte & 0x80)) return ($i > 0 && $byte === 0) ? null : [$value, $i + 1];
    }
    return null;
}

// crypto::check_key: canonical y below p, decompressible, and not negative zero.
function xmzValidPoint(string $key): bool {
    static $p = null, $d, $sqrtm1;
    if ($p === null) {
        $p = gmp_sub(gmp_pow(2, 255), 19);
        $d = gmp_mod(gmp_mul(-121665, gmp_powm(121666, gmp_sub($p, 2), $p)), $p);
        $sqrtm1 = gmp_powm(2, gmp_div_q(gmp_sub($p, 1), 4), $p);
    }
    $y = gmp_import(strrev($key), 1, GMP_MSW_FIRST | GMP_BIG_ENDIAN);
    $sign = gmp_testbit($y, 255);
    if ($sign) gmp_clrbit($y, 255);
    if (gmp_cmp($y, $p) >= 0) return false;
    $yy = gmp_mod(gmp_mul($y, $y), $p);
    $u = gmp_mod(gmp_sub($yy, 1), $p);
    $v = gmp_mod(gmp_add(gmp_mul($d, $yy), 1), $p);
    $x = gmp_powm(gmp_mod(gmp_mul($u, gmp_powm($v, gmp_sub($p, 2), $p)), $p), gmp_div_q(gmp_add($p, 3), 8), $p);
    $vxx = gmp_mod(gmp_mul($v, gmp_mul($x, $x)), $p);
    if (gmp_cmp($vxx, $u) !== 0) {
        if (gmp_cmp(gmp_mod(gmp_add($vxx, $u), $p), 0) !== 0) return false;
        $x = gmp_mod(gmp_mul($x, $sqrtm1), $p);
    }
    return !(gmp_cmp($x, 0) === 0 && $sign);
}

// Returns ['network','kind','address','payment_id'] or ['error' => message].
function xmzParseAddress(mixed $input): array {
    $text = is_string($input) ? trim($input) : '';
    if ($text === '') return ['error' => 'Enter a Monzero address.'];
    if (strlen($text) > 200) return ['error' => 'This is too long to be a Monzero address.'];
    $bytes = xmzBase58Decode($text);
    if ($bytes === null || strlen($bytes) < 5) return ['error' => 'The address contains characters or a length that Monzero addresses do not use.'];
    $body = substr($bytes, 0, -4);
    if (!hash_equals(substr(xmzKeccak256($body), 0, 4), substr($bytes, -4))) return ['error' => 'The address checksum does not match. Check for a typing or copying mistake.'];
    $tag = xmzReadVarint($body);
    if (!$tag) return ['error' => 'The address prefix is malformed.'];
    $found = null;
    foreach (XMZ_PREFIXES as $network => $kinds) foreach ($kinds as $kind => $prefix) if ($prefix === $tag[0]) $found = [$network, $kind];
    if (!$found) return ['error' => 'This is not a Monzero address.'];
    $keys = substr($body, $tag[1]);
    if (strlen($keys) !== ($found[1] === 'integrated' ? 72 : 64)) return ['error' => 'The address has the wrong length for its type.'];
    if (!xmzValidPoint(substr($keys, 0, 32)) || !xmzValidPoint(substr($keys, 32, 32))) return ['error' => 'The address contains an invalid public key.'];
    return ['network' => $found[0], 'kind' => $found[1], 'address' => $text,
        'payment_id' => $found[1] === 'integrated' ? bin2hex(substr($keys, 64, 8)) : null];
}

// ---- Signed messages (wallet "Sign/verify"), as wallet2::verify with a SigV2 spend-key signature ----

// Extended twisted Edwards coordinates over 2^255-19: [X, Y, Z, T].
function xmzPointAdd(array $a, array $b): array {
    static $p = null, $d2;
    if ($p === null) { $p = gmp_sub(gmp_pow(2, 255), 19); $d2 = gmp_mod(gmp_mul(2, gmp_mul(-121665, gmp_invert(121666, $p))), $p); }
    $A = gmp_mul(gmp_sub($a[1], $a[0]), gmp_sub($b[1], $b[0])); $B = gmp_mul(gmp_add($a[1], $a[0]), gmp_add($b[1], $b[0]));
    $C = gmp_mul(gmp_mod(gmp_mul($a[3], $d2), $p), $b[3]); $D = gmp_mul(gmp_mul(2, $a[2]), $b[2]);
    $E = gmp_mod(gmp_sub($B, $A), $p); $F = gmp_mod(gmp_sub($D, $C), $p); $G = gmp_mod(gmp_add($D, $C), $p); $H = gmp_mod(gmp_add($B, $A), $p);
    return [gmp_mod(gmp_mul($E, $F), $p), gmp_mod(gmp_mul($G, $H), $p), gmp_mod(gmp_mul($F, $G), $p), gmp_mod(gmp_mul($E, $H), $p)];
}
function xmzPointMul(GMP $k, array $point): array {
    $r = [gmp_init(0), gmp_init(1), gmp_init(1), gmp_init(0)];
    for ($i = strlen(gmp_strval($k, 2)) - 1; $i >= 0; $i--) { $r = xmzPointAdd($r, $r); if (gmp_testbit($k, $i)) $r = xmzPointAdd($r, $point); }
    return $r;
}
function xmzPointDecode(string $key): ?array {
    if (strlen($key) !== 32 || !xmzValidPoint($key)) return null;
    $p = gmp_sub(gmp_pow(2, 255), 19);
    $y = gmp_import(strrev($key), 1, GMP_MSW_FIRST | GMP_BIG_ENDIAN);
    $sign = gmp_testbit($y, 255); if ($sign) gmp_clrbit($y, 255);
    $yy = gmp_mod(gmp_mul($y, $y), $p);
    $d = gmp_mod(gmp_mul(-121665, gmp_invert(121666, $p)), $p);
    $xx = gmp_mod(gmp_mul(gmp_sub($yy, 1), gmp_invert(gmp_add(gmp_mul($d, $yy), 1), $p)), $p);
    $x = gmp_powm($xx, gmp_div_q(gmp_add($p, 3), 8), $p);
    if (gmp_cmp(gmp_mod(gmp_mul($x, $x), $p), $xx) !== 0) $x = gmp_mod(gmp_mul($x, gmp_powm(2, gmp_div_q(gmp_sub($p, 1), 4), $p)), $p);
    if (gmp_testbit($x, 0) !== $sign) $x = gmp_mod(gmp_neg($x), $p);
    return [$x, $y, gmp_init(1), gmp_mod(gmp_mul($x, $y), $p)];
}
function xmzPointEncode(array $a): string {
    $p = gmp_sub(gmp_pow(2, 255), 19); $z = gmp_invert($a[2], $p);
    $x = gmp_mod(gmp_mul($a[0], $z), $p); $y = gmp_mod(gmp_mul($a[1], $z), $p);
    if (gmp_testbit($x, 0)) gmp_setbit($y, 255);
    return strrev(str_pad(gmp_export($y, 1, GMP_MSW_FIRST | GMP_BIG_ENDIAN), 32, "\x00", STR_PAD_LEFT));
}

// True when $signature ("SigV2...") is $message signed with the spend key of $address.
function xmzVerifyMessage(string $address, string $message, string $signature): bool {
    $parsed = xmzParseAddress($address);
    $signature = trim($signature);
    if (isset($parsed['error']) || !str_starts_with($signature, 'SigV2') || strlen($signature) > 120) return false;
    $sig = xmzBase58Decode(substr($signature, 5));
    if ($sig === null || strlen($sig) !== 64) return false;
    $body = substr((string)xmzBase58Decode($parsed['address']), 0, -4);
    $keys = substr($body, xmzReadVarint($body)[1]);
    $spend = substr($keys, 0, 32); $view = substr($keys, 32, 32);
    $len = ''; $n = strlen($message);
    do { $len .= chr(($n & 0x7f) | ($n > 0x7f ? 0x80 : 0)); $n >>= 7; } while ($n > 0);
    $hash = xmzKeccak256("MonzeroMessageSignature\x00" . $spend . $view . "\x00" . $len . $message);
    $order = gmp_add(gmp_pow(2, 252), gmp_init('27742317777372353535851937790883648493'));
    $num = fn(string $b) => gmp_import(strrev($b), 1, GMP_MSW_FIRST | GMP_BIG_ENDIAN);
    $c = $num(substr($sig, 0, 32)); $r = $num(substr($sig, 32, 32));
    if (gmp_cmp($c, $order) >= 0 || gmp_cmp($r, $order) >= 0) return false;
    $P = xmzPointDecode($spend); $G = xmzPointDecode("\x58" . str_repeat("\x66", 31));
    if ($P === null || $G === null) return false;
    $comm = xmzPointEncode(xmzPointAdd(xmzPointMul($c, $P), xmzPointMul($r, $G)));
    if ($comm === "\x01" . str_repeat("\x00", 31)) return false;
    return gmp_cmp(gmp_mod($num(xmzKeccak256($hash . $spend . $comm)), $order), $c) === 0;
}
