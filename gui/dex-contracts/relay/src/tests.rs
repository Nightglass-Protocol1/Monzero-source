use super::*;
use alloy::signers::local::PrivateKeySigner;
use monzero_dex_evm::listing::{Cancel, Listing, Side, CANCEL_SCHEMA, LISTING_SCHEMA};
use monzero_dex_evm::xmz::XmzNetwork;

const NOW: u64 = 1_800_000_000;
const ETH: u64 = 1_000_000_000_000_000_000;

#[derive(Default)]
struct Mock {
    balances: Mutex<HashMap<Address, U256>>,
    claims: Mutex<HashMap<TxId, ClaimLookup>>,
    sol: bool,
    sol_balances: Mutex<HashMap<B256, U256>>,
    /// How often a balance was read from the chain
    reads: Mutex<usize>,
}

impl ChainView for Mock {
    async fn balance(&self, a: Address) -> Result<U256, String> {
        *self.reads.lock().unwrap() += 1;
        Ok(self.balances.lock().unwrap().get(&a).copied().unwrap_or_default())
    }
    async fn claim(&self, tx: &TxId) -> Result<ClaimLookup, String> {
        Ok(self.claims.lock().unwrap().get(tx).cloned().unwrap_or(ClaimLookup::Pending))
    }
    fn solana(&self) -> bool {
        self.sol
    }
    async fn sol_balance(&self, a: B256) -> Result<U256, String> {
        Ok(self.sol_balances.lock().unwrap().get(&a).copied().unwrap_or_default())
    }
}

fn contract() -> Address {
    Address::repeat_byte(0xc0)
}

fn relay() -> Relay<Mock> {
    let mut rules = Rules::default();
    rules.contracts.insert(1, contract());
    rules.max_value.insert(1, U256::from(ETH / 10));
    Relay::new(rules, BTreeMap::from([(1, Mock::default())]))
}

fn fund(r: &Relay<Mock>, a: Address, wei: u64) {
    r.chains[&1].balances.lock().unwrap().insert(a, U256::from(wei));
}

fn offer(maker: &PrivateKeySigner, id: u8, side: Side, value: u64, xmz_coins: u64) -> SignedListing {
    Listing {
        schema: LISTING_SCHEMA.into(),
        id: B256::repeat_byte(id),
        pair: "ETH/XMZ".into(),
        chain_id: 1,
        contract: contract(),
        side,
        value: U256::from(value),
        xmz: xmz_coins * 100_000_000_000,
        maker: maker.address(),
        mailbox: B256::repeat_byte(0x5a),
        xmz_network: XmzNetwork::Mainnet,
        created_at: NOW,
        expires_at: NOW + 3600,
        min_xmz: None,
    }
    .sign(maker)
}

/// As `offer`, partly takeable from `min_coins` XMZ
fn partial_offer(maker: &PrivateKeySigner, id: u8, side: Side, value: u64, xmz_coins: u64, min_coins: u64) -> SignedListing {
    let mut l = offer(maker, id, side, value, xmz_coins).listing;
    l.schema = monzero_dex_evm::listing::PARTIAL_SCHEMA.into();
    l.min_xmz = Some(min_coins * 100_000_000_000);
    l.sign(maker)
}

fn swap_for(l: &Listing, taker: Address) -> Swap {
    let (owner, claimer) = match l.side {
        Side::SellXmz => (taker, l.maker),
        Side::BuyXmz => (l.maker, taker),
    };
    Swap {
        owner,
        claimer,
        claimCommitment: Address::repeat_byte(1),
        refundCommitment: Address::repeat_byte(2),
        timeout1: U256::from(NOW + 7200),
        timeout2: U256::from(NOW + 14400),
        asset: Address::ZERO,
        value: l.value,
        nonce: l.swap_nonce(),
    }
}

#[tokio::test]
async fn offers_are_listed_cheapest_first_and_cancelled_only_by_their_maker() {
    let r = relay();
    let (a, b) = (PrivateKeySigner::random(), PrivateKeySigner::random());
    fund(&r, a.address(), 1);
    fund(&r, b.address(), ETH);
    // a sells 10,000 XMZ for 0.01 ETH; b buys 5,000 XMZ for 0.004 ETH (cheaper per XMZ)
    assert_eq!(r.post(offer(&a, 1, Side::SellXmz, ETH / 100, 10_000), NOW).await, Ok(true));
    assert_eq!(r.post(offer(&b, 2, Side::BuyXmz, ETH / 250, 5_000), NOW).await, Ok(true));
    assert_eq!(r.post(offer(&a, 1, Side::SellXmz, ETH / 100, 10_000), NOW).await, Ok(false), "the same offer again");
    let ids: Vec<_> = r.listings(Some("ETH/XMZ"), true, NOW).iter().map(|o| o.listing.id).collect();
    assert_eq!(ids, [B256::repeat_byte(2), B256::repeat_byte(1)]);
    assert!(r.listings(Some("BNB/XMZ"), true, NOW).is_empty());
    assert!(r.listings(None, true, NOW + 3600).is_empty(), "expired offers are not shown");

    let by_b = Cancel { schema: CANCEL_SCHEMA.into(), id: B256::repeat_byte(1), maker: b.address(), at: NOW }.sign(&b);
    assert_eq!(r.cancel(&by_b, NOW), Err(RelayError::NotFound));
    let by_a = Cancel { schema: CANCEL_SCHEMA.into(), id: B256::repeat_byte(1), maker: a.address(), at: NOW }.sign(&a);
    assert_eq!(r.cancel(&by_a, NOW), Ok(()));
    assert_eq!(r.listings(None, true, NOW).len(), 1);
    assert_eq!(r.post(offer(&a, 1, Side::SellXmz, ETH / 100, 10_000), NOW).await, Err(RelayError::Closed), "a cancelled offer cannot come back");
}

#[tokio::test]
async fn offers_must_be_backed_signed_and_within_limits() {
    let r = relay();
    let a = PrivateKeySigner::random();
    assert_eq!(r.post(offer(&a, 1, Side::SellXmz, ETH / 100, 10_000), NOW).await, Err(RelayError::Unfunded), "no gas");
    fund(&r, a.address(), ETH / 200);
    assert_eq!(r.post(offer(&a, 2, Side::BuyXmz, ETH / 100, 10_000), NOW).await, Err(RelayError::Unfunded), "cannot pay");
    assert!(matches!(r.post(offer(&a, 3, Side::SellXmz, ETH, 10_000), NOW).await, Err(RelayError::Listing(_))), "above the cap");
    let mut forged = offer(&a, 4, Side::SellXmz, ETH / 100, 10_000);
    forged.listing.xmz += 1;
    assert!(matches!(r.post(forged, NOW).await, Err(RelayError::Listing(_))));
    for i in 0..MAX_PER_MAKER as u8 {
        assert_eq!(r.post(offer(&a, 10 + i, Side::SellXmz, ETH / 100, 10_000), NOW).await, Ok(true));
    }
    assert_eq!(r.post(offer(&a, 99, Side::SellXmz, ETH / 100, 10_000), NOW).await, Err(RelayError::MakerLimit));
}

#[tokio::test]
async fn a_claim_on_chain_becomes_a_print_and_fills_the_offer() {
    let r = relay();
    let (maker, taker) = (PrivateKeySigner::random(), PrivateKeySigner::random());
    fund(&r, maker.address(), 1);
    let signed = offer(&maker, 5, Side::SellXmz, 5 * ETH / 1000, 11_193);
    r.post(signed.clone(), NOW).await.unwrap();
    let tx: TxId = B256::repeat_byte(0xaa).into();

    // Not final yet: kept pending, then recorded on a later check
    assert_eq!(r.report(1, tx.clone(), NOW).await, Ok(PrintStatus::Pending));
    assert!(r.prints(None, 0).is_empty());
    let at = NOW + 5000;
    r.chains[&1].claims.lock().unwrap().insert(tx.clone(), ClaimLookup::Final { swap: swap_for(&signed.listing, taker.address()), at });
    r.recheck(NOW + 60).await;
    let prints = r.prints(Some("ETH/XMZ"), 0);
    assert_eq!(prints.len(), 1);
    assert_eq!((prints[0].at, prints[0].xmz, prints[0].listing), (at, 11_193 * 100_000_000_000, B256::repeat_byte(5)));
    assert!((prints[0].price() - 0.005 / 11_193.0).abs() < 1e-15);
    assert!(r.listings(None, true, NOW).is_empty(), "filled offers close");
    assert_eq!(r.report(1, tx.clone(), NOW).await, Ok(PrintStatus::Recorded), "reporting twice is harmless");
    assert_eq!(r.prints(None, 0).len(), 1);
    assert_eq!(r.post(signed, NOW).await, Err(RelayError::Closed));
}

#[tokio::test]
async fn claims_that_do_not_match_an_offer_are_refused() {
    let r = relay();
    let (maker, taker) = (PrivateKeySigner::random(), PrivateKeySigner::random());
    fund(&r, maker.address(), ETH);
    let signed = offer(&maker, 6, Side::BuyXmz, ETH / 100, 10_000);
    r.post(signed.clone(), NOW).await.unwrap();
    let good = swap_for(&signed.listing, taker.address());
    let cases = [
        Swap { value: good.value + U256::from(1), ..good.clone() },
        Swap { owner: taker.address(), ..good.clone() },
        Swap { asset: Address::repeat_byte(9), ..good.clone() },
        Swap { nonce: good.nonce + U256::from(1), ..good.clone() },
    ];
    for (i, swap) in cases.into_iter().enumerate() {
        let tx: TxId = B256::repeat_byte(i as u8 + 1).into();
        r.chains[&1].claims.lock().unwrap().insert(tx.clone(), ClaimLookup::Final { swap, at: NOW });
        assert_eq!(r.report(1, tx.clone(), NOW).await, Err(RelayError::UnknownListing), "case {i}");
    }
    let tx: TxId = B256::repeat_byte(0x77).into();
    r.chains[&1].claims.lock().unwrap().insert(tx.clone(), ClaimLookup::NotAClaim("reverted".into()));
    assert_eq!(r.report(1, tx.clone(), NOW).await, Err(RelayError::NotAClaim("reverted".into())));
    assert_eq!(r.report(56, tx.clone(), NOW).await, Err(RelayError::Chain(56)));
    assert!(r.prints(None, 0).is_empty());
    assert_eq!(r.listings(None, true, NOW).len(), 1, "the offer stays open");
}

