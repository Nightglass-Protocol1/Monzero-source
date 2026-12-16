//! Two attacks reported by Kickpy on 2026-12-14, against both program versions (LiteSVM):
//!  - SOL-01: a relayed claim whose Ed25519 instruction shows the claimer's key to our program but
//!    points the Ed25519 program at another instruction, so anybody's signature passed as the
//!    claimer's and the sender could take the whole escrow as its "fee".
//!  - SOL-02: one token unit sent to a swap's vault made closing it fail, so the swap could never be
//!    claimed or refunded.
use curve25519_dalek::{edwards::EdwardsPoint, scalar::Scalar};
use litesvm::LiteSVM;
use solana_program::program_option::COption;
use solana_sdk::{
    account::Account, clock::Clock, compute_budget::ComputeBudgetInstruction, instruction::{AccountMeta, Instruction},
    program_pack::Pack, pubkey::Pubkey, signature::{Keypair, Signer}, system_program, transaction::Transaction,
};
use spl_token::state::{Account as TokenAccount, AccountState, Mint};

const SOL: u64 = 1_000_000_000;
const AMOUNT: u64 = 1_000_000;
const PREFIX: &[u8] = b"monzero-sol-relay-v1";
const V1: &str = concat!(env!("CARGO_MANIFEST_DIR"), "/../program/target/deploy/monzero_sol_swap.so");
const V2: &str = concat!(env!("CARGO_MANIFEST_DIR"), "/../program-v2/target/deploy/monzero_sol_swap_v2.so");
/// Version 2 keeps 0.3% of a claim
fn protocol_fee(v2: bool) -> u64 { if v2 { AMOUNT * 30 / 10_000 } else { 0 } }

fn pair(seed: u8) -> ([u8; 32], [u8; 32]) {
    let mut sb = [seed; 32]; sb[31] = 0;
    let s = Scalar::from_bytes_mod_order(sb);
    (s.to_bytes(), EdwardsPoint::mul_base(&s).compress().to_bytes())
}

/// [signature, its instruction, key, its instruction, message, its length, its instruction]
fn ed25519(fields: [u16; 7], count: u8, parts: &[&[u8]]) -> Instruction {
    let mut data = vec![count, 0];
    for f in fields { data.extend_from_slice(&f.to_le_bytes()); }
    for p in parts { data.extend_from_slice(p); }
    Instruction { program_id: solana_sdk::ed25519_program::id(), accounts: vec![], data }
}
const HERE: u16 = u16::MAX;
fn honest(key: &Pubkey, sig: &[u8], msg: &[u8]) -> Instruction {
    ed25519([16, HERE, 80, HERE, 112, msg.len() as u16, HERE], 1, &[sig, key.as_ref(), msg])
}

struct Env { svm: LiteSVM, pid: Pubkey, v2: bool, owner: Keypair, claimer: Keypair, thief: Keypair,
    mint: Pubkey, owner_tok: Pubkey, claimer_tok: Pubkey, thief_tok: Pubkey }

