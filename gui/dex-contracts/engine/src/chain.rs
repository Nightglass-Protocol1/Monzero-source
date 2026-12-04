//! [`EvmChain`] over a JSON-RPC node with alloy.

use crate::driver::{DriverError, EvmCall, EvmChain};
use crate::{revealed_secret, AgreedTerms, Chain, ObservedLock, Revealed, Stage, Swap, XmzSwap};
use alloy::consensus::{SignableTransaction, Transaction, TxEnvelope};
use alloy::eips::{BlockId, BlockNumberOrTag, Decodable2718, Encodable2718};
use alloy::network::{EthereumWallet, TransactionBuilder};
use alloy::primitives::{Address, Bytes, B256, U256};
use alloy::providers::{DynProvider, Provider, ProviderBuilder};
use alloy::rpc::types::{Filter, Log, TransactionRequest};
use alloy::signers::local::PrivateKeySigner;
use alloy::sol_types::{SolCall, SolEvent, SolValue};

/// Blocks per log query by default: public endpoints refuse or cap wide ranges. Set a
/// smaller chunk for endpoints with lower caps (`with_log_chunk`).
const LOG_CHUNK: u64 = 2_000;

/// One log search: the next block to query and the logs found so far.
#[derive(Default)]
struct Scan {
    next: u64,
    logs: Vec<Log>,
}

static LOCAL_USDT_TOKEN: std::sync::OnceLock<Address> = std::sync::OnceLock::new();

/// A test USDT token on a local EVM test chain (31337) only, given with the request
pub fn set_local_usdt_token(token: Address) {
    let _ = LOCAL_USDT_TOKEN.set(token);
}

/// The pinned USDT (BEP-20) of an EVM chain: Binance-Peg BSC-USD on BNB Smart Chain (18 decimals).
/// None where USDT is not traded (Ethereum: ERC-20 fees are too high).
pub fn usdt_token(chain: Chain) -> Option<Address> {
    match chain {
        Chain::BscMainnet => Some(Address::from(alloy::primitives::address!("55d398326f99059fF775485246999027B3197955"))),
        Chain::Local => LOCAL_USDT_TOKEN.get().copied(),
        _ => None,
    }
}

pub struct AlloyChain {
    chain: Chain,
    contract: Address,
    /// Logs are searched from this block (the block before the trade was agreed)
    from_block: u64,
    reader: DynProvider,
    wallet: EthereumWallet,
    from: Address,
    log_chunk: u64,
    /// Searches by key, so each tick queries only blocks it has not seen
    scans: std::sync::Mutex<std::collections::HashMap<B256, Scan>>,
    /// Our key, for signing a relayed claim's permission
    signer: PrivateKeySigner,
    /// Relays that may claim for us in a token (USDT) trade, paid in the token; none: we pay gas
    sponsors: Vec<String>,
}

fn chain_err(e: impl std::fmt::Display) -> DriverError {
    DriverError::Chain(e.to_string())
}

/// An RPC client that retries what public endpoints fail now and then: rate limits and HTTP
/// 5xx ("temporary internal error"), up to 5 times with backoff. Answers from the node itself
/// (a call that would revert, a known transaction) are not retried.
fn retrying_client(url: alloy::transports::http::reqwest::Url) -> alloy::rpc::client::RpcClient {
    use alloy::transports::layers::{RateLimitRetryPolicy, RetryBackoffLayer};
    let policy = RateLimitRetryPolicy::default()
        .or(|e: &alloy::transports::TransportError| e.as_transport_err().and_then(|t| t.as_http_error()).is_some_and(|h| h.status >= 500 || h.status == 429));
    let transport = alloy::transports::http::Http::with_client(http_client(), url);
    alloy::rpc::client::ClientBuilder::default().layer(RetryBackoffLayer::new_with_policy(5, 400, 10_000, policy)).transport(transport, false)
}

