//! An open relay for Monzero DEX offers and completed trades.
//!
//! It holds no funds and no keys. Offers are kept only if their maker signed them and they match
//! the pinned contract for their chain; a completed trade (a "print") is kept only once the relay
//! has read the claim on chain itself and matched the swap's nonce to an offer. See
//! `../PUBLIC-OPENING.md`.

pub mod utxo;
pub mod chain;
pub mod http;
pub mod sponsor;
pub mod mesh;
pub mod control;

use alloy::primitives::{Address, Bytes, B256, U256};
use monzero_dex_evm::mail::MAX_SEALED;
use monzero_dex_evm::direct_listing::{DirectRules, SignedDirectListing};
use monzero_dex_evm::listing::{ListingError, Rules, SignedCancel, SignedListing, SignedSolAccount};
use monzero_dex_evm::negotiation::Role;
use monzero_dex_evm::Swap;
use serde::{Deserialize, Serialize};
use std::collections::{BTreeMap, HashMap, HashSet};
use std::sync::Mutex;

/// Active offers one maker may have
pub const MAX_PER_MAKER: usize = 5;
/// Active offers in total
pub const MAX_LISTINGS: usize = 2000;
/// How long a listing stays matchable after it closes (a trade takes hours after the take)
pub const ARCHIVE_SECS: u64 = 7 * 24 * 3600;
/// How long a reported claim may stay unconfirmed before it is dropped
pub const PENDING_SECS: u64 = 4 * 3600;
pub const MAX_PENDING: usize = 500;
pub const INTERVALS: [u64; 3] = [3600, 4 * 3600, 24 * 3600];
/// Mail is kept this long; senders resend until answered
pub const MAIL_SECS: u64 = 2 * 3600;
/// All mail held at once, in bytes (see `mail_cost`)
pub const MAIL_TOTAL: usize = 256 * 1024 * 1024;
/// An open offer whose maker read none of its mailboxes for this long is "stale": its maker is not
/// there to answer a take. The released apps (desktop v1.3.8-v1.3.12, Android 1.1.x, the Monzero
/// Wallet beta) serve one folder per market every 20 seconds, in turn, and that turn also holds the
/// maker's takes and, after every rescan of the folders, its expired offers again; a serve that
/// hangs is cut after 120 s. The liquidity bot serves all of its offers every round, but one round
/// can take most of an hour when its nodes hang. Two hours is well above the worst of these (and a
/// read of any of the maker's mailboxes counts, see `polled`), so a maker that is online is never
/// counted out. It is also how long the relay keeps mail: a take older than that is gone anyway.
/// The offer stays stored: the next read makes it live again.
pub const STALE_SECS: u64 = 2 * 3600;
/// How long a balance read for an offer copied from a peer relay is used again
pub const BALANCE_CACHE_SECS: u64 = 600;
/// Signed cancels held for peer relays; of these, at most `MAX_EARLY_CANCELS` for offers not seen here
pub const MAX_CANCELS: usize = 10_000;
pub const MAX_EARLY_CANCELS: usize = 4_000;

/// The least of a chain's own coin a maker that sells for it must hold per open offer on the real
/// networks: about what its claim transaction costs. Far below what any app keeps for fees
/// (0.0045 ETH, 0.0015 BNB, 0.0045 SOL), so five offers of an honest small maker still pass.
/// Elsewhere (test networks): 1, the old rule "not empty".
pub fn default_min_gas(chain_id: u64) -> U256 {
    match monzero_dex_evm::Chain::from_id(chain_id) {
        Some(monzero_dex_evm::Chain::EthMainnet) => U256::from(200_000_000_000_000u64), // 0.0002 ETH
        Some(monzero_dex_evm::Chain::BscMainnet) => U256::from(100_000_000_000_000u64), // 0.0001 BNB
        Some(monzero_dex_evm::Chain::SolMainnet) => U256::from(500_000u64),             // 0.0005 SOL
        _ => U256::from(1u64),
    }
}

/// One mailbox. A BTC trade's negotiation runs over relay mail for hours (keepalives every minute)
pub const MAIL_PER_BOX: usize = 32 * 1024 * 1024;
/// What one sender (a network address, see `http::sender_net`) may have waiting, in all mailboxes
/// (monzero.org forwards the phone links of all its visitors as one sender)
pub const MAIL_PER_SENDER: usize = 64 * 1024 * 1024;
/// What one sender may have waiting in one mailbox: about 20 takes, or hours of BTC negotiation
pub const MAIL_PER_SENDER_BOX: usize = 8 * 1024 * 1024;
/// Most sealed bytes in one answer to a reader that asks for everything: apps refuse an answer
/// above 16 MB, and hex doubles it
pub const MAIL_PER_READ: usize = 6 * 1024 * 1024;

/// What a letter counts for: at least 1 KB, so many tiny letters cost as much as they take to keep
fn mail_cost(sealed: &Bytes) -> usize {
    sealed.len().max(1024)
}

/// Who left a letter: a number from the sender's address that means nothing outside this process
pub type MailSender = u64;

#[derive(Clone)]
struct KeptLetter {
    at: u64,
    from: MailSender,
    sealed: Bytes,
}

#[derive(Debug, thiserror::Error, PartialEq, Eq)]
pub enum RelayError {
    #[error("{0}")]
    Listing(#[from] ListingError),
    #[error("this offer was cancelled or already filled")]
    Closed,
    #[error("too many open offers for this account (at most {MAX_PER_MAKER})")]
    MakerLimit,
    #[error("the relay is full; try again later")]
    Full,
    #[error("the maker's account does not hold enough to back this offer")]
    Unfunded,
    #[error("the maker's account holds too little of the chain's coin for the network fees of its open offers (it needs {0}, in the coin's smallest unit)")]
    GasShort(U256),
    #[error("too many new offers from this relay at once; the rest are read next time")]
    PeerBudget,
    #[error("no such offer")]
    NotFound,
    #[error("chain {0} is not served here")]
    Chain(u64),
    #[error("not a claim on the pinned contract: {0}")]
    NotAClaim(String),
    #[error("the claimed swap does not come from an offer this relay knows")]
    UnknownListing,
    #[error("a letter must be a sealed message of at most 512 KB to a mailbox")]
    BadMail,
    #[error("an offer on Solana needs the maker's signed Solana account next to it")]
    SolAccount,
    #[error("not a transaction id of this chain")]
    BadTx,
    #[error("the chain could not be read: {0}")]
    ChainRead(String),
}

/// A transaction's id as its chain shows it: `0x` and 64 hex digits (EVM), or a Solana signature
/// in base58. Kept as that text, so trades of every chain share one record.
#[derive(Clone, Debug, PartialEq, Eq, Hash, PartialOrd, Ord, Serialize, Deserialize)]
#[serde(try_from = "String", into = "String")]
pub struct TxId(String);

impl TxId {
    pub fn evm(&self) -> Option<B256> {
        (self.0.len() == 66 && self.0.starts_with("0x")).then(|| self.0.parse().ok()).flatten()
    }

