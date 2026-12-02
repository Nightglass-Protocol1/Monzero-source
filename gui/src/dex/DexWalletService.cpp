#include "DexWalletService.h"
#include "BackendExecutable.h"
#include "SwapWalletRpcProcess.h"
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QLockFile>
#include <QSaveFile>
#include <QFileInfo>
#include <QDateTime>
#include <QJsonArray>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QTcpServer>
#include <QUuid>
#include <QThread>
#ifdef Q_OS_LINUX
#include <csignal>
#include <sys/types.h>
#endif
#include <sodium.h>

namespace {
const QString RequestSchema="monzero-xmz-evm-helper-request-v1";
const QString WalletName="dex";
// The trading wallet's service binding (a fixed id; the folder is the app's own)
const QString MainServiceId="6d6f6e7a-6572-4f64-8578-77616c6c6574";
const QString ClaimServiceId="6d6f6e7a-6572-4f64-8578-636c61696d73";
const QString ObserverServiceId="6d6f6e7a-6572-4f64-8578-6f6273657276";
// The Monero trading wallet's binding (its own folder and id)
const QString XmrServiceId="6d6f6e7a-6572-4f64-8578-786d72776c74";
// A port kept next to a service folder: the service binding records it, so a restart reuses it
quint16 keptPort(const QString &path,quint16 fresh) {
    QFile f(path);
    if (f.open(QIODevice::ReadOnly)) {bool ok=false;const auto p=f.readAll().trimmed().toUInt(&ok);if (ok && p>1024 && p<65536) return quint16(p);}
    QFile w(path);
    if (fresh && w.open(QIODevice::WriteOnly|QIODevice::Truncate)) {w.write(QByteArray::number(fresh));w.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner);}
    return fresh;
}
// A trade's service id: BTC/LTC trade ids are UUIDs; an EVM trade id (0x + 64 hex) gives one from its first 16 bytes
QString serviceId(const QString &tradeId) {
    const QUuid direct(tradeId);
    if (!direct.isNull() && direct.toString(QUuid::WithoutBraces)==tradeId) return tradeId;
    static const QRegularExpression hash("\\A0x[0-9a-f]{64}\\z");
    if (!hash.match(tradeId).hasMatch()) return {};
    return QUuid::fromRfc4122(QByteArray::fromHex(tradeId.mid(2,32).toLatin1())).toString(QUuid::WithoutBraces);
}
bool privateDir(const QString &path) {
    return QDir().mkpath(path) && QFile::setPermissions(path,QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner);
}
}

DexWalletService::DexWalletService(QObject *parent):QObject(parent) {
    m_poll.setInterval(30000);
    connect(&m_poll,&QTimer::timeout,this,[this]{refresh();});
    m_restartRetry.setSingleShot(true);m_restartRetry.setInterval(5000);
    connect(&m_restartRetry,&QTimer::timeout,this,[this]{restartWhenIdle();});
}
DexWalletService::~DexWalletService() {stop();}

quint16 DexWalletService::freePort() {
    QTcpServer probe;
    if (!probe.listen(QHostAddress::LocalHost,0)) return 0;
    const auto port=probe.serverPort();probe.close();return port;
}

bool DexWalletService::setCoin(const QString &coin,const QString &daemonHost) {
    static const QRegularExpression host("\\A[A-Za-z0-9]([A-Za-z0-9.-]{0,251}[A-Za-z0-9])?\\z");
    if (m_state!="unconfigured" || (coin!="xmz" && coin!="xmr") || !host.match(daemonHost).hasMatch()) return false;
    m_coin=coin;m_daemonHost=daemonHost;return true;
}

bool DexWalletService::setDaemon(const QString &host,quint16 port) {
    static const QRegularExpression name("\\A[A-Za-z0-9]([A-Za-z0-9.-]{0,251}[A-Za-z0-9])?\\z");
    if (m_state=="unconfigured" || port==0 || !name.match(host).hasMatch()) return false;
    const quint16 connect=port==m_daemonPort ? 0 : port;
    if (host==m_daemonHost && connect==m_connectPort) return true;
    m_daemonHost=host;m_connectPort=connect;
    qWarning("DEX wallets: node %s",qPrintable(daemonAddress()));
    // Not started yet: start() uses it. Running: move once nothing depends on the services.
    if (m_state!="configured") {m_restartWanted=true;restartWhenIdle();}
    return true;
}

