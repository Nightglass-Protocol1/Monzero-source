// Copyright (c) 2026, The Monzero Project
// Distributed under the BSD 3-Clause license.
//
// Trading straight from the user's own ETH/BNB/SOL wallet (the Monzero Wallet app): the wallet's key,
// handed over by the app for ONE order the user confirmed there with the PIN or password, is kept
// here for that order's folder (an offer, a take, then its trade) and for nothing else.
//
// Each helper run of that folder carries it (swapKeys.walletKeys; the helper then refuses payouts
// and withdrawals). While the folder runs, a sealed copy sits in the folder (wallet-key.sealed,
// 0600), so a refund or claim after a restart needs no PIN: it is sealed with a key made from the
// trading keys, which come from the user's XMZ wallet, so it opens only once that wallet is open
// in Monzero again. forget() wipes the key and deletes the copy when the folder has ended.
#ifndef MONZERO_DEX_WALLET_KEY_RING_H
#define MONZERO_DEX_WALLET_KEY_RING_H
#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

struct DexWalletKeys {
    QString network;        // ETH, BNB or SOL
    QString wallet;         // the wallet's name in the app (display only)
    QString address;        // the wallet's address
    QByteArray keyHex;      // EVM: the private key; SOL: the ed25519 seed; 64 hex digits
    bool valid() const;
    void wipe();
};

class DexWalletKeyRing {
public:
    DexWalletKeyRing() = default;
    ~DexWalletKeyRing();
    DexWalletKeyRing(const DexWalletKeyRing &) = delete;
    DexWalletKeyRing &operator=(const DexWalletKeyRing &) = delete;

    static constexpr const char *SealedName = "wallet-key.sealed";

    // The trading keys' swap seed (hex): the sealing key is made from it. Empty: none yet (sealed
    // copies wait; new ones cannot be made, so put() refuses).
    void setSealSeed(const QByteArray &swapSeedHex);
    bool canSeal() const { return !m_sealKey.isEmpty(); }

    // Keep `keys` for `folder` (memory + sealed copy). False: invalid keys/folder or no seal key.
    bool put(const QString &folder, const DexWalletKeys &keys);
    // A folder that trades from a wallet (in memory or a sealed copy is there)
    bool isWalletFolder(const QString &folder) const;
    // The keys for a folder: from memory, else the sealed copy (if the seal key is known). False
    // when it is not a wallet folder or the copy cannot be opened (yet).
    bool get(const QString &folder, DexWalletKeys *out);
    // A partial offer's rest or a renewed offer: the new folder trades from the same wallet
    bool inherit(const QString &from, const QString &to);
    // The folder has ended: wipe the key, delete the sealed copy
    void forget(const QString &folder);
    // Wallet folders: known in memory, and sealed copies found by scan() not opened yet
    QStringList folders() const { return m_keys.keys() + m_sealedOnly; }
    // The wallet a folder trades from, no secret: {network, wallet, address}; {} when none
    QVariantMap info(const QString &folder) const;
    // Pick up sealed copies under `root` (after a restart), so they are known before their markets run
    void scan(const QString &root);
    // The wallets of `running` folders, for the app's send holds: [{network, address}]
    QVariantList holds(const QStringList &running) const;
    // The swapKeys object a helper request of this folder carries (EVM: the wallet key; SOL: the
    // trade key with the Solana wallet's key beside it). Empty when the folder has no usable keys.
    QJsonObject swapKeys(const QString &folder, const QByteArray &swapSeedHex, const QByteArray &tradeEvmKeyHex);

private:
    bool seal(const QString &folder, const DexWalletKeys &keys) const;
    bool unseal(const QString &folder, DexWalletKeys *out) const;
    QHash<QString, DexWalletKeys> m_keys;
    QStringList m_sealedOnly;       // sealed copies found by scan() and not opened yet
    QByteArray m_sealKey;
};
#endif
