//! The relay's HTTP API (v1). Reads are open to any site (CORS); writes are signed or checked on chain.

use crate::{ChainView, PrintStatus, Relay, RelayError, INTERVALS};
use alloy::primitives::B256;
use axum::extract::{ConnectInfo, DefaultBodyLimit, Path, Query, State};
use axum::http::{HeaderMap, StatusCode};
use axum::response::{IntoResponse, Response};
use axum::routing::{get, post};
use axum::{Json, Router};
use monzero_dex_evm::listing::{SignedCancel, SignedListing};
use serde::Deserialize;
use serde_json::{json, Value};
use std::collections::HashMap;
use std::net::{IpAddr, SocketAddr};
use std::sync::{Arc, Mutex};
use std::time::{SystemTime, UNIX_EPOCH};

/// Writes one address may make per minute
pub const WRITES_PER_MINUTE: u32 = 120;
const MAX_BODY: usize = 16 * 1024;
const MAX_MAIL_BODY: usize = 2 * monzero_dex_evm::mail::MAX_SEALED + 1024;

/// The network a sender counts as: an IPv4 address, or the /64 of an IPv6 one (a single host has
/// the whole /64 to pick addresses from)
pub fn sender_net(ip: IpAddr) -> IpAddr {
    match ip.to_canonical() {
        IpAddr::V6(v6) => {
            let mut o = v6.octets();
            o[8..].fill(0);
            IpAddr::from(o)
        }
        v4 => v4,
    }
}

pub fn now() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0)
}

pub struct Api<C> {
    pub relay: Arc<Relay<C>>,
    pub peers: Vec<String>,
    /// Behind a local reverse proxy: take the client address from X-Real-IP
    pub trust_proxy: bool,
    writes: Mutex<HashMap<IpAddr, (u64, u32)>>,
    /// Turns a sender's network into the number its mail is counted under (addresses are not kept)
    sender_key: std::hash::RandomState,
}

impl<C> Api<C> {
    pub fn new(relay: Arc<Relay<C>>, peers: Vec<String>, trust_proxy: bool) -> Self {
        Api { relay, peers, trust_proxy, writes: Mutex::default(), sender_key: Default::default() }
    }

    fn sender(&self, headers: &HeaderMap, peer: SocketAddr) -> IpAddr {
        sender_net(if self.trust_proxy {
            headers.get("x-real-ip").and_then(|v| v.to_str().ok()).and_then(|v| v.parse().ok()).unwrap_or(peer.ip())
        } else {
            peer.ip()
        })
    }

    fn allow_write(&self, headers: &HeaderMap, peer: SocketAddr, now: u64) -> bool {
        let ip = self.sender(headers, peer);
        let mut w = self.writes.lock().unwrap_or_else(|e| e.into_inner());
        if w.len() > 50_000 {
            w.retain(|_, (start, _)| *start + 60 > now);
        }
        let entry = w.entry(ip).or_insert((now, 0));
        if entry.0 + 60 <= now {
            *entry = (now, 0);
        }
        entry.1 += 1;
        entry.1 <= WRITES_PER_MINUTE
    }
}

struct Failure(StatusCode, String);

impl IntoResponse for Failure {
    fn into_response(self) -> Response {
        (self.0, Json(json!({ "error": self.1 }))).into_response()
    }
}

impl From<RelayError> for Failure {
    fn from(e: RelayError) -> Self {
        let status = match e {
            RelayError::NotFound => StatusCode::NOT_FOUND,
            RelayError::MakerLimit | RelayError::Full => StatusCode::TOO_MANY_REQUESTS,
            RelayError::ChainRead(_) => StatusCode::SERVICE_UNAVAILABLE,
            _ => StatusCode::BAD_REQUEST,
        };
        Failure(status, e.to_string())
    }
}

fn limited() -> Failure {
    Failure(StatusCode::TOO_MANY_REQUESTS, "too many requests; try again in a minute".into())
}

