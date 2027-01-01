// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// SIGTERM, SIGINT and SIGHUP end the event loop, they do not kill the process.
//
// The shell once kept the default action of these signals. A session stop
// then ended it with no destructor run, and LeakSanitizer never got to
// report. Each case here sends the signal to this very process: without the
// handler the test program dies on it, which the test run reports as a
// failure.

#include "QuitSignals.h"

#include <QCoreApplication>
#include <QTest>
#include <QTimer>

#include <csignal>

#include <unistd.h>

class TestQuitSignals : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        // Under nohup, this test starts with an ignored SIGHUP, and that one stays ignored.
        QVERIFY(std::signal(SIGHUP, SIG_DFL) != SIG_ERR);
        QVERIFY(Lambent::installQuitSignals(QCoreApplication::instance()));
        // One install for each process: the second call changes nothing.
        QVERIFY(!Lambent::installQuitSignals(QCoreApplication::instance()));
    }
    void aSignalQuitsTheEventLoop_data()
    {
        QTest::addColumn<int>("sig");
        QTest::newRow("SIGTERM") << SIGTERM;
        QTest::newRow("SIGINT") << SIGINT;
        QTest::newRow("SIGHUP") << SIGHUP;
    }
    void aSignalQuitsTheEventLoop()
    {
        QFETCH(int, sig);
        bool timedOut = false;
        QTimer guard;
        guard.setSingleShot(true);
        QObject::connect(&guard, &QTimer::timeout, QCoreApplication::instance(), [&timedOut] {
            timedOut = true;
            QCoreApplication::exit(2);
        });
        guard.start(5000);
        QTimer::singleShot(0, QCoreApplication::instance(), [sig] {
            ::kill(::getpid(), sig);
        });
        // The handler is installed before the signal.
        struct sigaction current{};
        QCOMPARE(::sigaction(sig, nullptr, &current), 0);
        QVERIFY(current.sa_handler != SIG_DFL);

        // quit() ends exec() with 0. The guard ends it with 2.
        QCOMPARE(QCoreApplication::exec(), 0);
        QVERIFY(!timedOut);

        QCOMPARE(::sigaction(sig, nullptr, &current), 0);
        if (sig == SIGHUP) {
            // The shell in a terminal sends it, and then the kernel. The second one does not end the exit.
            QVERIFY(current.sa_handler != SIG_DFL);
            QCOMPARE(::kill(::getpid(), sig), 0);
            QCoreApplication::processEvents();
            return;
        }
        // The signal is served once. The default action is back, so a second
        // signal ends a shell that hangs on its way out.
        QVERIFY(current.sa_handler == SIG_DFL);
    }
};

QTEST_GUILESS_MAIN(TestQuitSignals)
#include "test_quit_signals.moc"
