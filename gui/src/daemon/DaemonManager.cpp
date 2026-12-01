// Copyright (c) 2014-2024, The Monero Project
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without modification, are
// permitted provided that the following conditions are met:
//
// 1. Redistributions of source code must retain the above copyright notice, this list of
//    conditions and the following disclaimer.
//
// 2. Redistributions in binary form must reproduce the above copyright notice, this list
//    of conditions and the following disclaimer in the documentation and/or other
//    materials provided with the distribution.
//
// 3. Neither the name of the copyright holder nor the names of its contributors may be
//    used to endorse or promote products derived from this software without specific
//    prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
// EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
// THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
// PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
// STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF
// THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

#include "DaemonManager.h"
#include "common/util.h"
#include <QElapsedTimer>
#include <QFile>
#include <QMutexLocker>
#include <QThread>
#include <QFileInfo>
#include <QDir>
#include <QDebug>
#include <QUrl>
#include <QtConcurrent/QtConcurrent>
#include <QApplication>
#include <QProcess>
#include <QStorageInfo>
#include <QVariantMap>
#include <QVariant>
#include <QMap>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryFile>
#ifdef Q_OS_WIN
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#endif

namespace {
    static const int DAEMON_START_TIMEOUT_SECONDS = 120;

#ifdef Q_OS_WIN
// This user's SID ("S-1-5-21-..."): ASCII, unique per account
QString currentUserSid()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return {};
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    QByteArray buffer(int(size), '\0');
    QString sid;
    if (size && GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
        LPWSTR text = nullptr;
        if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(buffer.data())->User.Sid, &text)) {
            sid = QString::fromWCharArray(text);
            LocalFree(text);
        }
    }
    CloseHandle(token);
    return sid;
}

// Only this user, SYSTEM and Administrators may open `path` (inherited by what is made inside a
// folder): the node's private RPC key, and a node folder no other local user may change.
bool restrictToCurrentUser(const QString &path, bool folder)
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    QByteArray user(int(size), '\0');
    const bool haveUser = size && GetTokenInformation(token, TokenUser, user.data(), size, &size);
    CloseHandle(token);
    if (!haveUser)
        return false;
    PSID system = nullptr, admins = nullptr;
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    if (!AllocateAndInitializeSid(&nt, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &system))
        return false;
    if (!AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admins)) {
        FreeSid(system);
        return false;
    }
    EXPLICIT_ACCESSW access[3] = {};
    PSID sids[3] = {reinterpret_cast<TOKEN_USER *>(user.data())->User.Sid, system, admins};
    for (int i = 0; i < 3; ++i) {
        access[i].grfAccessPermissions = GENERIC_ALL;
        access[i].grfAccessMode = SET_ACCESS;
        access[i].grfInheritance = folder ? (SUB_CONTAINERS_AND_OBJECTS_INHERIT) : NO_INHERITANCE;
        access[i].Trustee.TrusteeForm = TRUSTEE_IS_SID;
        access[i].Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
        access[i].Trustee.ptstrName = reinterpret_cast<LPWSTR>(sids[i]);
    }
    PACL acl = nullptr;
    bool ok = SetEntriesInAclW(3, access, nullptr, &acl) == ERROR_SUCCESS;
    if (ok) {
        std::wstring native = QDir::toNativeSeparators(path).toStdWString();
        ok = SetNamedSecurityInfoW(&native[0], SE_FILE_OBJECT,
                                   DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                   nullptr, nullptr, acl, nullptr) == ERROR_SUCCESS;
        LocalFree(acl);
    }
    FreeSid(system);
    FreeSid(admins);
    return ok;
}

