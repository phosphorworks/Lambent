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

#include <array>
#include <csignal>
#include <cstddef>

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
        for (std::size_t i = 0; i < kSignals.size(); ++i) {
            QCOMPARE(::sigaction(kSignals[i], nullptr, &m_handlers[i]), 0);
        }
    }
    // Each row needs the state before the first signal.
    void init()
    {
        for (std::size_t i = 0; i < kSignals.size(); ++i) {
            QCOMPARE(::sigaction(kSignals[i], &m_handlers[i], nullptr), 0);
        }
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

        // One SIGTERM or SIGINT then ends a shell that hangs on its way out, whatever the first signal was.
        for (const int next : {SIGTERM, SIGINT}) {
            QCOMPARE(::sigaction(next, nullptr, &current), 0);
            QVERIFY(current.sa_handler == SIG_DFL);
        }
        // The shell in a terminal sends SIGHUP, and then the kernel. Another one does not end the exit.
        QCOMPARE(::sigaction(SIGHUP, nullptr, &current), 0);
        QVERIFY(current.sa_handler != SIG_DFL);
        QCOMPARE(::kill(::getpid(), SIGHUP), 0);
        QCoreApplication::processEvents();
    }

private:
    static constexpr std::array<int, 3> kSignals{SIGTERM, SIGINT, SIGHUP};
    std::array<struct sigaction, 3> m_handlers{};
};

QTEST_GUILESS_MAIN(TestQuitSignals)
#include "test_quit_signals.moc"