    pub fn solana(&self) -> Option<[u8; 64]> {
        if self.0.len() < 64 || self.0.len() > 90 {
            return None;
        }
        bs58::decode(&self.0).into_vec().ok()?.try_into().ok()
    }
}

impl TryFrom<String> for TxId {
    type Error = String;
    fn try_from(text: String) -> Result<Self, String> {
        let id = TxId(text);
        match (id.evm(), id.solana()) {
            // One form per hash, however it was typed
            (Some(hash), _) => Ok(TxId(hash.to_string())),
            (None, Some(_)) => Ok(id),
            _ => Err("not a transaction id".into()),
        }
    }
}

impl From<TxId> for String {
    fn from(id: TxId) -> String {
        id.0
    }
}

impl From<B256> for TxId {
    fn from(hash: B256) -> Self {
        TxId(hash.to_string())
    }
}

impl std::fmt::Display for TxId {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.0)
    }
}

/// What the chain says about a reported claim transaction
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum ClaimLookup {
    /// Unknown to the node yet, or not yet final
    Pending,
    Final { swap: Swap, at: u64 },
    /// As `Final`, on Solana: the traders are Solana accounts and the amount is in lamports
    /// `asset`: what was claimed, as a listing names it (zero: SOL; a token's stand-in address)
    FinalSol { owner: B256, claimer: B256, lamports: u64, nonce: u64, at: u64, asset: Address },
    NotAClaim(String),
}

/// Read-only chain access, one per chain id
pub trait ChainView: Send + Sync {
    fn balance(&self, account: Address) -> impl std::future::Future<Output = Result<U256, String>> + Send;
    fn claim(&self, tx: &TxId) -> impl std::future::Future<Output = Result<ClaimLookup, String>> + Send;
    /// A Solana cluster: offers there come with the maker's signed Solana account
    fn solana(&self) -> bool {
        false
    }
    /// Lamports a Solana account holds
    fn sol_balance(&self, _account: B256) -> impl std::future::Future<Output = Result<U256, String>> + Send {
        async { Err("not a Solana chain".to_string()) }
    }
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Print {
    pub pair: String,
    pub chain_id: u64,
    pub tx: TxId,
    /// Block time of the claim
    pub at: u64,
    /// Coin amount (wei), from the chain
    pub value: U256,
    /// XMZ atoms, from the maker-signed offer (a part of a partial offer: at the offer's price)
    #[serde(with = "u64_string")]
    pub xmz: u64,
    pub listing: B256,
}

/// Atoms in one coin of a pair's private side: XMR has 12 decimal places, XMZ 11.
pub fn private_unit(pair: &str) -> f64 {
    if pair.ends_with("/XMR") {
        1e12
    } else {
        1e11
    }
}

impl Print {
    /// Coin per XMZ (or per XMR on a Monero pair)
    pub fn price(&self) -> f64 {
        // The coin's smallest unit: wei (18 places), lamports on Solana (9), USDT base units (6)
        let unit = if self.pair == "USDT/XMZ" || self.pair == "USDT/XMR" {
            1e6
        } else if monzero_dex_evm::Chain::from_id(self.chain_id).is_some_and(|c| c.is_solana()) {
            1e9
        } else {
            1e18
        };
        let coin = self.value.to_string().parse::<f64>().unwrap_or(0.0) / unit;
        coin / (self.xmz as f64 / private_unit(&self.pair))
    }
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct Candle {
    /// Bucket start, unix seconds
    pub t: u64,
    pub o: f64,
    pub h: f64,
    pub l: f64,
    pub c: f64,
    /// XMZ volume
    pub v: f64,
    /// Coin volume
    pub vc: f64,
    /// Number of trades
    pub n: u32,
}

#[derive(Clone, Debug, Default, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Snapshot {
    pub active: Vec<SignedListing>,
    pub archive: Vec<SignedListing>,
    /// id -> time it closed (cancelled or filled)
    pub closed: BTreeMap<B256, u64>,
    pub prints: Vec<Print>,
    /// (chain id, tx) -> first reported
    pub pending: Vec<(u64, TxId, u64)>,
    /// Makers' signed Solana accounts, for the offers on Solana
    #[serde(default)]
    pub sol_accounts: Vec<SignedSolAccount>,
    #[serde(default)]
    pub utxo_active: Vec<utxo::SignedUtxoListing>,
    #[serde(default)]
    pub utxo_closed: Vec<(B256, u64)>,
    /// Direct (coin <-> coin) offers
    #[serde(default)]
    pub direct_active: Vec<SignedDirectListing>,
    #[serde(default)]
    pub direct_closed: Vec<(B256, u64)>,
    /// Signed cancels: (cancel, forget after, the offer was not known here)
    #[serde(default)]
    pub cancels: Vec<(SignedCancel, u64, bool)>,
}

/// One answer to "which offers are open": the offers, and what the relay knows about them
/// beside what their makers signed
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Board<T> {
    pub listings: Vec<T>,
    /// Of `listings`: those whose maker has not read its mailbox for `STALE_SECS` (only when asked for)
    pub stale: Vec<B256>,
    /// Offer id -> when its maker last read its mailbox here (or the offer arrived)
    pub last_seen: BTreeMap<B256, u64>,
    /// Maker -> trades of its offers this relay saw complete on chain (makers with none are left out)
    pub fills: BTreeMap<Address, u32>,
}

/// Direct (coin <-> coin) offers: open ones, and the ids of closed ones (never accepted again)
#[derive(Default)]
struct DirectBook {
    active: HashMap<B256, SignedDirectListing>,
    closed: HashMap<B256, u64>,
}

#[derive(Default)]
struct State {
    active: HashMap<B256, SignedListing>,
    archive: HashMap<B256, SignedListing>,
    closed: HashMap<B256, u64>,
    prints: Vec<Print>,
    print_txs: HashSet<TxId>,
    pending: HashMap<(u64, TxId), u64>,
    /// listing id -> the maker's signed Solana account
    sol_accounts: HashMap<B256, SignedSolAccount>,
    /// mailbox -> its letters, oldest first
    mail: HashMap<B256, Vec<KeptLetter>>,
    mail_bytes: usize,
    /// maker -> completed trades of its offers
    fills: HashMap<Address, u32>,
    /// sender -> what it has waiting in all mailboxes
    mail_by_sender: HashMap<MailSender, usize>,
}

impl State {
    /// Records a trade once; counts it for its offer's maker
    fn add_print(&mut self, p: Print) {
        if let Some(o) = self.active.get(&p.listing).or_else(|| self.archive.get(&p.listing)) {
            *self.fills.entry(o.listing.maker).or_default() += 1;
        }
        self.prints.push(p);
    }

    /// Drops letters of `from` (in `only`, or anywhere) until `need` bytes are free again
    fn evict_mail(&mut self, from: MailSender, only: Option<B256>, need: usize) {
        let mut freed = 0;
        for (to, letters) in self.mail.iter_mut() {
            if only.is_some_and(|o| o != *to) {
                continue;
            }
            letters.retain(|l| {
                let drop = l.from == from && freed < need;
                if drop {
                    freed += mail_cost(&l.sealed);
                }
                !drop
            });
            if freed >= need {
                break;
            }
        }
        self.forget_mail(from, freed);
        self.mail.retain(|_, b| !b.is_empty());
    }