// Whether this user can run a node on `dir`: create files there and, when a chain is there,
// write to it. A chain made by another Windows user on this PC is read-only for this one
// (monzerod: "Failed to open lmdb environment: Input/output error").
bool nodeFolderWritable(const QString &dir)
{
    const QString lmdb = dir + "/lmdb";
    const QString probeDir = QDir(lmdb).exists() ? lmdb : dir;
    if (!QDir(probeDir).exists())
        return true;   // made by the node when it starts (its parent is checked by the node)
    QTemporaryFile probe(probeDir + "/.monzero-write-check-XXXXXX");
    if (!probe.open())
        return false;
    probe.close();
    for (const char *name : {"data.mdb", "lock.mdb"}) {
        QFile file(lmdb + "/" + name);
        if (file.exists() && !file.open(QIODevice::ReadWrite))
            return false;
    }
    return true;
}
#endif

// Short lines that say why the node stopped, from its console output
QString nodeStartError(const QString &capturePath)
{
    QFile file(capturePath);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const qint64 size = file.size();
    if (size > 16384)
        file.seek(size - 16384);
    const QStringList lines = QString::fromUtf8(file.readAll()).split('\n');
    static const QRegularExpression stamp("^\\d{4}-\\d\\d-\\d\\d \\d\\d:\\d\\d:\\d\\d\\.\\d+\\s+(?:\\[[^\\]]*\\]\\s+)?([A-Z])\\s+(.*)$");
    QStringList errors;
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        const auto m = stamp.match(line);
        if (m.hasMatch() ? (m.captured(1) == "E" || m.captured(1) == "F") : line.contains("rror"))
            errors << (m.hasMatch() ? m.captured(2) : line).left(300);
    }
    errors.removeDuplicates();
    return errors.mid(qMax(0, errors.size() - 3)).join(" / ");
}
}

QString DaemonManager::dataDirFor(const QString &dataDir, NetworkType::Type nettype) const
{
    if (!dataDir.isEmpty())
        return dataDir;
#ifdef Q_OS_WIN
    // The node's default folder is C:\ProgramData\monzero, shared by every Windows user of the PC,
    // but its chain belongs to whoever made it: a second user's node could not open it. That user
    // gets a folder of their own next to it. It is named after the account's SID: a path under
    // C:\Users\<name> may hold characters (é, ö, Cyrillic, CJK) the node cannot open.
    const QString common = QString::fromStdString(tools::get_default_data_dir());
    const QString sid = currentUserSid();
    if (common.isEmpty() || sid.isEmpty())
        return {};
    const QString net = nettype == NetworkType::TESTNET ? "/testnet" : nettype == NetworkType::STAGENET ? "/stagenet" : "";
    const QString shared = QDir::fromNativeSeparators(common) + net;
    const QString ownRoot = QDir(QDir::fromNativeSeparators(common)).absoluteFilePath("../monzero-" + sid);
    const QString own = QDir::cleanPath(ownRoot) + net;
    if (QDir(own + "/lmdb").exists())
        return QDir::toNativeSeparators(own);      // chosen before: keep using it
    if (nodeFolderWritable(shared))
        return {};                                 // the shared default, as before
    if (!QDir(QDir::cleanPath(ownRoot)).exists()) {
        if (!QDir().mkpath(QDir::cleanPath(ownRoot)))
            return {};
        if (!restrictToCurrentUser(QDir::cleanPath(ownRoot), true))
            qWarning() << "Could not make the node folder private:" << ownRoot;
    }
    qWarning() << "The shared node folder" << shared << "belongs to another Windows user; using" << own;
    return QDir::toNativeSeparators(own);
#else
    Q_UNUSED(nettype);
    return {};
#endif
}