impl Env {
    fn new(v2: bool) -> Env {
        let mut svm = LiteSVM::new();
        let pid = Pubkey::new_unique();
        svm.add_program_from_file(pid, if v2 { V2 } else { V1 }).unwrap();
        let (owner, claimer, thief) = (Keypair::new(), Keypair::new(), Keypair::new());
        for k in [&owner, &claimer, &thief] { svm.airdrop(&k.pubkey(), 10 * SOL).unwrap(); }
        let mint = Pubkey::new_unique();
        let mut d = vec![0u8; Mint::LEN];
        Mint::pack(Mint { mint_authority: COption::None, supply: 0, decimals: 6, is_initialized: true, freeze_authority: COption::None }, &mut d).unwrap();
        let lamports = svm.minimum_balance_for_rent_exemption(Mint::LEN);
        svm.set_account(mint, Account { lamports, data: d, owner: spl_token::id(), executable: false, rent_epoch: 0 }).unwrap();
        let mut e = Env { svm, pid, v2, owner, claimer, thief, mint, owner_tok: mint, claimer_tok: mint, thief_tok: mint };
        e.owner_tok = e.token_account(e.owner.pubkey(), 10 * AMOUNT);
        e.claimer_tok = e.token_account(e.claimer.pubkey(), 0);
        e.thief_tok = e.token_account(e.thief.pubkey(), 5);
        if v2 {
            let payer = e.owner.pubkey();
            let open = Instruction { program_id: pid, data: vec![9], accounts: vec![AccountMeta::new(payer, true),
                AccountMeta::new(e.fees(), false), AccountMeta::new_readonly(system_program::id(), false)] };
            let open_spl = Instruction { program_id: pid, data: vec![10], accounts: vec![AccountMeta::new(payer, true),
                AccountMeta::new(e.token_fees(), false), AccountMeta::new_readonly(e.fees(), false), AccountMeta::new_readonly(mint, false),
                AccountMeta::new_readonly(spl_token::id(), false), AccountMeta::new_readonly(system_program::id(), false)] };
            let k = e.owner.insecure_clone();
            e.send(&[open, open_spl], &k).unwrap();
        }
        e
    }
    fn token_account(&mut self, owner: Pubkey, amount: u64) -> Pubkey {
        let key = Pubkey::new_unique();
        let mut data = vec![0u8; TokenAccount::LEN];
        TokenAccount::pack(TokenAccount { mint: self.mint, owner, amount, delegate: COption::None, state: AccountState::Initialized,
            is_native: COption::None, delegated_amount: 0, close_authority: COption::None }, &mut data).unwrap();
        let lamports = self.svm.minimum_balance_for_rent_exemption(TokenAccount::LEN);
        self.svm.set_account(key, Account { lamports, data, owner: spl_token::id(), executable: false, rent_epoch: 0 }).unwrap();
        key
    }
    fn send(&mut self, ixs: &[Instruction], who: &Keypair) -> Result<(), String> {
        self.svm.expire_blockhash();
        let mut all = vec![ComputeBudgetInstruction::set_compute_unit_limit(400_000)];
        all.extend_from_slice(ixs);
        let tx = Transaction::new_signed_with_payer(&all, Some(&who.pubkey()), &[who], self.svm.latest_blockhash());
        self.svm.send_transaction(tx).map(|_| ()).map_err(|e| format!("{:?}", e.err))
    }
    fn fees(&self) -> Pubkey { Pubkey::find_program_address(&[b"fees"], &self.pid).0 }
    fn token_fees(&self) -> Pubkey { Pubkey::find_program_address(&[b"fees", self.mint.as_ref()], &self.pid).0 }
    fn vault(&self, swap: &Pubkey) -> Pubkey { Pubkey::find_program_address(&[b"vault", swap.as_ref()], &self.pid).0 }
    fn tokens(&self, k: &Pubkey) -> u64 { TokenAccount::unpack(&self.svm.get_account(k).unwrap().data).unwrap().amount }
    fn closed(&self, k: &Pubkey) -> bool { self.svm.get_account(k).map(|a| a.lamports == 0).unwrap_or(true) }

