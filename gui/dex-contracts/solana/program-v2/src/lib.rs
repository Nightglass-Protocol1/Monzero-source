//! Monzero XMZ<->Solana atomic-swap program, version 2: with a protocol fee.
//!
//! Version 2 keeps `FEE_BPS` of a swap's amount on every successful claim, in a program-owned
//! fee vault (one for SOL, one token account per mint). A refund returns the whole amount.
//! `WithdrawFees` / `WithdrawFeesSpl` move the vaults to `TREASURY` only; anyone may send
//! them. The treasury and the fee are compiled in (src/treasury.rs): no instruction changes
//! them. The vaults are opened once per program (and per mint) with `InitFeeVault(Spl)`;
//! claims fail until the swap's vault is open. See DEX_PROTOCOL_FEE_V2.md.
//!
//!
//! Mirrors the proven EVM/BTC design: a swap moves through New (lock) -> SetReady ->
//! Claim / Refund, each party revealing an ed25519 secret at the right time, bounded by
//! two timelocks. All funds-critical checks live in the host-tested `swap-logic` crate;
//! this program is the thin on-chain wrapper that adds the PDA escrow + lamport moves.
//!
//! Non-custodial like the EVM contract: the escrow is a program-derived account, there is
//! no admin/owner/upgrade authority in the logic, and settlement is deterministic.
//! SPL-token (USDC/USDT) support is a follow-up layer; this is the native-SOL core.
#![allow(unexpected_cfgs)]
use borsh::{BorshDeserialize, BorshSerialize};
use monzero_sol_swap_logic as logic;
use solana_curve25519::edwards::{multiply_edwards, PodEdwardsPoint};
use solana_curve25519::scalar::PodScalar;
use solana_program::{
    account_info::{next_account_info, AccountInfo},
    entrypoint,
    entrypoint::ProgramResult,
    msg,
    program::{invoke, invoke_signed},
    program_error::ProgramError,
    pubkey::Pubkey,
    rent::Rent,
    system_instruction,
    system_program,
    sysvar::{clock::Clock, Sysvar},
};

/// Persistent swap state, stored in the escrow PDA.
#[derive(BorshSerialize, BorshDeserialize, Clone, Debug)]
pub struct Swap {
    pub owner: Pubkey,            // locks the funds; can set_ready / refund
    pub claimer: Pubkey,         // receives the funds on claim
    pub claim_commitment: [u8; 32],  // ed25519 A = s_claim * B
    pub refund_commitment: [u8; 32], // ed25519 A = s_owner * B
    pub timeout1: u64,           // absolute unix time: cancel/claim boundary
    pub timeout2: u64,           // absolute unix time: refund boundary (> timeout1)
    pub amount: u64,             // native: lamports; spl: token base units
    pub stage: u8,               // 1=Pending 2=Ready 3=Completed
    pub bump: u8,                // swap PDA bump
    pub mint: Pubkey,            // spl mint (default = native SOL)
    pub kind: u8,                // 0 = native SOL, 1 = SPL token
    pub vault_bump: u8,          // spl vault PDA bump (0 for native)
    pub nonce: u64,              // kept so claim/refund can re-derive the PDA to sign
}
const SWAP_LEN: usize = 32 + 32 + 32 + 32 + 8 + 8 + 8 + 1 + 1 + 32 + 1 + 1 + 8; // 196

mod treasury;
pub use treasury::{FEE_BPS, TREASURY, TREASURY_IS_PLACEHOLDER};
const _: () = assert!(FEE_BPS <= logic::MAX_FEE_BPS, "FEE_BPS above the 1% cap");

/// Seed of the native fee vault (a program-owned account holding SOL fees), which is also the
/// authority of every token fee vault (seeds `FEES_SEED, mint`).
pub const FEES_SEED: &[u8] = b"fees";

fn stage_to_u8(s: logic::Stage) -> u8 { s as u8 }
fn stage_from_u8(v: u8) -> logic::Stage {
    match v { 1 => logic::Stage::Pending, 2 => logic::Stage::Ready, 3 => logic::Stage::Completed, _ => logic::Stage::Invalid }
}
fn map_err(_e: logic::SwapError) -> ProgramError { ProgramError::Custom(1) }

/// Compressed ed25519 basepoint (0x58 then 0x66*31) — the point the syscall multiplies by.
const BASEPOINT_BYTES: [u8; 32] = { let mut b = [0x66u8; 32]; b[0] = 0x58; b };

/// Verify an ed25519 secret commitment on-chain via the curve25519 syscall: `s*B == A`.
/// This matches the host-side dalek `commit()` (checked by the integration tests); dalek's
/// basepoint tables cannot run in BPF (4KB stack), so the syscall is the on-chain path.
fn verify_secret(secret: &[u8; 32], commitment: &[u8; 32]) -> bool {
    if secret == &[0u8; 32] { return false; }
    match multiply_edwards(&PodScalar(*secret), &PodEdwardsPoint(BASEPOINT_BYTES)) {
        Some(p) => &p.0 == commitment,
        None => false,
    }
}

#[derive(BorshSerialize, BorshDeserialize, Debug)]
pub enum Instruction {
    /// Lock `amount` lamports; timeouts are now+duration1 and now+duration1+duration2.
    New { claim_commitment: [u8; 32], refund_commitment: [u8; 32], duration1: u64, duration2: u64, amount: u64, nonce: u64 },
    SetReady,
    Claim { secret: [u8; 32] },
    Refund { secret: [u8; 32] },
    /// Lock `amount` base units of an SPL token into a PDA-owned vault.
    NewSpl { claim_commitment: [u8; 32], refund_commitment: [u8; 32], duration1: u64, duration2: u64, amount: u64, nonce: u64 },
    ClaimSpl { secret: [u8; 32] },
    RefundSpl { secret: [u8; 32] },
    /// Gasless claim: a relayer submits it and takes `fee`; the claimer authorized
    /// (swap, fee, relayer) via an Ed25519 instruction earlier in the same tx.
    ClaimRelayed { secret: [u8; 32], fee: u64 },
    /// Gasless SPL claim: same as ClaimRelayed, but the fee is paid to the relayer in the
    /// swapped token and the claimer receives `amount - fee` tokens.
    ClaimRelayedSpl { secret: [u8; 32], fee: u64 },
    /// Version 2: open the native fee vault (once per program). Anyone may pay for it.
    InitFeeVault,
    /// Version 2: open the token fee vault of a mint (once per mint). Anyone may pay for it.
    InitFeeVaultSpl,
    /// Version 2: send the SOL fees held (above the vault's rent) to TREASURY.
    WithdrawFees,
    /// Version 2: send a mint's token fees held to a token account owned by TREASURY.
    WithdrawFeesSpl,
}

