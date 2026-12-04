// Copyright (c) 2026, The Monzero Project
// Distributed under the BSD 3-Clause license.

#include "OtherWalletsBridge.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QHostAddress>
#include <QLocalSocket>
#include <QNetworkProxy>
#include <QProcessEnvironment>
#include <QTcpSocket>
#include <QRegularExpression>
#include <QSet>

#include <memory>
#if defined(__GLIBC__)
#include <gnu/libc-version.h>
#endif

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
// The only methods this client ever sends. None of them carries a password, seed or key.
// "pay" only ASKS: the app shows the payment and asks the user's PIN/password itself.
const QSet<QString> &allowedMethods()
{
    static const QSet<QString> m{QStringLiteral("info"), QStringLiteral("wallets"), QStringLiteral("balance"),
                                 QStringLiteral("history"), QStringLiteral("receiveAddress"),
                                 QStringLiteral("show"), QStringLiteral("events"),
                                 QStringLiteral("dexWallets"), QStringLiteral("pay"), QStringLiteral("payStatus"),
                                 QStringLiteral("tradeKey"), QStringLiteral("tradeKeyStatus"), QStringLiteral("tradeHolds")};
    return m;
}
const QSet<QString> &payCoins()
{
    static const QSet<QString> c{QStringLiteral("ETH"), QStringLiteral("BNB"), QStringLiteral("SOL"),
                                 QStringLiteral("USDT"), QStringLiteral("USDT-BSC")};
    return c;
}
QString payNetwork(const QString &coin)
{
    if (coin == QStringLiteral("USDT")) return QStringLiteral("SOL");
    if (coin == QStringLiteral("USDT-BSC")) return QStringLiteral("BNB");
    return coin;
}
bool tradeKeyOpen(const QString &state)
{
    return state == QStringLiteral("requesting") || state == QStringLiteral("waiting");
}
// Best effort: overwrite bytes that held a key before they are freed
void wipeBytes(QByteArray &b)
{
    if (b.isEmpty()) return;
    volatile char *p = b.data();
    for (int i = 0; i < b.size(); ++i) p[i] = 0;
    b.clear();
}
bool payStateOpen(const QString &state)
{
    return state == QStringLiteral("requesting") || state == QStringLiteral("waiting") || state == QStringLiteral("sending");
}
const QSet<QString> &allowedScreens()
{
    static const QSet<QString> s{QString(), QStringLiteral("home"), QStringLiteral("wallets"),
                                 QStringLiteral("receive"), QStringLiteral("send"),
                                 QStringLiteral("history"), QStringLiteral("settings")};
    return s;
}
const int kHistoryRows = 20;
const int kMaxLine = 4 * 1024 * 1024;   // a reply line longer than this is treated as a broken peer
const int kStderrTail = 8192;

#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
const auto kLocalError = &QLocalSocket::errorOccurred;
const auto kTcpError = &QAbstractSocket::errorOccurred;
#else
const auto kLocalError = QOverload<QLocalSocket::LocalSocketError>::of(&QLocalSocket::error);
const auto kTcpError = QOverload<QAbstractSocket::SocketError>::of(&QAbstractSocket::error);
#endif

QString socketPath(const QString &dir) { return dir + QStringLiteral("/ipc.sock"); }
QString portPath(const QString &dir) { return dir + QStringLiteral("/ipc.port"); }
}

OtherWalletsSocket::OtherWalletsSocket(bool tcp, QObject *parent)
    : QObject(parent)
{
    if (tcp) {
        m_tcp = new QTcpSocket(this);
        // Never through a system or environment proxy: the app listens on this computer only
        m_tcp->setProxy(QNetworkProxy::NoProxy);
        connect(m_tcp, &QTcpSocket::connected, this, &OtherWalletsSocket::connected);
        connect(m_tcp, &QTcpSocket::disconnected, this, &OtherWalletsSocket::disconnected);
        connect(m_tcp, &QTcpSocket::readyRead, this, &OtherWalletsSocket::readyRead);
        connect(m_tcp, kTcpError, this, [this](QAbstractSocket::SocketError) {
            if (m_tcp->state() != QAbstractSocket::ConnectedState) emit failed();
        });
    } else {
        m_local = new QLocalSocket(this);
        connect(m_local, &QLocalSocket::connected, this, &OtherWalletsSocket::connected);
        connect(m_local, &QLocalSocket::disconnected, this, &OtherWalletsSocket::disconnected);
        connect(m_local, &QLocalSocket::readyRead, this, &OtherWalletsSocket::readyRead);
        connect(m_local, kLocalError, this, [this](QLocalSocket::LocalSocketError) {
            if (m_local->state() != QLocalSocket::ConnectedState) emit failed();
        });
    }
}

void OtherWalletsSocket::connectTo(const QString &path, quint16 port)
{
    if (m_tcp)
        m_tcp->connectToHost(QHostAddress(QHostAddress::LocalHost), port);
    else
        m_local->connectToServer(path);
}

bool OtherWalletsSocket::isConnected() const
{
    return m_tcp ? m_tcp->state() == QAbstractSocket::ConnectedState
                 : m_local->state() == QLocalSocket::ConnectedState;
}

void OtherWalletsSocket::write(const QByteArray &data)
{
    if (m_tcp) m_tcp->write(data); else m_local->write(data);
}

QByteArray OtherWalletsSocket::readAll()
{
    return m_tcp ? m_tcp->readAll() : m_local->readAll();
}

void OtherWalletsSocket::abort()
{
    if (m_tcp) m_tcp->abort(); else m_local->abort();
}

void OtherWalletsSocket::disconnectFromServer()
{
    if (m_tcp) m_tcp->disconnectFromHost(); else m_local->disconnectFromServer();
}

QString OtherWalletsSocket::errorString() const
{
    return m_tcp ? m_tcp->errorString() : m_local->errorString();
}

OtherWalletsBridge::OtherWalletsBridge(QObject *parent)
    : OtherWalletsBridge(QString(), QString(), parent)
{
}