/// The HTTP client for a chain node.
///
/// On Android the helper is a stand-alone program: the system's certificate checker is reachable
/// only from an app's Java side, and the default client stops ("rustls-platform-verifier to be
/// initialized"). There, servers are checked against the built-in Mozilla root certificates, as
/// the relay client does on every system. Every client of alloy's reqwest (EVM, Solana, the XMZ
/// wallet) is made here, never with `reqwest::Client::new()` or `::builder()`.
pub(crate) fn http_client() -> alloy::transports::http::reqwest::Client {
    http_client_builder().build().expect("TLS client")
}

/// `http_client`, for callers that add settings (a timeout)
pub(crate) fn http_client_builder() -> alloy::transports::http::reqwest::ClientBuilder {
    #[cfg(target_os = "android")]
    {
        let roots = rustls::RootCertStore { roots: webpki_roots::TLS_SERVER_ROOTS.to_vec() };
        let tls = rustls::ClientConfig::builder_with_provider(std::sync::Arc::new(rustls::crypto::aws_lc_rs::default_provider()))
            .with_safe_default_protocol_versions()
            .expect("TLS protocol versions")
            .with_root_certificates(roots)
            .with_no_client_auth();
        alloy::transports::http::reqwest::Client::builder().tls_backend_preconfigured(tls)
    }
    #[cfg(not(target_os = "android"))]
    {
        alloy::transports::http::reqwest::Client::builder()
    }
}

impl AlloyChain {
    pub fn new(url: &str, chain: Chain, contract: Address, from_block: u64, key: PrivateKeySigner) -> Result<Self, DriverError> {
        let url: alloy::transports::http::reqwest::Url = url.parse().map_err(chain_err)?;
        let from = key.address();
        let signer = key.clone();
        Ok(AlloyChain {
            chain,
            contract,
            from_block,
            reader: ProviderBuilder::new().connect_client(retrying_client(url)).erased(),
            wallet: EthereumWallet::from(key),
            from,
            log_chunk: LOG_CHUNK,
            scans: Default::default(),
            signer,
            sponsors: vec![],
        })
    }

    /// Relays that may claim for us in a token (USDT) trade, paid out of the tokens
    pub fn with_sponsors(mut self, relays: Vec<String>) -> Self {
        self.sponsors = relays;
        self
    }

    pub fn with_log_chunk(mut self, blocks: u64) -> Self {
        self.log_chunk = blocks.max(1);
        self
    }

    /// All logs of `filter` from the trade's start block up to `to`, under `key`: only blocks
    /// not queried before are fetched, in chunks the endpoint accepts.
    async fn logs(&self, key: B256, filter: &Filter, to: u64) -> Result<Vec<Log>, DriverError> {
        let mut start = self.scans.lock().unwrap().get(&key).map_or(self.from_block, |s| s.next);
        while start <= to {
            let end = to.min(start + self.log_chunk - 1);
            let found = self.reader.get_logs(&filter.clone().from_block(start).to_block(end)).await.map_err(chain_err)?;
            let mut scans = self.scans.lock().unwrap();
            let scan = scans.entry(key).or_insert_with(|| Scan { next: self.from_block, logs: vec![] });
            if scan.next == start {
                scan.logs.extend(found);
                scan.next = end + 1;
            }
            start = scan.next;
        }
        Ok(self.scans.lock().unwrap().get(&key).map(|s| s.logs.clone()).unwrap_or_default())
    }

    /// Check before trading that this endpoint answers log queries for the contract: some
    /// public endpoints (BNB Chain's own testnet seeds among them) refuse them, and a trader
    /// that cannot read logs cannot see the other side's lock or secret.
    pub async fn check_logs(&self) -> Result<(), DriverError> {
        // History, not only the newest blocks: some endpoints serve only recent logs, and a
        // trade reads back to the block where it started
        let to = self.reader.get_block_number().await.map_err(chain_err)?.saturating_sub(1_000);
        let filter = Filter::new().address(self.contract);
        self.reader
            .get_logs(&filter.from_block(to.saturating_sub(self.log_chunk - 1)).to_block(to))
            .await
            .map(|_| ())
            .map_err(|e| chain_err(format!("endpoint does not serve contract logs: {e}")))
    }

