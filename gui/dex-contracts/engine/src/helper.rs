//! The app's side of one XMZ <-> EVM trade: a one-shot JSON request on stdin, a JSON response
//! on stdout, as the GUI runs the helpers of the other pairs (`monzero-dex-evm-helper`).
//!
//!  - `status`: the trade as its journal holds it (no network, no secrets);
//!  - `approve`: record the user's approval; `commitment` must be the trade's transcript, as
//!    `status` showed it, so an approval cannot land on another trade;
//!  - `tick`: one step of the trade; needs the wallet seed (from the app's vault) and the
//!    endpoints. A step that would lock our funds before approval reports `awaitingApproval`;
//!    one our account cannot yet pay for reports `awaitingFunding` (what to send, and where).
//!  - `payout`: after the trade, send what the trade's account holds to `payoutAddress` (the
//!    user's own wallet, e.g. MetaMask). Same configuration as `tick`; safe to repeat.
//!
//! The trade folder holds `journal.json` (with the saved trade) and `xmz.json`, private to the
//! wallet. Responses never contain keys, frames or secrets.

use crate::chain::AlloyChain;
use crate::driver::{approve_journal, Driver, DriverError, FileJournal, Journal, RoleState};
use crate::evm_key::evm_account;
use crate::swap_seed::SwapSeed;
use crate::xmz::{WalletRpc, WalletRpcConfig, WalletRpcXmz, XmzRecord};
use crate::Chain;
use alloy::primitives::B256;
use serde::Deserialize;
use serde_json::{json, Value};
use std::path::{Path, PathBuf};
use zeroize::Zeroizing;

pub const REQUEST_SCHEMA: &str = "monzero-xmz-evm-helper-request-v1";
pub const RESPONSE_SCHEMA: &str = "monzero-xmz-evm-helper-response-v1";

#[derive(Deserialize)]
#[serde(deny_unknown_fields, rename_all = "camelCase")]
pub struct Request {
    pub schema: String,
    pub command: Command,
    pub trade_dir: PathBuf,
    #[serde(default)]
    pub commitment: Option<B256>,
    #[serde(default)]
    pub tick: Option<TickConfig>,
    /// `payout` only: where the trade's account sends what it holds
    #[serde(default)]
    pub payout_address: Option<String>,
    /// `payout` and `withdraw`: leave this much (wei or lamports, decimal) in the trade account,
    /// for the network fees of its next trade (the liquidity bot). Default: send everything.
    #[serde(default)]
    pub keep_wei: Option<String>,
    /// Market commands: the open relays to use
    #[serde(default)]
    pub relays: Option<Vec<String>>,
    /// `listings`: only this pair ("ETH/XMZ", "BNB/XMZ")
    #[serde(default)]
    pub pair: Option<String>,
    /// `post`: the offer to make
    #[serde(default)]
    pub offer: Option<crate::helper_market::OfferParams>,
    /// `take`: the offer to take, as `listings` returned it (first call only)
    #[serde(default)]
    pub listing: Option<crate::listing::SignedListing>,
    /// `take` of a partial offer: the XMZ to take, in atoms (decimal; first call only). Absent: all.
    #[serde(default)]
    pub xmz_atoms: Option<String>,
    /// `listings`: include partial offers (apps that can take part of an offer ask for them)
    #[serde(default)]
    pub partial: bool,
    /// The contract on a local test chain (31337) only; real chains use the pinned ones
    #[serde(default)]
    pub local_contract: Option<alloy::primitives::Address>,
    /// Market commands: accept Monero (XMR) offers on the main networks. Absent or false until
    /// XMR trading is opened in the app's edition; test networks accept XMR either way.
    #[serde(default)]
    pub xmr_mainnet: bool,
    /// The swap program on a local Solana test validator only; real clusters use the pinned ones
    #[serde(default)]
    pub local_sol_program: Option<String>,
    /// The USDT mint on a local Solana test validator only; mainnet uses Tether's
    #[serde(default)]
    pub local_sol_usdt_mint: Option<String>,
    /// A test USDT token on a local EVM chain (31337) only; BNB Smart Chain uses BSC-USD
    #[serde(default)]
    pub local_usdt_token: Option<alloy::primitives::Address>,
    /// `withdraw`: the chain whose trade account is emptied
    #[serde(default)]
    pub chain_id: Option<u64>,
    /// `take` of an offer that sells XMR: the transaction that paid our account for selling XMZ
    #[serde(default)]
    pub xmz_sale: Option<B256>,
    /// `routes`: the chain's RPC, to price the network fees a route keeps back
    #[serde(default)]
    pub evm_rpc: Option<String>,
    /// How long this request may take before the helper answers "took too long" itself (the
    /// app stops a helper that never answers; an answer that names the slow step is better)
    #[serde(default)]
    pub deadline_secs: Option<u64>,
    /// `xmzWallet`: the app's DEX XMZ wallet
    #[serde(default)]
    pub xmz_wallet: Option<crate::helper_wallet::XmzWalletRequest>,
    /// Direct (coin <-> coin) commands: keys and a node per chain
    #[serde(default)]
    pub direct: Option<crate::helper_direct::DirectConfig>,
    /// `directPost`: the offer to make
    #[serde(default)]
    pub direct_offer: Option<crate::helper_direct::DirectOfferParams>,
    /// `directTake`: the offer to take, as `directListings` returned it (first call only)
    #[serde(default)]
    pub direct_listing: Option<crate::direct_listing::SignedDirectListing>,
    /// Direct offers with real coins: off until direct pairs are opened in the app's edition
    #[serde(default)]
    pub direct_mainnet: bool,
    /// Tests only: swap contracts on the local chain (31337), what we give and what we want
    #[serde(default)]
    pub local_direct_contracts: Option<(alloy::primitives::Address, alloy::primitives::Address)>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "camelCase")]