#[tokio::test]
async fn trades_still_match_after_their_offer_expired() {
    let r = relay();
    let (maker, taker) = (PrivateKeySigner::random(), PrivateKeySigner::random());
    fund(&r, maker.address(), 1);
    let signed = offer(&maker, 8, Side::SellXmz, ETH / 100, 10_000);
    r.post(signed.clone(), NOW).await.unwrap();
    r.prune(NOW + 4000);
    assert!(r.listings(None, true, NOW + 4000).is_empty());
    let tx: TxId = B256::repeat_byte(0x88).into();
    r.chains[&1].claims.lock().unwrap().insert(tx.clone(), ClaimLookup::Final { swap: swap_for(&signed.listing, taker.address()), at: NOW + 5000 });
    assert_eq!(r.report(1, tx.clone(), NOW + 5000).await, Ok(PrintStatus::Recorded));
    r.prune(NOW + ARCHIVE_SECS + 4000);
    assert!(r.listing(signed.listing.id).is_none(), "forgotten after a week");
    assert_eq!(r.prints(None, 0).len(), 1, "trades are kept");
}

#[tokio::test]
async fn candles_aggregate_prints_by_interval() {
    let r = relay();
    let taker = PrivateKeySigner::random();
    let mut at = NOW - NOW % 3600;
    // Three trades in the first hour at 1, 3 and 2 (micro-ETH per XMZ), one in the next hour
    for (i, (micro, coins, offset)) in [(1u64, 1000u64, 10u64), (3, 1000, 20), (2, 2000, 30), (4, 1000, 3600)].into_iter().enumerate() {
        let maker = PrivateKeySigner::random();
        fund(&r, maker.address(), 1);
        let signed = offer(&maker, 20 + i as u8, Side::SellXmz, micro * coins * 1_000_000_000_000, coins);
        r.post(signed.clone(), NOW).await.unwrap();
        let tx: TxId = B256::repeat_byte(0x40 + i as u8).into();
        at = (NOW - NOW % 3600) + offset;
        r.chains[&1].claims.lock().unwrap().insert(tx.clone(), ClaimLookup::Final { swap: swap_for(&signed.listing, taker.address()), at });
        r.report(1, tx.clone(), NOW).await.unwrap();
    }
    let c = r.candles("ETH/XMZ", 3600, 0);
    assert_eq!(c.len(), 2);
    let micro = |x: f64| (x * 1e6 * 1000.0).round() / 1000.0;
    assert_eq!((micro(c[0].o), micro(c[0].h), micro(c[0].l), micro(c[0].c), c[0].n), (1.0, 3.0, 1.0, 2.0, 3));
    assert_eq!(c[0].v, 4000.0);
    assert_eq!((micro(c[1].o), c[1].n, c[1].t), (4.0, 1, at - at % 3600));
    assert_eq!(r.candles("ETH/XMZ", 86400, 0).iter().map(|c| c.n).sum::<u32>(), 4);
    assert!(r.candles("BNB/XMZ", 3600, 0).is_empty());
}

#[tokio::test]
async fn state_survives_a_restart() {
    let r = relay();
    let (maker, taker) = (PrivateKeySigner::random(), PrivateKeySigner::random());
    fund(&r, maker.address(), 1);
    let (open, filled) = (offer(&maker, 30, Side::SellXmz, ETH / 100, 10_000), offer(&maker, 31, Side::SellXmz, ETH / 100, 10_000));
    r.post(open.clone(), NOW).await.unwrap();
    r.post(filled.clone(), NOW).await.unwrap();
    let tx: TxId = B256::repeat_byte(0x31).into();
    r.chains[&1].claims.lock().unwrap().insert(tx.clone(), ClaimLookup::Final { swap: swap_for(&filled.listing, taker.address()), at: NOW });
    r.report(1, tx.clone(), NOW).await.unwrap();
    r.report(1, B256::repeat_byte(0x32).into(), NOW).await.unwrap();

    let json = serde_json::to_vec(&r.snapshot()).unwrap();
    let back = relay();
    back.restore(serde_json::from_slice(&json).unwrap());
    assert_eq!(back.listings(None, true, NOW), vec![open]);
    assert_eq!(back.prints(None, 0), r.prints(None, 0));
    assert_eq!(back.post(filled, NOW).await, Err(RelayError::Closed));
    // A tampered saved offer is dropped on load
    let mut snap = r.snapshot();
    snap.active[0].listing.xmz += 1;
    let tampered = relay();
    tampered.restore(snap);
    assert!(tampered.listings(None, true, NOW).is_empty());
}

#[test]
fn mail_is_kept_per_mailbox_for_two_hours() {
    let r = relay();
    let (a, b) = (B256::repeat_byte(1), B256::repeat_byte(2));
    let letter = |x: u8| Bytes::from(vec![x; 100]);
    assert_eq!(r.post_mail(a, letter(1), 1, NOW), Ok(()));
    assert_eq!(r.post_mail(a, letter(1), 2, NOW), Ok(()), "the same letter again");
    assert_eq!(r.post_mail(a, letter(2), 1, NOW + 60), Ok(()));
    assert_eq!(r.mail(a, 0).len(), 2);
    assert_eq!(r.mail(a, NOW + 30).len(), 1);
    assert!(r.mail(b, 0).is_empty());
    assert_eq!(r.post_mail(b, Bytes::from(vec![0; 10]), 1, NOW), Err(RelayError::BadMail));
    assert_eq!(r.post_mail(b, Bytes::from(vec![0; MAX_SEALED + 1]), 1, NOW), Err(RelayError::BadMail));
    assert_eq!(r.post_mail(B256::ZERO, letter(3), 1, NOW), Err(RelayError::BadMail));
    r.prune(NOW + MAIL_SECS + 1);
    assert_eq!(r.mail(a, 0).len(), 1, "the later letter is still kept");
    r.prune(NOW + 60 + MAIL_SECS);
    assert!(r.mail(a, 0).is_empty());
    let s = r.state();
    assert_eq!((s.mail_bytes, s.mail_by_sender.len()), (0, 0), "nothing left on the books");
}

/// Distinct letters of `len` bytes
fn junk(n: u32, len: usize) -> Bytes {
    let mut v = vec![7u8; len];
    v[..4].copy_from_slice(&n.to_be_bytes());
    Bytes::from(v)
}

#[test]
fn one_sender_cannot_fill_or_bury_a_mailbox() {
    let r = relay();
    let maker = B256::repeat_byte(1);
    let mut n = 0;
    while r.post_mail(maker, junk(n, MAX_SEALED), 666, NOW) == Ok(()) {
        n += 1;
    }
    assert_eq!(n as usize, MAIL_PER_SENDER_BOX / MAX_SEALED, "stopped at its share of the mailbox");
    // A buyer who comes later is taken in, and is among the first letters of a readable answer
    let take = junk(1_000_000, 340_000);
    assert_eq!(r.post_mail(maker, take.clone(), 5, NOW + 1), Ok(()));
    let mail = r.mail(maker, 0);
    assert!(mail.iter().take(2).any(|(_, m)| *m == take));
    assert!(mail.iter().map(|(_, m)| m.len()).sum::<usize>() <= MAIL_PER_READ);
    // Tiny letters count for what they take to keep, and cannot push it past an app's 64 either
    let other = B256::repeat_byte(2);
    let small = (0..).take_while(|i| r.post_mail(other, junk(*i, 48), 666, NOW) == Ok(())).count();
    assert_eq!(small, MAIL_PER_SENDER_BOX / 1024);
    r.post_mail(other, take.clone(), 5, NOW + 1).unwrap();
    assert!(r.mail(other, 0).iter().take(64).any(|(_, m)| *m == take));
    // A reader that follows along with `since` still gets every letter
    assert_eq!(r.mail(other, NOW).len(), small + 1);
}

#[test]
fn a_full_mailbox_and_a_full_relay_make_room_for_those_holding_less() {
    let r = relay();
    let maker = B256::repeat_byte(1);
    let mut n = 0;
    for from in 100..104u64 {
        while r.post_mail(maker, junk(n, MAX_SEALED), from, NOW) == Ok(()) {
            n += 1;
        }
    }
    let held = |r: &Relay<Mock>| r.state().mail[&maker].iter().map(|l| mail_cost(&l.sealed)).sum::<usize>();
    assert_eq!(held(&r), MAIL_PER_BOX);
    let take = junk(1_000_000, 340_000);
    assert_eq!(r.post_mail(maker, take.clone(), 5, NOW), Ok(()), "room is made in a full mailbox");
    assert!(held(&r) <= MAIL_PER_BOX && r.mail(maker, 0).iter().any(|(_, m)| *m == take));
    // The whole relay: many senders, each at its own limit, over many mailboxes
    for from in 200..220u64 {
        for b in 0..4u8 {
            let to = B256::from(alloy::primitives::U256::from(from * 10 + b as u64 + 1));
            while r.post_mail(to, junk(n, MAX_SEALED), from, NOW) == Ok(()) {
                n += 1;
            }
        }
    }
    assert!(r.state().mail_bytes > MAIL_TOTAL - MAX_SEALED && r.state().mail_bytes <= MAIL_TOTAL);
    let to = B256::repeat_byte(9);
    assert_eq!(r.post_mail(to, take.clone(), 6, NOW), Ok(()), "room is made on a full relay");
    assert_eq!(r.mail(to, 0).len(), 1);
    let s = r.state();
    assert!(s.mail_bytes <= MAIL_TOTAL);
    let kept: usize = s.mail.values().flatten().map(|l| mail_cost(&l.sealed)).sum();
    assert_eq!((kept, kept), (s.mail_bytes, s.mail_by_sender.values().sum()), "the books match what is kept");
}

#[test]
fn an_ipv6_host_counts_as_one_sender() {
    let net = |s: &str| http::sender_net(s.parse().unwrap());
    assert_eq!(net("2001:db8:1:2:aaaa::1"), net("2001:db8:1:2:bbbb::2"));
    assert_ne!(net("2001:db8:1:2::1"), net("2001:db8:1:3::1"));
    assert_ne!(net("203.0.113.1"), net("203.0.113.2"));
    assert_eq!(net("::ffff:203.0.113.1"), net("203.0.113.1"));
}


// ---- Solana

const SOL_CHAIN: u64 = 501000102;

fn sol_relay() -> Relay<Mock> {
    let mut rules = Rules::default();
    rules.contracts.insert(SOL_CHAIN, contract());
    Relay::new(rules, BTreeMap::from([(SOL_CHAIN, Mock { sol: true, ..Mock::default() })]))
}