bool DaemonManager::start(const QString &flags, NetworkType::Type nettype, const QString &dataDir, const QString &bootstrapNodeAddress, bool noSync /* = false*/, bool pruneBlockchain /* = false*/)
{
    if (!QFileInfo(m_monerod).isFile())
    {
        emit daemonStartFailure("\"" + QDir::toNativeSeparators(m_monerod) + "\" " + tr("executable is missing"));
        return false;
    }

    // prepare command line arguments and pass to monzerod
    QStringList arguments;

    // Start daemon with --detach flag on non-windows platforms
#ifndef Q_OS_WIN
    arguments << "--detach";
#endif

    if (nettype == NetworkType::TESTNET)
        arguments << "--testnet";
    else if (nettype == NetworkType::STAGENET)
        arguments << "--stagenet";
    else if (!flags.contains("--add-priority-node", Qt::CaseSensitive))
        arguments << "--add-priority-node" << "node.monzero.org:6174"
                  << "--add-priority-node" << "node2.monzero.org:6174";

    // The embedded daemon exposes RPC on loopback only. Do not let malformed
    // or interrupted desktop status polling ban localhost and disconnect the
    // GUI and CLI from their own node.
    if (!flags.contains("--disable-rpc-ban", Qt::CaseSensitive))
        arguments << "--disable-rpc-ban";

#ifdef Q_OS_WIN
    // Serve the embedded node's RPC as plain HTTP on loopback. It listens on 127.0.0.1 only, where
    // TLS adds no security, and the daemon's default "autodetect" RPC SSL has broken block sync on
    // Windows: the wallet negotiates TLS to the local node (the wallet API's use_ssl=false still
    // means autodetect), the TLS handshake succeeds, then the large getblocks.bin transfer is reset
    // mid-send (WSAECONNRESET) and retried as HTTP 500, so the wallet never advances past height 0
    // and the balance never updates. With plain HTTP the wallet's autodetect connects cleanly.
    if (!flags.contains("--rpc-ssl", Qt::CaseSensitive))
        arguments << "--rpc-ssl" << "disabled";
#endif

    // Custom startup flags for daemon
    foreach (const QString &str, flags.split(" ")) {
          qDebug() << QString(" [%1] ").arg(str);
          if (!str.isEmpty())
            arguments << str;
    }

    // Custom data-dir (on Windows also this user's own folder when the shared one is another user's)
    const QString nodeDir = dataDirFor(dataDir, nettype);
    if(!nodeDir.isEmpty()) {
        arguments << "--data-dir" << nodeDir;
    }
#ifdef Q_OS_WIN
    restrictRpcKey(nodeDir, nettype);
#endif

    // Bootstrap node address
    if(!bootstrapNodeAddress.isEmpty()) {
        arguments << "--bootstrap-daemon-address" << bootstrapNodeAddress;
    }

    if (pruneBlockchain) {
        if (!checkLmdbExists(nodeDir)) { // check that DB has not already been created
            arguments << "--prune-blockchain";
        }
    }

    if (noSync) {
        arguments << "--no-sync";
    }

    arguments << "--check-updates" << "disabled";
    arguments << "--non-interactive";

    // --max-concurrency based on threads available.
    int32_t concurrency = qMax(1, QThread::idealThreadCount() / 2);

    if(!flags.contains("--max-concurrency", Qt::CaseSensitive)){
        arguments << "--max-concurrency" << QString::number(concurrency);
    }

    qDebug() << "starting monzerod " + m_monerod;
    qDebug() << "With command line arguments " << arguments;

    QMutexLocker locker(&m_daemonMutex);

    m_daemon.reset(new QProcess());

    // Connect output slots
    connect(m_daemon.get(), SIGNAL(readyReadStandardOutput()), this, SLOT(printOutput()));
    connect(m_daemon.get(), SIGNAL(readyReadStandardError()), this, SLOT(printError()));

    // Start monzerod
#ifdef Q_OS_WIN
    // Its console output goes to a file of this user's, so a node that stops while starting is
    // reported with its own error (e.g. a chain folder it cannot write) instead of a timeout
    // two minutes later. The node's own log may be in a folder this user cannot write.
    const QString capture = QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath("monzerod-console.log");
    QDir().mkpath(QFileInfo(capture).absolutePath());
    m_daemon->setProgram(m_monerod);
    m_daemon->setArguments(arguments);
    m_daemon->setStandardOutputFile(capture, QIODevice::Truncate);
    qint64 pid = 0;
    bool started = m_daemon->startDetached(&pid);
    m_startPid = started ? pid : 0;
    m_startCapture = capture;
    // Held from now on: once a process has ended and nobody holds a handle, its id is gone and
    // could no longer be asked how it ended (the node exits in well under a second on a bad folder)
    if (m_startProcess)
        CloseHandle(m_startProcess);
    m_startProcess = started ? OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid)) : nullptr;
    m_startProcessGone = started && !m_startProcess && GetLastError() == ERROR_INVALID_PARAMETER;
