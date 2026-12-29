// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "FakePlacementModesHost.h"
#include "PhosphorLiveController.h"

#include <PhosphorIdentity/WindowId.h>
#include <PhosphorIpc/IpcCallContext.h>
#include <PhosphorIpc/IpcPendingReply.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorShell/PlacementMap.h>
#include <PhosphorShell/PlacementMapParser.h>

#include <limits>
#include <memory>

#include <QJsonArray>
#include <QJsonObject>
#include <QRect>
#include <QRectF>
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
        if (failSnapshots || failNextSnapshot) {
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

    /// "long" and "gone" give the errors of the compositor. "slow" gets its answer from the test.
    Q_INVOKABLE bool rename(const QString& workspace, const QString& name)
    {
        renames.append(workspace + QLatin1Char('=') + name);
        if (name == QLatin1String("long")) {
            sendErrorReply(QStringLiteral("INVALID_ARG"), QStringLiteral("The name is longer than 128 bytes"));
            return false;
        }
        if (name == QLatin1String("gone")) {
            sendErrorReply(QStringLiteral("NO_WORKSPACE"), QStringLiteral("Unknown workspace"));
            return false;
        }
        if (name == QLatin1String("slow")) {
            slowRename = deferReply();
        }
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
    void activeOutputChanged(const QString& output);

public:
    PhosphorIpc::IpcRouter* m_router = nullptr;
    QVariantMap snapshot;
    int snapshotCalls = 0;
    bool failNextSnapshot = false;
    bool failSnapshots = false;
    QStringList cycledWorkspaces;
    QStringList renames;
    PhosphorIpc::IpcPendingReply slowRename;
    QStringList toggledTags;
    int clearedTagCalls = 0;
    QStringList activatedWorkspaces;
};

class MockOutputsTarget final : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

Q_SIGNALS:
    void outputAdded(const QVariantMap& output);
    void outputChanged(const QVariantMap& output);
    void outputRemoved(const QString& name);
};

