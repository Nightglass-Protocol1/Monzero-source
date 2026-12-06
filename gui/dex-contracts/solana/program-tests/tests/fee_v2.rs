//! Version 2 of the swap program (program-v2): the protocol fee, in LiteSVM against the
//! compiled `.so`. A claim keeps FEE_BPS of the amount in the program's fee vault (SOL) or the
//! mint's token fee vault; a refund returns everything; withdrawals go to TREASURY only.
use curve25519_dalek::{edwards::EdwardsPoint, scalar::Scalar};
use litesvm::LiteSVM;
use solana_program::program_option::COption;
use solana_sdk::{
    account::Account, compute_budget::ComputeBudgetInstruction, instruction::{AccountMeta, Instruction},
    program_pack::Pack, pubkey::Pubkey, signature::{Keypair, Signer}, system_instruction, system_program,
    transaction::Transaction,
};
use spl_token::state::{Account as TokenAccount, AccountState, Mint};

mod settings { include!("../../program-v2/src/treasury.rs"); }
use settings::{FEE_BPS, TREASURY};

const SO: &str = concat!(env!("CARGO_MANIFEST_DIR"), "/../program-v2/target/deploy/monzero_sol_swap_v2.so");
const SOL: u64 = 1_000_000_000;
const TX_FEE: u64 = 5_000; // per signature
const PREFIX: &[u8] = b"monzero-sol-relay-v1";

fn pf(amount: u64) -> u64 { ((amount as u128) * (FEE_BPS as u128) / 10_000) as u64 }

fn secret_pair(seed: u8) -> ([u8; 32], [u8; 32]) {
    let mut sb = [seed; 32]; sb[31] = 0;
    let s = Scalar::from_bytes_mod_order(sb);
    (s.to_bytes(), EdwardsPoint::mul_base(&s).compress().to_bytes())
}

struct Env { svm: LiteSVM, pid: Pubkey, owner: Keypair, claimer: Keypair, relayer: Keypair, stranger: Keypair }

fn setup() -> Env {
    let mut svm = LiteSVM::new();
    let pid = Pubkey::new_unique();
    svm.add_program_from_file(pid, SO).unwrap();
    let (owner, claimer, relayer, stranger) = (Keypair::new(), Keypair::new(), Keypair::new(), Keypair::new());
    for k in [&owner, &claimer, &relayer, &stranger] { svm.airdrop(&k.pubkey(), 100 * SOL).unwrap(); }
    Env { svm, pid, owner, claimer, relayer, stranger }
}

impl Env {
    fn send(&mut self, ixs: &[Instruction], signer: &Keypair) -> Result<(), String> {
        self.svm.expire_blockhash();
        let bh = self.svm.latest_blockhash();
        let mut all = vec![ComputeBudgetInstruction::set_compute_unit_limit(400_000)];
        all.extend_from_slice(ixs);
        let tx = Transaction::new_signed_with_payer(&all, Some(&signer.pubkey()), &[signer], bh);
        self.svm.send_transaction(tx).map(|_| ()).map_err(|f| format!("{:?} {}", f.err, f.meta.logs.join("\n")))
    }
    fn bal(&self, k: &Pubkey) -> u64 { self.svm.get_balance(k).unwrap_or(0) }
    fn fee_vault(&self) -> Pubkey { Pubkey::find_program_address(&[b"fees"], &self.pid).0 }
    fn token_fee_vault(&self, mint: &Pubkey) -> Pubkey { Pubkey::find_program_address(&[b"fees", mint.as_ref()], &self.pid).0 }
    fn swap_pda(&self, cc: &[u8; 32], rc: &[u8; 32], amount: u64, nonce: u64) -> Pubkey {
        Pubkey::find_program_address(&[b"swap", self.owner.pubkey().as_ref(), self.claimer.pubkey().as_ref(), cc, rc,
            &amount.to_le_bytes(), &nonce.to_le_bytes()], &self.pid).0
    }
    fn rent0(&self) -> u64 { self.svm.minimum_balance_for_rent_exemption(0) }