OtherWalletsBridge::OtherWalletsBridge(const QString &binaryPath, const QString &dataDir, QObject *parent)
    : QObject(parent)
    , m_binary(binaryPath.isEmpty() ? defaultBinaryPath() : binaryPath)
    , m_dataDir(dataDir.isEmpty() ? defaultDataDir() : dataDir)
{
    m_connectTimer.setSingleShot(true);
    connect(&m_connectTimer, &QTimer::timeout, this, &OtherWalletsBridge::tryConnect);
    m_eventDebounce.setSingleShot(true);
    m_eventDebounce.setInterval(300);
    connect(&m_eventDebounce, &QTimer::timeout, this, &OtherWalletsBridge::queryAll);
    m_payTimer.setInterval(2000);
    connect(&m_payTimer, &QTimer::timeout, this, &OtherWalletsBridge::pollPayment);
    m_tradeKeyTimer.setInterval(1000);
    connect(&m_tradeKeyTimer, &QTimer::timeout, this, &OtherWalletsBridge::pollTradeKey);
    if (!available())
        m_status = QStringLiteral("unavailable");
}

OtherWalletsBridge::~OtherWalletsBridge()
{
    shutdown();
}

QString OtherWalletsBridge::defaultBinaryPath()
{
    const QString env = qEnvironmentVariable("MONZERO_OTHER_WALLETS_BIN");
    if (!env.isEmpty())
        return env;
#ifdef Q_OS_WIN
    const QString name = QStringLiteral("monzero_wallet.exe");
#else
    const QString name = QStringLiteral("monzero_wallet");
#endif
    return QCoreApplication::applicationDirPath() + QStringLiteral("/wallets/") + name;
}

QString OtherWalletsBridge::defaultDataDir()
{
    // Same folder the app uses when started on its own, so both see the same wallets
    const QString env = qEnvironmentVariable("MONZERO_WALLET_DIR");
    if (!env.isEmpty())
        return QDir::cleanPath(env);
#ifdef Q_OS_WIN
    // The app's own default on Windows: %APPDATA%\<CompanyName>\<ProductName> of its Runner.rc
    // (cw_core/lib/root_dir.dart windowsAppCompany/windowsAppProduct), never Cake Wallet's folder
    const QString appData = qEnvironmentVariable("APPDATA");
    if (!appData.isEmpty())
        return QDir::cleanPath(appData + QStringLiteral("/org.monzero/Monzero Wallet"));
#endif
    return QDir::homePath() + QStringLiteral("/.config/monzero-wallet-app");
}

QString OtherWalletsBridge::loaderProblem(const QString &text)
{
    static const QRegularExpression glibc(QStringLiteral("GLIBC_([0-9]+\\.[0-9]+)'? not found"));
    const QRegularExpressionMatch m = glibc.match(text);
    if (m.hasMatch())
        return tr("This Linux is too old for the other-coins wallet: it needs glibc %1 or newer "
                  "(for example Ubuntu 24.04 or Debian 13). Your Monzero (XMZ) wallet is not affected.")
            .arg(m.captured(1));
    static const QRegularExpression lib(QStringLiteral("error while loading shared libraries: ([^:]+)"));
    const QRegularExpressionMatch l = lib.match(text);
    if (l.hasMatch())
        return tr("The other-coins wallet needs a system library that is missing: %1 "
                  "(GTK 3 is required). Your Monzero (XMZ) wallet is not affected.").arg(l.captured(1).trimmed());
    if (text.contains(QStringLiteral("cannot open display")) || text.contains(QStringLiteral("Gtk-WARNING **: cannot open")))
        return tr("The other-coins wallet could not open a window on this desktop.");
    return QString();
}

QString OtherWalletsBridge::exitCodeProblem(int exitCode)
{
    // Windows loader failures arrive as NTSTATUS exit codes, with nothing on stdout/stderr
    switch (quint32(exitCode)) {
    case 0xC0000135u:   // STATUS_DLL_NOT_FOUND
    case 0xC0000139u:   // STATUS_ENTRYPOINT_NOT_FOUND
    case 0xC000007Bu:   // STATUS_INVALID_IMAGE_FORMAT
        return tr("The other-coins wallet could not start because a file next to it is missing or "
                  "damaged (the wallets folder of this download). Unpack the download again. "
                  "Your Monzero (XMZ) wallet is not affected.");
    default:
        return QString();
    }
}

// The bundled Linux app is built against glibc 2.38 (Ubuntu 24.04, Debian 13)
static constexpr int kAppGlibcMajor = 2, kAppGlibcMinor = 38;

bool OtherWalletsBridge::glibcOlderThan(int major, int minor)
{
#if defined(__GLIBC__)
    const QStringList v = QString::fromLatin1(gnu_get_libc_version()).split(QLatin1Char('.'));
    const int ma = v.value(0).toInt(), mi = v.value(1).toInt();
    return ma < major || (ma == major && mi < minor);
#else
    Q_UNUSED(major); Q_UNUSED(minor);
    return false;
#endif
}

bool OtherWalletsBridge::appCannotRun() const
{
    if (m_loaderFailed)
        return true;
#if defined(Q_OS_LINUX)
    if (glibcOlderThan(kAppGlibcMajor, kAppGlibcMinor))
        return true;
#endif
    return false;
}

bool OtherWalletsBridge::available() const
{
    const QFileInfo fi(m_binary);
    return fi.isFile() && fi.isExecutable();
}

OtherWalletsSocket *OtherWalletsBridge::newSocket()
{
    return new OtherWalletsSocket(m_tcp, this);
}

bool OtherWalletsBridge::endpointReady()
{
    if (!m_tcp)
        return QFileInfo::exists(socketPath(m_dataDir));
    QFile f(portPath(m_dataDir));
    if (!f.open(QIODevice::ReadOnly))
        return false;
    bool ok = false;
    const uint port = f.read(32).trimmed().toUInt(&ok);
    if (!ok || port == 0 || port > 65535)
        return false;
    m_port = quint16(port);
    return true;
}