entrypoint!(process);
pub fn process(program_id: &Pubkey, accounts: &[AccountInfo], data: &[u8]) -> ProgramResult {
    match Instruction::try_from_slice(data).map_err(|_| ProgramError::InvalidInstructionData)? {
        Instruction::New { claim_commitment, refund_commitment, duration1, duration2, amount, nonce } =>
            new_swap(program_id, accounts, claim_commitment, refund_commitment, duration1, duration2, amount, nonce),
        Instruction::SetReady => set_ready(program_id, accounts),
        Instruction::Claim { secret } => claim(program_id, accounts, secret),
        Instruction::Refund { secret } => refund(program_id, accounts, secret),
        Instruction::NewSpl { claim_commitment, refund_commitment, duration1, duration2, amount, nonce } =>
            spl::new_spl(program_id, accounts, claim_commitment, refund_commitment, duration1, duration2, amount, nonce),
        Instruction::ClaimSpl { secret } => spl::claim_spl(program_id, accounts, secret),
        Instruction::RefundSpl { secret } => spl::refund_spl(program_id, accounts, secret),
        Instruction::ClaimRelayed { secret, fee } => claim_relayed(program_id, accounts, secret, fee),
        Instruction::ClaimRelayedSpl { secret, fee } => spl::claim_relayed_spl(program_id, accounts, secret, fee),
        Instruction::InitFeeVault => init_fee_vault(program_id, accounts),
        Instruction::InitFeeVaultSpl => spl::init_fee_vault_spl(program_id, accounts),
        Instruction::WithdrawFees => withdraw_fees(program_id, accounts),
        Instruction::WithdrawFeesSpl => spl::withdraw_fees_spl(program_id, accounts),
    }
}

/// Domain tag for the relayer authorization the claimer signs (prevents cross-protocol reuse).
const RELAY_PREFIX: &[u8] = b"monzero-sol-relay-v1";

/// Gasless native-SOL claim. A relayer is the fee payer + signer; the claimer is NOT a
/// signer here — instead they authorized (swap, fee, relayer) with an Ed25519 instruction
/// placed just before this one, which the Ed25519 native program already verified. We
/// introspect it to confirm the pubkey + message, then pay claimer (amount-fee) and relayer fee.
fn claim_relayed(program_id: &Pubkey, accounts: &[AccountInfo], secret: [u8; 32], fee: u64) -> ProgramResult {
    use solana_program::sysvar::instructions as ixs;
    let it = &mut accounts.iter();
    let relayer = next_account_info(it)?;     // signer, fee payer, receives `fee`
    let swap_ai = next_account_info(it)?;
    let claimer = next_account_info(it)?;     // receives amount - fee (NOT a signer)
    let owner = next_account_info(it)?;       // rent refund
    let instructions_ai = next_account_info(it)?;
    let fee_vault = next_account_info(it)?;   // v2: native fee vault (writable)
    let swap = load(program_id, swap_ai)?;
    if !relayer.is_signer { return Err(ProgramError::MissingRequiredSignature); }
    if swap.kind != 0 { return Err(ProgramError::InvalidAccountData); } // native SOL only
    check_fee_vault(program_id, fee_vault)?;
    if &swap.claimer != claimer.key || &swap.owner != owner.key { return Err(ProgramError::InvalidAccountData); }
    if instructions_ai.key != &ixs::ID { return Err(ProgramError::InvalidArgument); }

    let now = Clock::get()?.unix_timestamp as u64;
    let ok = verify_secret(&secret, &swap.claim_commitment);
    logic::check_claim(stage_from_u8(swap.stage), now, swap.timeout1, swap.timeout2, ok).map_err(map_err)?;
    logic::check_relay_fee_after_protocol(fee, swap.amount, FEE_BPS).map_err(map_err)?;
    verify_relay_auth(instructions_ai, swap_ai.key, &swap.claimer, fee, relayer.key)?;

    let kept = logic::protocol_fee(swap.amount, FEE_BPS);
    let to_claimer = swap.amount.checked_sub(kept).and_then(|v| v.checked_sub(fee)).ok_or(ProgramError::InsufficientFunds)?;
    let total = **swap_ai.lamports.borrow();
    let rent = total.checked_sub(swap.amount).ok_or(ProgramError::InsufficientFunds)?;
    **swap_ai.lamports.borrow_mut() = 0;
    **claimer.lamports.borrow_mut() = claimer.lamports().checked_add(to_claimer).ok_or(ProgramError::ArithmeticOverflow)?;
    if fee > 0 {
        **relayer.lamports.borrow_mut() = relayer.lamports().checked_add(fee).ok_or(ProgramError::ArithmeticOverflow)?;
    }
    if kept > 0 {
        **fee_vault.lamports.borrow_mut() = fee_vault.lamports().checked_add(kept).ok_or(ProgramError::ArithmeticOverflow)?;
    }
    if rent > 0 {
        **owner.lamports.borrow_mut() = owner.lamports().checked_add(rent).ok_or(ProgramError::ArithmeticOverflow)?;
    }
    for b in swap_ai.data.borrow_mut().iter_mut() { *b = 0; }
    msg!("monzero-sol: relayed claim, fee {}, protocol fee {}", fee, kept);
    solana_program::log::sol_log_data(&[b"claim_secret", &secret]);
    Ok(())
}

