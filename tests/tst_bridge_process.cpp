// BridgeProcess with small shell scripts standing in for a real bridge.
#include "core/bridge_process.h"

#include <QElapsedTimer>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

using namespace leansip;

class TstBridgeProcess : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;

    QString script(const QString &name, const QByteArray &body)
    {
        const QString path = m_dir.filePath(name);
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly))
            qFatal("cannot write %s", qPrintable(path));
        f.write("#!/bin/sh\n" + body);
        f.close();
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        return path;
    }

    static settings::Profile profile(const QStringList &command)
    {
        settings::Profile p;
        p.name = QStringLiteral("office");
        p.aor = QStringLiteral("sip:alice@pbx.local");
        p.authUser = QStringLiteral("alice@example.com");
        p.outbound = QStringLiteral("sip:127.0.0.1:5070");
        settings::Bridge b;
        b.command = command;
        b.env.insert(QStringLiteral("EXTRA"), QStringLiteral("x y"));
        p.bridge = b;
        return p;
    }

private slots:
    void environmentCarriesTheProfile()
    {
        auto p = profile({QStringLiteral("/bin/true")});
        QProcessEnvironment base;
        base.insert(QStringLiteral("PATH"), QStringLiteral("/usr/bin"));
        const auto env = BridgeProcess::environment(p, QStringLiteral("s3cret"), QStringLiteral("/run/x"), base);
        QCOMPARE(env.value(QStringLiteral("LEANSIP_PROFILE")), QStringLiteral("office"));
        QCOMPARE(env.value(QStringLiteral("LEANSIP_AOR")), QStringLiteral("sip:alice@pbx.local"));
        QCOMPARE(env.value(QStringLiteral("LEANSIP_AUTH_USER")), QStringLiteral("alice@example.com"));
        QCOMPARE(env.value(QStringLiteral("LEANSIP_PASSWORD")), QStringLiteral("s3cret"));
        QCOMPARE(env.value(QStringLiteral("LEANSIP_OUTBOUND")), QStringLiteral("sip:127.0.0.1:5070"));
        QCOMPARE(env.value(QStringLiteral("LEANSIP_RUNTIME_DIR")), QStringLiteral("/run/x"));
        QCOMPARE(env.value(QStringLiteral("EXTRA")), QStringLiteral("x y"));
        QCOMPARE(env.value(QStringLiteral("PATH")), QStringLiteral("/usr/bin"));
    }

    void readyLineAndArguments()
    {
        // Echoes what it got, then READY, then stays up.
        const auto path = script(QStringLiteral("b.sh"),
                                 "echo \"args=$1,$2 aor=$LEANSIP_AOR pw=$LEANSIP_PASSWORD\" >&2\n"
                                 "echo 'READY sip=127.0.0.1:5070 aor=sip:alice@pbx.local'\n"
                                 "exec sleep 30\n");
        BridgeProcess b;
        QSignalSpy ready(&b, &BridgeProcess::ready);
        QSignalSpy out(&b, &BridgeProcess::output);
        const auto p = profile({path, QStringLiteral("--a"), QStringLiteral("b c")});
        QVERIFY(b.start(*p.bridge, BridgeProcess::environment(p, QStringLiteral("pw1"), QStringLiteral("/tmp"))));
        QVERIFY(b.waitForReady(5000));
        QVERIFY(b.isReady());
        QCOMPARE(ready.size(), 1);
        QCOMPARE(ready[0][0].toString(), QStringLiteral("READY sip=127.0.0.1:5070 aor=sip:alice@pbx.local"));
        QTRY_VERIFY([&] {
            for (const auto &o : out)
                if (o[0].toString().contains(QStringLiteral("args=--a,b c aor=sip:alice@pbx.local pw=pw1")))
                    return true;
            return false;
        }());
        b.stop(2000);
        QVERIFY(!b.isRunning());
    }

    void waitTimesOutWithoutReady()
    {
        const auto path = script(QStringLiteral("silent.sh"), "exec sleep 30\n");
        BridgeProcess b;
        const auto p = profile({path});
        QVERIFY(b.start(*p.bridge, QProcessEnvironment::systemEnvironment()));
        QElapsedTimer t;
        t.start();
        QVERIFY(!b.waitForReady(300));
        QVERIFY(t.elapsed() < 3000);
        QVERIFY(b.isRunning());
    }

    void restartsAfterExitAndStopEndsIt()
    {
        // Counts its runs in a file, says READY, exits 3.
        const QString counter = m_dir.filePath(QStringLiteral("runs"));
        const auto path = script(QStringLiteral("flaky.sh"),
                                 QStringLiteral("echo run >> '%1'\necho READY\nexit 3\n").arg(counter).toUtf8());
        BridgeProcess b;
        b.setRestartDelays({50});
        QSignalSpy exited(&b, &BridgeProcess::exited);
        QSignalSpy ready(&b, &BridgeProcess::ready);
        const auto p = profile({path});
        QVERIFY(b.start(*p.bridge, QProcessEnvironment::systemEnvironment()));
        QTRY_VERIFY_WITH_TIMEOUT(exited.size() >= 3, 5000);
        QVERIFY(ready.size() >= 3);  // READY again after every restart
        QCOMPARE(exited[0][0].toInt(), 3);
        b.stop();
        const auto runsAtStop = exited.size();
        QTest::qWait(300);
        QVERIFY(exited.size() <= runsAtStop + 1);  // at most the one already in flight
        QVERIFY(!b.isRunning());
    }

    void stopKillsAStubbornBridge()
    {
        const auto path = script(QStringLiteral("stubborn.sh"), "trap '' TERM\necho READY\nwhile :; do sleep 1; done\n");
        BridgeProcess b;
        const auto p = profile({path});
        QVERIFY(b.start(*p.bridge, QProcessEnvironment::systemEnvironment()));
        QVERIFY(b.waitForReady(5000));
        QElapsedTimer t;
        t.start();
        b.stop(300);
        QVERIFY(!b.isRunning());
        QVERIFY(t.elapsed() < 3000);
    }

    void lastLineWithoutNewlineIsLogged()
    {
        const auto path = script(QStringLiteral("tail.sh"), "printf 'fatal: bad password' >&2\nexit 1\n");
        BridgeProcess b;
        b.setRestartDelays({60000});
        QSignalSpy out(&b, &BridgeProcess::output);
        QSignalSpy exited(&b, &BridgeProcess::exited);
        const auto p = profile({path});
        QVERIFY(b.start(*p.bridge, QProcessEnvironment::systemEnvironment()));
        QTRY_COMPARE(exited.size(), 1);
        bool seen = false;
        for (const auto &o : out)
            seen = seen || o[0].toString() == QStringLiteral("bridge: fatal: bad password");
        QVERIFY(seen);
        b.stop();
    }

    void stopEndsAReadyWait()
    {
        const auto path = script(QStringLiteral("slow.sh"), "exec sleep 30\n");
        BridgeProcess b;
        const auto p = profile({path});
        QVERIFY(b.start(*p.bridge, QProcessEnvironment::systemEnvironment()));
        QTimer::singleShot(200, &b, [&b] { b.stop(500); });
        QElapsedTimer t;
        t.start();
        QVERIFY(!b.waitForReady(10000));
        QVERIFY(t.elapsed() < 5000);
        QVERIFY(!b.isRunning());
    }

    void waitEndsWhenTheBridgeExitsEarly()
    {
        const auto path = script(QStringLiteral("early.sh"), "exit 2\n");
        BridgeProcess b;
        b.setRestartDelays({60000});
        const auto p = profile({path});
        QVERIFY(b.start(*p.bridge, QProcessEnvironment::systemEnvironment()));
        QElapsedTimer t;
        t.start();
        QVERIFY(!b.waitForReady(10000));
        QVERIFY(t.elapsed() < 5000);
        b.stop();
    }

    void missingProgramFailsToStart()
    {
        BridgeProcess b;
        const auto p = profile({m_dir.filePath(QStringLiteral("does-not-exist"))});
        QVERIFY(!b.start(*p.bridge, QProcessEnvironment::systemEnvironment()));
        QVERIFY(!b.lastError().isEmpty());
        b.stop();
    }
};

QTEST_GUILESS_MAIN(TstBridgeProcess)
#include "tst_bridge_process.moc"