// Windows lets a process bring its window to the front only when the foreground process (the GUI,
// while the user clicks) allows it. Without this the app's taskbar button only flashes.
void OtherWalletsBridge::allowAppForeground()
{
#ifdef Q_OS_WIN
    ::AllowSetForegroundWindow(processRunning() ? DWORD(m_process->processId()) : ASFW_ANY);
#endif
}

void OtherWalletsBridge::setTiming(int retryMs, int startTimeoutMs, int eventDebounceMs)
{
    m_retryMs = retryMs;
    m_startTimeoutMs = startTimeoutMs;
    m_eventDebounce.setInterval(eventDebounceMs);
}

qint64 OtherWalletsBridge::processId() const
{
    return m_process ? m_process->processId() : 0;
}

bool OtherWalletsBridge::processRunning() const
{
    return m_process && m_process->state() != QProcess::NotRunning;
}

void OtherWalletsBridge::setStatus(const QString &status, const QString &message)
{
    if (m_status == status && m_message == message)
        return;
    m_status = status;
    m_message = message;
    emit changed();
}

void OtherWalletsBridge::clearData()
{
    m_wallets.clear();
    m_currentWallet.clear();
    m_balance.clear();
    m_history.clear();
    m_historyTotal = 0;
    m_receiveAddress.clear();
    m_dexWallets.clear();
    m_apiVersion = 0;
    emit changed();
}

void OtherWalletsBridge::activate()
{
    m_wantRunning = true;
    m_activatedOnce = true;
    m_shuttingDown = false;
    if (!available()) {
        setStatus(QStringLiteral("unavailable"));
        return;
    }
    if (m_main && m_main->isConnected()) {
        refresh();
        return;
    }
    if ((m_status == QStringLiteral("starting") || m_status == QStringLiteral("connecting")) && (m_main || m_connectTimer.isActive() || processRunning()))
        return;
    if (!m_tcp && socketPath(m_dataDir).toUtf8().size() >= 108) {
        setStatus(QStringLiteral("error"), tr("The wallet app's data folder path is too long for its local connection: %1").arg(m_dataDir));
        return;
    }
    // A running app (ours or one the user opened) is used as it is; otherwise tryConnect starts it
    setStatus(QStringLiteral("connecting"));
    m_connectStartedMs = QDateTime::currentMSecsSinceEpoch();
    tryConnect();
}

void OtherWalletsBridge::start()
{
    if (m_status == QStringLiteral("error") || m_status == QStringLiteral("stopped"))
        setStatus(QStringLiteral("stopped"));
    activate();
}

void OtherWalletsBridge::refresh()
{
    if (m_main && m_main->isConnected())
        queryAll();
}

void OtherWalletsBridge::startProcess(const QStringList &extraArgs)
{
    if (processRunning())
        return;
    if (!available()) {
        setStatus(QStringLiteral("unavailable"));
        return;
    }
    if (m_process)
        m_process->deleteLater();
    m_stderrTail.clear();
    auto *p = new QProcess(this);
    m_process = p;
    p->setProgram(m_binary);
    // Native separators: on Windows the app sees the same path form as when it picks the folder itself
    p->setArguments(QStringList{QStringLiteral("--data-dir"), QDir::toNativeSeparators(m_dataDir)} + extraArgs);
    p->setWorkingDirectory(QFileInfo(m_binary).absolutePath());
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    // The app brings its own libraries (lib/ next to it); never hand it ours
    env.remove(QStringLiteral("LD_LIBRARY_PATH"));
    env.remove(QStringLiteral("LD_PRELOAD"));
    p->setProcessEnvironment(env);
    p->setProcessChannelMode(QProcess::MergedChannels);
    connect(p, &QProcess::readyReadStandardOutput, this, [this, p]() {
        m_stderrTail += p->readAllStandardOutput();
        if (m_stderrTail.size() > kStderrTail)
            m_stderrTail = m_stderrTail.right(kStderrTail);
    });
    connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, p](int code, QProcess::ExitStatus st) { if (p == m_process) onProcessFinished(code, st); });
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError e) { if (p == m_process) onProcessError(e); });
    m_startedByGui = true;
    m_reachedApp = false;
    setStatus(QStringLiteral("starting"));
    m_connectStartedMs = QDateTime::currentMSecsSinceEpoch();
    qInfo() << "other wallets: starting" << m_binary << p->arguments();
    p->start();
    scheduleConnect();
}

void OtherWalletsBridge::scheduleConnect()
{
    if (!m_shuttingDown)
        m_connectTimer.start(m_retryMs);
}

bool OtherWalletsBridge::readToken()
{
    QFile f(m_dataDir + QStringLiteral("/ipc.token"));
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QByteArray t = f.read(256).trimmed();
    if (t.size() != 64)
        return false;
    m_token = t;
    return true;
}

void OtherWalletsBridge::tryConnect()
{
    if (m_shuttingDown || !m_wantRunning)
        return;
    if (m_main)
        return;   // a connection attempt is already running
    const bool ours = processRunning();
    const bool files = endpointReady() && readToken();
    if (!files) {
        if (ours) {
            if (QDateTime::currentMSecsSinceEpoch() - m_connectStartedMs > m_startTimeoutMs)
                setStatus(QStringLiteral("error"), tr("The wallet app is running but does not answer. Use \"Open app\" to see it."));
            scheduleConnect();
        } else if (m_status == QStringLiteral("stopped") || m_status == QStringLiteral("error")) {
            // Stopped: only watch for an app the user starts himself
            m_connectTimer.start(qMax(m_retryMs, 5000));
        } else if (QDateTime::currentMSecsSinceEpoch() < m_attachOnlyUntilMs) {
            scheduleConnect();   // our start handed over to a running app: wait for it, do not start again
        } else {
            startProcess(QStringList{QStringLiteral("--hidden")});
        }
        return;
    }
    openMain();
}

