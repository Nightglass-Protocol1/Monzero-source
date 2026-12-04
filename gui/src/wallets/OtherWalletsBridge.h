// Copyright (c) 2026, The Monzero Project
// Distributed under the BSD 3-Clause license.
//
// Client for the bundled "Monzero Wallet" desktop app (the other-coins wallet, binary monzero_wallet)
// and its local IPC (API v1: JSON lines, token in <data>/ipc.token). Transport: the Unix socket
// <data>/ipc.sock on Linux/macOS; loopback TCP 127.0.0.1:<port in <data>/ipc.port> on Windows.
//
// The GUI reads: info, wallets, balance, history, receiveAddress, dexWallets, plus show (raise the
// app's window / open one of its screens) and events. With API v2 it can also ask the app to "pay"
// into the user's own DEX trading account: the app shows the payment in its own window and asks its
// PIN (or the wallet's password) every time, so nothing leaves without the user. It never sends or
// receives passwords or seeds; the user unlocks wallets in the app's own window.
//
// API v3: "tradeKey" asks the app for ONE wallet's key for ONE order Monzero places (trading straight
// from the user's own wallet). The app shows the order and asks its PIN/password every time; the
// key, picked up once, goes to the DEX engine natively (setTradeKeyHandler), never to QML.
// "tradeHolds" tells the app which wallets have a running trade (their sends wait).
//
// The app is started only when the Wallets page asks for it (activate()), and stopped on GUI exit
// only when this bridge started it.

#ifndef MONZERO_OTHER_WALLETS_BRIDGE_H
#define MONZERO_OTHER_WALLETS_BRIDGE_H

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <functional>

class QLocalSocket;
class QTcpSocket;

// One connection to the app: QLocalSocket to <data>/ipc.sock, or QTcpSocket to 127.0.0.1:<port>.
class OtherWalletsSocket : public QObject
{
    Q_OBJECT
public:
    OtherWalletsSocket(bool tcp, QObject *parent);
    void connectTo(const QString &socketPath, quint16 port);
    bool isConnected() const;
    void write(const QByteArray &data);
    QByteArray readAll();
    void abort();
    void disconnectFromServer();
    QString errorString() const;

signals:
    void connected();
    void disconnected();
    void readyRead();
    void failed();

private:
    QLocalSocket *m_local = nullptr;
    QTcpSocket *m_tcp = nullptr;
};

class OtherWalletsBridge : public QObject
{
    Q_OBJECT
    // unavailable | stopped | starting | connecting | locked | ready | error
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(bool available READ available NOTIFY changed)
    // The app is bundled but cannot run here: the system's glibc is older than the app needs, or a
    // start failed in the loader (old glibc, missing GTK, no display). The Exchange then keeps the
    // trade accounts instead of trading from the app's wallets.
    Q_PROPERTY(bool appCannotRun READ appCannotRun NOTIFY changed)
    Q_PROPERTY(bool startedByGui READ startedByGui NOTIFY changed)
    Q_PROPERTY(QString appVersion READ appVersion NOTIFY changed)
    Q_PROPERTY(QString dataDir READ dataDir CONSTANT)
    Q_PROPERTY(QString binaryPath READ binaryPath CONSTANT)
    Q_PROPERTY(QVariantList wallets READ wallets NOTIFY changed)
    Q_PROPERTY(QVariantMap currentWallet READ currentWallet NOTIFY changed)
    Q_PROPERTY(QVariantMap balance READ balance NOTIFY changed)
    Q_PROPERTY(QVariantList history READ history NOTIFY changed)
    Q_PROPERTY(int historyTotal READ historyTotal NOTIFY changed)
    Q_PROPERTY(QString receiveAddress READ receiveAddress NOTIFY changed)
    Q_PROPERTY(int apiVersion READ apiVersion NOTIFY changed)
    // The running app can pay into a trading account (API v2)
    Q_PROPERTY(bool canPay READ canPay NOTIFY changed)
    // [{network: ETH|BNB|SOL, name, address, preferred, open}] (API v2)
    Q_PROPERTY(QVariantList dexWallets READ dexWallets NOTIFY changed)
    // The last payment asked for: {payId, state, coin, amount, to, wallet, txid, fee, error};
    // state requesting | waiting | sending | sent | declined | failed | unknown
    Q_PROPERTY(QVariantMap payment READ payment NOTIFY changed)
    // The running app can hand over a wallet's key for an order the user confirms there (API v3)
    Q_PROPERTY(bool canTradeFromWallets READ canTradeFromWallets NOTIFY changed)
    // The last order key asked for, without any key: {requestId, state, network, wallet, error};
    // state requesting | waiting | granted | delivered | declined | failed | expired
    Q_PROPERTY(QVariantMap tradeKeyRequest READ tradeKeyRequest NOTIFY changed)

public:
    explicit OtherWalletsBridge(QObject *parent = nullptr);
    // binaryPath/dataDir empty: <GUI dir>/wallets/monzero_wallet(.exe) and the app's default data folder
    // (env MONZERO_OTHER_WALLETS_BIN / MONZERO_WALLET_DIR override them; tests pass them directly)
    OtherWalletsBridge(const QString &binaryPath, const QString &dataDir, QObject *parent = nullptr);
    ~OtherWalletsBridge() override;