pub enum Command {
    Status,
    Approve,
    Tick,
    Payout,
    /// Open offers from the relays, each checked
    Listings,
    /// Make and post an offer (maker)
    Post,
    /// Answer takes of our offer (maker; call again until taken)
    Serve,
    /// Take an offer (taker; call again until agreed)
    Take,
    /// Withdraw our untaken offer
    Cancel,
    /// After a swap, report its claim to the relays (claimer)
    Report,
    /// Send the trade account's unused coin back to the user's own wallet (no trade or offer needs it)
    Withdraw,
    /// The app's DEX XMZ wallet: open (create once), status, send
    XmzWallet,
    /// The trade accounts of these keys: the EVM address and the Solana address
    Accounts,
    /// XMZ → XMR routes among the relays' offers on one chain (`chainId`, `evmRpc`), best first
    Routes,
    /// The trade history under `tradeDir` (the wallet's evm-trades folder) as CSV: {csv, rows}
    History,
    /// Direct (coin <-> coin) trades: see `helper_direct`
    DirectListings,
    DirectPost,
    DirectServe,
    DirectTake,
    DirectCancel,
    DirectStatus,
    DirectApprove,
    DirectTick,
    DirectPayout,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields, rename_all = "camelCase")]
pub struct TickConfig {
    pub evm_rpc: String,
    #[serde(default)]
    pub evm_log_chunk: Option<u64>,
    /// The keys this trade needs, as the vault derives them (the wallet seed stays in the
    /// vault). Prototype alternative: `walletSeedHex` with `accountIndex`. Exactly one of the two.
    #[serde(default)]
    pub swap_keys: Option<SwapKeys>,
    /// The wallet's BIP-39 seed, hex (prototype only; never logged or echoed)
    #[serde(default)]
    pub wallet_seed_hex: Option<Zeroizing<String>>,
    #[serde(default)]
    pub account_index: Option<u32>,
    pub main_wallet: Endpoint,
    pub swap_wallet: Endpoint,
    /// Independent nodes of the private coin's network (daemon RPC URLs) that must also show
    /// the other trader's lock before it counts. A Monero main-network trade needs at least two.
    #[serde(default)]
    pub witness_daemons: Vec<String>,
    /// Who pays the claimer's claim fee when its account is empty: "give" (the owner advances
    /// it), "expect" (a seller holding none of the chain's coin), "off". Absent: the chain's
    /// default (`default_gas_advance`).
    #[serde(default)]
    pub gas_advance: Option<crate::driver::GasAdvance>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields, rename_all = "camelCase")]
pub struct SwapKeys {
    /// `monzero_evm_keys::swap_seed` of the wallet seed, hex
    pub swap_seed_hex: Zeroizing<String>,
    /// `monzero_evm_keys::evm_private_key` of the wallet seed for the trade's account, hex.
    /// With `walletKeys`: the key of the user's own ETH/BNB wallet (Monzero Wallet app).
    pub evm_key_hex: Zeroizing<String>,
    /// The keys are the user's own wallet's (the Monzero Wallet app's), not a trade account's:
    /// the trade locks from and pays into that wallet directly. Nothing may then "send the whole
    /// account" somewhere else, so payout, withdraw and directPayout are refused.
    #[serde(default)]
    pub wallet_keys: bool,
    /// With `walletKeys` only: the user's Solana wallet key (the ed25519 secret, 32 bytes hex).
    /// Solana trades then sign with that wallet instead of the account made from `evmKeyHex`.
    #[serde(default)]
    pub sol_key_hex: Option<Zeroizing<String>>,
}

impl SwapKeys {
    pub(crate) fn wallet(keys: &Option<SwapKeys>) -> bool {
        keys.as_ref().is_some_and(|k| k.wallet_keys)
    }
}

