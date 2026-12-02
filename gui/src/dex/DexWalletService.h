#ifndef MONZERO_DEX_WALLET_SERVICE_H
#define MONZERO_DEX_WALLET_SERVICE_H
#include <QHash>
#include <QList>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVariantMap>
#include <functional>

class SwapWalletRpcProcess;

// The XMZ wallets the app runs for trading, so traders need no wallet services of their own and
// the main GUI wallet is never opened twice:
//  - the DEX trading wallet: one wallet in the app's own wallet RPC service (created on first use,
//    resumed after); the user funds it from the main wallet, XMZ from trades lands in it, and the
//    user sends it back from the DEX screen;
//  - one swap-wallet service per trade, bound to the trade's folder (the trade's shared wallet).
// Services use the wallet RPC installed with the app (digest taken when the app starts) and the
// local XMZ daemon. Wallet actions run through the pinned EVM helper (`xmzWallet`).
class DexWalletService final : public QObject {
    Q_OBJECT
public:
    explicit DexWalletService(QObject *parent=nullptr);
    ~DexWalletService() override;
    bool configure(const QString &root,const QString &walletRpc,const QString &walletRpcSha256,quint16 daemonPort,
                   const QString &networkFlag,const QString &helper,const QString &helperSha256);
    // Before configure: the coin these wallets hold. "xmr": Monero's own wallet RPC on a remote
    // Monero node (`daemonHost`), the trading wallet and per-trade wallets only (no BTC/LTC
    // journal services), amounts in 12 places. Default "xmz" on the app's local node.
    bool setCoin(const QString &coin,const QString &daemonHost);
    QString coin() const {return m_coin;}
    QString daemonHost() const {return m_daemonHost;}
    // The node the wallets read the chain from (the user's active XMZ node). Before start it is
    // simply used; once running, the services move to it when nothing depends on them (no trade
    // service, no wallet action, and `idle` agrees), stopping and starting on the same folders and
    // ports. A non-loopback node is untrusted by the wallet RPC itself (core: is_local_address).
    bool setDaemon(const QString &host,quint16 port);
    void setIdleCheck(std::function<bool()> idle) {m_idle=std::move(idle);}
    QString daemonAddress() const {return QStringLiteral("%1:%2").arg(m_daemonHost).arg(m_connectPort ? m_connectPort : m_daemonPort);}
    bool start();
    void stop();
    // The trade history under <root>/evm-trades as CSV ({ok, csv, rows}); false when the helper cannot run
    bool tradeHistory(std::function<void(const QJsonObject&)> done);
    // At quit: every service of this coin ended before the app goes (none left running)
    void stopNow();
    bool ready() const {return m_state=="ready";}
    QJsonObject mainEndpoint() const;
    QVariantMap status() const;
    bool refresh();
    // Sends XMZ from the trading wallet (everything when atoms is empty). True = started; the outcome
    // is status()["lastSend"]: state sending | sent (txHashes) | failed (error) | unknown (no answer)
    bool send(const QString &address,const QString &atoms);
    QVariantMap lastSend() const {return m_lastSend;}
    // Trading keys from the user's XMZ wallet: the trading wallet is made from a key derived from it
    // (restorable from the user's 25 words), never at random. While no trading wallet file exists the
    // service waits (state "waiting") for createTradingWallet. The maker writes the wallet file (the
    // GUI's wallet library; tests use a stub).
    using WalletMaker=std::function<bool(const QString &walletPath,const QByteArray &password,const QByteArray &spendKeyHex,quint64 restoreHeight,const QString &networkFlag)>;
    void setWalletMaker(WalletMaker maker) {m_maker=std::move(maker);}
    void setWaitForTradingKey(bool wait) {m_waitForKey=wait;}
    // Password keys chosen after all: stop waiting, the helper opens (or creates) the wallet as before
    void stopWaitingForTradingKey();
    QString tradingWalletPath() const {return m_root+"/xmz-wallet/wallets/"+QStringLiteral("dex");}
    bool tradingWalletExists() const;
    bool createTradingWallet(const QByteArray &spendKeyHex,quint64 restoreHeight);
    // A swap-wallet service bound to this trade; `done` gets its endpoint once it answers
    void tradeService(const QString &tradeDir,const QString &tradeId,std::function<void(const QJsonObject&)> done);
    // The trade is over: stop its swap-wallet service (it restarts from its folder if asked again)
    void releaseTradeService(const QString &tradeDir);
    QString helper() const {return m_helper;}
    QString root() const {return m_root;}
    // The XMZ wallet settings a BTC/LTC trade needs (trade kit "local.xmz"); empty until all services answer
    QJsonObject utxoLocal() const;
    QString networkFlag() const {return m_networkFlag;}
    quint16 daemonPort() const {return m_daemonPort;}
    QString helperSha256() const {return m_helperSha256;}
signals:
    void changed();
private:
    bool runHelper(const QJsonObject &walletRequest,std::function<void(const QJsonObject&)> done);
    void openWallet(int attempt=0);
    bool makePasswordFile(const QString &path);
    void logSend(const QVariantMap &send) const;
    QVariantMap loadLastSend() const;
    QString passwordFile() const {return m_root+(m_coin=="xmr" ? "/xmr-wallet.password" : "/xmz-wallet.password");}
    bool resumeAfterUncleanExit(const QString &serviceDir,const QString &portPath);
    bool stopLeftover(const QString &serviceDir,const QString &pidPath);
    static void writePid(const QString &path,qint64 pid);
    bool startService(const QString &name,const QString &id,QPointer<SwapWalletRpcProcess> &slot,quint16 &port,std::function<void()> listening);
    static quint16 freePort();
    void restartWhenIdle();
    void startWhenStopped(QList<QPointer<SwapWalletRpcProcess>> old,int tries);
    QString m_coin=QStringLiteral("xmz"),m_daemonHost=QStringLiteral("127.0.0.1");
    QString m_root,m_walletRpc,m_walletRpcSha256,m_networkFlag,m_helper,m_helperSha256,m_state="unconfigured",m_error;
    quint16 m_daemonPort=0,m_walletPort=0;
    QPointer<SwapWalletRpcProcess> m_main,m_claim,m_observer;
    quint16 m_claimPort=0,m_observerPort=0;
    bool m_claimUp=false,m_observerUp=false,m_stopping=false;
    QHash<QString,QPointer<SwapWalletRpcProcess>> m_trades;
    QHash<QString,quint16> m_tradePorts;
    QJsonObject m_wallet;
    QVariantMap m_lastSend;
    WalletMaker m_maker;
    bool m_waitForKey=false;
    QTimer m_poll;
    int m_running=0;
    quint16 m_connectPort=0;   // the node's port when it differs from the bound m_daemonPort
    bool m_restartWanted=false,m_restarting=false;
    QTimer m_restartRetry;
    std::function<bool()> m_idle;
};
#endif