    fn forget_mail(&mut self, from: MailSender, bytes: usize) {
        self.mail_bytes -= bytes;
        if let Some(n) = self.mail_by_sender.get_mut(&from) {
            *n -= bytes;
            if *n == 0 {
                self.mail_by_sender.remove(&from);
            }
        }
    }
}

pub struct Relay<C> {
    rules: Rules,
    chains: BTreeMap<u64, C>,
    state: Mutex<State>,
    /// BTC/XMZ and LTC/XMZ offers, for the networks this relay serves ("btc-mainnet", "ltc-mainnet", ...)
    utxo_networks: std::collections::BTreeSet<String>,
    utxo: Mutex<utxo::UtxoBook>,
    /// Direct offers with real coins are accepted (off until direct pairs open)
    direct_mainnet: bool,
    direct: Mutex<DirectBook>,
    /// Tests only: more swap contracts on the local test chain (31337)
    direct_local: Vec<Address>,
    /// Seconds without a mailbox read after which an offer is stale (0: never)
    stale_secs: u64,
    /// Stale offers are left out of the lists unless asked for
    hide_stale: bool,
    /// Offer id -> its maker's last mailbox read (or when the offer arrived, or the first upkeep
    /// after a start). Never saved: after a restart every maker starts with a full period.
    seen: Mutex<HashMap<B256, u64>>,
    /// chain id -> the least gas coin per open offer of a maker that sells for the chain's coin
    min_gas: BTreeMap<u64, U256>,
    /// (chain id, account) -> (balance, read at), for offers copied from peer relays
    balances: Mutex<HashMap<(u64, B256), (U256, u64)>>,
    /// (offer id, maker) -> (signed cancel, forget after, the offer was not known here)
    cancels: Mutex<HashMap<(B256, Address), (SignedCancel, u64, bool)>>,
}

#[derive(Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum PrintStatus {
    Recorded,
    Pending,
}

impl<C: ChainView> Relay<C> {
    pub fn new(rules: Rules, chains: BTreeMap<u64, C>) -> Self {
        Relay {
            rules,
            chains,
            state: Mutex::default(),
            utxo_networks: Default::default(),
            utxo: Mutex::default(),
            direct_mainnet: false,
            direct: Mutex::default(),
            direct_local: vec![],
            stale_secs: STALE_SECS,
            hide_stale: true,
            seen: Mutex::default(),
            min_gas: BTreeMap::new(),
            balances: Mutex::default(),
            cancels: Mutex::default(),
        }
    }

    /// `stale_secs`: 0 = no offer is ever stale. `hide`: stale offers are left out unless asked for.
    pub fn with_liveness(mut self, stale_secs: u64, hide: bool) -> Self {
        self.stale_secs = stale_secs;
        self.hide_stale = hide;
        self
    }

    pub fn stale_secs(&self) -> u64 {
        self.stale_secs
    }

    pub fn hide_stale(&self) -> bool {
        self.hide_stale
    }

    /// The least gas coin per open offer, per chain (a chain not named: 1, "not empty")
    pub fn with_min_gas(mut self, min: BTreeMap<u64, U256>) -> Self {
        self.min_gas = min;
        self
    }

    pub fn min_gas(&self, chain_id: u64) -> U256 {
        self.min_gas.get(&chain_id).copied().unwrap_or(U256::from(1u64)).max(U256::from(1u64))
    }

