// Copyright (c) 2026, The Monzero Project
// Distributed under the BSD 3-Clause license.
#include "DexTradingWalletMaker.h"
#include "cryptonote_basic/account.h"
#include "string_tools.h"
#include "wallet/api/wallet2_api.h"
#include <sodium.h>

bool makeDexTradingWallet(const QString &walletPath,const QByteArray &password,const QByteArray &spendKeyHex,
                          quint64 restoreHeight,const QString &networkFlag) {
    if (spendKeyHex.size()!=64 || password.isEmpty() || walletPath.isEmpty()) return false;
    const auto network=networkFlag=="--testnet" ? cryptonote::TESTNET : networkFlag=="--stagenet" ? cryptonote::STAGENET : cryptonote::MAINNET;
    const auto apiNetwork=networkFlag=="--testnet" ? Monero::TESTNET : networkFlag=="--stagenet" ? Monero::STAGENET : Monero::MAINNET;
    std::string spendHex(spendKeyHex.constData(),size_t(spendKeyHex.size()));
    crypto::secret_key spend;
    if (!epee::string_tools::hex_to_pod(spendHex,spend)) {sodium_memzero(&spendHex[0],spendHex.size());return false;}
    // Deterministic keys, as a wallet restored from this spend key (its seed): view key from the spend key
    cryptonote::account_base account;
    account.generate(spend,true,false);
    const std::string address=account.get_public_address_str(network);
    std::string viewHex=epee::string_tools::pod_to_hex(unwrap(unwrap(account.get_keys().m_view_secret_key)));
    sodium_memzero(&spend,sizeof spend);
    auto *manager=Monero::WalletManagerFactory::getWalletManager();
    std::string pw(password.constData(),size_t(password.size()));
    Monero::Wallet *wallet=manager->createWalletFromKeys(walletPath.toStdString(),pw,"English",apiNetwork,restoreHeight,address,viewHex,spendHex);
    sodium_memzero(&pw[0],pw.size());sodium_memzero(&viewHex[0],viewHex.size());sodium_memzero(&spendHex[0],spendHex.size());
    if (!wallet) return false;
    const bool ok=wallet->status()==Monero::Wallet::Status_Ok && wallet->address(0,0)==address;
    manager->closeWallet(wallet,true);
    return ok;
}