#[derive(Deserialize)]
struct PairQuery {
    pair: Option<String>,
    since: Option<u64>,
    /// `listings`: "1" to include offers that may be partly taken
    partial: Option<String>,
    /// `listings`: "1" to include offers whose maker has not read its mailbox lately (named in `stale`)
    stale: Option<String>,
}

fn flag(v: &Option<String>) -> bool {
    v.as_deref().is_some_and(|p| p == "1" || p == "true")
}

/// The list of open offers as apps since the opening read it (`listings`: signed offers, nothing
/// added inside them: apps refuse an offer with a field they do not know), and beside it what the
/// relay knows: which of them are stale, when each maker was last seen, makers' completed trades.
/// Apps from before these fields skip them.
pub(crate) fn board_json<T: serde::Serialize>(b: crate::Board<T>, stale_secs: u64) -> Value {
    json!({ "listings": b.listings, "stale": b.stale, "lastSeen": b.last_seen, "staleAfterSecs": stale_secs, "makerFills": b.fills })
}

#[derive(Deserialize)]
struct CandleQuery {
    pair: String,
    interval: Option<u64>,
    since: Option<u64>,
}

#[derive(Deserialize)]
struct MailQuery {
    to: B256,
    since: Option<u64>,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
struct Report {
    chain_id: u64,
    tx: crate::TxId,
}

pub fn router<C: ChainView + 'static>(api: Arc<Api<C>>) -> Router {
    let cors = tower_http::cors::CorsLayer::new()
        .allow_origin(tower_http::cors::Any)
        .allow_methods([axum::http::Method::GET, axum::http::Method::POST])
        .allow_headers([axum::http::header::CONTENT_TYPE]);
    Router::new()
        .route("/v1/info", get(info::<C>))
        .route("/v1/listings", get(listings::<C>).post(post_listing::<C>))
        .route("/v1/listings/{id}", get(listing::<C>))
        .route("/v1/sol-accounts", get(sol_accounts::<C>))
        .route("/v1/cancel", post(cancel::<C>))
        .route("/v1/closed", get(closed::<C>))
        .route("/v1/prints", get(prints::<C>).post(report::<C>))
        .route("/v1/candles", get(candles::<C>))
        .route("/v1/utxo/listings", get(utxo_listings::<C>).post(post_utxo::<C>))
        .route("/v1/utxo/listings/{id}", get(utxo_listing::<C>))
        .route("/v1/utxo/cancel", post(cancel_utxo::<C>))
        .route("/v1/direct/listings", get(direct_listings::<C>).post(post_direct::<C>))
        .route("/v1/direct/listings/{id}", get(direct_listing::<C>))
        .route("/v1/direct/cancel", post(cancel_direct::<C>))
        .layer(DefaultBodyLimit::max(MAX_BODY))
        // Sealed letters are large (the cross-curve proof), hex in JSON doubles them
        .route("/v1/mail", get(read_mail::<C>).post(post_mail::<C>).layer(DefaultBodyLimit::max(MAX_MAIL_BODY)))
        .layer(cors)
        .with_state(api)
}

