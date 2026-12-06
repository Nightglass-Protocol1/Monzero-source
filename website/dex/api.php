<?php
declare(strict_types=1);
// Public DEX bootstrap config. Read-only. The Monzero app fetches this to learn the
// DEX's live status, the pairs/fees to display, and the rendezvous points where it can
// discover trading peers. It then connects PEER-TO-PEER and to blockchain nodes to
// trade — the website is never a trading backend and holds no funds.
//
// TRUST MODEL (important): nothing here is fund-authoritative.
//  - `live`/`launch_at`  : presentation gate only; real trading is gated by the app's
//                          signed operator control document, never by this flag.
//  - `pairs`/`fees`      : display only; the real fee is enforced in the maker's signed
//                          quote that the app verifies, not taken from here.
//  - `rendezvous`        : peer-discovery hints; a hostile value can at worst point the
//                          app at bad makers — atomicity still prevents theft (swaps
//                          fail/refund, never steal).
//  - EVM CONTRACT ADDRESSES ARE NOT SERVED HERE. They are pinned in the app build, so a
//    compromised website can never redirect funds to a malicious contract.
header('Content-Type: application/json; charset=utf-8');
header('Cache-Control: no-store');
header('X-Content-Type-Options: nosniff');

function dexPrivateDir(): string {
    $d = getenv('MONZERO_PRIVATE_DIR');
    return is_string($d) && $d !== '' ? $d : dirname(__DIR__, 2) . '/monzero-private';
}

// Baked defaults (kept in sync with /dex/dex.js). The owner overrides live/launch_at/
// rendezvous/min_app_version via monzero-private/dex-status.php.
$cfg = [
    'live' => false,
    'launch_at' => null,        // no date is published before the DEX is live
    'min_app_version' => null,  // e.g. "1.0.0" to require a recent app; null = no floor
    'rendezvous' => [],         // libp2p multiaddrs where makers register (owner-set)
    'relays' => [],             // open offer relays (monzero-dex-relay base URLs, owner-set)
    'pairs' => [
        // Bitcoin and Litecoin are not listed while they are being finished (12 Nov 2026)
        ['pair' => 'XMZ/ETH',  'status' => 'live', 'fee' => 'tbd'],
        ['pair' => 'XMZ/BNB',  'status' => 'live', 'fee' => 'tbd'],
        ['pair' => 'XMZ/SOL',  'status' => 'live', 'fee' => '0.1%-0.5%'],
        ['pair' => 'XMZ/USDT', 'status' => 'live', 'fee' => '0'],
        ['pair' => 'XMZ/USDT-BSC', 'status' => 'live', 'fee' => '0'],
        // Monero pairs: traded in the desktop wallet (Linux, Windows) since v1.3.8; XMZ/XMR is two swaps
        ['pair' => 'XMR/BNB', 'status' => 'live', 'fee' => 'tbd'],
        ['pair' => 'XMR/USDT-BSC', 'status' => 'live', 'fee' => 'tbd'],
        ['pair' => 'XMR/SOL', 'status' => 'live', 'fee' => 'tbd'],
        ['pair' => 'XMR/USDT', 'status' => 'live', 'fee' => 'tbd'],
        ['pair' => 'XMR/ETH', 'status' => 'soon', 'fee' => 'tbd'],
        ['pair' => 'XMZ/XMR', 'status' => 'live', 'fee' => 'tbd'],
        // Prepared markets, not open (no swap contract pinned, no signed control document, no wallet
        // release yet). The site lists only live pairs, so they stay out of this list: uncomment a
        // market's two lines when it opens, together with its switch in MZ_DEX_PREPARED (/dex/dex.js).
        // ['pair' => 'XMZ/USDC-BSC',  'status' => 'live', 'fee' => 'tbd'],   ['pair' => 'XMR/USDC-BSC',  'status' => 'live', 'fee' => 'tbd'],
        // ['pair' => 'XMZ/ETH-BASE',  'status' => 'live', 'fee' => '0.3%'],  ['pair' => 'XMR/ETH-BASE',  'status' => 'live', 'fee' => '0.3%'],
        // ['pair' => 'XMZ/USDC-BASE', 'status' => 'live', 'fee' => '0.3%'],  ['pair' => 'XMR/USDC-BASE', 'status' => 'live', 'fee' => '0.3%'],
        // ['pair' => 'XMZ/ETH-ARB',   'status' => 'live', 'fee' => '0.3%'],  ['pair' => 'XMR/ETH-ARB',   'status' => 'live', 'fee' => '0.3%'],
        // ['pair' => 'XMZ/USDT-ARB',  'status' => 'live', 'fee' => '0.3%'],  ['pair' => 'XMR/USDT-ARB',  'status' => 'live', 'fee' => '0.3%'],
        // ['pair' => 'XMZ/USDC-ARB',  'status' => 'live', 'fee' => '0.3%'],  ['pair' => 'XMR/USDC-ARB',  'status' => 'live', 'fee' => '0.3%'],
        // ['pair' => 'XMZ/POL',       'status' => 'live', 'fee' => '0.3%'],  ['pair' => 'XMR/POL',       'status' => 'live', 'fee' => '0.3%'],
        // ['pair' => 'XMZ/USDT-POL',  'status' => 'live', 'fee' => '0.3%'],  ['pair' => 'XMR/USDT-POL',  'status' => 'live', 'fee' => '0.3%'],
        // ['pair' => 'XMZ/USDC-POL',  'status' => 'live', 'fee' => '0.3%'],  ['pair' => 'XMR/USDC-POL',  'status' => 'live', 'fee' => '0.3%'],
        // ['pair' => 'XMZ/USDC-SOL',  'status' => 'live', 'fee' => 'tbd'],   ['pair' => 'XMR/USDC-SOL',  'status' => 'live', 'fee' => 'tbd'],
    ],
];

