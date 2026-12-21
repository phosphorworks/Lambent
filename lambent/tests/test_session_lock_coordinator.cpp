// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PhosphorLiveController.h"

#include <PhosphorIpc/IpcCallContext.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorServiceLock/LockService.h>
#include <PhosphorServiceLock/QmlRegistration.h>
#include <PhosphorServiceSession/QmlRegistration.h>
#include <PhosphorServiceSession/SessionHost.h>

#include <QByteArray>
#include <QCoreApplication>
#include <QEvent>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <QVariantMap>

#include <memory>
#include <optional>

namespace {

class FakeSessionHost final : public QObject
{
    Q_OBJECT

public:
    explicit FakeSessionHost(QObject* parent = nullptr)
        : QObject(parent)
    {
    }

    Q_INVOKABLE void allowSleep()
    {
        ++allowSleepCalls;
    }

    Q_INVOKABLE void terminateSession()
    {
        ++terminateCalls;
    }

    void triggerAboutToSleep()
    {
        Q_EMIT aboutToSleep();
    }

    void triggerPrepareForSleep(bool beforeSleep)
    {
        Q_EMIT prepareForSleep(beforeSleep);
    }

    void triggerLogoutRequested()
    {
        Q_EMIT logoutRequested();
    }

    int allowSleepCalls = 0;
    int terminateCalls = 0;

Q_SIGNALS:
    void lockRequested();
    void aboutToSleep();
    void prepareForSleep(bool beforeSleep);
    void logoutRequested();
};

class FakeIdleController final : public QObject
{
    Q_OBJECT

public:
    explicit FakeIdleController(QObject* parent = nullptr)
        : QObject(parent)
    {
    }

    Q_INVOKABLE void wakeOutputsFromIdle()
    {
        ++wakeCalls;
    }

    int wakeCalls = 0;
};

class FakeLockService final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool supported READ supported NOTIFY supportedChanged)
    Q_PROPERTY(int state READ state NOTIFY stateChanged)
    Q_PROPERTY(bool locked READ locked NOTIFY stateChanged)

public:
    explicit FakeLockService(QObject* parent = nullptr)
        : QObject(parent)
    {
    }

    [[nodiscard]] bool supported() const noexcept
    {
        return m_supported;
    }
    [[nodiscard]] int state() const noexcept
    {
        return m_state;
    }
    [[nodiscard]] bool locked() const noexcept
    {
        return m_state == static_cast<int>(PhosphorServiceLock::LockService::State::Locked)
            || m_state == static_cast<int>(PhosphorServiceLock::LockService::State::Authenticating);
    }

    void setSupported(bool on)
    {
        if (m_supported != on) {
            m_supported = on;
            Q_EMIT supportedChanged();
        }
    }

    void setState(PhosphorServiceLock::LockService::State next)
    {
        const int raw = static_cast<int>(next);
        if (m_state != raw) {
            m_state = raw;
            Q_EMIT stateChanged();
        }
    }

    Q_INVOKABLE void lock()
    {
        ++lockCalls;
        if (!m_supported || m_state != static_cast<int>(PhosphorServiceLock::LockService::State::Unlocked)) {
            return;
        }
        setState(PhosphorServiceLock::LockService::State::Locking);
    }

    int lockCalls = 0;

Q_SIGNALS:
    void supportedChanged();
    void stateChanged();

private:
    bool m_supported = true;
    int m_state = static_cast<int>(PhosphorServiceLock::LockService::State::Unlocked);
};

class MockSessionIpc final : public QObject, protected PhosphorIpc::IpcCallContext
{
    Q_OBJECT

public:
    explicit MockSessionIpc(QObject* parent = nullptr)
        : QObject(parent)
    {
    }

    Q_INVOKABLE QVariantMap status()
    {
        ++statusCalls;
        return statusMap;
    }

    Q_INVOKABLE bool quit()
    {
        ++quitCalls;
        if (failNextQuit) {
            failNextQuit = false;
            sendErrorReply(QStringLiteral("Refused"));
            return false;
        }
        return true;
    }

