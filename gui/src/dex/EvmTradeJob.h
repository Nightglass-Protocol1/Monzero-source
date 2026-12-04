#ifndef MONZERO_EVM_TRADE_JOB_H
#define MONZERO_EVM_TRADE_JOB_H
#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <QVariantMap>
#include "DexWalletKeyRing.h"
// One XMZ<->BNB/ETH trade through the pinned monzero-dex-evm-helper (one JSON request per run).
// status: journal view, no secrets. approve: only the commitment the last status showed, for the
// trade this job is pinned to. tick: one engine step; the wallet seed comes from native vault
// code only (never QML) and is wiped after it is written to the helper.
class EvmTradeJob final : public QObject {
    Q_OBJECT
public:
    explicit EvmTradeJob(QObject *parent=nullptr);
    ~EvmTradeJob() override;
    bool configure(const QString &path);
    // Let go of a finished trade so the next one can be opened (one trade at a time). False while
    // the trade is still running or a step is in flight.
    bool release();
    // Give up a trade before this side locks anything (approved or not). False once a lock is sent.
    bool abandon();
    bool refresh();
    bool approve(const QString &commitment);
    bool tick(QByteArray &walletSeed);
    // After the trade: send what its account holds to the user's own wallet (e.g. MetaMask)
    bool payout(QByteArray &walletSeed,const QString &address);
    QVariantMap status() const;
    QVariantMap statusCore() const;
    // Keys of the trade account from the light-wallet vault (hex); used instead of a wallet seed
    void setSwapKeys(const QByteArray &swapSeedHex,const QByteArray &evmKeyHex);
    // Trading from the user's own wallet: a trade folder the ring knows runs with that wallet's keys
    void setKeyRing(DexWalletKeyRing *ring) {m_ring=ring;}
    bool fromWallet() const {return m_ring && !m_tradeDir.isEmpty() && m_ring->isWalletFolder(m_tradeDir);}
    // For the operator kill switch / caps gate (DexEngine): the pinned trade and its offer.
    QString tradeId() const {return m_trade;}
    QString tradeDir() const {return m_tradeDir;}
    QString commitment() const {return m_commitment;}
    QJsonObject offer() const {return m_snapshot.value("offer").toObject();}
signals:
    void changed();
private:
    QByteArray m_swapSeedHex,m_evmKeyHex;
    DexWalletKeyRing *m_ring=nullptr;
    bool run(const QJsonObject &request);
    bool tickConfig(QByteArray &walletSeed,QJsonObject *out) const;
    bool sourceMatches() const;
    void drain();
    void finish(bool success);
    QString m_path,m_program,m_digest,m_tradeDir,m_trade,m_commitment,m_command,m_state="unconfigured",m_error,m_pendingApproval,m_stepError;
    QByteArray m_source,m_input,m_output;
    QJsonObject m_config,m_snapshot;
    QVariantMap m_funding,m_payout;
    QProcess m_process;
    QTimer m_deadline;
    qint64 m_errors=0;
    bool m_busy=false,m_awaitingApproval=false;
};
#endif
