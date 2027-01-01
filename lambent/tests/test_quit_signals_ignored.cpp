// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A SIGHUP that the process ignores at its start stays ignored, as `nohup`
// asks for it. SIGTERM still quits. This is a program of its own,
// because installQuitSignals() works once for each process.

#include "QuitSignals.h"

#include <QCoreApplication>
#include <QTest>
#include <QTimer>

#include <csignal>

#include <unistd.h>

class TestQuitSignalsIgnored : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void aHangupThatIsIgnoredStaysIgnored()
    {
        QVERIFY(std::signal(SIGHUP, SIG_IGN) != SIG_ERR);
        QVERIFY(Lambent::installQuitSignals(QCoreApplication::instance()));

        struct sigaction current{};
        QCOMPARE(::sigaction(SIGHUP, nullptr, &current), 0);
        QVERIFY(current.sa_handler == SIG_IGN);

        // The loop goes on after SIGHUP, so its end comes from the timer. SIGTERM ends it with 0.
        QTimer::singleShot(0, this, [] {
            ::kill(::getpid(), SIGHUP);
        });
        QTimer::singleShot(200, this, [] {
            QCoreApplication::exit(2);
        });
        QCOMPARE(QCoreApplication::exec(), 2);
        QTimer guard;
        guard.callOnTimeout(this, [] {
            QCoreApplication::exit(2);
        });
        guard.start(5000);
        QTimer::singleShot(0, this, [] {
            ::kill(::getpid(), SIGTERM);
        });
        QCOMPARE(QCoreApplication::exec(), 0);
    }
};

QTEST_GUILESS_MAIN(TestQuitSignalsIgnored)
#include "test_quit_signals_ignored.moc"