/// The request carries the user's own wallet keys (see `SwapKeys::wallet_keys`)
fn wallet_keys(r: &Request) -> bool {
    r.tick.as_ref().is_some_and(|t| SwapKeys::wallet(&t.swap_keys)) || r.direct.as_ref().is_some_and(|d| SwapKeys::wallet(&d.swap_keys))
}

const WALLET_KEYS_NO_PAYOUT: &str =
    "these are your own wallet's keys: the coins are already in your wallet, so nothing is paid out or withdrawn";

#[derive(Deserialize)]
#[serde(deny_unknown_fields, rename_all = "camelCase")]
pub struct Endpoint {
    pub url: String,
    #[serde(default)]
    pub login_file: Option<PathBuf>,
}

static STEP: std::sync::Mutex<&'static str> = std::sync::Mutex::new("starting");

/// What the helper is doing now, in the user's words: named when a request runs out of time
pub(crate) fn step(what: &'static str) {
    if let Ok(mut s) = STEP.lock() {
        *s = what;
    }
}

/// Handle one request; errors become `{"ok": false, "error": ...}`.
pub async fn handle(request: &[u8]) -> Value {
    let result = match serde_json::from_slice::<Request>(request) {
        Err(e) => Err(format!("bad request: {e}")),
        Ok(r) if r.schema != REQUEST_SCHEMA => Err(format!("unknown schema {}", r.schema)),
        Ok(r) => match r.deadline_secs {
            // Stopping here is as safe as the app stopping the helper: every step that matters is
            // saved before it is acted on, and the next request carries on from what is saved
            Some(secs) => match tokio::time::timeout(std::time::Duration::from_secs(secs.clamp(5, 3600)), dispatch(r)).await {
                Ok(result) => result,
                Err(_) => Err(format!("this took too long while {}. Nothing is lost: try again in a moment", STEP.lock().map(|s| *s).unwrap_or("working"))),
            },
            None => dispatch(r).await,
        },
    };
    match result {
        Ok(mut v) => {
            v["schema"] = json!(RESPONSE_SCHEMA);
            v["ok"] = json!(true);
            v
        }
        Err(e) => json!({"schema": RESPONSE_SCHEMA, "ok": false, "error": e}),
    }
}