    /// The endpoint's chain, refused unless it is the chain this trade agreed on: everything
    /// signed here carries this id, so a misconfigured endpoint must not choose the network.
    pub async fn check_network(&self) -> Result<u64, DriverError> {
        let id = self.reader.get_chain_id().await.map_err(chain_err)?;
        if id != self.chain.id() {
            return Err(chain_err(format!("endpoint is on chain {id}, this trade is on chain {}", self.chain.id())));
        }
        Ok(id)
    }

    /// Refuse an account with code on chain. The contract pays out with a plain transfer, so an
    /// account that rejects it (a contract, or an EIP-7702 delegated wallet) could not collect a
    /// claim or a refund and its coins would stay locked. Check both sides before agreeing.
    pub async fn check_plain_accounts(&self, accounts: &[Address]) -> Result<(), DriverError> {
        for account in accounts {
            if !self.reader.get_code_at(*account).await.map_err(chain_err)?.is_empty() {
                return Err(chain_err(format!("account {account} has code on chain, so it may not be able to receive the payout: use a plain account")));
            }
        }
        Ok(())
    }

    /// The newest block with enough confirmations.
    async fn confirmed_block(&self) -> Result<u64, DriverError> {
        let head = self.reader.get_block_number().await.map_err(chain_err)?;
        Ok((head + 1).saturating_sub(self.chain.confirmations()))
    }

    async fn block_timestamp(&self, number: u64) -> Result<u64, DriverError> {
        let block = self
            .reader
            .get_block_by_number(BlockNumberOrTag::Number(number))
            .await
            .map_err(chain_err)?
            .ok_or_else(|| chain_err(format!("block {number} not found")))?;
        Ok(block.header.timestamp)
    }
}

/// The most gas a payout may spend on the receiving account's own code.
const PAYOUT_GAS_LIMIT: u64 = 150_000;
/// A receiver with no code is an ordinary account; sending to one that was never used costs more
/// where the network charges for creating accounts (Sepolia since its late-2026 upgrade: about
/// 207,000 gas instead of 21,000). That cost is the network's, not the receiver's code, so a
/// higher ceiling applies to code-less receivers.
const PAYOUT_NEW_ACCOUNT_GAS_LIMIT: u64 = 500_000;

impl AlloyChain {
    /// After a trade: send everything our account holds, less the fee of this transfer, to
    /// `to` (the user's own wallet, e.g. MetaMask). Returns the transaction and the amount, or
    /// None when a payout is still pending or nothing is left to send. Repeating it is safe.
    /// Sends the account's balance to `to`, less the fee and less `keep` (left for later fees)
    /// Units of `token` (USDT) an account holds
    pub async fn token_balance(&self, token: Address, who: Address) -> Result<U256, DriverError> {
        crate::IErc20::new(token, self.reader.clone()).balanceOf(who).call().await.map_err(chain_err)
    }

    /// Send all of `token` the account holds to `to` (before its coin, which pays for this too)
    pub async fn pay_out_token(&self, token: Address, to: Address) -> Result<Option<B256>, DriverError> {
        let units = self.token_balance(token, self.from).await?;
        self.send_token(token, to, units).await
    }