    fn init_fee_vault_ix(&self, payer: &Pubkey) -> Instruction {
        Instruction { program_id: self.pid, data: vec![9], accounts: vec![
            AccountMeta::new(*payer, true), AccountMeta::new(self.fee_vault(), false),
            AccountMeta::new_readonly(system_program::id(), false)] }
    }
    fn init_token_fee_vault_ix(&self, payer: &Pubkey, mint: &Pubkey) -> Instruction {
        Instruction { program_id: self.pid, data: vec![10], accounts: vec![
            AccountMeta::new(*payer, true), AccountMeta::new(self.token_fee_vault(mint), false),
            AccountMeta::new_readonly(self.fee_vault(), false), AccountMeta::new_readonly(*mint, false),
            AccountMeta::new_readonly(spl_token::id(), false), AccountMeta::new_readonly(system_program::id(), false)] }
    }
    fn withdraw_ix(&self, to: &Pubkey) -> Instruction {
        Instruction { program_id: self.pid, data: vec![11], accounts: vec![
            AccountMeta::new(self.fee_vault(), false), AccountMeta::new(*to, false)] }
    }
    fn withdraw_spl_ix(&self, mint: &Pubkey, to_token: &Pubkey) -> Instruction {
        Instruction { program_id: self.pid, data: vec![12], accounts: vec![
            AccountMeta::new(self.token_fee_vault(mint), false), AccountMeta::new_readonly(self.fee_vault(), false),
            AccountMeta::new(*to_token, false), AccountMeta::new_readonly(*mint, false),
            AccountMeta::new_readonly(spl_token::id(), false)] }
    }

    /// Locks `amount` lamports and marks the swap ready; returns (pda, claim secret, refund secret).
    fn lock_native(&mut self, amount: u64, nonce: u64) -> (Pubkey, [u8; 32], [u8; 32]) {
        let (cs, cc) = secret_pair(7);
        let (rs, rc) = secret_pair(9);
        let p = self.swap_pda(&cc, &rc, amount, nonce);
        let mut data = vec![0u8]; data.extend_from_slice(&cc); data.extend_from_slice(&rc);
        for v in [100u64, 100, amount, nonce] { data.extend_from_slice(&v.to_le_bytes()); }
        let new_ix = Instruction { program_id: self.pid, data, accounts: vec![
            AccountMeta::new(self.owner.pubkey(), true), AccountMeta::new_readonly(self.claimer.pubkey(), false),
            AccountMeta::new(p, false), AccountMeta::new_readonly(system_program::id(), false)] };
        let o = self.owner.insecure_clone();
        self.send(&[new_ix, self.ready_ix(p)], &o).unwrap();
        (p, cs, rs)
    }
    fn ready_ix(&self, p: Pubkey) -> Instruction {
        Instruction { program_id: self.pid, data: vec![1], accounts: vec![AccountMeta::new(self.owner.pubkey(), true), AccountMeta::new(p, false)] }
    }
    fn claim_ix(&self, p: Pubkey, secret: [u8; 32], fee_vault: Pubkey) -> Instruction {
        let mut data = vec![2u8]; data.extend_from_slice(&secret);
        Instruction { program_id: self.pid, data, accounts: vec![
            AccountMeta::new(self.claimer.pubkey(), true), AccountMeta::new(p, false),
            AccountMeta::new(self.owner.pubkey(), false), AccountMeta::new(fee_vault, false)] }
    }
    fn refund_ix(&self, p: Pubkey, secret: [u8; 32]) -> Instruction {
        let mut data = vec![3u8]; data.extend_from_slice(&secret);
        Instruction { program_id: self.pid, data, accounts: vec![
            AccountMeta::new(self.owner.pubkey(), true), AccountMeta::new(p, false)] }
    }
    /// [ed25519 authorization by the claimer, relayed claim (7 native / 8 SPL)]
    fn relay_auth(&self, p: Pubkey, fee: u64) -> Instruction {
        let mut msg = PREFIX.to_vec();
        msg.extend_from_slice(p.as_ref()); msg.extend_from_slice(&fee.to_le_bytes()); msg.extend_from_slice(self.relayer.pubkey().as_ref());
        let sig = self.claimer.sign_message(&msg);
        ed25519_ix(&self.claimer.pubkey().to_bytes(), &sig.as_ref().try_into().unwrap(), &msg)
    }
    fn relayed_claim_ix(&self, p: Pubkey, secret: [u8; 32], fee: u64) -> Instruction {
        let mut data = vec![7u8]; data.extend_from_slice(&secret); data.extend_from_slice(&fee.to_le_bytes());
        Instruction { program_id: self.pid, data, accounts: vec![
            AccountMeta::new(self.relayer.pubkey(), true), AccountMeta::new(p, false),
            AccountMeta::new(self.claimer.pubkey(), false), AccountMeta::new(self.owner.pubkey(), false),
            AccountMeta::new_readonly(solana_sdk::sysvar::instructions::id(), false),
            AccountMeta::new(self.fee_vault(), false)] }
    }

