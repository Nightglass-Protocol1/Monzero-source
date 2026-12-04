// Copyright (c) 2026, The Monzero Project
// Distributed under the BSD 3-Clause license.
//
// OtherWalletsBridge against a fake "Monzero Wallet" app: a JSON-lines QLocalServer in a temp data
// folder (protocol: cake/evidence/desktop-ipc/API.md) plus small shell scripts standing in for the
// app binary (start, crash, glibc loader error, second start). The *Tcp tests run the same against
// the Windows transport (QTcpServer on 127.0.0.1, port in <data>/ipc.port).
//   cmake -S gui/tests/other-wallets -B <build> && cmake --build <build> && <build>/other_wallets_tests

#include <QtTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <signal.h>
#include <sys/types.h>

#include "wallets/OtherWalletsBridge.h"

class FakeApp : public QObject
{
    Q_OBJECT
public:
    QString dir;
    QByteArray token = QByteArray(64, 'a');
    int startingReplies = 0;          // info answers state "starting" this many times
    int startingErrors = 0;           // then this many "starting" errors
    bool locked = false;
    QString available = QStringLiteral("0.5");
    QStringList methods;              // every request seen (method names)
    QList<QJsonObject> requests;
    QList<QIODevice *> clients;
    QList<QIODevice *> eventClients;
    QLocalServer server;
    bool tcp = false;
    QTcpServer tcpServer;
    quint16 lastPort = 0;
    int apiVersion = 1;
    QString payError;                 // pay answers this error code instead of a request
    QJsonObject payState{{"payId", "p1"}, {"state", "waiting"}};   // what pay/payStatus answer
    bool payStatusKnown = true;
    QString tradeKeyError;            // tradeKey answers this error code
    QJsonObject tradeKeyState{{"requestId", "r1"}, {"state", "waiting"}, {"network", "ETH"}, {"wallet", "eth1"}};
    int keyPickups = 0;               // tradeKeyStatus answers that carried the key
    QJsonArray lastHolds;

    explicit FakeApp(const QString &d, bool useTcp = false) : dir(d), tcp(useTcp) {}

