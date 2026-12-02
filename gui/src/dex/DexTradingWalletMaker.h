// Copyright (c) 2026, The Monzero Project
// Distributed under the BSD 3-Clause license.
#ifndef MONZERO_DEX_TRADING_WALLET_MAKER_H
#define MONZERO_DEX_TRADING_WALLET_MAKER_H
#include <QByteArray>
#include <QString>

// Writes the XMZ trading wallet file from a spend key derived from the user's wallet
// (DexWalletDerivedKeys): the view key and address follow from it as for any wallet restored from
// its seed, so the same trading wallet comes back after a restore. Uses the core's account keys and
// the wallet library linked into the GUI (not part of the DEX test build). The file is closed again
// at once; the trading wallet service opens it.
bool makeDexTradingWallet(const QString &walletPath,const QByteArray &password,const QByteArray &spendKeyHex,
                          quint64 restoreHeight,const QString &networkFlag);
#endif