    fn make_mint(&mut self) -> Pubkey {
        let key = Pubkey::new_unique();
        let m = Mint { mint_authority: COption::None, supply: 0, decimals: 6, is_initialized: true, freeze_authority: COption::None };
        let mut data = vec![0u8; Mint::LEN]; Mint::pack(m, &mut data).unwrap();
        let lamports = self.svm.minimum_balance_for_rent_exemption(Mint::LEN);
        self.svm.set_account(key, Account { lamports, data, owner: spl_token::id(), executable: false, rent_epoch: 0 }).unwrap();
        key
    }
    fn make_token_acc(&mut self, mint: Pubkey, owner: Pubkey, amount: u64) -> Pubkey {
        let key = Pubkey::new_unique();
        let a = TokenAccount { mint, owner, amount, delegate: COption::None, state: AccountState::Initialized,
            is_native: COption::None, delegated_amount: 0, close_authority: COption::None };
        let mut data = vec![0u8; TokenAccount::LEN]; TokenAccount::pack(a, &mut data).unwrap();
        let lamports = self.svm.minimum_balance_for_rent_exemption(TokenAccount::LEN);
        self.svm.set_account(key, Account { lamports, data, owner: spl_token::id(), executable: false, rent_epoch: 0 }).unwrap();
        key
    }
    fn tokens(&self, k: &Pubkey) -> u64 { TokenAccount::unpack(&self.svm.get_account(k).unwrap().data).unwrap().amount }

    /// Locks `amount` tokens of `mint` from `owner_tok`, ready; returns (pda, vault, claim secret, refund secret).
    fn lock_spl(&mut self, mint: Pubkey, owner_tok: Pubkey, amount: u64, nonce: u64) -> (Pubkey, Pubkey, [u8; 32], [u8; 32]) {
        let (cs, cc) = secret_pair(7);
        let (rs, rc) = secret_pair(9);
        let p = self.swap_pda(&cc, &rc, amount, nonce);
        let vault = Pubkey::find_program_address(&[b"vault", p.as_ref()], &self.pid).0;
        let mut data = vec![4u8]; data.extend_from_slice(&cc); data.extend_from_slice(&rc);
        for v in [100u64, 100, amount, nonce] { data.extend_from_slice(&v.to_le_bytes()); }
        let new_ix = Instruction { program_id: self.pid, data, accounts: vec![
            AccountMeta::new(self.owner.pubkey(), true), AccountMeta::new_readonly(self.claimer.pubkey(), false),
            AccountMeta::new(p, false), AccountMeta::new_readonly(mint, false),
            AccountMeta::new(owner_tok, false), AccountMeta::new(vault, false),
            AccountMeta::new_readonly(spl_token::id(), false), AccountMeta::new_readonly(system_program::id(), false)] };
        let o = self.owner.insecure_clone();
        self.send(&[new_ix, self.ready_ix(p)], &o).unwrap();
        (p, vault, cs, rs)
    }
    fn claim_spl_ix(&self, p: Pubkey, vault: Pubkey, mint: Pubkey, claimer_tok: Pubkey, secret: [u8; 32]) -> Instruction {
        let mut data = vec![5u8]; data.extend_from_slice(&secret);
        Instruction { program_id: self.pid, data, accounts: vec![
            AccountMeta::new(self.claimer.pubkey(), true), AccountMeta::new(p, false),
            AccountMeta::new(claimer_tok, false), AccountMeta::new(vault, false),
            AccountMeta::new(self.owner.pubkey(), false), AccountMeta::new_readonly(mint, false),
            AccountMeta::new_readonly(spl_token::id(), false), AccountMeta::new(self.token_fee_vault(&mint), false)] }
    }
}