    static QString defaultBinaryPath();
    static QString defaultDataDir();
    // "version `GLIBC_2.38' not found" and similar loader errors -> a sentence for the user, else ""
    static QString loaderProblem(const QString &stderrText);
    // Windows loader NTSTATUS exit codes (missing/damaged DLL) -> a sentence for the user, else ""
    static QString exitCodeProblem(int exitCode);

    QString status() const { return m_status; }
    QString message() const { return m_message; }
    bool available() const;
    bool startedByGui() const { return m_startedByGui; }
    QString appVersion() const { return m_appVersion; }
    QString dataDir() const { return m_dataDir; }
    QString binaryPath() const { return m_binary; }
    QVariantList wallets() const { return m_wallets; }
    QVariantMap currentWallet() const { return m_currentWallet; }
    QVariantMap balance() const { return m_balance; }
    QVariantList history() const { return m_history; }
    int historyTotal() const { return m_historyTotal; }
    QString receiveAddress() const { return m_receiveAddress; }
    int apiVersion() const { return m_apiVersion; }
    bool canPay() const;
    QVariantList dexWallets() const { return m_dexWallets; }
    QVariantMap payment() const { return m_payment; }
    // The app's wallet for a network (ETH, BNB, SOL; USDT -> SOL, USDT-BSC -> BNB): the preferred
    // one, else the first; {} when it has none
    Q_INVOKABLE QVariantMap dexWalletFor(const QString &coin) const;

    // Page opened: connect to a running app (also one the user started), else start it hidden.
    Q_INVOKABLE void activate();
    // Start button after the app stopped or failed.
    Q_INVOKABLE void start();
    Q_INVOKABLE void refresh();
    // Raise the app window and open a screen ("" = only raise; home wallets receive send history
    // settings). wallet = another wallet's name: the app shows its own unlock screen for it.
    Q_INVOKABLE void show(const QString &screen = QString(), const QString &wallet = QString());
    // Ask the app to pay `amount` of coin (ETH BNB SOL USDT USDT-BSC) to `to`, the user's own trading
    // account. The app shows it and asks its PIN/password; the outcome arrives in `payment`.
    // false (and payment.state failed) when it cannot even be asked; false and nothing changed while
    // an earlier payment is still open in the app.
    Q_INVOKABLE bool pay(const QString &coin, const QString &amount, const QString &to,
                         const QString &wallet = QString(), const QString &purpose = QString());
    Q_INVOKABLE void clearPayment();

