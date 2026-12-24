// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "LauncherController.h"

#include "PhosphorLiveController.h"

#include <PhosphorIdentity/WindowId.h>
#include <PhosphorIpc/IpcCallContext.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorPaths/SuiteDirectories.h>
#include <PhosphorRegistry/ILauncherProvider.h>
#include <PhosphorShell/PlacementMap.h>
#include <PhosphorShellLauncher/EmojiProvider.h>
#include <PhosphorShellLauncher/LauncherModel.h>
#include <PhosphorShellLauncher/WindowsProvider.h>

#include <QByteArray>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QVariantList>
#include <QVariantMap>

#include <memory>

namespace {

class MockLauncherWorkspacesTarget final : public QObject, protected PhosphorIpc::IpcCallContext
{
    Q_OBJECT

public:
    Q_INVOKABLE QVariantMap liveSnapshot()
    {
        ++snapshotCalls;
        if (failNextSnapshot) {
            failNextSnapshot = false;
            sendErrorReply(QStringLiteral("Snapshot unavailable"));
            return {};
        }
        return snapshot;
    }

    QVariantMap snapshot;
    int snapshotCalls = 0;
    bool failNextSnapshot = false;
};

class MockLauncherWindowsTarget final : public QObject
{
    Q_OBJECT

public:
    explicit MockLauncherWindowsTarget(PhosphorIpc::IpcRouter* router, QObject* parent = nullptr)
        : QObject(parent)
        , m_router(router)
    {
    }

    Q_INVOKABLE bool focus(const QString& windowId)
    {
        focusedWindows.append(windowId);
        return true;
    }

    void broadcastMetadataChanged(const QVariantMap& window)
    {
        if (m_router) {
            m_router->broadcastEvent(QStringLiteral("windows"), QStringLiteral("windowMetadataChanged"),
                                     QJsonArray{QJsonObject::fromVariantMap(window)});
        }
    }

    void broadcastClosed(const QString& windowId)
    {
        if (m_router) {
            m_router->broadcastEvent(QStringLiteral("windows"), QStringLiteral("windowClosed"), QJsonArray{windowId});
        }
    }

Q_SIGNALS:
    void windowOpened(const QVariantMap& window);
    void windowClosed(const QString& windowId);
    void windowMetadataChanged(const QVariantMap& window);

public:
    PhosphorIpc::IpcRouter* m_router = nullptr;
    QStringList focusedWindows;
};

} // namespace

using PhosphorShellApp::LauncherController;
using PhosphorShellLauncher::EmojiProvider;
using PhosphorShellLauncher::LauncherModel;

class LauncherControllerTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void registersEmojiProviderWithPersistenceAndClipboard();
    void aQueryFindsAShellAction();
    void aShellActionComesBeforeTheEmoji_data();
    void aShellActionComesBeforeTheEmoji();
    void theStartPageHasNoAppThatIsNotPinned();
    void forwardsCompositorWindowsAndIconsToWindowsProvider();
};

void LauncherControllerTest::initTestCase()
{
    PhosphorPaths::setAppDirectoryName(QStringLiteral("lambent"));
}

void LauncherControllerTest::registersEmojiProviderWithPersistenceAndClipboard()
{
    QTemporaryDir configDir;
    QVERIFY(configDir.isValid());
    const bool hadXdgConfig = qEnvironmentVariableIsSet("XDG_CONFIG_HOME");
    const QByteArray previousXdgConfig = qgetenv("XDG_CONFIG_HOME");
    qputenv("XDG_CONFIG_HOME", configDir.path().toUtf8());
    auto restoreEnv = qScopeGuard([hadXdgConfig, previousXdgConfig] {
        if (hadXdgConfig) {
            qputenv("XDG_CONFIG_HOME", previousXdgConfig);
        } else {
            qunsetenv("XDG_CONFIG_HOME");
        }
    });

    LauncherController controller;
    LauncherModel* model = controller.model();
    QVERIFY(model != nullptr);

    EmojiProvider* emoji = controller.emojiProvider();
    QVERIFY(emoji != nullptr);
    QCOMPARE(model->emojiProvider(), emoji);
    QCOMPARE(emoji->stateFilePath(), PhosphorPaths::appConfigDir() + QStringLiteral("/emoji-state.json"));
    QVERIFY(!QFile::exists(emoji->stateFilePath()));

    // Copying via EmojiProvider writes to QGuiApplication::clipboard() when
    // Wayland data-control is unavailable (offscreen QPA) and persists state.
    emoji->setTone(2);
    QVERIFY(emoji->copyEmoji(QStringLiteral(":wave:")));
    QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("👋🏼"));
    QVERIFY(QFile::exists(emoji->stateFilePath()));

    // Inline query finds emoji results through LauncherModel.
    model->setQuery(QStringLiteral(":fire"));
    QVERIFY(model->rowCount() > 0);
    QCOMPARE(model->data(model->index(0), LauncherModel::ProviderIdRole).toString(), QStringLiteral("emoji"));
    QCOMPARE(model->data(model->index(0), LauncherModel::TitleRole).toString(), QStringLiteral("Fire"));
}