fn ed25519_ix(pubkey: &[u8; 32], signature: &[u8; 64], message: &[u8]) -> Instruction {
    let mut d = vec![1u8, 0u8];
    let (so, po, mo): (u16, u16, u16) = (16, 80, 112);
    d.extend_from_slice(&so.to_le_bytes()); d.extend_from_slice(&u16::MAX.to_le_bytes());
    d.extend_from_slice(&po.to_le_bytes()); d.extend_from_slice(&u16::MAX.to_le_bytes());
    d.extend_from_slice(&mo.to_le_bytes()); d.extend_from_slice(&(message.len() as u16).to_le_bytes());
    d.extend_from_slice(&u16::MAX.to_le_bytes());
    d.extend_from_slice(signature); d.extend_from_slice(pubkey); d.extend_from_slice(message);
    Instruction { program_id: solana_sdk::ed25519_program::id(), accounts: vec![], data: d }
}

// ---------------------------------------------------------------------------------- native SOL

#[test]
fn settings_are_within_the_cap() {
    assert!(FEE_BPS <= 100, "FEE_BPS above 1%");
    assert_eq!(FEE_BPS, 30, "planned fee: 0.3%");
    assert_eq!(pf(2 * SOL), 6_000_000);
}

#[test]
fn claim_keeps_the_fee_in_the_vault_and_pays_the_claimer_the_rest() {
    let mut e = setup();
    let s = e.stranger.insecure_clone();
    let ix = e.init_fee_vault_ix(&s.pubkey());
    e.send(&[ix], &s).unwrap();
    let vault = e.fee_vault();
    let vault_start = e.bal(&vault);
    assert_eq!(vault_start, e.rent0());

    let amount = 2 * SOL;
    let (p, cs, _) = e.lock_native(amount, 1);
    let c = e.claimer.insecure_clone();
    let before = e.bal(&c.pubkey());
    let ix = e.claim_ix(p, cs, vault);
    e.send(&[ix], &c).unwrap();
    assert_eq!(e.bal(&c.pubkey()), before + amount - pf(amount) - TX_FEE, "claimer: amount less fee");
    assert_eq!(e.bal(&vault), vault_start + pf(amount), "fee vault holds the fee");
    assert_eq!(e.bal(&p), 0, "swap closed");
}

#[test]
fn claim_fails_until_the_fee_vault_is_open_and_refuses_another_account() {
    let mut e = setup();
    let (p, cs, _) = e.lock_native(SOL, 1);
    let c = e.claimer.insecure_clone();
    let vault = e.fee_vault();
    let ix = e.claim_ix(p, cs, vault);
    assert!(e.send(&[ix], &c).is_err(), "no vault yet");
    let ix = e.claim_ix(p, cs, c.pubkey());
    assert!(e.send(&[ix], &c).is_err(), "claimer's own account as the fee vault");
    let ix = e.init_fee_vault_ix(&c.pubkey());
    e.send(&[ix], &c).unwrap();
    let ix = e.claim_ix(p, cs, vault);
    e.send(&[ix], &c).unwrap();
}

