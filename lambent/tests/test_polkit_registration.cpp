// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// What the shell does when it cannot become the polkit agent, against a fake
// polkitd on a private bus. That bus is the system bus of this process, so the
// real polkitd never gets a call.

#include "PolkitController.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusServiceWatcher>
#include <QDBusVirtualObject>
#include <QMutex>
#include <QProcess>
#include <QSignalSpy>
#include <QTest>
#include <QThread>

#include <chrono>
#include <optional>

using namespace std::chrono_literals;
using PhosphorShellApp::PolkitController;

namespace {

const QString kService = QStringLiteral("org.freedesktop.PolicyKit1");

} // namespace

/// Lives in a thread of its own: the end of an agent waits for the answer.
class FakePolkitd : public QDBusVirtualObject
{
public:
    enum class Mode {
        Answer,
        Refuse,
        Hold
    };

    void setMode(Mode mode)
    {
        const QMutexLocker lock(&m_mutex);
        m_mode = mode;
    }
    void reset()
    {
        const QMutexLocker lock(&m_mutex);
        m_mode = Mode::Answer;
        m_registrations = 0;
        m_held.reset();
    }
    int registrations() const
    {
        const QMutexLocker lock(&m_mutex);
        return m_registrations;
    }
    std::optional<QDBusMessage> held() const
    {
        const QMutexLocker lock(&m_mutex);
        return m_held;
    }
    static QDBusMessage refusal(const QDBusMessage& message)
    {
        return message.createErrorReply(QStringLiteral("org.freedesktop.PolicyKit1.Error.Failed"),
                                        QStringLiteral("An authentication agent already exists"));
    }

    QString introspect(const QString&) const override
    {
        return {};
    }
    bool handleMessage(const QDBusMessage& message, const QDBusConnection& connection) override
    {
        const QMutexLocker lock(&m_mutex);
        if (message.member() == QLatin1String("GetAll")) {
            connection.send(message.createReply(QVariantMap{}));
        } else if (message.member().startsWith(QLatin1String("RegisterAuthenticationAgent"))) {
            ++m_registrations;
            if (m_mode == Mode::Hold) {
                message.setDelayedReply(true);
                m_held = message;
            } else {
                connection.send(m_mode == Mode::Refuse ? refusal(message) : message.createReply());
            }
        } else {
            connection.send(message.createReply());
        }
        return true;
    }

private:
    mutable QMutex m_mutex;
    Mode m_mode = Mode::Answer;
    int m_registrations = 0;
    std::optional<QDBusMessage> m_held;
};