/// Confirm the Ed25519 instruction just before this one proves the claimer signed exactly
/// `RELAY_PREFIX || swap_pda || fee_le || relayer`. The Ed25519 program already checked the
/// signature (an invalid one fails the whole tx), so we only match pubkey + message.
fn verify_relay_auth(instructions_ai: &AccountInfo, swap_pda: &Pubkey, claimer: &Pubkey,
    fee: u64, relayer: &Pubkey) -> ProgramResult {
    use solana_program::sysvar::instructions as ixs;
    let cur = ixs::load_current_index_checked(instructions_ai)?;
    if cur == 0 { return Err(ProgramError::InvalidArgument); }
    let ed = ixs::load_instruction_at_checked((cur - 1) as usize, instructions_ai)?;
    if ed.program_id != solana_program::ed25519_program::ID { return Err(ProgramError::InvalidArgument); }
    let d = &ed.data;
    if d.len() < 16 || d[0] != 1 { return Err(ProgramError::InvalidArgument); }
    let rd16 = |o: usize| u16::from_le_bytes([d[o], d[o + 1]]) as usize;
    // The Ed25519 program takes the signature, the key and the message from the instructions these
    // three fields name. Only "this same instruction" will do: otherwise it checks other bytes than
    // the ones compared below, and anybody's signature would pass as the claimer's.
    const SAME_INSTRUCTION: usize = u16::MAX as usize;
    if rd16(4) != SAME_INSTRUCTION || rd16(8) != SAME_INSTRUCTION || rd16(14) != SAME_INSTRUCTION {
        return Err(ProgramError::InvalidArgument);
    }
    let (pk_off, msg_off, msg_size) = (rd16(6), rd16(10), rd16(12));
    if pk_off + 32 > d.len() || msg_off + msg_size > d.len() { return Err(ProgramError::InvalidArgument); }
    if &d[pk_off..pk_off + 32] != claimer.as_ref() { return Err(ProgramError::InvalidArgument); }
    let mut expected = Vec::with_capacity(RELAY_PREFIX.len() + 72);
    expected.extend_from_slice(RELAY_PREFIX);
    expected.extend_from_slice(swap_pda.as_ref());
    expected.extend_from_slice(&fee.to_le_bytes());
    expected.extend_from_slice(relayer.as_ref());
    if &d[msg_off..msg_off + msg_size] != expected.as_slice() { return Err(ProgramError::InvalidArgument); }
    Ok(())
}

fn pda_seeds<'a>(owner: &'a Pubkey, claimer: &'a Pubkey, cc: &'a [u8; 32], rc: &'a [u8; 32],
    amount_le: &'a [u8; 8], nonce_le: &'a [u8; 8]) -> [&'a [u8]; 7] {
    [b"swap", owner.as_ref(), claimer.as_ref(), cc, rc, amount_le, nonce_le]
}

#[allow(clippy::too_many_arguments)]
fn new_swap(program_id: &Pubkey, accounts: &[AccountInfo], cc: [u8; 32], rc: [u8; 32],
    dur1: u64, dur2: u64, amount: u64, nonce: u64) -> ProgramResult {
    let it = &mut accounts.iter();
    let owner = next_account_info(it)?;        // signer, payer
    let claimer = next_account_info(it)?;      // read-only
    let swap_ai = next_account_info(it)?;      // PDA to create (writable)
    let system = next_account_info(it)?;

    if !owner.is_signer { return Err(ProgramError::MissingRequiredSignature); }
    if system.key != &system_program::ID { return Err(ProgramError::IncorrectProgramId); }
    logic::check_new(amount, dur1, dur2).map_err(map_err)?;
    if !swap_ai.data_is_empty() { return Err(ProgramError::AccountAlreadyInitialized); }

    let amount_le = amount.to_le_bytes();
    let nonce_le = nonce.to_le_bytes();
    let seeds = pda_seeds(owner.key, claimer.key, &cc, &rc, &amount_le, &nonce_le);
    let (pda, bump) = Pubkey::find_program_address(&seeds, program_id);
    if &pda != swap_ai.key { return Err(ProgramError::InvalidSeeds); }

    let now = Clock::get()?.unix_timestamp as u64;
    let timeout1 = now.checked_add(dur1).ok_or(ProgramError::ArithmeticOverflow)?;
    let timeout2 = timeout1.checked_add(dur2).ok_or(ProgramError::ArithmeticOverflow)?;

    // Fund the escrow with rent + the swap amount, from the owner.
    let rent = Rent::get()?.minimum_balance(SWAP_LEN);
    let lamports = rent.checked_add(amount).ok_or(ProgramError::ArithmeticOverflow)?;
    let bump_arr = [bump];
    let signer: [&[u8]; 8] = [b"swap", owner.key.as_ref(), claimer.key.as_ref(), &cc, &rc, &amount_le, &nonce_le, &bump_arr];
    invoke_signed(
        &system_instruction::create_account(owner.key, swap_ai.key, lamports, SWAP_LEN as u64, program_id),
        &[owner.clone(), swap_ai.clone(), system.clone()],
        &[&signer],
    )?;

    let swap = Swap { owner: *owner.key, claimer: *claimer.key, claim_commitment: cc, refund_commitment: rc,
        timeout1, timeout2, amount, stage: stage_to_u8(logic::Stage::Pending), bump,
        mint: Pubkey::default(), kind: 0, vault_bump: 0, nonce };
    swap.serialize(&mut &mut swap_ai.data.borrow_mut()[..])?;
    msg!("monzero-sol: locked {} lamports, t1={} t2={}", amount, timeout1, timeout2);
    Ok(())
}

fn load(program_id: &Pubkey, swap_ai: &AccountInfo) -> Result<Swap, ProgramError> {
    if swap_ai.owner != program_id { return Err(ProgramError::IllegalOwner); }
    Swap::try_from_slice(&swap_ai.data.borrow()).map_err(|_| ProgramError::InvalidAccountData)
}

