// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PhosphorLiveController.h"

#include <PhosphorIpc/IpcCallContext.h>
#include <PhosphorIpc/IpcRouter.h>

#include <QJsonArray>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QVariantList>
#include <QVariantMap>

namespace {

class MockWorkspacesTarget final : public QObject, protected PhosphorIpc::IpcCallContext
{
    Q_OBJECT

public:
    explicit MockWorkspacesTarget(PhosphorIpc::IpcRouter* router, QObject* parent = nullptr)
        : QObject(parent)
        , m_router(router)
    {
    }

    Q_INVOKABLE QVariantMap liveSnapshot()
    {
        ++snapshotCalls;
        if (failNextSnapshot) {
            failNextSnapshot = false;
            sendErrorReply(QStringLiteral("Temporary snapshot failure"));
            return {};
        }
        return snapshot;
    }

    Q_INVOKABLE bool cycleLayoutMode(const QString& workspace = {})
    {
        cycledWorkspaces.append(workspace);
        return true;
    }

    Q_INVOKABLE bool toggleActiveTag(const QString& tag)
    {
        toggledTags.append(tag);
        return true;
    }

    Q_INVOKABLE bool clearActiveTags()
    {
        ++clearedTagCalls;
        return true;
    }

    Q_INVOKABLE bool activate(const QString& workspace)
    {
        activatedWorkspaces.append(workspace);
        return true;
    }

    void broadcastWorkspacesUpdated(const QVariantList& workspaces)
    {
        if (m_router) {
            m_router->broadcastEvent(QStringLiteral("workspaces"), QStringLiteral("workspacesUpdated"),
                                     QJsonArray{QJsonArray::fromVariantList(workspaces)});
        }
    }

Q_SIGNALS:
    void workspaceChanged(const QVariantMap& workspace);
    void workspacesUpdated(const QVariantList& workspaces);

public:
    PhosphorIpc::IpcRouter* m_router = nullptr;
    QVariantMap snapshot;
    int snapshotCalls = 0;
    bool failNextSnapshot = false;
    QStringList cycledWorkspaces;
    QStringList toggledTags;
    int clearedTagCalls = 0;
    QStringList activatedWorkspaces;
};

class MockWindowsTarget final : public QObject
{
    Q_OBJECT

public:
    explicit MockWindowsTarget(PhosphorIpc::IpcRouter* router, QObject* parent = nullptr)
        : QObject(parent)
        , m_router(router)
    {
    }

    Q_INVOKABLE bool toggleScratchpad(const QString& name)
    {
        toggledScratchpads.append(name);
        return true;
    }

    Q_INVOKABLE bool togglePortal(const QString& windowId)
    {
        toggledPortals.append(windowId);
        return true;
    }

    Q_INVOKABLE bool focus(const QString& windowId)
    {
        focusedWindows.append(windowId);
        return true;
    }

    void broadcastPortalsChanged(const QVariantList& portals)
    {
        if (m_router) {
            m_router->broadcastEvent(QStringLiteral("windows"), QStringLiteral("portalsChanged"),
                                     QJsonArray{QJsonArray::fromVariantList(portals)});
        }
    }

    void broadcastTabGroupsChanged(const QVariantList& groups)
    {
        if (m_router) {
            m_router->broadcastEvent(QStringLiteral("windows"), QStringLiteral("tabGroupsChanged"),
                                     QJsonArray{QJsonArray::fromVariantList(groups)});
        }
    }