    /// Send `units` of `token` to `to` (no more, whatever else the account holds). None when there
    /// is nothing to send or a payment of ours is still pending.
    pub async fn send_token(&self, token: Address, to: Address, units: U256) -> Result<Option<B256>, DriverError> {
        if units.is_zero() {
            return Ok(None);
        }
        let latest = self.reader.get_transaction_count(self.from).block_id(BlockId::latest()).await.map_err(chain_err)?;
        let pending = self.reader.get_transaction_count(self.from).pending().await.map_err(chain_err)?;
        if pending > latest {
            return Ok(None); // a payment is still pending; tried again on the next call
        }
        let input = crate::IErc20::transferCall { to, amount: units }.abi_encode();
        let probe = TransactionRequest::default().with_from(self.from).with_to(token).with_input(input.clone());
        let gas = self.reader.estimate_gas(probe).await.map_err(chain_err)?;
        let fees = self.reader.estimate_eip1559_fees().await.map_err(chain_err)?;
        let tx = TransactionRequest::default()
            .with_from(self.from)
            .with_to(token)
            .with_input(input)
            .with_nonce(latest)
            .with_chain_id(self.check_network().await?)
            .with_gas_limit(gas + gas / 5)
            .with_max_fee_per_gas(fees.max_fee_per_gas)
            .with_max_priority_fee_per_gas(fees.max_priority_fee_per_gas.min(fees.max_fee_per_gas));
        let envelope = tx.build(&self.wallet).await.map_err(chain_err)?;
        self.broadcast(&Bytes::from(envelope.encoded_2718())).await?;
        Ok(Some(*envelope.tx_hash()))
    }

    /// Everything the account holds to `to`: its USDT first (where USDT is traded), then, once that
    /// payment is mined, its coin less the fee and `keep`
    pub async fn pay_out_all(&self, to: Address, keep: U256) -> Result<Option<(B256, U256)>, DriverError> {
        if let Some(token) = usdt_token(self.chain) {
            if let Some(tx) = self.pay_out_token(token, to).await? {
                for _ in 0..40 {
                    if self.reader.get_transaction_receipt(tx).await.map_err(chain_err)?.is_some() {
                        break;
                    }
                    tokio::time::sleep(std::time::Duration::from_millis(1500)).await;
                }
            }
        }
        self.pay_out(to, keep).await
    }

    pub async fn pay_out(&self, to: Address, keep: U256) -> Result<Option<(B256, U256)>, DriverError> {
        let latest = self.reader.get_transaction_count(self.from).block_id(BlockId::latest()).await.map_err(chain_err)?;
        let pending = self.reader.get_transaction_count(self.from).pending().await.map_err(chain_err)?;
        if pending > latest {
            return Ok(None);
        }
        let balance = self.reader.get_balance(self.from).await.map_err(chain_err)?;
        let fees = self.reader.estimate_eip1559_fees().await.map_err(chain_err)?;
        // A plain account takes 21,000 gas. A smart or delegated account (EIP-7702, which MetaMask
        // turns on for its smart accounts) runs code when it is paid and needs more, so a fixed
        // 21,000 would fail there. Ask the node what this receiver needs and keep a margin; an
        // absurd answer is refused rather than paid for.
        let probe = TransactionRequest::default().with_from(self.from).with_to(to).with_value(U256::from(1u8));
        let needed = self.reader.estimate_gas(probe).await.map_err(chain_err)?;
        let gas: u64 = if needed <= 21_000 { 21_000 } else { needed + needed / 5 };
        let plain = self.reader.get_code_at(to).await.map_err(chain_err)?.is_empty();
        if gas > if plain { PAYOUT_NEW_ACCOUNT_GAS_LIMIT } else { PAYOUT_GAS_LIMIT } {
            return Err(DriverError::Chain(format!("the payout address needs {needed} gas to receive a payment; send to a plain account instead")));
        }
        // Pay the full max fee up front so the amount plus fee never exceeds the balance
        let fee = U256::from(gas) * U256::from(fees.max_fee_per_gas);
        if balance <= fee + keep {
            return Ok(None);
        }
        let amount = balance - fee - keep;
        let tx = TransactionRequest::default()
            .with_from(self.from)
            .with_to(to)
            .with_value(amount)
            .with_nonce(latest)
            .with_chain_id(self.check_network().await?)
            .with_gas_limit(gas)
            .with_max_fee_per_gas(fees.max_fee_per_gas)
            .with_max_priority_fee_per_gas(fees.max_priority_fee_per_gas.min(fees.max_fee_per_gas));
        let envelope = tx.build(&self.wallet).await.map_err(chain_err)?;
        let raw = Bytes::from(envelope.encoded_2718());
        self.broadcast(&raw).await?;
        Ok(Some((*envelope.tx_hash(), amount)))
    }
}