    QVariantMap statusMap{
        {QStringLiteral("running"), true},           {QStringLiteral("locked"), false},
        {QStringLiteral("lockBeforeSleep"), true},   {QStringLiteral("sleepInhibitorHeld"), true},
        {QStringLiteral("idleLockTimeoutSec"), 300}, {QStringLiteral("idleDpmsTimeoutSec"), 600},
    };
    int statusCalls = 0;
    int quitCalls = 0;
    bool failNextQuit = false;
};

} // namespace

class TestSessionLockCoordinator final : public QObject
{
    Q_OBJECT

private:
    std::optional<QByteArray> m_savedSystemBus;

private Q_SLOTS:
    void initTestCase()
    {
        if (qEnvironmentVariableIsSet("DBUS_SYSTEM_BUS_ADDRESS")) {
            m_savedSystemBus = qgetenv("DBUS_SYSTEM_BUS_ADDRESS");
        }
        qputenv("DBUS_SYSTEM_BUS_ADDRESS", QByteArrayLiteral("unix:path=/nonexistent"));
        PhosphorServiceLock::registerQmlTypes();
        PhosphorServiceSession::registerQmlTypes();
    }

    void cleanupTestCase()
    {
        if (m_savedSystemBus.has_value()) {
            qputenv("DBUS_SYSTEM_BUS_ADDRESS", *m_savedSystemBus);
        } else {
            qunsetenv("DBUS_SYSTEM_BUS_ADDRESS");
        }
    }

    void gracefulLogoutAndPrepareForSleepCoordination()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sockPath = dir.filePath(QStringLiteral("session.sock"));

        PhosphorIpc::IpcRouter router;
        MockSessionIpc sessionIpc;
        QVERIFY(router.registerTarget(QStringLiteral("session"), &sessionIpc));
        QVERIFY(router.start(sockPath));

        PhosphorShellApp::PhosphorLiveController live;
        live.setSocketPathOverride(sockPath);

        QQmlEngine engine;
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        engine.rootContext()->setContextProperty(QStringLiteral("CompositorLive"), &live);

        FakeSessionHost fakeSession;
        FakeLockService fakeLock;
        FakeIdleController fakeIdle;

        QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Lambent/Shell/SessionLockCoordinator.qml")));
        QVERIFY2(!component.isError(), qPrintable(component.errorString()));

        std::unique_ptr<QObject> coord(component.createWithInitialProperties(
            QVariantMap{
                {QStringLiteral("session"), QVariant::fromValue<QObject*>(&fakeSession)},
                {QStringLiteral("lock"), QVariant::fromValue<QObject*>(&fakeLock)},
                {QStringLiteral("idleController"), QVariant::fromValue<QObject*>(&fakeIdle)},
            },
            engine.rootContext()));
        QVERIFY2(coord, qPrintable(component.errorString()));

        // Injecting fakes must not construct real SessionHost or LockService defaults.
        QVERIFY(coord->findChildren<PhosphorServiceSession::SessionHost*>().isEmpty());
        QVERIFY(coord->findChildren<PhosphorServiceLock::LockService*>().isEmpty());

        // 1. Disconnected (non-Phosphor): logout falls back to logind terminateSession().
        fakeSession.triggerLogoutRequested();
        QCOMPARE(fakeSession.terminateCalls, 1);
        QCOMPARE(sessionIpc.quitCalls, 0);

        // 2. Disconnected: PrepareForSleep locks once, avoids double-lock while Locking,
        // and calls allowSleep() once Locked latches.
        fakeSession.triggerAboutToSleep();
        QCOMPARE(fakeLock.lockCalls, 1);
        QCOMPARE(fakeSession.allowSleepCalls, 0);

        // A second aboutToSleep while Locking must not re-invoke lock().
        fakeSession.triggerAboutToSleep();
        QCOMPARE(fakeLock.lockCalls, 1);
        QCOMPARE(fakeSession.allowSleepCalls, 0);

        // Latching Locked releases the sleep delay inhibitor.
        fakeLock.setState(PhosphorServiceLock::LockService::State::Locked);
        QCOMPARE(fakeSession.allowSleepCalls, 1);

        // Already locked releases immediately without calling lock().
        fakeSession.triggerAboutToSleep();
        QCOMPARE(fakeLock.lockCalls, 1);
        QCOMPARE(fakeSession.allowSleepCalls, 2);