void LauncherControllerTest::theStartPageHasNoAppThatIsNotPinned()
{
    QTemporaryDir data;
    QVERIFY(QDir(data.path()).mkpath(QStringLiteral("applications")));
    QFile entry(data.filePath(QStringLiteral("applications/org.example.App.desktop")));
    QVERIFY(entry.open(QIODevice::WriteOnly));
    entry.write("[Desktop Entry]\nType=Application\nName=Example\nExec=true\n");
    entry.close();
    const QByteArray previous = qgetenv("XDG_DATA_HOME");
    const auto restore = qScopeGuard([&previous] {
        previous.isNull() ? qunsetenv("XDG_DATA_HOME") : qputenv("XDG_DATA_HOME", previous);
    });
    qputenv("XDG_DATA_HOME", data.path().toUtf8());

    LauncherController controller;
    LauncherModel* model = controller.model();
    const auto apps = [model] {
        int count = 0;
        for (int i = 0; i < model->rowCount(); ++i) {
            count += model->data(model->index(i), LauncherModel::ProviderIdRole).toString() == QLatin1String("apps");
        }
        return count;
    };
    model->setProviderFilter(QStringLiteral("apps"));
    QTRY_VERIFY(apps() > 0);
    model->setProviderFilter(QString());
    QCOMPARE(apps(), 0);

    controller.togglePinned(QStringLiteral("org.example.App"));
    QCOMPARE(apps(), 1);
    QCOMPARE(model->data(model->index(0), LauncherModel::TitleRole).toString(), QStringLiteral("Example"));
}

void LauncherControllerTest::aQueryFindsAShellAction()
{
    LauncherController controller;
    LauncherModel* model = controller.model();
    QSignalSpy triggered(&controller, &LauncherController::actionTriggered);
    model->setQuery(QStringLiteral("lock the"));
    QStringList titles;
    for (int i = 0; i < model->rowCount(); ++i) {
        titles.append(model->data(model->index(i), LauncherModel::TitleRole).toString());
    }
    const auto lock = titles.indexOf(QStringLiteral("Lock the screen"));
    QVERIFY2(lock >= 0, qPrintable(titles.join(u", ")));
    QVERIFY(model->activate(static_cast<int>(lock), false));
    QCOMPARE(triggered.count(), 1);
    QCOMPARE(triggered.first().first().toString(), QStringLiteral("lock"));
}

void LauncherControllerTest::aShellActionComesBeforeTheEmoji_data()
{
    QTest::addColumn<QString>("query");
    QTest::addColumn<QString>("title");
    QTest::newRow("lock") << QStringLiteral("lock") << QStringLiteral("Lock the screen");
    QTest::newRow("quick") << QStringLiteral("quick") << QStringLiteral("Open quick settings");
    QTest::newRow("notifications") << QStringLiteral("notifications") << QStringLiteral("Open notifications");
    QTest::newRow("appearance") << QStringLiteral("appearance") << QStringLiteral("Change the appearance");
    QTest::newRow("shortcuts") << QStringLiteral("shortcuts") << QStringLiteral("Show the shortcuts");
    QTest::newRow("power") << QStringLiteral("power") << QStringLiteral("Open the power menu");
}