impl EvmChain for AlloyChain {
    fn relayed_claim(&self) -> bool {
        !self.sponsors.is_empty()
    }

    /// Our claim through a relay (the contract's claimRelayer): we sign (swap, fee, relayer); the
    /// relay sends it and the contract pays it `fee` of the tokens, us the rest
    async fn relay_claim(&self, swap: &Swap, secret: B256) -> Result<bool, DriverError> {
        if swap.asset == Address::ZERO {
            return Ok(false);
        }
        let chain_id = self.check_network().await?;
        let id = crate::swap_id(swap);
        for relay in &self.sponsors {
            let Some(info) = crate::sponsor::info(relay).await else { continue };
            let (Some(relayer), Some(fee)) = (info.evm, info.bsc_claim_fee.as_deref().and_then(|f| f.parse::<U256>().ok())) else { continue };
            if fee > crate::sponsor::max_evm_claim_fee() || fee >= swap.value {
                continue;
            }
            let digest = crate::relay_digest(chain_id, self.contract, id, fee, relayer);
            let signature = alloy::signers::SignerSync::sign_hash_sync(&self.signer, &digest).map_err(chain_err)?;
            let request = crate::sponsor::EvmClaimRequest {
                chain_id,
                swap: swap.abi_encode().into(),
                secret,
                fee,
                signature: signature.as_bytes().to_vec().into(),
            };
            if crate::sponsor::post(relay, crate::sponsor::EVM_CLAIM_PATH, &request).await.is_ok() {
                return Ok(true);
            }
        }
        Ok(false)
    }

    async fn allowance(&self, token: Address) -> Result<U256, DriverError> {
        crate::IErc20::new(token, self.reader.clone()).allowance(self.from, self.contract).call().await.map_err(chain_err)
    }

    async fn now(&self) -> Result<u64, DriverError> {
        let head = self.reader.get_block_number().await.map_err(chain_err)?;
        self.block_timestamp(head).await
    }

    async fn find_lock(&self, terms: &AgreedTerms) -> Result<Option<ObservedLock>, DriverError> {
        let confirmed = self.confirmed_block().await?;
        if confirmed < self.from_block {
            return Ok(None);
        }
        let filter = Filter::new()
            .address(self.contract)
            .event_signature(XmzSwap::New::SIGNATURE_HASH)
            .topic2(terms.owner.into_word())
            .topic3(terms.claimer.into_word());
        let key = alloy::primitives::keccak256((terms.owner, terms.claimer, terms.claim_commitment, terms.refund_commitment).abi_encode());
        let logs = self.logs(key, &filter, confirmed).await?;
        // Our swap is the one with our commitments (fresh for every trade)
        let Some(log) = logs.iter().filter_map(|l| l.log_decode::<XmzSwap::New>().ok()).find(|l| {
            l.inner.data.claimCommitment == terms.claim_commitment && l.inner.data.refundCommitment == terms.refund_commitment
        }) else {
            return Ok(None);
        };
        let number = log.block_number.ok_or_else(|| chain_err("lock log without a block number"))?;
        let stage = self.stage(log.inner.data.swapId).await? as u8;
        Ok(Some(ObservedLock {
            chain_id: self.reader.get_chain_id().await.map_err(chain_err)?,
            block_timestamp: self.block_timestamp(number).await?,
            log,
            stage,
        }))
    }

