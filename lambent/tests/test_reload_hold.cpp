// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A reload destroys the lock screen, so it waits while the session is locked.
// The real ShellEngine runs here on phosphor-layer's mock transport.

#include "ipc/ShellScene.h"

#include <PhosphorLayer/SurfaceFactory.h>
#include <PhosphorPaths/SuiteDirectories.h>
#include <PhosphorShell/ShellEngine.h>

#include "mocks/mockscreenprovider.h"
#include "mocks/mocktransport.h"

#include <QFile>
#include <QLoggingCategory>
#include <QQmlContext>
#include <QQmlEngine>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using PhosphorShell::ShellEngine;
using PhosphorShellApp::ShellScene;

namespace {

// The part of shell.qml that tells the lock state.
constexpr auto kShell = R"(
import QtQuick

Item {
    QtObject {
        id: ipcScene
        property bool locked: SessionLock.locked
        onLockedChanged: ShellScene.setLockInUse(ipcScene, locked)
        Component.onCompleted: {
            ShellScene.attach(ipcScene);
            ShellScene.setLockInUse(ipcScene, locked);
        }
        Component.onDestruction: ShellScene.detach(ipcScene)
    }
}
)";

// The delay of a reload is 100 ms.
constexpr int kLongerThanTheDelayMs = 400;

} // namespace

// The lock of the session. It outlives each scene, as the lock of a process does.
class FakeLock : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool locked MEMBER m_locked NOTIFY lockedChanged)

public:
    void setLocked(bool locked)
    {
        if (m_locked != locked) {
            m_locked = locked;
            Q_EMIT lockedChanged();
        }
    }

Q_SIGNALS:
    void lockedChanged();

private:
    bool m_locked = false;
};

class TestReloadHold : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        PhosphorPaths::setAppDirectoryName(QStringLiteral("lambent"));
    }

    void init()
    {
        // The scene of this test has none of the functions of the shell.
        QLoggingCategory::setFilterRules(QStringLiteral("lambent.ipc.critical=false"));
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
        m_lock.setLocked(false);
        m_scene = std::make_unique<ShellScene>([] {
            return false;
        });
        m_factory =
            std::make_unique<PhosphorLayer::SurfaceFactory>(PhosphorLayer::Testing::makeDeps(&m_transport, &m_screens));
        ShellEngine::Deps deps;
        deps.surfaceFactory = m_factory.get();
        deps.screenProvider = &m_screens;
        deps.shellName = QStringLiteral("test");
        m_engine = std::make_unique<ShellEngine>(deps);
        m_engine->addEngineHook([this](QQmlEngine* qmlEngine) {
            qmlEngine->rootContext()->setContextProperty(QStringLiteral("ShellScene"), m_scene.get());
            qmlEngine->rootContext()->setContextProperty(QStringLiteral("SessionLock"), &m_lock);
        });
        PhosphorShellApp::holdReloadsWhileLocked(*m_engine, *m_scene);
        QFile file(m_dir->filePath(QStringLiteral("shell.qml")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(kShell) > 0);
        file.close();
        QVERIFY(m_engine->load(QUrl::fromLocalFile(m_dir->filePath(QStringLiteral("shell.qml")))));
    }

    void cleanup()
    {
        m_engine.reset();
        m_factory.reset();
        m_scene.reset();
        m_dir.reset();
    }

    // As after a change of the bar edge and a lock at once.
    void aReloadWaitsForTheUnlock()
    {
        QSignalSpy reloaded(m_engine.get(), &ShellEngine::reloaded);
        m_engine->requestReload();
        m_lock.setLocked(true);
        QTest::qWait(kLongerThanTheDelayMs);
        QCOMPARE(reloaded.count(), 0);

        m_lock.setLocked(false);
        QTRY_COMPARE(reloaded.count(), 1);
        QTest::qWait(kLongerThanTheDelayMs);
        QCOMPARE(reloaded.count(), 1);

        // The new scene is not locked, so the next reload does not wait.
        m_engine->requestReload();
        QTRY_COMPARE(reloaded.count(), 2);
    }

    // A message that shows before a reload would go with its surface.
    void workWaitsForTheReloadThatIsDue()
    {
        QSignalSpy reloaded(m_engine.get(), &ShellEngine::reloaded);
        QList<int> reloads;
        const auto work = [&reloaded, &reloads] {
            reloads.append(int(reloaded.count()));
        };
        PhosphorShellApp::runAfterReload(*m_engine, work);
        QCOMPARE(reloads, QList<int>{0});
        // The end of a lock lets the reload and the message go together.
        m_lock.setLocked(true);
        m_engine->requestReload();
        QTest::qWait(kLongerThanTheDelayMs);
        QVERIFY(m_engine->isReloadPending());
        m_lock.setLocked(false);
        PhosphorShellApp::runAfterReload(*m_engine, work);
        QCOMPARE(reloads.size(), 1);
        QTRY_COMPARE(reloads, (QList<int>{0, 1}));
        QVERIFY(!m_engine->isReloadPending());
        m_engine->requestReload();
        QTRY_COMPARE(reloaded.count(), 2);
        QCOMPARE(reloads.size(), 2);
    }

    // A new scene can start with a lock that the process still holds.
    void aSceneThatStartsLockedHoldsTheNextReload()
    {
        QSignalSpy reloaded(m_engine.get(), &ShellEngine::reloaded);
        m_engine->requestReload();
        // The lock starts while no scene can tell it.
        QObject::connect(
            m_engine.get(), &ShellEngine::aboutToReload, m_engine.get(),
            [this] {
                m_scene->attach(nullptr);
                m_lock.setLocked(true);
            },
            Qt::SingleShotConnection);
        QTRY_COMPARE(reloaded.count(), 1);
        QVERIFY(m_scene->lockInUse());
        m_engine->requestReload();
        QTest::qWait(kLongerThanTheDelayMs);
        QCOMPARE(reloaded.count(), 1);

        m_lock.setLocked(false);
        QTRY_COMPARE(reloaded.count(), 2);
        QVERIFY(!m_scene->lockInUse());
    }

    void onlyAChangeOfTheAttachedSceneCounts()
    {
        QObject attached;
        QObject other;
        m_scene->attach(&attached);
        QSignalSpy changed(m_scene.get(), &ShellScene::lockInUseChanged);
        m_scene->setLockInUse(&other, true);
        m_scene->setLockInUse(nullptr, true);
        QVERIFY(!m_scene->lockInUse());
        QCOMPARE(changed.count(), 0);
        m_scene->setLockInUse(&attached, true);
        m_scene->setLockInUse(&attached, true);
        QVERIFY(m_scene->lockInUse());
        QCOMPARE(changed.count(), 1);
    }

private:
    std::unique_ptr<QTemporaryDir> m_dir;
    FakeLock m_lock;
    PhosphorLayer::Testing::MockTransport m_transport;
    PhosphorLayer::Testing::MockScreenProvider m_screens;
    std::unique_ptr<ShellScene> m_scene;
    std::unique_ptr<PhosphorLayer::SurfaceFactory> m_factory;
    std::unique_ptr<ShellEngine> m_engine;
};

QTEST_MAIN(TestReloadHold)

#include "test_reload_hold.moc"