    void writeToken()
    {
        QFile f(dir + "/ipc.token");
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(token + "\n");
    }
    bool listen()
    {
        if (tcp) {
            if (!tcpServer.listen(QHostAddress::LocalHost, 0))
                return false;
            lastPort = tcpServer.serverPort();
            QFile f(dir + "/ipc.port");
            if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
                return false;
            f.write(QByteArray::number(lastPort) + "\n");
            f.close();
            connect(&tcpServer, &QTcpServer::newConnection, this, [this]() {
                while (QTcpSocket *s = tcpServer.nextPendingConnection()) {
                    clients << s;
                    connect(s, &QTcpSocket::readyRead, this, [this, s]() { onRead(s); });
                }
            }, Qt::UniqueConnection);
            return true;
        }
        QLocalServer::removeServer(dir + "/ipc.sock");
        if (!server.listen(dir + "/ipc.sock"))
            return false;
        connect(&server, &QLocalServer::newConnection, this, [this]() {
            while (QLocalSocket *s = server.nextPendingConnection()) {
                clients << s;
                connect(s, &QLocalSocket::readyRead, this, [this, s]() { onRead(s); });
            }
        });
        return true;
    }
    // crash: connections drop, the listener goes away; a crashed app leaves ipc.port behind
    void stop()
    {
        for (QIODevice *s : clients) {
            if (auto *l = qobject_cast<QLocalSocket *>(s)) l->abort();
            if (auto *t = qobject_cast<QTcpSocket *>(s)) t->abort();
        }
        clients.clear();
        eventClients.clear();
        server.close();
        tcpServer.close();
        QFile::remove(dir + "/ipc.sock");
    }
    void push(const char *event)
    {
        for (QIODevice *s : eventClients)
            s->write(QByteArray("{\"event\":\"") + event + "\"}\n");
    }
    int count(const QString &m) const { return methods.count(m); }

private:
    void reply(QIODevice *s, const QJsonValue &id, const QJsonValue &result, const QString &err = QString())
    {
        QJsonObject o{{"id", id}};
        if (err.isEmpty()) o.insert("result", result);
        else o.insert("error", QJsonObject{{"code", err}, {"message", err}});
        s->write(QJsonDocument(o).toJson(QJsonDocument::Compact) + "\n");
    }
    void onRead(QIODevice *s)
    {
        while (s->canReadLine()) {
            const QByteArray line = s->readLine().trimmed();
            const QJsonObject r = QJsonDocument::fromJson(line).object();
            const QJsonValue id = r.value("id");
            const QString m = r.value("method").toString();
            methods << m;
            requests << r;
            if (r.value("token").toString().toLatin1() != token) { reply(s, id, {}, "unauthorized"); continue; }
            const QJsonObject wallet{{"name", "desktoptest1"}, {"type", "monero"}, {"ticker", "XMR"}};
            if (m == "info") {
                if (startingReplies > 0) { --startingReplies; reply(s, id, QJsonObject{{"state", "starting"}, {"version", QJsonValue()}, {"locked", true}, {"wallet", QJsonValue()}}); continue; }
                if (startingErrors > 0) { --startingErrors; reply(s, id, {}, "starting"); continue; }
                reply(s, id, QJsonObject{{"app", "Monzero Wallet"}, {"version", "0.1.0"}, {"apiVersion", apiVersion}, {"state", "ready"},
                                         {"locked", locked}, {"wallet", locked ? QJsonValue() : QJsonValue(wallet)}});
            } else if (m == "wallets") {
                reply(s, id, QJsonArray{QJsonObject{{"name", "desktoptest1"}, {"type", "monero"}, {"ticker", "XMR"}, {"isCurrent", !locked}},
                                        QJsonObject{{"name", "desktopbtc1"}, {"type", "bitcoin"}, {"ticker", "BTC"}, {"isCurrent", false}}});
            } else if (m == "balance" || m == "history" || m == "receiveAddress") {
                if (locked) { reply(s, id, {}, "locked"); continue; }
                if (m == "balance")
                    reply(s, id, QJsonObject{{"wallet", wallet}, {"assets", QJsonArray{QJsonObject{{"ticker", "XMR"}, {"decimals", 12}, {"available", available}, {"pending", "0.000000000001"}, {"fiat", QJsonValue()}}}},
                                             {"sync", QJsonObject{{"state", "syncing"}, {"blocksLeft", 12}, {"progress", "0.99"}}}});
                else if (m == "history")
                    reply(s, id, QJsonObject{{"total", 1}, {"offset", 0}, {"items", QJsonArray{QJsonObject{{"id", "ab"}, {"direction", "in"}, {"amount", "0.5"}, {"ticker", "XMR"}, {"time", 1764600000}, {"pending", false}, {"confirmations", 3}}}}});
                else
                    reply(s, id, QJsonObject{{"wallet", wallet}, {"address", "4FakeAddress"}});
            } else if (m == "events") {
                eventClients << s;
                reply(s, id, QJsonObject{{"subscribed", true}});
            } else if (m == "dexWallets" && apiVersion >= 2) {
                reply(s, id, QJsonObject{{"wallets", QJsonArray{
                    QJsonObject{{"network", "ETH"}, {"name", "eth1"}, {"address", "0x1111111111111111111111111111111111111111"}, {"preferred", true}, {"open", false}},
                    QJsonObject{{"network", "SOL"}, {"name", "sol-a"}, {"address", "So1aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"}, {"preferred", false}, {"open", false}},
                    QJsonObject{{"network", "SOL"}, {"name", "sol-b"}, {"address", "So1bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"}, {"preferred", true}, {"open", false}}}}});
            } else if (m == "pay" && apiVersion >= 2) {
                if (!payError.isEmpty()) { reply(s, id, {}, payError); continue; }
                QJsonObject o = payState;
                const QJsonObject pr = r.value("params").toObject();
                for (const char *k : {"coin", "amount", "to"}) o.insert(k, pr.value(k));
                reply(s, id, o);
            } else if (m == "payStatus" && apiVersion >= 2) {
                if (!payStatusKnown) { reply(s, id, {}, "not_found"); continue; }
                reply(s, id, payState);
            } else if (m == "tradeKey" && apiVersion >= 3) {
                if (!tradeKeyError.isEmpty()) { reply(s, id, {}, tradeKeyError); continue; }
                reply(s, id, QJsonObject{{"requestId", "r1"}, {"state", "waiting"}, {"network", r.value("params").toObject().value("network")}});
            } else if (m == "tradeKeyStatus" && apiVersion >= 3) {
                QJsonObject o = tradeKeyState;
                // the key comes once, then the request is "delivered"
                if (o.value("state").toString() == "granted") { ++keyPickups; tradeKeyState["state"] = "delivered"; tradeKeyState.remove("key"); }
                reply(s, id, o);
            } else if (m == "tradeHolds" && apiVersion >= 3) {
                lastHolds = r.value("params").toObject().value("holds").toArray();
                reply(s, id, QJsonObject{{"holds", lastHolds.size()}, {"leaseSeconds", 1800}});
            } else if (m == "show") {
                reply(s, id, QJsonObject{{"shown", true}, {"screen", r.value("params").toObject().value("screen")}, {"needsUnlock", false}});
            } else {
                reply(s, id, {}, "unknown_method");
            }
        }
    }
};

class TestOtherWallets : public QObject
{
    Q_OBJECT
    QTemporaryDir tmp;
    int n = 0;