class MockWindowsTarget final : public QObject, protected PhosphorIpc::IpcCallContext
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

    /// "refused" gives an error.
    Q_INVOKABLE QJsonObject createActivationToken(const QString& appId)
    {
        if (appId == QLatin1String("refused")) {
            sendErrorReply(QStringLiteral("SESSION_LOCKED"), QStringLiteral("The session is locked."));
            return {};
        }
        return {{QStringLiteral("token"), QString(QStringLiteral("token of ") + appId)}};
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

    void broadcastWindowGeometryChanged(const QVariantMap& window)
    {
        if (m_router) {
            m_router->broadcastEvent(QStringLiteral("windows"), QStringLiteral("windowGeometryChanged"),
                                     QJsonArray{QJsonObject::fromVariantMap(window)});
        }
    }

    void broadcastWindowStateChanged(const QVariantMap& window)
    {
        if (m_router) {
            m_router->broadcastEvent(QStringLiteral("windows"), QStringLiteral("windowStateChanged"),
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

    Q_INVOKABLE bool quit(bool confirm = false)
    {
        if (!confirm) {
            sendErrorReply(QStringLiteral("Give confirm=true"));
            return false;
        }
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
    void systemBell(const QVariantMap& bell);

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

class MockBindsTarget final : public QObject, protected PhosphorIpc::IpcCallContext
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
        if (locked) {
            sendErrorReply(QStringLiteral("SESSION_LOCKED"), QStringLiteral("The session is locked"));
            return {};
        }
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
    bool locked = false;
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
        // A command does not wait for a compositor that is not there.
        const QFuture<QString> noToken = ctrl.requestCommandToken(QStringLiteral("app"));
        QVERIFY(noToken.isFinished());
        QCOMPARE(noToken.result(), QString());

        QVERIFY(router.start(sockPath));
        QTRY_VERIFY_WITH_TIMEOUT(ctrl.connected(), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(wsTarget.snapshotCalls, 1, 2000);
        QCOMPARE(ctrl.activeWorkspace(), 0);
        const QFuture<QString> token = ctrl.requestCommandToken(QStringLiteral("app"));
        QTRY_VERIFY(token.isFinished());
        QCOMPARE(token.result(), QStringLiteral("token of app"));
        // An error also ends the wait at once.
        const QFuture<QString> refused = ctrl.requestCommandToken(QStringLiteral("refused"));
        QTRY_VERIFY(refused.isFinished());
        QCOMPARE(refused.result(), QString());

        // A rename tells its end each time, with a reason for the user after a failure.
        QStringList ends;
        const auto rename = [&](const QString& name) {
            ctrl.renameWorkspace(QStringLiteral("ws-uuid"), name, [&ends](const QString& error) {
                ends.append(error);
            });
        };
        rename(QStringLiteral("Mail"));
        QTRY_COMPARE(ends.size(), 1);
        rename(QStringLiteral("long"));
        QTRY_COMPARE(ends.size(), 2);
        rename(QStringLiteral("gone"));
        QTRY_COMPARE(ends.size(), 3);
        QCOMPARE(wsTarget.renames.first(), QStringLiteral("ws-uuid=Mail"));
        QCOMPARE(ends,
                 QStringList({QString(), QStringLiteral("This name is too long."),
                              QStringLiteral("The workspace did not get the new name.")}));

        // Without an answer, the rename ends after its time limit. A later answer does not end it again.
        ends.clear();
        ctrl.renameWorkspace(
            QStringLiteral("ws-uuid"), QStringLiteral("slow"),
            [&ends](const QString& error) {
                ends.append(error);
            },
            /*timeLimitMs=*/50);
        QTRY_COMPARE(ends, QStringList{QStringLiteral("The compositor did not answer.")});
        QTRY_COMPARE(wsTarget.renames.last(), QStringLiteral("ws-uuid=slow"));
        wsTarget.slowRename.finish(true);
        rename(QStringLiteral("Mail"));
        QTRY_COMPARE(ends.size(), 2);
        QCOMPARE(ends.last(), QString());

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

        const auto rowOf = [](const QStringList& words) {
            return PhosphorShellApp::PhosphorLiveController::resolveShellActionId(
                QVariantMap{{QStringLiteral("command"), QStringList{QStringLiteral("lambentctl")} + words}});
        };
        // Each panel has a row of its own, in every form of the command.
        const QString power = QStringLiteral("power");
        const QString byId = QStringLiteral("id=power");
        const QString call = QStringLiteral("call");
        const QString toggle = QStringLiteral("panels.toggle");
        const QList<QStringList> forms{
            {call, toggle, power},
            {call, QStringLiteral("panels.show"), power},
            {QStringLiteral("panels"), QStringLiteral("toggle"), power},
            {QStringLiteral("-s"), QStringLiteral("/tmp/a.sock"), call, toggle, power},
            {QStringLiteral("--socket=/tmp/a.sock"), call, toggle, power},
            {call, toggle, QStringLiteral("--arg"), byId},
            {call, toggle, QStringLiteral("-a"), byId},
            {call, toggle, QStringLiteral("--string=id=power")},
            {call, toggle, QStringLiteral("--timeout"), QStringLiteral("5"), power},
            {call, toggle, QStringLiteral("--quiet"), QStringLiteral("--"), power},
            {call, toggle, power, QString(), QStringLiteral("DP-1")},
            {call, toggle, QStringLiteral("--socket"), QStringLiteral("/tmp/a.sock"), power},
            {call, QStringLiteral("-s"), QStringLiteral("/tmp/a.sock"), toggle, power},
            {call, QStringLiteral("--quiet"), toggle, power},
            {QStringLiteral("--field"), QStringLiteral("id"), call, toggle, power},
            {call, QStringLiteral("--field=id"), toggle, QStringLiteral("--compact"), power},
        };
        for (const QStringList& form : forms) {
            QVERIFY2(rowOf(form) == QLatin1String("panels.power"), qPrintable(form.join(u' ')));
        }
        for (const char* id : {"quick-settings", "notifications", "appearance"}) {
            const QString panel = QString::fromLatin1(id);
            QCOMPARE(rowOf({call, toggle, panel}), QString(QStringLiteral("panels.") + panel));
        }
        QCOMPARE(rowOf({QStringLiteral("launcher"), QStringLiteral("toggle")}), QStringLiteral("launcher.toggle"));
        // A panel without a row, a page, and the names before panels have none.
        QCOMPARE(rowOf({call, toggle, QStringLiteral("status")}), QString());
        QCOMPARE(rowOf({call, toggle, QStringLiteral("quick-settings"), QStringLiteral("audio")}), QString());
        QCOMPARE(
            rowOf({call, toggle, QStringLiteral("quick-settings"), QStringLiteral("-a"), QStringLiteral("page=audio")}),
            QString());
        QCOMPARE(rowOf({call, toggle}), QString());
        QCOMPARE(rowOf({call, QStringLiteral("panels.hide"), power}), QString());
        QCOMPARE(rowOf({call, QStringLiteral("power.toggle")}), QString());
        QCOMPARE(rowOf({}), QString());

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

        // The lock of the session: from the event at once, and from the status.
        QSignalSpy lockSpy(&ctrl, &PhosphorShellApp::PhosphorLiveController::sessionLockedChanged);
        QVERIFY(!ctrl.sessionLocked());
        sessionTarget.statusMap.insert(QStringLiteral("locked"), true);
        router.broadcastEvent(QStringLiteral("session"), QStringLiteral("lockedChanged"), QJsonArray{true});
        QTRY_VERIFY_WITH_TIMEOUT(ctrl.sessionLocked(), 2000);
        sessionTarget.statusMap.insert(QStringLiteral("locked"), false);
        ctrl.refreshSessionStatus();
        QTRY_VERIFY_WITH_TIMEOUT(!ctrl.sessionLocked(), 2000);
        QCOMPARE(lockSpy.count(), 2);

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
        // The connection ends while the session is locked: the lock stays.
        router.broadcastEvent(QStringLiteral("session"), QStringLiteral("lockedChanged"), QJsonArray{true});
        sessionTarget.statusMap.insert(QStringLiteral("locked"), true);
        QTRY_VERIFY_WITH_TIMEOUT(ctrl.sessionLocked(), 2000);
        router.stop();
        QTRY_VERIFY_WITH_TIMEOUT(!ctrl.connected(), 2000);
        QVERIFY(ctrl.sessionLocked());
        QCOMPARE(logoutFailedSpy.count(), 1);
        QVERIFY(!ctrl.overviewActive());
        QVERIFY(!ctrl.sessionStatusKnown());
        QVERIFY(!ctrl.compositorOwnsSleepLock());
        QVERIFY(ctrl.binds().isEmpty());
        QVERIFY(ctrl.shortcutRows().isEmpty());

        ctrl.stop();
        QVERIFY(!ctrl.sessionLocked());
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

    /// Phosphor refuses the binds and leaves the titles out while the session is locked.
    void startsBehindTheLockScreen()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sockPath = dir.filePath(QStringLiteral("phosphor.sock"));
        PhosphorIpc::IpcRouter router;
        MockWorkspacesTarget wsTarget(&router);
        MockSessionTarget sessionTarget(&router);
        MockBindsTarget bindsTarget(&router);
        QVariantMap window{{QStringLiteral("stableId"), QStringLiteral("w1")},
                           {QStringLiteral("appId"), QStringLiteral("editor")}};
        wsTarget.snapshot = QVariantMap{{QStringLiteral("windows"), QVariantList{window}}};
        bindsTarget.locked = true;
        sessionTarget.statusMap.insert(QStringLiteral("locked"), true);
        bindsTarget.binds = QVariantList{QVariantMap{
            {QStringLiteral("id"), QStringLiteral("close-win")},
            {QStringLiteral("kind"), QStringLiteral("action")},
            {QStringLiteral("trigger"), QStringLiteral("key")},
            {QStringLiteral("combo"), QStringLiteral("Super+q")},
            {QStringLiteral("action"), QStringLiteral("close-window")},
        }};
        QVERIFY(router.registerTarget(QStringLiteral("workspaces"), &wsTarget));
        QVERIFY(router.registerTarget(QStringLiteral("session"), &sessionTarget));
        QVERIFY(router.registerTarget(QStringLiteral("binds"), &bindsTarget));
        QVERIFY(router.start(sockPath));

        PhosphorShellApp::PhosphorLiveController ctrl;
        ctrl.setSocketPathOverride(sockPath);
        QSignalSpy bells(&ctrl, &PhosphorShellApp::PhosphorLiveController::systemBellRequested);
        const auto ring = [&router]() {
            router.broadcastEvent(QStringLiteral("session"), QStringLiteral("systemBell"),
                                  QJsonArray{QJsonObject{{QStringLiteral("windowId"), QStringLiteral("w1")}}});
        };
        const auto titleOfBell = [&bells]() {
            return bells.takeFirst().first().toMap().value(QStringLiteral("title")).toString();
        };
        ctrl.start();
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.windows().size(), 1, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(bindsTarget.listCalls >= 1, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(router.hasSubscribers(QStringLiteral("session"), QStringLiteral("systemBell")), 3000);
        ring();
        QTRY_COMPARE_WITH_TIMEOUT(bells.count(), 1, 3000);
        QCOMPARE(titleOfBell(), QString());
        QVERIFY(ctrl.binds().isEmpty());

        bindsTarget.locked = false;
        sessionTarget.statusMap.insert(QStringLiteral("locked"), false);
        window.insert(QStringLiteral("title"), QStringLiteral("notes.md"));
        wsTarget.snapshot = QVariantMap{{QStringLiteral("windows"), QVariantList{window}}};
        router.broadcastEvent(QStringLiteral("session"), QStringLiteral("lockedChanged"), QJsonArray{false});
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.binds().size(), 1, 3000);
        ctrl.refreshNow();
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.windows().first().toMap().value(QStringLiteral("title")).toString(),
                                  QStringLiteral("notes.md"), 3000);
        ring();
        QTRY_COMPARE_WITH_TIMEOUT(bells.count(), 1, 3000);
        QCOMPARE(titleOfBell(), QStringLiteral("notes.md"));

        // The window list still has the title from before the next lock.
        sessionTarget.statusMap.insert(QStringLiteral("locked"), true);
        router.broadcastEvent(QStringLiteral("session"), QStringLiteral("lockedChanged"), QJsonArray{true});
        ring();
        QTRY_COMPARE_WITH_TIMEOUT(bells.count(), 1, 3000);
        QCOMPARE(titleOfBell(), QString());
        router.stop();
    }

    /// A lock that ends before the outputs show it gives no session.lockedChanged, only the titles of the windows.
    void readsTheBindsAfterALockThatNoOutputShowed()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sockPath = dir.filePath(QStringLiteral("phosphor.sock"));
        PhosphorIpc::IpcRouter router;
        MockWorkspacesTarget wsTarget(&router);
        MockWindowsTarget winTarget(&router);
        MockBindsTarget bindsTarget(&router);
        bindsTarget.locked = true;
        bindsTarget.binds = QVariantList{QVariantMap{
            {QStringLiteral("id"), QStringLiteral("close-win")},
            {QStringLiteral("kind"), QStringLiteral("action")},
            {QStringLiteral("trigger"), QStringLiteral("key")},
            {QStringLiteral("combo"), QStringLiteral("Super+q")},
            {QStringLiteral("action"), QStringLiteral("close-window")},
        }};
        QVERIFY(router.registerTarget(QStringLiteral("workspaces"), &wsTarget));
        QVERIFY(router.registerTarget(QStringLiteral("windows"), &winTarget));
        QVERIFY(router.registerTarget(QStringLiteral("binds"), &bindsTarget));
        QVERIFY(router.start(sockPath));

        PhosphorShellApp::PhosphorLiveController ctrl;
        ctrl.setSocketPathOverride(sockPath);
        ctrl.start();
        QTRY_COMPARE_WITH_TIMEOUT(bindsTarget.listCalls, 1, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(
            router.hasSubscribers(QStringLiteral("windows"), QStringLiteral("windowMetadataChanged")), 3000);
        QVariantMap window{{QStringLiteral("stableId"), QStringLiteral("w1")},
                           {QStringLiteral("appId"), QStringLiteral("editor")}};
        // The event also starts a snapshot, which has the window too.
        wsTarget.snapshot = QVariantMap{{QStringLiteral("windows"), QVariantList{window}}};
        winTarget.broadcastWindowMetadataChanged(window);
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.windows().size(), 1, 3000);
        QCOMPARE(bindsTarget.listCalls, 1);

        bindsTarget.locked = false;
        window.insert(QStringLiteral("title"), QStringLiteral("notes.md"));
        winTarget.broadcastWindowMetadataChanged(window);
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.binds().size(), 1, 3000);
        QCOMPARE(bindsTarget.listCalls, 2);
        router.stop();
    }

    /// The outputs with a fullscreen window come from the snapshot. They are
    /// unknown with a Phosphor that does not send them and with no connection.
    void readsTheOutputsWithAFullscreenWindow()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sockPath = dir.filePath(QStringLiteral("phosphor.sock"));
        PhosphorIpc::IpcRouter router;
        MockWorkspacesTarget wsTarget(&router);
        wsTarget.snapshot = QVariantMap{{QStringLiteral("activeWorkspace"), 1}};
        QVERIFY(router.registerTarget(QStringLiteral("workspaces"), &wsTarget));
        MockWindowsTarget winTarget(&router);
        MockOutputsTarget outputsTarget;
        QVERIFY(router.registerTarget(QStringLiteral("windows"), &winTarget));
        QVERIFY(router.registerTarget(QStringLiteral("outputs"), &outputsTarget));
        QVERIFY(router.start(sockPath));

        PhosphorShellApp::PhosphorLiveController ctrl;
        ctrl.setSocketPathOverride(sockPath);
        QSignalSpy changed(&ctrl, &PhosphorShellApp::PhosphorLiveController::fullscreenOutputsChanged);
        ctrl.start();
        QTRY_VERIFY_WITH_TIMEOUT(ctrl.connected(), 3000);
        ctrl.refreshNow();
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.activeWorkspace(), 1, 2000);
        QVERIFY(!ctrl.fullscreenOutputsKnown());
        QCOMPARE(changed.count(), 0);

        wsTarget.snapshot.insert(QStringLiteral("fullscreenOutputs"), QStringList{});
        ctrl.refreshNow();
        QTRY_VERIFY_WITH_TIMEOUT(ctrl.fullscreenOutputsKnown(), 2000);
        QCOMPARE(ctrl.fullscreenOutputs(), QStringList{});

        wsTarget.snapshot.insert(QStringLiteral("fullscreenOutputs"), QStringList{QStringLiteral("DP-1")});
        ctrl.refreshNow();
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.fullscreenOutputs(), QStringList{QStringLiteral("DP-1")}, 2000);
        QCOMPARE(changed.count(), 2);

        // Each of these events can change the list, with no call from here.
        QStringList next{QStringLiteral("DP-2")};
        for (const auto& [target, event] : {std::pair{QStringLiteral("windows"), QStringLiteral("windowStateChanged")},
                                            std::pair{QStringLiteral("workspaces"), QStringLiteral("workspaceChanged")},
                                            std::pair{QStringLiteral("outputs"), QStringLiteral("outputChanged")}}) {
            next.append(event);
            wsTarget.snapshot.insert(QStringLiteral("fullscreenOutputs"), next);
            router.broadcastEvent(target, event, QJsonArray{QJsonObject{}});
            QTRY_COMPARE_WITH_TIMEOUT(ctrl.fullscreenOutputs(), next, 2000);
        }
        changed.clear();

        router.stop();
        QTRY_VERIFY_WITH_TIMEOUT(!ctrl.fullscreenOutputsKnown(), 3000);
        QCOMPARE(ctrl.fullscreenOutputs(), QStringList{});
        QCOMPARE(changed.count(), 1);
    }

    /// An empty workspace has no focused window, so Phosphor names the output.
    /// An older Phosphor does not, and the focused window counts there.
    void theFocusedOutputIsKnownWithoutAWindow()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sockPath = dir.filePath(QStringLiteral("phosphor.sock"));
        PhosphorIpc::IpcRouter router;
        MockWorkspacesTarget wsTarget(&router);
        const QVariantMap window{{QStringLiteral("stableId"), QStringLiteral("w1")},
                                 {QStringLiteral("output"), QStringLiteral("DP-1")},
                                 {QStringLiteral("focused"), true}};
        wsTarget.snapshot = QVariantMap{{QStringLiteral("windows"), QVariantList{window}}};
        QVERIFY(router.registerTarget(QStringLiteral("workspaces"), &wsTarget));
        QVERIFY(router.start(sockPath));

        PhosphorShellApp::PhosphorLiveController ctrl;
        ctrl.setSocketPathOverride(sockPath);
        QCOMPARE(ctrl.focusedOutput(), QString());
        QSignalSpy changed(&ctrl, &PhosphorShellApp::PhosphorLiveController::activeOutputChanged);
        ctrl.start();
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.focusedOutput(), QStringLiteral("DP-1"), 3000);
        QCOMPARE(changed.count(), 0);

        // The focused window counts, also when its output changes before the next snapshot.
        wsTarget.snapshot = QVariantMap{{QStringLiteral("activeOutput"), QStringLiteral("DP-2")},
                                        {QStringLiteral("windows"), QVariantList{window}}};
        ctrl.refreshNow();
        QTRY_COMPARE_WITH_TIMEOUT(changed.count(), 1, 2000);
        QCOMPARE(ctrl.focusedOutput(), QStringLiteral("DP-1"));

        // The user goes to an empty workspace on the other output.
        wsTarget.snapshot = QVariantMap{{QStringLiteral("activeOutput"), QStringLiteral("DP-2")}};
        ctrl.refreshNow();
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.focusedOutput(), QStringLiteral("DP-2"), 2000);
        QCOMPARE(changed.count(), 1);

        // The pointer goes to an output with an empty workspace. No snapshot comes with it.
        QTRY_VERIFY(router.hasSubscribers(QStringLiteral("workspaces"), QStringLiteral("activeOutputChanged")));
        router.broadcastEvent(QStringLiteral("workspaces"), QStringLiteral("activeOutputChanged"),
                              QJsonArray{QStringLiteral("DP-3")});
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.focusedOutput(), QStringLiteral("DP-3"), 2000);
        QCOMPARE(changed.count(), 2);

        router.stop();
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.focusedOutput(), QString(), 3000);
        QCOMPARE(changed.count(), 3);
    }

    void buildsFrameGeometrySnapshotAndRejectsInvalidGeometry()
    {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();

        const QVariantList windows{
            // Flat Phosphor IPC frame geometry (including negative multi-monitor origin).
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-flat")},
                {QStringLiteral("appId"), QStringLiteral("org.example.term")},
                {QStringLiteral("title"), QStringLiteral("Shell")},
                {QStringLiteral("frameX"), -1920},
                {QStringLiteral("frameY"), 36},
                {QStringLiteral("frameWidth"), 960},
                {QStringLiteral("frameHeight"), 1044},
            },
            // Frame-only window with empty labels must not be dropped.
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-geom-only")},
                {QStringLiteral("frameX"), 1920},
                {QStringLiteral("frameY"), 36},
                {QStringLiteral("frameWidth"), 1280},
                {QStringLiteral("frameHeight"), 1404},
            },
            // Explicit QRectF / QRect / QVariantMap frameGeometry formats.
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-rectf")},
                {QStringLiteral("frameGeometry"), QRectF(10.5, 40.5, 400.0, 300.0)},
            },
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-rect")},
                {QStringLiteral("frameGeometry"), QRect(100, 200, 500, 600)},
            },
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-map")},
                {QStringLiteral("frameGeometry"),
                 QVariantMap{
                     {QStringLiteral("x"), 50},
                     {QStringLiteral("y"), 60},
                     {QStringLiteral("width"), 700},
                     {QStringLiteral("height"), 800},
                 }},
            },
            // Null frameGeometry falls through to valid flat keys.
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-null-fallthrough")},
                {QStringLiteral("frameGeometry"), QVariant()},
                {QStringLiteral("frameX"), 20},
                {QStringLiteral("frameY"), 40},
                {QStringLiteral("frameWidth"), 640},
                {QStringLiteral("frameHeight"), 480},
            },
            // Explicit invalid non-null frameGeometry rejects without falling through to flat keys.
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-explicit-invalid")},
                {QStringLiteral("title"), QStringLiteral("KeepLabel")},
                {QStringLiteral("frameGeometry"), QRectF(0, 0, 0, 100)},
                {QStringLiteral("frameX"), 20},
                {QStringLiteral("frameY"), 40},
                {QStringLiteral("frameWidth"), 640},
                {QStringLiteral("frameHeight"), 480},
            },
            // Zero/negative dimensions omit frame geometry while preserving labels.
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-zero-size")},
                {QStringLiteral("title"), QStringLiteral("Zero")},
                {QStringLiteral("frameX"), 0},
                {QStringLiteral("frameY"), 0},
                {QStringLiteral("frameWidth"), 0},
                {QStringLiteral("frameHeight"), 400},
            },
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-negative-size")},
                {QStringLiteral("title"), QStringLiteral("Negative")},
                {QStringLiteral("frameX"), 0},
                {QStringLiteral("frameY"), 0},
                {QStringLiteral("frameWidth"), 400},
                {QStringLiteral("frameHeight"), -20},
            },
            // Missing flat field omits frame geometry.
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-partial-flat")},
                {QStringLiteral("title"), QStringLiteral("Partial")},
                {QStringLiteral("frameX"), 0},
                {QStringLiteral("frameY"), 36},
                {QStringLiteral("frameWidth"), 960},
            },
            // Non-finite, bool, ULP-collapsed, and overflow values are rejected.
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-nan")},
                {QStringLiteral("frameX"), nan},
                {QStringLiteral("frameY"), 0},
                {QStringLiteral("frameWidth"), 100},
                {QStringLiteral("frameHeight"), 100},
            },
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-inf")},
                {QStringLiteral("frameX"), 0},
                {QStringLiteral("frameY"), 0},
                {QStringLiteral("frameWidth"), inf},
                {QStringLiteral("frameHeight"), 100},
            },
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-bool")},
                {QStringLiteral("title"), QStringLiteral("BoolWidth")},
                {QStringLiteral("frameX"), 0},
                {QStringLiteral("frameY"), 0},
                {QStringLiteral("frameWidth"), true},
                {QStringLiteral("frameHeight"), 100},
            },
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-ulp")},
                {QStringLiteral("frameX"), 1000.0},
                {QStringLiteral("frameY"), 100.0},
                {QStringLiteral("frameWidth"), 1e-20},
                {QStringLiteral("frameHeight"), 500.0},
            },
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-overflow")},
                {QStringLiteral("frameX"), 1e308},
                {QStringLiteral("frameY"), 0.0},
                {QStringLiteral("frameWidth"), 1e308},
                {QStringLiteral("frameHeight"), 100.0},
            },
            // Content-only x/y/width/height without frame* keys does not synthesize frame geometry.
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-content-only")},
                {QStringLiteral("title"), QStringLiteral("ContentOnly")},
                {QStringLiteral("x"), 0},
                {QStringLiteral("y"), 72},
                {QStringLiteral("width"), 960},
                {QStringLiteral("height"), 1008},
            },
            // Unmapped views are omitted from PlacementMap metadata snapshots.
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-unmapped")},
                {QStringLiteral("appId"), QStringLiteral("org.example.hidden")},
                {QStringLiteral("title"), QStringLiteral("Hidden")},
                {QStringLiteral("mapped"), false},
                {QStringLiteral("frameX"), 0},
                {QStringLiteral("frameY"), 36},
                {QStringLiteral("frameWidth"), 640},
                {QStringLiteral("frameHeight"), 480},
            },
            // Explicitly mapped views remain included.
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-mapped")},
                {QStringLiteral("appId"), QStringLiteral("org.example.visible")},
                {QStringLiteral("title"), QStringLiteral("Visible")},
                {QStringLiteral("mapped"), true},
                {QStringLiteral("frameX"), 10},
                {QStringLiteral("frameY"), 20},
                {QStringLiteral("frameWidth"), 300},
                {QStringLiteral("frameHeight"), 200},
            },
        };

        const QVariantList snapshot = PhosphorShellApp::PhosphorLiveController::buildWindowMetadataSnapshot(windows);
        PhosphorShell::PlacementMap map;
        map.setWindowMetadataSnapshot(snapshot);
        const auto meta = map.windowMetadata();

        QCOMPARE(meta.value(QStringLiteral("org.example.term|win-flat")).frameGeometry, QRectF(-1920, 36, 960, 1044));
        QCOMPARE(meta.value(QStringLiteral("win-flat")).frameGeometry, QRectF(-1920, 36, 960, 1044));
        QCOMPARE(meta.value(QStringLiteral("win-geom-only")).frameGeometry, QRectF(1920, 36, 1280, 1404));
        QCOMPARE(meta.value(QStringLiteral("win-rectf")).frameGeometry, QRectF(10.5, 40.5, 400.0, 300.0));
        QCOMPARE(meta.value(QStringLiteral("win-rect")).frameGeometry, QRectF(100, 200, 500, 600));
        QCOMPARE(meta.value(QStringLiteral("win-map")).frameGeometry, QRectF(50, 60, 700, 800));
        QCOMPARE(meta.value(QStringLiteral("win-null-fallthrough")).frameGeometry, QRectF(20, 40, 640, 480));

        QCOMPARE(meta.value(QStringLiteral("win-explicit-invalid")).title, QStringLiteral("KeepLabel"));
        QVERIFY(meta.value(QStringLiteral("win-explicit-invalid")).frameGeometry.isNull());
        QCOMPARE(meta.value(QStringLiteral("win-zero-size")).title, QStringLiteral("Zero"));
        QVERIFY(meta.value(QStringLiteral("win-zero-size")).frameGeometry.isNull());
        QCOMPARE(meta.value(QStringLiteral("win-negative-size")).title, QStringLiteral("Negative"));
        QVERIFY(meta.value(QStringLiteral("win-negative-size")).frameGeometry.isNull());
        QCOMPARE(meta.value(QStringLiteral("win-partial-flat")).title, QStringLiteral("Partial"));
        QVERIFY(meta.value(QStringLiteral("win-partial-flat")).frameGeometry.isNull());
        QCOMPARE(meta.value(QStringLiteral("win-bool")).title, QStringLiteral("BoolWidth"));
        QVERIFY(meta.value(QStringLiteral("win-bool")).frameGeometry.isNull());
        QCOMPARE(meta.value(QStringLiteral("win-content-only")).title, QStringLiteral("ContentOnly"));
        QVERIFY(meta.value(QStringLiteral("win-content-only")).frameGeometry.isNull());

        QVERIFY(!meta.contains(QStringLiteral("win-nan")));
        QVERIFY(!meta.contains(QStringLiteral("win-inf")));
        QVERIFY(!meta.contains(QStringLiteral("win-ulp")));
        QVERIFY(!meta.contains(QStringLiteral("win-overflow")));
        QVERIFY(!meta.contains(QStringLiteral("win-unmapped")));
        QVERIFY(!meta.contains(QStringLiteral("org.example.hidden|win-unmapped")));
        QCOMPARE(meta.value(QStringLiteral("org.example.visible|win-mapped")).frameGeometry, QRectF(10, 20, 300, 200));
        QCOMPARE(meta.value(QStringLiteral("win-mapped")).title, QStringLiteral("Visible"));
    }

    void tellsPlacementMapsWhichWindowHasTheFocus()
    {
        // The placement service has no focused window for a snapping screen, so each id of a window tells it.
        const QVariantList windows{
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-1")},
                {QStringLiteral("appId"), QStringLiteral("org.example.editor")},
                {QStringLiteral("focused"), false},
            },
            QVariantMap{
                {QStringLiteral("stableId"), QStringLiteral("win-2")},
                {QStringLiteral("appId"), QStringLiteral("org.example.browser")},
                {QStringLiteral("focused"), true},
            },
        };
        QStringList focused;
        QStringList others;
        const QVariantList snapshot = PhosphorShellApp::PhosphorLiveController::buildWindowMetadataSnapshot(windows);
        for (const QVariant& item : snapshot) {
            const QVariantMap entry = item.toMap();
            QVERIFY(entry.contains(QStringLiteral("focused")));
            (entry.value(QStringLiteral("focused")).toBool() ? focused : others)
                .append(entry.value(QStringLiteral("windowId")).toString());
        }
        focused.sort();
        others.sort();
        QCOMPARE(focused, (QStringList{QStringLiteral("org.example.browser|win-2"), QStringLiteral("win-2")}));
        QCOMPARE(others, (QStringList{QStringLiteral("org.example.editor|win-1"), QStringLiteral("win-1")}));

        // A focused window with no app and no title yet is not left out.
        const QVariantList unnamed = PhosphorShellApp::PhosphorLiveController::buildWindowMetadataSnapshot(
            {QVariantMap{{QStringLiteral("stableId"), QStringLiteral("win-3")}, {QStringLiteral("focused"), true}}});
        QCOMPARE(unnamed.size(), 1);
        QVERIFY(unnamed.constFirst().toMap().value(QStringLiteral("focused")).toBool());
    }

    void forwardsInactiveDesktopFrameGeometryToPlacementMap()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString sockPath = dir.filePath(QStringLiteral("frame-geom.sock"));

        PhosphorIpc::IpcRouter router;
        MockWorkspacesTarget wsTarget(&router);
        MockWindowsTarget winTarget(&router);

        // Workspace 1 is active, and workspace 2 is inactive.
        // DP-1 holds three tiled windows, and DP-2 holds two scrolling windows.
        const QVariantMap inactiveLeft{
            {QStringLiteral("id"), QStringLiteral("10")},
            {QStringLiteral("stableId"), QStringLiteral("ws2-left")},
            {QStringLiteral("foreignToplevelId"), QStringLiteral("ft-10")},
            {QStringLiteral("appId"), QStringLiteral("org.example.code")},
            {QStringLiteral("title"), QStringLiteral("Editor")},
            {QStringLiteral("output"), QStringLiteral("DP-1")},
            {QStringLiteral("workspace"), 2},
            {QStringLiteral("x"), 0},
            {QStringLiteral("y"), 72},
            {QStringLiteral("width"), 960},
            {QStringLiteral("height"), 1008},
            {QStringLiteral("frameX"), 0},
            {QStringLiteral("frameY"), 36},
            {QStringLiteral("frameWidth"), 960},
            {QStringLiteral("frameHeight"), 1044},
        };
        const QVariantMap inactiveTopRight{
            {QStringLiteral("id"), QStringLiteral("11")},
            {QStringLiteral("stableId"), QStringLiteral("ws2-tr")},
            {QStringLiteral("foreignToplevelId"), QStringLiteral("ft-11")},
            {QStringLiteral("appId"), QStringLiteral("org.example.term")},
            {QStringLiteral("title"), QStringLiteral("Terminal")},
            {QStringLiteral("output"), QStringLiteral("DP-1")},
            {QStringLiteral("workspace"), 2},
            {QStringLiteral("frameX"), 960},
            {QStringLiteral("frameY"), 36},
            {QStringLiteral("frameWidth"), 960},
            {QStringLiteral("frameHeight"), 522},
        };
        const QVariantMap inactiveBottomRight{
            {QStringLiteral("id"), QStringLiteral("12")},
            {QStringLiteral("stableId"), QStringLiteral("ws2-br")},
            {QStringLiteral("foreignToplevelId"), QStringLiteral("ft-12")},
            {QStringLiteral("appId"), QStringLiteral("org.example.logs")},
            {QStringLiteral("title"), QStringLiteral("Logs")},
            {QStringLiteral("output"), QStringLiteral("DP-1")},
            {QStringLiteral("workspace"), 2},
            {QStringLiteral("frameX"), 960},
            {QStringLiteral("frameY"), 558},
            {QStringLiteral("frameWidth"), 960},
            {QStringLiteral("frameHeight"), 522},
        };
        const QVariantMap secondaryVisible{
            {QStringLiteral("id"), QStringLiteral("13")},
            {QStringLiteral("stableId"), QStringLiteral("ws2-sec-vis")},
            {QStringLiteral("appId"), QStringLiteral("org.example.chat")},
            {QStringLiteral("title"), QStringLiteral("Chat")},
            {QStringLiteral("output"), QStringLiteral("DP-2")},
            {QStringLiteral("workspace"), 2},
            {QStringLiteral("frameX"), 1920},
            {QStringLiteral("frameY"), 36},
            {QStringLiteral("frameWidth"), 1280},
            {QStringLiteral("frameHeight"), 1404},
        };
        const QVariantMap secondaryOffscreen{
            {QStringLiteral("id"), QStringLiteral("14")},
            {QStringLiteral("stableId"), QStringLiteral("ws2-sec-off")},
            {QStringLiteral("appId"), QStringLiteral("org.example.mail")},
            {QStringLiteral("title"), QStringLiteral("Mail")},
            {QStringLiteral("output"), QStringLiteral("DP-2")},
            {QStringLiteral("workspace"), 2},
            {QStringLiteral("frameX"), 4480},
            {QStringLiteral("frameY"), 36},
            {QStringLiteral("frameWidth"), 1280},
            {QStringLiteral("frameHeight"), 1404},
        };

        wsTarget.snapshot = QVariantMap{
            {QStringLiteral("activeWorkspace"), 1},
            {QStringLiteral("windows"),
             QVariantList{inactiveLeft, inactiveTopRight, inactiveBottomRight, secondaryVisible, secondaryOffscreen}},
        };

        QVERIFY(router.registerTarget(QStringLiteral("workspaces"), &wsTarget));
        QVERIFY(router.registerTarget(QStringLiteral("windows"), &winTarget));
        QVERIFY(router.start(sockPath));

        PhosphorShell::PlacementMap map;
        PhosphorShellApp::PhosphorLiveController ctrl;
        ctrl.setSocketPathOverride(sockPath);
        ctrl.attachPlacementMap(&map);
        ctrl.start();

        QTRY_VERIFY_WITH_TIMEOUT(ctrl.connected(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(ctrl.hasSnapshot(), 2000);
        QTRY_COMPARE_WITH_TIMEOUT(map.windowMetadata().value(QStringLiteral("org.example.code|ws2-left")).frameGeometry,
                                  QRectF(0, 36, 960, 1044), 2000);

        // Verify primary monitor inactive-desktop tiling projection matches normalized work-area geometry.
        const QRect dp1WorkArea(0, 36, 1920, 1044);
        const QStringList dp1Ids{
            QStringLiteral("org.example.code|ws2-left"),
            QStringLiteral("org.example.term|ws2-tr"),
            QStringLiteral("org.example.logs|ws2-br"),
        };
        const auto dp1Parse =
            PhosphorShell::PlacementMapParser::parseDesktopWindows(dp1Ids, map.windowMetadata(), dp1WorkArea);
        QVERIFY(dp1Parse.usedFrameGeometry);
        QCOMPARE(dp1Parse.cells.size(), 3);
        QCOMPARE(dp1Parse.cells[0].rect, QRectF(0.0, 0.0, 0.5, 1.0));
        QCOMPARE(dp1Parse.cells[1].rect, QRectF(0.5, 0.0, 0.5, 0.5));
        QCOMPARE(dp1Parse.cells[2].rect, QRectF(0.5, 0.5, 0.5, 0.5));

        // Verify secondary monitor global-logical projection and scrolling offscreen overflow.
        const QRect dp2WorkArea(1920, 36, 2560, 1404);
        const QStringList dp2Ids{
            QStringLiteral("org.example.chat|ws2-sec-vis"),
            QStringLiteral("org.example.mail|ws2-sec-off"),
        };
        const auto dp2Parse =
            PhosphorShell::PlacementMapParser::parseDesktopWindows(dp2Ids, map.windowMetadata(), dp2WorkArea);
        QVERIFY(dp2Parse.usedFrameGeometry);
        QCOMPARE(dp2Parse.cells.size(), 1);
        QCOMPARE(dp2Parse.cells[0].rect, QRectF(0.0, 0.0, 0.5, 1.0));
        QCOMPARE(dp2Parse.windows.size(), 2);
        QVERIFY(dp2Parse.windows[1].offscreen);
        QCOMPARE(dp2Parse.overflowLeft, 0);
        QCOMPARE(dp2Parse.overflowRight, 1);

        // Late-attached PlacementMap receives frame geometry immediately.
        PhosphorShell::PlacementMap lateMap;
        ctrl.attachPlacementMap(&lateMap);
        QCOMPARE(lateMap.windowMetadata().value(QStringLiteral("org.example.code|ws2-left")).frameGeometry,
                 QRectF(0, 36, 960, 1044));
        ctrl.detachPlacementMap(&lateMap);
        QVERIFY(lateMap.windowMetadata().isEmpty());

        // Keep snapshot refreshes failing across the entire inline-event sequence so a
        // coalesced 16 ms refresh cannot mask inline event bugs under load.
        wsTarget.failSnapshots = true;

        // Partial non-geometry windowMetadataChanged preserves existing frameGeometry.
        const QVariantMap partialRename{
            {QStringLiteral("stableId"), QStringLiteral("ws2-left")},
            {QStringLiteral("title"), QStringLiteral("Renamed Editor")},
        };
        winTarget.broadcastWindowMetadataChanged(partialRename);
        QTRY_COMPARE_WITH_TIMEOUT(map.windowMetadata().value(QStringLiteral("org.example.code|ws2-left")).title,
                                  QStringLiteral("Renamed Editor"), 2000);
        QCOMPARE(map.windowMetadata().value(QStringLiteral("org.example.code|ws2-left")).frameGeometry,
                 QRectF(0, 36, 960, 1044));

        // Let the metadata refresh timer settle before measuring pure-geometry fast path churn.
        QTest::qWait(50);

        // Pure windowGeometryChanged (even with extra describeView keys) updates PlacementMap
        // in place without scheduling snapshot refreshes or emitting windowsChanged/snapshotChanged.
        const int snapshotCallsBeforeGeom = wsTarget.snapshotCalls;
        QSignalSpy windowsSpy(&ctrl, &PhosphorShellApp::PhosphorLiveController::windowsChanged);
        QSignalSpy snapshotSpy(&ctrl, &PhosphorShellApp::PhosphorLiveController::snapshotChanged);
        QSignalSpy settledSpy(&ctrl, &PhosphorShellApp::PhosphorLiveController::windowFramesSettled);

        QVariantMap resizedLeft = inactiveLeft;
        resizedLeft.insert(QStringLiteral("title"), QStringLiteral("Renamed Editor"));
        resizedLeft.insert(QStringLiteral("mapped"), true);
        resizedLeft.insert(QStringLiteral("maximized"), false);
        resizedLeft.insert(QStringLiteral("workspaceUuid"), QStringLiteral("ws-2-uuid"));
        for (const int step : {1100, 1250, 1440}) {
            resizedLeft.insert(QStringLiteral("frameWidth"), step);
            winTarget.broadcastWindowGeometryChanged(resizedLeft);
        }
        QTRY_COMPARE_WITH_TIMEOUT(map.windowMetadata().value(QStringLiteral("org.example.code|ws2-left")).frameGeometry,
                                  QRectF(0, 36, 1440, 1044), 2000);
        QCOMPARE(map.windowMetadata().value(QStringLiteral("ws2-left")).frameGeometry, QRectF(0, 36, 1440, 1044));
        QTest::qWait(50);
        QCOMPARE(wsTarget.snapshotCalls, snapshotCallsBeforeGeom);
        QCOMPARE(windowsSpy.count(), 0);
        QCOMPARE(snapshotSpy.count(), 0);
        // The end of the resize is one signal, and the list has the new frame.
        QTRY_COMPARE_WITH_TIMEOUT(settledSpy.count(), 1, 2000);
        QCOMPARE(windowsSpy.count(), 0);
        const QVariantList settledWindows = ctrl.windows();
        QVERIFY(std::any_of(settledWindows.cbegin(), settledWindows.cend(), [](const QVariant& entry) {
            const QVariantMap window = entry.toMap();
            return window.value(QStringLiteral("stableId")).toString() == QLatin1String("ws2-left")
                && window.value(QStringLiteral("frameWidth")).toInt() == 1440;
        }));
        QTest::qWait(200);
        QCOMPARE(settledSpy.count(), 1);

        // Flat-key update replaces a prior explicit frameGeometry key without shadowing.
        const QVariantMap rectWin{
            {QStringLiteral("id"), QStringLiteral("15")},
            {QStringLiteral("stableId"), QStringLiteral("ws2-fg")},
            {QStringLiteral("appId"), QStringLiteral("org.example.fg")},
            {QStringLiteral("title"), QStringLiteral("RectWin")},
            {QStringLiteral("output"), QStringLiteral("DP-1")},
            {QStringLiteral("workspace"), 2},
            {QStringLiteral("frameGeometry"),
             QVariantMap{
                 {QStringLiteral("x"), 10},
                 {QStringLiteral("y"), 40},
                 {QStringLiteral("width"), 500},
                 {QStringLiteral("height"), 400},
             }},
        };
        winTarget.broadcastWindowOpened(rectWin);
        QTRY_COMPARE_WITH_TIMEOUT(map.windowMetadata().value(QStringLiteral("org.example.fg|ws2-fg")).frameGeometry,
                                  QRectF(10, 40, 500, 400), 2000);
        const QVariantMap flatReplace{
            {QStringLiteral("stableId"), QStringLiteral("ws2-fg")},
            {QStringLiteral("frameX"), 100},
            {QStringLiteral("frameY"), 50},
            {QStringLiteral("frameWidth"), 800},
            {QStringLiteral("frameHeight"), 600},
        };
        winTarget.broadcastWindowGeometryChanged(flatReplace);
        QTRY_COMPARE_WITH_TIMEOUT(map.windowMetadata().value(QStringLiteral("org.example.fg|ws2-fg")).frameGeometry,
                                  QRectF(100, 50, 800, 600), 2000);

        // Live windowStateChanged also upserts updated frameGeometry inline.
        QVariantMap stateChangedLeft = resizedLeft;
        stateChangedLeft.insert(QStringLiteral("frameWidth"), 1920);
        winTarget.broadcastWindowStateChanged(stateChangedLeft);
        QTRY_COMPARE_WITH_TIMEOUT(map.windowMetadata().value(QStringLiteral("org.example.code|ws2-left")).frameGeometry,
                                  QRectF(0, 36, 1920, 1044), 2000);

        // Invalidating frame geometry clears frameGeometry while keeping labels and falls back to stackedColumns().
        const QVariantMap clearedLeft{
            {QStringLiteral("stableId"), QStringLiteral("ws2-left")},
            {QStringLiteral("frameWidth"), 0},
            {QStringLiteral("frameHeight"), 0},
        };
        winTarget.broadcastWindowGeometryChanged(clearedLeft);
        QTRY_VERIFY_WITH_TIMEOUT(
            map.windowMetadata().value(QStringLiteral("org.example.code|ws2-left")).frameGeometry.isNull(), 2000);
        QCOMPARE(map.windowMetadata().value(QStringLiteral("org.example.code|ws2-left")).title,
                 QStringLiteral("Renamed Editor"));
        const auto fallbackParse = PhosphorShell::PlacementMapParser::parseDesktopWindows(
            QStringList{QStringLiteral("org.example.code|ws2-left")}, map.windowMetadata(), dp1WorkArea);
        QVERIFY(!fallbackParse.usedFrameGeometry);
        QCOMPARE(fallbackParse.cells.size(), 1);
        QCOMPARE(fallbackParse.cells[0].rect, QRectF(0.0, 0.0, 1.0, 1.0));

        // Marking a window unmapped removes it from PlacementMap metadata.
        const QVariantMap unmappedFg{
            {QStringLiteral("stableId"), QStringLiteral("ws2-fg")},
            {QStringLiteral("mapped"), false},
        };
        winTarget.broadcastWindowStateChanged(unmappedFg);
        QTRY_VERIFY_WITH_TIMEOUT(!map.windowMetadata().contains(QStringLiteral("org.example.fg|ws2-fg")), 2000);
        QVERIFY(!map.windowMetadata().contains(QStringLiteral("ws2-fg")));

        // Output crossing on windowGeometryChanged is not a pure geometry update and triggers refresh + signals.
        wsTarget.failSnapshots = false;
        const int snapshotCallsBeforeCrossing = wsTarget.snapshotCalls;
        QSignalSpy crossingWinSpy(&ctrl, &PhosphorShellApp::PhosphorLiveController::windowsChanged);
        const QVariantMap movedOutput{
            {QStringLiteral("stableId"), QStringLiteral("ws2-tr")},
            {QStringLiteral("output"), QStringLiteral("DP-2")},
            {QStringLiteral("frameX"), 1920},
            {QStringLiteral("frameY"), 36},
            {QStringLiteral("frameWidth"), 1280},
            {QStringLiteral("frameHeight"), 1404},
        };
        winTarget.broadcastWindowGeometryChanged(movedOutput);
        QTRY_VERIFY_WITH_TIMEOUT(crossingWinSpy.count() >= 1, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(wsTarget.snapshotCalls > snapshotCallsBeforeCrossing, 2000);

        // Compositor disconnect clears frame geometry on attached PlacementMaps.
        router.stop();
        QTRY_VERIFY_WITH_TIMEOUT(!ctrl.connected(), 2000);
        QVERIFY(map.windowMetadata().isEmpty());

        ctrl.stop();
    }

    void arbitraryPlacementModesFlowThroughControllerAndPlacementMap()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString compositorSock = dir.filePath(QStringLiteral("phosphor-modes.sock"));
        const QString placementSock = dir.filePath(QStringLiteral("placement-modes.sock"));

        // Verify buildShortcutRowsFromBinds preserves explicit canonical modeIds and defaults omitted mode to general.
        const QVariantList sampleBinds{
            QVariantMap{
                {QStringLiteral("id"), QStringLiteral("monocle-cycle")},
                {QStringLiteral("kind"), QStringLiteral("action")},
                {QStringLiteral("trigger"), QStringLiteral("key")},
                {QStringLiteral("combo"), QStringLiteral("Super+m")},
                {QStringLiteral("action"), QStringLiteral("monocle-cycle")},
                {QStringLiteral("mode"), QStringLiteral("monocle")},
            },
            QVariantMap{
                {QStringLiteral("id"), QStringLiteral("autotile-retile")},
                {QStringLiteral("kind"), QStringLiteral("action")},
                {QStringLiteral("trigger"), QStringLiteral("key")},
                {QStringLiteral("combo"), QStringLiteral("Super+r")},
                {QStringLiteral("action"), QStringLiteral("autotile-retile")},
                {QStringLiteral("mode"), QStringLiteral("autotile")},
            },
            QVariantMap{
                {QStringLiteral("id"), QStringLiteral("plain-action")},
                {QStringLiteral("kind"), QStringLiteral("action")},
                {QStringLiteral("trigger"), QStringLiteral("key")},
                {QStringLiteral("combo"), QStringLiteral("Super+g")},
                {QStringLiteral("action"), QStringLiteral("plain-action")},
            },
        };
        const QVariantList builtRows =
            PhosphorShellApp::PhosphorLiveController::buildShortcutRowsFromBinds(sampleBinds);
        QCOMPARE(builtRows.size(), 3);
        QCOMPARE(builtRows[0].toMap().value(QStringLiteral("mode")).toString(), QStringLiteral("monocle"));
        QCOMPARE(builtRows[1].toMap().value(QStringLiteral("mode")).toString(), QStringLiteral("autotile"));
        QCOMPARE(builtRows[2].toMap().value(QStringLiteral("mode")).toString(), QStringLiteral("general"));

        // Verify normalization, alias mapping, reserved-scope rejection, and non-string fallback.
        const auto makeModeBind = [](const QString& action, const QVariant& mode) {
            return QVariantMap{
                {QStringLiteral("id"), action},
                {QStringLiteral("kind"), QStringLiteral("action")},
                {QStringLiteral("trigger"), QStringLiteral("key")},
                {QStringLiteral("combo"), QStringLiteral("Super+x")},
                {QStringLiteral("action"), action},
                {QStringLiteral("mode"), mode},
            };
        };
        const QVariantList edgeCaseBinds{
            makeModeBind(QStringLiteral("padded-monocle"), QStringLiteral("  Monocle  ")),
            makeModeBind(QStringLiteral("tiling-alias"), QStringLiteral("tiling")),
            makeModeBind(QStringLiteral("whitespace-only"), QStringLiteral("   ")),
            makeModeBind(QStringLiteral("bad-underscore"), QStringLiteral("bad_mode")),
            makeModeBind(QStringLiteral("leading-dash"), QStringLiteral("-bad")),
            makeModeBind(QStringLiteral("inner-space"), QStringLiteral("foo bar")),
            makeModeBind(QStringLiteral("off-mode"), QStringLiteral("off")),
            makeModeBind(QStringLiteral("none-mode"), QStringLiteral("none")),
            makeModeBind(QStringLiteral("reserved-shell"), QStringLiteral("shell")),
            makeModeBind(QStringLiteral("bool-mode"), QVariant(true)),
            makeModeBind(QStringLiteral("int-mode"), QVariant(42)),
        };
        const QVariantList edgeRows =
            PhosphorShellApp::PhosphorLiveController::buildShortcutRowsFromBinds(edgeCaseBinds);
        QCOMPARE(edgeRows.size(), 11);
        QCOMPARE(edgeRows[0].toMap().value(QStringLiteral("mode")).toString(), QStringLiteral("monocle"));
        QCOMPARE(edgeRows[1].toMap().value(QStringLiteral("mode")).toString(), QStringLiteral("autotile"));
        for (int i = 2; i < edgeRows.size(); ++i) {
            QCOMPARE(edgeRows[i].toMap().value(QStringLiteral("mode")).toString(), QStringLiteral("general"));
        }

        PhosphorIpc::IpcRouter compositorRouter;
        MockWorkspacesTarget wsTarget(&compositorRouter);
        MockWindowsTarget winTarget(&compositorRouter);
        MockBindsTarget bindsTarget(&compositorRouter);

        wsTarget.snapshot = QVariantMap{
            {QStringLiteral("activeWorkspace"), 4},
            {QStringLiteral("workspaces"),
             QVariantList{
                 QVariantMap{{QStringLiteral("number"), 1},
                             {QStringLiteral("name"), QStringLiteral("One")},
                             {QStringLiteral("active"), false},
                             {QStringLiteral("layoutMode"), QStringLiteral("snapping")}},
                 QVariantMap{{QStringLiteral("number"), 2},
                             {QStringLiteral("name"), QStringLiteral("Two")},
                             {QStringLiteral("active"), false},
                             {QStringLiteral("layoutMode"), QStringLiteral("autotile")}},
                 QVariantMap{{QStringLiteral("number"), 3},
                             {QStringLiteral("name"), QStringLiteral("Three")},
                             {QStringLiteral("active"), false},
                             {QStringLiteral("layoutMode"), QStringLiteral("scrolling")}},
                 QVariantMap{{QStringLiteral("number"), 4},
                             {QStringLiteral("name"), QStringLiteral("Focus")},
                             {QStringLiteral("active"), true},
                             {QStringLiteral("layoutMode"), QStringLiteral("monocle")}},
                 QVariantMap{{QStringLiteral("number"), 5},
                             {QStringLiteral("name"), QStringLiteral("Free")},
                             {QStringLiteral("active"), false},
                             {QStringLiteral("layoutMode"), QString()}},
             }},
            {QStringLiteral("windows"),
             QVariantList{
                 QVariantMap{{QStringLiteral("stableId"), QStringLiteral("mono-win-1")},
                             {QStringLiteral("appId"), QStringLiteral("org.example.reader")},
                             {QStringLiteral("title"), QStringLiteral("Manual")},
                             {QStringLiteral("iconName"), QStringLiteral("accessories-text-editor")},
                             {QStringLiteral("focused"), true},
                             {QStringLiteral("frameX"), 0},
                             {QStringLiteral("frameY"), 36},
                             {QStringLiteral("frameWidth"), 1920},
                             {QStringLiteral("frameHeight"), 1044}},
             }},
        };
        bindsTarget.binds = sampleBinds;

        QVERIFY(compositorRouter.registerTarget(QStringLiteral("workspaces"), &wsTarget));
        QVERIFY(compositorRouter.registerTarget(QStringLiteral("windows"), &winTarget));
        QVERIFY(compositorRouter.registerTarget(QStringLiteral("binds"), &bindsTarget));
        QVERIFY(compositorRouter.start(compositorSock));

        FakePlacementModesHost placementHost;

        const QString output = QStringLiteral("DP-1");
        placementHost.screens.screens = QJsonArray{
            QJsonObject{
                {QStringLiteral("screen"), output},
                {QStringLiteral("output"), output},
                {QStringLiteral("geometry"),
                 QJsonObject{{QStringLiteral("x"), 0},
                             {QStringLiteral("y"), 0},
                             {QStringLiteral("width"), 1920},
                             {QStringLiteral("height"), 1080}}},
                {QStringLiteral("availableGeometry"),
                 QJsonObject{{QStringLiteral("x"), 0},
                             {QStringLiteral("y"), 36},
                             {QStringLiteral("width"), 1920},
                             {QStringLiteral("height"), 1044}}},
                {QStringLiteral("pixelSize"),
                 QJsonObject{{QStringLiteral("width"), 1920}, {QStringLiteral("height"), 1080}}},
            },
        };
        placementHost.assignments.stateRows = QJsonArray{
            QJsonObject{{QStringLiteral("screen"), output},
                        {QStringLiteral("mode"), QStringLiteral("monocle")},
                        {QStringLiteral("desktop"), 1},
                        {QStringLiteral("layoutsAvailable"), true}},
        };
        placementHost.modes.modes = QJsonArray{
            placementModeObject(QStringLiteral("snapping"), QStringLiteral("Snapping"),
                                QStringLiteral("view-grid-symbolic"), 10, {}),
            placementModeObject(QStringLiteral("autotile"), QStringLiteral("Autotile"),
                                QStringLiteral("view-split-left-right"), 20, {}),
            placementModeObject(QStringLiteral("scrolling"), QStringLiteral("Scrolling"), QStringLiteral("view-column"),
                                30, {}),
            placementModeObject(QStringLiteral("monocle"), QStringLiteral("Monocle"), QStringLiteral("view-fullscreen"),
                                40, {output}),
        };

        QVERIFY(placementHost.start(placementSock));

        PhosphorShell::PlacementMap map(nullptr, nullptr, placementSock);
        auto* screen = map.forScreen(output);
        QVERIFY(screen != nullptr);

        PhosphorShellApp::PhosphorLiveController ctrl;
        ctrl.setSocketPathOverride(compositorSock);
        ctrl.attachPlacementMap(&map);
        QSignalSpy wsSpy(&ctrl, &PhosphorShellApp::PhosphorLiveController::workspacesChanged);
        ctrl.start();

        QTRY_VERIFY_WITH_TIMEOUT(ctrl.connected() && ctrl.hasSnapshot(), 2000);
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.activeLayoutMode(), QStringLiteral("monocle"), 2000);
        QCOMPARE(ctrl.workspaces().size(), 5);
        QCOMPARE(ctrl.workspaces()[0].toMap().value(QStringLiteral("layoutMode")).toString(),
                 QStringLiteral("snapping"));
        QCOMPARE(ctrl.workspaces()[1].toMap().value(QStringLiteral("layoutMode")).toString(),
                 QStringLiteral("autotile"));
        QCOMPARE(ctrl.workspaces()[2].toMap().value(QStringLiteral("layoutMode")).toString(),
                 QStringLiteral("scrolling"));
        QCOMPARE(ctrl.workspaces()[3].toMap().value(QStringLiteral("layoutMode")).toString(),
                 QStringLiteral("monocle"));
        QCOMPARE(ctrl.workspaces()[4].toMap().value(QStringLiteral("layoutMode")).toString(), QString());

        // Switching the active workspace to modeless ("") passes empty string cleanly without coercion.
        const int wsSigBeforeModeless = wsSpy.count();
        const QVariantList modelessWorkspaces{
            QVariantMap{{QStringLiteral("number"), 1},
                        {QStringLiteral("active"), true},
                        {QStringLiteral("layoutMode"), QStringLiteral("snapping")}},
            QVariantMap{{QStringLiteral("number"), 4},
                        {QStringLiteral("active"), true},
                        {QStringLiteral("layoutMode"), QString()}},
        };
        wsTarget.snapshot.insert(QStringLiteral("workspaces"), modelessWorkspaces);
        wsTarget.broadcastWorkspacesUpdated(modelessWorkspaces);
        QTRY_VERIFY_WITH_TIMEOUT(wsSpy.count() > wsSigBeforeModeless, 2000);
        QCOMPARE(ctrl.activeLayoutMode(), QString());

        // Switching back to "monocle" via workspacesUpdated restores activeLayoutMode verbatim.
        const QVariantList monocleWorkspaces{
            QVariantMap{{QStringLiteral("number"), 4},
                        {QStringLiteral("active"), true},
                        {QStringLiteral("layoutMode"), QStringLiteral("monocle")}},
        };
        wsTarget.snapshot.insert(QStringLiteral("workspaces"), monocleWorkspaces);
        wsTarget.broadcastWorkspacesUpdated(monocleWorkspaces);
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.activeLayoutMode(), QStringLiteral("monocle"), 2000);

        // mergeShortcutCatalog keeps custom "monocle" rows from both Placement daemon and compositor binds.
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.shortcutRows().size(), 3, 2000);
        const QVariantList daemonRows{
            QVariantMap{{QStringLiteral("id"), QStringLiteral("monocle_toggle_stack")},
                        {QStringLiteral("mode"), QStringLiteral("monocle")},
                        {QStringLiteral("triggers"), QStringList{QStringLiteral("Meta+Shift+M")}}},
        };
        const QVariantList merged = ctrl.mergeShortcutCatalog(daemonRows);
        QCOMPARE(merged.size(), 4);
        QCOMPARE(merged[0].toMap().value(QStringLiteral("id")).toString(), QStringLiteral("monocle_toggle_stack"));
        QCOMPARE(merged[0].toMap().value(QStringLiteral("mode")).toString(), QStringLiteral("monocle"));
        QCOMPARE(merged[1].toMap().value(QStringLiteral("id")).toString(), QStringLiteral("compositor:monocle-cycle"));
        QCOMPARE(merged[1].toMap().value(QStringLiteral("mode")).toString(), QStringLiteral("monocle"));

        // PlacementMap discovers the 4th "monocle" mode and receives live window metadata from PhosphorLiveController.
        QTRY_VERIFY_WITH_TIMEOUT(map.modesKnown(), 2000);
        QCOMPARE(map.availableModes().size(), 4);
        QTRY_COMPARE_WITH_TIMEOUT(screen->modeId(), QStringLiteral("monocle"), 2000);
        QCOMPARE(screen->modeDescriptor().value(QStringLiteral("name")).toString(), QStringLiteral("Monocle"));
        QCOMPARE(screen->modeDescriptor().value(QStringLiteral("shortcutScope")).toString(), QStringLiteral("monocle"));
        QTRY_VERIFY_WITH_TIMEOUT(map.windowMetadata().contains(QStringLiteral("org.example.reader|mono-win-1")), 2000);
        const auto meta = map.windowMetadata().value(QStringLiteral("org.example.reader|mono-win-1"));
        QCOMPARE(meta.appId, QStringLiteral("org.example.reader"));
        QCOMPARE(meta.title, QStringLiteral("Manual"));
        QCOMPARE(meta.iconName, QStringLiteral("accessories-text-editor"));
        QCOMPARE(meta.frameGeometry, QRectF(0, 36, 1920, 1044));

        ctrl.detachPlacementMap(&map);
        ctrl.stop();
        placementHost.stop();
        compositorRouter.stop();
    }
};

QTEST_MAIN(TestPhosphorLiveController)
#include "test_phosphor_live_controller.moc"