        // Async lock refusal (Locking -> Unlocked) must immediately release sleep instead of stalling.
        fakeLock.setState(PhosphorServiceLock::LockService::State::Unlocked);
        fakeSession.triggerAboutToSleep();
        QCOMPARE(fakeLock.lockCalls, 2);
        QCOMPARE(fakeSession.allowSleepCalls, 2);
        fakeLock.setState(PhosphorServiceLock::LockService::State::Unlocked);
        QCOMPARE(fakeSession.allowSleepCalls, 3);

        // PrepareForSleep(true) arriving during Releasing waits for Unlocked, re-locks, and then allows sleep.
        fakeLock.setState(PhosphorServiceLock::LockService::State::Releasing);
        fakeSession.triggerAboutToSleep();
        QCOMPARE(fakeLock.lockCalls, 2);
        QCOMPARE(fakeSession.allowSleepCalls, 3);
        fakeLock.setState(PhosphorServiceLock::LockService::State::Unlocked);
        QCOMPARE(fakeLock.lockCalls, 3);
        QCOMPARE(fakeSession.allowSleepCalls, 3);
        fakeLock.setState(PhosphorServiceLock::LockService::State::Locked);
        QCOMPARE(fakeSession.allowSleepCalls, 4);

        // Unsupported lock protocol releases immediately so suspend never stalls.
        fakeLock.setState(PhosphorServiceLock::LockService::State::Unlocked);
        fakeLock.setSupported(false);
        fakeSession.triggerAboutToSleep();
        QCOMPARE(fakeLock.lockCalls, 3);
        QCOMPARE(fakeSession.allowSleepCalls, 5);
        fakeLock.setSupported(true);

        // 3. Connected to Phosphor with compositorOwnsSleepLock == true:
        //    - logout invokes session.quit IPC instead of logind terminateSession().
        //    - PrepareForSleep releases Lambent's duplicate inhibitor without double-locking.
        live.start();
        QTRY_VERIFY_WITH_TIMEOUT(live.connected(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(live.compositorOwnsSleepLock(), 2000);

        fakeSession.triggerLogoutRequested();
        QTRY_COMPARE_WITH_TIMEOUT(sessionIpc.quitCalls, 1, 2000);
        QCOMPARE(fakeSession.terminateCalls, 1);

        // If session.quit fails asynchronously, fall back to logind terminateSession().
        sessionIpc.failNextQuit = true;
        fakeSession.triggerLogoutRequested();
        QTRY_COMPARE_WITH_TIMEOUT(sessionIpc.quitCalls, 2, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(fakeSession.terminateCalls, 2, 2000);

        // PrepareForSleep defers to Phosphor's sleep lock owner without calling lock.lock().
        fakeSession.triggerAboutToSleep();
        QCOMPARE(fakeLock.lockCalls, 3);
        QCOMPARE(fakeSession.allowSleepCalls, 6);

        // PrepareForSleep(false) on resume refreshes compositor session status and wakes idle-blanked outputs.
        const int prevStatusCalls = sessionIpc.statusCalls;
        fakeSession.triggerPrepareForSleep(false);
        QCOMPARE(fakeIdle.wakeCalls, 1);
        QTRY_VERIFY_WITH_TIMEOUT(sessionIpc.statusCalls > prevStatusCalls, 2000);

        // When Phosphor has lockBeforeSleep=false, Lambent also releases sleep without locking.
        sessionIpc.statusMap.insert(QStringLiteral("lockBeforeSleep"), false);
        sessionIpc.statusMap.insert(QStringLiteral("sleepInhibitorHeld"), false);
        live.refreshNow();
        QTRY_VERIFY_WITH_TIMEOUT(!live.sessionLockBeforeSleep(), 2000);
        fakeSession.triggerAboutToSleep();
        QCOMPARE(fakeLock.lockCalls, 3);
        QCOMPARE(fakeSession.allowSleepCalls, 7);

        coord.reset();
        live.stop();
        router.stop();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        QStringList messages;
        for (const auto& warning : warnings) {
            for (const auto& error : qvariant_cast<QList<QQmlError>>(warning.first())) {
                messages.append(error.toString());
            }
        }
        QVERIFY2(messages.isEmpty(), qPrintable(messages.join(QLatin1Char('\n'))));
    }
};

QTEST_MAIN(TestSessionLockCoordinator)
#include "test_session_lock_coordinator.moc"
