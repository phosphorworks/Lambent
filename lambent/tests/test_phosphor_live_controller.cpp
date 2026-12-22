// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PhosphorLiveController.h"

#include <PhosphorIdentity/WindowId.h>
#include <PhosphorIpc/IpcCallContext.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorShell/PlacementMap.h>

#include <memory>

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

    void broadcastWindowOpened(const QVariantMap& window)
    {
        if (m_router) {
            m_router->broadcastEvent(QStringLiteral("windows"), QStringLiteral("windowOpened"),
                                     QJsonArray{QJsonObject::fromVariantMap(window)});
        }
    }

    void broadcastWindowMetadataChanged(const QVariantMap& window)
    {
        if (m_router) {
            m_router->broadcastEvent(QStringLiteral("windows"), QStringLiteral("windowMetadataChanged"),
                                     QJsonArray{QJsonObject::fromVariantMap(window)});
        }
    }

    void broadcastWindowClosed(const QString& windowId)
    {
        if (m_router) {
            m_router->broadcastEvent(QStringLiteral("windows"), QStringLiteral("windowClosed"), QJsonArray{windowId});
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

class MockEffectsTarget final : public QObject
{
    Q_OBJECT

public:
    explicit MockEffectsTarget(PhosphorIpc::IpcRouter* router, QObject* parent = nullptr)
        : QObject(parent)
        , m_router(router)
    {
    }

    Q_INVOKABLE QVariantMap overviewState()
    {
        ++overviewStateCalls;
        return QVariantMap{
            {QStringLiteral("active"), overviewActive},
            {QStringLiteral("overviewActive"), overviewActive},
        };
    }

    Q_INVOKABLE bool setOverview(bool active)
    {
        setOverviewCalls.append(active);
        overviewActive = active;
        broadcastOverviewChanged(active);
        return true;
    }

    Q_INVOKABLE bool toggleOverview()
    {
        ++toggleOverviewCalls;
        overviewActive = !overviewActive;
        broadcastOverviewChanged(overviewActive);
        return overviewActive;
    }

    void broadcastOverviewChanged(bool active)
    {
        overviewActive = active;
        if (m_router) {
            m_router->broadcastEvent(QStringLiteral("effects"), QStringLiteral("overviewChanged"), QJsonArray{active});
        }
    }

Q_SIGNALS:
    void overviewChanged(bool active);

public:
    PhosphorIpc::IpcRouter* m_router = nullptr;
    bool overviewActive = false;
    int overviewStateCalls = 0;
    int toggleOverviewCalls = 0;
    QList<bool> setOverviewCalls;
};

class MockSessionTarget final : public QObject, protected PhosphorIpc::IpcCallContext
{
    Q_OBJECT

public:
    explicit MockSessionTarget(PhosphorIpc::IpcRouter* router, QObject* parent = nullptr)
        : QObject(parent)
        , m_router(router)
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
        if (deferNextQuit) {
            deferNextQuit = false;
            pendingQuit = deferReply();
            return true;
        }
        if (failNextQuit) {
            failNextQuit = false;
            sendErrorReply(QStringLiteral("Session quit refused"));
            return false;
        }
        return true;
    }

Q_SIGNALS:
    void lockedChanged(bool locked);

public:
    PhosphorIpc::IpcRouter* m_router = nullptr;
    QVariantMap statusMap{
        {QStringLiteral("running"), true},           {QStringLiteral("locked"), false},
        {QStringLiteral("lockBeforeSleep"), true},   {QStringLiteral("sleepInhibitorHeld"), true},
        {QStringLiteral("idleLockTimeoutSec"), 300}, {QStringLiteral("idleDpmsTimeoutSec"), 600},
    };
    int statusCalls = 0;
    int quitCalls = 0;
    bool failNextQuit = false;
    bool deferNextQuit = false;
    PhosphorIpc::IpcPendingReply pendingQuit;
};

class MockBindsTarget final : public QObject
{
    Q_OBJECT

public:
    explicit MockBindsTarget(PhosphorIpc::IpcRouter* router, QObject* parent = nullptr)
        : QObject(parent)
        , m_router(router)
    {
    }

    Q_INVOKABLE QVariantList list()
    {
        ++listCalls;
        return binds;
    }

    void broadcastReloaded(const QVariantList& nextBinds)
    {
        binds = nextBinds;
        if (m_router) {
            m_router->broadcastEvent(QStringLiteral("binds"), QStringLiteral("reloaded"),
                                     QJsonArray{QJsonArray::fromVariantList(nextBinds)});
        }
    }

Q_SIGNALS:
    void reloaded(const QVariantList& binds);

public:
    PhosphorIpc::IpcRouter* m_router = nullptr;
    QVariantList binds;
    int listCalls = 0;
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
        ctrl.refreshBinds();
        ctrl.cycleLayoutMode();
        ctrl.toggleActiveTag(QStringLiteral("code"));
        ctrl.clearActiveTags();
        ctrl.activateWorkspace(QStringLiteral("1"));
        ctrl.toggleScratchpad(QStringLiteral("term"));
        ctrl.togglePortal(QStringLiteral("win-1"));
        ctrl.focusWindow(QStringLiteral("win-1"));
        QVERIFY(!ctrl.setOverview(true));
        QVERIFY(!ctrl.toggleOverview());
        QVERIFY(!ctrl.requestLogout());
        QVERIFY(!ctrl.overviewActive());
        QVERIFY(!ctrl.sessionStatusKnown());
        QVERIFY(!ctrl.compositorOwnsSleepLock());
        QVERIFY(ctrl.binds().isEmpty());
        QVERIFY(ctrl.shortcutRows().isEmpty());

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

    void overviewSessionAndBindsBridge()
    {
        // Pure normalization and shell action resolution helpers.
        QCOMPARE(PhosphorShellApp::PhosphorLiveController::normalizeBindCombo(QStringLiteral("Super+space")),
                 QStringLiteral("Meta+Space"));
        QCOMPARE(PhosphorShellApp::PhosphorLiveController::normalizeBindCombo(QStringLiteral("Super+Shift+l")),
                 QStringLiteral("Meta+Shift+L"));
        QCOMPARE(PhosphorShellApp::PhosphorLiveController::normalizeBindCombo(QStringLiteral("Control+KP_Enter")),
                 QStringLiteral("Ctrl+Return"));
        QCOMPARE(PhosphorShellApp::PhosphorLiveController::normalizeBindCombo(QStringLiteral("Super++")),
                 QStringLiteral("Meta++"));

        QCOMPARE(PhosphorShellApp::PhosphorLiveController::resolveShellActionId(QVariantMap{
                     {QStringLiteral("command"),
                      QStringList{QStringLiteral("/usr/bin/lambentctl"), QStringLiteral("--socket"),
                                  QStringLiteral("/tmp/lambent.sock"), QStringLiteral("call"),
                                  QStringLiteral("launcher.toggle")}},
                 }),
                 QStringLiteral("launcher.toggle"));
        QCOMPARE(PhosphorShellApp::PhosphorLiveController::resolveShellActionId(QVariantMap{
                     {QStringLiteral("action"), QStringLiteral("toggle_overview")},
                 }),
                 QStringLiteral("dashboard.toggle"));
        QCOMPARE(PhosphorShellApp::PhosphorLiveController::resolveShellActionId(QVariantMap{
                     {QStringLiteral("command"),
                      QStringList{QStringLiteral("phosphorctl"), QStringLiteral("call"),
                                  QStringLiteral("effects.toggleOverview")}},
                 }),
                 QStringLiteral("dashboard.toggle"));

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sockPath = dir.filePath(QStringLiteral("bridge.sock"));

        PhosphorIpc::IpcRouter router;
        MockWorkspacesTarget wsTarget(&router);
        MockEffectsTarget effectsTarget(&router);
        MockSessionTarget sessionTarget(&router);
        MockBindsTarget bindsTarget(&router);

        effectsTarget.overviewActive = true;
        bindsTarget.binds = QVariantList{
            QVariantMap{
                {QStringLiteral("id"), QStringLiteral("launcher")},
                {QStringLiteral("kind"), QStringLiteral("command")},
                {QStringLiteral("trigger"), QStringLiteral("key")},
                {QStringLiteral("combo"), QStringLiteral("Super+space")},
                {QStringLiteral("command"),
                 QStringList{QStringLiteral("lambentctl"), QStringLiteral("call"), QStringLiteral("launcher.toggle")}},
            },
            QVariantMap{
                {QStringLiteral("id"), QStringLiteral("overview")},
                {QStringLiteral("kind"), QStringLiteral("action")},
                {QStringLiteral("trigger"), QStringLiteral("key")},
                {QStringLiteral("combo"), QStringLiteral("Super+Tab")},
                {QStringLiteral("action"), QStringLiteral("toggle-overview")},
            },
            QVariantMap{
                {QStringLiteral("id"), QStringLiteral("close-win")},
                {QStringLiteral("kind"), QStringLiteral("action")},
                {QStringLiteral("trigger"), QStringLiteral("key")},
                {QStringLiteral("combo"), QStringLiteral("Super+q")},
                {QStringLiteral("action"), QStringLiteral("close-window")},
            },
            QVariantMap{
                {QStringLiteral("id"), QStringLiteral("tap-launcher")},
                {QStringLiteral("kind"), QStringLiteral("command")},
                {QStringLiteral("trigger"), QStringLiteral("modifier-tap")},
                {QStringLiteral("combo"), QStringLiteral("Super")},
                {QStringLiteral("command"),
                 QStringList{QStringLiteral("lambentctl"), QStringLiteral("call"), QStringLiteral("launcher.toggle")}},
            },
            QVariantMap{
                {QStringLiteral("id"), QStringLiteral("id-only-action")},
                {QStringLiteral("kind"), QStringLiteral("action")},
                {QStringLiteral("trigger"), QStringLiteral("key")},
                {QStringLiteral("combo"), QStringLiteral("Super+F1")},
            },
            // Non-key, submap, and placement-shortcut entries must not pollute shell/general binds.
            QVariantMap{
                {QStringLiteral("id"), QStringLiteral("resize-left")},
                {QStringLiteral("kind"), QStringLiteral("action")},
                {QStringLiteral("trigger"), QStringLiteral("key")},
                {QStringLiteral("submap"), QStringLiteral("resize")},
                {QStringLiteral("combo"), QStringLiteral("h")},
                {QStringLiteral("action"), QStringLiteral("resize-left")},
            },
            QVariantMap{
                {QStringLiteral("id"), QStringLiteral("mouse-move")},
                {QStringLiteral("kind"), QStringLiteral("action")},
                {QStringLiteral("trigger"), QStringLiteral("mouse")},
                {QStringLiteral("combo"), QStringLiteral("Super+BTN_LEFT")},
                {QStringLiteral("action"), QStringLiteral("move-window")},
            },
            QVariantMap{
                {QStringLiteral("id"), QStringLiteral("focus_left")},
                {QStringLiteral("kind"), QStringLiteral("shortcut")},
                {QStringLiteral("trigger"), QStringLiteral("key")},
                {QStringLiteral("combo"), QStringLiteral("Super+Left")},
            },
        };

        QVERIFY(router.registerTarget(QStringLiteral("workspaces"), &wsTarget));
        QVERIFY(router.registerTarget(QStringLiteral("effects"), &effectsTarget));
        QVERIFY(router.registerTarget(QStringLiteral("session"), &sessionTarget));
        QVERIFY(router.registerTarget(QStringLiteral("binds"), &bindsTarget));
        QVERIFY(router.start(sockPath));

        PhosphorShellApp::PhosphorLiveController ctrl;
        ctrl.setSocketPathOverride(sockPath);
        QSignalSpy overviewSpy(&ctrl, &PhosphorShellApp::PhosphorLiveController::overviewActiveChanged);
        QSignalSpy sessionSpy(&ctrl, &PhosphorShellApp::PhosphorLiveController::sessionStatusChanged);
        QSignalSpy bindsSpy(&ctrl, &PhosphorShellApp::PhosphorLiveController::bindsChanged);
        QSignalSpy logoutFailedSpy(&ctrl, &PhosphorShellApp::PhosphorLiveController::logoutFailed);

        ctrl.start();
        QTRY_VERIFY_WITH_TIMEOUT(ctrl.connected(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(ctrl.overviewActive(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(ctrl.sessionStatusKnown(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(!ctrl.shortcutRows().isEmpty(), 2000);

        // Session status coordinates sleep lock ownership and idle timeouts.
        QVERIFY(ctrl.sessionLockBeforeSleep());
        QVERIFY(ctrl.sessionSleepInhibitorHeld());
        QVERIFY(ctrl.compositorOwnsSleepLock());
        QCOMPARE(ctrl.compositorIdleLockTimeoutSec(), 300);
        QCOMPARE(ctrl.compositorIdleDpmsTimeoutSec(), 600);
        QVERIFY(sessionSpy.count() >= 1);

        // Overview IPC delegation invokes Phosphor effects target and tracks overviewChanged.
        QVERIFY(ctrl.setOverview(false));
        QTRY_VERIFY_WITH_TIMEOUT(!ctrl.overviewActive(), 2000);
        QCOMPARE(effectsTarget.setOverviewCalls, QList<bool>{false});

        QVERIFY(ctrl.toggleOverview());
        QTRY_VERIFY_WITH_TIMEOUT(ctrl.overviewActive(), 2000);
        QCOMPARE(effectsTarget.toggleOverviewCalls, 1);
        QVERIFY(overviewSpy.count() >= 3);

        // Binds are mapped into shellBindings and mergeable catalog rows.
        QCOMPARE(ctrl.shellBindings().value(QStringLiteral("launcher.toggle")).toStringList(),
                 (QStringList{QStringLiteral("Meta+Space"), QStringLiteral("Meta")}));
        QCOMPARE(ctrl.shellBindings().value(QStringLiteral("dashboard.toggle")).toStringList(),
                 QStringList{QStringLiteral("Meta+Tab")});
        // Non-shell rows exclude submap and mouse entries and fall back cleanly when action is empty.
        QCOMPARE(ctrl.shortcutRows().size(), 2);
        QCOMPARE(ctrl.shortcutRows()[1].toMap().value(QStringLiteral("description")).toString(),
                 QStringLiteral("Compositor action Id only action."));
        const QVariantList daemonRows{
            QVariantMap{{QStringLiteral("id"), QStringLiteral("focus_master")},
                        {QStringLiteral("triggers"), QStringList{QStringLiteral("Meta+M")}}},
        };
        const QVariantList merged = ctrl.mergeShortcutCatalog(daemonRows);
        QCOMPARE(merged.size(), 3); // 1 daemon + 2 non-shell compositor actions

        // Live binds.reloaded event updates shellBindings and refreshes session status.
        const int prevBindsSig = bindsSpy.count();
        const int prevStatusCalls = sessionTarget.statusCalls;
        bindsTarget.broadcastReloaded(QVariantList{
            QVariantMap{
                {QStringLiteral("id"), QStringLiteral("lock")},
                {QStringLiteral("kind"), QStringLiteral("command")},
                {QStringLiteral("trigger"), QStringLiteral("key")},
                {QStringLiteral("combo"), QStringLiteral("Super+l")},
                {QStringLiteral("command"),
                 QStringList{QStringLiteral("lambentctl"), QStringLiteral("call"), QStringLiteral("lock.lock")}},
            },
        });
        QTRY_VERIFY_WITH_TIMEOUT(bindsSpy.count() > prevBindsSig, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(sessionTarget.statusCalls > prevStatusCalls, 2000);
        QCOMPARE(ctrl.shellBindings().value(QStringLiteral("lock.lock")).toStringList(),
                 QStringList{QStringLiteral("Meta+L")});
        QVERIFY(!ctrl.shellBindings().contains(QStringLiteral("launcher.toggle")));

        // Missing sleep policy keys in session.status reset sessionStatusKnown to false.
        sessionTarget.statusMap = QVariantMap{{QStringLiteral("running"), true}};
        ctrl.refreshSessionStatus();
        QTRY_VERIFY_WITH_TIMEOUT(!ctrl.sessionStatusKnown(), 2000);
        QVERIFY(!ctrl.sessionLockBeforeSleep());
        QVERIFY(!ctrl.sessionSleepInhibitorHeld());
        QVERIFY(!ctrl.compositorOwnsSleepLock());

        // Graceful logout calls session.quit. Failures emit logoutFailed for logind fallback.
        QVERIFY(ctrl.requestLogout());
        QTRY_COMPARE_WITH_TIMEOUT(sessionTarget.quitCalls, 1, 2000);
        QCOMPARE(logoutFailedSpy.count(), 0);

        sessionTarget.failNextQuit = true;
        QVERIFY(ctrl.requestLogout());
        QTRY_COMPARE_WITH_TIMEOUT(logoutFailedSpy.count(), 1, 2000);

        // If the compositor closes the IPC socket while session.quit is in flight,
        // ConnectionClosed must not trigger logoutFailed.
        sessionTarget.deferNextQuit = true;
        QVERIFY(ctrl.requestLogout());
        QTRY_COMPARE_WITH_TIMEOUT(sessionTarget.quitCalls, 3, 2000);
        router.stop();
        QTRY_VERIFY_WITH_TIMEOUT(!ctrl.connected(), 2000);
        QCOMPARE(logoutFailedSpy.count(), 1);
        QVERIFY(!ctrl.overviewActive());
        QVERIFY(!ctrl.sessionStatusKnown());
        QVERIFY(!ctrl.compositorOwnsSleepLock());
        QVERIFY(ctrl.binds().isEmpty());
        QVERIFY(ctrl.shortcutRows().isEmpty());

        ctrl.stop();
    }

    void forwardsWindowMetadataAndIconsToPlacementMaps()
    {
        // Verify canonical windowId resolution correlates with WindowThumbnail's extractInstanceId.
        const QVariantMap sampleWin{
            {QStringLiteral("id"), QStringLiteral("11")},
            {QStringLiteral("stableId"), QStringLiteral("view-1")},
            {QStringLiteral("foreignToplevelId"), QStringLiteral("phosphor-9")},
            {QStringLiteral("appId"), QStringLiteral("org.example.editor")},
            {QStringLiteral("title"), QStringLiteral("Notes")},
            {QStringLiteral("iconName"), QStringLiteral("accessories-text-editor")},
        };
        const QString resolved = PhosphorShellApp::PhosphorLiveController::resolveWindowId(sampleWin);
        QCOMPARE(resolved, QStringLiteral("org.example.editor|phosphor-9"));
        QCOMPARE(PhosphorIdentity::WindowId::extractInstanceId(resolved), QStringLiteral("phosphor-9"));

        const QStringList keys = PhosphorShellApp::PhosphorLiveController::windowMetadataKeysFor(sampleWin);
        QVERIFY(keys.contains(QStringLiteral("org.example.editor|view-1")));
        QVERIFY(keys.contains(QStringLiteral("view-1")));
        QVERIFY(keys.contains(QStringLiteral("org.example.editor|phosphor-9")));
        QVERIFY(keys.contains(QStringLiteral("phosphor-9")));

        // Composite '|' identifiers also yield the extracted instanceId and appId|instanceId keys.
        const QVariantMap compositeWin{
            {QStringLiteral("windowId"), QStringLiteral("legacy.app|inst-42")},
            {QStringLiteral("appId"), QStringLiteral("org.example.modern")},
            {QStringLiteral("title"), QStringLiteral("Modern")},
            {QStringLiteral("iconName"), QStringLiteral("text-x-generic")},
        };
        const QStringList compositeKeys = PhosphorShellApp::PhosphorLiveController::windowMetadataKeysFor(compositeWin);
        QVERIFY(compositeKeys.contains(QStringLiteral("legacy.app|inst-42")));
        QVERIFY(compositeKeys.contains(QStringLiteral("org.example.modern|inst-42")));
        QVERIFY(compositeKeys.contains(QStringLiteral("inst-42")));

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sockPath = dir.filePath(QStringLiteral("meta.sock"));

        PhosphorIpc::IpcRouter router;
        MockWorkspacesTarget wsTarget(&router);
        MockWindowsTarget winTarget(&router);

        const QVariantMap win1{
            {QStringLiteral("id"), QStringLiteral("1")},
            {QStringLiteral("stableId"), QStringLiteral("win-1")},
            {QStringLiteral("foreignToplevelId"), QStringLiteral("win-1")},
            {QStringLiteral("appId"), QStringLiteral("org.example.editor")},
            {QStringLiteral("title"), QStringLiteral("Notes")},
            {QStringLiteral("iconName"), QStringLiteral("accessories-text-editor")},
        };
        wsTarget.snapshot = QVariantMap{
            {QStringLiteral("activeWorkspace"), 1},
            {QStringLiteral("windows"), QVariantList{win1}},
        };

        QVERIFY(router.registerTarget(QStringLiteral("workspaces"), &wsTarget));
        QVERIFY(router.registerTarget(QStringLiteral("windows"), &winTarget));
        QVERIFY(router.start(sockPath));

        PhosphorShell::PlacementMap map;
        PhosphorShellApp::PhosphorLiveController ctrl;
        ctrl.setSocketPathOverride(sockPath);
        ctrl.attachPlacementMap(&map);
        QVERIFY(!ctrl.hasSnapshot());
        ctrl.start();

        QTRY_VERIFY_WITH_TIMEOUT(ctrl.connected(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(ctrl.hasSnapshot(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(map.windowMetadata().contains(QStringLiteral("org.example.editor|win-1")), 2000);
        QCOMPARE(map.windowMetadata().value(QStringLiteral("org.example.editor|win-1")).iconName,
                 QStringLiteral("accessories-text-editor"));
        QCOMPARE(map.windowMetadata().value(QStringLiteral("org.example.editor|win-1")).title, QStringLiteral("Notes"));
        QCOMPARE(map.windowMetadata().value(QStringLiteral("win-1")).iconName,
                 QStringLiteral("accessories-text-editor"));

        // Late-attached PlacementMap (hot-reload simulation) receives current metadata immediately.
        auto reloadedMap = std::make_unique<PhosphorShell::PlacementMap>();
        ctrl.attachPlacementMap(reloadedMap.get());
        QCOMPARE(reloadedMap->windowMetadata().value(QStringLiteral("org.example.editor|win-1")).iconName,
                 QStringLiteral("accessories-text-editor"));
        // Destroying an attached PlacementMap detaches cleanly without dangling pointers.
        reloadedMap.reset();

        // Explicit detachPlacementMap clears metadata and stops further updates on that map.
        PhosphorShell::PlacementMap detachedMap;
        ctrl.attachPlacementMap(&detachedMap);
        QVERIFY(detachedMap.windowMetadata().contains(QStringLiteral("org.example.editor|win-1")));
        ctrl.detachPlacementMap(&detachedMap);
        QVERIFY(detachedMap.windowMetadata().isEmpty());

        // Block coalesced snapshot refreshes while asserting inline events so snapshot fallback
        // cannot mask bugs in inline windowOpened / windowMetadataChanged / windowClosed paths.
        wsTarget.failNextSnapshot = true;

        // Live windowOpened event adds metadata immediately (WITHOUT mutating wsTarget.snapshot).
        const QVariantMap win2{
            {QStringLiteral("id"), QStringLiteral("2")},
            {QStringLiteral("foreignToplevelId"), QStringLiteral("ft-2")},
            {QStringLiteral("appId"), QStringLiteral("org.example.browser")},
            {QStringLiteral("title"), QStringLiteral("Docs")},
            {QStringLiteral("iconName"), QStringLiteral("web-browser")},
        };
        winTarget.broadcastWindowOpened(win2);
        QTRY_VERIFY_WITH_TIMEOUT(map.windowMetadata().contains(QStringLiteral("org.example.browser|ft-2")), 2000);
        QCOMPARE(map.windowMetadata().value(QStringLiteral("org.example.browser|ft-2")).iconName,
                 QStringLiteral("web-browser"));
        QVERIFY(detachedMap.windowMetadata().isEmpty());

        // Live windowMetadataChanged adding stableId (changing logicalWindowKey from ft-2 to win-2)
        // and changing appId updates in place without duplicating entries or leaking stale keys.
        wsTarget.failNextSnapshot = true;
        const QVariantMap win2Updated{
            {QStringLiteral("id"), QStringLiteral("2")},
            {QStringLiteral("stableId"), QStringLiteral("win-2")},
            {QStringLiteral("foreignToplevelId"), QStringLiteral("ft-2")},
            {QStringLiteral("appId"), QStringLiteral("org.example.reader")},
            {QStringLiteral("title"), QStringLiteral("Handbook")},
            {QStringLiteral("iconName"), QStringLiteral("document-open")},
        };
        winTarget.broadcastWindowMetadataChanged(win2Updated);
        QTRY_COMPARE_WITH_TIMEOUT(map.windowMetadata().value(QStringLiteral("org.example.reader|win-2")).iconName,
                                  QStringLiteral("document-open"), 2000);
        QCOMPARE(ctrl.windows().size(), 2);
        QCOMPARE(map.windowMetadata().value(QStringLiteral("org.example.reader|win-2")).title,
                 QStringLiteral("Handbook"));
        QCOMPARE(map.windowMetadata().value(QStringLiteral("org.example.reader|ft-2")).iconName,
                 QStringLiteral("document-open"));
        QVERIFY(!map.windowMetadata().contains(QStringLiteral("org.example.browser|ft-2")));

        // Clearing iconName via windowMetadataChanged drops the previous iconName override inline.
        wsTarget.failNextSnapshot = true;
        const QVariantMap win2ClearedIcon{
            {QStringLiteral("id"), QStringLiteral("2")},
            {QStringLiteral("stableId"), QStringLiteral("win-2")},
            {QStringLiteral("foreignToplevelId"), QStringLiteral("ft-2")},
            {QStringLiteral("appId"), QStringLiteral("org.example.reader")},
            {QStringLiteral("title"), QStringLiteral("Handbook")},
            {QStringLiteral("iconName"), QString()},
        };
        winTarget.broadcastWindowMetadataChanged(win2ClearedIcon);
        QTRY_VERIFY_WITH_TIMEOUT(
            map.windowMetadata().value(QStringLiteral("org.example.reader|win-2")).iconName.isEmpty(), 2000);

        // Two windows sharing a secondary key: closing one preserves the other's metadata.
        wsTarget.failNextSnapshot = true;
        const QVariantMap win3{
            {QStringLiteral("id"), QStringLiteral("3")},
            {QStringLiteral("stableId"), QStringLiteral("win-3")},
            {QStringLiteral("windowId"), QStringLiteral("legacy.app|win-3")},
            {QStringLiteral("appId"), QStringLiteral("org.example.editor")},
            {QStringLiteral("title"), QStringLiteral("Second Note")},
            {QStringLiteral("iconName"), QStringLiteral("accessories-text-editor")},
        };
        winTarget.broadcastWindowOpened(win3);
        QTRY_VERIFY_WITH_TIMEOUT(map.windowMetadata().contains(QStringLiteral("org.example.editor|win-3")), 2000);
        QVERIFY(map.windowMetadata().contains(QStringLiteral("legacy.app|win-3")));

        // Symmetric composite '|' matching on windowClosed removes win-3 while preserving win-1.
        wsTarget.failNextSnapshot = true;
        winTarget.broadcastWindowClosed(QStringLiteral("other.app|win-3"));
        QTRY_VERIFY_WITH_TIMEOUT(!map.windowMetadata().contains(QStringLiteral("org.example.editor|win-3")), 2000);
        QVERIFY(!map.windowMetadata().contains(QStringLiteral("legacy.app|win-3")));
        QVERIFY(!map.windowMetadata().contains(QStringLiteral("win-3")));
        QVERIFY(map.windowMetadata().contains(QStringLiteral("org.example.editor|win-1")));
        QCOMPARE(map.windowMetadata().value(QStringLiteral("org.example.editor|win-1")).iconName,
                 QStringLiteral("accessories-text-editor"));

        // Live windowClosed removes all metadata keys for win-2 inline before snapshot converges.
        wsTarget.failNextSnapshot = true;
        winTarget.broadcastWindowClosed(QStringLiteral("win-2"));
        QTRY_VERIFY_WITH_TIMEOUT(!map.windowMetadata().contains(QStringLiteral("org.example.reader|win-2")), 2000);
        QVERIFY(!map.windowMetadata().contains(QStringLiteral("win-2")));
        QVERIFY(!map.windowMetadata().contains(QStringLiteral("ft-2")));
        QVERIFY(map.windowMetadata().contains(QStringLiteral("org.example.editor|win-1")));

        // Snapshot convergence keeps win-1 intact.
        wsTarget.failNextSnapshot = false;
        wsTarget.snapshot.insert(QStringLiteral("windows"), QVariantList{win1});
        ctrl.refreshNow();
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.windows().size(), 1, 2000);
        QVERIFY(map.windowMetadata().contains(QStringLiteral("org.example.editor|win-1")));

        // Stopping the compositor clears remaining shell-supplied metadata and resets hasSnapshot().
        router.stop();
        QTRY_VERIFY_WITH_TIMEOUT(!ctrl.connected(), 2000);
        QVERIFY(!ctrl.hasSnapshot());
        QVERIFY(!map.windowMetadata().contains(QStringLiteral("org.example.editor|win-1")));

        ctrl.stop();
    }
};

QTEST_MAIN(TestPhosphorLiveController)
#include "test_phosphor_live_controller.moc"