#[test]
fn opening_the_fee_vault_survives_lamports_sent_there_first_and_happens_once() {
    let mut e = setup();
    let s = e.stranger.insecure_clone();
    let vault = e.fee_vault();
    // A griefer sends lamports to the vault address before it is opened
    e.send(&[system_instruction::transfer(&s.pubkey(), &vault, 1_000)], &s).unwrap();
    let ix = e.init_fee_vault_ix(&s.pubkey());
    e.send(&[ix], &s).unwrap();
    let acct = e.svm.get_account(&vault).unwrap();
    assert_eq!(acct.owner, e.pid);
    assert_eq!(acct.lamports, e.rent0());
    let ix = e.init_fee_vault_ix(&s.pubkey());
    assert!(e.send(&[ix], &s).is_err(), "second open");
}

#[test]
fn refund_returns_everything_with_no_fee() {
    let mut e = setup();
    let s = e.stranger.insecure_clone();
    let ix = e.init_fee_vault_ix(&s.pubkey());
    e.send(&[ix], &s).unwrap();
    let o = e.owner.insecure_clone();
    let before = e.bal(&o.pubkey());
    let amount = 3 * SOL;
    let (_cs, cc) = secret_pair(7);
    let (rs, rc) = secret_pair(9);
    let p = e.swap_pda(&cc, &rc, amount, 5);
    let mut data = vec![0u8]; data.extend_from_slice(&cc); data.extend_from_slice(&rc);
    for v in [100u64, 100, amount, 5] { data.extend_from_slice(&v.to_le_bytes()); }
    let new_ix = Instruction { program_id: e.pid, data, accounts: vec![
        AccountMeta::new(o.pubkey(), true), AccountMeta::new_readonly(e.claimer.pubkey(), false),
        AccountMeta::new(p, false), AccountMeta::new_readonly(system_program::id(), false)] };
    e.send(&[new_ix], &o).unwrap();
    let ix = e.refund_ix(p, rs);
    e.send(&[ix], &o).unwrap();
    assert_eq!(e.bal(&o.pubkey()), before - 2 * TX_FEE, "owner whole again, less two tx fees");
    assert_eq!(e.bal(&e.fee_vault()), e.rent0(), "no fee");
}

#[test]
fn relayed_claim_pays_protocol_fee_relay_fee_and_claimer_the_rest() {
    let mut e = setup();
    let s = e.stranger.insecure_clone();
    let ix = e.init_fee_vault_ix(&s.pubkey());
    e.send(&[ix], &s).unwrap();
    let amount = SOL;
    let (p, cs, _) = e.lock_native(amount, 1);
    let r = e.relayer.insecure_clone();

    // The relay fee can take at most what the protocol fee leaves
    let too_much = amount - pf(amount) + 1;
    let ixs = [e.relay_auth(p, too_much), e.relayed_claim_ix(p, cs, too_much)];
    assert!(e.send(&ixs, &r).is_err(), "relay fee above amount - protocol fee");

    let relay_fee = 10_000_000; // 0.01 SOL
    let (claimer_before, relayer_before) = (e.bal(&e.claimer.pubkey()), e.bal(&r.pubkey()));
    let ixs = [e.relay_auth(p, relay_fee), e.relayed_claim_ix(p, cs, relay_fee)];
    e.send(&ixs, &r).unwrap();
    assert_eq!(e.bal(&e.claimer.pubkey()), claimer_before + amount - pf(amount) - relay_fee);
    // The relayer pays two signature fees: its own, and the claimer's Ed25519 authorization
    assert_eq!(e.bal(&r.pubkey()), relayer_before + relay_fee - 2 * TX_FEE);
    assert_eq!(e.bal(&e.fee_vault()), e.rent0() + pf(amount));
}