async fn info<C: ChainView>(State(api): State<Arc<Api<C>>>) -> Json<Value> {
    let rules = api.relay.rules();
    let chains: Vec<Value> = rules
        .contracts
        .iter()
        .map(|(id, contract)| {
            let chain = monzero_dex_evm::Chain::from_id(*id);
            let pair = chain.map(|c| c.pair());
            // Monero pairs: always on test networks, on main networks only when switched on
            let main = chain.is_some_and(|c| matches!(c, monzero_dex_evm::Chain::BscMainnet | monzero_dex_evm::Chain::EthMainnet | monzero_dex_evm::Chain::SolMainnet));
            let mut pairs: Vec<String> = chain.map(|c| c.pairs().iter().map(|p| p.to_string()).collect()).unwrap_or_default();
            if chain.is_some() && (!main || rules.xmr_mainnet) {
                // Each XMZ pair's Monero twin: the chain's coin and its USDT against XMR
                let xmr: Vec<String> = pairs.iter().map(|p| p.replace("/XMZ", "/XMR")).collect();
                pairs.extend(xmr);
            }
            json!({ "chainId": id, "pair": pair, "pairs": pairs, "contract": contract, "maxValue": rules.max_value.get(id), "maxTokenValue": rules.max_token_value.get(id),
                "minGasPerOffer": api.relay.min_gas(*id) })
        })
        .collect();
    Json(json!({
        "relay": "monzero-dex-relay",
        "version": env!("CARGO_PKG_VERSION"),
        "api": 1,
        "chains": chains,
        "utxoNetworks": api.relay.utxo_networks(),
        // Direct (coin <-> coin) offers between the chains above; real coins only when switched on
        "direct": { "mainnet": api.relay.direct_mainnet() },
        "peers": api.peers,
        "intervals": INTERVALS,
        "limits": { "openOffersPerMaker": crate::MAX_PER_MAKER, "writesPerMinute": WRITES_PER_MINUTE },
        // An offer whose maker has not read its mailbox for this long is stale (0: never)
        "liveness": { "staleAfterSecs": api.relay.stale_secs(), "hideStale": api.relay.hide_stale() },
    }))
}

async fn listings<C: ChainView>(State(api): State<Arc<Api<C>>>, Query(q): Query<PairQuery>) -> Json<Value> {
    Json(board_json(api.relay.listings_board(q.pair.as_deref(), flag(&q.partial), flag(&q.stale), now()), api.relay.stale_secs()))
}

async fn listing<C: ChainView>(State(api): State<Arc<Api<C>>>, Path(id): Path<B256>) -> Result<Json<SignedListing>, Failure> {
    api.relay.listing(id).map(Json).ok_or(Failure(StatusCode::NOT_FOUND, "no such offer".into()))
}

/// The makers' signed Solana accounts for the offers on Solana (peers copy them with the offers)
async fn sol_accounts<C: ChainView>(State(api): State<Arc<Api<C>>>) -> Json<Value> {
    Json(json!({ "accounts": api.relay.sol_accounts() }))
}

async fn post_listing<C: ChainView>(
    State(api): State<Arc<Api<C>>>,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    Json(mut body): Json<Value>,
) -> Result<Json<Value>, Failure> {
    let now = now();
    if !api.allow_write(&headers, peer, now) {
        return Err(limited());
    }
    // A signed offer; on Solana with the maker's signed Solana account next to it
    let bad = |e: serde_json::Error| Failure(StatusCode::BAD_REQUEST, format!("not a signed offer: {e}"));
    let account = match body.as_object_mut().and_then(|o| o.remove("solAccount")) {
        Some(a) => Some(serde_json::from_value::<monzero_dex_evm::listing::SignedSolAccount>(a).map_err(bad)?),
        None => None,
    };
    let signed: SignedListing = serde_json::from_value(body).map_err(bad)?;
    let id = signed.listing.id;
    let new = api.relay.post_with(signed, account, now).await?;
    Ok(Json(json!({ "id": id, "new": new })))
}

async fn cancel<C: ChainView>(
    State(api): State<Arc<Api<C>>>,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    Json(signed): Json<SignedCancel>,
) -> Result<Json<Value>, Failure> {
    let now = now();
    if !api.allow_write(&headers, peer, now) {
        return Err(limited());
    }
    api.relay.cancel(&signed, now)?;
    Ok(Json(json!({ "id": signed.cancel.id, "cancelled": true })))
}

/// The signed cancels held (of XMZ and direct offers alike), for peer relays: each checks the
/// signatures itself, closes the offer and never takes it in again
async fn closed<C: ChainView>(State(api): State<Arc<Api<C>>>) -> Json<Value> {
    Json(json!({ "cancels": api.relay.cancels() }))
}