    void broadcastScratchpadsChanged(const QVariantList& pads)
    {
        if (m_router) {
            m_router->broadcastEvent(QStringLiteral("windows"), QStringLiteral("scratchpadsChanged"),
                                     QJsonArray{QJsonArray::fromVariantList(pads)});
        }
    }

Q_SIGNALS:
    void windowOpened(const QVariantMap& window);
    void windowClosed(const QString& windowId);
    void windowFocused(const QString& windowId);
    void windowGeometryChanged(const QVariantMap& window);
    void windowMetadataChanged(const QVariantMap& window);
    void windowStateChanged(const QVariantMap& window);
    void tabGroupsChanged(const QVariantList& groups);
    void portalsChanged(const QVariantList& portals);
    void scratchpadsChanged(const QVariantList& scratchpads);

public:
    PhosphorIpc::IpcRouter* m_router = nullptr;
    QStringList toggledScratchpads;
    QStringList toggledPortals;
    QStringList focusedWindows;
};

} // namespace

class TestPhosphorLiveController final : public QObject
{
    Q_OBJECT

private:
    bool m_hadEnv = false;
    QByteArray m_savedEnv;

private Q_SLOTS:
    void initTestCase()
    {
        m_hadEnv = qEnvironmentVariableIsSet("PHOSPHOR_SOCKET");
        m_savedEnv = qgetenv("PHOSPHOR_SOCKET");
        qunsetenv("PHOSPHOR_SOCKET");
    }

    void cleanupTestCase()
    {
        if (m_hadEnv) {
            qputenv("PHOSPHOR_SOCKET", m_savedEnv);
        } else {
            qunsetenv("PHOSPHOR_SOCKET");
        }
    }