    async fn stage(&self, id: B256) -> Result<Stage, DriverError> {
        let block = BlockId::number(self.confirmed_block().await?);
        let raw = XmzSwap::new(self.contract, &self.reader).swaps(id).block(block).call().await.map_err(chain_err)?;
        Ok(Stage::try_from(raw)?)
    }

    async fn revealed(&self, swap: &Swap) -> Result<Option<Revealed>, DriverError> {
        let filter = Filter::new()
            .address(self.contract)
            .event_signature(vec![XmzSwap::Claimed::SIGNATURE_HASH, XmzSwap::Refunded::SIGNATURE_HASH])
            .topic1(crate::swap_id(swap));
        let head = self.reader.get_block_number().await.map_err(chain_err)?;
        let to = head.saturating_sub(self.chain.search_lag());
        if to < self.from_block {
            return Ok(None);
        }
        let logs = self.logs(crate::swap_id(swap), &filter, to).await?;
        Ok(revealed_secret(&logs, self.contract, swap))
    }

    async fn sign(&self, call: &EvmCall) -> Result<Bytes, DriverError> {
        let chain_id = self.check_network().await?;
        let (to, input, value) = match call {
            EvmCall::GasAdvance { to, amount } => (*to, Vec::new(), *amount),
            EvmCall::Approve { token, amount } => (*token, crate::IErc20::approveCall { spender: self.contract, amount: *amount }.abi_encode(), U256::ZERO),
            EvmCall::NewSwap { terms, nonce } => (
                self.contract,
                XmzSwap::newSwapCall {
                    claimer: terms.claimer,
                    claimCommitment: terms.claim_commitment,
                    refundCommitment: terms.refund_commitment,
                    duration1: U256::from(terms.duration1),
                    duration2: U256::from(terms.duration2),
                    asset: terms.asset,
                    value: terms.value,
                    nonce: *nonce,
                }
                .abi_encode(),
                if terms.asset == Address::ZERO { terms.value } else { U256::ZERO },
            ),
            EvmCall::SetReady(swap) => (self.contract, XmzSwap::setReadyCall { swap: swap.clone() }.abi_encode(), U256::ZERO),
            EvmCall::Claim(swap, secret) => (self.contract, XmzSwap::claimCall { swap: swap.clone(), secret: *secret }.abi_encode(), U256::ZERO),
            EvmCall::Refund(swap, secret) => (self.contract, XmzSwap::refundCall { swap: swap.clone(), secret: *secret }.abi_encode(), U256::ZERO),
        };
        let tx = TransactionRequest::default().with_from(self.from).with_to(to).with_input(input).with_value(value);
        // Gas estimation executes the call: a call that would revert fails here, before
        // anything is signed or published.
        let gas = self.reader.estimate_gas(tx.clone()).await.map_err(chain_err)?;
        let fees = self.reader.estimate_eip1559_fees().await.map_err(chain_err)?;
        let tx = tx
            .with_nonce(self.reader.get_transaction_count(self.from).pending().await.map_err(chain_err)?)
            .with_chain_id(chain_id)
            .with_gas_limit(gas + gas / 5)
            .with_max_fee_per_gas(fees.max_fee_per_gas)
            .with_max_priority_fee_per_gas(fees.max_priority_fee_per_gas);
        let envelope = tx.build(&self.wallet).await.map_err(chain_err)?;
        Ok(Bytes::from(envelope.encoded_2718()))
    }

    async fn head(&self) -> Result<u64, DriverError> {
        self.reader.get_block_number().await.map_err(chain_err)
    }

    async fn balance_of(&self, who: Address) -> Result<U256, DriverError> {
        self.reader.get_balance(who).await.map_err(chain_err)
    }

    async fn token_held(&self, token: Address) -> Result<U256, DriverError> {
        self.token_balance(token, self.from).await
    }