    QString script(const QString &name, const QString &body)
    {
        const QString p = tmp.path() + "/" + name;
        QFile f(p);
        f.open(QIODevice::WriteOnly | QIODevice::Truncate);
        f.write(("#!/bin/sh\n" + body + "\n").toUtf8());
        f.close();
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        return p;
    }
    QString newDataDir()
    {
        const QString d = tmp.path() + "/d" + QString::number(++n);
        QDir().mkpath(d);
        return d;
    }
    static bool alive(qint64 pid) { return pid > 0 && ::kill(pid_t(pid), 0) == 0; }

private slots:
    void unavailableWithoutBundle()
    {
        OtherWalletsBridge b(tmp.path() + "/nope/monzero_wallet", newDataDir());
        QCOMPARE(b.status(), QString("unavailable"));
        b.activate();
        QCOMPARE(b.status(), QString("unavailable"));
        QVERIFY(!b.available());
    }

    void attachesToRunningAppWithoutStartingIt_startingRetry()
    {
        const QString d = newDataDir();
        const QString marker = tmp.path() + "/started-attach";
        FakeApp app(d);
        app.startingReplies = 2;
        app.startingErrors = 1;
        app.writeToken();
        QVERIFY(app.listen());
        OtherWalletsBridge b(script("app-attach", "touch " + marker + "; exec sleep 30"), d);
        b.setTiming(50, 5000, 20);
        b.activate();
        QTRY_COMPARE(b.status(), QString("ready"));
        QVERIFY(!QFile::exists(marker));
        QVERIFY(!b.startedByGui());
        QVERIFY(app.count("info") >= 4);              // 2 x state starting, 1 x error starting, then ready
        QTRY_COMPARE(b.wallets().size(), 2);
        QTRY_COMPARE(b.receiveAddress(), QString("4FakeAddress"));
        QTRY_COMPARE(b.history().size(), 1);
        const QVariantMap asset = b.balance().value("assets").toList().value(0).toMap();
        QCOMPARE(asset.value("available").type(), QVariant::String);    // strings, never floats
        QCOMPARE(asset.value("available").toString(), QString("0.5"));
        QCOMPARE(asset.value("pending").toString(), QString("0.000000000001"));
        QCOMPARE(b.currentWallet().value("ticker").toString(), QString("XMR"));
        // every request carried the token; only read-only methods were used
        for (const QJsonObject &r : app.requests)
            QCOMPARE(r.value("token").toString().toLatin1(), app.token);
        const QSet<QString> allowed{"info", "wallets", "balance", "history", "receiveAddress", "events"};
        for (const QString &m : app.methods)
            QVERIFY2(allowed.contains(m), qPrintable(m));
        b.shutdown();   // not ours: nothing to stop, must not hang
    }

    void staleTokenIsReadAgain()
    {
        const QString d = newDataDir();
        FakeApp app(d);
        app.writeToken();
        app.token = QByteArray(64, 'b');   // the app restarted with a new token: the file is old
        QVERIFY(app.listen());
        OtherWalletsBridge b(script("app-token", "exec sleep 30"), d);
        b.setTiming(50, 5000, 20);
        b.activate();
        QTRY_VERIFY(app.methods.contains("info"));
        QTRY_COMPARE(b.status(), QString("connecting"));
        app.writeToken();                  // now the file has the new token
        QTRY_COMPARE(b.status(), QString("ready"));
        QCOMPARE(app.requests.last().value("token").toString().toLatin1(), app.token);
    }

    void lockedThenUnlockedByEvent()
    {
        const QString d = newDataDir();
        FakeApp app(d);
        app.locked = true;
        app.writeToken();
        QVERIFY(app.listen());
        OtherWalletsBridge b(script("app-locked", "exec sleep 30"), d);
        b.setTiming(50, 5000, 20);
        b.activate();
        QTRY_COMPARE(b.status(), QString("locked"));
        QTRY_COMPARE(b.wallets().size(), 2);
        QVERIFY(b.balance().isEmpty());
        QVERIFY(b.receiveAddress().isEmpty());
        QVERIFY(!app.methods.contains("balance"));
        QTRY_COMPARE(app.eventClients.size(), 1);
        // "Unlock in the wallet app" = show without a screen, on its own connection
        QSignalSpy shown(&b, &OtherWalletsBridge::showFinished);
        b.show();
        QTRY_COMPARE(shown.count(), 1);
        QCOMPARE(shown.at(0).at(0).toBool(), true);
        QVERIFY(app.methods.contains("show"));
        // the user unlocks in the app: a wallet event triggers a re-query
        app.locked = false;
        app.push("wallet");
        QTRY_COMPARE(b.status(), QString("ready"));
        QTRY_COMPARE(b.receiveAddress(), QString("4FakeAddress"));
        // balance event -> new balance string
        app.available = QString("1.25");
        app.push("balance");
        QTRY_COMPARE(b.balance().value("assets").toList().value(0).toMap().value("available").toString(), QString("1.25"));
        // and back to locked
        app.locked = true;
        app.push("wallet");
        QTRY_COMPARE(b.status(), QString("locked"));
        QVERIFY(b.balance().isEmpty());
    }