async fn dispatch(r: Request) -> Result<Value, String> {
    if let Some(program) = &r.local_sol_program {
        crate::sol::set_local_program(crate::sol::from_base58(program).map_err(|e| e.to_string())?);
    }
    if let Some(relays) = &r.relays {
        crate::sponsor::set_relays(relays.clone());
    }
    if let Some(token) = r.local_usdt_token {
        crate::chain::set_local_usdt_token(token);
    }
    if let Some(mint) = &r.local_sol_usdt_mint {
        crate::sol::set_local_usdt_mint(crate::sol::from_base58(mint).map_err(|e| e.to_string())?);
    }
    if wallet_keys(&r) && matches!(r.command, Command::Payout | Command::Withdraw | Command::DirectPayout) {
        return Err(WALLET_KEYS_NO_PAYOUT.into());
    }
    match r.command {
        Command::Accounts => {
            let (_, key) = keys(r.tick.as_ref().ok_or("accounts needs tick (the keys)")?)?;
            let sol = crate::sol::account_key(&key.to_bytes().0).verifying_key().to_bytes();
            // Its USDT (Solana) token account too: balances are read from the account itself, as
            // public nodes refuse the "indexed" token lookups by owner
            let usdt = crate::sol::usdt_mint(Chain::SolMainnet).and_then(|m| crate::sol::token_account(&sol, &m));
            Ok(json!({"evm": key.address().to_string(), "sol": crate::sol::to_base58(&sol), "solUsdt": usdt.map(|a| crate::sol::to_base58(&a))}))
        }
        Command::Status => status(&r.trade_dir),
        Command::Approve => approve(&r.trade_dir, r.commitment),
        // The relays, when given, may pay a USDT trade's network fees (paid back in USDT)
        Command::Tick => tick(&r.trade_dir, r.tick, r.relays.clone().unwrap_or_default()).await,
        Command::Payout => {
            let keep = keep_wei(&r)?;
            payout(&r.trade_dir, r.tick, r.payout_address.as_deref(), keep).await
        }
        Command::Listings => market_listings(&r).await,
        Command::Routes => market_routes(&r).await,
        Command::History => crate::history::history(&r.trade_dir),
        Command::Post => match (&r.tick, &r.offer) {
            (Some(t), Some(o)) => crate::helper_market::post(&r.trade_dir, t, relays(&r)?, o, accept(&r)).await,
            _ => Err("post needs tick (keys and endpoints) and offer".into()),
        },
        Command::Serve => crate::helper_market::serve(&r.trade_dir, r.tick.as_ref().ok_or("serve needs tick")?, relays(&r)?).await,
        Command::Take => {
            let xmz = match &r.xmz_atoms {
                Some(t) => Some(t.trim().parse::<u64>().ok().filter(|x| *x > 0 && t.trim().bytes().all(|b| b.is_ascii_digit())).ok_or("xmzAtoms must be a whole number of atoms above zero")?),
                None => None,
            };
            crate::helper_market::take(&r.trade_dir, r.tick.as_ref().ok_or("take needs tick")?, relays(&r)?, r.listing.clone(), xmz, accept(&r), r.xmz_sale).await
        }
        Command::Cancel => crate::helper_market::cancel(&r.trade_dir, r.tick.as_ref().ok_or("cancel needs tick")?, relays(&r)?).await,
        Command::Report => crate::helper_market::report(&r.trade_dir, relays(&r)?).await,
        Command::Withdraw => {
            let to = r.payout_address.as_deref().ok_or("withdraw needs payoutAddress")?;
            let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
            crate::helper_market::withdraw(&r.trade_dir, r.tick.as_ref().ok_or("withdraw needs tick")?, r.chain_id.ok_or("withdraw needs chainId")?, to, now, keep_wei(&r)?).await
        }
        Command::XmzWallet => crate::helper_wallet::run(r.xmz_wallet.as_ref().ok_or("xmzWallet needs xmzWallet")?).await,
        Command::DirectListings => {
            let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
            crate::helper_direct::listings(relays(&r)?, r.pair.as_deref(), &direct_accept(&r), now).await
        }
        Command::DirectPost => {
            let offer = r.direct_offer.as_ref().ok_or("directPost needs directOffer")?;
            let local = r.local_direct_contracts.map(|(g, w)| (Some(g), Some(w))).unwrap_or((None, None));
            crate::helper_direct::post(&r.trade_dir, direct_cfg(&r)?, relays(&r)?, offer, &direct_accept(&r), local).await
        }
        Command::DirectServe => crate::helper_direct::serve(&r.trade_dir, direct_cfg(&r)?, relays(&r)?).await,
        Command::DirectTake => crate::helper_direct::take(&r.trade_dir, direct_cfg(&r)?, relays(&r)?, r.direct_listing.clone(), &direct_accept(&r)).await,
        Command::DirectCancel => crate::helper_direct::cancel(&r.trade_dir, direct_cfg(&r)?, relays(&r)?).await,
        Command::DirectStatus => crate::helper_direct::status(&r.trade_dir, None),
        Command::DirectApprove => crate::helper_direct::approve(&r.trade_dir, r.commitment),
        Command::DirectTick => crate::helper_direct::tick(&r.trade_dir, direct_cfg(&r)?).await,
        Command::DirectPayout => {
            let to = r.payout_address.as_deref().ok_or("directPayout needs payoutAddress")?;
            crate::helper_direct::payout(&r.trade_dir, direct_cfg(&r)?, r.chain_id.ok_or("directPayout needs chainId")?, to).await
        }
    }
}

fn direct_cfg(r: &Request) -> Result<&crate::helper_direct::DirectConfig, String> {
    r.direct.as_ref().ok_or_else(|| "this command needs direct (keys and nodes)".to_string())
}

fn direct_accept(r: &Request) -> crate::helper_direct::DirectAccept {
    let local = r.local_direct_contracts.map(|(g, w)| vec![g, w]).unwrap_or_default();
    crate::helper_direct::DirectAccept { mainnet: r.direct_mainnet, local_contracts: local }
}

fn accept(r: &Request) -> crate::helper_market::Accept {
    crate::helper_market::Accept { local_contract: r.local_contract, xmr_mainnet: r.xmr_mainnet }
}

fn relays(r: &Request) -> Result<&[String], String> {
    r.relays.as_deref().filter(|v| !v.is_empty()).ok_or_else(|| "this command needs relays".to_string())
}

async fn market_listings(r: &Request) -> Result<Value, String> {
    let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
    crate::helper_market::listings(relays(r)?, r.pair.as_deref(), r.partial, accept(r), now).await
}

/// XMZ → XMR routes on one EVM chain. The fees kept back are what the taker's leg-2 lock,
/// `setReady` and a possible refund can cost at the current gas price.
async fn market_routes(r: &Request) -> Result<Value, String> {
    use alloy::providers::{Provider, ProviderBuilder};
    let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
    let chain = r.chain_id.and_then(Chain::from_id).ok_or("routes needs a known chainId")?;
    if chain.is_solana() {
        return Err("XMZ → XMR routes run through BNB or ETH for now".into());
    }
    let rpc = r.evm_rpc.as_deref().ok_or("routes needs evmRpc")?;
    let provider = ProviderBuilder::new().connect_reqwest(crate::chain::http_client(), rpc.parse().map_err(|e| format!("evmRpc: {e}"))?);
    let fees = provider.estimate_eip1559_fees().await.map_err(|e| e.to_string())?;
    let reserve = alloy::primitives::U256::from(crate::driver::GAS_PER_CALL * 3 * 2) * alloy::primitives::U256::from(fees.max_fee_per_gas);
    let found = crate::helper_market::listings(relays(r)?, None, false, accept(r), now).await?;
    let offers: Vec<crate::listing::SignedListing> =
        found["listings"].as_array().into_iter().flatten().filter_map(|l| serde_json::from_value(l["signed"].clone()).ok()).collect();
    Ok(json!({"routes": crate::route::buy_xmr_routes(&offers, chain, reserve), "reserveWei": reserve.to_string(), "relayErrors": found["relayErrors"]}))
}

