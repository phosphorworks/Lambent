// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// Tests that only the process of the compositor counts as the compositor, over a private dbus-daemon.

#include "CompositorProcess.h"

#include <QCoreApplication>
#include <QDBusConnectionInterface>
#include <QProcess>
#include <QScopeGuard>
#include <QTest>

#include <sys/socket.h>
#include <unistd.h>

#include <array>

using namespace PhosphorShellApp;

class TestCompositorProcess : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        m_daemon.start(QStringLiteral(LAMBENT_DBUS_DAEMON),
                       {QStringLiteral("--config-file=" LAMBENT_TEST_BUS_CONFIG), QStringLiteral("--nofork"),
                        QStringLiteral("--print-address=1")});
        QVERIFY(m_daemon.waitForReadyRead());
        m_address = QString::fromUtf8(m_daemon.readLine()).trimmed();
        m_shell = QDBusConnection::connectToBus(m_address, QStringLiteral("shell"));
        m_sender = QDBusConnection::connectToBus(m_address, QStringLiteral("sender"));
        QVERIFY(m_shell.isConnected() && m_sender.isConnected());
    }

    void cleanupTestCase()
    {
        QDBusConnection::disconnectFromBus(QStringLiteral("shell"));
        QDBusConnection::disconnectFromBus(QStringLiteral("sender"));
        m_daemon.terminate();
        QVERIFY(m_daemon.waitForFinished());
    }

    void theKernelNamesTheOtherEnd()
    {
        std::array<int, 2> ends{-1, -1};
        QCOMPARE(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends.data()), 0);
        const auto close = qScopeGuard([&ends] {
            ::close(ends[0]);
            ::close(ends[1]);
        });
        QCOMPARE(peerProcessId(ends[0]), QCoreApplication::applicationPid());
        QCOMPARE(peerProcessId(-1), 0);
        // This test has no Wayland connection.
        QCOMPARE(compositorProcessId(), 0);
    }

    void onlyTheProcessOfTheCompositorCounts_data()
    {
        QTest::addColumn<QString>("sender");
        QTest::addColumn<qint64>("process");
        QTest::addColumn<bool>("isIt");
        const qint64 own = QCoreApplication::applicationPid();
        QTest::newRow("the same process") << m_sender.baseService() << own << true;
        QTest::newRow("another process") << m_sender.baseService() << m_daemon.processId() << false;
        QTest::newRow("a compositor that is not known") << m_sender.baseService() << qint64(0) << false;
        QTest::newRow("a program that is gone") << QStringLiteral(":1.9999") << own << false;
        QTest::newRow("no sender") << QString() << own << false;
        // A program can take such a name, and only the unique name stays with one program.
        QTest::newRow("a name that a program chose") << QStringLiteral("org.example.Chosen") << own << false;
    }

    void onlyTheProcessOfTheCompositorCounts()
    {
        QFETCH(const QString, sender);
        QFETCH(const qint64, process);
        QFETCH(const bool, isIt);
        QVERIFY(m_sender.registerService(QStringLiteral("org.example.Chosen")));
        int answers = 0;
        askForProcess(m_shell, sender, process, this, [&answers] {
            ++answers;
        });
        // The bus answers in order, so a later question that counts is the end of the wait.
        bool isLaterAnswered = false;
        askForProcess(m_shell, m_sender.baseService(), QCoreApplication::applicationPid(), this, [&isLaterAnswered] {
            isLaterAnswered = true;
        });
        QTRY_VERIFY(isLaterAnswered);
        QCOMPARE(answers, isIt ? 1 : 0);
    }

    /// The program sent its message and ended. Nothing answers for it, and nothing waits.
    void aProgramThatEndedDoesNotCount()
    {
        QString sender;
        {
            const QDBusConnection gone = QDBusConnection::connectToBus(m_address, QStringLiteral("gone"));
            QVERIFY(gone.isConnected());
            sender = gone.baseService();
        }
        QDBusConnection::disconnectFromBus(QStringLiteral("gone"));
        const auto isThere = [this, &sender] {
            return m_shell.interface()->isServiceRegistered(sender).value();
        };
        QTRY_VERIFY(!isThere());
        int answers = 0;
        askForProcess(m_shell, sender, QCoreApplication::applicationPid(), this, [&answers] {
            ++answers;
        });
        bool isLaterAnswered = false;
        askForProcess(m_shell, m_sender.baseService(), QCoreApplication::applicationPid(), this, [&isLaterAnswered] {
            isLaterAnswered = true;
        });
        QTRY_VERIFY(isLaterAnswered);
        QCOMPARE(answers, 0);
    }

private:
    QProcess m_daemon;
    QString m_address;
    QDBusConnection m_shell{QStringLiteral("none")};
    QDBusConnection m_sender{QStringLiteral("none")};
};

QTEST_GUILESS_MAIN(TestCompositorProcess)
#include "test_compositor_process.moc"