fn sol_offer(maker: &PrivateKeySigner, id: u8, side: Side, lamports: u64) -> SignedListing {
    let mut l = offer(maker, id, side, lamports, 20).listing;
    l.pair = "SOL/XMZ".into();
    l.chain_id = SOL_CHAIN;
    l.xmz_network = XmzNetwork::Testnet;
    l.sign(maker)
}

fn note(maker: &PrivateKeySigner, l: &SignedListing, account: u8) -> SignedSolAccount {
    use monzero_dex_evm::listing::{SolAccount, SOL_ACCOUNT_SCHEMA};
    SolAccount { schema: SOL_ACCOUNT_SCHEMA.into(), id: l.listing.id, account: B256::repeat_byte(account) }.sign(maker)
}

fn sol_tx(byte: u8) -> TxId {
    TxId::try_from(bs58::encode([byte; 64]).into_string()).unwrap()
}

#[tokio::test]
async fn a_solana_offer_needs_its_makers_signed_account_with_the_coin_in_it() {
    let (r, maker, other) = (sol_relay(), PrivateKeySigner::random(), PrivateKeySigner::random());
    let buy = sol_offer(&maker, 1, Side::BuyXmz, 50_000_000);
    assert_eq!(r.post(buy.clone(), NOW).await, Err(RelayError::SolAccount), "no account");
    assert_eq!(r.post_with(buy.clone(), Some(note(&other, &buy, 7)), NOW).await, Err(RelayError::Listing(ListingError::BadSignature)), "signed by someone else");
    let elsewhere = sol_offer(&maker, 2, Side::BuyXmz, 50_000_000);
    assert_eq!(r.post_with(buy.clone(), Some(note(&maker, &elsewhere, 7)), NOW).await, Err(RelayError::Listing(ListingError::Id)), "a note for another offer");
    assert_eq!(r.post_with(buy.clone(), Some(note(&maker, &buy, 7)), NOW).await, Err(RelayError::Unfunded), "an empty account");
    r.chains[&SOL_CHAIN].sol_balances.lock().unwrap().insert(B256::repeat_byte(7), U256::from(49_999_999u64));
    assert_eq!(r.post_with(buy.clone(), Some(note(&maker, &buy, 7)), NOW).await, Err(RelayError::Unfunded), "less than the offer");
    r.chains[&SOL_CHAIN].sol_balances.lock().unwrap().insert(B256::repeat_byte(7), U256::from(50_000_000u64));
    assert_eq!(r.post_with(buy.clone(), Some(note(&maker, &buy, 7)), NOW).await, Ok(true));
    assert_eq!(r.sol_accounts().len(), 1);
    // A seller needs only something for fees
    let sell = sol_offer(&maker, 3, Side::SellXmz, 50_000_000);
    assert_eq!(r.post_with(sell.clone(), Some(note(&maker, &sell, 8)), NOW).await, Err(RelayError::Unfunded));
    r.chains[&SOL_CHAIN].sol_balances.lock().unwrap().insert(B256::repeat_byte(8), U256::from(1u64));
    assert_eq!(r.post_with(sell.clone(), Some(note(&maker, &sell, 8)), NOW).await, Ok(true));
    // Saved and loaded again, the accounts are still with their offers
    let again = sol_relay();
    again.restore(serde_json::from_slice(&serde_json::to_vec(&r.snapshot()).unwrap()).unwrap());
    assert_eq!(again.sol_accounts().len(), 2);
    again.prune(NOW + 3600 + ARCHIVE_SECS + 1);
    assert_eq!(again.sol_accounts().len(), 0, "forgotten with their offers");
}

#[tokio::test]
async fn a_solana_claim_is_a_trade_only_with_the_makers_account_on_the_makers_side() {
    let (r, maker) = (sol_relay(), PrivateKeySigner::random());
    let (mine, theirs) = (B256::repeat_byte(7), B256::repeat_byte(9));
    r.chains[&SOL_CHAIN].sol_balances.lock().unwrap().insert(mine, U256::from(1_000_000_000u64));
    let sell = sol_offer(&maker, 1, Side::SellXmz, 50_000_000);
    r.post_with(sell.clone(), Some(note(&maker, &sell, 7)), NOW).await.unwrap();
    let nonce = u64::try_from(sell.listing.swap_nonce()).unwrap();
    let claim = |owner, claimer, lamports, nonce| ClaimLookup::FinalSol { owner, claimer, lamports, nonce, at: NOW + 60, asset: Address::ZERO };
    // Someone else's swap under the offer's nonce and amount: not this maker's trade, and the offer stays open
    for (i, wrong) in [claim(theirs, theirs, 50_000_000, nonce), claim(mine, theirs, 50_000_000, nonce), claim(theirs, mine, 49_000_000, nonce), claim(theirs, mine, 50_000_000, nonce + 1)].into_iter().enumerate() {
        let tx = sol_tx(i as u8 + 1);
        r.chains[&SOL_CHAIN].claims.lock().unwrap().insert(tx.clone(), wrong);
        assert_eq!(r.report(SOL_CHAIN, tx, NOW).await, Err(RelayError::UnknownListing), "case {i}");
    }
    assert_eq!(r.listings(None, true, NOW).len(), 1);
    assert_eq!(r.report(SOL_CHAIN, B256::repeat_byte(1).into(), NOW).await, Ok(PrintStatus::Pending), "the mock knows no such claim");
    let tx = sol_tx(0x55);
    r.chains[&SOL_CHAIN].claims.lock().unwrap().insert(tx.clone(), claim(theirs, mine, 50_000_000, nonce));
    assert_eq!(r.report(SOL_CHAIN, tx.clone(), NOW).await, Ok(PrintStatus::Recorded));
    let prints = r.prints(None, 0);
    assert_eq!((prints.len(), &prints[0].tx, prints[0].value), (1, &tx, U256::from(50_000_000u64)));
    // 0.05 SOL for 20 XMZ, in SOL per XMZ (lamports have 9 places)
    assert!((prints[0].price() - 0.0025).abs() < 1e-12, "{}", prints[0].price());
    assert!(r.listings(None, true, NOW).is_empty(), "filled");
    // The same swap made and claimed again is not a second trade
    let again = sol_tx(0x56);
    r.chains[&SOL_CHAIN].claims.lock().unwrap().insert(again.clone(), claim(theirs, mine, 50_000_000, nonce));
    assert_eq!(r.report(SOL_CHAIN, again, NOW).await, Ok(PrintStatus::Recorded));
    assert_eq!(r.prints(None, 0).len(), 1);
    // The id reads the same as text
    assert_eq!(serde_json::to_value(&tx).unwrap(), serde_json::json!(bs58::encode([0x55u8; 64]).into_string()));
    assert!(TxId::try_from("0x12".to_string()).is_err());
}

// ---- Monero (XMR) pairs

fn xmr_offer(maker: &PrivateKeySigner, id: u8, value: u64, xmr_atoms: u64) -> SignedListing {
    let mut l = offer(maker, id, Side::SellXmz, value, 1).listing;
    l.pair = "ETH/XMR".into();
    l.xmz_network = XmzNetwork::XmrMainnet;
    l.xmz = xmr_atoms;
    l.sign(maker)
}

#[tokio::test]
async fn monero_offers_on_the_main_network_wait_for_the_switch() {
    let (maker, taker) = (PrivateKeySigner::random(), PrivateKeySigner::random());
    let closed = relay();
    fund(&closed, maker.address(), 1);
    // 0.5 XMR for 0.05 ETH
    let signed = xmr_offer(&maker, 9, ETH / 20, 500_000_000_000);
    assert_eq!(closed.post(signed.clone(), NOW).await, Err(RelayError::Listing(ListingError::MoneroClosed)));

    let mut rules = Rules { xmr_mainnet: true, ..Rules::default() };
    rules.contracts.insert(1, contract());
    let open = Relay::new(rules, BTreeMap::from([(1, Mock::default())]));
    fund(&open, maker.address(), 1);
    assert_eq!(open.post(signed.clone(), NOW).await, Ok(true));
    // an XMZ offer next to it: each pair has its own board
    assert_eq!(open.post(offer(&maker, 1, Side::SellXmz, ETH / 100, 10_000), NOW).await, Ok(true));
    assert_eq!(open.listings(Some("ETH/XMR"), false, NOW).len(), 1);
    assert_eq!(open.listings(Some("ETH/XMZ"), false, NOW).len(), 1);

    // The trade prints at ETH per XMR (12 decimal places, not XMZ's 11)
    let tx: TxId = B256::repeat_byte(0xbb).into();
    open.chains[&1].claims.lock().unwrap().insert(tx.clone(), ClaimLookup::Final { swap: swap_for(&signed.listing, taker.address()), at: NOW + 100 });
    open.report(1, tx, NOW + 200).await.unwrap();
    let prints = open.prints(Some("ETH/XMR"), 0);
    assert_eq!(prints.len(), 1);
    assert!((prints[0].price() - 0.1).abs() < 1e-12, "0.05 ETH for 0.5 XMR is 0.1 ETH per XMR, got {}", prints[0].price());
    let candles = open.candles("ETH/XMR", 3600, 0);
    assert_eq!(candles.len(), 1);
    assert!((candles[0].v - 0.5).abs() < 1e-12 && (candles[0].vc - 0.05).abs() < 1e-12);
    assert!(open.candles("ETH/XMZ", 3600, 0).is_empty());
}

