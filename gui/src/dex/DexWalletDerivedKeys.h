// Copyright (c) 2026, The Monzero Project
// Distributed under the BSD 3-Clause license.
#ifndef MONZERO_DEX_WALLET_DERIVED_KEYS_H
#define MONZERO_DEX_WALLET_DERIVED_KEYS_H
#include <QByteArray>
#include <QString>

// The desktop wallet's trading keys, derived from the user's own XMZ wallet (its secret spend key)
// instead of a separate trading password or a random key store:
//
//   swap seed          = HMAC-SHA512(key = SwapSeedTag,  msg = spend key)[0..32]
//   EVM account key    = HMAC-SHA512(key = EvmKeyTag,    msg = spend key [|| counter])[0..32], a valid
//                        secp256k1 scalar (0 < k < n; the counter byte is appended only in the
//                        ~2^-128 case that it is not)
//   XMZ trading wallet = HMAC-SHA512(key = XmzTradingTag, msg = spend key) reduced mod l (ed25519)
//
// So restoring the XMZ wallet from its 25 words brings back the same trade accounts and the same
// XMZ trading wallet: nothing else to write down. The tags are part of the backup format: never
// change them. They differ from the phone app's ("monzero-wallet-app/dex/..."), so a phone and a
// computer restored from the same words never drive the same trade accounts at the same time.
//
// The swap seed and EVM key are exactly what DexTradeKeyStore holds and what the swap helper takes
// (swapKeys {swapSeedHex, evmKeyHex}): the helper and the trade formats are unchanged.
class DexWalletDerivedKeys {
public:
    static constexpr const char *SwapSeedTag="monzero-desktop/dex/swap-seed/v1";
    static constexpr const char *EvmKeyTag="monzero-desktop/dex/evm-key/v1";
    static constexpr const char *XmzTradingTag="monzero-desktop/dex/xmz-trading-wallet/v1";
    struct Keys {
        QByteArray swapSeedHex,evmKeyHex,xmzTradingSpendKeyHex;   // 64 lowercase hex characters each
        bool ok=false;
    };
    // spendKeyHex: the wallet's secret spend key, 64 hex characters (Wallet::secretSpendKey). An
    // empty or all-zero key (view-only or hardware wallet) gives ok=false: such wallets keep the
    // trading-password keys.
    static Keys derive(const QString &spendKeyHex);
    // Zeroes the secrets in place
    static void wipe(Keys &keys);
};
#endif