fn journal(dir: &Path) -> FileJournal {
    FileJournal(dir.join("journal.json"))
}

pub(crate) fn status(dir: &Path) -> Result<Value, String> {
    let record = journal(dir).load().map_err(|e| e.to_string())?;
    let saved = record.trade.as_ref().ok_or("the journal holds no saved trade")?;
    let o = &saved.offer;
    let xmz: XmzRecord = std::fs::read_to_string(dir.join("xmz.json")).ok().and_then(|t| serde_json::from_str(&t).ok()).unwrap_or_default();
    // Transaction ids as the chain's explorers show them: the hash on EVM, the signature on Solana
    let solana = Chain::from_id(o.chain_id).is_some_and(Chain::is_solana);
    let id = |raw: &alloy::primitives::Bytes| match solana {
        true => crate::sol::transaction_id(raw).unwrap_or_default(),
        false => alloy::primitives::keccak256(raw).to_string(),
    };
    let evm_txs: serde_json::Map<String, Value> =
        record.retained.iter().map(|(k, v)| (k.clone(), json!(v.iter().map(|s| id(&s.raw)).collect::<Vec<_>>()))).collect();
    let deadlines = match &record.state {
        RoleState::Owner(s) => swap_of_owner(s),
        RoleState::Claimer(s) => swap_of_claimer(s),
    }
    .map(|s| json!({"timeout1": s.timeout1.to_string(), "timeout2": s.timeout2.to_string()}));
    // The trade's own EVM account (what MetaMask funds before the lock)
    let account = match saved.role {
        crate::negotiation::Role::Owner => o.owner,
        crate::negotiation::Role::Claimer => o.claimer,
    };
    Ok(json!({
        "role": format!("{:?}", saved.role).to_lowercase(),
        "account": account.to_string(),
        "stage": record.state.stage(),
        "done": record.state.is_done(),
        "approved": record.approved == Some(saved.transcript),
        "commitment": saved.transcript.to_string(),
        "offer": {
            "tradeId": o.trade_id.to_string(),
            "chainId": o.chain_id,
            "contract": o.contract.to_string(),
            "owner": o.owner.to_string(),
            "claimer": o.claimer.to_string(),
            "asset": o.asset.to_string(),
            "value": o.value.to_string(),
            "xmzAmount": o.xmz_amount.to_string(),
            // The private coin of the trade: "XMZ" or "XMR", and how many decimal places its atoms have
            "privateCoin": o.xmz_network.coin().ticker(),
            "privateDecimals": o.xmz_network.coin().decimals(),
            "xmzNetwork": o.xmz_network,
            "duration1": o.duration1,
            "duration2": o.duration2,
        },
        "deadlines": deadlines,
        "evmTxs": evm_txs,
        "progress": std::fs::read_to_string(dir.join("progress.json")).ok().and_then(|t| serde_json::from_str::<Value>(&t).ok()),
        "xmzLock": xmz.lock.as_ref().map(|r| r.tx_hash.clone()),
        "xmzSweeps": xmz.sweep.as_ref().map(|v| v.iter().map(|r| r.tx_hash.clone()).collect::<Vec<_>>()),
    }))
}

fn swap_of_owner(s: &crate::machine::OwnerState) -> Option<&crate::machine::SwapData> {
    use crate::machine::OwnerState::*;
    match s {
        Locked { swap } | ReadySent { swap } | Ready { swap } | RefundSent { swap } => Some(swap),
        _ => None,
    }
}

fn swap_of_claimer(s: &crate::machine::ClaimerState) -> Option<&crate::machine::SwapData> {
    use crate::machine::ClaimerState::*;
    match s {
        XmzLockSent { swap } | XmzLocked { swap } | ClaimSent { swap } | WaitingForRefund { swap } => Some(swap),
        _ => None,
    }
}

fn approve(dir: &Path, commitment: Option<B256>) -> Result<Value, String> {
    let commitment = commitment.ok_or("approve needs the commitment that status showed")?;
    approve_journal(&mut journal(dir), commitment).map_err(|e| e.to_string())?;
    status(dir)
}