#[tokio::test]
async fn partial_offers_are_shown_only_to_apps_that_ask_and_a_part_taken_is_a_print() {
    let r = relay();
    let (maker, taker) = (PrivateKeySigner::random(), PrivateKeySigner::random());
    fund(&r, maker.address(), 1);
    let whole = offer(&maker, 1, Side::SellXmz, ETH / 100, 10_000);
    let part = partial_offer(&maker, 2, Side::SellXmz, ETH / 100, 10_000, 1_000);
    assert_eq!(r.post(whole, NOW).await, Ok(true));
    assert_eq!(r.post(part.clone(), NOW).await, Ok(true));
    // Apps from before partial offers read the whole list or nothing: they get none of them
    assert_eq!(r.listings(None, false, NOW).len(), 1);
    assert_eq!(r.listings(None, true, NOW).len(), 2);

    // A claim for less than the minimum, or for an amount above the offer, is no trade of it
    let l = &part.listing;
    let mut swap = swap_for(l, taker.address());
    for (byte, value) in [(0xb1u8, l.fill_value(999 * 100_000_000_000) ), (0xb2, l.value + U256::from(1))] {
        swap.value = value;
        let tx: TxId = B256::repeat_byte(byte).into();
        r.chains[&1].claims.lock().unwrap().insert(tx.clone(), ClaimLookup::Final { swap: swap.clone(), at: NOW + 100 });
        assert_eq!(r.report(1, tx, NOW).await, Err(RelayError::UnknownListing));
    }
    // A quarter taken: a print of 2,500 XMZ at the offer's price, and the offer closes (the rest is a new offer)
    swap.value = l.fill_value(2_500 * 100_000_000_000);
    let tx: TxId = B256::repeat_byte(0xb3).into();
    r.chains[&1].claims.lock().unwrap().insert(tx.clone(), ClaimLookup::Final { swap, at: NOW + 100 });
    assert_eq!(r.report(1, tx, NOW).await, Ok(PrintStatus::Recorded));
    let prints = r.prints(None, 0);
    assert_eq!((prints.len(), prints[0].xmz), (1, 2_500 * 100_000_000_000));
    assert!((prints[0].price() - 0.01 / 10_000.0).abs() < 1e-15);
    assert_eq!(r.listings(None, true, NOW).len(), 1, "only the whole offer is left");
}

#[tokio::test]
async fn a_month_long_offer_is_accepted_and_hidden_from_apps_before_it() {
    let r = relay();
    let maker = PrivateKeySigner::random();
    fund(&r, maker.address(), 1);
    // Whole but open for a month: a version-2 listing whose minimum is all of it
    let mut l = offer(&maker, 3, Side::SellXmz, ETH / 100, 10_000).listing;
    l.schema = monzero_dex_evm::listing::PARTIAL_SCHEMA.into();
    l.min_xmz = Some(l.xmz);
    l.expires_at = NOW + 30 * 24 * 3600;
    assert_eq!(r.post(l.clone().sign(&maker), NOW).await, Ok(true));
    assert!(r.listings(None, false, NOW).is_empty(), "apps from before version-2 listings never see it");
    assert_eq!(r.listings(None, true, NOW).len(), 1);
    // A first-version listing still lives a day at most
    let mut old = offer(&maker, 4, Side::SellXmz, ETH / 100, 10_000).listing;
    old.expires_at = NOW + 2 * 24 * 3600;
    assert!(r.post(old.sign(&maker), NOW).await.is_err());
}

#[test]
fn a_usdt_print_is_priced_in_usdt_units() {
    let p = Print { pair: "USDT/XMZ".into(), chain_id: monzero_dex_evm::Chain::SolMainnet.id(), tx: TxId("t".into()), at: NOW, value: U256::from(12_000_000u64), xmz: 1_000 * 100_000_000_000, listing: B256::ZERO };
    assert!((p.price() - 0.012).abs() < 1e-12, "12 USDT for 1000 XMZ is 0.012 USDT per XMZ, got {}", p.price());
    let sol = Print { pair: "SOL/XMZ".into(), value: U256::from(12_000_000u64), ..p };
    assert!((sol.price() - 0.000012).abs() < 1e-15);
}

mod direct {
    use super::*;
    use monzero_dex_evm::direct_listing::{direct_pair, Coin, DirectListing, DIRECT_LISTING_SCHEMA};
    use monzero_dex_evm::Chain;

    const SEP: u64 = 11_155_111;
    const BSCT: u64 = 97;

    fn relay(mainnet: bool) -> Relay<Mock> {
        let mut rules = Rules::default();
        rules.contracts.insert(SEP, Address::repeat_byte(0xa1));
        rules.contracts.insert(BSCT, Address::repeat_byte(0xb1));
        rules.contracts.insert(1, Address::repeat_byte(0xa2));
        rules.contracts.insert(56, Address::repeat_byte(0xb2));
        let chains = BTreeMap::from([(SEP, Mock::default()), (BSCT, Mock::default()), (1, Mock::default()), (56, Mock::default())]);
        Relay::new(rules, chains).with_direct_mainnet(mainnet)
    }

    fn offer(maker: &PrivateKeySigner, id: u8, gives: (u64, u8, u64), wants: (u64, u8, u64)) -> SignedDirectListing {
        let coin = |(chain_id, c, value): (u64, u8, u64)| Coin { chain_id, contract: Address::repeat_byte(c), asset: Address::ZERO, value: U256::from(value) };
        DirectListing {
            schema: DIRECT_LISTING_SCHEMA.into(),
            id: B256::repeat_byte(id),
            pair: direct_pair(Chain::from_id(gives.0).unwrap(), Chain::from_id(wants.0).unwrap()),
            maker: maker.address(),
            maker_sol: None,
            mailbox: B256::repeat_byte(0x5a),
            gives: coin(gives),
            wants: coin(wants),
            created_at: NOW,
            expires_at: NOW + 3600,
        }
        .sign(maker)
    }

    fn maker() -> PrivateKeySigner {
        PrivateKeySigner::from_bytes(&B256::repeat_byte(0x31)).unwrap()
    }

    #[tokio::test]
    async fn a_funded_offer_is_listed_by_pair_and_closes_for_good_when_cancelled() {
        let r = relay(false);
        let m = maker();
        let o = offer(&m, 1, (BSCT, 0xb1, 3 * ETH), (SEP, 0xa1, ETH));
        assert_eq!(r.post_direct(o.clone(), NOW).await, Err(RelayError::Unfunded));
        r.chains[&BSCT].balances.lock().unwrap().insert(m.address(), U256::from(3 * ETH));
        assert_eq!(r.post_direct(o.clone(), NOW).await, Ok(true));
        assert_eq!(r.post_direct(o.clone(), NOW).await, Ok(false), "the same offer again");
        assert_eq!(r.direct_listings(Some("BNB/ETH"), NOW).len(), 1);
        assert!(r.direct_listings(Some("ETH/SOL"), NOW).is_empty());
        // Only its maker can cancel it
        let other = PrivateKeySigner::from_bytes(&B256::repeat_byte(0x32)).unwrap();
        let bad = Cancel { schema: CANCEL_SCHEMA.into(), id: o.listing.id, maker: other.address(), at: NOW }.sign(&other);
        assert_eq!(r.cancel_direct(&bad, NOW), Err(RelayError::NotFound));
        let good = Cancel { schema: CANCEL_SCHEMA.into(), id: o.listing.id, maker: m.address(), at: NOW }.sign(&m);
        assert_eq!(r.cancel_direct(&good, NOW), Ok(()));
        assert!(r.direct_listings(None, NOW).is_empty());
        assert_eq!(r.post_direct(o, NOW).await, Err(RelayError::Closed), "a cancelled offer never comes back");
    }

    #[tokio::test]
    async fn a_direct_offer_goes_stale_and_its_cancel_reaches_peers_like_any_other() {
        let (a, b) = (relay(false), relay(false));
        let m = maker();
        let mut l = offer(&m, 1, (BSCT, 0xb1, 3 * ETH), (SEP, 0xa1, ETH)).listing;
        l.expires_at = NOW + 30 * 24 * 3600;
        let o = l.sign(&m);
        for r in [&a, &b] {
            r.chains[&BSCT].balances.lock().unwrap().insert(m.address(), U256::from(3 * ETH));
            assert_eq!(r.post_direct(o.clone(), NOW).await, Ok(true));
        }
        assert_eq!(a.direct_listings(None, NOW + STALE_SECS - 1).len(), 1);
        assert!(a.direct_listings(None, NOW + STALE_SECS).is_empty(), "its maker never read the mailbox");
        assert_eq!(a.direct_board(None, true, NOW + STALE_SECS).stale, [o.listing.id]);
        a.polled(B256::repeat_byte(0x5a), NOW + STALE_SECS);
        assert_eq!(a.direct_listings(None, NOW + STALE_SECS).len(), 1);
        // Cancelled on a: b closes it when it reads a's signed cancels
        let good = Cancel { schema: CANCEL_SCHEMA.into(), id: o.listing.id, maker: m.address(), at: NOW }.sign(&m);
        a.cancel_direct(&good, NOW + 60).unwrap();
        assert_eq!(b.cancel_from_peer(&a.cancels()[0], NOW + 90), Ok(true));
        assert!(b.direct_listings(None, NOW + 90).is_empty());
        let mut reads = 5;
        assert_eq!(b.post_direct_from_peer(o.clone(), NOW + 90, &mut reads).await, Err(RelayError::Closed));
        // Closed for as long as the offer could be posted again, not just a week
        let later = NOW + ARCHIVE_SECS + 3600;
        a.prune(later);
        assert_eq!(a.post_direct(o, later).await, Err(RelayError::Closed));
    }

    #[tokio::test]
    async fn real_coins_only_when_switched_on_and_tampered_offers_never() {
        let m = maker();
        let main = offer(&m, 2, (56, 0xb2, ETH), (1, 0xa2, ETH));
        for r in [relay(false), relay(true)] {
            r.chains[&56].balances.lock().unwrap().insert(m.address(), U256::from(ETH));
            let open = r.direct_mainnet();
            assert_eq!(r.post_direct(main.clone(), NOW).await.is_ok(), open);
        }
        let r = relay(false);
        r.chains[&BSCT].balances.lock().unwrap().insert(m.address(), U256::from(9 * ETH));
        let mut tampered = offer(&m, 3, (BSCT, 0xb1, ETH), (SEP, 0xa1, ETH));
        tampered.listing.wants.value = U256::from(1);
        assert!(matches!(r.post_direct(tampered, NOW).await, Err(RelayError::Listing(_))));
        let wrong_contract = offer(&m, 4, (BSCT, 0xb9, ETH), (SEP, 0xa1, ETH));
        assert!(matches!(r.post_direct(wrong_contract, NOW).await, Err(RelayError::Listing(_))));
    }

    #[tokio::test]
    async fn offers_survive_a_restart_and_expire() {
        let r = relay(false);
        let m = maker();
        r.chains[&BSCT].balances.lock().unwrap().insert(m.address(), U256::from(ETH));
        r.post_direct(offer(&m, 5, (BSCT, 0xb1, ETH), (SEP, 0xa1, ETH)), NOW).await.unwrap();
        let again = relay(false);
        again.restore(r.snapshot());
        assert_eq!(again.direct_listings(None, NOW).len(), 1);
        again.prune(NOW + 3600);
        assert!(again.direct_listings(None, NOW + 3600).is_empty());
        assert_eq!(again.post_direct(offer(&m, 5, (BSCT, 0xb1, ETH), (SEP, 0xa1, ETH)), NOW).await, Err(RelayError::Closed));
    }
}