    /// Locks and confirms a swap (claim secret 7, refund secret 9)
    fn lock(&mut self, spl: bool) -> Pubkey {
        let ((_, cc), (_, rc)) = (pair(7), pair(9));
        let (o, c, nonce) = (self.owner.pubkey(), self.claimer.pubkey(), 1u64);
        let swap = Pubkey::find_program_address(&[b"swap", o.as_ref(), c.as_ref(), &cc, &rc, &AMOUNT.to_le_bytes(), &nonce.to_le_bytes()], &self.pid).0;
        let mut data = vec![if spl { 4u8 } else { 0 }];
        for p in [&cc[..], &rc, &100u64.to_le_bytes(), &100u64.to_le_bytes(), &AMOUNT.to_le_bytes(), &nonce.to_le_bytes()] { data.extend_from_slice(p); }
        let mut accounts = vec![AccountMeta::new(o, true), AccountMeta::new_readonly(c, false), AccountMeta::new(swap, false)];
        if spl {
            accounts.extend([AccountMeta::new_readonly(self.mint, false), AccountMeta::new(self.owner_tok, false),
                AccountMeta::new(self.vault(&swap), false), AccountMeta::new_readonly(spl_token::id(), false)]);
        }
        accounts.push(AccountMeta::new_readonly(system_program::id(), false));
        let new = Instruction { program_id: self.pid, data, accounts };
        let ready = Instruction { program_id: self.pid, data: vec![1], accounts: vec![AccountMeta::new(o, true), AccountMeta::new(swap, false)] };
        let k = self.owner.insecure_clone();
        self.send(&[new, ready], &k).unwrap();
        swap
    }
    /// The thief's relayed claim of a swap
    fn relayed(&self, swap: Pubkey, spl: bool, fee: u64) -> Instruction {
        let mut data = vec![if spl { 8u8 } else { 7 }];
        data.extend_from_slice(&pair(7).0); data.extend_from_slice(&fee.to_le_bytes());
        let mut accounts = vec![AccountMeta::new(self.thief.pubkey(), true), AccountMeta::new(swap, false)];
        let ro = AccountMeta::new_readonly;
        if spl {
            accounts.extend([AccountMeta::new(self.claimer_tok, false), AccountMeta::new(self.thief_tok, false), AccountMeta::new(self.vault(&swap), false),
                AccountMeta::new(self.owner.pubkey(), false), ro(self.mint, false), ro(spl_token::id(), false), ro(solana_sdk::sysvar::instructions::id(), false)]);
            if self.v2 { accounts.push(AccountMeta::new(self.token_fees(), false)); }
        } else {
            accounts.extend([AccountMeta::new(self.claimer.pubkey(), false), AccountMeta::new(self.owner.pubkey(), false), ro(solana_sdk::sysvar::instructions::id(), false)]);
            if self.v2 { accounts.push(AccountMeta::new(self.fees(), false)); }
        }
        Instruction { program_id: self.pid, data, accounts }
    }
    fn message(&self, swap: &Pubkey, fee: u64) -> Vec<u8> {
        [PREFIX, swap.as_ref(), &fee.to_le_bytes(), self.thief.pubkey().as_ref()].concat()
    }
    fn settle_spl(&self, swap: Pubkey, claim: bool) -> Instruction {
        let ro = AccountMeta::new_readonly;
        let mut data = vec![if claim { 5u8 } else { 6 }];
        data.extend_from_slice(&pair(if claim { 7 } else { 9 }).0);
        let mut accounts = if claim {
            vec![AccountMeta::new(self.claimer.pubkey(), true), AccountMeta::new(swap, false), AccountMeta::new(self.claimer_tok, false),
                AccountMeta::new(self.vault(&swap), false), AccountMeta::new(self.owner.pubkey(), false)]
        } else {
            vec![AccountMeta::new(self.owner.pubkey(), true), AccountMeta::new(swap, false), AccountMeta::new(self.owner_tok, false), AccountMeta::new(self.vault(&swap), false)]
        };
        accounts.extend([ro(self.mint, false), ro(spl_token::id(), false)]);
        if claim && self.v2 { accounts.push(AccountMeta::new(self.token_fees(), false)); }
        Instruction { program_id: self.pid, data, accounts }
    }
    fn dust(&mut self, swap: &Pubkey, units: u64) {
        let ix = spl_token::instruction::transfer_checked(&spl_token::id(), &self.thief_tok, &self.mint, &self.vault(swap), &self.thief.pubkey(), &[], units, 6).unwrap();
        let k = self.thief.insecure_clone();
        self.send(&[ix], &k).unwrap();
    }
}

/// Every way to show the claimer's key while the Ed25519 program checks something else. The compute
/// budget instruction is number 0, so the thief's own valid signature is number 1.
fn forged(thief: &Keypair, claimer: &Pubkey, msg: &[u8]) -> Vec<(&'static str, Vec<Instruction>)> {
    let sig = thief.sign_message(msg);
    let (sig, me, len) = (sig.as_ref().to_vec(), thief.pubkey(), msg.len() as u16);
    let real = honest(&me, &sig, msg);
    let show = |f: [u16; 7]| ed25519(f, 1, &[&sig, claimer.as_ref(), msg]);
    vec![
        ("all three elsewhere", vec![real.clone(), show([16, 1, 80, 1, 112, len, 1])]),
        ("only the key elsewhere", vec![real.clone(), show([16, HERE, 80, 1, 112, len, HERE])]),
        ("key and signature elsewhere", vec![real.clone(), show([16, 1, 80, 1, 112, len, HERE])]),
        ("no signature checked", vec![ed25519([16, HERE, 80, HERE, 112, len, HERE], 0, &[&sig, claimer.as_ref(), msg])]),
        ("the thief's own signature", vec![real]),
    ]
}