    fn seen(&self) -> std::sync::MutexGuard<'_, HashMap<B256, u64>> {
        self.seen.lock().unwrap_or_else(|e| e.into_inner())
    }

    fn held_cancels(&self) -> std::sync::MutexGuard<'_, HashMap<(B256, Address), (SignedCancel, u64, bool)>> {
        self.cancels.lock().unwrap_or_else(|e| e.into_inner())
    }

    /// A mailbox was read: the maker of the offer it belongs to is there, and so every open offer of
    /// that maker counts as seen. The apps read their offers' mailboxes in turn, one per market and
    /// beat, and that turn holds the maker's expired offers too (they come back into it each time
    /// the app rescans its folders): any one of them shows the app running with its keys unlocked.
    /// An offer still kept here after it closed or ran out (the archive) names its maker as well.
    pub fn polled(&self, mailbox: B256, now: u64) {
        let mut makers: HashSet<Address> = HashSet::new();
        let mut ids: Vec<B256> = vec![];
        // One lock at a time (never the offers and the direct book together)
        let xmz: Vec<(Address, B256)> = {
            let s = self.state();
            makers.extend(s.active.values().chain(s.archive.values()).filter(|o| o.listing.mailbox == mailbox).map(|o| o.listing.maker));
            s.active.values().map(|o| (o.listing.maker, o.listing.id)).collect()
        };
        let direct: Vec<(Address, B256)> = {
            let book = self.direct_book();
            makers.extend(book.active.values().filter(|o| o.listing.mailbox == mailbox).map(|o| o.listing.maker));
            book.active.values().map(|o| (o.listing.maker, o.listing.id)).collect()
        };
        if makers.is_empty() {
            return;
        }
        ids.extend(xmz.into_iter().chain(direct).filter(|(m, _)| makers.contains(m)).map(|(_, id)| id));
        if !ids.is_empty() {
            let mut seen = self.seen();
            for id in ids {
                seen.insert(id, now);
            }
        }
    }

    /// A peer relay lists the offer and saw its maker at `at`: never earlier than what is known
    /// here, never later than now (a peer cannot keep an offer alive into the future), and only
    /// for an offer that is open here
    pub fn seen_on_peer(&self, id: B256, at: u64, now: u64) {
        if !self.state().active.contains_key(&id) && !self.direct_book().active.contains_key(&id) {
            return;
        }
        let at = at.min(now);
        let mut seen = self.seen();
        let known = seen.entry(id).or_insert(at);
        *known = (*known).max(at);
    }

    /// A configured peer relay's answer to `/v1/listings` (or `/v1/direct/listings`): every offer it
    /// still lists counts as seen here too, when that peer saw its maker (`last_seen`, from a peer
    /// with the liveness rule), or now: a peer from before v1.3.13 (`peer_has_liveness` false)
    /// lists every open offer and tells nothing, so while one runs, no offer it lists is counted
    /// out here (the rule then only works once both relays run it).
    pub fn seen_in_peer_list(&self, listed: &[serde_json::Value], last_seen: &BTreeMap<B256, u64>, peer_has_liveness: bool, now: u64) {
        for id in listed.iter().filter_map(|v| serde_json::from_value::<B256>(v["listing"]["id"].clone()).ok()) {
            let at = match (peer_has_liveness, last_seen.get(&id)) {
                (true, Some(at)) => *at,
                // A peer with the liveness rule that names no time holds the offer since its own start
                _ => now,
            };
            self.seen_on_peer(id, at, now);
        }
    }

    /// An offer unknown to the clock (just after a start) is not stale
    fn is_stale(&self, seen: &HashMap<B256, u64>, id: &B256, now: u64) -> bool {
        self.stale_secs != 0 && seen.get(id).is_some_and(|at| at.saturating_add(self.stale_secs) <= now)
    }

    /// Splits open offers into the answer: stale ones left out, or (`with_stale`) named
    fn board<T>(&self, all: Vec<T>, id: impl Fn(&T) -> B256, maker: impl Fn(&T) -> Address, with_stale: bool, now: u64) -> Board<T> {
        let mut out = Board { listings: Vec::with_capacity(all.len()), stale: vec![], last_seen: BTreeMap::new(), fills: BTreeMap::new() };
        {
            let seen = self.seen();
            for o in all {
                let i = id(&o);
                let stale = self.is_stale(&seen, &i, now);
                if stale && self.hide_stale && !with_stale {
                    continue;
                }
                if stale {
                    out.stale.push(i);
                }
                if let Some(at) = seen.get(&i) {
                    out.last_seen.insert(i, *at);
                }
                out.listings.push(o);
            }
        }
        let s = self.state();
        for o in &out.listings {
            if let Some(n) = s.fills.get(&maker(o)) {
                out.fills.insert(maker(o), *n);
            }
        }
        out
    }

    /// A balance for backing an offer. From a maker: always read. For an offer copied from a peer
    /// relay (`reads`: chain reads this peer may still cost this round): a recent read is used again.
    async fn backing(&self, chain: &C, chain_id: u64, maker: Address, sol: Option<B256>, now: u64, reads: Option<&mut usize>) -> Result<U256, RelayError> {
        let key = (chain_id, sol.unwrap_or_else(|| maker.into_word()));
        if let Some(left) = reads {
            let cached = self.balances.lock().unwrap_or_else(|e| e.into_inner()).get(&key).copied();
            if let Some((balance, at)) = cached {
                if at <= now && at + BALANCE_CACHE_SECS > now {
                    return Ok(balance);
                }
            }
            if *left == 0 {
                return Err(RelayError::PeerBudget);
            }
            *left -= 1;
        }
        let balance = match sol {
            Some(account) => chain.sol_balance(account).await,
            None => chain.balance(maker).await,
        }
        .map_err(RelayError::ChainRead)?;
        let mut held = self.balances.lock().unwrap_or_else(|e| e.into_inner());
        if held.len() >= 20_000 {
            held.retain(|_, (_, at)| *at + BALANCE_CACHE_SECS > now);
        }
        held.insert(key, (balance, now));
        Ok(balance)
    }

    /// Keeps a signed cancel for the peers. False: no room (an offer unknown here, and too many of those)
    fn keep_cancel(&self, signed: &SignedCancel, until: u64, early: bool) -> bool {
        let mut held = self.held_cancels();
        let key = (signed.cancel.id, signed.cancel.maker);
        if let Some(known) = held.get_mut(&key) {
            // The offer turned up after its cancel: kept as long as the offer could come back
            if known.2 && !early {
                (known.1, known.2) = (until, false);
            }
            return true;
        }
        if held.len() >= MAX_CANCELS || (early && held.values().filter(|c| c.2).count() >= MAX_EARLY_CANCELS) {
            return false;
        }
        held.insert(key, (signed.clone(), until, early));
        true
    }

    fn cancelled(&self, id: B256, maker: Address) -> bool {
        self.held_cancels().contains_key(&(id, maker))
    }

    /// The signed cancels held, for peer relays (each checks the signatures itself)
    pub fn cancels(&self) -> Vec<SignedCancel> {
        let mut out: Vec<_> = self.held_cancels().values().map(|c| c.0.clone()).collect();
        out.sort_by(|a, b| a.cancel.id.cmp(&b.cancel.id).then(a.cancel.maker.cmp(&b.cancel.maker)));
        out
    }

    /// A signed cancel a peer relay holds: closes the offer here too (XMZ or direct), or is kept so
    /// the offer is refused when it arrives. True when it was news.
    pub fn cancel_from_peer(&self, signed: &SignedCancel, now: u64) -> Result<bool, RelayError> {
        // One already held was checked when it came; any signed cancel of (offer, maker) says the same
        let held = self.cancelled(signed.cancel.id, signed.cancel.maker);
        if !held {
            signed.verify()?;
        }
        if let Some(until) = self.close_cancelled(signed, now).or_else(|| self.close_cancelled_direct(signed, now)) {
            self.keep_cancel(signed, until, false);
            return Ok(true);
        }
        // Closed here already (taken, cancelled before, run out): it cannot come back, nothing to keep
        if held || self.closed_here(signed.cancel.id) {
            return Ok(false);
        }
        Ok(self.keep_cancel(signed, now + monzero_dex_evm::listing::MAX_LIFETIME_V2, true))
    }

    fn closed_here(&self, id: B256) -> bool {
        let s = self.state();
        if s.closed.contains_key(&id) || s.archive.contains_key(&id) {
            return true;
        }
        drop(s);
        self.direct_book().closed.contains_key(&id)
    }

    pub fn with_direct_mainnet(mut self, on: bool) -> Self {
        self.direct_mainnet = on;
        self
    }

    /// Tests only: one local node standing for both chains of a pair
    pub fn with_local_direct_contracts(mut self, contracts: Vec<Address>) -> Self {
        self.direct_local = contracts;
        self
    }

    pub fn direct_mainnet(&self) -> bool {
        self.direct_mainnet
    }

    fn direct_book(&self) -> std::sync::MutexGuard<'_, DirectBook> {
        self.direct.lock().unwrap_or_else(|e| e.into_inner())
    }

    /// What direct offers must keep to here: this relay's contracts and caps, on the chains it serves
    pub fn direct_rules(&self) -> DirectRules {
        DirectRules { contracts: self.rules.contracts.clone(), max_value: self.rules.max_value.clone(), max_token_value: self.rules.max_token_value.clone(), mainnet: self.direct_mainnet, local_contracts: self.direct_local.clone() }
    }

    /// Accepts a signed direct offer. Idempotent for the same offer. The maker's account must hold
    /// what it gives (on Solana: its named Solana account).
    pub async fn post_direct(&self, signed: SignedDirectListing, now: u64) -> Result<bool, RelayError> {
        self.post_direct_inner(signed, now, None).await
    }

    /// As `post_direct`, for an offer copied from a peer relay (see `post_from_peer`)
    pub async fn post_direct_from_peer(&self, signed: SignedDirectListing, now: u64, reads: &mut usize) -> Result<bool, RelayError> {
        self.post_direct_inner(signed, now, Some(reads)).await
    }

    async fn post_direct_inner(&self, signed: SignedDirectListing, now: u64, reads: Option<&mut usize>) -> Result<bool, RelayError> {
        let from_peer = reads.is_some();
        signed.verify(&self.direct_rules(), now)?;
        let l = &signed.listing;
        let gives = self.chain(l.gives.chain_id)?;
        self.chain(l.wants.chain_id)?;
        {
            let book = self.direct_book();
            if book.closed.contains_key(&l.id) {
                return Err(RelayError::Closed);
            }
            if let Some(known) = book.active.get(&l.id) {
                return if known == &signed { Ok(false) } else { Err(RelayError::Closed) };
            }
            if book.active.values().filter(|o| o.listing.maker == l.maker && o.listing.expires_at > now).count() >= MAX_PER_MAKER {
                return Err(RelayError::MakerLimit);
            }
            if book.active.len() >= MAX_LISTINGS {
                return Err(RelayError::Full);
            }
        }
        // Its maker cancelled it (a peer relay told us, or the cancel came before the offer)
        if self.cancelled(l.id, l.maker) {
            return Err(RelayError::Closed);
        }
        let account = match (gives.solana(), l.maker_sol) {
            (true, Some(account)) => Some(account),
            (true, None) => return Err(RelayError::SolAccount),
            (false, _) => None,
        };
        let balance = self.backing(gives, l.gives.chain_id, l.maker, account, now, reads).await?;
        // The coin itself, or for a token (USDT) the chain's coin for its fees: the relay does not
        // read token balances (the maker's own app checks the tokens before posting)
        let backed = if l.gives.asset == Address::ZERO { balance >= l.gives.value } else { !balance.is_zero() };
        if !backed {
            return Err(RelayError::Unfunded);
        }
        let mut book = self.direct_book();
        if book.closed.contains_key(&l.id) || book.active.contains_key(&l.id) {
            return Ok(false);
        }
        let id = l.id;
        book.active.insert(id, signed);
        drop(book);
        // New here from its maker: a full period to read its mailbox. Copied from another relay:
        // the sync says when that relay saw the maker (`seen_on_peer`).
        if !from_peer {
            self.seen().insert(id, now);
        }
        Ok(true)
    }

    /// Closes the maker's open direct offer; the time until which its id must stay refused
    fn close_cancelled_direct(&self, signed: &SignedCancel, now: u64) -> Option<u64> {
        let mut book = self.direct_book();
        let expires = book.active.get(&signed.cancel.id).filter(|o| o.listing.maker == signed.cancel.maker)?.listing.expires_at;
        book.active.remove(&signed.cancel.id);
        // Kept as closed until the offer itself has run out (and a week more, as every closed id):
        // a month-long offer cancelled early must not be accepted again after a week
        book.closed.insert(signed.cancel.id, now.max(expires));
        Some(expires)
    }

    pub fn cancel_direct(&self, signed: &SignedCancel, now: u64) -> Result<(), RelayError> {
        signed.verify()?;
        match self.close_cancelled_direct(signed, now) {
            Some(until) => {
                self.keep_cancel(signed, until, false);
                Ok(())
            }
            // Not open here. Nothing is kept for it: anyone can sign cancels for offers that never
            // existed (and every wallet cancels a taken offer on every relay), which would fill the
            // room held for cancels that arrive before their offer. Those come from the peer
            // relay that has the offer (`cancel_from_peer`): the maker cancels there too.
            None => Err(RelayError::NotFound),
        }
    }

    /// Open direct offers, oldest first (`pair`: one pair only, e.g. "BNB/ETH"), without the stale ones
    pub fn direct_listings(&self, pair: Option<&str>, now: u64) -> Vec<SignedDirectListing> {
        self.direct_board(pair, false, now).listings
    }

    /// As `direct_listings`, with what the relay knows about them (`with_stale`: stale ones too, named)
    pub fn direct_board(&self, pair: Option<&str>, with_stale: bool, now: u64) -> Board<SignedDirectListing> {
        let mut out: Vec<_> = self.direct_book().active.values().filter(|o| o.listing.expires_at > now && pair.is_none_or(|p| o.listing.pair == p)).cloned().collect();
        out.sort_by(|a, b| a.listing.created_at.cmp(&b.listing.created_at).then(a.listing.id.cmp(&b.listing.id)));
        self.board(out, |o| o.listing.id, |o| o.listing.maker, with_stale, now)
    }

    pub fn direct_listing(&self, id: B256) -> Option<SignedDirectListing> {
        self.direct_book().active.get(&id).cloned()
    }

    pub fn with_utxo_networks(mut self, networks: impl IntoIterator<Item = String>) -> Self {
        self.utxo_networks = networks.into_iter().collect();
        self
    }

    pub fn utxo_networks(&self) -> &std::collections::BTreeSet<String> {
        &self.utxo_networks
    }

    fn utxo_book(&self) -> std::sync::MutexGuard<'_, utxo::UtxoBook> {
        self.utxo.lock().unwrap_or_else(|e| e.into_inner())
    }

    pub fn post_utxo(&self, signed: utxo::SignedUtxoListing, now: u64) -> Result<bool, utxo::UtxoError> {
        self.utxo_book().post(signed, &self.utxo_networks, now)
    }

    pub fn cancel_utxo(&self, signed: &utxo::SignedUtxoCancel, now: u64) -> Result<(), utxo::UtxoError> {
        self.utxo_book().cancel(signed, now)
    }

    pub fn utxo_listings(&self, now: u64) -> Vec<utxo::SignedUtxoListing> {
        self.utxo_book().listings(now)
    }

    pub fn utxo_listing(&self, id: B256) -> Option<utxo::SignedUtxoListing> {
        self.utxo_book().get(id)
    }

    pub fn rules(&self) -> &Rules {
        &self.rules
    }

    fn state(&self) -> std::sync::MutexGuard<'_, State> {
        self.state.lock().unwrap_or_else(|e| e.into_inner())
    }

    fn chain(&self, id: u64) -> Result<&C, RelayError> {
        self.chains.get(&id).ok_or(RelayError::Chain(id))
    }

    /// Accepts a signed offer. Idempotent for the same offer.
    pub async fn post(&self, signed: SignedListing, now: u64) -> Result<bool, RelayError> {
        self.post_with(signed, None, now).await
    }

    /// As `post`; `account` is the maker's signed Solana account, which an offer on Solana needs
    pub async fn post_with(&self, signed: SignedListing, account: Option<SignedSolAccount>, now: u64) -> Result<bool, RelayError> {
        self.post_inner(signed, account, now, None).await
    }

    /// As `post_with`, for an offer copied from a peer relay. `reads`: how many chain reads this
    /// peer may still cost this round; a balance read in the last minutes is used again and costs
    /// none. With none left the offer waits for a later round (`PeerBudget`).
    pub async fn post_from_peer(&self, signed: SignedListing, account: Option<SignedSolAccount>, now: u64, reads: &mut usize) -> Result<bool, RelayError> {
        self.post_inner(signed, account, now, Some(reads)).await
    }

    async fn post_inner(&self, signed: SignedListing, account: Option<SignedSolAccount>, now: u64, reads: Option<&mut usize>) -> Result<bool, RelayError> {
        let from_peer = reads.is_some();
        signed.verify(&self.rules, now)?;
        let l = &signed.listing;
        let chain = self.chain(l.chain_id)?;
        let account = match (chain.solana(), account) {
            (true, Some(a)) => {
                a.verify(l)?;
                Some(a)
            }
            (true, None) => return Err(RelayError::SolAccount),
            (false, _) => None,
        };
        {
            let s = self.state();
            if s.closed.contains_key(&l.id) {
                return Err(RelayError::Closed);
            }
            if let Some(known) = s.active.get(&l.id) {
                return if known == &signed { Ok(false) } else { Err(RelayError::Closed) };
            }
            if s.active.values().filter(|o| o.listing.maker == l.maker && o.listing.expires_at > now).count() >= MAX_PER_MAKER {
                return Err(RelayError::MakerLimit);
            }
            if s.active.len() >= MAX_LISTINGS {
                return Err(RelayError::Full);
            }
        }
        // Its maker cancelled it (a peer relay told us, or the cancel came before the offer)
        if self.cancelled(l.id, l.maker) {
            return Err(RelayError::Closed);
        }
        // A seller for the chain's own coin pays its claim itself: gas for this offer and for each
        // such offer it already has open
        let sells_for_coin = |o: &monzero_dex_evm::listing::Listing| o.maker_role() == Role::Claimer && o.asset() == Address::ZERO;
        let per_offer = self.min_gas(l.chain_id);
        let gas_needed = if sells_for_coin(l) && per_offer > U256::from(1u64) {
            let open = self.state().active.values().filter(|o| o.listing.maker == l.maker && o.listing.chain_id == l.chain_id && o.listing.expires_at > now && sells_for_coin(&o.listing)).count();
            per_offer.saturating_mul(U256::from(open + 1))
        } else {
            // No minimum set for this chain: "not empty", as before
            U256::from(1u64)
        };
        // Spam guard: the maker's account backs the offer (the coin for a buyer, gas for a seller)
        let balance = self.backing(chain, l.chain_id, l.maker, account.as_ref().map(|a| a.note.account), now, reads).await?;
        // A buyer backs the offer with the coin it pays; for a token (USDT) offer, as for a direct
        // offer, with the chain's coin for its fees: the relay does not read token balances (the
        // maker's own app checks the tokens before posting). Comparing the gas coin with a token
        // amount refused every USDT offer that buys (22 Nov 2026, USDT-BSC/XMR).
        let backed = match l.maker_role() {
            Role::Owner if l.asset() == Address::ZERO => balance >= l.value,
            // A token (USDT) offer either way: not empty, as before (a relay may pay those fees)
            Role::Owner | Role::Claimer => !balance.is_zero(),
        };
        if !backed {
            return Err(RelayError::Unfunded);
        }
        if balance < gas_needed {
            return Err(RelayError::GasShort(gas_needed));
        }
        let mut s = self.state();
        if s.closed.contains_key(&l.id) || s.active.contains_key(&l.id) {
            return Ok(false);
        }
        if let Some(a) = account {
            s.sol_accounts.insert(l.id, a);
        }
        let id = l.id;
        s.active.insert(id, signed);
        drop(s);
        // New here from its maker: a full period to read its mailbox. Copied from another relay:
        // the sync says when that relay saw the maker (`seen_on_peer`).
        if !from_peer {
            self.seen().insert(id, now);
        }
        Ok(true)
    }

    /// Closes the maker's open offer; the time until which its id must stay refused
    fn close_cancelled(&self, signed: &SignedCancel, now: u64) -> Option<u64> {
        let mut s = self.state();
        s.active.get(&signed.cancel.id).filter(|o| o.listing.maker == signed.cancel.maker)?;
        let listing = s.active.remove(&signed.cancel.id).expect("present");
        let expires = listing.listing.expires_at;
        s.closed.insert(listing.listing.id, now);
        s.archive.insert(listing.listing.id, listing);
        Some(expires)
    }

    pub fn cancel(&self, signed: &SignedCancel, now: u64) -> Result<(), RelayError> {
        signed.verify()?;
        match self.close_cancelled(signed, now) {
            // The signed cancel is kept until the offer has run out, for the peer relays
            Some(until) => {
                self.keep_cancel(signed, until, false);
                Ok(())
            }
            // Not open here. Nothing is kept for it: anyone can sign cancels for offers that never
            // existed (and every wallet cancels a taken offer on every relay), which would fill the
            // room held for cancels that arrive before their offer. Those come from the peer
            // relay that has the offer (`cancel_from_peer`): the maker cancels there too.
            None => Err(RelayError::NotFound),
        }
    }

    /// Open offers, lowest price (coin per XMZ) first, without the stale ones. `partial`: also
    /// offers that may be partly taken, which apps from before them cannot read (they read the
    /// whole list or nothing).
    pub fn listings(&self, pair: Option<&str>, partial: bool, now: u64) -> Vec<SignedListing> {
        self.listings_board(pair, partial, false, now).listings
    }

    /// As `listings`, with what the relay knows about them (`with_stale`: stale ones too, named)
    pub fn listings_board(&self, pair: Option<&str>, partial: bool, with_stale: bool, now: u64) -> Board<SignedListing> {
        let mut out: Vec<_> = self
            .state()
            .active
            .values()
            .filter(|o| o.listing.expires_at > now && pair.is_none_or(|p| o.listing.pair == p) && (partial || o.listing.schema == monzero_dex_evm::listing::LISTING_SCHEMA))
            .cloned()
            .collect();
        // a.value / a.xmz against b.value / b.xmz, without rounding
        let key = |o: &SignedListing, other: &SignedListing| o.listing.value.saturating_mul(U256::from(other.listing.xmz));
        out.sort_by(|a, b| key(a, b).cmp(&key(b, a)).then(a.listing.id.cmp(&b.listing.id)));
        self.board(out, |o| o.listing.id, |o| o.listing.maker, with_stale, now)
    }

    /// An open or recently closed offer
    pub fn listing(&self, id: B256) -> Option<SignedListing> {
        let s = self.state();
        s.active.get(&id).or_else(|| s.archive.get(&id)).cloned()
    }

    /// Adds a closed offer learned from a peer relay, so its trades can be matched
    pub fn remember(&self, signed: SignedListing, account: Option<SignedSolAccount>) -> Result<(), RelayError> {
        // Its time window has passed; check everything else as of when it was made
        signed.verify(&self.rules, signed.listing.created_at)?;
        if let Some(a) = &account {
            a.verify(&signed.listing)?;
        }
        let mut s = self.state();
        if let Some(a) = account {
            s.sol_accounts.entry(signed.listing.id).or_insert(a);
        }
        if !s.active.contains_key(&signed.listing.id) {
            s.archive.entry(signed.listing.id).or_insert(signed);
        }
        Ok(())
    }

    pub fn prints(&self, pair: Option<&str>, since: u64) -> Vec<Print> {
        let s = self.state();
        let mut out: Vec<_> = s.prints.iter().filter(|p| p.at >= since && pair.is_none_or(|x| p.pair == x)).cloned().collect();
        out.sort_by(|a, b| b.at.cmp(&a.at).then(a.tx.cmp(&b.tx)));
        out
    }

    pub fn known_print(&self, tx: &TxId) -> bool {
        self.state().print_txs.contains(tx)
    }

    /// The signed Solana accounts of the offers held (open or recently closed)
    pub fn sol_accounts(&self) -> Vec<SignedSolAccount> {
        self.state().sol_accounts.values().cloned().collect()
    }

    pub fn sol_account(&self, id: B256) -> Option<SignedSolAccount> {
        self.state().sol_accounts.get(&id).cloned()
    }

    /// A reported claim: recorded once final on chain, kept pending until then
    pub async fn report(&self, chain_id: u64, tx: TxId, now: u64) -> Result<PrintStatus, RelayError> {
        if self.known_print(&tx) {
            return Ok(PrintStatus::Recorded);
        }
        let lookup = self.chain(chain_id)?.claim(&tx).await.map_err(RelayError::ChainRead)?;
        // What the claim paid out, in the offer's terms: (nonce, amount, the maker's side matches)
        type Seen<'a> = (U256, U256, u64, Box<dyn Fn(&SignedListing, Option<&SignedSolAccount>) -> bool + Send + 'a>);
        let (nonce, value, at, maker_ok): Seen = match lookup {
            ClaimLookup::NotAClaim(why) => {
                self.state().pending.remove(&(chain_id, tx));
                return Err(RelayError::NotAClaim(why));
            }
            ClaimLookup::Pending => {
                let mut s = self.state();
                if !s.pending.contains_key(&(chain_id, tx.clone())) && s.pending.len() >= MAX_PENDING {
                    return Err(RelayError::Full);
                }
                s.pending.entry((chain_id, tx)).or_insert(now);
                return Ok(PrintStatus::Pending);
            }
            ClaimLookup::Final { swap, at } => {
                let asset = swap.asset;
                let (owner, claimer) = (swap.owner, swap.claimer);
                (swap.nonce, swap.value, at, Box::new(move |o, _| {
                    asset == o.listing.asset()
                        && match o.listing.maker_role() {
                            Role::Owner => owner == o.listing.maker,
                            Role::Claimer => claimer == o.listing.maker,
                        }
                }))
            }
            // On Solana the maker's side is the account its signed note names
            ClaimLookup::FinalSol { owner, claimer, lamports, nonce, at, asset } => (U256::from(nonce), U256::from(lamports), at, Box::new(move |o, account| {
                asset == o.listing.asset() && account.is_some_and(|a| match o.listing.maker_role() {
                    Role::Owner => owner == a.note.account,
                    Role::Claimer => claimer == a.note.account,
                })
            })),
        };
        let mut s = self.state();
        s.pending.remove(&(chain_id, tx.clone()));
        // A trade's id is its listing's id; the swap nonce is the id's first 8 bytes
        let listing = s.active.values().chain(s.archive.values()).find(|o| o.listing.swap_nonce() == nonce).cloned().ok_or(RelayError::UnknownListing)?;
        let id = listing.listing.id;
        let l = &listing.listing;
        // All of the offer, or for a partial offer any part it allows (from its minimum up)
        let amount_ok = value == l.value || l.min_xmz.is_some_and(|min| value >= l.fill_value(min) && value < l.value);
        if l.chain_id != chain_id || !amount_ok || !maker_ok(&listing, s.sol_accounts.get(&id)) {
            return Err(RelayError::UnknownListing);
        }
        // The XMZ of a part, at the offer's price (the chain shows only the coin)
        let xmz = if value == l.value {
            l.xmz
        } else {
            u64::try_from(value * U256::from(l.xmz) / l.value).unwrap_or(l.xmz).min(l.xmz)
        };
        // One trade per offer: a second claim under the same offer is not another trade
        if s.print_txs.insert(tx.clone()) && !s.prints.iter().any(|p| p.listing == id) {
            s.add_print(Print { pair: l.pair.clone(), chain_id, tx, at, value, xmz, listing: id });
        }
        if let Some(filled) = s.active.remove(&id) {
            s.archive.insert(id, filled);
        }
        s.closed.entry(id).or_insert(now);
        Ok(PrintStatus::Recorded)
    }

    /// Checks every pending claim again
    pub async fn recheck(&self, now: u64) {
        let pending: Vec<_> = self.state().pending.keys().cloned().collect();
        for (chain, tx) in pending {
            let _ = self.report(chain, tx, now).await;
        }
    }

    /// Leaves a sealed letter for a mailbox. Idempotent for the same letter.
    ///
    /// Anyone may write to any mailbox: that is how a buyer first reaches a maker it has never met,
    /// so there is nothing the sender could prove about the mailbox. What keeps one sender from
    /// using up a mailbox (or the relay) is its share: it has a budget, and when space runs out the
    /// letters of whoever holds the most make room for a sender holding less.
    pub fn post_mail(&self, to: B256, sealed: Bytes, from: MailSender, now: u64) -> Result<(), RelayError> {
        if sealed.len() > MAX_SEALED || sealed.len() < 48 || to == B256::ZERO {
            return Err(RelayError::BadMail);
        }
        let cost = mail_cost(&sealed);
        let mut s = self.state();
        let mut in_box: HashMap<MailSender, usize> = HashMap::new();
        for l in s.mail.get(&to).into_iter().flatten() {
            if l.sealed == sealed {
                return Ok(());
            }
            *in_box.entry(l.from).or_default() += mail_cost(&l.sealed);
        }
        let own_box = in_box.get(&from).copied().unwrap_or(0) + cost;
        let own_all = s.mail_by_sender.get(&from).copied().unwrap_or(0) + cost;
        if own_box > MAIL_PER_SENDER_BOX || own_all > MAIL_PER_SENDER {
            return Err(RelayError::Full);
        }
        let heaviest = |m: &HashMap<MailSender, usize>| m.iter().max_by_key(|(_, n)| **n).map(|(f, n)| (*f, *n));
        let over = (in_box.values().sum::<usize>() + cost).saturating_sub(MAIL_PER_BOX);
        if over > 0 {
            match heaviest(&in_box) {
                Some((f, n)) if f != from && n > own_box => s.evict_mail(f, Some(to), over),
                _ => return Err(RelayError::Full),
            }
        }
        let over = (s.mail_bytes + cost).saturating_sub(MAIL_TOTAL);
        if over > 0 {
            match heaviest(&s.mail_by_sender) {
                Some((f, n)) if f != from && n > own_all => s.evict_mail(f, None, over),
                _ => return Err(RelayError::Full),
            }
        }
        s.mail_bytes += cost;
        *s.mail_by_sender.entry(from).or_default() += cost;
        s.mail.entry(to).or_default().push(KeptLetter { at: now, from, sealed });
        Ok(())
    }

    /// Letters for a mailbox received at or after `since`, oldest first. A reader that asks for
    /// everything gets one letter of each sender in turn, up to `MAIL_PER_READ`: apps look at the
    /// first 64 letters only, so one sender's pile must not hide another's letter behind it.
    pub fn mail(&self, to: B256, since: u64) -> Vec<(u64, Bytes)> {
        let s = self.state();
        let Some(letters) = s.mail.get(&to) else { return vec![] };
        if since > 0 {
            return letters.iter().filter(|l| l.at >= since).map(|l| (l.at, l.sealed.clone())).collect();
        }
        let mut turn: HashMap<MailSender, usize> = HashMap::new();
        let mut order: Vec<(usize, &KeptLetter)> = letters
            .iter()
            .map(|l| {
                let n = turn.entry(l.from).or_default();
                *n += 1;
                (*n, l)
            })
            .collect();
        order.sort_by_key(|(n, _)| *n); // stable: oldest first within a turn
        let mut room = MAIL_PER_READ;
        let mut out = vec![];
        for (_, l) in order {
            if l.sealed.len() > room {
                break;
            }
            room -= l.sealed.len();
            out.push((l.at, l.sealed.clone()));
        }
        out
    }

    /// Closes expired offers and forgets old ones
    pub fn prune(&self, now: u64) {
        let mut s = self.state();
        let mut gone: Vec<(MailSender, usize)> = vec![];
        for b in s.mail.values_mut() {
            b.retain(|l| {
                let keep = l.at + MAIL_SECS > now;
                if !keep {
                    gone.push((l.from, mail_cost(&l.sealed)));
                }
                keep
            });
        }
        s.mail.retain(|_, b| !b.is_empty());
        for (from, bytes) in gone {
            s.forget_mail(from, bytes);
        }
        drop(s);
        self.utxo_book().prune(now);
        {
            let mut book = self.direct_book();
            let expired: Vec<_> = book.active.iter().filter(|(_, o)| o.listing.expires_at <= now).map(|(id, o)| (*id, o.listing.expires_at)).collect();
            for (id, at) in expired {
                book.active.remove(&id);
                book.closed.insert(id, at);
            }
            book.closed.retain(|_, at| *at + ARCHIVE_SECS > now);
        }
        let mut s = self.state();
        let expired: Vec<_> = s.active.iter().filter(|(_, o)| o.listing.expires_at <= now).map(|(id, _)| *id).collect();
        for id in expired {
            let o = s.active.remove(&id).expect("present");
            s.archive.insert(id, o);
        }
        s.archive.retain(|_, o| o.listing.expires_at + ARCHIVE_SECS > now);
        let State { active, archive, sol_accounts, closed, .. } = &mut *s;
        sol_accounts.retain(|id, _| active.contains_key(id) || archive.contains_key(id));
        // A closed offer still held (a month-long one, cancelled early) stays closed: forgotten
        // after a week it could be posted again by anyone who kept its signed text
        closed.retain(|id, at| *at + ARCHIVE_SECS > now || archive.contains_key(id));
        s.pending.retain(|_, at| *at + PENDING_SECS > now);
        let mut open: HashSet<B256> = s.active.keys().copied().collect();
        drop(s);
        open.extend(self.direct_book().active.keys().copied());
        {
            // Offers held from before this start: their makers' period starts now
            let mut seen = self.seen();
            seen.retain(|id, _| open.contains(id));
            for id in open {
                seen.entry(id).or_insert(now);
            }
        }
        self.held_cancels().retain(|_, c| c.1 > now);
    }

    pub fn candles(&self, pair: &str, interval: u64, since: u64) -> Vec<Candle> {
        let s = self.state();
        let mut prints: Vec<_> = s.prints.iter().filter(|p| p.pair == pair && p.at >= since).collect();
        prints.sort_by(|a, b| a.at.cmp(&b.at).then(a.tx.cmp(&b.tx)));
        let mut out: Vec<Candle> = Vec::new();
        for p in prints {
            let (t, price) = (p.at - p.at % interval, p.price());
            let (v, vc) = (p.xmz as f64 / private_unit(&p.pair), price * p.xmz as f64 / private_unit(&p.pair));
            match out.last_mut() {
                Some(c) if c.t == t => {
                    c.h = c.h.max(price);
                    c.l = c.l.min(price);
                    c.c = price;
                    c.v += v;
                    c.vc += vc;
                    c.n += 1;
                }
                _ => out.push(Candle { t, o: price, h: price, l: price, c: price, v, vc, n: 1 }),
            }
        }
        out
    }

    pub fn snapshot(&self) -> Snapshot {
        // One lock of the BTC book at a time (a guard lives to the end of its expression)
        let (utxo_active, utxo_closed) = self.utxo_book().snapshot();
        let (direct_active, direct_closed) = {
            let book = self.direct_book();
            (book.active.values().cloned().collect(), book.closed.iter().map(|(k, v)| (*k, *v)).collect())
        };
        let s = self.state();
        Snapshot {
            active: s.active.values().cloned().collect(),
            archive: s.archive.values().cloned().collect(),
            closed: s.closed.iter().map(|(k, v)| (*k, *v)).collect(),
            prints: s.prints.clone(),
            pending: s.pending.iter().map(|((c, t), at)| (*c, t.clone(), *at)).collect(),
            sol_accounts: s.sol_accounts.values().cloned().collect(),
            utxo_active,
            utxo_closed,
            direct_active,
            direct_closed,
            cancels: self.held_cancels().values().cloned().collect(),
        }
    }

    /// Loads a saved snapshot, checking every signed offer again
    pub fn restore(&self, snap: Snapshot) {
        let mut s = self.state();
        for o in snap.active {
            if o.verify(&self.rules, o.listing.created_at).is_ok() {
                s.active.insert(o.listing.id, o);
            }
        }
        for o in snap.archive {
            if o.verify(&self.rules, o.listing.created_at).is_ok() {
                s.archive.insert(o.listing.id, o);
            }
        }
        s.closed.extend(snap.closed);
        for a in snap.sol_accounts {
            let known = s.active.get(&a.note.id).or_else(|| s.archive.get(&a.note.id));
            if known.is_some_and(|o| a.verify(&o.listing).is_ok()) {
                s.sol_accounts.insert(a.note.id, a);
            }
        }
        for p in snap.prints {
            if s.print_txs.insert(p.tx.clone()) {
                s.add_print(p);
            }
        }
        s.pending.extend(snap.pending.into_iter().map(|(c, t, at)| ((c, t), at)));
        drop(s);
        self.utxo_book().restore(snap.utxo_active, snap.utxo_closed, &self.utxo_networks);
        let rules = self.direct_rules();
        let mut book = self.direct_book();
        book.closed.extend(snap.direct_closed);
        for o in snap.direct_active {
            if !book.closed.contains_key(&o.listing.id) && o.verify(&rules, o.listing.created_at).is_ok() {
                book.active.insert(o.listing.id, o);
            }
        }
        drop(book);
        let mut held = self.held_cancels();
        for c in snap.cancels {
            if c.0.verify().is_ok() {
                held.insert((c.0.cancel.id, c.0.cancel.maker), c);
            }
        }
    }
}

mod u64_string {
    use serde::{de::Error, Deserialize, Deserializer, Serializer};

    pub fn serialize<S: Serializer>(v: &u64, s: S) -> Result<S::Ok, S::Error> {
        s.serialize_str(&v.to_string())
    }

    pub fn deserialize<'de, D: Deserializer<'de>>(d: D) -> Result<u64, D::Error> {
        String::deserialize(d)?.parse().map_err(D::Error::custom)
    }
}

#[cfg(test)]
mod tests;