$path = dexPrivateDir() . '/dex-status.php';
if (is_file($path) && !is_link($path)) {
    $o = (static fn() => require $path)();
    if (is_array($o)) {
        if (isset($o['live'])) $cfg['live'] = (bool)$o['live'];
        if (isset($o['launch_at'])) $cfg['launch_at'] = (int)$o['launch_at'];
        if (isset($o['min_app_version']) && is_string($o['min_app_version'])) $cfg['min_app_version'] = $o['min_app_version'];
        if (isset($o['rendezvous']) && is_array($o['rendezvous'])) {
            // Only pass through well-formed libp2p multiaddr strings.
            $cfg['rendezvous'] = array_values(array_filter($o['rendezvous'], static fn($m) =>
                is_string($m) && $m !== '' && strlen($m) <= 512 && preg_match('#^/(ip4|ip6|dns4|dns6|dnsaddr)/#', $m)));
        }
        if (isset($o['relays']) && is_array($o['relays'])) {
            $cfg['relays'] = array_values(array_filter($o['relays'], static fn($u) =>
                is_string($u) && strlen($u) <= 200 && preg_match('#^https://[A-Za-z0-9.\-]+(:\d{1,5})?(/[A-Za-z0-9._\-/]*)?$#', $u)));
        }
        if (isset($o['pairs']) && is_array($o['pairs'])) $cfg['pairs'] = $o['pairs'];
    }
}

echo json_encode([
    'schema' => 'monzero-dex-bootstrap-v1',
    'live' => $cfg['live'],
    'launch_at' => $cfg['live'] ? $cfg['launch_at'] : null,
    'min_app_version' => $cfg['min_app_version'],
    'rendezvous' => $cfg['rendezvous'],
    'relays' => $cfg['relays'],
    'pairs' => $cfg['pairs'],
    'trust' => 'Discovery/display only. Trading is peer-to-peer and non-custodial; contract addresses are pinned in the app, not served here.',
], JSON_UNESCAPED_SLASHES);