#[test]
fn nobody_can_pass_their_own_signature_as_the_claimers() {
    for v2 in [false, true] { for spl in [false, true] {
        let fee = AMOUNT - protocol_fee(v2);   // everything the claimer would get
        let mut e = Env::new(v2);
        let swap = e.lock(spl);
        let thief = e.thief.insecure_clone();
        let msg = e.message(&swap, fee);
        for (name, mut ixs) in forged(&thief, &e.claimer.pubkey(), &msg) {
            ixs.push(e.relayed(swap, spl, fee));
            assert!(e.send(&ixs, &thief).is_err(), "v2={v2} spl={spl}: escrow stolen with {name}");
        }
        assert!(!e.closed(&swap));
        // The claimer's own signature still works
        let sig = e.claimer.sign_message(&msg);
        let ok = [honest(&e.claimer.pubkey(), sig.as_ref(), &msg), e.relayed(swap, spl, fee)];
        e.send(&ok, &thief).unwrap();
        assert!(e.closed(&swap), "v2={v2} spl={spl}");
    }}
}

#[test]
fn tokens_sent_to_the_vault_do_not_block_a_claim() {
    for v2 in [false, true] {
        let mut e = Env::new(v2);
        let swap = e.lock(true);
        e.dust(&swap, 1);
        let (ix, k) = (e.settle_spl(swap, true), e.claimer.insecure_clone());
        e.send(&[ix], &k).unwrap_or_else(|x| panic!("v2={v2}: {x}"));
        assert_eq!(e.tokens(&e.claimer_tok), AMOUNT - protocol_fee(v2) + 1);
        if v2 { assert_eq!(e.tokens(&e.token_fees()), protocol_fee(true)); }
        assert!(e.closed(&swap) && e.closed(&e.vault(&swap)));
    }
}

#[test]
fn tokens_sent_to_the_vault_do_not_block_a_refund() {
    for v2 in [false, true] {
        let mut e = Env::new(v2);
        let swap = e.lock(true);
        e.dust(&swap, 3);
        let mut c: Clock = e.svm.get_sysvar();
        c.unix_timestamp += 300;
        e.svm.set_sysvar(&c);
        let (ix, k) = (e.settle_spl(swap, false), e.owner.insecure_clone());
        e.send(&[ix], &k).unwrap_or_else(|x| panic!("v2={v2}: {x}"));
        assert_eq!(e.tokens(&e.owner_tok), 10 * AMOUNT + 3);
        assert!(e.closed(&swap) && e.closed(&e.vault(&swap)));
    }
}

#[test]
fn tokens_sent_to_the_vault_do_not_block_a_relayed_claim() {
    for v2 in [false, true] {
        let mut e = Env::new(v2);
        let swap = e.lock(true);
        e.dust(&swap, 1);
        let (fee, thief) = (2_000, e.thief.insecure_clone());
        let msg = e.message(&swap, fee);
        let sig = e.claimer.sign_message(&msg);
        let ixs = [honest(&e.claimer.pubkey(), sig.as_ref(), &msg), e.relayed(swap, true, fee)];
        e.send(&ixs, &thief).unwrap_or_else(|x| panic!("v2={v2}: {x}"));
        assert_eq!(e.tokens(&e.claimer_tok), AMOUNT - protocol_fee(v2) - fee + 1);
        assert_eq!(e.tokens(&e.thief_tok), 5 - 1 + fee, "the relay gets its fee, not the extra");
        assert!(e.closed(&swap) && e.closed(&e.vault(&swap)));
    }
}