// The launcher has no filter for the actions, so one word of an action is
// enough to show it above the emoji.
void LauncherControllerTest::aShellActionComesBeforeTheEmoji()
{
    QFETCH(QString, query);
    QFETCH(QString, title);
    LauncherController controller;
    LauncherModel* model = controller.model();
    model->setQuery(query);
    QStringList before;
    for (int i = 0; i < model->rowCount(); ++i) {
        const QModelIndex row = model->index(i);
        if (model->data(row, LauncherModel::TitleRole).toString() == title) {
            QVERIFY2(!before.contains(QLatin1String("emoji")), qPrintable(before.join(u", ")));
            return;
        }
        before.append(model->data(row, LauncherModel::ProviderIdRole).toString());
    }
    QFAIL("the action is not in the list");
}

void LauncherControllerTest::forwardsCompositorWindowsAndIconsToWindowsProvider()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString sockPath = dir.filePath(QStringLiteral("launcher-live.sock"));

    PhosphorIpc::IpcRouter router;
    MockLauncherWorkspacesTarget wsTarget;
    MockLauncherWindowsTarget winTarget(&router);

    const QVariantMap mappedWin{
        {QStringLiteral("id"), QStringLiteral("10")},
        {QStringLiteral("stableId"), QStringLiteral("view-10")},
        {QStringLiteral("foreignToplevelId"), QStringLiteral("ft-10")},
        {QStringLiteral("appId"), QStringLiteral("org.example.notes.desktop")},
        {QStringLiteral("title"), QStringLiteral("Scratchpad")},
        {QStringLiteral("iconName"), QStringLiteral("accessories-text-editor")},
        {QStringLiteral("workspace"), 2},
        {QStringLiteral("focused"), true},
        {QStringLiteral("mapped"), true},
    };
    const QVariantMap unmappedWin{
        {QStringLiteral("id"), QStringLiteral("11")},
        {QStringLiteral("stableId"), QStringLiteral("view-11")},
        {QStringLiteral("foreignToplevelId"), QStringLiteral("ft-11")},
        {QStringLiteral("appId"), QStringLiteral("org.example.hidden")},
        {QStringLiteral("title"), QStringLiteral("Hidden")},
        {QStringLiteral("iconName"), QStringLiteral("dialog-information")},
        {QStringLiteral("workspace"), 2},
        {QStringLiteral("mapped"), false},
    };
    wsTarget.snapshot = QVariantMap{
        {QStringLiteral("activeWorkspace"), 2},
        {QStringLiteral("workspaces"),
         QVariantList{
             QVariantMap{{QStringLiteral("number"), 2}, {QStringLiteral("name"), QStringLiteral("Code")}},
         }},
        {QStringLiteral("windows"), QVariantList{mappedWin, unmappedWin}},
    };
    // First snapshot fails so we verify connecting without snapshot does not latch native mode.
    wsTarget.failNextSnapshot = true;

    QVERIFY(router.registerTarget(QStringLiteral("workspaces"), &wsTarget));
    QVERIFY(router.registerTarget(QStringLiteral("windows"), &winTarget));
    QVERIFY(router.start(sockPath));

    auto live = std::make_unique<PhosphorShellApp::PhosphorLiveController>();
    live->setSocketPathOverride(sockPath);

    LauncherController controller;
    controller.attachCompositorLive(live.get());
    auto* windowsProvider = controller.windowsProvider();
    QVERIFY(windowsProvider != nullptr);

    live->start();
    QTRY_VERIFY_WITH_TIMEOUT(live->connected(), 2000);
    QTRY_COMPARE_WITH_TIMEOUT(wsTarget.snapshotCalls, 1, 2000);
    QVERIFY(!live->hasSnapshot());

    // Fetch real snapshot.
    live->refreshNow();
    QTRY_VERIFY_WITH_TIMEOUT(live->hasSnapshot(), 2000);

    windowsProvider->setQuery(QStringLiteral("Scratchpad"));
    QTRY_COMPARE_WITH_TIMEOUT(windowsProvider->results().size(), 1, 2000);
    const auto initialResult = windowsProvider->results().first();
    QCOMPARE(initialResult.id, QStringLiteral("org.example.notes.desktop|ft-10"));
    QCOMPARE(PhosphorIdentity::WindowId::extractInstanceId(initialResult.id), QStringLiteral("ft-10"));
    QCOMPARE(initialResult.title, QStringLiteral("Scratchpad"));
    QCOMPARE(initialResult.iconName, QStringLiteral("accessories-text-editor"));
    // .desktop suffix is stripped and deriveShortName produces "Notes".
    QCOMPARE(initialResult.subtitle, QStringLiteral("Notes · Code"));

    // Unmapped windows are omitted from the launcher window list.
    windowsProvider->setQuery(QStringLiteral("Hidden"));
    QVERIFY(windowsProvider->results().isEmpty());

    // Inline windowMetadataChanged updates iconName and title BEFORE snapshot converges.
    wsTarget.failNextSnapshot = true;
    const QVariantMap updatedWin{
        {QStringLiteral("id"), QStringLiteral("10")},
        {QStringLiteral("stableId"), QStringLiteral("view-10")},
        {QStringLiteral("foreignToplevelId"), QStringLiteral("ft-10")},
        {QStringLiteral("appId"), QStringLiteral("org.example.notes")},
        {QStringLiteral("title"), QStringLiteral("Design Doc")},
        {QStringLiteral("iconName"), QStringLiteral("document-edit")},
        {QStringLiteral("workspace"), 2},
        {QStringLiteral("focused"), true},
        {QStringLiteral("mapped"), true},
    };
    winTarget.broadcastMetadataChanged(updatedWin);
    windowsProvider->setQuery(QStringLiteral("Design Doc"));
    QTRY_COMPARE_WITH_TIMEOUT(windowsProvider->results().size(), 1, 2000);
    QCOMPARE(windowsProvider->results().first().iconName, QStringLiteral("document-edit"));

    // Activating the result routes through PhosphorLiveController::focusWindow.
    QVERIFY(windowsProvider->activate(QStringLiteral("org.example.notes|ft-10"),
                                      PhosphorRegistry::ILauncherProvider::Activation::Primary));
    QTRY_COMPARE_WITH_TIMEOUT(winTarget.focusedWindows, QStringList{QStringLiteral("org.example.notes|ft-10")}, 2000);

    // Inline windowClosed removes the window from WindowsProvider BEFORE snapshot converges.
    wsTarget.failNextSnapshot = true;
    winTarget.broadcastClosed(QStringLiteral("view-10"));
    QTRY_VERIFY_WITH_TIMEOUT(windowsProvider->results().isEmpty(), 2000);

    // Restore snapshot, then test attachCompositorLive(nullptr) detaches cleanly.
    wsTarget.failNextSnapshot = false;
    wsTarget.snapshot.insert(QStringLiteral("windows"), QVariantList{updatedWin});
    live->refreshNow();
    QTRY_COMPARE_WITH_TIMEOUT(windowsProvider->results().size(), 1, 2000);
    if (auto* placement = controller.placementMap()) {
        QVERIFY(placement->windowMetadata().contains(QStringLiteral("org.example.notes|ft-10")));
    }

    controller.attachCompositorLive(nullptr);
    QVERIFY(windowsProvider->results().isEmpty());
    if (auto* placement = controller.placementMap()) {
        QVERIFY(placement->windowMetadata().isEmpty());
    }

    // Re-attach, then test router.stop() fallback clears results cleanly.
    controller.attachCompositorLive(live.get());
    QTRY_COMPARE_WITH_TIMEOUT(windowsProvider->results().size(), 1, 2000);
    router.stop();
    QTRY_VERIFY_WITH_TIMEOUT(!live->connected(), 2000);
    QTRY_VERIFY_WITH_TIMEOUT(windowsProvider->results().isEmpty(), 2000);

    // Restart router, verify re-population, then destroy PhosphorLiveController while attached.
    QVERIFY(router.start(sockPath));
    QTRY_VERIFY_WITH_TIMEOUT(live->connected(), 3000);
    QTRY_COMPARE_WITH_TIMEOUT(windowsProvider->results().size(), 1, 2000);
    live.reset();
    QVERIFY(windowsProvider->results().isEmpty());
    if (auto* placement = controller.placementMap()) {
        QVERIFY(placement->windowMetadata().isEmpty());
    }

    router.stop();
}

QTEST_MAIN(LauncherControllerTest)
#include "test_launcher_controller.moc"