async fn prints<C: ChainView>(State(api): State<Arc<Api<C>>>, Query(q): Query<PairQuery>) -> Json<Value> {
    Json(json!({ "prints": api.relay.prints(q.pair.as_deref(), q.since.unwrap_or(0)) }))
}

async fn report<C: ChainView>(
    State(api): State<Arc<Api<C>>>,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    Json(r): Json<Report>,
) -> Result<Json<Value>, Failure> {
    let now = now();
    if !api.allow_write(&headers, peer, now) {
        return Err(limited());
    }
    let status = api.relay.report(r.chain_id, r.tx.clone(), now).await?;
    let code = match status {
        PrintStatus::Recorded => "recorded",
        PrintStatus::Pending => "pending",
    };
    Ok(Json(json!({ "tx": r.tx, "status": code })))
}

async fn candles<C: ChainView>(State(api): State<Arc<Api<C>>>, Query(q): Query<CandleQuery>) -> Result<Json<Value>, Failure> {
    let interval = q.interval.unwrap_or(3600);
    if !INTERVALS.contains(&interval) {
        return Err(Failure(StatusCode::BAD_REQUEST, format!("interval must be one of {INTERVALS:?}")));
    }
    Ok(Json(json!({ "pair": q.pair, "interval": interval, "candles": api.relay.candles(&q.pair, interval, q.since.unwrap_or(0)) })))
}

async fn post_mail<C: ChainView>(
    State(api): State<Arc<Api<C>>>,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    Json(e): Json<monzero_dex_evm::mail::Envelope>,
) -> Result<Json<Value>, Failure> {
    let now = now();
    if !api.allow_write(&headers, peer, now) {
        return Err(limited());
    }
    let from = std::hash::BuildHasher::hash_one(&api.sender_key, api.sender(&headers, peer));
    api.relay.post_mail(e.to, e.sealed, from, now)?;
    Ok(Json(json!({ "to": e.to, "kept": true })))
}

async fn read_mail<C: ChainView>(State(api): State<Arc<Api<C>>>, Query(q): Query<MailQuery>) -> Json<Value> {
    // Reading a mailbox is the sign that an offer's maker is there
    api.relay.polled(q.to, now());
    let mail: Vec<Value> = api.relay.mail(q.to, q.since.unwrap_or(0)).into_iter().map(|(at, sealed)| json!({ "at": at, "sealed": sealed })).collect();
    Json(json!({ "to": q.to, "mail": mail }))
}

impl From<crate::utxo::UtxoError> for Failure {
    fn from(e: crate::utxo::UtxoError) -> Self {
        let status = match e {
            crate::utxo::UtxoError::NotFound => StatusCode::NOT_FOUND,
            crate::utxo::UtxoError::MakerLimit | crate::utxo::UtxoError::Full => StatusCode::TOO_MANY_REQUESTS,
            _ => StatusCode::BAD_REQUEST,
        };
        Failure(status, e.to_string())
    }
}

async fn utxo_listings<C: ChainView>(State(api): State<Arc<Api<C>>>) -> Json<Value> {
    Json(json!({ "listings": api.relay.utxo_listings(now()) }))
}

async fn utxo_listing<C: ChainView>(State(api): State<Arc<Api<C>>>, Path(id): Path<B256>) -> Result<Json<crate::utxo::SignedUtxoListing>, Failure> {
    api.relay.utxo_listing(id).map(Json).ok_or(Failure(StatusCode::NOT_FOUND, "no such offer".into()))
}

async fn post_utxo<C: ChainView>(
    State(api): State<Arc<Api<C>>>,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    Json(signed): Json<crate::utxo::SignedUtxoListing>,
) -> Result<Json<Value>, Failure> {
    let now = now();
    if !api.allow_write(&headers, peer, now) {
        return Err(limited());
    }
    let id = signed.listing.get("id").cloned();
    let new = api.relay.post_utxo(signed, now)?;
    Ok(Json(json!({ "id": id, "new": new })))
}