fn set_ready(program_id: &Pubkey, accounts: &[AccountInfo]) -> ProgramResult {
    let it = &mut accounts.iter();
    let owner = next_account_info(it)?;
    let swap_ai = next_account_info(it)?;
    if !owner.is_signer { return Err(ProgramError::MissingRequiredSignature); }
    let mut swap = load(program_id, swap_ai)?;
    if &swap.owner != owner.key { return Err(ProgramError::IllegalOwner); }
    let now = Clock::get()?.unix_timestamp as u64;
    logic::check_set_ready(stage_from_u8(swap.stage), now, swap.timeout1).map_err(map_err)?;
    swap.stage = stage_to_u8(logic::Stage::Ready);
    swap.serialize(&mut &mut swap_ai.data.borrow_mut()[..])?;
    msg!("monzero-sol: ready");
    Ok(())
}

fn claim(program_id: &Pubkey, accounts: &[AccountInfo], secret: [u8; 32]) -> ProgramResult {
    let it = &mut accounts.iter();
    let claimer = next_account_info(it)?;   // signer, receives `amount`
    let swap_ai = next_account_info(it)?;   // PDA (writable)
    let owner = next_account_info(it)?;     // receives the rent on close
    let fee_vault = next_account_info(it)?; // v2: native fee vault (writable)
    let swap = load(program_id, swap_ai)?;
    if !claimer.is_signer { return Err(ProgramError::MissingRequiredSignature); }
    if swap.kind != 0 { return Err(ProgramError::InvalidAccountData); } // native SOL only
    if &swap.claimer != claimer.key { return Err(ProgramError::InvalidAccountData); }
    if &swap.owner != owner.key { return Err(ProgramError::InvalidAccountData); }
    check_fee_vault(program_id, fee_vault)?;
    let now = Clock::get()?.unix_timestamp as u64;
    let ok = verify_secret(&secret, &swap.claim_commitment);
    logic::check_claim(stage_from_u8(swap.stage), now, swap.timeout1, swap.timeout2, ok).map_err(map_err)?;
    let kept = logic::protocol_fee(swap.amount, FEE_BPS);
    settle(swap_ai, swap.amount, claimer, owner, Some((fee_vault, kept)))?;
    // Reveal the secret in the logs (it is also in the tx), so the counterparty sees it.
    msg!("monzero-sol: claimed");
    solana_program::log::sol_log_data(&[b"claim_secret", &secret]);
    Ok(())
}

fn refund(program_id: &Pubkey, accounts: &[AccountInfo], secret: [u8; 32]) -> ProgramResult {
    let it = &mut accounts.iter();
    let owner = next_account_info(it)?;     // signer, receives amount + rent
    let swap_ai = next_account_info(it)?;
    let swap = load(program_id, swap_ai)?;
    if !owner.is_signer { return Err(ProgramError::MissingRequiredSignature); }
    if &swap.owner != owner.key { return Err(ProgramError::IllegalOwner); }
    let now = Clock::get()?.unix_timestamp as u64;
    let ok = verify_secret(&secret, &swap.refund_commitment);
    logic::check_refund(stage_from_u8(swap.stage), now, swap.timeout1, swap.timeout2, ok).map_err(map_err)?;
    // Everything (amount + rent) goes back to the owner; close the PDA.
    settle(swap_ai, swap.amount, owner, owner, None)?;
    msg!("monzero-sol: refunded");
    solana_program::log::sol_log_data(&[b"refund_secret", &secret]);
    Ok(())
}

/// Pay `amount` lamports to `recipient` (less `fee.1` to the fee vault `fee.0`, on a claim),
/// the remaining rent to `rent_to`, and close the PDA (zero its lamports + data). No CPI ->
/// no reentrancy; closing prevents replay.
fn settle(swap_ai: &AccountInfo, amount: u64, recipient: &AccountInfo, rent_to: &AccountInfo,
    fee: Option<(&AccountInfo, u64)>) -> ProgramResult {
    let total = **swap_ai.lamports.borrow();
    let rent = total.checked_sub(amount).ok_or(ProgramError::InsufficientFunds)?;
    let kept = fee.map_or(0, |f| f.1);
    let to_recipient = amount.checked_sub(kept).ok_or(ProgramError::InsufficientFunds)?;
    **swap_ai.lamports.borrow_mut() = 0;
    **recipient.lamports.borrow_mut() = recipient.lamports().checked_add(to_recipient).ok_or(ProgramError::ArithmeticOverflow)?;
    if let Some((vault, kept)) = fee {
        if kept > 0 {
            **vault.lamports.borrow_mut() = vault.lamports().checked_add(kept).ok_or(ProgramError::ArithmeticOverflow)?;
            msg!("monzero-sol: protocol fee {}", kept);
        }
    }
    if rent > 0 {
        **rent_to.lamports.borrow_mut() = rent_to.lamports().checked_add(rent).ok_or(ProgramError::ArithmeticOverflow)?;
    }
    // Wipe the data so the (now zero-lamport) account cannot be reused.
    let mut d = swap_ai.data.borrow_mut();
    for b in d.iter_mut() { *b = 0; }
    Ok(())
}

/// The native fee vault must be this program's `FEES_SEED` account, already opened.
fn check_fee_vault(program_id: &Pubkey, fee_vault: &AccountInfo) -> ProgramResult {
    let (pda, _) = Pubkey::find_program_address(&[FEES_SEED], program_id);
    if fee_vault.key != &pda { return Err(ProgramError::InvalidSeeds); }
    if fee_vault.owner != program_id { return Err(ProgramError::UninitializedAccount); }
    Ok(())
}

/// Turn the PDA `target` into an account of `space` bytes owned by `new_owner`, rent-exempt,
/// paid by `payer`. Unlike create_account this still works when someone has already sent
/// lamports to the address (which would otherwise block opening it for good).
fn open_pda<'a>(payer: &AccountInfo<'a>, target: &AccountInfo<'a>, system: &AccountInfo<'a>,
    space: usize, new_owner: &Pubkey, seeds: &[&[u8]]) -> ProgramResult {
    if !payer.is_signer { return Err(ProgramError::MissingRequiredSignature); }
    if system.key != &system_program::ID { return Err(ProgramError::IncorrectProgramId); }
    if target.owner != &system_program::ID || !target.data_is_empty() { return Err(ProgramError::AccountAlreadyInitialized); }
    let need = Rent::get()?.minimum_balance(space);
    let have = target.lamports();
    if have < need {
        invoke(&system_instruction::transfer(payer.key, target.key, need - have),
            &[payer.clone(), target.clone(), system.clone()])?;
    }
    if space > 0 {
        invoke_signed(&system_instruction::allocate(target.key, space as u64), &[target.clone(), system.clone()], &[seeds])?;
    }
    invoke_signed(&system_instruction::assign(target.key, new_owner), &[target.clone(), system.clone()], &[seeds])
}