void DexWalletService::restartWhenIdle() {
    if (!m_restartWanted || m_restarting) return;
    if (m_state=="configured" || m_state=="unconfigured") {m_restartWanted=false;return;}
    if (m_stopping) return;   // the app is closing
    if (!m_trades.isEmpty() || m_running>0 || (m_idle && !m_idle())) {m_restartRetry.start();return;}
    m_restartWanted=false;m_restarting=true;
    QList<QPointer<SwapWalletRpcProcess>> old{m_main,m_claim,m_observer};
    stop();
    m_state="starting";m_wallet={};emit changed();
    startWhenStopped(old,0);
}

void DexWalletService::startWhenStopped(QList<QPointer<SwapWalletRpcProcess>> old,int tries) {
    bool running=false;
    for (const auto &s:old) if (s && s->processId()!=0) running=true;
    if (running && tries<240) {QTimer::singleShot(250,this,[this,old,tries]{startWhenStopped(old,tries+1);});return;}
    m_restarting=false;
    if (running) {m_state="failed";m_error=tr("The DEX wallet service could not be moved to the new node; restart the app.");emit changed();return;}
    for (const auto &s:old) if (s) s->deleteLater();
    m_state="stopped";
    start();
}

bool DexWalletService::configure(const QString &root,const QString &walletRpc,const QString &walletRpcSha256,quint16 daemonPort,
        const QString &networkFlag,const QString &helper,const QString &helperSha256) {
    if (m_state!="unconfigured" || !QDir::isAbsolutePath(root) || daemonPort==0
        || !BackendExecutable::matches(walletRpc,walletRpcSha256) || !BackendExecutable::matches(helper,helperSha256)
        || (!networkFlag.isEmpty() && networkFlag!="--testnet" && networkFlag!="--stagenet")) return false;
    m_root=QDir::cleanPath(root);m_walletRpc=walletRpc;m_walletRpcSha256=walletRpcSha256;m_daemonPort=daemonPort;
    m_networkFlag=networkFlag;m_helper=helper;m_helperSha256=helperSha256;
    m_lastSend=loadLastSend();
    m_state="configured";emit changed();return true;
}

void DexWalletService::writePid(const QString &path,qint64 pid) {
    QFile f(path);
    if (pid>0 && f.open(QIODevice::WriteOnly|QIODevice::Truncate)) {f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner);f.write(QByteArray::number(pid));}
}

bool DexWalletService::makePasswordFile(const QString &path) {
    if (QFile::exists(path)) return true;
    QByteArray secret(24,'\0');randombytes_buf(secret.data(),secret.size());
    auto hex=secret.toHex();sodium_memzero(secret.data(),secret.size());
    QFile f(path);
    const bool ok=f.open(QIODevice::WriteOnly|QIODevice::NewOnly) && f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner) && f.write(hex)==hex.size();
    sodium_memzero(hex.data(),hex.size());
    return ok;
}

// After the app was closed abruptly, an app service is left "active" or "recovery-required". The
// app's own services hold no swap state (only wallet files), so once nothing holds the lock or
// port they may resume. Per-trade swap services never take this path.
// A service left running by an app that was killed: stopped only when it is verifiably ours (the
// wallet RPC the app runs, serving this very folder), never another program on the port
bool DexWalletService::stopLeftover(const QString &serviceDir,const QString &pidPath) {
#ifdef Q_OS_LINUX
    QFile f(pidPath);
    if (!f.open(QIODevice::ReadOnly)) return false;
    bool ok=false;const auto pid=f.readAll().trimmed().toLongLong(&ok);
    if (!ok || pid<=1) return false;
    const auto proc=QStringLiteral("/proc/%1").arg(pid);
    // This build's wallet RPC, or the same program of an earlier version installed in another folder
    // (an upgrade unpacks next to the old one): the service's own wallet folder in its command line
    // (checked below) makes it ours
    const auto exe=QFileInfo(proc+"/exe").symLinkTarget();
    const auto exeName=QFileInfo(exe).fileName();
    if (exe!=QFileInfo(m_walletRpc).canonicalFilePath() && exeName!=QLatin1String("monzero-wallet-rpc") && exeName!=QLatin1String("monero-wallet-rpc")) return false;
    QFile cmd(proc+"/cmdline");
    if (!cmd.open(QIODevice::ReadOnly) || !cmd.readAll().split('\0').contains(QFile::encodeName(serviceDir+"/wallets"))) return false;
    ::kill(pid_t(pid),SIGTERM);
    for (int i=0;i<100 && QFileInfo::exists(proc);++i) QThread::msleep(100);
    if (QFileInfo::exists(proc)) {::kill(pid_t(pid),SIGKILL);QThread::msleep(300);}
    qWarning("DEX wallet service %s: stopped one left running by an earlier session",qPrintable(QFileInfo(serviceDir).fileName()));
    return !QFileInfo::exists(proc);
#else
    Q_UNUSED(serviceDir);Q_UNUSED(pidPath);return false;
#endif
}