/// 22 Nov 2026: a USDT-BSC/XMR offer that buys XMR (the maker locks 22 USDT) was refused as
/// unbacked because the relay compared the maker's BNB with the USDT amount. A token offer is
/// backed by gas, as a direct offer is; a coin offer still needs the coin.
#[tokio::test]
async fn a_token_offer_that_buys_is_backed_by_gas() {
    let bsc = monzero_dex_evm::Chain::BscMainnet.id();
    let mut rules = Rules::default();
    rules.contracts.insert(bsc, contract());
    rules.max_value.insert(bsc, U256::from(ETH / 10));
    rules.max_token_value.insert(bsc, U256::from(60u64) * U256::from(ETH));
    rules.xmr_mainnet = true;
    let r = Relay::new(rules, BTreeMap::from([(bsc, Mock::default())]));
    let a = PrivateKeySigner::random();
    let usdt = |id: u8, pair: &str, value: U256| {
        let mut l = offer(&a, id, Side::BuyXmz, 0, 1).listing;
        l.pair = pair.into();
        l.chain_id = bsc;
        l.xmz_network = XmzNetwork::XmrMainnet;
        l.value = value;
        l.xmz = 46_500_000_000; // 0.0465 XMR
        l.sign(&a)
    };
    let twenty_two = U256::from(22u64) * U256::from(ETH);
    assert_eq!(r.post(usdt(1, "USDT-BSC/XMR", twenty_two), NOW).await, Err(RelayError::Unfunded), "no gas at all");
    r.chains[&bsc].balances.lock().unwrap().insert(a.address(), U256::from(ETH / 1000));
    assert_eq!(r.post(usdt(1, "USDT-BSC/XMR", twenty_two), NOW).await, Ok(true), "0.001 BNB of gas backs a 22 USDT offer");
    assert_eq!(r.post(usdt(2, "BNB/XMR", U256::from(ETH / 20)), NOW).await, Err(RelayError::Unfunded), "a BNB offer still needs the BNB");
}

// ---- makers that left, cancels between relays, gas per offer, offers from peers

fn with_mailbox(maker: &PrivateKeySigner, id: u8, mailbox: u8) -> SignedListing {
    let mut l = offer(maker, id, Side::SellXmz, ETH / 100, 10_000).listing;
    l.schema = monzero_dex_evm::listing::PARTIAL_SCHEMA.into();
    l.min_xmz = Some(l.xmz);
    l.expires_at = NOW + 30 * 24 * 3600;
    l.mailbox = B256::repeat_byte(mailbox);
    l.sign(maker)
}

fn cancel_of(maker: &PrivateKeySigner, id: u8) -> SignedCancel {
    Cancel { schema: CANCEL_SCHEMA.into(), id: B256::repeat_byte(id), maker: maker.address(), at: NOW }.sign(maker)
}

#[tokio::test]
async fn an_offer_whose_maker_stopped_reading_its_mailbox_is_left_out_until_it_reads_again() {
    let r = relay();
    let (here, gone) = (PrivateKeySigner::random(), PrivateKeySigner::random());
    fund(&r, here.address(), 1);
    fund(&r, gone.address(), 1);
    r.post(with_mailbox(&here, 1, 0x11), NOW).await.unwrap();
    r.post(with_mailbox(&gone, 2, 0x22), NOW).await.unwrap();
    let ids = |at: u64| -> Vec<B256> { r.listings(None, true, at).iter().map(|o| o.listing.id).collect() };
    assert_eq!(ids(NOW + STALE_SECS - 1).len(), 2, "a new offer's maker has the whole period for its first read");
    // One maker's app keeps reading its mailbox (every 20 seconds or so); the other went away
    let mut t = NOW;
    while t < NOW + 3 * STALE_SECS {
        t += 240;
        r.polled(B256::repeat_byte(0x11), t);
    }
    assert_eq!(ids(t), [B256::repeat_byte(1)], "the offer nobody answers for is not shown");
    assert!(r.listing(B256::repeat_byte(2)).is_some(), "it is still held");
    assert_eq!(r.post(with_mailbox(&gone, 2, 0x22), t).await, Ok(false), "and is not taken in as new again");
    // Asked for, it is listed and named
    let all = r.listings_board(None, true, true, t);
    assert_eq!(all.listings.len(), 2);
    assert_eq!(all.stale, [B256::repeat_byte(2)]);
    assert_eq!(all.last_seen[&B256::repeat_byte(2)], NOW);
    assert_eq!(all.last_seen[&B256::repeat_byte(1)], t);
    // A read of somebody else's mailbox, or a letter left for the maker, is no sign of it
    r.polled(B256::repeat_byte(0x99), t);
    r.post_mail(B256::repeat_byte(0x22), Bytes::from(vec![7; 100]), 1, t).unwrap();
    assert_eq!(ids(t).len(), 1);
    // The maker is back: its next read shows the offer again, nothing has to be posted again
    r.polled(B256::repeat_byte(0x22), t + 5);
    assert_eq!(ids(t + 5).len(), 2);
    // Upkeep neither revives a stale offer nor counts out a live one
    r.polled(B256::repeat_byte(0x11), t + STALE_SECS);
    r.prune(t + STALE_SECS);
    assert_eq!(ids(t + STALE_SECS + 5), [B256::repeat_byte(1)]);
}

#[tokio::test]
async fn an_offer_copied_from_a_peer_lives_as_long_as_the_peer_sees_its_maker() {
    // A relay that only copies the offer (a Box, a mesh relay): the maker never reads its mailbox here
    let r = relay();
    let maker = PrivateKeySigner::random();
    fund(&r, maker.address(), 1);
    r.post(with_mailbox(&maker, 1, 0x11), NOW).await.unwrap();
    let id = B256::repeat_byte(1);
    let shown = |at: u64| r.listings(None, true, at).len();
    // The peer saw the maker a minute ago, round after round: the offer stays
    let mut t = NOW;
    while t < NOW + 3 * STALE_SECS {
        t += 300;
        r.seen_on_peer(id, t - 60, t);
        assert_eq!(shown(t), 1);
    }
    // The maker left: the peer's time stops moving (or the peer no longer lists the offer)
    let last = t - 60;
    r.seen_on_peer(id, last, t + STALE_SECS);
    assert_eq!(shown(last + STALE_SECS - 1), 1);
    assert_eq!(shown(last + STALE_SECS), 0, "stale here when it is stale there");
    // A peer cannot date a maker into the future, nor move a time back
    r.seen_on_peer(id, u64::MAX, t);
    assert_eq!(r.listings_board(None, true, true, t).last_seen[&id], t);
    r.seen_on_peer(id, 5, t);
    assert_eq!(r.listings_board(None, true, true, t).last_seen[&id], t);
    // An offer that is not open here is not put on any clock
    r.seen_on_peer(B256::repeat_byte(9), t, t);
    assert!(!r.listings_board(None, true, true, t).last_seen.contains_key(&B256::repeat_byte(9)));
}

#[tokio::test]
async fn after_a_restart_every_maker_has_a_full_period_again() {
    let r = relay();
    let maker = PrivateKeySigner::random();
    fund(&r, maker.address(), 1);
    r.post(with_mailbox(&maker, 1, 0x11), NOW).await.unwrap();
    // The relay was down for a day; the maker could not read its mailbox meanwhile
    let later = NOW + 24 * 3600;
    let back = relay();
    back.restore(serde_json::from_slice(&serde_json::to_vec(&r.snapshot()).unwrap()).unwrap());
    assert_eq!(back.listings(None, true, later).len(), 1, "shown before the first upkeep");
    back.prune(later);
    assert_eq!(back.listings(None, true, later + STALE_SECS - 1).len(), 1, "and for a whole period after it");
    assert!(back.listings(None, true, later + STALE_SECS).is_empty(), "then only if the maker reads its mailbox");
    back.polled(B256::repeat_byte(0x11), later + STALE_SECS);
    assert_eq!(back.listings(None, true, later + STALE_SECS).len(), 1);
}

#[tokio::test]
async fn liveness_can_be_switched_off_or_only_reported() {
    let maker = PrivateKeySigner::random();
    let off = relay().with_liveness(0, true);
    fund(&off, maker.address(), 1);
    off.post(with_mailbox(&maker, 1, 0x11), NOW).await.unwrap();
    assert_eq!(off.listings(None, true, NOW + 20 * 24 * 3600).len(), 1);
    assert!(off.listings_board(None, true, true, NOW + 20 * 24 * 3600).stale.is_empty());
    // hideStale off: every app still gets the offer; apps that know `stale` can tell
    let shown = relay().with_liveness(600, false);
    fund(&shown, maker.address(), 1);
    shown.post(with_mailbox(&maker, 1, 0x11), NOW).await.unwrap();
    let b = shown.listings_board(None, true, false, NOW + 600);
    assert_eq!((b.listings.len(), b.stale.len()), (1, 1));
}