async fn tick(dir: &Path, cfg: Option<TickConfig>, sponsors: Vec<String>) -> Result<Value, String> {
    let cfg = cfg.ok_or("tick needs its configuration")?;
    let (swap_seed, key) = keys(&cfg)?;
    let saved = journal(dir).load().map_err(|e| e.to_string())?.trade.ok_or("the journal holds no saved trade")?;
    let agreed = saved.agreed(&swap_seed, &key).map_err(|e| e.to_string())?;
    // Only relays that offer to pay now count: unfunded or unreachable relays leave the trade as
    // it was (the trader pays the fees in SOL/BNB, with the usual fee advance)
    let sponsors = crate::sponsor::trade_sponsors(&sponsors, saved.offer.asset != alloy::primitives::Address::ZERO, Chain::from_id(saved.offer.chain_id).is_some_and(Chain::is_solana)).await;
    let sponsored = !sponsors.is_empty();
    let chain = trade_chain(&cfg, &saved, &agreed, &key)?.with_sponsors(sponsors);
    let xmz = xmz_parts(dir, &cfg, &saved, &agreed, &swap_seed)?;
    let mut driver = Driver::resume(&swap_seed, &key, chain, xmz, journal(dir)).map_err(|e| e.to_string())?.with_gas_advance(cfg.gas_advance.unwrap_or_else(|| if sponsored { crate::driver::GasAdvance::Off } else { default_gas_advance(&saved) }));
    let (awaiting, funding) = match driver.tick().await {
        Ok(_) => (false, None),
        Err(DriverError::AwaitingApproval) => (true, None),
        Err(DriverError::AwaitingFunding { needed, have }) => (false, Some((needed, have))),
        Err(e) => return Err(e.to_string()),
    };
    let mut v = status(dir)?;
    if let Some(sol) = &agreed.sol {
        // Where this side's SOL is paid in (the trade account on Solana)
        let ours = if saved.role == crate::negotiation::Role::Owner { sol.owner } else { sol.claimer };
        v["solAccount"] = json!(crate::sol::to_base58(&ours));
    }
    v["awaitingApproval"] = json!(awaiting);
    v["awaitingFunding"] = match funding {
        Some((needed, have)) => json!({"neededWei": needed.to_string(), "haveWei": have.to_string(), "missingWei": (needed - have).to_string()}),
        None => Value::Null,
    };
    Ok(v)
}

/// Independent Monero nodes a main-network XMR trade must name, besides the wallet's own node
pub const MIN_XMR_WITNESSES: usize = 2;

pub(crate) fn rpc(e: &Endpoint) -> Result<WalletRpc, String> {
    match &e.login_file {
        Some(f) => WalletRpc::with_login_file(&e.url, f).map_err(|e| e.to_string()),
        None => Ok(WalletRpc::new(&e.url, None)),
    }
}

/// The XMZ side of a saved trade: the shared wallet through the app's wallet RPCs
pub(crate) fn xmz_parts(
    dir: &Path,
    cfg: &TickConfig,
    saved: &crate::exchange::SavedTrade,
    agreed: &crate::negotiation::Agreed,
    seed: &SwapSeed,
) -> Result<WalletRpcXmz, String> {
    let network = saved.offer.xmz_network;
    if network == crate::xmz::XmzNetwork::XmrMainnet && cfg.witness_daemons.len() < MIN_XMR_WITNESSES && Chain::from_id(saved.offer.chain_id) != Some(Chain::Local) {
        return Err(format!("a Monero trade needs at least {MIN_XMR_WITNESSES} independent Monero nodes (witnessDaemons) to confirm the lock"));
    }
    // Test networks may use plain http nodes; real coins never do
    for w in cfg.witness_daemons.iter().filter(|_| network.is_mainnet()) {
        if !(w.starts_with("https://") || w.starts_with("http://127.0.0.1:") || w.starts_with("http://localhost:")) {
            return Err("witnessDaemons must be https addresses".into());
        }
    }
    Ok(WalletRpcXmz::new(
        WalletRpcConfig {
            shared: agreed.shared.clone(),
            restore_height: saved.xmz_restore_height,
            wallet_name: "shared".into(),
            wallet_password: seed.wallet_password(&saved.offer, saved.role).to_string(),
            sweep_confirmations: 10,
            record: dir.join("xmz.json"),
            witnesses: cfg.witness_daemons.clone(),
        },
        rpc(&cfg.main_wallet)?,
        rpc(&cfg.swap_wallet)?,
    ))
}

