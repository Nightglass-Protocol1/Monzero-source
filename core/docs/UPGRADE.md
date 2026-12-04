# Monzero upgrade and rollback guide

Back up wallet files, mnemonic seeds and the node data directory before
replacing any binary. Never enter a Monero seed into Monzero or a Monzero seed
into Monero.

## v1.3.16: trade from your own wallets
No consensus change. Close the old wallet, node and Monzero Wallet, unpack v1.3.16 and start it:
same wallet files, node data, trading keys and trading wallets. v1.3.16 needs the Monzero Wallet
app shipped with it (it asks for its own confirmation of each order). Trades started with v1.3.15
finish as before. Coins in old ETH/BNB/SOL trade accounts stay there until you move them from
Exchange > Funds. To go back, finish or refund running trades first, then start the v1.3.15 files.

## v1.3.15: trading XMZ goes back to your own wallet
No consensus change. Close the old wallet and node, unpack v1.3.15 and start it: same wallet files,
node data, trading keys and trading wallets. The first time you move trading XMZ back, the wallet
asks you to confirm the XMZ wallet it goes to (your "trading home wallet"); it is saved in the DEX
folder (xmz-home-address) and later versions use it again. Until then, XMZ you buy stays in the
trading wallet. To go back, start the v1.3.14 files again (the home wallet file is simply ignored).

## v1.3.14: Wallets page for other coins