    void showRejectsUnknownScreenAndSendsWallet()
    {
        const QString d = newDataDir();
        FakeApp app(d);
        app.writeToken();
        QVERIFY(app.listen());
        OtherWalletsBridge b(script("app-show", "exec sleep 30"), d);
        b.setTiming(50, 5000, 20);
        b.activate();
        QTRY_COMPARE(b.status(), QString("ready"));
        QSignalSpy shown(&b, &OtherWalletsBridge::showFinished);
        b.show("seed");
        QCOMPARE(shown.count(), 1);
        QCOMPARE(shown.at(0).at(0).toBool(), false);
        QVERIFY(!app.methods.contains("show"));
        b.show("home", "desktopbtc1");
        QTRY_COMPARE(shown.count(), 2);
        QJsonObject showReq;
        for (const QJsonObject &r : app.requests) if (r.value("method") == "show") showReq = r;
        QCOMPARE(showReq.value("params").toObject().value("wallet").toString(), QString("desktopbtc1"));
        QCOMPARE(showReq.value("params").toObject().value("screen").toString(), QString("home"));
    }

    void startsAppCrashThenStartAgainAndStopsOnExit()
    {
        const QString d = newDataDir();
        const QString argsFile = tmp.path() + "/args-start";
        FakeApp app(d);
        OtherWalletsBridge b(script("app-start", "echo \"$@\" >> " + argsFile + "; exec sleep 60"), d);
        b.setTiming(50, 5000, 20);
        b.activate();                                   // no socket: the bridge starts the app hidden
        QTRY_COMPARE(b.status(), QString("starting"));
        QVERIFY(b.startedByGui());
        QTRY_VERIFY(QFile::exists(argsFile));
        QFile af(argsFile); af.open(QIODevice::ReadOnly);
        QCOMPARE(QString::fromUtf8(af.readAll()).trimmed(), QString("--data-dir %1 --hidden").arg(d));
        af.close();
        app.writeToken();
        QVERIFY(app.listen());                          // the "app" comes up
        QTRY_COMPARE(b.status(), QString("ready"));
        const qint64 pid1 = b.processId();
        QVERIFY(alive(pid1));
        // crash: the process dies and its socket goes away
        ::kill(pid_t(pid1), SIGKILL);
        app.stop();
        QTRY_COMPARE(b.status(), QString("stopped"));
        QVERIFY(!b.message().isEmpty());
        QVERIFY(b.wallets().isEmpty());
        QVERIFY(b.receiveAddress().isEmpty());
        // Start: new process, new token, same data dir
        app.token = QByteArray(64, 'c');
        b.start();
        QTRY_COMPARE(b.status(), QString("starting"));
        const qint64 pid2 = b.processId();
        QVERIFY(pid2 != pid1 && alive(pid2));
        app.writeToken();
        QVERIFY(app.listen());
        QTRY_COMPARE(b.status(), QString("ready"));
        QCOMPARE(app.requests.last().value("token").toString().toLatin1(), app.token);
        // GUI exit: the app the GUI started is stopped
        b.shutdown();
        QTRY_VERIFY(!alive(pid2));
    }

    void showWhenStoppedStartsAppOnThatScreen()
    {
        const QString d = newDataDir();
        const QString argsFile = tmp.path() + "/args-show";
        OtherWalletsBridge b(script("app-showstart", "echo \"$@\" >> " + argsFile + "; exec sleep 60"), d);
        b.setTiming(50, 5000, 20);
        b.show("receive", "desktopbtc1");
        QTRY_VERIFY(QFile::exists(argsFile));
        QFile af(argsFile);
        QTRY_VERIFY(af.size() > 0);
        af.open(QIODevice::ReadOnly);
        QCOMPARE(QString::fromUtf8(af.readAll()).trimmed(), QString("--data-dir %1 --show receive --wallet desktopbtc1").arg(d));
        QVERIFY(b.startedByGui());
        const qint64 pid = b.processId();
        b.shutdown();
        QTRY_VERIFY(!alive(pid));
    }

    void glibcTooOldIsExplained()
    {
        const QString d = newDataDir();
        OtherWalletsBridge b(script("app-glibc",
            "echo \"$0: /lib/x86_64-linux-gnu/libc.so.6: version \\`GLIBC_2.38' not found (required by $0)\" >&2; exit 1"), d);
        b.setTiming(50, 5000, 20);
        b.activate();
        QTRY_COMPARE(b.status(), QString("error"));
        QVERIFY2(b.message().contains("2.38"), qPrintable(b.message()));
        QVERIFY(!b.startedByGui());
        // The Exchange then keeps the trade accounts
        QVERIFY(b.appCannotRun());
    }