bool DexWalletService::resumeAfterUncleanExit(const QString &serviceDir,const QString &portPath) {
    if (!QFileInfo::exists(serviceDir+"/service.binding")) return true;
    const auto statePath=serviceDir+"/service.state";
    QFile state(statePath);
    const auto recorded=state.open(QIODevice::ReadOnly) ? state.read(65) : QByteArray();state.close();
    if (recorded=="monzero-swap-rpc-v1\nstopped\n") return true;
    QLockFile lock(serviceDir+"/service.lock");lock.setStaleLockTime(0);
    const quint16 port=keptPort(portPath,0);
    const auto portFree=[port]{QTcpServer probe;const bool free=port && probe.listen(QHostAddress::LocalHost,port);probe.close();return free;};
    // Another running copy of the app holds the lock: its service is live, never a leftover
    if (!lock.tryLock(0)) {m_error=tr("The DEX wallets are in use by another copy of the app.");return false;}
    if (!portFree()) {
        // Possibly our own service, orphaned when the app was killed
        const auto pidPath=QString(portPath).replace(QStringLiteral(".port"),QStringLiteral(".pid"));
        if (stopLeftover(serviceDir,pidPath)) for (int i=0;i<50 && !portFree();++i) QThread::msleep(100);
    }
    if (!portFree()) {m_error=tr("A DEX wallet service is still running from an earlier session.");return false;}
    for (const auto &name:QDir(serviceDir).entryList({"monzero-wallet-rpc.*.login","monero-wallet-rpc.*.login"},QDir::Files)) QFile::remove(serviceDir+"/"+name);
    QSaveFile reset(statePath);
    const QByteArray stopped="monzero-swap-rpc-v1\nstopped\n";
    const bool ok=reset.open(QIODevice::WriteOnly) && reset.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner)
        && reset.write(stopped)==stopped.size() && reset.commit();
    lock.unlock();
    if (!ok) {m_error=tr("A DEX wallet service could not be resumed.");return false;}
    qWarning("DEX wallet service %s: resumed after an unclean exit",qPrintable(QFileInfo(serviceDir).fileName()));
    return true;
}

bool DexWalletService::startService(const QString &name,const QString &id,QPointer<SwapWalletRpcProcess> &slot,quint16 &port,std::function<void()> listening) {
    const auto serviceDir=m_root+"/"+name,portPath=m_root+"/"+name+".port";
    if ((!QFileInfo::exists(serviceDir) && !privateDir(serviceDir)) || !resumeAfterUncleanExit(serviceDir,portPath)) return false;
    auto *service=new SwapWalletRpcProcess(this);
    slot=service;port=keptPort(portPath,freePort());
    service->setNetworkFlag(m_networkFlag);service->setDaemonHost(m_daemonHost);
    if (m_connectPort) service->setDaemonPort(m_connectPort);
    if (m_coin=="xmr") service->setMoneroWallet();
    const auto pidPath=m_root+"/"+name+".pid";
    connect(service,&SwapWalletRpcProcess::processStarted,this,[this,service,name,listening,pidPath]{
        writePid(pidPath,service->processId());
        // The login file appears once the service is listening
        auto *wait=new QTimer(this);wait->setInterval(250);
        auto tries=std::make_shared<int>(0);
        connect(wait,&QTimer::timeout,this,[this,wait,tries,service,name,listening]{
            // A service replaced by a restart (moved to another node) no longer reports
            if (service!=m_main.data() && service!=m_claim.data() && service!=m_observer.data()) {wait->stop();wait->deleteLater();return;}
            if (QFile::exists(service->loginFile())) {wait->stop();wait->deleteLater();listening();return;}
            if (++*tries>240) {
                wait->stop();wait->deleteLater();m_state="failed";m_error=tr("The DEX wallet service did not start.");
                qWarning("DEX wallet service %s: no login file at %s",qPrintable(name),qPrintable(service->loginFile()));emit changed();
            }
        });
        wait->start();
    });
    connect(service,&SwapWalletRpcProcess::stopped,this,[this](bool clean){
        if (m_stopping) return;
        m_poll.stop();m_state=clean?"stopped":"failed";if (!clean) m_error=tr("A DEX wallet service stopped unexpectedly.");emit changed();
    });
    if (!service->startBoundWithDigest(m_walletRpc,m_walletRpcSha256,serviceDir,id,m_daemonPort,port)) {
        m_error=tr("A DEX wallet service was refused (its folder is in use or was not stopped cleanly).");return false;
    }
    return true;
}

