// The protocol fee's settings, compiled into the program. Changing either means building and
// deploying a new program: there is no instruction that changes them.
//
// Before a mainnet build, set TREASURY to the operator's Ledger Solana address and
// TREASURY_IS_PLACEHOLDER to false; the mainnet deploy refuses a placeholder build.

/// Receives the protocol fees. PLACEHOLDER: a throwaway test key, for local tests and devnet.
pub const TREASURY: solana_program::pubkey::Pubkey =
    solana_program::pubkey!("H5ek8NMsMPkpAu2CocFZfSdgPg1vB2UoKDXbbceY1Z79");
pub const TREASURY_IS_PLACEHOLDER: bool = true;

/// The protocol fee, in basis points of a swap's amount (30 = 0.3%)
pub const FEE_BPS: u64 = 30;