/// Open the native fee vault. Accounts: payer (signer, writable), fee vault (writable), system.
fn init_fee_vault(program_id: &Pubkey, accounts: &[AccountInfo]) -> ProgramResult {
    let it = &mut accounts.iter();
    let payer = next_account_info(it)?;
    let fee_vault = next_account_info(it)?;
    let system = next_account_info(it)?;
    let (pda, bump) = Pubkey::find_program_address(&[FEES_SEED], program_id);
    if fee_vault.key != &pda { return Err(ProgramError::InvalidSeeds); }
    open_pda(payer, fee_vault, system, 0, program_id, &[FEES_SEED, &[bump]])?;
    msg!("monzero-sol: fee vault opened");
    Ok(())
}

/// Send the SOL fees held (everything above the vault's rent) to TREASURY. Anyone may send it.
/// Accounts: fee vault (writable), treasury (writable).
fn withdraw_fees(program_id: &Pubkey, accounts: &[AccountInfo]) -> ProgramResult {
    let it = &mut accounts.iter();
    let fee_vault = next_account_info(it)?;
    let treasury = next_account_info(it)?;
    check_fee_vault(program_id, fee_vault)?;
    if treasury.key != &TREASURY { return Err(ProgramError::InvalidArgument); }
    let keep = Rent::get()?.minimum_balance(fee_vault.data_len());
    let amount = fee_vault.lamports().saturating_sub(keep);
    if amount == 0 { return Err(ProgramError::InsufficientFunds); }
    **fee_vault.lamports.borrow_mut() = keep;
    **treasury.lamports.borrow_mut() = treasury.lamports().checked_add(amount).ok_or(ProgramError::ArithmeticOverflow)?;
    msg!("monzero-sol: {} lamports of fees to the treasury", amount);
    Ok(())
}

/// SPL-token swaps (USDC/USDT, classic SPL token program). The escrow is a token account
/// owned by the swap PDA; the funds-critical checks are the same `swap-logic` + syscall
/// secret verify as the native path — only the fund movement is a token-program CPI.
mod spl {
    use super::*;
    use solana_program::program::invoke;
    use solana_program::program_pack::Pack;
    use spl_token::state::{Account as TokenAccount, Mint};

    const VAULT_SEED: &[u8] = b"vault";

    fn mint_decimals(mint_ai: &AccountInfo) -> Result<u8, ProgramError> {
        Ok(Mint::unpack(&mint_ai.data.borrow()).map_err(|_| ProgramError::InvalidAccountData)?.decimals)
    }

    /// What the swap's own vault holds: at least the swap's amount. Anyone can send tokens to it, and
    /// an account that still holds some cannot be closed, so settling always empties it.
    fn vault_balance(swap: &Swap, swap_ai: &AccountInfo, vault_ai: &AccountInfo) -> Result<u64, ProgramError> {
        let vault = Pubkey::create_program_address(&[VAULT_SEED, swap_ai.key.as_ref(), &[swap.vault_bump]], swap_ai.owner)
            .map_err(|_| ProgramError::InvalidSeeds)?;
        if vault_ai.key != &vault { return Err(ProgramError::InvalidSeeds); }
        let held = TokenAccount::unpack(&vault_ai.data.borrow()).map_err(|_| ProgramError::InvalidAccountData)?.amount;
        if held < swap.amount { return Err(ProgramError::InsufficientFunds); }
        Ok(held)
    }

    #[allow(clippy::too_many_arguments)]
    pub fn new_spl(program_id: &Pubkey, accounts: &[AccountInfo], cc: [u8; 32], rc: [u8; 32],
        dur1: u64, dur2: u64, amount: u64, nonce: u64) -> ProgramResult {
        let it = &mut accounts.iter();
        let owner = next_account_info(it)?;        // signer, payer
        let claimer = next_account_info(it)?;      // readonly
        let swap_ai = next_account_info(it)?;      // state PDA (writable)
        let mint_ai = next_account_info(it)?;      // readonly
        let owner_token = next_account_info(it)?;  // source token account (writable)
        let vault_ai = next_account_info(it)?;     // vault PDA token account (writable)
        let token_prog = next_account_info(it)?;
        let system = next_account_info(it)?;

        if !owner.is_signer { return Err(ProgramError::MissingRequiredSignature); }
        if token_prog.key != &spl_token::ID { return Err(ProgramError::IncorrectProgramId); }
        if system.key != &system_program::ID { return Err(ProgramError::IncorrectProgramId); }
        logic::check_new(amount, dur1, dur2).map_err(map_err)?;
        if !swap_ai.data_is_empty() { return Err(ProgramError::AccountAlreadyInitialized); }

        let amount_le = amount.to_le_bytes();
        let nonce_le = nonce.to_le_bytes();
        let (pda, bump) = Pubkey::find_program_address(
            &pda_seeds(owner.key, claimer.key, &cc, &rc, &amount_le, &nonce_le), program_id);
        if &pda != swap_ai.key { return Err(ProgramError::InvalidSeeds); }
        let (vault_pda, vault_bump) = Pubkey::find_program_address(&[VAULT_SEED, swap_ai.key.as_ref()], program_id);
        if &vault_pda != vault_ai.key { return Err(ProgramError::InvalidSeeds); }

        let now = Clock::get()?.unix_timestamp as u64;
        let timeout1 = now.checked_add(dur1).ok_or(ProgramError::ArithmeticOverflow)?;
        let timeout2 = timeout1.checked_add(dur2).ok_or(ProgramError::ArithmeticOverflow)?;
        let rent = Rent::get()?;

        // State PDA.
        let bump_arr = [bump];
        let state_signer: [&[u8]; 8] = [b"swap", owner.key.as_ref(), claimer.key.as_ref(), &cc, &rc, &amount_le, &nonce_le, &bump_arr];
        invoke_signed(
            &system_instruction::create_account(owner.key, swap_ai.key, rent.minimum_balance(SWAP_LEN), SWAP_LEN as u64, program_id),
            &[owner.clone(), swap_ai.clone(), system.clone()], &[&state_signer])?;

        // Vault token account (owned by the token program; authority = swap PDA).
        let vbump_arr = [vault_bump];
        let vault_signer: [&[u8]; 3] = [VAULT_SEED, swap_ai.key.as_ref(), &vbump_arr];
        invoke_signed(
            &system_instruction::create_account(owner.key, vault_ai.key, rent.minimum_balance(TokenAccount::LEN), TokenAccount::LEN as u64, &spl_token::ID),
            &[owner.clone(), vault_ai.clone(), system.clone()], &[&vault_signer])?;
        invoke(&spl_token::instruction::initialize_account3(&spl_token::ID, vault_ai.key, mint_ai.key, swap_ai.key)?,
            &[vault_ai.clone(), mint_ai.clone(), token_prog.clone()])?;

        // Deposit owner -> vault.
        let decimals = mint_decimals(mint_ai)?;
        invoke(&spl_token::instruction::transfer_checked(&spl_token::ID, owner_token.key, mint_ai.key, vault_ai.key, owner.key, &[], amount, decimals)?,
            &[owner_token.clone(), mint_ai.clone(), vault_ai.clone(), owner.clone(), token_prog.clone()])?;

        let swap = Swap { owner: *owner.key, claimer: *claimer.key, claim_commitment: cc, refund_commitment: rc,
            timeout1, timeout2, amount, stage: stage_to_u8(logic::Stage::Pending), bump,
            mint: *mint_ai.key, kind: 1, vault_bump, nonce };
        swap.serialize(&mut &mut swap_ai.data.borrow_mut()[..])?;
        msg!("monzero-sol: locked {} spl units, t1={} t2={}", amount, timeout1, timeout2);
        Ok(())
    }