bool DexWalletService::start() {
    if (m_state!="configured" && m_state!="stopped" && m_state!="failed") return false;
    const auto fail=[this](const QString &why){m_state="failed";if (!why.isEmpty()) m_error=why;qWarning("DEX wallets: %s",qPrintable(m_error));emit changed();return false;};
    if (!privateDir(m_root)) return fail(tr("The DEX folder could not be created."));
    // Passwords made once: the trading wallet's, and the one the swap journal gives the wallets it creates
    if (!makePasswordFile(passwordFile()) || (m_coin=="xmz" && !makePasswordFile(m_root+"/claim-wallet.password")))
        return fail(tr("The DEX wallet password could not be saved."));
    m_state="starting";m_claimUp=m_observerUp=false;m_stopping=false;emit changed();
    // Monero: the trading wallet only (its trades get their own wallets as XMZ trades do)
    if (m_coin=="xmr") return startService("xmr-wallet",XmrServiceId,m_main,m_walletPort,[this]{openWallet();}) || fail({});
    // The trading wallet (also the XMZ source when selling XMZ for BTC/LTC), the claim service the
    // swap journal creates claim wallets in, and the observer service it watches XMZ locks with
    if (!startService("xmz-wallet",MainServiceId,m_main,m_walletPort,[this]{openWallet();})) return fail({});
    if (!startService("claim-wallets",ClaimServiceId,m_claim,m_claimPort,[this]{m_claimUp=true;emit changed();})) return fail({});
    if (!startService("observer-wallets",ObserverServiceId,m_observer,m_observerPort,[this]{m_observerUp=true;emit changed();})) return fail({});
    return true;
}

QJsonObject DexWalletService::utxoLocal() const {
    if (!ready() || !m_claimUp || !m_observerUp || !m_claim || !m_observer || !m_main) return {};
    const auto address=m_wallet.value("address").toString();
    if (address.isEmpty()) return {};
    return {{"daemonPort",m_daemonPort},{"claimWalletPort",m_claimPort},{"claimLoginFile",m_claim->loginFile()},
        {"sourceWalletPort",m_walletPort},{"sourceLoginFile",m_main->loginFile()},{"sourceAddress",address},
        {"observerWalletPort",m_observerPort},{"observerLoginFile",m_observer->loginFile()},
        {"walletPasswordFile",m_root+"/claim-wallet.password"}};
}

void DexWalletService::stopNow() {
    m_poll.stop();m_stopping=true;
    // Ask all to end first (each saves its wallet), then wait for each
    QList<SwapWalletRpcProcess*> all;
    for (SwapWalletRpcProcess *s:{m_main.data(),m_claim.data(),m_observer.data()}) if (s) all.append(s);
    for (const auto &s:m_trades) if (s) all.append(s);
    for (auto *s:all) s->stop();
    for (auto *s:all) s->stopNow(8000);
}

void DexWalletService::stop() {
    m_poll.stop();m_stopping=true;
    if (m_main) m_main->stop();
    if (m_claim) m_claim->stop();
    if (m_observer) m_observer->stop();
    for (const auto &s:m_trades) if (s) s->stop();
}

