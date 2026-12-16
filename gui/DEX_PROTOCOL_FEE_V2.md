# DEX protocol fee, version 2 — design and rollout (5 December 2026)

Status: contract and program written and tested locally. **Not deployed anywhere.** The wallet,
relay and website still use version 1. This document is the fee-bearing service that
[DEX_FIRST_RELEASE_SCOPE.md](DEX_FIRST_RELEASE_SCOPE.md) requires to be specified before a fee
is collected: what is charged, when, how much, and to whom.

## Decisions (operator, 5 December 2026)

| | |
|---|---|
| Fee | **0.3%** (30 basis points) of the counter-asset of each swap |
| Cap | 1% (100 bps), built into the contract and the program |
| Charged | on a **successful claim** only; a refund returns the whole amount |
| Paid in | the counter-asset: ETH, BNB, SOL, USDT (whatever the swap locked) |
| Recipient | the operator's **Ledger** addresses: one EVM address (same on every EVM chain), one Solana address |
| Changeable? | no: fixed at deployment. A new fee or treasury means a new deployment |

## Why this side, and why it is enforceable

[DEX_FEE_ENFORCEMENT.md](DEX_FEE_ENFORCEMENT.md) shows a fee on the XMZ/XMR side cannot be
enforced: once a party holds the spend key it can pay itself everything. The counter-asset is
different: the swap contract or program holds it and is the only code that can release it. So
the release itself splits the amount, and no modified client can avoid it. Every current pair
(XMZ or XMR against ETH, BNB, SOL, USDT) has such a side, in both trade directions.

Who bears it: the contract pays the counter-asset to the **claimer**, the XMZ/XMR seller, so the
fee comes out of the seller's proceeds. Makers price it in; the UI must show it.

## Design

**Pull, not push.** A claim records the fee in the contract (`feesOwed[asset]`) or moves it into
a program-owned fee vault; it never sends to the treasury directly. `withdrawFees` moves the
held fees to the treasury, and anyone may send it, because the money can only go to the
treasury. So nothing about the treasury can block a trader's claim: not a treasury that
refuses payment, not a token blacklisting it, and not a Solana treasury account below rent.
The Ledger never signs anything for the DEX and needs no gas money.

### EVM: `contracts/XmzSwapV2.sol`

- Constructor `(treasury, feeBps, token)`; all `immutable`; `newSwap` takes only native coin or that `token`; `feeBps <= MAX_FEE_BPS = 100`.
- `protocolFee(value) = value * FEE_BPS / 10000` (rounded down; tiny swaps pay 0).
- `claim`: claimer gets `value - protocolFee`. `claimRelayer`: claimer gets
  `value - protocolFee - relayFee`; `relayFee <= value - protocolFee`.
- `refund`: unchanged, whole value.
- Events: `ProtocolFee(swapId, asset, amount)` per claim, `FeesWithdrawn(asset, amount)`.
- The `Swap` struct, swap ids, `newSwap`, `setReady`, `Claimed`/`Refunded` and the relay signature
  format (`XMZ-SWAP-RELAY-V1`, which names the contract address) are unchanged.
- `XmzSwap.sol` (version 1, deployed) is untouched.

### Solana: `solana/program-v2`

- Treasury and fee are constants in `program-v2/src/treasury.rs`. The file currently holds a
  **throwaway test key** and `TREASURY_IS_PLACEHOLDER = true`.
- Fee vaults: SOL at PDA `["fees"]` (program-owned, 0 bytes), and per token at PDA
  `["fees", mint]` (a token account whose authority is `["fees"]`).
- New instructions (appended, so existing opcodes keep their numbers): `InitFeeVault` (9),
  `InitFeeVaultSpl` (10), `WithdrawFees` (11, to `TREASURY` only), `WithdrawFeesSpl` (12, to a
  token account owned by `TREASURY`). Opening a vault still works if someone has already sent
  lamports to its address (a known way to block `create_account`).