#[tokio::test]
async fn a_cancel_reaches_the_peer_relays_and_the_offer_never_comes_back_there() {
    let (a, b, c) = (relay(), relay(), relay());
    let (maker, other) = (PrivateKeySigner::random(), PrivateKeySigner::random());
    for r in [&a, &b, &c] {
        fund(r, maker.address(), 1);
        fund(r, other.address(), 1);
    }
    let o = with_mailbox(&maker, 1, 0x11);
    a.post(o.clone(), NOW).await.unwrap();
    b.post(o.clone(), NOW).await.unwrap();
    assert!(a.cancels().is_empty());
    // The maker's cancel reached only relay a
    a.cancel(&cancel_of(&maker, 1), NOW + 10).unwrap();
    let told = a.cancels();
    assert_eq!(told.len(), 1);
    // b held the offer: closed there, for good
    assert_eq!(b.cancel_from_peer(&told[0], NOW + 40), Ok(true));
    assert_eq!(b.cancel_from_peer(&told[0], NOW + 70), Ok(false), "known already");
    assert!(b.listings(None, true, NOW + 70).is_empty());
    let mut reads = 10;
    assert_eq!(b.post_from_peer(o.clone(), None, NOW + 70, &mut reads).await, Err(RelayError::Closed));
    assert_eq!(b.cancels(), told, "and b passes it on");
    // c never saw the offer: the cancel is kept, and the offer refused when another relay hands it over
    assert_eq!(c.cancel_from_peer(&told[0], NOW + 40), Ok(true));
    assert_eq!(c.post_from_peer(o.clone(), None, NOW + 70, &mut reads).await, Err(RelayError::Closed));
    assert_eq!(c.post(o.clone(), NOW + 70).await, Err(RelayError::Closed));
    assert_eq!(reads, 10, "without a look at the chain");
    // Only the maker's own signature counts
    let mut forged = cancel_of(&maker, 2);
    forged.cancel.id = B256::repeat_byte(3);
    assert!(matches!(c.cancel_from_peer(&forged, NOW), Err(RelayError::Listing(_))));
    // Someone else's cancel of an id does not close, or keep out, the maker's offer of that id
    let theirs = with_mailbox(&maker, 5, 0x11);
    assert_eq!(c.cancel_from_peer(&cancel_of(&other, 5), NOW), Ok(true));
    assert_eq!(c.post(theirs.clone(), NOW).await, Ok(true));
    b.post(theirs, NOW).await.unwrap();
    assert_eq!(b.cancel_from_peer(&cancel_of(&other, 5), NOW), Ok(true), "kept, but nothing of the maker's is closed");
    assert_eq!(b.listings(None, true, NOW).len(), 1);
    // The cancels are saved with the rest
    let back = relay();
    back.restore(serde_json::from_slice(&serde_json::to_vec(&c.snapshot()).unwrap()).unwrap());
    assert_eq!(back.cancels().len(), 2);
    fund(&back, maker.address(), 1);
    assert_eq!(back.post(o.clone(), NOW + 70).await, Err(RelayError::Closed));
    // A state file from before v1.3.13 has no cancels
    let mut old = serde_json::to_value(c.snapshot()).unwrap();
    old.as_object_mut().unwrap().remove("cancels");
    assert!(serde_json::from_value::<Snapshot>(old).unwrap().cancels.is_empty());
}

#[tokio::test]
async fn a_cancel_before_its_offer_is_remembered_only_from_a_peer_relay() {
    let r = relay();
    let maker = PrivateKeySigner::random();
    fund(&r, maker.address(), 1);
    // From an app, for an offer not known here: answered as before, and nothing is kept (anyone
    // can sign cancels for offers that never were; they would use up the room for real ones)
    assert_eq!(r.cancel(&cancel_of(&maker, 1), NOW), Err(RelayError::NotFound), "the app reads this as: not listed there");
    assert_eq!(r.cancel_direct(&cancel_of(&maker, 1), NOW), Err(RelayError::NotFound));
    assert!(r.cancels().is_empty());
    // From the peer relay that had the offer (the maker cancelled it there too): kept, and the
    // offer is refused when another relay still hands it over
    assert_eq!(r.cancel_from_peer(&cancel_of(&maker, 1), NOW), Ok(true));
    let mut reads = 10;
    assert_eq!(r.post_from_peer(with_mailbox(&maker, 1, 0x11), None, NOW + 30, &mut reads).await, Err(RelayError::Closed));
    // Forgotten once the offer could no longer be open anywhere
    r.prune(NOW + monzero_dex_evm::listing::MAX_LIFETIME_V2 + 1);
    assert!(r.cancels().is_empty());
}

#[tokio::test]
async fn a_cancel_for_an_offer_already_closed_here_takes_no_room() {
    let r = relay();
    let maker = PrivateKeySigner::random();
    fund(&r, maker.address(), 1);
    r.post(with_mailbox(&maker, 1, 0x11), NOW).await.unwrap();
    r.cancel(&cancel_of(&maker, 1), NOW + 10).unwrap();
    assert_eq!(r.cancels().len(), 1);
    // The same cancel again, signed anew by the app (every wallet cancels a taken offer on every
    // relay, again and again) or handed over by a peer: nothing more is held
    let again = Cancel { schema: CANCEL_SCHEMA.into(), id: B256::repeat_byte(1), maker: maker.address(), at: NOW + 99 }.sign(&maker);
    assert_eq!(r.cancel(&again, NOW + 99), Err(RelayError::NotFound));
    assert_eq!(r.cancel_from_peer(&again, NOW + 99), Ok(false));
    assert_eq!(r.cancels().len(), 1);
}

#[tokio::test]
async fn an_offer_copied_from_a_peer_is_dated_by_the_peer_not_by_its_arrival() {
    let r = relay();
    let maker = PrivateKeySigner::random();
    fund(&r, maker.address(), 1);
    let mut reads = 10;
    assert_eq!(r.post_from_peer(with_mailbox(&maker, 1, 0x11), None, NOW, &mut reads).await, Ok(true));
    let id = B256::repeat_byte(1);
    assert!(!r.listings_board(None, true, true, NOW).last_seen.contains_key(&id), "arriving is no sign of its maker");
    // The peer saw the maker a period less five minutes ago: five minutes are left here, not a new period
    r.seen_on_peer(id, NOW - (STALE_SECS - 300), NOW);
    assert_eq!(r.listings(None, true, NOW + 299).len(), 1);
    assert!(r.listings(None, true, NOW + 300).is_empty());
    // One the sync never dated (it failed half way) gets its period at the next upkeep
    let other = relay();
    fund(&other, maker.address(), 1);
    assert_eq!(other.post_from_peer(with_mailbox(&maker, 1, 0x11), None, NOW, &mut reads).await, Ok(true));
    other.prune(NOW + 60);
    assert_eq!(other.listings_board(None, true, true, NOW + 60).last_seen[&id], NOW + 60);
}

#[tokio::test]
async fn a_month_long_offer_cancelled_early_stays_closed_after_a_week() {
    let r = relay();
    let maker = PrivateKeySigner::random();
    fund(&r, maker.address(), 1);
    let o = with_mailbox(&maker, 1, 0x11);
    r.post(o.clone(), NOW).await.unwrap();
    r.cancel(&cancel_of(&maker, 1), NOW + 60).unwrap();
    let later = NOW + ARCHIVE_SECS + 3600;
    r.prune(later);
    assert_eq!(r.post(o.clone(), later).await, Err(RelayError::Closed), "anyone could post its signed text again");
    assert_eq!(r.cancels().len(), 1, "peers are still told");
    // Without the signed cancel too (a state file from before v1.3.13 holds only the closed id)
    let mut snap = r.snapshot();
    snap.cancels.clear();
    let old = relay();
    fund(&old, maker.address(), 1);
    old.restore(snap);
    old.prune(later);
    assert_eq!(old.post(o, later).await, Err(RelayError::Closed));
    // Once the offer has run out its cancel is of no use to anyone
    r.prune(NOW + 30 * 24 * 3600 + 1);
    assert!(r.cancels().is_empty());
}

#[tokio::test]
async fn a_seller_needs_gas_for_each_of_its_open_offers_where_a_minimum_is_set() {
    let per_offer = U256::from(ETH / 5000); // 0.0002 ETH
    let r = relay().with_min_gas(BTreeMap::from([(1, per_offer)]));
    let a = PrivateKeySigner::random();
    assert_eq!(r.post(offer(&a, 1, Side::SellXmz, ETH / 100, 10_000), NOW).await, Err(RelayError::Unfunded), "no gas");
    fund(&r, a.address(), 1);
    assert_eq!(r.post(offer(&a, 1, Side::SellXmz, ETH / 100, 10_000), NOW).await, Err(RelayError::GasShort(per_offer)), "dust is not gas");
    fund(&r, a.address(), ETH / 2000); // 0.0005 ETH: two offers and a half
    assert_eq!(r.post(offer(&a, 1, Side::SellXmz, ETH / 100, 10_000), NOW).await, Ok(true));
    assert_eq!(r.post(offer(&a, 2, Side::SellXmz, ETH / 100, 10_000), NOW).await, Ok(true));
    assert_eq!(r.post(offer(&a, 3, Side::SellXmz, ETH / 100, 10_000), NOW).await, Err(RelayError::GasShort(per_offer * U256::from(3u64))));
    // An offer that buys is backed by the coin it pays, as before
    assert_eq!(r.post(offer(&a, 4, Side::BuyXmz, ETH / 2000, 1_000), NOW).await, Ok(true));
    // A cancelled offer no longer counts
    r.cancel(&cancel_of(&a, 1), NOW).unwrap();
    assert_eq!(r.post(offer(&a, 3, Side::SellXmz, ETH / 100, 10_000), NOW).await, Ok(true));
    // What an app keeps for fees covers five offers on every real network
    for (chain, reserve) in [(1u64, 4_500_000_000_000_000u64), (56, 1_500_000_000_000_000), (monzero_dex_evm::Chain::SolMainnet.id(), 4_500_000)] {
        assert!(default_min_gas(chain) > U256::from(1u64));
        assert!(default_min_gas(chain) * U256::from(MAX_PER_MAKER) <= U256::from(reserve), "chain {chain}");
    }
    assert_eq!(default_min_gas(31337), U256::from(1u64), "test networks: not empty, as before");
    assert_eq!(relay().min_gas(1), U256::from(1u64));
}