QJsonObject DexWalletService::mainEndpoint() const {
    if (!m_main || !ready()) return {};
    return {{"url",QStringLiteral("http://127.0.0.1:%1").arg(m_walletPort)},{"loginFile",m_main->loginFile()}};
}

bool DexWalletService::tradeHistory(std::function<void(const QJsonObject&)> done) {
    if (!BackendExecutable::matches(m_helper,m_helperSha256)) return false;
    auto *p=new QProcess(this);
    QProcessEnvironment env;env.insert("LANG","C");p->setProcessEnvironment(env);
    const QJsonObject request{{"schema",RequestSchema},{"command","history"},{"tradeDir",m_root+"/evm-trades"}};
    connect(p,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[p,done](int,QProcess::ExitStatus){
        const auto r=QJsonDocument::fromJson(p->readAllStandardOutput().left(16*1024*1024)).object();
        p->deleteLater();done(r);
    });
    connect(p,&QProcess::errorOccurred,this,[p,done](QProcess::ProcessError e){
        if (e!=QProcess::FailedToStart) return;
        p->deleteLater();done({{"ok",false},{"error","the helper did not start"}});
    });
    p->start(m_helper,QStringList{});
    p->write(QJsonDocument(request).toJson(QJsonDocument::Compact));p->closeWriteChannel();
    QTimer::singleShot(60000,p,[p]{if (p->state()!=QProcess::NotRunning) p->kill();});
    return true;
}

bool DexWalletService::runHelper(const QJsonObject &walletRequest,std::function<void(const QJsonObject&)> done) {
    if (!BackendExecutable::matches(m_helper,m_helperSha256)) return false;
    auto *p=new QProcess(this);
    QProcessEnvironment env;env.insert("LANG","C");p->setProcessEnvironment(env);
    const QJsonObject request{{"schema",RequestSchema},{"command","xmzWallet"},{"tradeDir",m_root},{"xmzWallet",walletRequest}};
    ++m_running;
    connect(p,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this,p,done](int,QProcess::ExitStatus){
        --m_running;
        const auto r=QJsonDocument::fromJson(p->readAllStandardOutput().left(65536)).object();
        p->deleteLater();done(r);
    });
    connect(p,&QProcess::errorOccurred,this,[this,p,done](QProcess::ProcessError e){
        if (e!=QProcess::FailedToStart) return;
        --m_running;p->deleteLater();done({{"ok",false},{"error","the helper did not start"}});
    });
    p->start(m_helper,QStringList{});
    p->write(QJsonDocument(request).toJson(QJsonDocument::Compact));p->closeWriteChannel();
    QTimer::singleShot(120000,p,[p]{if (p->state()!=QProcess::NotRunning) p->kill();});
    return true;
}

bool DexWalletService::tradingWalletExists() const {
    return !m_root.isEmpty() && QFile::exists(tradingWalletPath()+".keys");
}

void DexWalletService::stopWaitingForTradingKey() {
    m_waitForKey=false;
    if (m_state=="waiting" && m_main) {m_state="starting";emit changed();openWallet();}
}

bool DexWalletService::createTradingWallet(const QByteArray &spendKeyHex,quint64 restoreHeight) {
    if (m_coin!="xmz" || m_state!="waiting" || !m_main) return false;
    if (!tradingWalletExists()) {
        if (!m_maker || spendKeyHex.size()!=64) return false;
        QFile pw(passwordFile());
        if (!pw.open(QIODevice::ReadOnly)) return false;
        QByteArray password=pw.readAll().trimmed();
        if (!QDir().mkpath(QFileInfo(tradingWalletPath()).absolutePath())) {sodium_memzero(password.data(),password.size());return false;}
        const bool made=m_maker(tradingWalletPath(),password,spendKeyHex,restoreHeight,m_networkFlag);
        sodium_memzero(password.data(),password.size());
        if (!made || !tradingWalletExists()) {m_state="failed";m_error=tr("The trading wallet could not be made from your wallet's keys.");emit changed();return false;}
    }
    m_state="starting";emit changed();
    openWallet();
    return true;
}