- Every claim instruction takes **one extra trailing account**, the fee vault (SOL vault, or the
  mint's token vault). Claims fail until that vault is opened, so **open the vaults at deploy,
  before any market points at the program**.
- `program/` (version 1, deployed at `GtbWmi…`) is untouched.

### Clients in this repo

`connectors/XmzSwapClient.js` and `connectors/SolSwapClient.js` take `{ version: 2 }`: v2 ABI,
`protocolFee()`, the extra fee-vault account on every claim, and the vault/withdraw
instructions. Version 1 remains the default.

## Tests

- `npx hardhat test` (108): the whole version 1 suite also runs against `XmzSwapV2` at 0% fee
  (it must behave exactly like v1); `test/XmzSwapV2.test.js` covers the fee (amounts, rounding,
  relayed claims, refunds, tokens incl. USDT-style, re-entrancy, withdrawals, a treasury that
  refuses payment, immutability); `test/connector-v2.test.js` covers the clients.
- `solana/build-and-test.sh`: `swap-logic` fee math, and `program-tests/tests/fee_v2.rs` (11)
  against the built v2 program: SOL and token claims, relayed claims, refunds, vault opening
  (incl. pre-funded address), withdrawals to the treasury only.

## Rollout checklist

1. **Treasury addresses** from Ledger Live: the Ethereum account address (EIP-55, as shown) and
   the Solana account address. Public addresses only, never the recovery phrase.
2. **Independent review** of `XmzSwapV2.sol` and `program-v2` (the payout path changed).
3. **Testnets**: `MONZERO_TREASURY=<addr> MONZERO_TOKEN=<USDT on that chain, or none> npx hardhat run --network bscTestnet scripts/deploy-v2.js`
   (and Sepolia); Solana devnet with the test key; run a full trade through the wallet on each.
4. **Wallet** (desktop and Android builds; that code is not in this repository):
   v2 addresses and program id, the fee-vault account on Solana claims, expected proceeds
   `value - protocolFee` in the proceeds checks, the fee shown in quotes and on the approval
   screen, and a wallet feature flag (e.g. `fee-v2`) as with `usdt-v2`.
5. **Relay and website**: read v2 events (`relay.php`), v2 markets in `dex-trade.js` / `dex.js`,
   the fee in the post/take forms, signed control documents for the v2 markets, the terms page.
6. **Mainnet Solana**: set `TREASURY`, `TREASURY_IS_PLACEHOLDER = false`, build, deploy as a new
   program id, then at once `InitFeeVault` and `InitFeeVaultSpl` for USDT
   (`Es9vMFrzaCERmJfrF4H2FYD4KCoNkY11McCe8BenwNYB`). The treasury needs a USDT token account
   before `WithdrawFeesSpl` (Ledger Live opens one on the first USDT receipt).
7. **Mainnet EVM**: `MONZERO_DEX_EVM_MAINNET=I_ACCEPT_REAL_FUNDS_RISK MONZERO_TREASURY=<ledger> MONZERO_TOKEN=<USDT on that chain> npx hardhat run --network bsc scripts/deploy-v2.js`, then Ethereum.
8. **Cut over**: open the v2 markets, then sign v1 control documents with
   `newTradesEnabled: false`. Swaps already open on v1 settle on v1 as before. Old wallets
   cannot reach v2 markets; a modified client could still call v1 directly (fee-free), which is
   acceptable while the official app routes to v2.
9. **Collecting**: `npx hardhat run --network <name> scripts/withdraw-fees.js`
   (`MONZERO_FEE_ASSETS=<USDT address>` for tokens); Solana with `SolSwapClient.withdrawFees` /
   `withdrawFeesSpl` from any funded key.

## Not covered

- Pairs without a contract-held side (a future XMZ/BTC or XMZ/LTC route through the UTXO engine)
  need their own construction: a fee output in the Bitcoin-side redeem transaction is
  enforceable there only if the redeem transaction is pre-signed by both parties.
- Tax and regulatory treatment of the fee income are the operator's responsibility.