#else
    bool started = m_daemon->startDetached(m_monerod, arguments);
#endif

    // add state changed listener
    connect(m_daemon.get(), SIGNAL(stateChanged(QProcess::ProcessState)), this, SLOT(stateChanged(QProcess::ProcessState)));

    if (!started) {
        qDebug() << "Daemon start error: " + m_daemon->errorString();
        emit daemonStartFailure(m_daemon->errorString());
        return false;
    }

    // Start start watcher
    m_scheduler.run([this, nettype, dataDir, noSync, nodeDir] {
        if (startWatcher(nettype, dataDir)) {
#ifdef Q_OS_WIN
            restrictRpcKey(nodeDir, nettype);
#endif
            emit daemonStarted();
            m_noSync = noSync;
        } else if (!m_startFailure.isEmpty()) {
            emit daemonStartFailure(m_startFailure);
        } else {
            emit daemonStartFailure(tr("Timed out, local node is not responding after %1 seconds").arg(DAEMON_START_TIMEOUT_SECONDS));
        }
    });

    return true;
}

void DaemonManager::stopAsync(NetworkType::Type nettype, const QString &dataDir, const QJSValue& callback)
{
    const auto feature = m_scheduler.run([this, nettype, dataDir] {
        QString message;
        sendCommand({"exit"}, nettype, dataDir, message);

        return QJSValueList{QJSValue(stopWatcher(nettype, dataDir))};
    }, callback);

    if (!feature.first)
    {
        QJSValue(callback).call(QJSValueList{QJSValue(false)});
    }
}

bool DaemonManager::startWatcher(NetworkType::Type nettype, const QString &dataDir) const
{
    // Check if daemon is started every 2 seconds
    QElapsedTimer timer;
    timer.start();
    m_startFailure.clear();
    while(true && !m_app_exit && timer.elapsed() / 1000 < DAEMON_START_TIMEOUT_SECONDS  ) {
        QThread::sleep(2);
        if(!running(nettype, dataDir)) {
#ifdef Q_OS_WIN
            // The node process ended before its RPC answered: say why, now
            if (m_startPid > 0) {
                DWORD code = STILL_ACTIVE;
                const bool ended = m_startProcessGone
                    || (m_startProcess && WaitForSingleObject(m_startProcess, 0) == WAIT_OBJECT_0 && GetExitCodeProcess(m_startProcess, &code));
                if (ended) {
                    const QString why = nodeStartError(m_startCapture);
                    qWarning() << "monzerod stopped while starting, exit code" << code << why;
                    m_startFailure = why.isEmpty()
                        ? tr("The local node stopped while starting (exit code %1). Its output is in %2").arg(code).arg(QDir::toNativeSeparators(m_startCapture))
                        : tr("The local node stopped while starting: %1").arg(why);
                    return false;
                }
            }
#endif
            qDebug() << "daemon not running. checking again in 2 seconds.";
        } else {
            qDebug() << "daemon RPC is ready; resume wallet refresh";
            return true;
        }
    }
    return false;
}

bool DaemonManager::stopWatcher(NetworkType::Type nettype, const QString &dataDir) const
{
    // Check if daemon is running every 2 seconds. Kill if still running after 10 seconds
    int counter = 0;
    while(true && !m_app_exit) {
        QThread::sleep(2);
        counter++;
        if(running(nettype, dataDir)) {
            qDebug() << "Daemon still running.  " << counter;
            if(counter >= 5) {
                qDebug() << "Killing it! ";
#ifdef Q_OS_WIN
                QProcess::execute("taskkill",  {"/F", "/IM", "monzerod.exe"});
#else
                QProcess::execute("pkill", {"monzerod"});
#endif
            }

        } else
            return true;
    }
    return false;
}