    void appCannotRunFollowsTheSystemGlibc()
    {
        QVERIFY(!OtherWalletsBridge::glibcOlderThan(1, 0));
        QVERIFY(OtherWalletsBridge::glibcOlderThan(99, 0));
        const QString d = newDataDir();
        OtherWalletsBridge b(script("app-fine", "sleep 30"), d);
        // This test machine runs a current glibc: the app can run until a start fails in the loader
        QCOMPARE(b.appCannotRun(), OtherWalletsBridge::glibcOlderThan(2, 38));
    }

    void crashAtStartShowsExitCode()
    {
        const QString d = newDataDir();
        OtherWalletsBridge b(script("app-fail", "echo 'Gtk: no luck' >&2; exit 3"), d);
        b.setTiming(50, 5000, 20);
        b.activate();
        QTRY_COMPARE(b.status(), QString("stopped"));
        QVERIFY2(b.message().contains("3") && b.message().contains("no luck"), qPrintable(b.message()));
    }

    void secondStartHandsOverToRunningApp()
    {
        // The socket appears only after our start (like a user-started app finishing its load);
        // our process exits 0 as a second instance does: the bridge uses the running app.
        const QString d = newDataDir();
        FakeApp app(d);
        const QString runs = tmp.path() + "/runs-second";
        OtherWalletsBridge b(script("app-second", "echo run >> " + runs + "; exit 0"), d);
        b.setTiming(50, 5000, 20);
        b.activate();
        QTRY_VERIFY(QFile::exists(runs));
        QTRY_VERIFY(!b.startedByGui());
        QTest::qWait(400);                  // several retry periods: no second start meanwhile
        app.writeToken();
        QVERIFY(app.listen());
        QTRY_COMPARE(b.status(), QString("ready"));
        QFile rf(runs); rf.open(QIODevice::ReadOnly);
        QCOMPARE(rf.readAll().count('\n'), 1);
    }

    void socketPathTooLongIsReported()
    {
        const QString d = tmp.path() + "/" + QString(110, QLatin1Char('x'));
        QDir().mkpath(d);
        const QString marker = tmp.path() + "/started-long";
        OtherWalletsBridge b(script("app-long", "touch " + marker + "; exec sleep 30"), d);
        b.activate();
        QCOMPARE(b.status(), QString("error"));
        QVERIFY(b.message().contains("too long"));
        QTest::qWait(100);
        QVERIFY(!QFile::exists(marker));
    }

    // ---- Windows transport (loopback TCP), run on Linux against a QTcpServer ----

    void attachesToRunningAppTcp()
    {
        const QString d = newDataDir();
        const QString marker = tmp.path() + "/started-attach-tcp";
        FakeApp app(d, true);
        app.locked = true;
        app.writeToken();
        QVERIFY(app.listen());
        OtherWalletsBridge b(script("app-attach-tcp", "touch " + marker + "; exec sleep 30"), d);
        b.setUseTcp(true);
        b.setTiming(50, 5000, 20);
        b.activate();
        QTRY_COMPARE(b.status(), QString("locked"));
        QVERIFY(!QFile::exists(marker));
        QTRY_COMPARE(b.wallets().size(), 2);
        QTRY_COMPARE(app.eventClients.size(), 1);
        app.locked = false;
        app.push("wallet");
        QTRY_COMPARE(b.status(), QString("ready"));
        QTRY_COMPARE(b.receiveAddress(), QString("4FakeAddress"));
        QTRY_COMPARE(b.history().size(), 1);
        QCOMPARE(b.balance().value("assets").toList().value(0).toMap().value("available").toString(), QString("0.5"));
        for (const QJsonObject &r : app.requests)
            QCOMPARE(r.value("token").toString().toLatin1(), app.token);
        QSignalSpy shown(&b, &OtherWalletsBridge::showFinished);
        b.show("receive", "desktopbtc1");
        QTRY_COMPARE(shown.count(), 1);
        QCOMPARE(shown.at(0).at(0).toBool(), true);
        QJsonObject showReq;
        for (const QJsonObject &r : app.requests) if (r.value("method") == "show") showReq = r;
        QCOMPARE(showReq.value("params").toObject().value("wallet").toString(), QString("desktopbtc1"));
        b.shutdown();
    }

