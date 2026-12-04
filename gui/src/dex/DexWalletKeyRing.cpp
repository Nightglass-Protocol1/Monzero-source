// Copyright (c) 2026, The Monzero Project
// Distributed under the BSD 3-Clause license.
#include "DexWalletKeyRing.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QVariantMap>
#include <sodium.h>

namespace {
const char *Schema = "monzero-dex-wallet-key-sealed-v1";
const char *SealTag = "monzero dex wallet key seal v1";

void zero(QByteArray &b) {
    if (!b.isEmpty()) sodium_memzero(b.data(), size_t(b.size()));
    b.clear();
}
bool keyHexOk(const QByteArray &k) {
    static const QRegularExpression re(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    return re.match(QString::fromLatin1(k)).hasMatch() && k != QByteArray(64, '0');
}
bool addressOk(const QString &network, const QString &a) {
    static const QRegularExpression evm(QStringLiteral("\\A0x[0-9a-fA-F]{40}\\z"));
    static const QRegularExpression sol(QStringLiteral("\\A[1-9A-HJ-NP-Za-km-z]{32,44}\\z"));
    return (network == QLatin1String("SOL") ? sol : evm).match(a).hasMatch();
}
bool folderOk(const QString &f) {
    return !f.isEmpty() && QDir::isAbsolutePath(f) && QDir::cleanPath(f) == f;
}
// What the sealed box is bound to: moved to another folder or relabelled, it does not open
QByteArray boundTo(const QString &folder, const QString &network, const QString &address) {
    return (QStringLiteral("%1\n%2\n%3").arg(QFileInfo(folder).fileName(), network, address.toLower())).toUtf8();
}
}

bool DexWalletKeys::valid() const {
    return (network == QLatin1String("ETH") || network == QLatin1String("BNB") || network == QLatin1String("SOL"))
        && addressOk(network, address) && keyHexOk(keyHex);
}
void DexWalletKeys::wipe() { zero(keyHex); }

DexWalletKeyRing::~DexWalletKeyRing() {
    for (auto &k : m_keys) k.wipe();
    zero(m_sealKey);
}

void DexWalletKeyRing::setSealSeed(const QByteArray &swapSeedHex) {
    zero(m_sealKey);
    QByteArray seed = QByteArray::fromHex(swapSeedHex);
    if (seed.size() < 16 || seed.size() > crypto_generichash_KEYBYTES_MAX) { zero(seed); return; }
    m_sealKey.resize(crypto_aead_xchacha20poly1305_ietf_KEYBYTES);
    crypto_generichash(reinterpret_cast<unsigned char *>(m_sealKey.data()), size_t(m_sealKey.size()),
                       reinterpret_cast<const unsigned char *>(SealTag), strlen(SealTag),
                       reinterpret_cast<const unsigned char *>(seed.constData()), size_t(seed.size()));
    zero(seed);
}

bool DexWalletKeyRing::seal(const QString &folder, const DexWalletKeys &keys) const {
    if (m_sealKey.isEmpty() || !QFileInfo(folder).isDir()) return false;
    QByteArray nonce(crypto_aead_xchacha20poly1305_ietf_NPUBBYTES, '\0');
    randombytes_buf(nonce.data(), size_t(nonce.size()));
    const QByteArray ad = boundTo(folder, keys.network, keys.address);
    QByteArray box(keys.keyHex.size() + crypto_aead_xchacha20poly1305_ietf_ABYTES, '\0');
    unsigned long long boxLen = 0;
    crypto_aead_xchacha20poly1305_ietf_encrypt(reinterpret_cast<unsigned char *>(box.data()), &boxLen,
        reinterpret_cast<const unsigned char *>(keys.keyHex.constData()), size_t(keys.keyHex.size()),
        reinterpret_cast<const unsigned char *>(ad.constData()), size_t(ad.size()), nullptr,
        reinterpret_cast<const unsigned char *>(nonce.constData()), reinterpret_cast<const unsigned char *>(m_sealKey.constData()));
    box.resize(int(boxLen));
    const QJsonObject o{{"schema", Schema}, {"network", keys.network}, {"wallet", keys.wallet.left(100)},
                        {"address", keys.address}, {"nonce", QString::fromLatin1(nonce.toHex())}, {"box", QString::fromLatin1(box.toHex())}};
    QSaveFile f(folder + "/" + SealedName);
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
    return f.commit();
}

namespace {
bool readSealed(const QString &folder, QJsonObject *out) {
    QFile f(folder + "/" + DexWalletKeyRing::SealedName);
    if (f.size() > 4096 || !f.open(QIODevice::ReadOnly)) return false;
    const auto o = QJsonDocument::fromJson(f.read(4096)).object();
    if (o.value("schema") != Schema) return false;
    *out = o;
    return true;
}
}

bool DexWalletKeyRing::unseal(const QString &folder, DexWalletKeys *out) const {
    QJsonObject o;
    if (m_sealKey.isEmpty() || !readSealed(folder, &o)) return false;
    DexWalletKeys k;
    k.network = o.value("network").toString();
    k.wallet = o.value("wallet").toString();
    k.address = o.value("address").toString();
    const QByteArray nonce = QByteArray::fromHex(o.value("nonce").toString().toLatin1());
    const QByteArray box = QByteArray::fromHex(o.value("box").toString().toLatin1());
    if (nonce.size() != crypto_aead_xchacha20poly1305_ietf_NPUBBYTES || box.size() < int(crypto_aead_xchacha20poly1305_ietf_ABYTES)) return false;
    const QByteArray ad = boundTo(folder, k.network, k.address);
    k.keyHex.resize(box.size() - int(crypto_aead_xchacha20poly1305_ietf_ABYTES));
    unsigned long long len = 0;
    if (crypto_aead_xchacha20poly1305_ietf_decrypt(reinterpret_cast<unsigned char *>(k.keyHex.data()), &len, nullptr,
            reinterpret_cast<const unsigned char *>(box.constData()), size_t(box.size()),
            reinterpret_cast<const unsigned char *>(ad.constData()), size_t(ad.size()),
            reinterpret_cast<const unsigned char *>(nonce.constData()), reinterpret_cast<const unsigned char *>(m_sealKey.constData())) != 0) {
        k.wipe();
        return false;
    }
    k.keyHex.resize(int(len));
    if (!k.valid()) { k.wipe(); return false; }
    *out = k;
    k.wipe();
    return true;
}

bool DexWalletKeyRing::put(const QString &folder, const DexWalletKeys &keys) {
    if (!folderOk(folder) || !keys.valid()) return false;
    // The sealed copy first: a key that could not survive a restart would strand a refund
    if (!seal(folder, keys)) return false;
    auto &slot = m_keys[folder];
    slot.wipe();
    slot = keys;
    m_sealedOnly.removeAll(folder);
    return true;
}

bool DexWalletKeyRing::isWalletFolder(const QString &folder) const {
    return m_keys.contains(folder) || QFile::exists(folder + "/" + SealedName);
}

bool DexWalletKeyRing::get(const QString &folder, DexWalletKeys *out) {
    auto it = m_keys.constFind(folder);
    if (it != m_keys.constEnd()) { *out = *it; return true; }
    DexWalletKeys k;
    if (!folderOk(folder) || !unseal(folder, &k)) return false;
    m_keys.insert(folder, k);
    m_sealedOnly.removeAll(folder);
    *out = k;
    k.wipe();
    return true;
}

bool DexWalletKeyRing::inherit(const QString &from, const QString &to) {
    if (from == to || !folderOk(to)) return false;
    DexWalletKeys k;
    if (!get(from, &k)) return false;
    const bool ok = put(to, k);
    k.wipe();
    return ok;
}

void DexWalletKeyRing::forget(const QString &folder) {
    auto it = m_keys.find(folder);
    if (it != m_keys.end()) { it->wipe(); m_keys.erase(it); }
    m_sealedOnly.removeAll(folder);
    const QString path = folder + "/" + SealedName;
    if (QFile::exists(path)) {
        // Overwrite before removing: the copy should not linger on disk
        QFile f(path);
        if (f.open(QIODevice::ReadWrite)) { f.write(QByteArray(int(f.size()), '\0')); f.flush(); f.close(); }
        QFile::remove(path);
    }
}

void DexWalletKeyRing::scan(const QString &root) {
    if (!folderOk(root)) return;
    QDirIterator it(root, QStringList{QString::fromLatin1(SealedName)}, QDir::Files, QDirIterator::Subdirectories);
    int n = 0;
    while (it.hasNext() && ++n < 10000) {
        const QString folder = QFileInfo(it.next()).absolutePath();
        if (!m_keys.contains(folder) && !m_sealedOnly.contains(folder)) m_sealedOnly.append(folder);
    }
}

QVariantMap DexWalletKeyRing::info(const QString &folder) const {
    auto it = m_keys.constFind(folder);
    if (it != m_keys.constEnd()) return {{"network", it->network}, {"wallet", it->wallet}, {"address", it->address}};
    QJsonObject o;
    if (!readSealed(folder, &o) || !addressOk(o.value("network").toString(), o.value("address").toString())) return {};
    return {{"network", o.value("network").toString()}, {"wallet", o.value("wallet").toString().left(100)}, {"address", o.value("address").toString()}};
}

QVariantList DexWalletKeyRing::holds(const QStringList &running) const {
    QVariantList out;
    QSet<QString> seen;
    for (const auto &folder : running) {
        QString network, address;
        auto it = m_keys.constFind(folder);
        if (it != m_keys.constEnd()) { network = it->network; address = it->address; }
        else {
            QJsonObject o;
            if (!readSealed(folder, &o)) continue;
            network = o.value("network").toString(); address = o.value("address").toString();
            if (!addressOk(network, address)) continue;
        }
        const QString key = network + ":" + address.toLower();
        if (seen.contains(key)) continue;
        seen.insert(key);
        out.append(QVariantMap{{"network", network}, {"address", address}});
    }
    return out;
}

QJsonObject DexWalletKeyRing::swapKeys(const QString &folder, const QByteArray &swapSeedHex, const QByteArray &tradeEvmKeyHex) {
    DexWalletKeys k;
    if (swapSeedHex.isEmpty() || !get(folder, &k)) return {};
    QJsonObject o{{"swapSeedHex", QString::fromLatin1(swapSeedHex)}, {"walletKeys", true}};
    if (k.network == QLatin1String("SOL")) {
        // The Solana wallet signs; the EVM key only names the trade (the same as before)
        if (tradeEvmKeyHex.isEmpty()) { k.wipe(); return {}; }
        o.insert("evmKeyHex", QString::fromLatin1(tradeEvmKeyHex));
        o.insert("solKeyHex", QString::fromLatin1(k.keyHex));
    } else {
        o.insert("evmKeyHex", QString::fromLatin1(k.keyHex));
    }
    k.wipe();
    return o;
}
