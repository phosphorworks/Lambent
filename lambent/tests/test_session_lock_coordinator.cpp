// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "FakeTrack.h"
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

#include <algorithm>
#include <functional>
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
        if (onTerminate) {
            onTerminate();
        }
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
    std::function<void()> onTerminate;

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

    Q_INVOKABLE QStringList logoutBlockers() const
    {
        return blockers;
    }

    Q_INVOKABLE void cancelSessionQueryEnd()
    {
        ++cancelCalls;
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

    QStringList blockers;
    int cancelCalls = 0;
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

// A compositor that reports who locks before sleep.
class FakeCompositorLive final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool connected MEMBER m_yes CONSTANT)
    Q_PROPERTY(bool sessionStatusKnown MEMBER m_yes CONSTANT)
    Q_PROPERTY(bool sessionLockBeforeSleep MEMBER m_locksBeforeSleep CONSTANT)
    Q_PROPERTY(bool compositorOwnsSleepLock MEMBER m_locksBeforeSleep CONSTANT)
    Q_PROPERTY(bool sessionLocked MEMBER m_sessionLocked NOTIFY sessionLockedChanged)

public:
    explicit FakeCompositorLive(bool locksBeforeSleep)
        : m_locksBeforeSleep(locksBeforeSleep)
    {
    }

    void setSessionLocked(bool locked)
    {
        if (m_sessionLocked != locked) {
            m_sessionLocked = locked;
            Q_EMIT sessionLockedChanged();
        }
    }

Q_SIGNALS:
    void logoutFailed();
    void sessionLockedChanged();