/// The chain client of a saved trade: an EVM chain, or Solana with the accounts and points both
/// traders signed in their frames.
/// The fee advance when the configuration names none. On Solana and BNB Smart Chain a claim
/// costs cents, so the owner (who locks the coin) always tops up an empty claimer account,
/// once the claimer's XMZ is locked, and a claimer locks XMZ without holding the coin first.
/// A claimer facing an owner whose app does not advance can still collect by paying the fee in
/// itself; otherwise the owner refunds after the deadline and the claimer takes its XMZ back.
/// On Ethereum a claim can cost dollars, so each side pays its own.
pub(crate) fn default_gas_advance(saved: &crate::exchange::SavedTrade) -> crate::driver::GasAdvance {
    use crate::driver::GasAdvance;
    let cheap = matches!(Chain::from_id(saved.offer.chain_id), Some(c) if c.is_solana() || matches!(c, Chain::BscMainnet | Chain::BscTestnet));
    match (cheap, saved.role) {
        (false, _) => GasAdvance::Off,
        (true, crate::negotiation::Role::Owner) => GasAdvance::Give,
        (true, _) => GasAdvance::Expect,
    }
}

pub(crate) fn trade_chain(
    cfg: &TickConfig,
    saved: &crate::exchange::SavedTrade,
    agreed: &crate::negotiation::Agreed,
    key: &alloy::signers::local::PrivateKeySigner,
) -> Result<crate::sol::AnyChain, String> {
    let kind = Chain::from_id(saved.offer.chain_id).ok_or("unknown chain")?;
    if !kind.is_solana() {
        let mut chain = AlloyChain::new(&cfg.evm_rpc, kind, saved.offer.contract, saved.evm_from_block, key.clone()).map_err(|e| e.to_string())?;
        if let Some(n) = cfg.evm_log_chunk {
            chain = chain.with_log_chunk(n);
        }
        return Ok(crate::sol::AnyChain::Evm(chain));
    }
    let program = crate::sol::program_of(kind).ok_or("no swap program is pinned for this Solana cluster")?;
    if saved.offer.contract != crate::sol::contract_address(&program) {
        return Err("the trade names another swap program".into());
    }
    let binding = agreed.sol.ok_or("the key exchange did not carry the Solana accounts")?;
    let sol_key = crate::sol::account_key(&key.to_bytes().0);
    let ours = if saved.role == crate::negotiation::Role::Owner { binding.owner } else { binding.claimer };
    if ours != sol_key.verifying_key().to_bytes() {
        return Err("the trade's Solana account is not this wallet's".into());
    }
    let nonce = u64::try_from(saved.swap_nonce()).map_err(|_| "the swap nonce does not fit")?;
    crate::sol::SolChain::with_asset(&cfg.evm_rpc, kind, program, sol_key, binding, nonce, saved.offer.value, saved.offer.asset)
        .map(crate::sol::AnyChain::Sol)
        .map_err(|e| e.to_string())
}

/// After the trade is done, send the trade account's balance to the user's own address.
/// What a payout leaves in the trade account (`keepWei`), 0 when not given
fn keep_wei(r: &Request) -> Result<alloy::primitives::U256, String> {
    match r.keep_wei.as_deref() {
        None => Ok(alloy::primitives::U256::ZERO),
        Some(t) if !t.is_empty() && t.len() <= 40 && t.bytes().all(|b| b.is_ascii_digit()) => {
            alloy::primitives::U256::from_str_radix(t, 10).map_err(|_| "keepWei is not a number".to_string())
        }
        Some(_) => Err("keepWei must be a decimal amount".into()),
    }
}

async fn payout(dir: &Path, cfg: Option<TickConfig>, to: Option<&str>, keep: alloy::primitives::U256) -> Result<Value, String> {
    let cfg = cfg.ok_or("payout needs the tick configuration")?;
    let to_text = to.ok_or("payout needs payoutAddress")?;
    let (swap_seed, key) = keys(&cfg)?;
    {
        let record = journal(dir).load().map_err(|e| e.to_string())?;
        let saved = record.trade.as_ref().ok_or("the journal holds no saved trade")?;
        if Chain::from_id(saved.offer.chain_id).is_some_and(Chain::is_solana) {
            if !record.state.is_done() {
                return Err("the trade is not finished: its account still needs its funds".into());
            }
            saved.agreed(&swap_seed, &key).map_err(|e| e.to_string())?;
            let to = crate::sol::from_base58(to_text).map_err(|e| e.to_string())?;
            let keep = u64::try_from(keep).map_err(|_| "keepWei is too large for Solana")?;
            let mint = Chain::from_id(saved.offer.chain_id).and_then(crate::sol::usdt_mint);
            let sent = crate::sol::pay_out_with(&cfg.evm_rpc, &crate::sol::account_key(&key.to_bytes().0), &to, keep, mint).await.map_err(|e| e.to_string())?;
            let mut v = status(dir)?;
            v["payout"] = match sent {
                Some((tx, amount)) => {
                    let record = json!({"to": to_text.trim(), "tx": tx, "amountWei": amount.to_string()});
                    let _ = crate::driver::durable_write(&dir.join("payout.json"), record.to_string().as_bytes());
                    record
                }
                None => json!({"to": to_text.trim(), "sent": false, "reason": "nothing to send, or a payout is still pending"}),
            };
            return Ok(v);
        }
    }
    let to = parse_address(to_text)?;
    let record = journal(dir).load().map_err(|e| e.to_string())?;
    if !record.state.is_done() {
        return Err("the trade is not finished: its account still needs its funds".into());
    }
    let saved = record.trade.ok_or("the journal holds no saved trade")?;
    // The keys must be this trade's: the same check every tick makes
    saved.agreed(&swap_seed, &key).map_err(|e| e.to_string())?;
    let chain_kind = Chain::from_id(saved.offer.chain_id).ok_or("unknown chain")?;
    let chain = AlloyChain::new(&cfg.evm_rpc, chain_kind, saved.offer.contract, saved.evm_from_block, key).map_err(|e| e.to_string())?;
    let sent = chain.pay_out_all(to, keep).await.map_err(|e| e.to_string())?;
    let mut v = status(dir)?;
    v["payout"] = match sent {
        Some((tx, amount)) => {
            let record = json!({"to": to.to_string(), "tx": tx.to_string(), "amountWei": amount.to_string()});
            let _ = crate::driver::durable_write(&dir.join("payout.json"), record.to_string().as_bytes());
            record
        }
        None => json!({"to": to.to_string(), "sent": false, "reason": "nothing to send, or a payout is still pending"}),
    };
    Ok(v)
}