    pub fn claim_spl(program_id: &Pubkey, accounts: &[AccountInfo], secret: [u8; 32]) -> ProgramResult {
        let it = &mut accounts.iter();
        let claimer = next_account_info(it)?;       // signer
        let swap_ai = next_account_info(it)?;
        let claimer_token = next_account_info(it)?; // destination (writable)
        let vault_ai = next_account_info(it)?;
        let owner = next_account_info(it)?;         // rent refund (writable)
        let mint_ai = next_account_info(it)?;
        let token_prog = next_account_info(it)?;
        let fee_vault = next_account_info(it)?;     // v2: this mint's token fee vault (writable)
        let swap = load(program_id, swap_ai)?;
        if !claimer.is_signer { return Err(ProgramError::MissingRequiredSignature); }
        if token_prog.key != &spl_token::ID { return Err(ProgramError::IncorrectProgramId); }
        if swap.kind != 1 { return Err(ProgramError::InvalidAccountData); }
        if &swap.claimer != claimer.key || &swap.owner != owner.key || &swap.mint != mint_ai.key {
            return Err(ProgramError::InvalidAccountData);
        }
        let now = Clock::get()?.unix_timestamp as u64;
        let ok = verify_secret(&secret, &swap.claim_commitment);
        logic::check_claim(stage_from_u8(swap.stage), now, swap.timeout1, swap.timeout2, ok).map_err(map_err)?;
        check_token_fee_vault(program_id, fee_vault, mint_ai.key)?;
        let kept = logic::protocol_fee(swap.amount, FEE_BPS);
        settle_spl(&swap, swap_ai, vault_ai, mint_ai, claimer_token, owner, token_prog, Some((fee_vault, kept)))?;
        msg!("monzero-sol: spl claimed");
        solana_program::log::sol_log_data(&[b"claim_secret", &secret]);
        Ok(())
    }

    pub fn refund_spl(program_id: &Pubkey, accounts: &[AccountInfo], secret: [u8; 32]) -> ProgramResult {
        let it = &mut accounts.iter();
        let owner = next_account_info(it)?;        // signer, rent refund + destination
        let swap_ai = next_account_info(it)?;
        let owner_token = next_account_info(it)?;  // destination (writable)
        let vault_ai = next_account_info(it)?;
        let mint_ai = next_account_info(it)?;
        let token_prog = next_account_info(it)?;
        let swap = load(program_id, swap_ai)?;
        if !owner.is_signer { return Err(ProgramError::MissingRequiredSignature); }
        if token_prog.key != &spl_token::ID { return Err(ProgramError::IncorrectProgramId); }
        if swap.kind != 1 { return Err(ProgramError::InvalidAccountData); }
        if &swap.owner != owner.key || &swap.mint != mint_ai.key { return Err(ProgramError::InvalidAccountData); }
        let now = Clock::get()?.unix_timestamp as u64;
        let ok = verify_secret(&secret, &swap.refund_commitment);
        logic::check_refund(stage_from_u8(swap.stage), now, swap.timeout1, swap.timeout2, ok).map_err(map_err)?;
        settle_spl(&swap, swap_ai, vault_ai, mint_ai, owner_token, owner, token_prog, None)?;
        msg!("monzero-sol: spl refunded");
        solana_program::log::sol_log_data(&[b"refund_secret", &secret]);
        Ok(())
    }