#[test]
fn withdraw_sends_sol_fees_to_the_treasury_only_and_keeps_the_vault_open() {
    let mut e = setup();
    let s = e.stranger.insecure_clone();
    let ix = e.init_fee_vault_ix(&s.pubkey());
    e.send(&[ix], &s).unwrap();
    let ix = e.withdraw_ix(&TREASURY);
    assert!(e.send(&[ix], &s).is_err(), "nothing to withdraw yet");
    let mut total = 0;
    for (nonce, amount) in [(1u64, SOL), (2, 5 * SOL)] {
        let (p, cs, _) = e.lock_native(amount, nonce);
        let c = e.claimer.insecure_clone();
        let ix = e.claim_ix(p, cs, e.fee_vault());
        e.send(&[ix], &c).unwrap();
        total += pf(amount);
    }
    let ix = e.withdraw_ix(&s.pubkey());
    assert!(e.send(&[ix], &s).is_err(), "to an account that is not the treasury");

    // The treasury account need not exist yet: the fees are well above its rent minimum
    let treasury_before = e.bal(&TREASURY);
    let ix = e.withdraw_ix(&TREASURY);
    e.send(&[ix], &s).unwrap(); // a stranger may send it
    assert_eq!(e.bal(&TREASURY), treasury_before + total);
    assert_eq!(e.bal(&e.fee_vault()), e.rent0(), "vault keeps its rent, stays open");
    let ix = e.withdraw_ix(&TREASURY);
    assert!(e.send(&[ix], &s).is_err(), "nothing left");

    // Fees accrue again after a withdrawal
    let (p, cs, _) = e.lock_native(SOL, 3);
    let c = e.claimer.insecure_clone();
    let ix = e.claim_ix(p, cs, e.fee_vault());
    e.send(&[ix], &c).unwrap();
    assert_eq!(e.bal(&e.fee_vault()), e.rent0() + pf(SOL));
}

// ------------------------------------------------------------------------------- SPL tokens

#[test]
fn spl_claim_keeps_the_fee_in_the_token_fee_vault_and_withdraws_it_to_the_treasury() {
    let mut e = setup();
    let s = e.stranger.insecure_clone();
    let mint = e.make_mint();
    let owner_tok = e.make_token_acc(mint, e.owner.pubkey(), 10_000_000_000);
    let claimer_tok = e.make_token_acc(mint, e.claimer.pubkey(), 0);
    let amount = 500_000_000u64; // 500 USDT
    let (p, vault, cs, _) = e.lock_spl(mint, owner_tok, amount, 1);
    let c = e.claimer.insecure_clone();

    let ix = e.claim_spl_ix(p, vault, mint, claimer_tok, cs);
    assert!(e.send(&[ix], &c).is_err(), "token fee vault not open yet");
    let ix = e.init_token_fee_vault_ix(&s.pubkey(), &mint);
    e.send(&[ix], &s).unwrap();
    let ix = e.init_token_fee_vault_ix(&s.pubkey(), &mint);
    assert!(e.send(&[ix], &s).is_err(), "second open");

    let ix = e.claim_spl_ix(p, vault, mint, claimer_tok, cs);
    e.send(&[ix], &c).unwrap();
    let fv = e.token_fee_vault(&mint);
    assert_eq!(e.tokens(&claimer_tok), amount - pf(amount), "claimer: amount less fee");
    assert_eq!(e.tokens(&fv), pf(amount), "1.5 USDT kept");
    assert!(e.svm.get_account(&vault).map(|a| a.lamports == 0).unwrap_or(true), "swap vault closed");

    let wrong = e.make_token_acc(mint, s.pubkey(), 0);
    let ix = e.withdraw_spl_ix(&mint, &wrong);
    assert!(e.send(&[ix], &s).is_err(), "to a token account the treasury does not own");
    let treasury_tok = e.make_token_acc(mint, TREASURY, 0);
    let ix = e.withdraw_spl_ix(&mint, &treasury_tok);
    e.send(&[ix], &s).unwrap();
    assert_eq!(e.tokens(&treasury_tok), pf(amount));
    assert_eq!(e.tokens(&fv), 0);
    let ix = e.withdraw_spl_ix(&mint, &treasury_tok);
    assert!(e.send(&[ix], &s).is_err(), "nothing left");
}