#[tokio::test]
async fn offers_from_a_peer_cost_a_bounded_number_of_chain_reads() {
    let r = relay();
    let reads_made = || *r.chains[&1].reads.lock().unwrap();
    let makers: Vec<PrivateKeySigner> = (0..4).map(|_| PrivateKeySigner::random()).collect();
    // A peer hands over offers of accounts that hold nothing: two reads allowed this round
    let mut left = 2;
    assert_eq!(r.post_from_peer(offer(&makers[0], 1, Side::SellXmz, ETH / 100, 10_000), None, NOW, &mut left).await, Err(RelayError::Unfunded));
    assert_eq!(r.post_from_peer(offer(&makers[0], 2, Side::SellXmz, ETH / 100, 10_000), None, NOW, &mut left).await, Err(RelayError::Unfunded));
    assert_eq!((left, reads_made()), (1, 1), "the same account is read once");
    assert_eq!(r.post_from_peer(offer(&makers[1], 3, Side::SellXmz, ETH / 100, 10_000), None, NOW, &mut left).await, Err(RelayError::Unfunded));
    assert_eq!(r.post_from_peer(offer(&makers[2], 4, Side::SellXmz, ETH / 100, 10_000), None, NOW, &mut left).await, Err(RelayError::PeerBudget));
    assert_eq!((left, reads_made()), (0, 2), "the rest wait for the next round");
    // The next round: what was read is not read again
    let mut left = 2;
    assert_eq!(r.post_from_peer(offer(&makers[0], 1, Side::SellXmz, ETH / 100, 10_000), None, NOW + 30, &mut left).await, Err(RelayError::Unfunded));
    assert_eq!((left, reads_made()), (2, 2));
    // A funded maker's offer comes in, and its further offers cost nothing more
    fund(&r, makers[3].address(), 1);
    assert_eq!(r.post_from_peer(offer(&makers[3], 5, Side::SellXmz, ETH / 100, 10_000), None, NOW + 30, &mut left).await, Ok(true));
    assert_eq!(r.post_from_peer(offer(&makers[3], 6, Side::SellXmz, ETH / 100, 10_000), None, NOW + 30, &mut left).await, Ok(true));
    assert_eq!((left, reads_made()), (1, 3));
    // A maker posting here itself is always read fresh: it may have just paid its account in
    fund(&r, makers[0].address(), 1);
    assert_eq!(r.post(offer(&makers[0], 1, Side::SellXmz, ETH / 100, 10_000), NOW + 40).await, Ok(true));
    // An old read is not used
    fund(&r, makers[1].address(), 1);
    let mut left = 1;
    assert_eq!(r.post_from_peer(offer(&makers[1], 3, Side::SellXmz, ETH / 100, 10_000), None, NOW + BALANCE_CACHE_SECS - 1, &mut left).await, Err(RelayError::Unfunded));
    assert_eq!(r.post_from_peer(offer(&makers[1], 3, Side::SellXmz, ETH / 100, 10_000), None, NOW + BALANCE_CACHE_SECS, &mut left).await, Ok(true));
    assert_eq!(left, 0);
}

#[tokio::test]
async fn makers_with_completed_trades_are_named_with_the_list() {
    let r = relay();
    let (proven, fresh, taker) = (PrivateKeySigner::random(), PrivateKeySigner::random(), PrivateKeySigner::random());
    fund(&r, proven.address(), 1);
    fund(&r, fresh.address(), 1);
    let filled = offer(&proven, 1, Side::SellXmz, ETH / 100, 10_000);
    r.post(filled.clone(), NOW).await.unwrap();
    r.post(offer(&proven, 2, Side::SellXmz, ETH / 100, 10_000), NOW).await.unwrap();
    r.post(offer(&fresh, 3, Side::SellXmz, ETH / 100, 10_000), NOW).await.unwrap();
    assert!(r.listings_board(None, true, false, NOW).fills.is_empty());
    let tx: TxId = B256::repeat_byte(0x71).into();
    r.chains[&1].claims.lock().unwrap().insert(tx.clone(), ClaimLookup::Final { swap: swap_for(&filled.listing, taker.address()), at: NOW });
    r.report(1, tx, NOW).await.unwrap();
    let b = r.listings_board(None, true, false, NOW);
    assert_eq!(b.listings.len(), 2);
    assert_eq!(b.fills, BTreeMap::from([(proven.address(), 1)]));
    // Counted again from the saved trades after a restart
    let back = relay();
    back.restore(serde_json::from_slice(&serde_json::to_vec(&r.snapshot()).unwrap()).unwrap());
    assert_eq!(back.listings_board(None, true, false, NOW).fills, BTreeMap::from([(proven.address(), 1)]));
}

// ---- the live apps of today (v1.3.8-v1.3.12, Android 1.1.x, Monzero Wallet beta, liquidity bot)
// against the liveness rule, and a rolling upgrade beside a relay from before it

fn word(tag: u8, n: u16) -> B256 {
    let mut b = [0u8; 32];
    b[0] = tag;
    b[30..].copy_from_slice(&n.to_be_bytes());
    B256::from(b)
}

/// A month-long offer as the apps post it: its own id and its own mailbox
fn live_offer(maker: &PrivateKeySigner, n: u16, created: u64, expires: u64) -> SignedListing {
    let mut l = with_mailbox(maker, 1, 1).listing;
    l.id = word(0x01, n);
    l.mailbox = word(0x0b, n);
    l.created_at = created;
    l.expires_at = expires;
    l.sign(maker)
}

/// What a configured peer relay from v1.3.13 on does every 30 s: the signed cancels, the new
/// offers, then when it saw each listed offer's maker (main.rs `sync`, without the HTTP)
async fn sync_from_new(from: &Relay<Mock>, to: &Relay<Mock>, now: u64) {
    for c in from.cancels() {
        let _ = to.cancel_from_peer(&c, now);
    }
    let v = crate::http::board_json(from.listings_board(None, true, false, now), from.stale_secs());
    let v: serde_json::Value = serde_json::from_str(&v.to_string()).unwrap();
    let listed = v["listings"].as_array().unwrap().clone();
    for signed in listed.iter().filter_map(|o| serde_json::from_value::<SignedListing>(o.clone()).ok()) {
        if to.listing(signed.listing.id).is_none() {
            let _ = to.post_from_peer(signed, None, now, &mut 200).await;
        }
    }
    let last_seen: BTreeMap<B256, u64> = serde_json::from_value(v["lastSeen"].clone()).unwrap_or_default();
    to.seen_in_peer_list(&listed, &last_seen, v.get("staleAfterSecs").is_some(), now);
}

/// The same from a peer running v1.3.11 / v1.3.12: `{"listings": [...]}`, every open offer
async fn sync_from_old(from: &Relay<Mock>, to: &Relay<Mock>, now: u64) {
    let v: serde_json::Value = serde_json::from_str(&serde_json::json!({ "listings": from.listings(None, true, now) }).to_string()).unwrap();
    let listed = v["listings"].as_array().unwrap().clone();
    for signed in listed.iter().filter_map(|o| serde_json::from_value::<SignedListing>(o.clone()).ok()) {
        if to.listing(signed.listing.id).is_none() {
            let _ = to.post_from_peer(signed, None, now, &mut 200).await;
        }
    }
    let last_seen: BTreeMap<B256, u64> = serde_json::from_value(v["lastSeen"].clone()).unwrap_or_default();
    to.seen_in_peer_list(&listed, &last_seen, v.get("staleAfterSecs").is_some(), now);
}

/// What a v1.3.11 relay copying from a peer does: new offers in, nothing else (it has no clock)
async fn old_relay_copies(from_json: &serde_json::Value, old: &Relay<Mock>, now: u64) {
    #[derive(serde::Deserialize)]
    struct OldListings {
        listings: Vec<serde_json::Value>,
    }
    let l: OldListings = serde_json::from_value(from_json.clone()).expect("a v1.3.11 relay reads the new answer");
    for signed in l.listings.into_iter().filter_map(|o| serde_json::from_value::<SignedListing>(o).ok()) {
        if old.listing(signed.listing.id).is_none() {
            let _ = old.post(signed, now).await;
        }
    }
}

fn shown_ids(r: &Relay<Mock>, now: u64) -> HashSet<B256> {
    r.listings(None, true, now).iter().map(|o| o.listing.id).collect()
}

/// One folder of the app's trades folder, as `scanFolders` finds it
#[derive(Clone)]
struct AppFolder {
    /// The maker mailbox its serve reads (None: a take of ours, whose mailbox is the taker's)
    mailbox: Option<B256>,
    /// Expired: back in the turn after every rescan, out of it again after one serve
    expired: bool,
}

#[tokio::test]
async fn an_online_maker_running_the_released_apps_is_never_counted_out() {
    // Desktop v1.3.12 (DexEngine m_marketTicker 20 s, EvmMarketJob::step one open folder per
    // market and beat) and Android 1.1.15 / the beta (DexEngine.java 20 s, DexMarket.step, the
    // same): every open folder in turn, takes of ours among them, and after every rescan
    // (start, post, cancel, renew, a part taken) the maker's expired offers again, because
    // scanFolders never looks at expiresAt. Worst case: every serve runs into the 120 s cut, so
    // a beat is 140 s; 5 open offers, 3 takes, 60 expired offers still held by the relays and
    // 80 expired so long ago that no relay knows them, in the worst order. (Counting only reads
    // of the offer's own mailbox, this maker is counted out for most of an hour after each rescan.)
    let (a, b) = (relay(), relay());
    let maker = PrivateKeySigner::random();
    let end = NOW + 3 * 24 * 3600;
    let live: Vec<SignedListing> = (0..5).map(|n| live_offer(&maker, n, NOW, NOW + 31 * 24 * 3600)).collect();
    let archived: Vec<SignedListing> = (100..160).map(|n| live_offer(&maker, n, NOW - 9 * 24 * 3600, NOW - 24 * 3600)).collect();
    for r in [&a, &b] {
        fund(r, maker.address(), 1);
        r.restore(Snapshot { archive: archived.clone(), ..Default::default() });
        for o in &live {
            assert_eq!(r.post(o.clone(), NOW).await, Ok(true));
        }
        r.prune(NOW);
    }
    let mut folders: Vec<AppFolder> = vec![];
    folders.extend((0..80).map(|n| AppFolder { mailbox: Some(word(0x0f, n)), expired: true }));
    folders.extend((0..3).map(|_| AppFolder { mailbox: None, expired: false }));
    folders.extend(archived.iter().map(|o| AppFolder { mailbox: Some(o.listing.mailbox), expired: true }));
    folders.extend(live.iter().map(|o| AppFolder { mailbox: Some(o.listing.mailbox), expired: false }));
    let want: HashSet<B256> = live.iter().map(|o| o.listing.id).collect();
    let mut turn: Vec<AppFolder> = folders.clone();
    let mut next = 0usize;
    let (mut t, mut next_serve, mut next_rescan) = (NOW, NOW, NOW + 6 * 3600);
    while t < end {
        if t >= next_rescan {
            turn = folders.clone();
            next_rescan += 6 * 3600;
        }
        if t >= next_serve && !turn.is_empty() {
            let i = next % turn.len();
            next += 1;
            if let Some(mb) = turn[i].mailbox {
                // The helper reads the mailbox on every relay it knows (relay_client.rs `mail`)
                a.polled(mb, t);
                b.polled(mb, t);
            }
            if turn[i].expired {
                turn.remove(i);
            }
            next_serve = t + 140;
        }
        if t % 30 == 0 {
            sync_from_new(&a, &b, t).await;
            sync_from_new(&b, &a, t).await;
        }
        if t % 60 == 0 {
            a.prune(t);
            b.prune(t);
            assert_eq!(shown_ids(&a, t), want, "relay a at +{} s", t - NOW);
            assert_eq!(shown_ids(&b, t), want, "relay b at +{} s", t - NOW);
        }
        t += 10;
    }
}