async fn cancel_utxo<C: ChainView>(
    State(api): State<Arc<Api<C>>>,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    Json(signed): Json<crate::utxo::SignedUtxoCancel>,
) -> Result<Json<Value>, Failure> {
    let now = now();
    if !api.allow_write(&headers, peer, now) {
        return Err(limited());
    }
    api.relay.cancel_utxo(&signed, now)?;
    Ok(Json(json!({ "id": signed.cancel.get("id"), "cancelled": true })))
}

async fn direct_listings<C: ChainView>(State(api): State<Arc<Api<C>>>, Query(q): Query<PairQuery>) -> Json<Value> {
    Json(board_json(api.relay.direct_board(q.pair.as_deref(), flag(&q.stale), now()), api.relay.stale_secs()))
}

async fn direct_listing<C: ChainView>(State(api): State<Arc<Api<C>>>, Path(id): Path<B256>) -> Result<Json<monzero_dex_evm::direct_listing::SignedDirectListing>, Failure> {
    api.relay.direct_listing(id).map(Json).ok_or(Failure(StatusCode::NOT_FOUND, "no such offer".into()))
}

async fn post_direct<C: ChainView>(
    State(api): State<Arc<Api<C>>>,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    Json(signed): Json<monzero_dex_evm::direct_listing::SignedDirectListing>,
) -> Result<Json<Value>, Failure> {
    let now = now();
    if !api.allow_write(&headers, peer, now) {
        return Err(limited());
    }
    let id = signed.listing.id;
    let new = api.relay.post_direct(signed, now).await?;
    Ok(Json(json!({ "id": id, "new": new })))
}

async fn cancel_direct<C: ChainView>(
    State(api): State<Arc<Api<C>>>,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    Json(signed): Json<SignedCancel>,
) -> Result<Json<Value>, Failure> {
    let now = now();
    if !api.allow_write(&headers, peer, now) {
        return Err(limited());
    }
    api.relay.cancel_direct(&signed, now)?;
    Ok(Json(json!({ "id": signed.cancel.id, "cancelled": true })))
}

#[cfg(test)]
mod tests {
    use super::*;
    use alloy::primitives::Address;
    use std::collections::BTreeMap;

    /// What an app or relay from before v1.3.13 does with the answer: it takes `listings` and
    /// reads each entry as a signed offer, refusing unknown fields inside it
    #[derive(Deserialize)]
    struct OldListings {
        listings: Vec<Value>,
    }

    #[test]
    fn the_new_fields_sit_beside_the_offers_where_older_apps_skip_them() {
        #[derive(serde::Serialize, Deserialize, PartialEq, Debug, Clone)]
        #[serde(deny_unknown_fields)]
        struct Offer {
            id: B256,
        }
        let (one, two) = (Offer { id: B256::repeat_byte(1) }, Offer { id: B256::repeat_byte(2) });
        let board = crate::Board {
            listings: vec![one.clone(), two.clone()],
            stale: vec![two.id],
            last_seen: BTreeMap::from([(one.id, 100), (two.id, 5)]),
            fills: BTreeMap::from([(Address::repeat_byte(7), 3)]),
        };
        let v = board_json(board, 1800);
        let old: OldListings = serde_json::from_value(v.clone()).unwrap();
        let read: Vec<Offer> = old.listings.into_iter().map(|o| serde_json::from_value(o).unwrap()).collect();
        assert_eq!(read, [one, two], "the offers are exactly what their makers signed");
        assert_eq!(v["stale"], json!([B256::repeat_byte(2)]));
        assert_eq!(v["lastSeen"][B256::repeat_byte(1).to_string()], 100);
        assert_eq!(v["staleAfterSecs"], 1800);
        assert_eq!(v["makerFills"][Address::repeat_byte(7).to_string().to_lowercase()], 3);
    }
}