    void stalePortAfterCrashThenStartTcp()
    {
        const QString d = newDataDir();
        const QString argsFile = tmp.path() + "/args-start-tcp";
        FakeApp app(d, true);
        OtherWalletsBridge b(script("app-start-tcp", "echo \"$@\" >> " + argsFile + "; exec sleep 60"), d);
        b.setUseTcp(true);
        b.setTiming(50, 5000, 20);
        b.activate();                                   // no ipc.port: the bridge starts the app hidden
        QTRY_COMPARE(b.status(), QString("starting"));
        QVERIFY(b.startedByGui());
        app.writeToken();
        QVERIFY(app.listen());
        QTRY_COMPARE(b.status(), QString("ready"));
        const quint16 port1 = app.lastPort;
        const qint64 pid1 = b.processId();
        ::kill(pid_t(pid1), SIGKILL);
        app.stop();                                     // ipc.port still names the dead port
        QTRY_COMPARE(b.status(), QString("stopped"));
        QVERIFY(QFile::exists(d + "/ipc.port"));
        QTest::qWait(300);
        QCOMPARE(b.status(), QString("stopped"));       // a stale port file does not look like a running app
        app.token = QByteArray(64, 'd');
        b.start();
        QTRY_COMPARE(b.status(), QString("starting"));
        const qint64 pid2 = b.processId();
        QVERIFY(pid2 != pid1 && alive(pid2));
        QTest::qWait(200);                              // retries against the stale port meanwhile
        QCOMPARE(b.status(), QString("starting"));
        app.writeToken();
        QVERIFY(app.listen());
        QVERIFY(app.lastPort != 0);
        QTRY_COMPARE(b.status(), QString("ready"));
        QCOMPARE(app.requests.last().value("token").toString().toLatin1(), app.token);
        Q_UNUSED(port1);
        b.shutdown();
        QTRY_VERIFY(!alive(pid2));
    }

    void badPortFileIsNotUsedTcp()
    {
        const QString d = newDataDir();
        FakeApp app(d, true);
        app.writeToken();
        QFile f(d + "/ipc.port");
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("99999\n");
        f.close();
        const QString runs = tmp.path() + "/runs-badport";
        OtherWalletsBridge b(script("app-badport", "echo run >> " + runs + "; exec sleep 30"), d);
        b.setUseTcp(true);
        b.setTiming(50, 5000, 20);
        b.activate();                                   // invalid port: treated as "not running"
        QTRY_VERIFY(QFile::exists(runs));
        QVERIFY(b.startedByGui());
        const qint64 pid = b.processId();
        b.shutdown();
        QTRY_VERIFY(!alive(pid));
    }

    void longDataDirIsFineOverTcp()
    {
        const QString d = tmp.path() + "/" + QString(110, QLatin1Char('y')) + QString::fromUtf8("/J\u00f6rg \u00fc\u00df \u0436");
        QDir().mkpath(d);
        FakeApp app(d, true);
        app.writeToken();
        QVERIFY(app.listen());
        OtherWalletsBridge b(script("app-long-tcp", "exec sleep 30"), d);
        b.setUseTcp(true);
        b.setTiming(50, 5000, 20);
        b.activate();
        QTRY_COMPARE(b.status(), QString("ready"));
        QCOMPARE(b.dataDir(), d);
    }

    // ---- pay (API v2) ----
    OtherWalletsBridge *readyBridge(FakeApp &app, const QString &d, int api)
    {
        app.apiVersion = api;
        app.writeToken();
        if (!app.listen())
            return nullptr;
        auto *b = new OtherWalletsBridge(script("app-pay" + QString::number(n), "exec sleep 30"), d, this);
        b->setTiming(50, 5000, 20);
        b->activate();
        return b;
    }

    void payNeedsApiV2()
    {
        const QString d = newDataDir();
        FakeApp app(d);
        OtherWalletsBridge *b = readyBridge(app, d, 1);
        QTRY_COMPARE(b->status(), QString("ready"));
        QCOMPARE(b->apiVersion(), 1);
        QVERIFY(!b->canPay());
        QVERIFY(!app.methods.contains("dexWallets"));   // an old app is not asked
        QVERIFY(!b->pay("ETH", "0.01", "0xa55a57e26090fbcbaaa34d8e1ed74d8172547aa4"));
        QCOMPARE(b->payment().value("state").toString(), QString("failed"));
        QVERIFY(b->payment().value("error").toString().contains("too old"));
        QVERIFY(!app.methods.contains("pay"));
        delete b;
    }

    void payValidatesBeforeAsking()
    {
        const QString d = newDataDir();
        FakeApp app(d);
        OtherWalletsBridge *b = readyBridge(app, d, 2);
        QTRY_VERIFY(b->canPay());
        QVERIFY(!b->pay("XMZ", "1", "0xa55a57e26090fbcbaaa34d8e1ed74d8172547aa4"));        // XMZ is the GUI's own
        QVERIFY(!b->pay("ETH", "0", "0xa55a57e26090fbcbaaa34d8e1ed74d8172547aa4"));        // zero
        QVERIFY(!b->pay("ETH", "1e-3", "0xa55a57e26090fbcbaaa34d8e1ed74d8172547aa4"));     // not plain decimal
        QVERIFY(!b->pay("ETH", "0.01", "0xa55a"));                                         // short address
        QVERIFY(!b->pay("SOL", "0.01", "0xa55a57e26090fbcbaaa34d8e1ed74d8172547aa4"));     // EVM address for SOL
        QVERIFY(!b->pay("USDT", "5", "0xa55a57e26090fbcbaaa34d8e1ed74d8172547aa4"));       // USDT is on Solana
        QVERIFY(!app.methods.contains("pay"));
        delete b;
    }