void DaemonManager::stateChanged(QProcess::ProcessState state)
{
    qDebug() << "STATE CHANGED: " << state;
    if (state == QProcess::NotRunning) {
        emit daemonStopped();
    }
}

void DaemonManager::printOutput()
{
    QByteArray byteArray = [this]() {
        QMutexLocker locker(&m_daemonMutex);
        return m_daemon->readAllStandardOutput();
    }();
    QStringList strLines = QString(byteArray).split("\n");

    foreach (QString line, strLines) {
        emit daemonConsoleUpdated(line);
        qDebug() << "Daemon: " + line;
    }
}

void DaemonManager::printError()
{
    QByteArray byteArray = [this]() {
        QMutexLocker locker(&m_daemonMutex);
        return m_daemon->readAllStandardError();
    }();
    QStringList strLines = QString(byteArray).split("\n");

    foreach (QString line, strLines) {
        emit daemonConsoleUpdated(line);
        qDebug() << "Daemon ERROR: " + line;
    }
}

bool DaemonManager::running(NetworkType::Type nettype, const QString &dataDir) const
{ 
    QString status;
    sendCommand({"sync_info"}, nettype, dataDir, status);
    qDebug() << status;
    return status.contains("Height:");
}

bool DaemonManager::noSync() const noexcept
{
    return m_noSync;
}

void DaemonManager::runningAsync(NetworkType::Type nettype, const QString &dataDir, const QJSValue& callback) const
{ 
    m_scheduler.run([this, nettype, dataDir] {
        return QJSValueList{QJSValue(running(nettype, dataDir))};
    }, callback);
}