#[test]
fn spl_refund_returns_every_token() {
    let mut e = setup();
    let s = e.stranger.insecure_clone();
    let mint = e.make_mint();
    let ix = e.init_token_fee_vault_ix(&s.pubkey(), &mint);
    e.send(&[ix], &s).unwrap();
    let owner_tok = e.make_token_acc(mint, e.owner.pubkey(), 1_000_000_000);
    let (p, vault, _, rs) = e.lock_spl(mint, owner_tok, 400_000_000, 1);
    let mut data = vec![6u8]; data.extend_from_slice(&rs);
    let refund = Instruction { program_id: e.pid, data, accounts: vec![
        AccountMeta::new(e.owner.pubkey(), true), AccountMeta::new(p, false),
        AccountMeta::new(owner_tok, false), AccountMeta::new(vault, false),
        AccountMeta::new_readonly(mint, false), AccountMeta::new_readonly(spl_token::id(), false)] };
    let o = e.owner.insecure_clone();
    // The swap is ready, so the owner refunds from timeout2 (start + 200 s)
    let mut clock: solana_sdk::clock::Clock = e.svm.get_sysvar();
    clock.unix_timestamp += 300;
    e.svm.set_sysvar(&clock);
    e.send(&[refund], &o).unwrap();
    assert_eq!(e.tokens(&owner_tok), 1_000_000_000);
    assert_eq!(e.tokens(&e.token_fee_vault(&mint)), 0);
}

#[test]
fn spl_relayed_claim_pays_protocol_fee_relay_fee_and_claimer_the_rest() {
    let mut e = setup();
    let s = e.stranger.insecure_clone();
    let mint = e.make_mint();
    let ix = e.init_token_fee_vault_ix(&s.pubkey(), &mint);
    e.send(&[ix], &s).unwrap();
    let owner_tok = e.make_token_acc(mint, e.owner.pubkey(), 1_000_000_000);
    let claimer_tok = e.make_token_acc(mint, e.claimer.pubkey(), 0);
    let relayer_tok = e.make_token_acc(mint, e.relayer.pubkey(), 0);
    let amount = 500_000_000u64;
    let relay_fee = 2_000_000u64; // 2 USDT
    let (p, vault, cs, _) = e.lock_spl(mint, owner_tok, amount, 1);
    let mut data = vec![8u8]; data.extend_from_slice(&cs); data.extend_from_slice(&relay_fee.to_le_bytes());
    let claim = Instruction { program_id: e.pid, data, accounts: vec![
        AccountMeta::new(e.relayer.pubkey(), true), AccountMeta::new(p, false),
        AccountMeta::new(claimer_tok, false), AccountMeta::new(relayer_tok, false),
        AccountMeta::new(vault, false), AccountMeta::new(e.owner.pubkey(), false),
        AccountMeta::new_readonly(mint, false), AccountMeta::new_readonly(spl_token::id(), false),
        AccountMeta::new_readonly(solana_sdk::sysvar::instructions::id(), false),
        AccountMeta::new(e.token_fee_vault(&mint), false)] };
    let r = e.relayer.insecure_clone();
    let ixs = [e.relay_auth(p, relay_fee), claim];
    e.send(&ixs, &r).unwrap();
    assert_eq!(e.tokens(&claimer_tok), amount - pf(amount) - relay_fee);
    assert_eq!(e.tokens(&relayer_tok), relay_fee);
    assert_eq!(e.tokens(&e.token_fee_vault(&mint)), pf(amount));
}

#[test]
fn a_swap_too_small_for_a_fee_pays_none() {
    let mut e = setup();
    let s = e.stranger.insecure_clone();
    let ix = e.init_fee_vault_ix(&s.pubkey());
    e.send(&[ix], &s).unwrap();
    let (p, cs, _) = e.lock_native(333, 1); // 333 * 30 / 10000 rounds to 0
    let c = e.claimer.insecure_clone();
    let before = e.bal(&c.pubkey());
    let ix = e.claim_ix(p, cs, e.fee_vault());
    e.send(&[ix], &c).unwrap();
    assert_eq!(e.bal(&c.pubkey()), before + 333 - TX_FEE);
    assert_eq!(e.bal(&e.fee_vault()), e.rent0());
}