    void payWalletsAndFlowToSent()
    {
        const QString d = newDataDir();
        FakeApp app(d);
        OtherWalletsBridge *b = readyBridge(app, d, 2);
        QTRY_VERIFY(b->canPay());
        QTRY_COMPARE(b->dexWallets().size(), 3);
        QCOMPARE(b->dexWalletFor("ETH").value("name").toString(), QString("eth1"));
        QCOMPARE(b->dexWalletFor("USDT").value("name").toString(), QString("sol-b"));   // the preferred one
        QVERIFY(b->dexWalletFor("BNB").isEmpty());
        QVERIFY(b->dexWalletFor("USDT-BSC").isEmpty());

        const QString to = "So1Trade9999999999999999999999999999999999";
        QVERIFY(b->pay("USDT", "12.5", to, "sol-b", "To buy XMZ on the Monzero exchange"));
        QTRY_COMPARE(b->payment().value("state").toString(), QString("waiting"));
        const QJsonObject sent = app.requests.last();
        QCOMPARE(sent.value("method").toString(), QString("pay"));
        const QJsonObject pr = sent.value("params").toObject();
        QCOMPARE(pr.value("coin").toString(), QString("USDT"));
        QCOMPARE(pr.value("amount").toString(), QString("12.5"));
        QCOMPARE(pr.value("to").toString(), to);
        QCOMPARE(pr.value("wallet").toString(), QString("sol-b"));
        QCOMPARE(pr.value("purpose").toString(), QString("To buy XMZ on the Monzero exchange"));
        // a second payment while one is open is refused without asking the app
        const int pays = app.count("pay");
        QVERIFY(!b->pay("ETH", "0.01", "0xa55a57e26090fbcbaaa34d8e1ed74d8172547aa4"));
        QCOMPARE(app.count("pay"), pays);
        QCOMPARE(b->payment().value("payId").toString(), QString("p1"));   // the open one is kept
        QCOMPARE(b->payment().value("coin").toString(), QString("USDT"));
        app.payState = QJsonObject{{"payId", "p1"}, {"state", "sent"}, {"txid", "5abc"}, {"fee", "0.000005 SOL"}};
        app.push("pay");
        QTRY_COMPARE(b->payment().value("state").toString(), QString("sent"));
        QCOMPARE(b->payment().value("txid").toString(), QString("5abc"));
        b->clearPayment();
        QVERIFY(b->payment().isEmpty());
        delete b;
    }

    void payPollsWithoutEvents()
    {
        const QString d = newDataDir();
        FakeApp app(d);
        OtherWalletsBridge *b = readyBridge(app, d, 2);
        QTRY_VERIFY(b->canPay());
        QVERIFY(b->pay("ETH", "0.02", "0xa55a57e26090fbcbaaa34d8e1ed74d8172547aa4"));
        QTRY_COMPARE(b->payment().value("state").toString(), QString("waiting"));
        b->clearPayment();   // ignored while open
        QCOMPARE(b->payment().value("state").toString(), QString("waiting"));
        app.payState = QJsonObject{{"payId", "p1"}, {"state", "declined"}, {"error", "You cancelled the payment in Monzero Wallet."}};
        QTRY_COMPARE_WITH_TIMEOUT(b->payment().value("state").toString(), QString("declined"), 8000);
        QVERIFY(app.count("payStatus") >= 1);
        delete b;
    }

    void payErrorsAreExplained()
    {
        const QString d = newDataDir();
        FakeApp app(d);
        OtherWalletsBridge *b = readyBridge(app, d, 2);
        QTRY_VERIFY(b->canPay());
        app.payError = "busy";
        QVERIFY(b->pay("ETH", "0.02", "0xa55a57e26090fbcbaaa34d8e1ed74d8172547aa4"));
        QTRY_COMPARE(b->payment().value("state").toString(), QString("failed"));
        QVERIFY(b->payment().value("error").toString().contains("another payment"));
        app.payError = "not_found";
        QVERIFY(b->pay("BNB", "0.02", "0xa55a57e26090fbcbaaa34d8e1ed74d8172547aa4"));
        QTRY_COMPARE(b->payment().value("state").toString(), QString("failed"));
        QVERIFY(b->payment().value("error").toString().contains("no BNB wallet"));
        // the app restarted and forgot the payment
        app.payError.clear();
        app.payStatusKnown = false;
        QVERIFY(b->pay("ETH", "0.02", "0xa55a57e26090fbcbaaa34d8e1ed74d8172547aa4"));
        app.push("pay");
        QTRY_COMPARE(b->payment().value("state").toString(), QString("unknown"));
        QVERIFY(b->payment().value("error").toString().contains("history"));
        delete b;
    }