class TestPolkitRegistration final : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        m_bus.start(QStringLiteral(LAMBENT_DBUS_DAEMON),
                    {QStringLiteral("--config-file=" LAMBENT_TEST_BUS_CONFIG), QStringLiteral("--nofork"),
                     QStringLiteral("--print-address=1")});
        QVERIFY(m_bus.waitForReadyRead());
        const QByteArray address = m_bus.readLine().trimmed();
        QVERIFY(!address.isEmpty());
        qputenv("DBUS_SYSTEM_BUS_ADDRESS", address);
        m_daemon = QDBusConnection::connectToBus(QString::fromUtf8(address), QStringLiteral("fake-polkitd"));
        QVERIFY(m_daemon.isConnected());
        m_polkitd.moveToThread(&m_thread);
        m_thread.start();
        QVERIFY(m_daemon.registerVirtualObject(QStringLiteral("/org/freedesktop/PolicyKit1/Authority"), &m_polkitd));
    }

    void init()
    {
        m_polkitd.reset();
        QVERIFY(m_daemon.registerService(kService));
    }

    void cleanup()
    {
        m_daemon.unregisterService(kService);
    }

    void cleanupTestCase()
    {
        QDBusConnection::disconnectFromBus(QStringLiteral("fake-polkitd"));
        m_thread.quit();
        QVERIFY(m_thread.wait());
        m_bus.terminate();
        QVERIFY(m_bus.waitForFinished());
    }

    void theAgentRegisters()
    {
        PolkitController controller(nullptr, {.sessionId = QStringLiteral("test-session")});
        QSignalSpy changed(&controller, &PolkitController::registeredChanged);
        controller.registerAgent();
        QTRY_VERIFY(controller.isRegistered());
        QCOMPARE(changed.count(), 1);
        QCOMPARE(m_polkitd.registrations(), 1);
    }

    // The agent of another program holds the session, and later it ends.
    void aRefusedAgentTriesAgain()
    {
        m_polkitd.setMode(FakePolkitd::Mode::Refuse);
        PolkitController controller(nullptr, {.sessionId = QStringLiteral("test-session"), .firstRetry = 10ms});
        controller.registerAgent();
        QTRY_VERIFY(m_polkitd.registrations() >= 3);
        QVERIFY(!controller.isRegistered());
        m_polkitd.setMode(FakePolkitd::Mode::Answer);
        QTRY_VERIFY(controller.isRegistered());

        // No try comes after the success.
        const int registrations = m_polkitd.registrations();
        QTest::qWait(100);
        QCOMPARE(m_polkitd.registrations(), registrations);
    }

    // Only the new polkitd brings the next try here: the time to it is an hour.
    void aNewPolkitdGetsTheAgentAtOnce()
    {
        m_polkitd.setMode(FakePolkitd::Mode::Refuse);
        PolkitController controller(nullptr, {.sessionId = QStringLiteral("test-session"), .firstRetry = 1h});
        controller.registerAgent();
        QTRY_COMPARE(m_polkitd.registrations(), 1);
        QVERIFY(m_daemon.unregisterService(kService));
        m_polkitd.setMode(FakePolkitd::Mode::Answer);
        QVERIFY(m_daemon.registerService(kService));
        QTRY_VERIFY(controller.isRegistered());
        QCOMPARE(m_polkitd.registrations(), 2);
    }

    // The shell starts before polkitd.
    void aLatePolkitdGetsTheAgent()
    {
        QVERIFY(m_daemon.unregisterService(kService));
        PolkitController controller(nullptr, {.sessionId = QStringLiteral("test-session"), .firstRetry = 1h});
        controller.registerAgent();
        QTest::qWait(100);
        QVERIFY(!controller.isRegistered());
        QVERIFY(m_daemon.registerService(kService));
        QTRY_VERIFY(controller.isRegistered());
    }

    // The old polkitd hangs, and its call fails only after the new one is there.
    void aNewPolkitdGetsTheAgentAfterACallToTheOldOne()
    {
        m_polkitd.setMode(FakePolkitd::Mode::Hold);
        PolkitController controller(nullptr, {.sessionId = QStringLiteral("test-session"), .firstRetry = 1h});
        // This watcher is on the same connection and gets the signal after the one of the controller.
        const QDBusServiceWatcher watcher(kService, QDBusConnection::systemBus(),
                                          QDBusServiceWatcher::WatchForRegistration);
        QSignalSpy started(&watcher, &QDBusServiceWatcher::serviceRegistered);
        controller.registerAgent();
        QTRY_VERIFY(m_polkitd.held());
        QVERIFY(m_daemon.unregisterService(kService));
        QVERIFY(m_daemon.registerService(kService));
        QTRY_COMPARE(started.count(), 1);
        QVERIFY(!controller.isRegistered());
        m_polkitd.setMode(FakePolkitd::Mode::Answer);
        m_daemon.send(FakePolkitd::refusal(*m_polkitd.held()));
        QTRY_VERIFY(controller.isRegistered());
        QCOMPARE(m_polkitd.registrations(), 2);
    }

private:
    QProcess m_bus;
    QDBusConnection m_daemon{QString()};
    FakePolkitd m_polkitd;
    QThread m_thread;
};

QTEST_MAIN(TestPolkitRegistration)
#include "test_polkit_registration.moc"