No consensus change. Close the old wallet and node, unpack v1.3.14 and start it: same wallet files,
node data, trading keys and trading wallets. The new wallets/ folder holds the Monzero Wallet app for
other coins; it keeps its wallets in its own folder (Linux ~/.config/monzero-wallet-app, Windows
%APPDATA%\org.monzero\Monzero Wallet), which later versions use again. On Linux it needs glibc 2.38
or newer. To go back, start the v1.3.13 files again (the app's wallets stay in their folder).

## v1.3.13: desktop fixes (restore from a date, fee warning, Windows user names)

No consensus change. Close the old wallet and node, unpack v1.3.13 and start it: same wallet files,
node data, trading keys and trading wallets. A wallet whose restore height is above the chain is
offered one rescan from block 0. On Windows, a second user of the PC whose shared chain folder is
not writable gets C:\ProgramData\monzero-<number> and syncs the chain there. To go back, start the
v1.3.12 files again.

## v1.3.12: DEX fixes (old trades wait for you, cancel until locked)

No consensus change. Close the old wallet and node, unpack v1.3.12 and start it: same wallet files,
node data, trading keys and trading wallets. Trades that were agreed but waiting in v1.3.11 open
again and wait for you to approve or cancel them. To go back, start the v1.3.11 files again.

## v1.3.11: simple Swap screen, several trades at once, auto-sell of mined XMZ

No consensus change. Close the old wallet and node, unpack v1.3.11 and start it: same wallet files,
node data, trading keys and trading wallets. Trades that were agreed but waiting in v1.3.10 open by
themselves and run side by side. Wait until a running trade has finished (or refunded) before
switching, or start v1.3.11 straight after closing v1.3.10 so the trade carries on. To go back,
start the v1.3.10 files again.

## v1.3.10: Exchange fixes, smaller Monero parts, market price

No consensus change. Close the old wallet and node, unpack v1.3.10 and start it: same wallet files,
node data, trading keys and trading wallets. A running trade carries on. To go back, start the v1.3.9
files again (Monero partial offers with parts under 0.1 XMR are then not shown). Relays: update them
first.

## v1.3.9: Funds tab fix, 64-bit ARM wallet

No consensus change. Close the old wallet and node, unpack v1.3.9 and start it: same wallet files,
node data, trading keys and trading wallets. A running trade carries on. To go back, start the v1.3.8
files again.

## v1.3.8: Monero (XMR) trading

No consensus change. Close the old wallet and node, unpack v1.3.8 and start it: same wallet files,
node data, trading keys and trading wallet. A running trade carries on. To go back, start the v1.3.7
(Windows) or v1.3.6 (Linux) files again; a Monero trade must be finished (or refunded) first, as older
versions do not run the Monero trading wallet.

## v1.3.7: trading starts on Windows (Windows only)

No consensus change; Linux stays at v1.3.6. Close the old Windows wallet, unpack v1.3.7 into a new
folder and start it: same wallet files, node data and trading keys. To go back, start the v1.3.6 files
again (its Exchange could not trade on Windows).

## v1.3.6: SOL/USDT withdrawals fix (Linux)

No consensus change. Close the old wallet and node, unpack v1.3.6 and start it: same wallet files,
node data, trading keys and trading wallet. A running trade carries on; to go back, start the v1.3.5
files again.

## v1.3.5: optional, exchange fixes and new price chart (Linux)

No consensus change. Close the old wallet and node, unpack v1.3.5 and start it: same wallet files,
node data, trading keys and trading wallet. A running trade carries on; to go back, start the v1.3.4
files again.

## v1.3.4: optional, large sends fix (Linux)

No consensus change. Close the old wallet and node, unpack v1.3.4 and start it: same wallet files,
node data, trading keys and trading wallet. A running trade carries on; to go back, start the v1.3.3
files again.

## v1.3.3: optional, USDT trade fee fix (Linux)

No consensus change. Close the old wallet and node, unpack v1.3.3 and start it: same wallet files,
node data, trading keys and trading wallet. A running trade carries on; to go back, start the v1.3.2
files again (do not trade USDT with v1.3.2).

## v1.3.2: optional, USDT markets and order upkeep (Linux)

No consensus change. Close the old wallet and node, unpack v1.3.2 and start it: same wallet files,
node data, trading keys and trading wallet. Finish or refund a running trade first; to go back,
start the v1.3.1 files again (v1.3.1 does not show USDT offers).

## v1.3.1: optional, DEX fixes (Linux)

No consensus change. Close the old wallet and node, unpack v1.3.1 and start it: same wallet files,
node data, trading keys and trading wallet. Finish or refund a running trade first; to go back,
start the v1.3.0 files again.

## v1.3.0: optional, longer offers and your own look (Linux)

No consensus change. Close the old wallet and node, unpack v1.3.0 and start it: same wallet files,
node data, trading keys and trading wallet. Finish or refund a running trade first; to go back,
start the v1.2.0 files again (v1.2.0 does not show offers open longer than a day).

## v1.2.0: optional, adds the exchange page to the Linux wallet

Monzero v1.2.0 changes no consensus rule. Install it on Linux to trade from the wallet's own
Exchange page: close the old wallet and node, unpack v1.2.0 and start it. It uses the same wallet
files, node data, trading keys and trading wallet. Finish or refund a running trade before
switching versions; to go back, start the v1.1.0 files again.

## v1.1.0: optional, adds DEX trading

Monzero v1.1.0 changes no consensus rule. A v1.0.0 node or wallet keeps working and nothing has
to be done before any block height. Install v1.1.0 if you want the wallet to trade on the DEX
page: unpack it, close the v1.0.0 wallet and node, and start the v1.1.0 ones. They use the same
wallet files and the same node data directory. To go back, start the v1.0.0 files again; a trade
that is still running must be finished or refunded in v1.1.0 first.

## v1.0.0: upgrade before block 21,000

Monzero v1.0.0 schedules hard fork 17 at block 21,000, which changes how
difficulty is calculated (see `RELEASE_NOTES.md`). It does not reset the chain:
blocks, coins, wallets, seeds and addresses are unchanged.

| You run | What to do |
| --- | --- |
| A wallet (GUI, CLI or wallet RPC), on any node | Update the wallet to v1.0.0 before block 21,000. A pre16 wallet stops syncing at that block ("Unexpected hard fork version v17"); open the same wallet file in v1.0.0 to continue. No coins are lost. |
| Your own `monzerod` (including solo mining) | Upgrade to v1.0.0 before block 21,000. |
| XMRig on a pool | Nothing; the pool operator upgrades its node. |
| A pool, explorer, exchange or service | Upgrade every node before block 21,000. |

A node that is not upgraded stops following the main chain at block 21,000:
its wallets show balances as of that block and cannot send. Upgrading the node
fixes this; no coins are lost. Keep the node's clock synchronized (NTP): from
block 21,000 a block may be dated at most 360 seconds ahead of a node's clock.

## Supported migration path

v1.0.0 upgrades in place from any Monzero Genesis prerelease from pre10 on (the
same network identifiers and genesis block). It does not support migrating
Monero mainnet data, wallets or keys. The asset hard fork (now version 18) is
not scheduled on any public network; `--regtest-asset-hard-fork` is only for
disposable local testing.

1. Stop the GUI, wallet RPC, wallet CLI, miners and daemon cleanly.
2. Copy wallet files and the `.monzero` data directory to offline backup
   storage. Keep the previous verified binaries and their checksums.
3. Verify the release signature, the archive SHA-256 and its internal
   `SHA256SUMS` before use.
4. Extract into a new directory rather than overwriting the previous release.
5. Start `monzerod` and confirm it reports version `1.0.0`, the expected
   network, height and peers. `hard_fork_info` lists version 17 at block 21,000.
6. Open the wallet, let it synchronize, and confirm the primary address and
   balances before sending funds.

No database migration is intentionally introduced. An existing database may
still be upgraded by inherited database code and must therefore be treated as
non-downgradable without restoring its backup.

## Rollback

Rolling back to a prerelease is only possible before block 21,000; after it, a
prerelease node cannot follow the main chain. Stop all Monzero processes,
then restore both the previous binaries and the matching pre-upgrade data
directory backup. Do not run an older binary against a database that a newer
binary has opened.

Report suspected security issues privately to `security@monzero.org`. Do not
disclose wallet seeds, private keys or sensitive logs in public reports.
