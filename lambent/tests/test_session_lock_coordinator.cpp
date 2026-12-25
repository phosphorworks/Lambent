// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PhosphorLiveController.h"

#include <PhosphorIpc/IpcCallContext.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorServiceLock/LockService.h>
#include <PhosphorServiceLock/QmlRegistration.h>
#include <PhosphorServiceMpris/QmlRegistration.h>
#include <PhosphorServiceSession/QmlRegistration.h>
#include <PhosphorServiceSession/SessionHost.h>
#include <PhosphorServiceUPower/QmlRegistration.h>
#include <PhosphorShell/QmlRegistration.h>

#include <QByteArray>
#include <QCoreApplication>
#include <QEvent>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <QVariantMap>
#include <QWindow>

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

    Q_INVOKABLE void handleResumed()
    {
        ++resumedCalls;
    }

    Q_INVOKABLE void handleSystemResumed()
    {
        ++systemResumedCalls;
    }

    int wakeCalls = 0;
    int resumedCalls = 0;
    int systemResumedCalls = 0;
};

class FakeInhibitPortal final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int monitorCount READ monitorCount NOTIFY monitorCountChanged)
    Q_PROPERTY(bool queryEndActive READ queryEndActive NOTIFY queryEndActiveChanged)

public:
    explicit FakeInhibitPortal(QObject* parent = nullptr)
        : QObject(parent)
    {
    }

    [[nodiscard]] int monitorCount() const noexcept
    {
        return m_monitorCount;
    }

    [[nodiscard]] bool queryEndActive() const noexcept
    {
        return m_queryEndActive;
    }

    void setMonitorCount(int count)
    {
        if (m_monitorCount != count) {
            m_monitorCount = count;
            Q_EMIT monitorCountChanged();
        }
    }

    Q_INVOKABLE void setScreensaverActive(bool active)
    {
        screensaverHistory.append(active);
        screensaverActive = active;
    }

    Q_INVOKABLE bool beginSessionQueryEnd()
    {
        ++queryEndCalls;
        if (failNextQueryEnd) {
            failNextQueryEnd = false;
            return false;
        }
        if (!m_queryEndActive) {
            m_queryEndActive = true;
            Q_EMIT queryEndActiveChanged();
        }
        return true;
    }

    Q_INVOKABLE void markSessionEnding()
    {
        ++endingCalls;
    }

    void completeQueryEnd(bool allResponded)
    {
        if (m_queryEndActive) {
            m_queryEndActive = false;
            Q_EMIT queryEndActiveChanged();
        }
        Q_EMIT queryEndCompleted(allResponded);
    }

    void cancelQueryEnd()
    {
        if (m_queryEndActive) {
            m_queryEndActive = false;
            Q_EMIT queryEndActiveChanged();
        }
        Q_EMIT queryEndCanceled();
    }

    bool screensaverActive = false;
    bool failNextQueryEnd = false;
    QList<bool> screensaverHistory;
    int queryEndCalls = 0;
    int endingCalls = 0;

Q_SIGNALS:
    void monitorCountChanged();
    void queryEndActiveChanged();
    void queryEndCompleted(bool allResponded);
    void queryEndCanceled();

private:
    int m_monitorCount = 0;
    bool m_queryEndActive = false;
};

class FakeHeapTrim final : public QObject
{
    Q_OBJECT
public:
    Q_INVOKABLE void postpone()
    {
    }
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
            || m_state == static_cast<int>(PhosphorServiceLock::LockService::State::Authenticating)
            || m_state == static_cast<int>(PhosphorServiceLock::LockService::State::Releasing);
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