#[tokio::test]
async fn a_maker_that_reads_only_one_relay_stays_listed_on_both() {
    // One relay is out of reach for the maker's app for hours (its reads there fail): the
    // configured peer's word keeps the offer listed there
    let (a, b) = (relay(), relay());
    let maker = PrivateKeySigner::random();
    let o = live_offer(&maker, 1, NOW, NOW + 31 * 24 * 3600);
    for r in [&a, &b] {
        fund(r, maker.address(), 1);
        r.post(o.clone(), NOW).await.unwrap();
    }
    let mut t = NOW;
    while t < NOW + 12 * 3600 {
        if t % 20 == 0 {
            a.polled(o.listing.mailbox, t);
        }
        if t % 30 == 0 {
            sync_from_new(&a, &b, t).await;
            sync_from_new(&b, &a, t).await;
            assert_eq!(b.listings(None, true, t).len(), 1, "+{} s", t - NOW);
        }
        t += 10;
    }
}

#[tokio::test]
async fn the_liquidity_bot_stays_listed_through_its_slowest_rounds() {
    // liquidity_bot.py: open the wallet, wallet_status (up to 300 s), each running trade's status
    // and tick (150 s + 330 s), three control documents (3 x 20 s), then `serve` for each slot
    // (150 s cut each), then 30 s of sleep. Five open offers and three trades, everything at its cut.
    let r = relay();
    let bot = PrivateKeySigner::random();
    fund(&r, bot.address(), 1);
    let offers: Vec<SignedListing> = (0..5).map(|n| live_offer(&bot, n, NOW, NOW + 7 * 24 * 3600)).collect();
    for o in &offers {
        r.post(o.clone(), NOW).await.unwrap();
    }
    let round = 300 + 3 * (150 + 330) + 60 + 5 * 150 + 30;
    let mut t = NOW;
    let mut checks = 0;
    while t < NOW + 2 * 24 * 3600 {
        // Each serve reads at the end of its 150 s
        for (k, o) in offers.iter().enumerate() {
            let at = t + 300 + 3 * (150 + 330) + 60 + (k as u64 + 1) * 150;
            r.polled(o.listing.mailbox, at);
        }
        t += round;
        r.prune(t);
        // Looked at just before the next round's first read: the longest gap
        let before_next = t + 300 + 3 * (150 + 330) + 60 + 149;
        assert_eq!(r.listings(None, true, before_next).len(), 5);
        checks += 1;
    }
    assert!(checks > 50);
}

#[tokio::test]
async fn a_maker_that_left_is_gone_from_both_relays_within_the_period_and_comes_back_with_its_app() {
    let (a, b) = (relay(), relay());
    let (here, gone, taker) = (PrivateKeySigner::random(), PrivateKeySigner::random(), PrivateKeySigner::random());
    let stays = live_offer(&here, 1, NOW, NOW + 31 * 24 * 3600);
    let ghost = live_offer(&gone, 2, NOW, NOW + 31 * 24 * 3600);
    for r in [&a, &b] {
        fund(r, here.address(), 1);
        fund(r, gone.address(), 1);
    }
    a.post(stays.clone(), NOW).await.unwrap();
    b.post(ghost.clone(), NOW).await.unwrap();
    let left_at = NOW + 3600;
    let mut t = NOW;
    let mut gone_from = (None, None);
    while t < NOW + 3 * 24 * 3600 {
        if t % 20 == 0 {
            a.polled(stays.listing.mailbox, t);
            b.polled(stays.listing.mailbox, t);
            if t < left_at {
                a.polled(ghost.listing.mailbox, t);
                b.polled(ghost.listing.mailbox, t);
            }
        }
        if t % 30 == 0 {
            sync_from_new(&a, &b, t).await;
            sync_from_new(&b, &a, t).await;
        }
        if t % 60 == 0 {
            a.prune(t);
            b.prune(t);
            for (r, g) in [(&a, &mut gone_from.0), (&b, &mut gone_from.1)] {
                let ids = shown_ids(r, t);
                assert!(ids.contains(&stays.listing.id), "+{} s", t - NOW);
                match (*g, ids.contains(&ghost.listing.id)) {
                    (None, false) => *g = Some(t),
                    (Some(_), true) => panic!("the offer of the maker that left came back at +{} s", t - NOW),
                    _ => {}
                }
            }
        }
        t += 10;
    }
    // Hidden on both within the period after the last read (plus a minute of checking)
    let last_read = left_at - 20;
    for g in [gone_from.0.unwrap(), gone_from.1.unwrap()] {
        assert!(g >= last_read + STALE_SECS - 60 && g <= last_read + STALE_SECS + 60, "{}", g - last_read);
    }
    // Still held and fetchable by id; a claim against it is still a trade
    assert!(a.listing(ghost.listing.id).is_some());
    let tx: TxId = B256::repeat_byte(0x7e).into();
    a.chains[&1].claims.lock().unwrap().insert(tx.clone(), ClaimLookup::Final { swap: swap_for(&ghost.listing, taker.address()), at: NOW + 3600 });
    assert_eq!(a.report(1, tx, t).await, Ok(PrintStatus::Recorded));
    assert_eq!(a.prints(None, 0).len(), 1, "prints are not touched by the rule");
    // The maker of the other offer opens its app again: its first read shows it everywhere
    let fresh = live_offer(&gone, 3, NOW, NOW + 31 * 24 * 3600);
    b.post(fresh.clone(), t).await.unwrap();
    b.polled(word(0x0b, 3), t);
    sync_from_new(&b, &a, t).await;
    assert!(shown_ids(&a, t).contains(&fresh.listing.id));
}

#[tokio::test]
async fn a_rolling_upgrade_beside_a_relay_from_before_drops_nothing_and_revives_nothing() {
    // `a` runs this version; `old` runs v1.3.11 (modelled as a relay with no clock, answering
    // `{"listings": [...]}` only, copying new offers and nothing else)
    let a = relay();
    let old = relay().with_liveness(0, true);
    let (online, left) = (PrivateKeySigner::random(), PrivateKeySigner::random());
    let keep = live_offer(&online, 1, NOW, NOW + 31 * 24 * 3600);
    let ghost = live_offer(&left, 2, NOW, NOW + 31 * 24 * 3600);
    let cancelled = live_offer(&online, 3, NOW, NOW + 31 * 24 * 3600);
    let cancelled_at_a_only = live_offer(&online, 4, NOW, NOW + 31 * 24 * 3600);
    for r in [&a, &old] {
        fund(r, online.address(), 1);
        fund(r, left.address(), 1);
        for o in [&keep, &ghost, &cancelled, &cancelled_at_a_only] {
            r.post(o.clone(), NOW).await.unwrap();
        }
    }
    let cancel = |m: &PrivateKeySigner, o: &SignedListing| Cancel { schema: CANCEL_SCHEMA.into(), id: o.listing.id, maker: m.address(), at: NOW }.sign(m);
    let mut t = NOW;
    while t < NOW + 6 * 3600 {
        if t % 20 == 0 {
            // Apps read on both relays; the old one keeps no record of it
            a.polled(keep.listing.mailbox, t);
            if t < NOW + 600 {
                a.polled(ghost.listing.mailbox, t);
            }
        }
        if t == NOW + 1200 {
            // A cancel to both (what the apps do), and one that reached only `a`
            a.cancel(&cancel(&online, &cancelled), t).unwrap();
            old.cancel(&cancel(&online, &cancelled), t).unwrap();
            a.cancel(&cancel(&online, &cancelled_at_a_only), t).unwrap();
        }
        if t % 30 == 0 {
            sync_from_old(&old, &a, t).await;
            let new_answer: serde_json::Value = crate::http::board_json(a.listings_board(None, true, false, t), a.stale_secs());
            old_relay_copies(&new_answer, &old, t).await;
            let ids = shown_ids(&a, t);
            // Nothing of an online maker is dropped; the old relay still lists every open offer,
            // so the one whose maker left stays listed here too (as before) until it is upgraded
            assert!(ids.contains(&keep.listing.id) && ids.contains(&ghost.listing.id), "+{} s", t - NOW);
            if t > NOW + 1200 {
                assert!(!ids.contains(&cancelled.listing.id));
                assert!(!ids.contains(&cancelled_at_a_only.listing.id), "a cancelled offer is never taken back from the old relay");
            }
        }
        t += 10;
    }
    // As before this version: a cancel that reached only `a` is not known to the old relay
    assert!(shown_ids(&old, t).contains(&cancelled_at_a_only.listing.id));
    assert!(!shown_ids(&old, t).contains(&cancelled.listing.id));
    // Now the old relay is upgraded: the same saved state, read by this version
    let up = relay();
    fund(&up, online.address(), 1);
    fund(&up, left.address(), 1);
    up.restore(serde_json::from_slice(&serde_json::to_vec(&old.snapshot()).unwrap()).unwrap());
    up.prune(t);
    let upgraded_at = t;
    let mut ghost_gone = None;
    while t < upgraded_at + 2 * 24 * 3600 {
        if t % 20 == 0 {
            a.polled(keep.listing.mailbox, t);
            up.polled(keep.listing.mailbox, t);
        }
        if t % 30 == 0 {
            sync_from_new(&up, &a, t).await;
            sync_from_new(&a, &up, t).await;
            a.prune(t);
            up.prune(t);
            for r in [&a, &up] {
                let ids = shown_ids(r, t);
                assert!(ids.contains(&keep.listing.id));
                assert!(!ids.contains(&cancelled.listing.id));
                if ghost_gone.is_some() {
                    assert!(!ids.contains(&ghost.listing.id), "no ghost comes back");
                }
            }
            if ghost_gone.is_none() && !shown_ids(&a, t).contains(&ghost.listing.id) && !shown_ids(&up, t).contains(&ghost.listing.id) {
                ghost_gone = Some(t);
            }
        }
        t += 10;
    }
    let g = ghost_gone.expect("the ghost goes once both relays run the rule");
    assert!(g <= upgraded_at + STALE_SECS + 60, "{} s after the upgrade", g - upgraded_at);
    // The cancel that reached only `a` now reaches the upgraded relay through /v1/closed
    assert!(!shown_ids(&up, t).contains(&cancelled_at_a_only.listing.id));
}