void OtherWalletsBridge::openMain()
{
    m_main = newSocket();
    m_mainBuf.clear();
    m_pending.clear();
    OtherWalletsSocket *s = m_main;
    connect(s, &OtherWalletsSocket::connected, this, [this, s]() {
        if (s != m_main) return;
        sendRequest(QStringLiteral("info"));
    });
    connect(s, &OtherWalletsSocket::readyRead, this, [this, s]() { if (s == m_main) onMainReadyRead(); });
    connect(s, &OtherWalletsSocket::disconnected, this, [this, s]() { if (s == m_main) onMainDisconnected(); });
    connect(s, &OtherWalletsSocket::failed, this, [this, s]() {
        if (s != m_main)
            return;
        // Not reachable (stale socket or port file after a crash, or the app is just coming up)
        m_main = nullptr;
        s->deleteLater();
        if (m_shuttingDown)
            return;
        if (processRunning() || QDateTime::currentMSecsSinceEpoch() < m_attachOnlyUntilMs) {
            scheduleConnect();
        } else if (m_status == QStringLiteral("stopped") || m_status == QStringLiteral("error")) {
            m_connectTimer.start(qMax(m_retryMs, 5000));
        } else {
            startProcess(QStringList{QStringLiteral("--hidden")});
        }
    });
    s->connectTo(socketPath(m_dataDir), m_port);
}