    async fn funds(&self) -> Result<crate::driver::Funds, DriverError> {
        let balance = self.reader.get_balance(self.from).await.map_err(chain_err)?;
        let fees = self.reader.estimate_eip1559_fees().await.map_err(chain_err)?;
        Ok(crate::driver::Funds { balance, fee_per_gas: U256::from(fees.max_fee_per_gas) })
    }

    async fn replacement(&self, raw: &Bytes) -> Result<Option<Bytes>, DriverError> {
        let envelope = TxEnvelope::decode_2718(&mut raw.as_ref()).map_err(chain_err)?;
        let TxEnvelope::Eip1559(signed) = &envelope else {
            return Err(chain_err("kept transaction is not EIP-1559"));
        };
        if signed.signature().recover_address_from_prehash(&signed.tx().signature_hash()).map_err(chain_err)? != self.from {
            return Err(chain_err("kept transaction is not ours"));
        }
        let tx = signed.tx();
        self.check_network().await?;
        // Mined (this or another version): the account's nonce has moved past it
        let used = self.reader.get_transaction_count(self.from).block_id(BlockId::latest()).await.map_err(chain_err)?;
        if used > tx.nonce {
            return Ok(None);
        }
        // Nodes accept a replacement only with at least 10% more on both fees
        let bump = |old: u128| old + old / 8 + 1;
        let (min_fee, min_tip) = (bump(tx.max_fee_per_gas), bump(tx.max_priority_fee_per_gas));
        let now = self.reader.estimate_eip1559_fees().await.map_err(chain_err)?;
        let max_fee = min_fee.max(now.max_fee_per_gas).min(self.chain.max_fee_cap());
        let tip = min_tip.max(now.max_priority_fee_per_gas).min(max_fee);
        if max_fee < min_fee || tip < min_tip {
            return Ok(None);
        }
        let to = tx.to().ok_or_else(|| chain_err("kept transaction has no recipient"))?;
        // Same call, nonce and gas limit: no new estimation, the call was checked when first signed
        let request = TransactionRequest::default()
            .with_from(self.from)
            .with_to(to)
            .with_input(tx.input().clone())
            .with_value(tx.value())
            .with_nonce(tx.nonce)
            .with_chain_id(tx.chain_id)
            .with_gas_limit(tx.gas_limit)
            .with_max_fee_per_gas(max_fee)
            .with_max_priority_fee_per_gas(tip);
        let envelope = request.build(&self.wallet).await.map_err(chain_err)?;
        Ok(Some(Bytes::from(envelope.encoded_2718())))
    }

    async fn superseded(&self, versions: &[crate::driver::Signed]) -> Result<bool, DriverError> {
        let Some(last) = versions.last() else {
            return Ok(false);
        };
        let envelope = TxEnvelope::decode_2718(&mut last.raw.as_ref()).map_err(chain_err)?;
        let nonce = envelope.nonce();
        let used = self.reader.get_transaction_count(self.from).block_id(BlockId::latest()).await.map_err(chain_err)?;
        if used <= nonce {
            return Ok(false);
        }
        // Every version (fee bumps share a nonce; an earlier re-signed one has its own): if any
        // was mined, the call went through
        for v in versions {
            let e = TxEnvelope::decode_2718(&mut v.raw.as_ref()).map_err(chain_err)?;
            if self.reader.get_transaction_receipt(*e.tx_hash()).await.map_err(chain_err)?.is_some() {
                return Ok(false);
            }
        }
        Ok(true)
    }

    async fn broadcast(&self, raw: &Bytes) -> Result<(), DriverError> {
        match self.reader.send_raw_transaction(raw).await {
            Ok(_) => Ok(()),
            Err(e) => {
                let text = e.to_string().to_lowercase();
                // Rebroadcasting a transaction that is already pending or mined is fine
                if text.contains("already known") || text.contains("nonce too low") || text.contains("known transaction") {
                    Ok(())
                } else {
                    Err(chain_err(e))
                }
            }
        }
    }
}