    // API v3: an order's key is asked, waited for, and handed to the native handler once (never kept
    // here); refusals and cancels arrive as states; holds go to the app, again after a reconnect
    void tradeKeyGoesToTheHandlerOnce()
    {
        const QString d = newDataDir();
        FakeApp app(d);
        OtherWalletsBridge *b = readyBridge(app, d, 3);
        QTRY_VERIFY(b->canTradeFromWallets());
        QStringList answers;
        QByteArray gotKey;
        b->setTradeKeyHandler([&](const QString &state, const QString &error, const QString &network, const QString &address, QByteArray &key) {
            answers << state + "|" + network + "|" + address + "|" + error;
            gotKey = key;
            key.clear();
        });
        QVERIFY(!b->requestTradeKey("XMZ", "eth1", "Buy"));            // ETH BNB SOL only
        QVERIFY(!b->requestTradeKey("ETH", "eth1", "   "));            // an order text is needed
        QVERIFY(b->requestTradeKey("ETH", "eth1", "Buy 2,000 XMZ for 0.0015 ETH"));
        QVERIFY(!b->requestTradeKey("ETH", "eth1", "another"));        // one at a time
        QTRY_COMPARE(b->tradeKeyRequest().value("state").toString(), QString("waiting"));
        const QJsonObject sent = app.requests.last();
        QCOMPARE(sent.value("method").toString(), QString("tradeKey"));
        QCOMPARE(sent.value("params").toObject().value("order").toString(), QString("Buy 2,000 XMZ for 0.0015 ETH"));
        QCOMPARE(sent.value("params").toObject().value("wallet").toString(), QString("eth1"));
        QVERIFY(answers.isEmpty());
        const QString key(64, 'a');
        app.tradeKeyState = QJsonObject{{"requestId", "r1"}, {"state", "granted"}, {"key", key}, {"address", "0x1111111111111111111111111111111111111111"}};
        QTRY_COMPARE_WITH_TIMEOUT(answers.size(), 1, 8000);
        QCOMPARE(answers.first(), QString("granted|ETH|0x1111111111111111111111111111111111111111|"));
        QCOMPARE(QString::fromLatin1(gotKey), key);
        QCOMPARE(app.keyPickups, 1);
        // the bridge shows the request, never the key
        QCOMPARE(b->tradeKeyRequest().value("state").toString(), QString("delivered"));
        QVERIFY(!QJsonDocument(QJsonObject::fromVariantMap(b->tradeKeyRequest())).toJson().contains(key.toLatin1()));
        QTest::qWait(1500);
        QCOMPARE(answers.size(), 1);                                    // no more polling
        // cancelled in the app
        app.tradeKeyState = QJsonObject{{"requestId", "r1"}, {"state", "declined"}, {"error", "You cancelled the order in Monzero Wallet."}};
        QVERIFY(b->requestTradeKey("SOL", "sol-b", "Sell 100 XMZ for 0.01 SOL"));
        QTRY_COMPARE_WITH_TIMEOUT(answers.size(), 2, 8000);
        QVERIFY(answers.last().startsWith("declined|SOL||You cancelled"));
        // refused at once (another order showing)
        app.tradeKeyError = "busy";
        QVERIFY(b->requestTradeKey("ETH", "eth1", "Buy"));
        QTRY_COMPARE(answers.size(), 3);
        QVERIFY(answers.last().startsWith("failed|ETH||Monzero Wallet is already showing another order"));
        // holds go to the app
        b->setTradeHolds(QVariantList{QVariantMap{{"network", "ETH"}, {"address", "0x1111111111111111111111111111111111111111"}}});
        QTRY_COMPARE(app.lastHolds.size(), 1);
        delete b;
    }

    void tradeKeysNeedApiVersion3()
    {
        const QString d = newDataDir();
        FakeApp app(d);
        OtherWalletsBridge *b = readyBridge(app, d, 2);
        QTRY_VERIFY(b->canPay());
        QVERIFY(!b->canTradeFromWallets());
        QVERIFY(!b->requestTradeKey("ETH", "eth1", "Buy"));
        b->setTradeHolds(QVariantList{QVariantMap{{"network", "ETH"}, {"address", "0x1"}}});
        QTest::qWait(300);
        QCOMPARE(app.count("tradeHolds"), 0);
        delete b;
    }

    void exitCodeProblemText()
    {
        QVERIFY(!OtherWalletsBridge::exitCodeProblem(int(0xC0000135u)).isEmpty());
        QVERIFY(!OtherWalletsBridge::exitCodeProblem(int(0xC000007Bu)).isEmpty());
        QVERIFY(OtherWalletsBridge::exitCodeProblem(1).isEmpty());
        QVERIFY(OtherWalletsBridge::exitCodeProblem(0).isEmpty());
    }

    void loaderProblemText()
    {
        QVERIFY(OtherWalletsBridge::loaderProblem("version `GLIBC_2.39' not found").contains("2.39"));
        QVERIFY(OtherWalletsBridge::loaderProblem("error while loading shared libraries: libgtk-3.so.0: cannot open").contains("libgtk-3.so.0"));
        QVERIFY(OtherWalletsBridge::loaderProblem("all fine").isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestOtherWallets)
#include "test_other_wallets.moc"