void OtherWalletsBridge::openEvents()
{
    if (m_events)
        return;
    m_events = newSocket();
    m_eventsBuf.clear();
    m_eventsSubscribed = false;
    OtherWalletsSocket *s = m_events;
    connect(s, &OtherWalletsSocket::connected, this, [this, s]() {
        if (s != m_events) return;
        QJsonObject req{{QStringLiteral("id"), 1}, {QStringLiteral("token"), QString::fromLatin1(m_token)},
                        {QStringLiteral("method"), QStringLiteral("events")}, {QStringLiteral("params"), QJsonObject()}};
        s->write(QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n');
    });
    connect(s, &OtherWalletsSocket::readyRead, this, [this, s]() { if (s == m_events) onEventsReadyRead(); });
    auto gone = [this, s]() {
        if (s != m_events) return;
        m_events = nullptr;
        m_eventsSubscribed = false;
        s->deleteLater();
    };
    connect(s, &OtherWalletsSocket::disconnected, this, gone);
    connect(s, &OtherWalletsSocket::failed, this, gone);
    s->connectTo(socketPath(m_dataDir), m_port);
}

void OtherWalletsBridge::closeSockets()
{
    m_pending.clear();
    for (OtherWalletsSocket **sp : {&m_main, &m_events}) {
        OtherWalletsSocket *s = *sp;
        *sp = nullptr;
        if (s) {
            s->disconnect(this);
            s->abort();
            s->deleteLater();
        }
    }
    m_eventsSubscribed = false;
}

void OtherWalletsBridge::sendRequest(const QString &method, const QJsonObject &params)
{
    if (!m_main || !m_main->isConnected())
        return;
    if (!allowedMethods().contains(method) || method == QStringLiteral("show") || method == QStringLiteral("events"))
        return;   // show runs on its own connection (it may wait for an unlock); events on the events one
    const qint64 id = m_nextId++;
    QJsonObject req{{QStringLiteral("id"), id}, {QStringLiteral("token"), QString::fromLatin1(m_token)},
                    {QStringLiteral("method"), method}, {QStringLiteral("params"), params}};
    m_pending.insert(id, Pending{method});
    m_main->write(QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n');
}

static bool takeLine(QByteArray &buf, QByteArray &line)
{
    const int nl = buf.indexOf('\n');
    if (nl < 0)
        return false;
    line = buf.left(nl);
    buf.remove(0, nl + 1);
    if (line.endsWith('\r'))
        line.chop(1);
    return true;
}

void OtherWalletsBridge::onMainReadyRead()
{
    OtherWalletsSocket *s = m_main;
    m_mainBuf += s->readAll();
    QByteArray line;
    while (m_main == s && takeLine(m_mainBuf, line)) {
        const QJsonObject o = QJsonDocument::fromJson(line).object();
        if (o.isEmpty())
            continue;
        if (o.contains(QStringLiteral("event")) && !o.contains(QStringLiteral("id"))) {
            m_eventDebounce.start();
            continue;
        }
        const qint64 id = o.value(QStringLiteral("id")).toVariant().toLongLong();
        if (!m_pending.contains(id))
            continue;
        const Pending p = m_pending.take(id);
        handleReply(p, o);
        if (p.method == QStringLiteral("tradeKeyStatus"))
            wipeBytes(line);   // it may have carried a key
    }
    if (m_main == s && m_mainBuf.size() > kMaxLine) {
        qWarning() << "other wallets: reply too long, reconnecting";
        closeSockets();
        scheduleConnect();
    }
}

void OtherWalletsBridge::onEventsReadyRead()
{
    m_eventsBuf += m_events->readAll();
    QByteArray line;
    while (takeLine(m_eventsBuf, line)) {
        const QJsonObject o = QJsonDocument::fromJson(line).object();
        if (o.contains(QStringLiteral("result")) && o.value(QStringLiteral("result")).toObject().value(QStringLiteral("subscribed")).toBool())
            m_eventsSubscribed = true;
        else if (o.contains(QStringLiteral("event")))
            m_eventDebounce.start();
    }
    if (m_eventsBuf.size() > kMaxLine)
        m_eventsBuf.clear();
}

void OtherWalletsBridge::handleReply(const Pending &p, const QJsonObject &reply)
{
    const QString code = reply.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString();
    if (code == QStringLiteral("unauthorized")) {
        // The app was restarted and made a new token: read it again. A pay it refused was never shown.
        if (p.method == QStringLiteral("pay")) {
            QVariantMap m = m_payment;
            m[QStringLiteral("state")] = QStringLiteral("failed");
            m[QStringLiteral("error")] = tr("Monzero Wallet was restarted, so the payment was not asked. Try again.");
            setPayment(m);
        }
        if ((p.method == QStringLiteral("tradeKey") || p.method == QStringLiteral("tradeKeyStatus")) && tradeKeyOpen(m_tradeKey.value(QStringLiteral("state")).toString()))
            finishTradeKey(QStringLiteral("failed"), tr("Monzero Wallet was restarted, so the order was not placed. Place it again."));
        closeSockets();
        setStatus(QStringLiteral("connecting"));
        scheduleConnect();
        return;
    }
    if (p.method == QStringLiteral("info")) {
        if (code == QStringLiteral("starting")) {
            setStatus(QStringLiteral("starting"));
            QTimer::singleShot(m_retryMs, this, [this]() { sendRequest(QStringLiteral("info")); });
            return;
        }
        if (!code.isEmpty()) {
            setStatus(QStringLiteral("error"), reply.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString());
            return;
        }
        const QJsonObject r = reply.value(QStringLiteral("result")).toObject();
        if (r.value(QStringLiteral("state")).toString() == QStringLiteral("starting")) {
            setStatus(QStringLiteral("starting"));
            QTimer::singleShot(m_retryMs, this, [this]() { sendRequest(QStringLiteral("info")); });
            return;
        }
        m_appVersion = r.value(QStringLiteral("version")).toString();
        m_apiVersion = r.value(QStringLiteral("apiVersion")).toInt();
        m_reachedApp = true;
        openEvents();
        sendRequest(QStringLiteral("wallets"));
        if (m_apiVersion >= 2)
            sendRequest(QStringLiteral("dexWallets"));
        if (payStateOpen(m_payment.value(QStringLiteral("state")).toString()))
            pollPayment();
        if (m_apiVersion >= 3) {
            sendTradeHolds();
            if (tradeKeyOpen(m_tradeKey.value(QStringLiteral("state")).toString()))
                pollTradeKey();
        }
        if (r.value(QStringLiteral("locked")).toBool()) {
            m_currentWallet.clear();
            m_balance.clear();
            m_history.clear();
            m_historyTotal = 0;
            m_receiveAddress.clear();
            setStatus(QStringLiteral("locked"));
            emit changed();
            return;
        }
        const QVariantMap w = r.value(QStringLiteral("wallet")).toObject().toVariantMap();
        if (w.value(QStringLiteral("name")) != m_currentWallet.value(QStringLiteral("name"))) {
            // Another wallet: drop the old one's numbers at once
            m_balance.clear();
            m_history.clear();
            m_historyTotal = 0;
            m_receiveAddress.clear();
        }
        m_currentWallet = w;
        setStatus(QStringLiteral("ready"));
        emit changed();
        queryWalletData();
        return;
    }
    if (p.method == QStringLiteral("tradeHolds")) {
        if (!code.isEmpty())
            qWarning() << "other wallets: tradeHolds failed:" << code;
        return;
    }
    if (p.method == QStringLiteral("tradeKey") || p.method == QStringLiteral("tradeKeyStatus")) {
        const QString message = reply.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
        if (!tradeKeyOpen(m_tradeKey.value(QStringLiteral("state")).toString()))
            return;
        if (!code.isEmpty()) {
            if (p.method == QStringLiteral("tradeKeyStatus") && code != QStringLiteral("not_found"))
                return;   // asked again on the next poll
            finishTradeKey(QStringLiteral("failed"),
                code == QStringLiteral("busy") ? tr("Monzero Wallet is already showing another order. Answer it there first.")
                : code == QStringLiteral("starting") ? tr("Monzero Wallet is still starting. Place the order again in a moment.")
                : code == QStringLiteral("not_found") && p.method == QStringLiteral("tradeKey")
                    ? tr("Monzero Wallet has no such %1 wallet. Create or restore one in the Wallets area first.").arg(m_tradeKey.value(QStringLiteral("network")).toString())
                : code == QStringLiteral("not_found") ? tr("Monzero Wallet no longer knows this order (it was restarted). Place it again.")
                : tr("Monzero Wallet refused the order: %1").arg(message.isEmpty() ? code : message));
            return;
        }
        const QJsonObject r = reply.value(QStringLiteral("result")).toObject();
        const QString id = r.value(QStringLiteral("requestId")).toString();
        if (p.method == QStringLiteral("tradeKey")) {
            m_tradeKey[QStringLiteral("requestId")] = id;
        } else if (id != m_tradeKey.value(QStringLiteral("requestId")).toString()) {
            return;   // an older request
        }
        const QString state = r.value(QStringLiteral("state")).toString();
        if (state == QStringLiteral("granted")) {
            QByteArray key = r.value(QStringLiteral("key")).toString().toLatin1();
            if (key.isEmpty()) {
                finishTradeKey(QStringLiteral("failed"), tr("Monzero Wallet confirmed the order but gave no key. Place it again."));
                return;
            }
            finishTradeKey(QStringLiteral("granted"), QString(), r.value(QStringLiteral("address")).toString(), key);
            wipeBytes(key);
        } else if (state == QStringLiteral("declined") || state == QStringLiteral("failed") || state == QStringLiteral("expired")
                   || state == QStringLiteral("delivered")) {
            // delivered without us seeing the key: someone else picked it up; treat as failed
            finishTradeKey(state == QStringLiteral("declined") ? state : QStringLiteral("failed"),
                           r.value(QStringLiteral("error")).toString().left(300).isEmpty() && state == QStringLiteral("delivered")
                               ? tr("The order's key was picked up elsewhere, so nothing was placed. Place the order again.")
                               : r.value(QStringLiteral("error")).toString().left(300));
        } else {
            m_tradeKey[QStringLiteral("state")] = QStringLiteral("waiting");
            if (!m_tradeKeyTimer.isActive())
                m_tradeKeyTimer.start();
            emit changed();
        }
        return;
    }
    if (p.method == QStringLiteral("pay") || p.method == QStringLiteral("payStatus")) {
        const QString message = reply.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
        if (p.method == QStringLiteral("payStatus") && code == QStringLiteral("not_found")) {
            QVariantMap m = m_payment;
            m[QStringLiteral("state")] = QStringLiteral("unknown");
            m[QStringLiteral("error")] = tr("Monzero Wallet no longer knows this payment (it was restarted). Check its history before paying again.");
            setPayment(m);
        } else if (code == QStringLiteral("starting")) {
            // pay is refused while the app loads: nothing was asked yet
            QVariantMap m = m_payment;
            m[QStringLiteral("state")] = QStringLiteral("failed");
            m[QStringLiteral("error")] = tr("Monzero Wallet is still starting. Try again in a moment.");
            setPayment(m);
        } else if (!code.isEmpty()) {
            if (p.method == QStringLiteral("pay")) {
                QVariantMap m = m_payment;
                m[QStringLiteral("state")] = QStringLiteral("failed");
                m[QStringLiteral("error")] = code == QStringLiteral("busy")
                        ? tr("Monzero Wallet is already showing another payment. Answer it there first.")
                        : code == QStringLiteral("not_found")
                        ? tr("Monzero Wallet has no %1 wallet. Create or restore one in the Wallets area first.").arg(payNetwork(m.value(QStringLiteral("coin")).toString()))
                        : tr("Monzero Wallet refused the payment: %1").arg(message.isEmpty() ? code : message);
                setPayment(m);
            } else {
                qWarning() << "other wallets: payStatus failed:" << code;
            }
        } else {
            QVariantMap m = reply.value(QStringLiteral("result")).toObject().toVariantMap();
            // a reply for an older payment never replaces a newer one
            const QString id = m_payment.value(QStringLiteral("payId")).toString();
            if (p.method == QStringLiteral("pay") || id.isEmpty() || id == m.value(QStringLiteral("payId")).toString())
                setPayment(m);
        }
        return;
    }
    if (code == QStringLiteral("locked")) {
        m_currentWallet.clear();
        m_balance.clear();
        m_history.clear();
        m_historyTotal = 0;
        m_receiveAddress.clear();
        setStatus(QStringLiteral("locked"));
        emit changed();
        return;
    }
    if (code == QStringLiteral("starting")) {
        setStatus(QStringLiteral("starting"));
        QTimer::singleShot(m_retryMs, this, [this]() { sendRequest(QStringLiteral("info")); });
        return;
    }
    if (!code.isEmpty()) {
        qWarning() << "other wallets:" << p.method << "failed:" << code;
        return;
    }
    const QJsonValue result = reply.value(QStringLiteral("result"));
    if (p.method == QStringLiteral("wallets")) {
        m_wallets = result.toArray().toVariantList();
    } else if (p.method == QStringLiteral("balance")) {
        m_balance = result.toObject().toVariantMap();
    } else if (p.method == QStringLiteral("history")) {
        const QJsonObject h = result.toObject();
        m_history = h.value(QStringLiteral("items")).toArray().toVariantList();
        m_historyTotal = h.value(QStringLiteral("total")).toInt();
    } else if (p.method == QStringLiteral("receiveAddress")) {
        m_receiveAddress = result.toObject().value(QStringLiteral("address")).toString();
    } else if (p.method == QStringLiteral("dexWallets")) {
        m_dexWallets = result.toObject().value(QStringLiteral("wallets")).toArray().toVariantList();
    }
    emit changed();
}

bool OtherWalletsBridge::canTradeFromWallets() const
{
    return m_apiVersion >= 3 && (m_status == QStringLiteral("ready") || m_status == QStringLiteral("locked"))
           && m_main && m_main->isConnected();
}

bool OtherWalletsBridge::requestTradeKey(const QString &network, const QString &wallet, const QString &order)
{
    if (tradeKeyOpen(m_tradeKey.value(QStringLiteral("state")).toString()) || !canTradeFromWallets())
        return false;
    if (network != QStringLiteral("ETH") && network != QStringLiteral("BNB") && network != QStringLiteral("SOL"))
        return false;
    const QString text = order.trimmed().left(300);
    if (text.isEmpty())
        return false;
    QJsonObject params{{QStringLiteral("network"), network}, {QStringLiteral("order"), text}};
    if (!wallet.isEmpty())
        params.insert(QStringLiteral("wallet"), wallet);
    m_tradeKey = QVariantMap{{QStringLiteral("state"), QStringLiteral("requesting")}, {QStringLiteral("network"), network},
                             {QStringLiteral("wallet"), wallet}};
    sendRequest(QStringLiteral("tradeKey"), params);
    allowAppForeground();
    emit changed();
    return true;
}

void OtherWalletsBridge::pollTradeKey()
{
    const QString id = m_tradeKey.value(QStringLiteral("requestId")).toString();
    if (id.isEmpty() || !tradeKeyOpen(m_tradeKey.value(QStringLiteral("state")).toString())) {
        m_tradeKeyTimer.stop();
        return;
    }
    sendRequest(QStringLiteral("tradeKeyStatus"), QJsonObject{{QStringLiteral("requestId"), id}});
}

void OtherWalletsBridge::finishTradeKey(const QString &state, const QString &error, const QString &address, QByteArray key)
{
    m_tradeKeyTimer.stop();
    m_tradeKey[QStringLiteral("state")] = state == QStringLiteral("granted") ? QStringLiteral("delivered") : state;
    if (!error.isEmpty())
        m_tradeKey[QStringLiteral("error")] = error;
    const QString network = m_tradeKey.value(QStringLiteral("network")).toString();
    if (m_tradeKeyHandler)
        m_tradeKeyHandler(state, error, network, address, key);
    wipeBytes(key);
    emit changed();
}

void OtherWalletsBridge::setTradeHolds(const QVariantList &holds)
{
    m_holds = holds;
    m_holdsSet = true;
    sendTradeHolds();
}

void OtherWalletsBridge::sendTradeHolds()
{
    if (!m_holdsSet || m_apiVersion < 3 || !m_main || !m_main->isConnected())
        return;
    QJsonArray list;
    for (const QVariant &v : m_holds) {
        const QVariantMap h = v.toMap();
        list.append(QJsonObject{{QStringLiteral("network"), h.value(QStringLiteral("network")).toString()},
                                {QStringLiteral("address"), h.value(QStringLiteral("address")).toString()}});
        if (list.size() >= 50) break;
    }
    sendRequest(QStringLiteral("tradeHolds"), QJsonObject{{QStringLiteral("holds"), list}});
}

bool OtherWalletsBridge::canPay() const
{
    return m_apiVersion >= 2 && (m_status == QStringLiteral("ready") || m_status == QStringLiteral("locked"))
           && m_main && m_main->isConnected();
}

QVariantMap OtherWalletsBridge::dexWalletFor(const QString &coin) const
{
    const QString network = payNetwork(coin);
    QVariantMap first;
    for (const QVariant &v : m_dexWallets) {
        const QVariantMap w = v.toMap();
        if (w.value(QStringLiteral("network")).toString() != network)
            continue;
        if (w.value(QStringLiteral("preferred")).toBool())
            return w;
        if (first.isEmpty())
            first = w;
    }
    return first;
}

bool OtherWalletsBridge::pay(const QString &coin, const QString &amount, const QString &to,
                             const QString &wallet, const QString &purpose)
{
    QVariantMap m{{QStringLiteral("state"), QStringLiteral("requesting")}, {QStringLiteral("coin"), coin},
                  {QStringLiteral("amount"), amount}, {QStringLiteral("to"), to}, {QStringLiteral("wallet"), wallet}};
    auto refuse = [&](const QString &why) {
        m[QStringLiteral("state")] = QStringLiteral("failed");
        m[QStringLiteral("error")] = why;
        setPayment(m);
        return false;
    };
    // One at a time; the open one stays in `payment` (its outcome must not be lost)
    if (payStateOpen(m_payment.value(QStringLiteral("state")).toString()))
        return false;
    if (!payCoins().contains(coin))
        return refuse(tr("%1 cannot be paid from Monzero Wallet.").arg(coin));
    static const QRegularExpression amountRe(QStringLiteral("^[0-9]{1,12}(\\.[0-9]{1,18})?$"));
    if (!amountRe.match(amount).hasMatch() || !amount.contains(QRegularExpression(QStringLiteral("[1-9]"))))
        return refuse(tr("Enter the amount to pay."));
    static const QRegularExpression evmRe(QStringLiteral("^0x[0-9a-fA-F]{40}$"));
    static const QRegularExpression solRe(QStringLiteral("^[1-9A-HJ-NP-Za-km-z]{32,44}$"));
    if (!(payNetwork(coin) == QStringLiteral("SOL") ? solRe : evmRe).match(to).hasMatch())
        return refuse(tr("The trading account address is not ready yet."));
    if (!canPay())
        return refuse(m_apiVersion > 0 && m_apiVersion < 2
                      ? tr("This Monzero Wallet app is too old to pay into trading accounts. Update Monzero.")
                      : tr("Monzero Wallet is not running. Open the Wallets area to start it."));
    QJsonObject params{{QStringLiteral("coin"), coin}, {QStringLiteral("amount"), amount}, {QStringLiteral("to"), to}};
    if (!wallet.isEmpty())
        params.insert(QStringLiteral("wallet"), wallet);
    if (!purpose.trimmed().isEmpty())
        params.insert(QStringLiteral("purpose"), purpose.trimmed().left(160));
    setPayment(m);
    sendRequest(QStringLiteral("pay"), params);
    allowAppForeground();
    return true;
}

void OtherWalletsBridge::clearPayment()
{
    if (payStateOpen(m_payment.value(QStringLiteral("state")).toString()))
        return;   // still open in the app: the outcome must not be lost
    setPayment(QVariantMap());
}

void OtherWalletsBridge::setPayment(const QVariantMap &p)
{
    m_payment = p;
    const QString state = p.value(QStringLiteral("state")).toString();
    if (payStateOpen(state) && !p.value(QStringLiteral("payId")).toString().isEmpty()) {
        if (!m_payTimer.isActive())
            m_payTimer.start();
    } else {
        m_payTimer.stop();
    }
    emit changed();
}

void OtherWalletsBridge::pollPayment()
{
    const QString id = m_payment.value(QStringLiteral("payId")).toString();
    if (id.isEmpty() || !payStateOpen(m_payment.value(QStringLiteral("state")).toString())) {
        m_payTimer.stop();
        return;
    }
    sendRequest(QStringLiteral("payStatus"), QJsonObject{{QStringLiteral("payId"), id}});
}

void OtherWalletsBridge::queryAll()
{
    sendRequest(QStringLiteral("info"));
}

void OtherWalletsBridge::queryWalletData()
{
    sendRequest(QStringLiteral("balance"));
    sendRequest(QStringLiteral("history"), QJsonObject{{QStringLiteral("limit"), kHistoryRows}, {QStringLiteral("offset"), 0}});
    sendRequest(QStringLiteral("receiveAddress"));
}

void OtherWalletsBridge::onMainDisconnected()
{
    if (tradeKeyOpen(m_tradeKey.value(QStringLiteral("state")).toString()))
        finishTradeKey(QStringLiteral("failed"), tr("The connection to Monzero Wallet was lost, so the order was not placed. If Monzero Wallet still shows it, cancel it there."));
    // A pay sent but not yet answered: the app may or may not show it
    if (m_payment.value(QStringLiteral("state")).toString() == QStringLiteral("requesting")) {
        QVariantMap m = m_payment;
        m[QStringLiteral("state")] = QStringLiteral("unknown");
        m[QStringLiteral("error")] = tr("The connection to Monzero Wallet was lost. If it shows a payment, answer it there; check its history before paying again.");
        setPayment(m);
    }
    closeSockets();
    if (m_shuttingDown)
        return;
    clearData();
    if (processRunning()) {
        // Ours is still running (or is just being reaped): try again; onProcessFinished settles it
        setStatus(QStringLiteral("connecting"));
        m_connectStartedMs = QDateTime::currentMSecsSinceEpoch();
        scheduleConnect();
    } else {
        // The app was closed (or crashed): show Start, and watch for the user starting it himself
        setStatus(QStringLiteral("stopped"), tr("The wallet app was closed."));
        if (m_wantRunning)
            m_connectTimer.start(qMax(m_retryMs, 5000));
    }
}

void OtherWalletsBridge::onProcessError(QProcess::ProcessError err)
{
    if (err != QProcess::FailedToStart || m_shuttingDown)
        return;
    m_startedByGui = false;
    m_connectTimer.stop();
    setStatus(QStringLiteral("error"), tr("The wallet app could not be started: %1").arg(m_process ? m_process->errorString() : QString()));
}

void OtherWalletsBridge::onProcessFinished(int exitCode, QProcess::ExitStatus st)
{
    if (m_process)
        m_stderrTail += m_process->readAllStandardOutput();
    const QString out = QString::fromUtf8(m_stderrTail);
    const bool wasReady = m_reachedApp;
    m_reachedApp = false;
    m_startedByGui = false;
    if (m_shuttingDown)
        return;
    qInfo() << "other wallets: app exited" << exitCode << (st == QProcess::CrashExit ? "crash" : "");
    if (!wasReady && st == QProcess::NormalExit && exitCode == 0 && !m_main) {
        // A second start for the same data folder hands over to the running app and exits 0:
        // use that one
        setStatus(QStringLiteral("connecting"));
        m_connectStartedMs = QDateTime::currentMSecsSinceEpoch();
        m_attachOnlyUntilMs = m_connectStartedMs + m_startTimeoutMs;
        scheduleConnect();
        return;
    }
    closeSockets();
    clearData();
    m_connectTimer.stop();
    QString loader = loaderProblem(out);
    if (loader.isEmpty() && st == QProcess::NormalExit)
        loader = exitCodeProblem(exitCode);
    if (!loader.isEmpty()) {
        m_loaderFailed = true;
        setStatus(QStringLiteral("error"), loader);
        return;
    }
    if (st == QProcess::CrashExit || exitCode != 0) {
        QString last = out.trimmed().section(QLatin1Char('\n'), -1).trimmed();
        if (last.size() > 200)
            last = last.left(200) + QStringLiteral("…");
        setStatus(QStringLiteral("stopped"), wasReady
                  ? tr("The wallet app stopped unexpectedly.")
                  : tr("The wallet app could not start (exit code %1). %2").arg(exitCode).arg(last));
    } else {
        setStatus(QStringLiteral("stopped"), tr("The wallet app was closed."));
    }
    if (m_wantRunning)
        m_connectTimer.start(qMax(m_retryMs, 5000));   // pick up an app the user starts himself
}

void OtherWalletsBridge::show(const QString &screen, const QString &wallet)
{
    if (!allowedScreens().contains(screen)) {
        emit showFinished(false, QStringLiteral("invalid screen"));
        return;
    }
    m_wantRunning = true;
    if (!available()) {
        setStatus(QStringLiteral("unavailable"));
        emit showFinished(false, QStringLiteral("unavailable"));
        return;
    }
    const bool connected = m_main && m_main->isConnected();
    if (!connected && !processRunning()) {
        // Not running: start it with the screen asked for (the app opens it after the unlock)
        QStringList args;
        if (!screen.isEmpty())
            args << QStringLiteral("--show") << screen;
        if (!wallet.isEmpty())
            args << QStringLiteral("--wallet") << wallet;
        if (args.isEmpty())
            args << QStringLiteral("--show") << QStringLiteral("home");
        closeSockets();
        startProcess(args);
        emit showFinished(true, QString());
        return;
    }
    if (!endpointReady() || !readToken()) {
        emit showFinished(false, QStringLiteral("not ready"));
        return;
    }
    allowAppForeground();
    // Own connection: a show may wait (up to 5 min in the app) for the user to unlock
    OtherWalletsSocket *s = newSocket();
    auto buf = std::make_shared<QByteArray>();
    QJsonObject params;
    if (!screen.isEmpty())
        params.insert(QStringLiteral("screen"), screen);
    if (!wallet.isEmpty())
        params.insert(QStringLiteral("wallet"), wallet);
    const QJsonObject req{{QStringLiteral("id"), 1}, {QStringLiteral("token"), QString::fromLatin1(m_token)},
                          {QStringLiteral("method"), QStringLiteral("show")}, {QStringLiteral("params"), params}};
    connect(s, &OtherWalletsSocket::connected, s, [s, req]() {
        s->write(QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n');
    });
    connect(s, &OtherWalletsSocket::readyRead, this, [this, s, buf]() {
        *buf += s->readAll();
        QByteArray line;
        while (takeLine(*buf, line)) {
            const QJsonObject o = QJsonDocument::fromJson(line).object();
            if (o.contains(QStringLiteral("event")) && !o.contains(QStringLiteral("id")))
                continue;
            const QJsonObject err = o.value(QStringLiteral("error")).toObject();
            emit showFinished(err.isEmpty(), err.value(QStringLiteral("message")).toString());
            s->disconnect(this);
            s->disconnectFromServer();
            s->deleteLater();
            return;
        }
    });
    connect(s, &OtherWalletsSocket::failed, this, [this, s]() {
        s->disconnect(this);
        s->deleteLater();
        emit showFinished(false, s->errorString());
    });
    s->connectTo(socketPath(m_dataDir), m_port);
}

void OtherWalletsBridge::shutdown()
{
    if (m_shuttingDown)
        return;
    m_shuttingDown = true;
    m_wantRunning = false;
    m_connectTimer.stop();
    m_eventDebounce.stop();
    closeSockets();
    if (m_startedByGui && processRunning()) {
        QProcess *p = m_process;
        qInfo() << "other wallets: stopping the wallet app the GUI started";
        p->terminate();
        if (!p->waitForFinished(5000)) {
            p->kill();
            p->waitForFinished(2000);
        }
    }
    m_startedByGui = false;
}