    /// Move the whole vault to `dest_token` (less `fee.1` to the token fee vault `fee.0`, on a
    /// claim), close the vault + state (rent to `rent_to`). The swap PDA is the vault
    /// authority, so it signs via its seeds. No reentrancy on Solana; closing both accounts
    /// prevents replay.
    #[allow(clippy::too_many_arguments)]
    fn settle_spl<'a>(swap: &Swap, swap_ai: &AccountInfo<'a>, vault_ai: &AccountInfo<'a>, mint_ai: &AccountInfo<'a>,
        dest_token: &AccountInfo<'a>, rent_to: &AccountInfo<'a>, token_prog: &AccountInfo<'a>,
        fee: Option<(&AccountInfo<'a>, u64)>) -> ProgramResult {
        let amount_le = swap.amount.to_le_bytes();
        let nonce_le = swap.nonce.to_le_bytes();
        let bump_arr = [swap.bump];
        let signer: [&[u8]; 8] = [b"swap", swap.owner.as_ref(), swap.claimer.as_ref(),
            &swap.claim_commitment, &swap.refund_commitment, &amount_le, &nonce_le, &bump_arr];
        let decimals = mint_decimals(mint_ai)?;
        let kept = fee.map_or(0, |f| f.1);
        let to_dest = vault_balance(swap, swap_ai, vault_ai)?.checked_sub(kept).ok_or(ProgramError::InsufficientFunds)?;
        if let Some((fee_vault, kept)) = fee {
            if kept > 0 {
                invoke_signed(
                    &spl_token::instruction::transfer_checked(&spl_token::ID, vault_ai.key, mint_ai.key, fee_vault.key, swap_ai.key, &[], kept, decimals)?,
                    &[vault_ai.clone(), mint_ai.clone(), fee_vault.clone(), swap_ai.clone(), token_prog.clone()], &[&signer])?;
                msg!("monzero-sol: protocol fee {}", kept);
            }
        }
        if to_dest > 0 {
            invoke_signed(
                &spl_token::instruction::transfer_checked(&spl_token::ID, vault_ai.key, mint_ai.key, dest_token.key, swap_ai.key, &[], to_dest, decimals)?,
                &[vault_ai.clone(), mint_ai.clone(), dest_token.clone(), swap_ai.clone(), token_prog.clone()], &[&signer])?;
        }
        invoke_signed(
            &spl_token::instruction::close_account(&spl_token::ID, vault_ai.key, rent_to.key, swap_ai.key, &[])?,
            &[vault_ai.clone(), rent_to.clone(), swap_ai.clone(), token_prog.clone()], &[&signer])?;
        // Close the state account: lamports to rent_to, wipe data.
        let lamports = **swap_ai.lamports.borrow();
        **swap_ai.lamports.borrow_mut() = 0;
        **rent_to.lamports.borrow_mut() = rent_to.lamports().checked_add(lamports).ok_or(ProgramError::ArithmeticOverflow)?;
        for b in swap_ai.data.borrow_mut().iter_mut() { *b = 0; }
        Ok(())
    }

    /// Gasless SPL claim: a relayer submits + pays the SOL fee; the claimer authorized
    /// (swap, fee, relayer) via an Ed25519 instruction. The claimer receives `amount - fee`
    /// of the token and the relayer `fee`, both from the vault; the swap closes.
    pub fn claim_relayed_spl(program_id: &Pubkey, accounts: &[AccountInfo], secret: [u8; 32], fee: u64) -> ProgramResult {
        use solana_program::sysvar::instructions as ixs;
        let it = &mut accounts.iter();
        let relayer = next_account_info(it)?;       // signer, fee payer
        let swap_ai = next_account_info(it)?;
        let claimer_token = next_account_info(it)?; // destination for amount-fee (writable)
        let relayer_token = next_account_info(it)?; // destination for fee (writable)
        let vault_ai = next_account_info(it)?;
        let owner = next_account_info(it)?;         // rent refund
        let mint_ai = next_account_info(it)?;
        let token_prog = next_account_info(it)?;
        let instructions_ai = next_account_info(it)?;
        let fee_vault = next_account_info(it)?;     // v2: this mint's token fee vault (writable)
        let swap = load(program_id, swap_ai)?;
        if !relayer.is_signer { return Err(ProgramError::MissingRequiredSignature); }
        if token_prog.key != &spl_token::ID { return Err(ProgramError::IncorrectProgramId); }
        if swap.kind != 1 { return Err(ProgramError::InvalidAccountData); }
        if &swap.owner != owner.key || &swap.mint != mint_ai.key { return Err(ProgramError::InvalidAccountData); }
        if instructions_ai.key != &ixs::ID { return Err(ProgramError::InvalidArgument); }
        // Bind the payout destination to the authorized claimer (the relayer can't redirect it).
        let dest = TokenAccount::unpack(&claimer_token.data.borrow()).map_err(|_| ProgramError::InvalidAccountData)?;
        if dest.owner != swap.claimer { return Err(ProgramError::InvalidAccountData); }

        let now = Clock::get()?.unix_timestamp as u64;
        let ok = verify_secret(&secret, &swap.claim_commitment);
        logic::check_claim(stage_from_u8(swap.stage), now, swap.timeout1, swap.timeout2, ok).map_err(map_err)?;
        logic::check_relay_fee_after_protocol(fee, swap.amount, FEE_BPS).map_err(map_err)?;
        verify_relay_auth(instructions_ai, swap_ai.key, &swap.claimer, fee, relayer.key)?;
        check_token_fee_vault(program_id, fee_vault, mint_ai.key)?;

        let kept = logic::protocol_fee(swap.amount, FEE_BPS);
        // Anything beyond the swap's amount goes to the claimer, not to the relayer
        let to_claimer = vault_balance(&swap, swap_ai, vault_ai)?.checked_sub(kept).and_then(|v| v.checked_sub(fee)).ok_or(ProgramError::InsufficientFunds)?;
        let amount_le = swap.amount.to_le_bytes();
        let nonce_le = swap.nonce.to_le_bytes();
        let bump_arr = [swap.bump];
        let signer: [&[u8]; 8] = [b"swap", swap.owner.as_ref(), swap.claimer.as_ref(),
            &swap.claim_commitment, &swap.refund_commitment, &amount_le, &nonce_le, &bump_arr];
        let decimals = mint_decimals(mint_ai)?;
        if to_claimer > 0 {
            invoke_signed(&spl_token::instruction::transfer_checked(&spl_token::ID, vault_ai.key, mint_ai.key, claimer_token.key, swap_ai.key, &[], to_claimer, decimals)?,
                &[vault_ai.clone(), mint_ai.clone(), claimer_token.clone(), swap_ai.clone(), token_prog.clone()], &[&signer])?;
        }
        if fee > 0 {
            invoke_signed(&spl_token::instruction::transfer_checked(&spl_token::ID, vault_ai.key, mint_ai.key, relayer_token.key, swap_ai.key, &[], fee, decimals)?,
                &[vault_ai.clone(), mint_ai.clone(), relayer_token.clone(), swap_ai.clone(), token_prog.clone()], &[&signer])?;
        }
        if kept > 0 {
            invoke_signed(&spl_token::instruction::transfer_checked(&spl_token::ID, vault_ai.key, mint_ai.key, fee_vault.key, swap_ai.key, &[], kept, decimals)?,
                &[vault_ai.clone(), mint_ai.clone(), fee_vault.clone(), swap_ai.clone(), token_prog.clone()], &[&signer])?;
        }
        invoke_signed(&spl_token::instruction::close_account(&spl_token::ID, vault_ai.key, owner.key, swap_ai.key, &[])?,
            &[vault_ai.clone(), owner.clone(), swap_ai.clone(), token_prog.clone()], &[&signer])?;
        let lamports = **swap_ai.lamports.borrow();
        **swap_ai.lamports.borrow_mut() = 0;
        **owner.lamports.borrow_mut() = owner.lamports().checked_add(lamports).ok_or(ProgramError::ArithmeticOverflow)?;
        for b in swap_ai.data.borrow_mut().iter_mut() { *b = 0; }
        msg!("monzero-sol: spl relayed claim, fee {}, protocol fee {}", fee, kept);
        solana_program::log::sol_log_data(&[b"claim_secret", &secret]);
        Ok(())
    }