void DexWalletService::openWallet(int attempt) {
    if (!m_main) return;
    // Trading keys from the user's wallet and no trading wallet yet: wait for its key instead of
    // letting the helper create a random one
    if (m_coin=="xmz" && m_waitForKey && !tradingWalletExists()) {
        m_state="waiting";m_error.clear();emit changed();
        return;
    }
    const QPointer<SwapWalletRpcProcess> service=m_main;
    runHelper({{"wallet",QJsonObject{{"url",QStringLiteral("http://127.0.0.1:%1").arg(m_walletPort)},{"loginFile",m_main->loginFile()}}},
        {"action","open"},{"name",WalletName},{"passwordFile",passwordFile()}},[this,attempt,service](const QJsonObject &r){
        if (service!=m_main) return;   // replaced meanwhile (moved to another node, or stopped)
        // The service writes its login file a moment before it answers: a refused connection
        // right after start is retried for a short while instead of failing the trading wallet
        if (!r.value("ok").toBool() && attempt<20 && m_state!="stopped"
                && r.value("error").toString().contains(QLatin1String("error sending request"))) {
            QTimer::singleShot(500,this,[this,attempt,service]{if (service==m_main) openWallet(attempt+1);});
            return;
        }
        if (!r.value("ok").toBool()) {m_state="failed";m_error=r.value("error").toString().left(300);qWarning("DEX trading wallet: %s",qPrintable(m_error));emit changed();return;}
        m_wallet=r;m_state="ready";m_error.clear();m_poll.start();emit changed();
    });
}

bool DexWalletService::refresh() {
    if (!ready() || m_running>0) return false;
    return runHelper({{"wallet",mainEndpoint()},{"action","status"},{"name",WalletName},{"passwordFile",passwordFile()}},
        [this](const QJsonObject &r){
            if (r.value("ok").toBool()) {m_wallet=r;m_error.clear();} else m_error=r.value("error").toString().left(300);
            emit changed();
        });
}

bool DexWalletService::send(const QString &address,const QString &atoms) {
    static const QRegularExpression addressPattern("\\A[0-9A-Za-z]{90,110}\\z"),digits("\\A[1-9][0-9]{0,19}\\z");
    if (!ready() || !addressPattern.match(address).hasMatch() || (!atoms.isEmpty() && !digits.match(atoms).hasMatch())) return false;
    QJsonObject request{{"wallet",mainEndpoint()},{"action","send"},{"name",WalletName},{"passwordFile",passwordFile()},{"to",address}};
    if (!atoms.isEmpty()) request.insert("atoms",atoms);
    // The outcome is known only when the wallet answers: until then the send is "sending", and the
    // screens show what really happened (the transaction ID, or why it failed), not "sent" on start
    const auto id=QString::number(QDateTime::currentMSecsSinceEpoch());
    m_lastSend={{"id",id},{"state","sending"},{"to",address},{"atoms",atoms.isEmpty() ? QStringLiteral("all") : atoms},
                {"at",QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}};
    const bool started=runHelper(request,[this,id](const QJsonObject &r){
        auto result=m_lastSend;
        if (r.value("ok").toBool()) {
            m_wallet=r;m_error.clear();
            QStringList hashes;
            for (const auto &h:r.value("sent").toObject().value("txHashes").toArray()) if (!h.toString().isEmpty()) hashes<<h.toString();
            result.insert("state","sent");result.insert("txHashes",hashes);
        } else if (r.isEmpty()) {
            // No answer (the helper was stopped or timed out): the transfer may or may not be out
            result.insert("state","unknown");
            result.insert("error",tr("The wallet did not answer in time. Check the trading balance before trying again."));
        } else {
            m_error=r.value("error").toString().left(300);
            result.insert("state","failed");result.insert("error",m_error);
        }
        if (result.value("id")==id) {m_lastSend=result;logSend(result);}
        emit changed();
    });
    if (!started) m_lastSend.clear();
    emit changed();
    return started;
}

// One JSON line per finished send, next to the trading wallet, so a transaction ID can be found
// again after a restart (support asks for it) without opening the wallet
void DexWalletService::logSend(const QVariantMap &send) const {
    QFile f(m_root+"/sends.jsonl");
    if (!f.open(QIODevice::WriteOnly|QIODevice::Append)) return;
    f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner);
    f.write(QJsonDocument(QJsonObject::fromVariantMap(send)).toJson(QJsonDocument::Compact)+'\n');
}