/// An EVM address: all lower case, or with a valid EIP-55 checksum (as MetaMask shows it)
pub(crate) fn parse_address(text: &str) -> Result<alloy::primitives::Address, String> {
    let t = text.trim();
    let hex_part = t.strip_prefix("0x").ok_or("the address must start with 0x")?;
    if hex_part.len() != 40 || !hex_part.chars().all(|c| c.is_ascii_hexdigit()) {
        return Err("the address must be 0x followed by 40 hex characters".into());
    }
    let mixed = hex_part.chars().any(|c| c.is_ascii_uppercase()) && hex_part.chars().any(|c| c.is_ascii_lowercase());
    if mixed {
        alloy::primitives::Address::parse_checksummed(t, None).map_err(|_| "the address checksum is wrong (check for a typo)".to_string())
    } else {
        t.parse().map_err(|_| "not an address".to_string())
    }
}

/// The swap seed and the EVM account key: derived by the vault (`swapKeys`), or from the
/// wallet seed in the prototype (`walletSeedHex` + `accountIndex`).
pub(crate) fn keys(cfg: &TickConfig) -> Result<(SwapSeed, alloy::signers::local::PrivateKeySigner), String> {
    keys_from(&cfg.swap_keys, &cfg.wallet_seed_hex, cfg.account_index)
}

/// As `keys`, from the parts of any configuration that carries them
pub(crate) fn keys_from(
    swap_keys: &Option<SwapKeys>,
    wallet_seed_hex: &Option<Zeroizing<String>>,
    account_index: Option<u32>,
) -> Result<(SwapSeed, alloy::signers::local::PrivateKeySigner), String> {
    let bytes32 = |hex_text: &str, what: &str| -> Result<Zeroizing<[u8; 32]>, String> {
        let v = Zeroizing::new(hex::decode(hex_text.trim()).map_err(|_| format!("{what} is not hex"))?);
        let mut out = Zeroizing::new([0u8; 32]);
        if v.len() != 32 {
            return Err(format!("{what} must be 32 bytes"));
        }
        out.copy_from_slice(&v);
        Ok(out)
    };
    match (swap_keys, wallet_seed_hex, account_index) {
        (Some(k), None, None) => {
            let seed = bytes32(&k.swap_seed_hex, "swapSeedHex")?;
            let key = bytes32(&k.evm_key_hex, "evmKeyHex")?;
            let signer = alloy::signers::local::PrivateKeySigner::from_bytes(&B256::from(*key)).map_err(|_| "evmKeyHex is not a valid key")?;
            match (&k.sol_key_hex, k.wallet_keys) {
                (Some(sol), true) => {
                    let sol = bytes32(sol, "solKeyHex")?;
                    crate::sol::set_wallet_account(&key, ed25519_dalek::SigningKey::from_bytes(&sol));
                }
                (Some(_), false) => return Err("solKeyHex is only for walletKeys".into()),
                (None, _) => {}
            }
            Ok((SwapSeed::from_bytes(*seed), signer))
        }
        (None, Some(hex_seed), Some(index)) => {
            let seed = Zeroizing::new(hex::decode(hex_seed.trim()).map_err(|_| "walletSeedHex is not hex")?);
            Ok((SwapSeed::from_wallet_seed(&seed), evm_account(&seed, index).map_err(|e| e.to_string())?))
        }
        _ => Err("tick needs either swapKeys, or walletSeedHex with accountIndex".into()),
    }
}

#[cfg(test)]
#[path = "helper_tests.rs"]
mod tests;