private:
    bool m_yes = true;
    bool m_sessionLocked = false;
    bool m_locksBeforeSleep;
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
    // For the tests that share one engine.
    QStandardItemModel m_outputs;
    std::unique_ptr<QObject> m_heapTrim;
    std::unique_ptr<QQmlEngine> m_engine;
    std::unique_ptr<QObject> m_player;

    std::unique_ptr<QObject> createCoordinator(FakeSessionHost& session, FakeLockService& lock,
                                               QObject* compositor = nullptr)
    {
        QQmlComponent component(m_engine.get(),
                                QUrl(QStringLiteral("qrc:/qt/qml/Lambent/Shell/SessionLockCoordinator.qml")));
        std::unique_ptr<QObject> coordinator(component.createWithInitialProperties(
            {{QStringLiteral("session"), QVariant::fromValue<QObject*>(&session)},
             {QStringLiteral("lock"), QVariant::fromValue<QObject*>(&lock)},
             {QStringLiteral("compositorLive"), QVariant::fromValue(compositor)}}));
        if (!coordinator) {
            qWarning().noquote() << component.errorString();
        }
        return coordinator;
    }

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

        // As in ScreenModel, the screen stays an object of the application. Without
        // this, an engine that reads it from the model also deletes it.
        QQmlEngine::setObjectOwnership(QGuiApplication::primaryScreen(), QQmlEngine::CppOwnership);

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
        m_player = makeFakeTrack(*m_engine);
        QVERIFY(m_player);
        m_engine->rootContext()->setContextProperty(
            QStringLiteral("MprisRegistry"),
            QVariantMap{{QStringLiteral("currentPlayer"), QVariant::fromValue(m_player.get())}});
        m_engine->rootContext()->setContextProperty(
            QStringLiteral("PhosphorShell"),
            QVariantMap{{QStringLiteral("screens"), QVariant::fromValue<QObject*>(&m_outputs)}});

        // The player is on the lock screen only when the user turns it on.
        QQmlComponent setting(m_engine.get());
        setting.setData(R"(
            import QtQml
            import Phosphor.Theme
            QtObject { property bool done: AppearanceStore.setValue("lockMedia", true) }
        )",
                        QUrl(QStringLiteral("qrc:/lock-media.qml")));
        const std::unique_ptr<QObject> set(setting.create());
        QVERIFY2(set, qPrintable(setting.errorString()));
        QVERIFY(set->property("done").toBool());
    }

    void cleanupTestCase()
    {
        m_player.reset();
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
        const std::unique_ptr<QObject> coordinator = createCoordinator(session, lock);
        QVERIFY(coordinator);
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

        // The lock screen shows the player that the media panel shows, and only
        // while it is there.
        const auto screensOfWindow = windows.constFirst()->findChildren<QObject*>();
        const auto lockScreen = std::ranges::find_if(screensOfWindow, [](const QObject* object) {
            return object->property("showMedia").isValid() && object->property("controller").isValid();
        });
        QVERIFY(lockScreen != screensOfWindow.cend());
        QCOMPARE((*lockScreen)->property("player").value<QObject*>(), nullptr);

        lock.lock();
        QTRY_COMPARE((*lockScreen)->property("player").value<QObject*>(), m_player.get());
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

    // The check of a password can end the lock, so a request or sleep that
    // arrives during the check stays pending until the check settles.
    void aRequestDuringAuthenticationIsKept_data()
    {
        QTest::addColumn<bool>("sleep");
        QTest::addColumn<bool>("passwordIsRight");
        QTest::newRow("a request, then the right password") << false << true;
        QTest::newRow("a request, then a wrong password") << false << false;
        QTest::newRow("sleep, then the right password") << true << true;
        QTest::newRow("sleep, then a wrong password") << true << false;
    }
    void aRequestDuringAuthenticationIsKept()
    {
        QFETCH(bool, sleep);
        QFETCH(bool, passwordIsRight);
        using State = PhosphorServiceLock::LockService::State;
        FakeSessionHost session;
        FakeLockService lock;
        const std::unique_ptr<QObject> coordinator = createCoordinator(session, lock);
        QVERIFY(coordinator);
        // A reload of the shell waits while this is true.
        const auto lockInUse = [&coordinator] {
            return coordinator->property("lockInUse").toBool();
        };
        QVERIFY(!lockInUse());
        lock.setState(State::Locked);
        coordinator->setProperty("surfacesShown", true);

        lock.setState(State::Authenticating);
        if (sleep) {
            session.triggerAboutToSleep();
        } else {
            QVERIFY(QMetaObject::invokeMethod(coordinator.get(), "requestLock"));
        }
        QCoreApplication::processEvents();
        QCOMPARE(session.allowSleepCalls, 0);

        const int allowed = sleep ? 1 : 0;
        if (!passwordIsRight) {
            lock.setState(State::Locked);
            QTRY_COMPARE(session.allowSleepCalls, allowed);
            QCoreApplication::processEvents();
            QCOMPARE(lock.state(), static_cast<int>(State::Locked));

            // The request ended with the check: the next unlock stays unlocked.
            lock.setState(State::Authenticating);
            lock.setState(State::Releasing);
            lock.finishUnlock();
            QVERIFY(lockInUse());
            coordinator->setProperty("surfacesShown", false);
            QCoreApplication::processEvents();
            QCOMPARE(lock.state(), static_cast<int>(State::Unlocked));
            QVERIFY(!lockInUse());
            QCOMPARE(session.allowSleepCalls, allowed);
            return;
        }
        lock.setState(State::Releasing);
        QCoreApplication::processEvents();
        lock.finishUnlock();
        QCoreApplication::processEvents();
        QCOMPARE(lock.state(), static_cast<int>(State::Unlocked));
        QVERIFY(lockInUse());
        QCOMPARE(session.allowSleepCalls, 0);
        // The surfaces are gone, and the request still waits.
        coordinator->setProperty("surfacesShown", false);
        QVERIFY(lockInUse());
        QTRY_COMPARE(lock.state(), static_cast<int>(State::Locking));
        QVERIFY(lockInUse());
        QCOMPARE(session.allowSleepCalls, 0);
        lock.setState(State::Locked);
        QCOMPARE(session.allowSleepCalls, allowed);
    }

    // The compositor does not lock before sleep, but the user asked for a lock.
    void sleepWaitsForALockThatTheUserAskedFor_data()
    {
        QTest::addColumn<bool>("unlockUnderWay");
        QTest::newRow("the lock is on its way") << false;
        QTest::newRow("the request waits for the end of an unlock") << true;
    }
    void sleepWaitsForALockThatTheUserAskedFor()
    {
        QFETCH(bool, unlockUnderWay);
        using State = PhosphorServiceLock::LockService::State;
        FakeSessionHost session;
        FakeLockService lock;
        FakeCompositorLive compositor(false);
        const std::unique_ptr<QObject> coordinator = createCoordinator(session, lock, &compositor);
        QVERIFY(coordinator);

        // Without a request, sleep goes on and does not lock.
        session.triggerAboutToSleep();
        QCOMPARE(session.allowSleepCalls, 1);
        QCOMPARE(lock.lockCalls, 0);

        if (unlockUnderWay) {
            lock.setState(State::Releasing);
        }
        QVERIFY(QMetaObject::invokeMethod(coordinator.get(), "requestLock"));
        session.triggerAboutToSleep();
        QCOMPARE(session.allowSleepCalls, 1);
        if (unlockUnderWay) {
            lock.finishUnlock();
        }
        QTRY_COMPARE(lock.state(), static_cast<int>(State::Locking));
        QCOMPARE(session.allowSleepCalls, 1);
        lock.setState(State::Locked);
        QCOMPARE(session.allowSleepCalls, 2);
    }

    // A compositor that locks before sleep releases sleep at once while it sees
    // a locked session. The coordinator holds sleep until its lock is there.
    void sleepWithACompositorThatLocks_data()
    {
        using State = PhosphorServiceLock::LockService::State;
        QTest::addColumn<State>("state");
        QTest::addColumn<bool>("request");
        QTest::addColumn<bool>("passwordIsRight");
        QTest::newRow("the check of the right password") << State::Authenticating << false << true;
        QTest::newRow("the check of a wrong password") << State::Authenticating << false << false;
        QTest::newRow("the unlock fade") << State::Releasing << false << true;
        QTest::newRow("a request in the unlock fade") << State::Releasing << true << true;
    }
    void sleepWithACompositorThatLocks()
    {
        using State = PhosphorServiceLock::LockService::State;
        QFETCH(State, state);
        QFETCH(bool, request);
        QFETCH(bool, passwordIsRight);
        FakeSessionHost session;
        FakeLockService lock;
        FakeCompositorLive compositor(true);
        const std::unique_ptr<QObject> coordinator = createCoordinator(session, lock, &compositor);
        QVERIFY(coordinator);

        // The compositor locks an unlocked session itself.
        session.triggerAboutToSleep();
        QCOMPARE(session.allowSleepCalls, 1);
        QCoreApplication::processEvents();
        QCOMPARE(lock.lockCalls, 0);

        coordinator->setProperty("surfacesShown", true);
        lock.setState(state);
        if (request) {
            QVERIFY(QMetaObject::invokeMethod(coordinator.get(), "requestLock"));
        }
        session.triggerAboutToSleep();
        QCoreApplication::processEvents();
        QCOMPARE(session.allowSleepCalls, 1);
        if (!passwordIsRight) {
            lock.setState(State::Locked);
            QTRY_COMPARE(session.allowSleepCalls, 2);
            QCOMPARE(lock.state(), static_cast<int>(State::Locked));
            return;
        }
        lock.setState(State::Releasing);
        lock.finishUnlock();
        QCoreApplication::processEvents();
        QCOMPARE(lock.state(), static_cast<int>(State::Unlocked));
        coordinator->setProperty("surfacesShown", false);
        QTRY_COMPARE(lock.state(), static_cast<int>(State::Locking));
        QCOMPARE(session.allowSleepCalls, 1);
        lock.setState(State::Locked);
        QCOMPARE(session.allowSleepCalls, 2);
    }

    // The compositor counts the session as locked from the request on, before
    // the lock is on screen.
    void sleepWaitsForALockOnItsWay()
    {
        using State = PhosphorServiceLock::LockService::State;
        FakeSessionHost session;
        FakeLockService lock;
        FakeCompositorLive compositor(true);
        const std::unique_ptr<QObject> coordinator = createCoordinator(session, lock, &compositor);
        QVERIFY(coordinator);
        QVERIFY(QMetaObject::invokeMethod(coordinator.get(), "requestLock"));
        session.triggerAboutToSleep();
        QCOMPARE(session.allowSleepCalls, 0);
        lock.setState(State::Locked);
        QCOMPARE(session.allowSleepCalls, 1);

        // Already locked: nothing to wait for.
        session.triggerAboutToSleep();
        QCOMPARE(session.allowSleepCalls, 2);
        QCOMPARE(lock.lockCalls, 1);
    }

    // The unlock ended here, but the compositor did not see that when it got
    // the news of the sleep, so it did not lock.
    void sleepRightAfterAnUnlockLocksAgain_data()
    {
        QTest::addColumn<bool>("refused");
        QTest::newRow("the compositor grants the lock") << false;
        QTest::newRow("another program has the lock") << true;
    }
    void sleepRightAfterAnUnlockLocksAgain()
    {
        QFETCH(bool, refused);
        using State = PhosphorServiceLock::LockService::State;
        FakeSessionHost session;
        FakeLockService lock;
        FakeCompositorLive compositor(true);
        compositor.setSessionLocked(true);
        const std::unique_ptr<QObject> coordinator = createCoordinator(session, lock, &compositor);
        QVERIFY(coordinator);
        session.triggerAboutToSleep();
        QTRY_COMPARE(lock.state(), static_cast<int>(State::Locking));
        QCOMPARE(session.allowSleepCalls, 0);
        lock.setState(refused ? State::Unlocked : State::Locked);
        QCOMPARE(session.allowSleepCalls, 1);
        QCoreApplication::processEvents();
        QCOMPARE(lock.lockCalls, 1);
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

        QSignalSpy firstAnswer(coord.get(), SIGNAL(logoutAnswered(bool, QString)));
        // The shell can be gone right after the request, so the answer comes first.
        qsizetype answersBeforeTheEnd = 0;
        fakeSession.onTerminate = [&firstAnswer, &answersBeforeTheEnd] {
            answersBeforeTheEnd = firstAnswer.size();
        };
        // 1. Disconnected (non-Phosphor): logout falls back to logind terminateSession().
        fakeSession.triggerLogoutRequested();
        QCOMPARE(fakeSession.terminateCalls, 1);
        QCOMPARE(answersBeforeTheEnd, 1);
        fakeSession.onTerminate = {};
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

        // A command: an app stops it with an inhibitor of the logout. The power menu does not stop for it.
        QSignalSpy answered(coord.get(), SIGNAL(logoutAnswered(bool, QString)));
        const auto requestLogout = [&coord] {
            return QMetaObject::invokeMethod(coord.get(), "requestLogout");
        };
        const int quitsBeforeCommand = sessionIpc.quitCalls;
        fakeInhibit.blockers = {QStringLiteral("org.example.Editor")};
        QVERIFY(requestLogout());
        QCOMPARE(answered.size(), 0);
        fakeInhibit.completeQueryEnd(true);
        QCOMPARE(answered.size(), 1);
        QCOMPARE(answered.takeFirst(), (QVariantList{false, QStringLiteral("org.example.Editor")}));
        QCOMPARE(fakeInhibit.cancelCalls, 1);
        QCOMPARE(fakeInhibit.endingCalls, 5);
        // The menu and a command together: no app stops it, in both orders.
        QVERIFY(requestLogout());
        QVERIFY(coord->property("lockInUse").toBool());
        fakeSession.triggerLogoutRequested();
        fakeInhibit.completeQueryEnd(true);
        QCOMPARE(fakeInhibit.endingCalls, 6);
        QTRY_COMPARE_WITH_TIMEOUT(answered.size(), 1, 2000);
        QCOMPARE(answered.takeFirst(), (QVariantList{true, QString()}));
        fakeSession.triggerLogoutRequested();
        QVERIFY(requestLogout());
        fakeInhibit.completeQueryEnd(true);
        QCOMPARE(fakeInhibit.endingCalls, 7);
        QTRY_COMPARE_WITH_TIMEOUT(sessionIpc.quitCalls, quitsBeforeCommand + 2, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(answered.size(), 1, 2000);
        QCOMPARE(answered.takeFirst(), (QVariantList{true, QString()}));
        // The portal leaves out an app that does not answer in time.
        fakeInhibit.blockers.clear();
        QVERIFY(requestLogout());
        fakeInhibit.completeQueryEnd(false);
        QTRY_COMPARE_WITH_TIMEOUT(answered.size(), 1, 2000);
        QCOMPARE(answered.takeFirst(), (QVariantList{true, QString()}));
        QVERIFY(requestLogout());
        fakeInhibit.cancelQueryEnd();
        QCOMPARE(answered.size(), 1);
        QCOMPARE(answered.takeFirst(), (QVariantList{false, QString()}));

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