    void inertWithoutAbsoluteSocketAndReadsEnv()
    {
        qunsetenv("PHOSPHOR_SOCKET");
        PhosphorShellApp::PhosphorLiveController ctrl;
        QVERIFY(!ctrl.available());
        QVERIFY(!ctrl.connected());
        QCOMPARE(ctrl.activeWorkspace(), 0);
        QVERIFY(ctrl.workspaces().isEmpty());

        // Disconnected action calls are clean no-ops.
        ctrl.refreshNow();
        ctrl.cycleLayoutMode();
        ctrl.toggleActiveTag(QStringLiteral("code"));
        ctrl.clearActiveTags();
        ctrl.activateWorkspace(QStringLiteral("1"));
        ctrl.toggleScratchpad(QStringLiteral("term"));
        ctrl.togglePortal(QStringLiteral("win-1"));
        ctrl.focusWindow(QStringLiteral("win-1"));

        // Relative env path is rejected.
        qputenv("PHOSPHOR_SOCKET", "relative/phosphor.sock");
        ctrl.start();
        QVERIFY(!ctrl.available());
        QVERIFY(!ctrl.connected());
        ctrl.stop();

        // Whitespace-padded absolute env path is accepted without setSocketPathOverride.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sockPath = dir.filePath(QStringLiteral("env.sock"));
        PhosphorIpc::IpcRouter router;
        MockWorkspacesTarget wsTarget(&router);
        wsTarget.snapshot = QVariantMap{{QStringLiteral("activeWorkspace"), 1}};
        QVERIFY(router.registerTarget(QStringLiteral("workspaces"), &wsTarget));
        QVERIFY(router.start(sockPath));

        const QString padded = QStringLiteral("  ") + sockPath + QStringLiteral(" \n");
        qputenv("PHOSPHOR_SOCKET", padded.toUtf8());
        QSignalSpy availSpy(&ctrl, &PhosphorShellApp::PhosphorLiveController::availableChanged);
        ctrl.start();
        QVERIFY(ctrl.available());
        QCOMPARE(ctrl.effectiveSocketPath(), sockPath);
        QCOMPARE(availSpy.count(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(ctrl.connected(), 2000);
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.activeWorkspace(), 1, 2000);

        ctrl.stop();
        router.stop();
        qunsetenv("PHOSPHOR_SOCKET");
    }

    void ingestsLiveSnapshotEventsActionsAndRecovery()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sockPath = dir.filePath(QStringLiteral("phosphor.sock"));

        PhosphorIpc::IpcRouter router;
        MockWorkspacesTarget wsTarget(&router);
        MockWindowsTarget winTarget(&router);

        // Two outputs both have an `active: true` workspace (PerOutput mode), and
        // `activeWorkspace: 2` selects workspace 2 ("scroll") over workspace 1 ("snap").
        wsTarget.snapshot = QVariantMap{
            {QStringLiteral("activeWorkspace"), 2},
            {QStringLiteral("activeProject"), QStringLiteral("phosphor")},
            {QStringLiteral("workspaces"),
             QVariantList{
                 QVariantMap{{QStringLiteral("number"), 1},
                             {QStringLiteral("name"), QStringLiteral("Main")},
                             {QStringLiteral("active"), true},
                             {QStringLiteral("layoutMode"), QStringLiteral("snap")},
                             {QStringLiteral("windowCount"), 1}},
                 QVariantMap{{QStringLiteral("number"), 2},
                             {QStringLiteral("name"), QStringLiteral("Code")},
                             {QStringLiteral("active"), true},
                             {QStringLiteral("layoutMode"), QStringLiteral("scroll")},
                             {QStringLiteral("windowCount"), 3}},
             }},
            {QStringLiteral("tags"),
             QVariantMap{
                 {QStringLiteral("tags"), QStringList{QStringLiteral("code"), QStringLiteral("docs")}},
                 {QStringLiteral("activeTags"), QStringList{QStringLiteral("code")}},
                 {QStringLiteral("tagViewActive"), true},
             }},
            {QStringLiteral("windows"),
             QVariantList{
                 QVariantMap{{QStringLiteral("stableId"), QStringLiteral("win-1")},
                             {QStringLiteral("appId"), QStringLiteral("org.phosphor_works.Afterglow")},
                             {QStringLiteral("tabCount"), 2},
                             {QStringLiteral("scratchpad"), QStringLiteral("term")}},
             }},
            {QStringLiteral("tabGroups"),
             QVariantList{
                 QVariantMap{{QStringLiteral("id"), QStringLiteral("group:1")}, {QStringLiteral("windowCount"), 2}},
             }},
            {QStringLiteral("portals"),
             QVariantList{
                 QVariantMap{{QStringLiteral("id"), QStringLiteral("portal:1")},
                             {QStringLiteral("windowId"), QStringLiteral("win-1")}},
             }},
            {QStringLiteral("scratchpads"),
             QVariantList{
                 QVariantMap{{QStringLiteral("name"), QStringLiteral("term")},
                             {QStringLiteral("scope"), QStringLiteral("project")},
                             {QStringLiteral("visible"), true}},
             }},
        };

        // First liveSnapshot fails. Verify the controller survives and recovers on refreshNow().
        wsTarget.failNextSnapshot = true;

        QVERIFY(router.registerTarget(QStringLiteral("workspaces"), &wsTarget));
        QVERIFY(router.registerTarget(QStringLiteral("windows"), &winTarget));

        // Start controller BEFORE router starts so initial retry reconnect path is exercised.
        PhosphorShellApp::PhosphorLiveController ctrl;
        ctrl.setSocketPathOverride(sockPath);
        QVERIFY(ctrl.available());
        QSignalSpy snapshotSpy(&ctrl, &PhosphorShellApp::PhosphorLiveController::snapshotChanged);
        QSignalSpy wsSpy(&ctrl, &PhosphorShellApp::PhosphorLiveController::workspacesChanged);
        QSignalSpy tagsSpy(&ctrl, &PhosphorShellApp::PhosphorLiveController::tagsChanged);
        QSignalSpy groupsSpy(&ctrl, &PhosphorShellApp::PhosphorLiveController::tabGroupsChanged);
        QSignalSpy portalsSpy(&ctrl, &PhosphorShellApp::PhosphorLiveController::portalsChanged);
        QSignalSpy padsSpy(&ctrl, &PhosphorShellApp::PhosphorLiveController::scratchpadsChanged);

        ctrl.start();
        QVERIFY(!ctrl.connected());

        QVERIFY(router.start(sockPath));
        QTRY_VERIFY_WITH_TIMEOUT(ctrl.connected(), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(wsTarget.snapshotCalls, 1, 2000);
        QCOMPARE(ctrl.activeWorkspace(), 0);

        // Explicit refreshNow() recovers cleanly after initial snapshot error.
        ctrl.refreshNow();
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.activeWorkspace(), 2, 2000);
        QVERIFY(snapshotSpy.count() >= 1);
        QVERIFY(wsSpy.count() >= 1);
        QVERIFY(tagsSpy.count() >= 1);
        QVERIFY(groupsSpy.count() >= 1);
        QVERIFY(portalsSpy.count() >= 1);
        QVERIFY(padsSpy.count() >= 1);

        QCOMPARE(ctrl.activeProject(), QStringLiteral("phosphor"));
        QCOMPARE(ctrl.activeLayoutMode(), QStringLiteral("scroll"));
        QCOMPARE(ctrl.activeTags(), QStringList{QStringLiteral("code")});
        QCOMPARE(ctrl.knownTags(), (QStringList{QStringLiteral("code"), QStringLiteral("docs")}));
        QCOMPARE(ctrl.tagViewActive(), true);
        QCOMPARE(ctrl.workspaces().size(), 2);
        QCOMPARE(ctrl.windows().size(), 1);
        QCOMPARE(ctrl.tabGroupCount(), 1);
        QCOMPARE(ctrl.portalCount(), 1);
        QCOMPARE(ctrl.scratchpadCount(), 1);

        // Broadcast inline events WITHOUT pre-mutating wsTarget.snapshot so we verify
        // inline event ingestion directly (not snapshot fallback).
        const int prevPortalsSig = portalsSpy.count();
        const int prevGroupsSig = groupsSpy.count();
        const int prevPadsSig = padsSpy.count();
        const int prevWsSig = wsSpy.count();
        const int prevTagsSig = tagsSpy.count();

        const QVariantList updatedWs{
            QVariantMap{{QStringLiteral("number"), 2},
                        {QStringLiteral("name"), QStringLiteral("Code")},
                        {QStringLiteral("active"), true},
                        {QStringLiteral("layoutMode"), QStringLiteral("autotile")},
                        {QStringLiteral("windowCount"), 3}},
        };
        const QVariantList twoPortals{
            QVariantMap{{QStringLiteral("id"), QStringLiteral("portal:1")},
                        {QStringLiteral("windowId"), QStringLiteral("win-1")}},
            QVariantMap{{QStringLiteral("id"), QStringLiteral("portal:2")},
                        {QStringLiteral("windowId"), QStringLiteral("win-2")}},
        };
        const QVariantList twoGroups{
            QVariantMap{{QStringLiteral("id"), QStringLiteral("group:1")}, {QStringLiteral("windowCount"), 2}},
            QVariantMap{{QStringLiteral("id"), QStringLiteral("group:2")}, {QStringLiteral("windowCount"), 3}},
        };
        const QVariantList twoPads{
            QVariantMap{{QStringLiteral("name"), QStringLiteral("term")}, {QStringLiteral("visible"), true}},
            QVariantMap{{QStringLiteral("name"), QStringLiteral("notes")}, {QStringLiteral("visible"), false}},
        };

        wsTarget.broadcastWorkspacesUpdated(updatedWs);
        winTarget.broadcastPortalsChanged(twoPortals);
        winTarget.broadcastTabGroupsChanged(twoGroups);
        winTarget.broadcastScratchpadsChanged(twoPads);

        QTRY_VERIFY_WITH_TIMEOUT(wsSpy.count() > prevWsSig, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(portalsSpy.count() > prevPortalsSig, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(groupsSpy.count() > prevGroupsSig, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(padsSpy.count() > prevPadsSig, 2000);
        // Tags were untouched by those inline events, so tagsChanged did not fire spuriously.
        QCOMPARE(tagsSpy.count(), prevTagsSig);

        // Update mock snapshot to reflect the new state and verify coalesced refresh converges.
        wsTarget.snapshot.insert(QStringLiteral("workspaces"), updatedWs);
        wsTarget.snapshot.insert(QStringLiteral("portals"), twoPortals);
        wsTarget.snapshot.insert(QStringLiteral("tabGroups"), twoGroups);
        wsTarget.snapshot.insert(QStringLiteral("scratchpads"), twoPads);
        ctrl.refreshNow();
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.activeLayoutMode(), QStringLiteral("autotile"), 2000);
        QCOMPARE(ctrl.portalCount(), 2);
        QCOMPARE(ctrl.tabGroupCount(), 2);
        QCOMPARE(ctrl.scratchpadCount(), 2);

        // Interactive actions invoke exact Phosphor IPC verbs. Empty-argument guards skip calls.
        ctrl.cycleLayoutMode();
        ctrl.cycleLayoutMode(QStringLiteral("2"));
        ctrl.toggleActiveTag(QString());
        ctrl.toggleActiveTag(QStringLiteral("docs"));
        ctrl.clearActiveTags();
        ctrl.activateWorkspace(QString());
        ctrl.activateWorkspace(QStringLiteral("1"));
        ctrl.toggleScratchpad(QString());
        ctrl.toggleScratchpad(QStringLiteral("term"));
        ctrl.togglePortal(QString());
        ctrl.togglePortal(QStringLiteral("win-1"));
        ctrl.focusWindow(QString());
        ctrl.focusWindow(QStringLiteral("win-1"));

        QTRY_COMPARE_WITH_TIMEOUT(wsTarget.cycledWorkspaces, (QStringList{QString(), QStringLiteral("2")}), 2000);
        QTRY_COMPARE_WITH_TIMEOUT(wsTarget.toggledTags, QStringList{QStringLiteral("docs")}, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(wsTarget.clearedTagCalls, 1, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(wsTarget.activatedWorkspaces, QStringList{QStringLiteral("1")}, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(winTarget.toggledScratchpads, QStringList{QStringLiteral("term")}, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(winTarget.toggledPortals, QStringList{QStringLiteral("win-1")}, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(winTarget.focusedWindows, QStringList{QStringLiteral("win-1")}, 2000);

        // Switching socket path while connected does not let stale closed() reset the new connection.
        const QString sockB = dir.filePath(QStringLiteral("phosphor-b.sock"));
        PhosphorIpc::IpcRouter routerB;
        MockWorkspacesTarget wsTargetB(&routerB);
        wsTargetB.snapshot = QVariantMap{
            {QStringLiteral("activeWorkspace"), 4},
            {QStringLiteral("workspaces"),
             QVariantList{
                 QVariantMap{{QStringLiteral("number"), 4},
                             {QStringLiteral("active"), true},
                             {QStringLiteral("layoutMode"), QStringLiteral("luau")}},
             }},
        };
        QVERIFY(routerB.registerTarget(QStringLiteral("workspaces"), &wsTargetB));
        QVERIFY(routerB.start(sockB));

        ctrl.setSocketPathOverride(sockB);
        QTRY_VERIFY_WITH_TIMEOUT(ctrl.connected(), 2000);
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.activeWorkspace(), 4, 2000);
        QCOMPARE(ctrl.activeLayoutMode(), QStringLiteral("luau"));

        // Stopping the server clears state and marks disconnected. Restarting reconnects cleanly.
        routerB.stop();
        QTRY_VERIFY_WITH_TIMEOUT(!ctrl.connected(), 2000);
        QCOMPARE(ctrl.activeWorkspace(), 0);
        QCOMPARE(ctrl.portalCount(), 0);

        QVERIFY(routerB.start(sockB));
        QTRY_VERIFY_WITH_TIMEOUT(ctrl.connected(), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.activeWorkspace(), 4, 2000);

        ctrl.stop();
        routerB.stop();
        router.stop();
    }
};

QTEST_MAIN(TestPhosphorLiveController)
#include "test_phosphor_live_controller.moc"