    Q_INVOKABLE void finishUnlock()
    {
        setState(PhosphorServiceLock::LockService::State::Unlocked);
        Q_EMIT unlocked();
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
    void aboutToUnlock();
    void unlocked();
    void authenticationFailed(const QString& reason);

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
    // For the rows of aRelockGetsNewSurfaces().
    QStandardItemModel m_outputs;
    std::unique_ptr<QObject> m_heapTrim;
    std::unique_ptr<QQmlEngine> m_engine;

private Q_SLOTS:
    void initTestCase()
    {
        if (qEnvironmentVariableIsSet("DBUS_SYSTEM_BUS_ADDRESS")) {
            m_savedSystemBus = qgetenv("DBUS_SYSTEM_BUS_ADDRESS");
        }
        qputenv("DBUS_SYSTEM_BUS_ADDRESS", QByteArrayLiteral("unix:path=/nonexistent"));
        PhosphorServiceLock::registerQmlTypes();
        PhosphorServiceSession::registerQmlTypes();
        PhosphorServiceMpris::registerQmlTypes();
        PhosphorServiceUPower::registerQmlTypes();
        PhosphorShell::registerQmlTypes();

        // The roles of PhosphorShell::ScreenModel: the screen, its name and
        // whether it is the primary one.
        auto* output = new QStandardItem;
        output->setData(QVariant::fromValue(QGuiApplication::primaryScreen()), Qt::UserRole + 1);
        output->setData(QStringLiteral("DP-1"), Qt::UserRole + 2);
        output->setData(true, Qt::UserRole + 5);
        m_outputs.appendRow(output);
        m_heapTrim = std::make_unique<FakeHeapTrim>();
        m_engine = std::make_unique<QQmlEngine>();
        m_engine->rootContext()->setContextProperty(QStringLiteral("HeapTrim"), m_heapTrim.get());
        m_engine->rootContext()->setContextProperty(
            QStringLiteral("PhosphorShell"),
            QVariantMap{{QStringLiteral("screens"), QVariant::fromValue<QObject*>(&m_outputs)}});
    }

    void cleanupTestCase()
    {
        m_engine.reset();
        if (m_savedSystemBus.has_value()) {
            qputenv("DBUS_SYSTEM_BUS_ADDRESS", *m_savedSystemBus);
        } else {
            qunsetenv("DBUS_SYSTEM_BUS_ADDRESS");
        }
    }

    // A lock surface belongs to one lock, so the surfaces go before the shell
    // locks again. The new lock then gets new ones.
    void aRelockGetsNewSurfaces_data()
    {
        QTest::addColumn<bool>("sleep");
        QTest::addColumn<bool>("failsafe");
        QTest::newRow("a request in the unlock fade") << false << false;
        QTest::newRow("sleep in the unlock fade") << true << false;
        QTest::newRow("a request after the failsafe released the lock") << false << true;
        QTest::newRow("sleep after the failsafe released the lock") << true << true;
    }
    void aRelockGetsNewSurfaces()
    {
        QFETCH(bool, sleep);
        QFETCH(bool, failsafe);
        using State = PhosphorServiceLock::LockService::State;
        FakeSessionHost session;
        FakeLockService lock;
        QQmlComponent component(m_engine.get(),
                                QUrl(QStringLiteral("qrc:/qt/qml/Lambent/Shell/SessionLockCoordinator.qml")));
        const std::unique_ptr<QObject> coordinator(
            component.createWithInitialProperties({{QStringLiteral("session"), QVariant::fromValue<QObject*>(&session)},
                                                   {QStringLiteral("lock"), QVariant::fromValue<QObject*>(&lock)}}));
        QVERIFY2(coordinator, qPrintable(component.errorString()));
        QQmlComponent screensComponent(m_engine.get(),
                                       QUrl(QStringLiteral("qrc:/qt/qml/Lambent/Shell/SessionLockScreens.qml")));
        std::unique_ptr<QObject> screens(screensComponent.createWithInitialProperties(
            {{QStringLiteral("coordinator"), QVariant::fromValue(coordinator.get())}}));
        QVERIFY2(screens, qPrintable(screensComponent.errorString()));
        const QWindowList windows = QGuiApplication::allWindows();
        QCOMPARE(windows.size(), 1);
        // This process holds no real lock, so the surface refuses each show.
        // The count of the refusals is the count of the shows.
        QSignalSpy shown(windows.constFirst(), SIGNAL(refused()));
        QVERIFY(shown.isValid());

        lock.lock();
        QTRY_COMPARE(shown.count(), 1);
        QTRY_VERIFY(!windows.constFirst()->isVisible());
        lock.setState(State::Locked);

        // The password was right: the fade runs with the lock still held.
        lock.setState(State::Releasing);
        Q_EMIT lock.aboutToUnlock();
        if (failsafe) {
            lock.finishUnlock();
        }
        if (sleep) {
            session.triggerAboutToSleep();
        } else {
            QVERIFY(QMetaObject::invokeMethod(coordinator.get(), "requestLock"));
        }
        QCOMPARE(lock.lockCalls, 1);
        QTRY_COMPARE(lock.lockCalls, 2);
        QCOMPARE(lock.state(), static_cast<int>(State::Locking));
        // The surface went away and shows again for the new lock.
        QTRY_COMPARE(shown.count(), 2);
        QCOMPARE(session.allowSleepCalls, 0);
        lock.setState(State::Locked);
        QCOMPARE(session.allowSleepCalls, sleep ? 1 : 0);

        // The windows of this row go before the next one.
        screens.reset();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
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
        FakeInhibitPortal fakeInhibit;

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
        QCOMPARE(fakeSession.allowSleepCalls, 3);
        QTRY_COMPARE(fakeLock.lockCalls, 3);
        QCOMPARE(fakeSession.allowSleepCalls, 3);
        fakeLock.setState(PhosphorServiceLock::LockService::State::Locked);
        QCOMPARE(fakeSession.allowSleepCalls, 4);

        // Unsupported lock protocol releases immediately so suspend never stalls.
        fakeLock.setState(PhosphorServiceLock::LockService::State::Unlocked);
        fakeLock.setSupported(false);
        fakeSession.triggerAboutToSleep();
        QCOMPARE(fakeLock.lockCalls, 3);
        QCOMPARE(fakeSession.allowSleepCalls, 5);

        // A lock request says whether the compositor can lock. During Releasing it waits for Unlocked.
        const auto requestLock = [&coord] {
            bool accepted = false;
            return QMetaObject::invokeMethod(coord.get(), "requestLock", Q_RETURN_ARG(bool, accepted)) && accepted;
        };
        QVERIFY(!requestLock());
        QCOMPARE(fakeLock.lockCalls, 3);
        fakeLock.setSupported(true);
        fakeLock.setState(PhosphorServiceLock::LockService::State::Releasing);
        QVERIFY(requestLock());
        QCOMPARE(fakeLock.lockCalls, 3);
        // A resume from sleep does not drop the request.
        fakeSession.triggerPrepareForSleep(false);
        QCOMPARE(fakeIdle.systemResumedCalls, 1);
        fakeIdle.systemResumedCalls = 0;
        fakeLock.setState(PhosphorServiceLock::LockService::State::Unlocked);
        QTRY_COMPARE(fakeLock.lockCalls, 4);
        fakeLock.setState(PhosphorServiceLock::LockService::State::Unlocked);
        QVERIFY(requestLock());
        QCOMPARE(fakeLock.lockCalls, 5);
        fakeLock.setState(PhosphorServiceLock::LockService::State::Unlocked);
        fakeLock.lockCalls = 3;
        QCOMPARE(fakeSession.allowSleepCalls, 5);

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

        // PrepareForSleep(false) on resume refreshes compositor session status and dispatches once
        // to handleSystemResumed() without redundantly calling wakeOutputsFromIdle() or handleResumed().
        const int prevStatusCalls = sessionIpc.statusCalls;
        fakeSession.triggerPrepareForSleep(false);
        QCOMPARE(fakeIdle.systemResumedCalls, 1);
        QCOMPARE(fakeIdle.wakeCalls, 0);
        QCOMPARE(fakeIdle.resumedCalls, 0);
        QTRY_VERIFY_WITH_TIMEOUT(sessionIpc.statusCalls > prevStatusCalls, 2000);

        // When Phosphor has lockBeforeSleep=false, Lambent also releases sleep without locking.
        sessionIpc.statusMap.insert(QStringLiteral("lockBeforeSleep"), false);
        sessionIpc.statusMap.insert(QStringLiteral("sleepInhibitorHeld"), false);
        live.refreshNow();
        QTRY_VERIFY_WITH_TIMEOUT(!live.sessionLockBeforeSleep(), 2000);
        fakeSession.triggerAboutToSleep();
        QCOMPARE(fakeLock.lockCalls, 3);
        QCOMPARE(fakeSession.allowSleepCalls, 7);

        // 4. InhibitPortal coordination: lock state drives screensaverActive,
        //    and logout runs QueryEnd -> queryEndCompleted -> Ending -> session.quit.
        //    Attaching while already locked must sync screensaverActive immediately.
        fakeLock.setState(PhosphorServiceLock::LockService::State::Locked);
        coord->setProperty("inhibitPortal", QVariant::fromValue<QObject*>(&fakeInhibit));
        QCOMPARE(fakeInhibit.screensaverActive, true);
        QCOMPARE(fakeInhibit.screensaverHistory, QList<bool>{true});

        fakeLock.setState(PhosphorServiceLock::LockService::State::Unlocked);
        QCOMPARE(fakeInhibit.screensaverActive, false);
        QCOMPARE(fakeInhibit.screensaverHistory, (QList<bool>{true, false}));

        // With monitorCount == 0, logout skips QueryEnd and proceeds directly to Ending + session.quit.
        const int quitsBeforeDirect = sessionIpc.quitCalls;
        fakeSession.triggerLogoutRequested();
        QCOMPARE(fakeInhibit.queryEndCalls, 0);
        QCOMPARE(fakeInhibit.endingCalls, 1);
        QTRY_COMPARE_WITH_TIMEOUT(sessionIpc.quitCalls, quitsBeforeDirect + 1, 2000);

        // Unsolicited queryEndCompleted when not awaiting logout must be ignored.
        fakeInhibit.completeQueryEnd(true);
        QCOMPARE(fakeInhibit.endingCalls, 1);
        QCOMPARE(sessionIpc.quitCalls, quitsBeforeDirect + 1);

        // With monitors active, logout runs QueryEnd -> queryEndCompleted(true) -> Ending -> session.quit.
        fakeInhibit.setMonitorCount(1);
        const int quitsBeforeQueryEnd = sessionIpc.quitCalls;
        fakeSession.triggerLogoutRequested();
        QCOMPARE(fakeInhibit.queryEndCalls, 1);
        QCOMPARE(fakeInhibit.endingCalls, 1);
        QCOMPARE(sessionIpc.quitCalls, quitsBeforeQueryEnd);

        // Duplicate logout request while QueryEnd is active must be ignored.
        fakeSession.triggerLogoutRequested();
        QCOMPARE(fakeInhibit.queryEndCalls, 1);

        fakeInhibit.completeQueryEnd(true);
        QCOMPARE(fakeInhibit.endingCalls, 2);
        QTRY_COMPARE_WITH_TIMEOUT(sessionIpc.quitCalls, quitsBeforeQueryEnd + 1, 2000);

        // Timeout completion (allResponded=false) also proceeds to Ending + session.quit.
        const int quitsBeforeTimeout = sessionIpc.quitCalls;
        fakeSession.triggerLogoutRequested();
        QCOMPARE(fakeInhibit.queryEndCalls, 2);
        fakeInhibit.completeQueryEnd(false);
        QCOMPARE(fakeInhibit.endingCalls, 3);
        QTRY_COMPARE_WITH_TIMEOUT(sessionIpc.quitCalls, quitsBeforeTimeout + 1, 2000);

        // Canceling QueryEnd clears awaiting state so the next logout works cleanly.
        const int quitsBeforeCancel = sessionIpc.quitCalls;
        fakeSession.triggerLogoutRequested();
        QCOMPARE(fakeInhibit.queryEndCalls, 3);
        fakeInhibit.cancelQueryEnd();
        QCOMPARE(fakeInhibit.endingCalls, 3);
        QCOMPARE(sessionIpc.quitCalls, quitsBeforeCancel);

        fakeSession.triggerLogoutRequested();
        QCOMPARE(fakeInhibit.queryEndCalls, 4);
        fakeInhibit.completeQueryEnd(true);
        QCOMPARE(fakeInhibit.endingCalls, 4);
        QTRY_COMPARE_WITH_TIMEOUT(sessionIpc.quitCalls, quitsBeforeCancel + 1, 2000);

        // Detaching inhibitPortal while QueryEnd is in flight clears awaiting state so next logout works.
        const int quitsBeforeDetach = sessionIpc.quitCalls;
        fakeSession.triggerLogoutRequested();
        QCOMPARE(fakeInhibit.queryEndCalls, 5);
        coord->setProperty("inhibitPortal", QVariant::fromValue<QObject*>(nullptr));
        fakeSession.triggerLogoutRequested();
        QTRY_COMPARE_WITH_TIMEOUT(sessionIpc.quitCalls, quitsBeforeDetach + 1, 2000);

        // Failed beginSessionQueryEnd() falls through to Ending + session.quit instead of wedging.
        coord->setProperty("inhibitPortal", QVariant::fromValue<QObject*>(&fakeInhibit));
        fakeInhibit.failNextQueryEnd = true;
        const int quitsBeforeFail = sessionIpc.quitCalls;
        fakeSession.triggerLogoutRequested();
        QCOMPARE(fakeInhibit.queryEndCalls, 6);
        QCOMPARE(fakeInhibit.endingCalls, 5);
        QTRY_COMPARE_WITH_TIMEOUT(sessionIpc.quitCalls, quitsBeforeFail + 1, 2000);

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
