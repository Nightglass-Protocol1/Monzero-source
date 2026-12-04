// Copyright (c) 2026, The Monzero Project
// Distributed under the BSD 3-Clause license.
//
// Solana addresses for the exchange page's balance reads: base58, and a wallet's associated token
// account (where its USDT is), derived as the SPL Associated Token Account program does: the first
// program address (bump 255 down) that is not a point on the ed25519 curve. Public data only.
#ifndef MONZERO_DEX_SOLANA_H
#define MONZERO_DEX_SOLANA_H
#include <QByteArray>
#include <QString>

namespace DexSolana {
// 32 bytes from base58; empty when it is not exactly 32 bytes of base58
QByteArray decode(const QString &base58);
QString encode(const QByteArray &bytes);
// Decompresses as an ed25519 point (Solana's is_on_curve)
bool onCurve(const QByteArray &point32);
// owner's associated token account for mint (the classic token program); "" on bad input
QString tokenAccount(const QString &owner,const QString &mint);
}
#endif