    /// A mint's token fee vault: the token account at seeds (FEES_SEED, mint), whose authority
    /// is the FEES_SEED PDA. Only this program can open an account there (`init_fee_vault_spl`),
    /// and the token program checks its mint on every transfer.
    fn check_token_fee_vault(program_id: &Pubkey, fee_vault: &AccountInfo, mint: &Pubkey) -> ProgramResult {
        let (pda, _) = Pubkey::find_program_address(&[FEES_SEED, mint.as_ref()], program_id);
        if fee_vault.key != &pda { return Err(ProgramError::InvalidSeeds); }
        if fee_vault.owner != &spl_token::ID { return Err(ProgramError::UninitializedAccount); }
        Ok(())
    }

    /// Open a mint's token fee vault. Accounts: payer (signer, writable), fee vault (writable),
    /// fee authority (the FEES_SEED PDA), mint, token program, system.
    pub fn init_fee_vault_spl(program_id: &Pubkey, accounts: &[AccountInfo]) -> ProgramResult {
        let it = &mut accounts.iter();
        let payer = next_account_info(it)?;
        let fee_vault = next_account_info(it)?;
        let authority = next_account_info(it)?;
        let mint_ai = next_account_info(it)?;
        let token_prog = next_account_info(it)?;
        let system = next_account_info(it)?;
        if token_prog.key != &spl_token::ID { return Err(ProgramError::IncorrectProgramId); }
        if mint_ai.owner != &spl_token::ID { return Err(ProgramError::IllegalOwner); }
        let (auth_pda, _) = Pubkey::find_program_address(&[FEES_SEED], program_id);
        if authority.key != &auth_pda { return Err(ProgramError::InvalidSeeds); }
        let (pda, bump) = Pubkey::find_program_address(&[FEES_SEED, mint_ai.key.as_ref()], program_id);
        if fee_vault.key != &pda { return Err(ProgramError::InvalidSeeds); }
        open_pda(payer, fee_vault, system, TokenAccount::LEN, &spl_token::ID, &[FEES_SEED, mint_ai.key.as_ref(), &[bump]])?;
        invoke(&spl_token::instruction::initialize_account3(&spl_token::ID, fee_vault.key, mint_ai.key, &auth_pda)?,
            &[fee_vault.clone(), mint_ai.clone(), token_prog.clone()])?;
        msg!("monzero-sol: token fee vault opened");
        Ok(())
    }

    /// Send a mint's token fees to a token account owned by TREASURY. Anyone may send it.
    /// Accounts: fee vault (writable), fee authority (FEES_SEED PDA), treasury token account
    /// (writable), mint, token program.
    pub fn withdraw_fees_spl(program_id: &Pubkey, accounts: &[AccountInfo]) -> ProgramResult {
        let it = &mut accounts.iter();
        let fee_vault = next_account_info(it)?;
        let authority = next_account_info(it)?;
        let treasury_token = next_account_info(it)?;
        let mint_ai = next_account_info(it)?;
        let token_prog = next_account_info(it)?;
        if token_prog.key != &spl_token::ID { return Err(ProgramError::IncorrectProgramId); }
        check_token_fee_vault(program_id, fee_vault, mint_ai.key)?;
        let (auth_pda, auth_bump) = Pubkey::find_program_address(&[FEES_SEED], program_id);
        if authority.key != &auth_pda { return Err(ProgramError::InvalidSeeds); }
        if treasury_token.owner != &spl_token::ID { return Err(ProgramError::IllegalOwner); }
        let dest = TokenAccount::unpack(&treasury_token.data.borrow()).map_err(|_| ProgramError::InvalidAccountData)?;
        if dest.owner != TREASURY { return Err(ProgramError::InvalidArgument); }
        let held = TokenAccount::unpack(&fee_vault.data.borrow()).map_err(|_| ProgramError::InvalidAccountData)?.amount;
        if held == 0 { return Err(ProgramError::InsufficientFunds); }
        let decimals = mint_decimals(mint_ai)?;
        invoke_signed(
            &spl_token::instruction::transfer_checked(&spl_token::ID, fee_vault.key, mint_ai.key, treasury_token.key, authority.key, &[], held, decimals)?,
            &[fee_vault.clone(), mint_ai.clone(), treasury_token.clone(), authority.clone(), token_prog.clone()],
            &[&[FEES_SEED, &[auth_bump]]])?;
        msg!("monzero-sol: {} token units of fees to the treasury", held);
        Ok(())
    }
}