bool DaemonManager::sendCommand(const QStringList &cmd, NetworkType::Type nettype, const QString &dataDir, QString &message) const
{
    QProcess p;
    QStringList external_cmd(cmd);

    // Add network type flag if needed
    if (nettype == NetworkType::TESTNET)
        external_cmd << "--testnet";
    else if (nettype == NetworkType::STAGENET)
        external_cmd << "--stagenet";

    // Custom data-dir
    if (!dataDir.isEmpty()) {
        external_cmd << "--data-dir" << dataDir;
    }

    qDebug() << "sending external cmd: " << external_cmd;


    p.start(m_monerod, external_cmd);
    // These are one-shot commands, never interactive console sessions. An
    // inherited open stdin or a stuck child must not stall the startup watcher.
    p.closeWriteChannel();
    if (!p.waitForStarted(10000) || !p.waitForFinished(15000)) {
        p.kill();
        p.waitForFinished(5000);
        message = tr("Local node command did not finish in time.");
        emit daemonConsoleUpdated(message);
        return false;
    }
    message = p.readAllStandardOutput();
    emit daemonConsoleUpdated(message);
    return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

void DaemonManager::sendCommandAsync(const QStringList &cmd, NetworkType::Type nettype, const QString &dataDir, const QJSValue& callback) const
{
    m_scheduler.run([this, cmd, nettype, dataDir] {
        QString message;
        return QJSValueList{QJSValue(sendCommand(cmd, nettype, dataDir, message))};
    }, callback);
}

void DaemonManager::exit()
{
    qDebug("DaemonManager: exit()");
    m_app_exit = true;
}

QVariantMap DaemonManager::validateDataDir(const QString &dataDir, const int estimatedBlockchainSize) const
{
    QVariantMap result;
    bool valid = true;
    bool readOnly = false;
    int  storageAvailable = 0;
    bool lmdbExists = true;

    QStorageInfo storage(dataDir);
    if (storage.isValid() && storage.isReady()) {
        if (storage.isReadOnly()) {
            readOnly = true;
            valid = false;
        }

        storageAvailable = storage.bytesAvailable()/1000/1000/1000;
        if (storageAvailable < estimatedBlockchainSize) {
            valid = false;
        }
    } else {
        valid = false;
    }


    if (!QDir(dataDir+"/lmdb").exists()) {
        lmdbExists = false;
        valid = false;
    }

#ifdef Q_OS_WIN
    // The node reads its folder from its command line in the ANSI code page and stops at once in
    // a folder whose name has other characters (é, ö, Cyrillic, CJK): such a folder cannot be used
    bool unsupportedPath = false;
    for (const QChar c : dataDir)
        if (c.unicode() > 127)
            unsupportedPath = true;
    if (unsupportedPath)
        valid = false;
    result.insert("unsupportedPath", unsupportedPath);
#endif

    result.insert("valid", valid);
    result.insert("lmdbExists", lmdbExists);
    result.insert("readOnly", readOnly);
    result.insert("storageAvailable", storageAvailable);

    return result;
}

bool DaemonManager::checkLmdbExists(QString datadir) {
    if (datadir.isEmpty() || datadir.isNull()) {
        datadir = dataDirFor(datadir, NetworkType::MAINNET);
    }
    if (datadir.isEmpty()) {
        datadir = QString::fromStdString(tools::get_default_data_dir());
    }
    return QDir(datadir + "/lmdb").exists();
}

QString DaemonManager::getArgs(const QString &dataDir) {
    if (!running(NetworkType::MAINNET, dataDir)) {
        return args;
    }
    QProcess p;
    QStringList tempArgs;
    #ifdef Q_OS_WIN
        //powershell
        tempArgs << "Get-CimInstance Win32_Process -Filter \"name = 'monzerod.exe'\" | select -ExpandProperty CommandLine ";
        p.setProgram("powershell");
        p.setArguments(tempArgs);
        p.start();
        p.waitForFinished();
        args = p.readAllStandardOutput().simplified().trimmed();

    #elif defined(Q_OS_UNIX)
        //pgrep
        tempArgs << "monzerod";
        p.setProgram("pgrep");
        p.setArguments(tempArgs);
        p.start();
        p.waitForFinished();
        QString pid = p.readAllStandardOutput().trimmed();
        if (pid.isEmpty()) {
            return args;
        }

        tempArgs.clear();

        //ps
        tempArgs << "-o";
        tempArgs << "args=";
        tempArgs << "-fp";
        tempArgs << pid;
        p.setProgram("ps");
        p.setArguments(tempArgs);
        p.start();
        p.waitForFinished();
        args = p.readAllStandardOutput().trimmed();

    #endif
    if (args.contains("--")) {
        int index = args.indexOf("--");
        args.remove(0, index);
    }
    else {
        args = "";
    }
    return args;
}

DaemonManager::DaemonManager(QObject *parent)
    : QObject(parent)
    , m_scheduler(this)
{

    // Platform dependent path to the Monzero daemon.
#ifdef Q_OS_WIN
    m_monerod = QApplication::applicationDirPath() + "/monzerod.exe";
#elif defined(Q_OS_UNIX)
    m_monerod = QApplication::applicationDirPath() + "/monzerod";
#endif

    if (m_monerod.length() == 0) {
        qCritical() << "no daemon binary defined for current platform";
    }
}

DaemonManager::~DaemonManager()
{
    m_scheduler.shutdownWaitForFinished();
#ifdef Q_OS_WIN
    if (m_startProcess)
        CloseHandle(m_startProcess);
#endif
}

#ifdef Q_OS_WIN
// The node's RPC TLS key (made when RPC TLS is on) readable by this user only. In the shared
// C:\ProgramData\monzero it was readable by every local user.
void DaemonManager::restrictRpcKey(const QString &nodeDir, NetworkType::Type nettype) const
{
    QString dir = nodeDir;
    if (dir.isEmpty()) {
        dir = QString::fromStdString(tools::get_default_data_dir());
        if (nettype == NetworkType::TESTNET)
            dir += "/testnet";
        else if (nettype == NetworkType::STAGENET)
            dir += "/stagenet";
    }
    const QString key = QDir(QDir::fromNativeSeparators(dir)).filePath("rpc_ssl.key");
    if (QFileInfo::exists(key) && !restrictToCurrentUser(key, false))
        qWarning() << "Could not make the node's RPC key private:" << QDir::toNativeSeparators(key);
}
#endif