QVariantMap DexWalletService::loadLastSend() const {
    QFile f(m_root+"/sends.jsonl");
    if (m_root.isEmpty() || !f.open(QIODevice::ReadOnly) || f.size()>4*1024*1024) return {};
    const auto lines=f.readAll().split('\n');
    for (int i=lines.size()-1;i>=0;--i) {
        const auto o=QJsonDocument::fromJson(lines[i]).object();
        if (!o.isEmpty()) return o.toVariantMap();
    }
    return {};
}

void DexWalletService::tradeService(const QString &tradeDir,const QString &tradeId,std::function<void(const QJsonObject&)> done) {
    if (m_state=="unconfigured" || !QDir::isAbsolutePath(tradeDir)) {done({});return;}
    if (auto existing=m_trades.value(tradeDir)) {
        done(QJsonObject{{"url",QStringLiteral("http://127.0.0.1:%1").arg(m_tradePorts.value(tradeDir))},{"loginFile",existing->loginFile()}});
        return;
    }
    const auto dir=tradeDir+"/swap-service",id=serviceId(tradeId);
    // The trade's journal resumes it; its swap wallet holds no state of its own, so after a crash the
    // service may resume the same way as the app's own services
    if (id.isEmpty() || (!QFileInfo::exists(dir) && !privateDir(dir)) || !resumeAfterUncleanExit(dir,tradeDir+"/swap-service.port")) {done({});return;}
    auto *service=new SwapWalletRpcProcess(this);
    const auto port=keptPort(tradeDir+"/swap-service.port",freePort());
    service->setNetworkFlag(m_networkFlag);service->setDaemonHost(m_daemonHost);
    if (m_connectPort) service->setDaemonPort(m_connectPort);
    if (m_coin=="xmr") service->setMoneroWallet();
    connect(service,&SwapWalletRpcProcess::processStarted,this,[this,service,tradeDir,port,done]{
        writePid(tradeDir+"/swap-service.pid",service->processId());
        auto *wait=new QTimer(this);wait->setInterval(250);
        auto tries=std::make_shared<int>(0);
        connect(wait,&QTimer::timeout,this,[this,wait,tries,service,tradeDir,port,done]{
            if (QFile::exists(service->loginFile())) {
                wait->stop();wait->deleteLater();
                m_trades.insert(tradeDir,service);m_tradePorts.insert(tradeDir,port);
                done(QJsonObject{{"url",QStringLiteral("http://127.0.0.1:%1").arg(port)},{"loginFile",service->loginFile()}});
            } else if (++*tries>240) {wait->stop();wait->deleteLater();done({});}
        });
        wait->start();
    });
    if (!service->startBoundWithDigest(m_walletRpc,m_walletRpcSha256,dir,id,m_daemonPort,port)) {service->deleteLater();done({});}
}

void DexWalletService::releaseTradeService(const QString &tradeDir) {
    const auto service=m_trades.take(tradeDir);m_tradePorts.remove(tradeDir);
    if (!service) return;
    connect(service.data(),&SwapWalletRpcProcess::stopped,service.data(),&QObject::deleteLater);
    service->stop();
}

QVariantMap DexWalletService::status() const {
    // XMZ has 11 decimal places, Monero 12
    const int places=m_coin=="xmr" ? 12 : 11;
    const auto atoms=[places](const QString &a){
        QString d=a.isEmpty()?QStringLiteral("0"):a;while (d.size()<=places) d.prepend('0');
        QString w=d.left(d.size()-places),f=d.mid(d.size()-places);while (f.endsWith('0')) f.chop(1);
        return f.isEmpty()?w:w+"."+f;
    };
    return {{"coin",m_coin},{"daemon",m_coin=="xmr" ? QStringLiteral("%1:%2").arg(m_daemonHost).arg(m_daemonPort) : QString()},{"state",m_state},{"error",m_error},{"busy",m_running>0},{"address",m_wallet.value("address").toString()},
        {"balance",atoms(m_wallet.value("balanceAtoms").toString())},{"unlocked",atoms(m_wallet.value("unlockedAtoms").toString())},
        {"height",m_wallet.value("height").toDouble()},{"trades",m_trades.size()},{"lastSend",m_lastSend}};
}