    // ---- API v3, native only (the DEX engine; never invokable from QML)
    bool canTradeFromWallets() const;
    bool appCannotRun() const;
    static bool glibcOlderThan(int major, int minor);
    QVariantMap tradeKeyRequest() const { return m_tradeKey; }
    // Ask the app for `wallet`'s (network ETH BNB SOL) key for the order `order` (shown in the app).
    // false when it cannot be asked (app not running/too old, another request open). The answer
    // goes to the handler: granted (keyHex; the handler takes it) or declined/failed/expired.
    bool requestTradeKey(const QString &network, const QString &wallet, const QString &order);
    using TradeKeyHandler = std::function<void(const QString &state, const QString &error, const QString &network,
                                               const QString &address, QByteArray &keyHex)>;
    void setTradeKeyHandler(TradeKeyHandler handler) { m_tradeKeyHandler = std::move(handler); }
    // [{network, address}]: wallets with a running trade. Sent now and again after each reconnect.
    void setTradeHolds(const QVariantList &holds);
    // GUI exit: stop the app only if this bridge started it.
    Q_INVOKABLE void shutdown();

    // tests
    void setTiming(int retryMs, int startTimeoutMs, int eventDebounceMs);
    // Loopback TCP (the Windows transport) instead of the Unix socket; default: on Windows only
    void setUseTcp(bool tcp) { m_tcp = tcp; }
    bool usesTcp() const { return m_tcp; }
    qint64 processId() const;

signals:
    void changed();
    void showFinished(bool ok, const QString &error);

private:
    struct Pending { QString method; };

    void setStatus(const QString &status, const QString &message = QString());
    void clearData();
    void startProcess(const QStringList &extraArgs);
    void scheduleConnect();
    void tryConnect();
    bool readToken();
    // Unix socket file present, or (TCP) a valid port in ipc.port, which then goes to m_port
    bool endpointReady();
    OtherWalletsSocket *newSocket();
    void allowAppForeground();
    void openMain();
    void openEvents();
    void closeSockets();
    void sendRequest(const QString &method, const QJsonObject &params = QJsonObject());
    void onMainReadyRead();
    void onEventsReadyRead();
    void handleReply(const Pending &p, const QJsonObject &reply);
    void onMainDisconnected();
    void onProcessFinished(int exitCode, QProcess::ExitStatus st);
    void onProcessError(QProcess::ProcessError err);
    void queryAll();
    void queryWalletData();
    void setPayment(const QVariantMap &p);
    void pollPayment();
    void pollTradeKey();
    void finishTradeKey(const QString &state, const QString &error, const QString &address = QString(), QByteArray key = QByteArray());
    void sendTradeHolds();
    bool processRunning() const;

    QString m_binary;
    QString m_dataDir;
    QString m_status = QStringLiteral("stopped");
    QString m_message;
    QString m_appVersion;
    QVariantList m_wallets;
    QVariantMap m_currentWallet;
    QVariantMap m_balance;
    QVariantList m_history;
    int m_historyTotal = 0;
    QString m_receiveAddress;
    int m_apiVersion = 0;
    bool m_loaderFailed = false;
    QVariantList m_dexWallets;
    QVariantMap m_payment;
    QTimer m_payTimer;               // polls payStatus while the app waits for the user or sends
    QVariantMap m_tradeKey;
    QTimer m_tradeKeyTimer;          // polls tradeKeyStatus while the app waits for the user
    TradeKeyHandler m_tradeKeyHandler;
    QVariantList m_holds;
    bool m_holdsSet = false;

    QByteArray m_token;
    QPointer<QProcess> m_process;
    bool m_startedByGui = false;
    bool m_reachedApp = false;       // the process we started answered info at least once
    bool m_wantRunning = false;      // activated: keep trying to reach the app
    bool m_activatedOnce = false;
    QByteArray m_stderrTail;

#ifdef Q_OS_WIN
    bool m_tcp = true;
#else
    bool m_tcp = false;
#endif
    quint16 m_port = 0;
    OtherWalletsSocket *m_main = nullptr;
    OtherWalletsSocket *m_events = nullptr;
    QByteArray m_mainBuf;
    QByteArray m_eventsBuf;
    QHash<qint64, Pending> m_pending;
    qint64 m_nextId = 1;
    bool m_eventsSubscribed = false;

    QTimer m_connectTimer;           // retry while the socket/token is missing or state == starting
    QTimer m_eventDebounce;
    qint64 m_connectStartedMs = 0;
    qint64 m_attachOnlyUntilMs = 0;
    int m_retryMs = 1000;
    int m_startTimeoutMs = 90000;
    bool m_shuttingDown = false;
};

#endif
