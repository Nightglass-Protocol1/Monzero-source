// Copyright (c) 2026, The Monzero Project
// Distributed under the BSD 3-Clause license.
//
// OtherWalletsBridge against a fake "Monzero Wallet" app: a JSON-lines QLocalServer in a temp data
// folder (protocol: cake/evidence/desktop-ipc/API.md) plus small shell scripts standing in for the
// app binary (start, crash, glibc loader error, second start).
//   cmake -S gui/tests/other-wallets -B <build> && cmake --build <build> && <build>/other_wallets_tests

#include <QtTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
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
    QList<QLocalSocket *> clients;
    QList<QLocalSocket *> eventClients;
    QLocalServer server;

    explicit FakeApp(const QString &d) : dir(d) {}

    void writeToken()
    {
        QFile f(dir + "/ipc.token");
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(token + "\n");
    }
    bool listen()
    {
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
    void stop()
    {
        for (QLocalSocket *s : clients) s->abort();
        clients.clear();
        eventClients.clear();
        server.close();
        QFile::remove(dir + "/ipc.sock");
    }
    void push(const char *event)
    {
        for (QLocalSocket *s : eventClients)
            s->write(QByteArray("{\"event\":\"") + event + "\"}\n");
    }
    int count(const QString &m) const { return methods.count(m); }

private:
    void reply(QLocalSocket *s, const QJsonValue &id, const QJsonValue &result, const QString &err = QString())
    {
        QJsonObject o{{"id", id}};
        if (err.isEmpty()) o.insert("result", result);
        else o.insert("error", QJsonObject{{"code", err}, {"message", err}});
        s->write(QJsonDocument(o).toJson(QJsonDocument::Compact) + "\n");
    }
    void onRead(QLocalSocket *s)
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
                reply(s, id, QJsonObject{{"app", "Monzero Wallet"}, {"version", "0.1.0"}, {"apiVersion", 1}, {"state", "ready"},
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

    void loaderProblemText()
    {
        QVERIFY(OtherWalletsBridge::loaderProblem("version `GLIBC_2.39' not found").contains("2.39"));
        QVERIFY(OtherWalletsBridge::loaderProblem("error while loading shared libraries: libgtk-3.so.0: cannot open").contains("libgtk-3.so.0"));
        QVERIFY(OtherWalletsBridge::loaderProblem("all fine").isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestOtherWallets)
#include "test_other_wallets.moc"
