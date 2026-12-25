// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The targets of `lambentctl` over a real socket: each function of each
// target with the session unlocked, locked, and with a dialog open. The
// controllers are the ones of the shell. Only the QML scene is a stand-in.

#include "AppearanceIpcTarget.h"
#include "AppearancePublisher.h"
#include "BarController.h"
#include "ColorModeController.h"
#include "FileChooserPortal.h"
#include "GlobalShortcutsPortal.h"
#include "LauncherController.h"
#include "NotificationController.h"
#include "OsdController.h"
#include "PickerController.h"
#include "ipc/ShellIpc.h"
#include "version.h"

#include <PhosphorIpc/IpcClient.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorLayer/IScreenProvider.h>
#include <PhosphorPaths/SuiteDirectories.h>
#include <PhosphorPopout/IPopoutTransport.h>
#include <PhosphorPopout/PopoutController.h>
#include <PhosphorPopout/PopoutRequest.h>
#include <PhosphorShellLauncher/AppStripModel.h>
#include <PhosphorShellPicker/AppearanceLibrary.h>
#include <PhosphorRegistry/IBarWidgetFactory.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QRegularExpression>
#include <QScreen>
#include <QSet>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <memory>
#include <optional>

using namespace PhosphorShellApp;
using PhosphorIpc::IpcReply;
using PhosphorTheme::AppearanceStore;

namespace ShellIpcTest {

const QString kPortal = QStringLiteral("org.example.TestPortal");
const QString kApp = QStringLiteral("org.example.Editor");

class FakeTransport : public PhosphorPopout::IPopoutTransport
{
public:
    QString openSurface(const PhosphorPopout::PopoutRequest&) override
    {
        return QStringLiteral("surface-%1").arg(++m_count);
    }
    void closeSurface(const QString&) override
    {
    }
    void setSurfaceDismissedCallback(std::function<void(const QString&)>) override
    {
    }

private:
    int m_count = 0;
};

class Screens : public PhosphorLayer::IScreenProvider
{
public:
    mutable PhosphorLayer::ScreenProviderNotifier changes;
    bool none = false;
    QList<QScreen*> screens() const override
    {
        return none ? QList<QScreen*>{} : QGuiApplication::screens();
    }
    QScreen* primary() const override
    {
        return none ? nullptr : QGuiApplication::primaryScreen();
    }
    QScreen* focused() const override
    {
        return primary();
    }
    PhosphorLayer::ScreenProviderNotifier* notifier() const override
    {
        return &changes;
    }
};

/// The functions that shell.qml gives the targets, with its answers: a surface
/// does not open over a dialog, except that the sheet of the shortcuts then
/// takes the request and shows nothing.
class FakeScene : public QObject
{
    Q_OBJECT
public:
    explicit FakeScene(PhosphorPopout::PopoutController* popouts)
        : m_popouts(popouts)
    {
    }

    QStringList calls;
    bool lockSupported = true;

    Q_INVOKABLE bool showPanel(const QString& id)
    {
        return opens(QStringLiteral("show ") + id);
    }
    Q_INVOKABLE bool togglePanel(const QString& id)
    {
        return opens(QStringLiteral("toggle ") + id);
    }
    Q_INVOKABLE bool hidePanel(const QString& id)
    {
        return notes(QStringLiteral("hide ") + id);
    }
    Q_INVOKABLE bool openLauncher(const QString& query, const QString& filter, const QString& category)
    {
        return opens(QStringLiteral("launcher %1/%2/%3").arg(query, filter, category));
    }
    Q_INVOKABLE bool toggleEmoji()
    {
        return opens(QStringLiteral("toggle emoji"));
    }
    Q_INVOKABLE bool openAppWindows(const QString& appId)
    {
        return opens(QStringLiteral("app ") + appId);
    }
    Q_INVOKABLE bool showStatusPage(const QString& page)
    {
        return opens(QStringLiteral("status ") + page) && page != QLatin1String("none-such");
    }
    Q_INVOKABLE bool hideStatusPage()
    {
        return notes(QStringLiteral("hide status"));
    }
    Q_INVOKABLE bool hideNotifications()
    {
        return notes(QStringLiteral("hide notifications"));
    }
    Q_INVOKABLE bool showCheatsheet()
    {
        return notes(QStringLiteral("show cheatsheet"));
    }
    Q_INVOKABLE bool toggleCheatsheet(const QString& screenName)
    {
        return notes(QStringLiteral("toggle cheatsheet ") + screenName);
    }
    Q_INVOKABLE bool hideCheatsheet()
    {
        return notes(QStringLiteral("hide cheatsheet"));
    }
    Q_INVOKABLE bool showOverview()
    {
        return opens(QStringLiteral("show overview"));
    }
    Q_INVOKABLE bool toggleOverview()
    {
        return opens(QStringLiteral("toggle overview"));
    }
    Q_INVOKABLE bool hideOverview()
    {
        return notes(QStringLiteral("hide overview"));
    }
    Q_INVOKABLE bool closeDrawer()
    {
        return notes(QStringLiteral("close drawer"));
    }
    Q_INVOKABLE bool lockSession()
    {
        return notes(QStringLiteral("lock")) && lockSupported;
    }

private:
    bool notes(const QString& call)
    {
        calls.append(call);
        return true;
    }
    bool opens(const QString& call)
    {
        return !m_popouts->isModalActive() && notes(call);
    }
    PhosphorPopout::PopoutController* m_popouts;
};

/// The display bridge of shell.qml.
class FakeOsdHost : public QObject
{
    Q_OBJECT
public:
    bool accepts = true;
    QStringList kinds;
    Q_INVOKABLE QVariant show(const QVariant& kind, const QVariant&, const QVariant&, const QVariant&)
    {
        if (accepts) {
            kinds.append(kind.toString());
        }
        return accepts;
    }
};

/// The objects that main() makes, in its order, and a client.
/// A widget of the bar that a click activates, in place of a shipped one.
class FakeWidgetFactory final : public PhosphorRegistry::IBarWidgetFactory
{
public:
    explicit FakeWidgetFactory(QString id)
        : m_id(std::move(id))
    {
    }
    QString id() const override
    {
        return m_id;
    }
    QString displayName() const override
    {
        return m_id;
    }
    QQuickItem* createWidget(QQmlEngine* engine, QObject* parent) override
    {
        QQmlComponent component(engine);
        component.setData("import QtQuick\nItem { signal activated() }", QUrl());
        auto* item = qobject_cast<QQuickItem*>(component.create());
        if (item) {
            item->setParent(parent);
        }
        return item;
    }

private:
    QString m_id;
};

struct Shell
{
    explicit Shell(bool testMode = false)
        : popouts(&transport)
        , picker(&screens)
        , colorMode(AppearanceStore::create(nullptr, nullptr))
        , published(&publisher)
        , scene(std::make_unique<FakeScene>(&popouts))
    {
        launcher.attachAppearanceStore(AppearanceStore::create(nullptr, nullptr));
        shortcuts.setSocketPathOverride(QString());
        osd.attachHost(&osdHost);
        shellScene.attach(scene.get());
        QQmlEngine::setContextForObject(&barItem, engine.rootContext());
        for (const QString& id : {QStringLiteral("clock"), QStringLiteral("placementmap")}) {
            bar.registry().unregisterFactory(id);
            bar.registry().registerFactory(std::make_shared<FakeWidgetFactory>(id));
            (void)bar.createWidgetFor(id, &barItem);
        }
        router.setAccessCheck(shellAccessCheck(&shellScene));
        targets = registerShellIpcTargets(
            &router,
            ShellIpcContext{.scene = &shellScene,
                            .popouts = &popouts,
                            .bar = &bar,
                            .osd = &osd,
                            .picker = &picker,
                            .launcher = &launcher,
                            .notifications = &notifications,
                            .colorMode = &colorMode,
                            .fileChooser = &fileChooser,
                            .globalShortcuts = &shortcuts,
                            .publishedAppearance = &published,
                            .appearance = AppearanceStore::create(nullptr, nullptr),
                            .library = PhosphorShellPicker::AppearanceLibrary::create(nullptr, nullptr),
                            .testMode = testMode});
    }

    bool start()
    {
        if (!dir.isValid() || !router.start(dir.filePath(QStringLiteral("shell.sock")))
            || !client.connectToServer(router.socketPath())) {
            return false;
        }
        return QTest::qWaitFor([this] {
            return client.state() == PhosphorIpc::IpcClient::State::Connected && launcher.knowsApp(kApp);
        });
    }

    /// The reply of `target.function`.
    IpcReply call(const QString& name, const QJsonArray& arguments = {})
    {
        std::optional<IpcReply> reply;
        client.call(name.section(u'.', 0, 0), name.section(u'.', 1), arguments, [&reply](const IpcReply& r) {
            reply = r;
        });
        const bool answered = QTest::qWaitFor([&reply] {
            return reply.has_value();
        });
        return answered ? *reply : IpcReply{{}, QStringLiteral("NO_ANSWER"), {}, {}, true};
    }

    void setLocked(bool locked)
    {
        shellScene.setSceneLocked(scene.get(), locked);
    }

    QString openDialog(const QString& id)
    {
        PhosphorPopout::PopoutRequest request;
        request.popoutId = id;
        request.exclusive = PhosphorPopout::ExclusiveMode::Modal;
        return popouts.open(request);
    }

    /// "target.function" of every function of every target.
    QStringList functions() const
    {
        QStringList names;
        for (const QString& target : router.listTargets()) {
            const QJsonArray entries = router.schemaFor(target).value(QStringLiteral("functions")).toArray();
            for (const auto& entry : entries) {
                names.append(target + u'.' + entry.toObject().value(QStringLiteral("name")).toString());
            }
        }
        names.sort();
        return names;
    }

    QTemporaryDir dir;
    FakeTransport transport;
    PhosphorPopout::PopoutController popouts;
    Screens screens;
    PickerController picker;
    QQmlEngine engine;
    BarController bar;
    QQuickItem barItem;
    FakeOsdHost osdHost;
    OsdController osd;
    LauncherController launcher;
    NotificationController notifications;
    ColorModeController colorMode;
    // The test runs on a bus of its own.
    FileChooserPortal fileChooser{QDBusConnection::sessionBus(), kPortal};
    GlobalShortcutsPortal shortcuts;
    AppearancePublisher publisher;
    AppearanceIpcTarget published;
    ShellScene shellScene;
    PhosphorIpc::IpcRouter router;
    std::vector<std::unique_ptr<ShellIpcTarget>> targets;
    std::unique_ptr<FakeScene> scene;
    PhosphorIpc::IpcClient client;
};

enum class Lock {
    Refused,
    Reduced,
    Allowed,
};

/// A call with arguments that are valid, in the order of a session that works.
struct Row
{
    QString name;
    QJsonArray arguments;
    Lock lock = Lock::Refused;
    /// The error of the call in a session that is not locked, where the test
    /// has nothing for the function to work on.
    QString error = {};
    /// An open dialog of another surface blocks it.
    bool dialogBlocks = false;
    /// Only in test mode.
    bool testMode = false;
};

QList<Row> rows(const QString& image)
{
    const Lock allowed = Lock::Allowed;
    const Lock refused = Lock::Refused;
    return {
        {QStringLiteral("appearance.get"), {}, allowed},
        {QStringLiteral("appearance.edge"), {QStringLiteral("top")}},
        {QStringLiteral("appearance.drawerFused"), {true}},
        {QStringLiteral("appearance.preset"), {QStringLiteral("paper")}},
        {QStringLiteral("appearance.colorMode"), {QStringLiteral("dark")}, allowed},
        {QStringLiteral("appearance.palette"), {QStringLiteral("fjord")}},
        {QStringLiteral("appearance.wallpaper"), {image}},
        {QStringLiteral("appearance.font"), {QStringLiteral("uiFont"), QStringLiteral("Inter")}},
        {QStringLiteral("appearance.widget"), {QStringLiteral("clock"), QStringLiteral("left"), -1}},
        {QStringLiteral("appearance.visualizer"), {QStringLiteral("bars")}},
        {QStringLiteral("appearance.motion"), {true}},
        {QStringLiteral("appearance.show"), {}},
        {QStringLiteral("appearance.apply"), {}},
        {QStringLiteral("appearance.discard"), {}},
        {QStringLiteral("bar.activate"), {QStringLiteral("clock")}, refused, {}, true},
        {QStringLiteral("cheatsheet.show"), {}, refused, {}, true},
        {QStringLiteral("cheatsheet.toggle"), {}, refused, {}, true},
        {QStringLiteral("cheatsheet.toggleForScreen"), {QStringLiteral("DP-1")}, Lock::Reduced},
        {QStringLiteral("cheatsheet.hide"), {}, allowed},
        {QStringLiteral("control-center.show"), {}, refused, {}, true},
        {QStringLiteral("control-center.toggle"), {}, refused, {}, true},
        {QStringLiteral("control-center.hide"), {}, allowed},
        {QStringLiteral("dashboard.show"), {}, refused, {}, true},
        {QStringLiteral("dashboard.toggle"), {}, refused, {}, true},
        {QStringLiteral("dashboard.hide"), {}, allowed},
        {QStringLiteral("dock.enable"), {true}},
        {QStringLiteral("dock.edge"), {QStringLiteral("left")}},
        {QStringLiteral("dock.autoHide"), {QStringLiteral("dodge")}},
        {QStringLiteral("dock.iconSize"), {40}},
        {QStringLiteral("dock.magnify"), {150}},
        {QStringLiteral("dock.scope"), {QStringLiteral("workspace")}},
        {QStringLiteral("dock.grouping"), {QStringLiteral("window")}},
        {QStringLiteral("dock.pin"), {kApp}},
        {QStringLiteral("dock.openApp"), {kApp}, refused, {}, true},
        {QStringLiteral("dock.unpin"), {kApp}},
        {QStringLiteral("filepicker.open"), {QString(), QString(), true}},
        {QStringLiteral("filepicker.save"), {QString(), QStringLiteral("note.txt"), QString()}},
        {QStringLiteral("filepicker.saveFiles"),
         {QString(), QJsonArray{QStringLiteral("a.txt"), QStringLiteral("b.txt")}, QString()}},
        {QStringLiteral("filepicker.folder"), {QString(), QString()}},
        {QStringLiteral("filepicker.close"), {}},
        {QStringLiteral("filepicker.status"), {}, allowed},
        {QStringLiteral("globalshortcuts.status"), {}, Lock::Reduced},
        {QStringLiteral("globalshortcuts.shortcuts"), {}},
        {QStringLiteral("globalshortcuts.cancel"), {}},
        // No app asks for a shortcut here.
        {QStringLiteral("globalshortcuts.setTrigger"),
         {QStringLiteral("run"), QStringLiteral("CTRL+a")},
         refused,
         QStringLiteral("CALL_FAILED"),
         false,
         true},
        {QStringLiteral("globalshortcuts.save"), {}, refused, QStringLiteral("CALL_FAILED"), false, true},
        {QStringLiteral("launcher.show"), {}, refused, {}, true},
        {QStringLiteral("launcher.showEmoji"), {}, refused, {}, true},
        {QStringLiteral("launcher.open"),
         {QStringLiteral("fire"), QStringLiteral("emoji"), QString()},
         refused,
         {},
         true},
        {QStringLiteral("launcher.toggle"), {}, refused, {}, true},
        {QStringLiteral("launcher.toggleEmoji"), {}, refused, {}, true},
        {QStringLiteral("launcher.hide"), {}, allowed},
        {QStringLiteral("lock.lock"), {}, allowed},
        {QStringLiteral("notify.send"), {QStringLiteral("Build"), QStringLiteral("done")}, allowed},
        {QStringLiteral("notify.toggle"), {}, refused, {}, true},
        {QStringLiteral("notify.hide"), {}, allowed},
        {QStringLiteral("osd.show"), {QStringLiteral("volume"), 40}, refused},
        // Appearance opens over another surface, as before.
        {QStringLiteral("picker.show"), {}},
        {QStringLiteral("picker.toggle"), {}},
        {QStringLiteral("picker.hide"), {}, allowed},
        {QStringLiteral("power.show"), {}, refused, {}, true},
        {QStringLiteral("power.toggle"), {}, refused, {}, true},
        {QStringLiteral("power.hide"), {}, allowed},
        {QStringLiteral("status-icons.show"), {QStringLiteral("settings")}, refused, {}, true},
        {QStringLiteral("status-icons.hide"), {}, allowed},
        {QStringLiteral("whats-new.show"), {}, refused, {}, true},
        {QStringLiteral("whats-new.open"), {}, refused, {}, true},
        {QStringLiteral("whats-new.toggle"), {}, refused, {}, true},
        {QStringLiteral("whats-new.hide"), {}, allowed},
        {QStringLiteral("whats-new.close"), {}, allowed},
    };
}

QByteArray settingsFile()
{
    QFile file(AppearanceStore::singletonPath());
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QVariant setting(const char* key)
{
    return AppearanceStore::create(nullptr, nullptr)->values().value(QString::fromLatin1(key));
}

PhosphorShellPicker::AppearanceLibrary* library()
{
    return PhosphorShellPicker::AppearanceLibrary::create(nullptr, nullptr);
}

} // namespace ShellIpcTest

using namespace ShellIpcTest;

class TestShellIpc : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_images;
    QString m_image;

private Q_SLOTS:
    void initTestCase()
    {
        PhosphorPaths::setAppDirectoryName(Lambent::APP_DIRECTORY_NAME);
        const QString data = qEnvironmentVariable("XDG_DATA_HOME");
        QVERIFY(!data.isEmpty());
        QVERIFY(QDir(data).mkpath(QStringLiteral("applications")));
        QFile entry(data + QStringLiteral("/applications/%1.desktop").arg(kApp));
        QVERIFY(entry.open(QIODevice::WriteOnly));
        entry.write("[Desktop Entry]\nType=Application\nName=Editor\nExec=true\n");
        entry.close();
        AppearanceStore::setSingletonPath(PhosphorPaths::appConfigDir() + QStringLiteral("/appearance.json"));
        PhosphorShellPicker::AppearanceLibrary::setSingletonDirectory(PhosphorPaths::appDataDir()
                                                                      + QStringLiteral("/appearance"));
        m_image = m_images.filePath(QStringLiteral("red.png"));
        QImage red(64, 64, QImage::Format_RGB32);
        red.fill(QColor(0xc0, 0x30, 0x30));
        QVERIFY(red.save(m_image));
        QVERIFY(QGuiApplication::screens().size() >= 2);
    }

    void cleanup()
    {
        QTRY_VERIFY(!library()->busy());
        auto* store = AppearanceStore::create(nullptr, nullptr);
        store->endPreview();
        QVERIFY(store->setValues(AppearanceStore::defaults()));
    }

    // The table above has every function, so a new one without a row fails.
    // A function without a lock class or without a description fails too.
    void everyFunctionIsKnown()
    {
        for (const bool testMode : {false, true}) {
            Shell shell(testMode);
            QStringList expected;
            for (const Row& row : rows(m_image)) {
                if (testMode || !row.testMode) {
                    expected.append(row.name);
                }
            }
            expected.sort();
            QCOMPARE(shell.functions(), expected);
            QVERIFY(shell.router.hasAccessCheck());
            QCOMPARE(shell.router.functionsWithoutClass(), QStringList{});
            QCOMPARE(shell.router.withoutDescription(), QStringList{});
        }
    }

    void theAppearanceSocketHasATableToo()
    {
        Shell shell;
        PhosphorIpc::IpcRouter router;
        QVERIFY(shell.published.attach(&router));
        QCOMPARE(router.functionsWithoutClass(), QStringList{});
        QCOMPARE(router.withoutDescription(), QStringList{});
    }

    // Nothing in the API opens a locked session.
    void noFunctionUnlocks()
    {
        Shell shell(true);
        for (const QString& name : shell.functions()) {
            QVERIFY2(!name.contains(QLatin1String("unlock"), Qt::CaseInsensitive), qPrintable(name));
        }
    }

    void everyFunctionWorksUnlocked()
    {
        Shell shell(true);
        QVERIFY(shell.start());
        for (const Row& row : rows(m_image)) {
            QTRY_VERIFY(!library()->busy());
            const IpcReply reply = shell.call(row.name, row.arguments);
            QVERIFY2(reply.errorCode == row.error,
                     qPrintable(QStringLiteral("%1: %2 %3").arg(row.name, reply.errorCode, reply.errorMessage)));
            // A refusal is an error, so no answer is false.
            QVERIFY2(reply.result != QJsonValue(false), qPrintable(row.name));
        }
        QCOMPARE(setting("edge").toString(), QStringLiteral("top"));
        QCOMPARE(setting("palette").toString(), QStringLiteral("fjord"));
        QCOMPARE(setting("uiFont").toString(), QStringLiteral("Inter"));
        QCOMPARE(setting("visualizer").toString(), QStringLiteral("bars"));
        QCOMPARE(setting("dockEdge").toString(), QStringLiteral("left"));
        QCOMPARE(setting("dockIconSize").toInt(), 40);
        QCOMPARE(setting("dockMagnify").toInt(), 150);
        QCOMPARE(setting("appsScope").toString(), QStringLiteral("workspace"));
        QCOMPARE(setting("appsGrouping").toString(), QStringLiteral("window"));
        QCOMPARE(shell.osdHost.kinds, QStringList{QStringLiteral("volume")});
        for (const QString& call : {QStringLiteral("launcher /emoji/"), QStringLiteral("launcher fire/emoji/"),
                                    QString(QStringLiteral("app ") + kApp), QStringLiteral("toggle cheatsheet DP-1"),
                                    QStringLiteral("toggle notification"), QStringLiteral("lock"),
                                    QStringLiteral("show controlcenter"), QStringLiteral("toggle whats-new")}) {
            QVERIFY2(shell.scene->calls.contains(call), qPrintable(call));
        }
    }

    void aLockedSessionRefusesByClass_data()
    {
        QTest::addColumn<bool>("compositor");
        QTest::newRow("the lock of the shell") << false;
        QTest::newRow("the lock that the compositor tells") << true;
    }
    void aLockedSessionRefusesByClass()
    {
        QFETCH(bool, compositor);
        Shell shell(true);
        QVERIFY(shell.start());
        QVERIFY(shell.call(QStringLiteral("appearance.colorMode"), {QStringLiteral("light")}).errorCode.isEmpty());
        compositor ? shell.shellScene.setCompositorLocked(true) : shell.setLocked(true);

        QStringList scene;
        for (const Row& row : rows(m_image)) {
            const QByteArray before = settingsFile();
            const IpcReply reply = shell.call(row.name, row.arguments);
            if (row.lock == Lock::Refused) {
                QVERIFY2(reply.errorCode == QLatin1String("SESSION_LOCKED"), qPrintable(row.name));
            } else {
                QVERIFY2(!reply.isError(), qPrintable(row.name + reply.errorCode));
            }
            // Of the settings, only the color mode changes.
            QVERIFY2(settingsFile() == before || row.name == QLatin1String("appearance.colorMode"),
                     qPrintable(row.name));
        }
        QCOMPARE(setting("colorMode").toString(), QStringLiteral("dark"));
        QVERIFY(!shell.picker.openScreen().size());
        QVERIFY(!shell.fileChooser.isActive());
        QCOMPARE(shell.osdHost.kinds, QStringList{});
        // The scene closed surfaces and locked, and opened nothing.
        for (const QString& call : std::as_const(shell.scene->calls)) {
            QVERIFY2(call.startsWith(QLatin1String("hide ")) || call == QLatin1String("lock"), qPrintable(call));
        }

        compositor ? shell.shellScene.setCompositorLocked(false) : shell.setLocked(false);
        QVERIFY(!shell.call(QStringLiteral("launcher.show")).isError());
    }

    void aDialogBlocksTheSurfaces()
    {
        Shell shell(true);
        QVERIFY(shell.start());
        // For dock.openApp.
        QVERIFY(!shell.call(QStringLiteral("dock.pin"), {kApp}).isError());
        QVERIFY(!shell.openDialog(QStringLiteral("polkit")).isEmpty());
        shell.osdHost.accepts = false;
        for (const Row& row : rows(m_image)) {
            QTRY_VERIFY(!library()->busy());
            const bool blocked = row.dialogBlocks || row.name == QLatin1String("osd.show");
            const IpcReply reply = shell.call(row.name, row.arguments);
            QVERIFY2(reply.errorCode == (blocked ? QStringLiteral("DIALOG_OPEN") : row.error),
                     qPrintable(QStringLiteral("%1: %2 %3").arg(row.name, reply.errorCode, reply.errorMessage)));
        }
    }

    // A click on the bar closes the overview of the shell, except on the
    // window map. The overview then blocks the click as another dialog does.
    void theOverviewGivesWayToAWidget()
    {
        Shell shell;
        QVERIFY(shell.start());
        shell.openDialog(QStringLiteral("dashboard"));
        const auto activate = [&shell](const QString& id) {
            return shell.call(QStringLiteral("bar.activate"), {id}).errorCode;
        };
        QSignalSpy activated(&shell.bar, &BarController::widgetActivated);
        // The bar shows no spacer that a click activates.
        QCOMPARE(activate(QStringLiteral("spacer")), QStringLiteral("NO_WIDGET"));
        QCOMPARE(activate(QStringLiteral("placementmap")), QStringLiteral("DIALOG_OPEN"));
        QVERIFY(shell.popouts.isOpen(QStringLiteral("dashboard")));
        QCOMPARE(activated.count(), 0);
        QCOMPARE(activate(QStringLiteral("clock")), QString());
        QVERIFY(!shell.popouts.isOpen(QStringLiteral("dashboard")));
        QCOMPARE(activated.count(), 1);
        QCOMPARE(activated.constFirst().constFirst().toString(), QStringLiteral("clock"));
    }

    // After a reload that fails while this process holds the lock, no scene tells it.
    void theLockOfThisProcessCounts()
    {
        bool holds = false;
        ShellScene scene([&holds] {
            return holds;
        });
        QObject object;
        for (int i = 0; i < ShellScene::functions().size(); ++i) {
            QTest::ignoreMessage(QtCriticalMsg, QRegularExpression(QStringLiteral("has no function")));
        }
        scene.attach(&object);
        scene.setSceneLocked(&object, false);
        QVERIFY(!scene.isLocked());
        holds = true;
        QVERIFY(scene.isLocked());
    }

    // The scene of the shell is QML, and its functions have types.
    void aSceneInQmlAnswers()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQml
            QtObject {
                property string last: ""
                function showPanel(id: string): bool {
                    last = id;
                    return id === "launcher";
                }
                function openLauncher(query: string, filter: string, category: string): bool {
                    last = query + "/" + filter + "/" + category;
                    return true;
                }
            }
        )",
                          QUrl());
        const std::unique_ptr<QObject> object(component.create());
        QVERIFY2(object, qPrintable(component.errorString()));
        // A function that the scene does not have is reported.
        for (const QByteArrayView function : ShellScene::functions()) {
            if (function != "showPanel" && function != "openLauncher") {
                QTest::ignoreMessage(
                    QtCriticalMsg,
                    QRegularExpression(QStringLiteral("has no function.*%1").arg(QLatin1StringView(function))));
            }
        }
        ShellScene scene;
        scene.attach(object.get());
        QCOMPARE(scene.ask("showPanel", QStringLiteral("launcher")), std::optional<bool>(true));
        QCOMPARE(scene.ask("showPanel", QStringLiteral("power")), std::optional<bool>(false));
        QCOMPARE(scene.ask("openLauncher", QStringLiteral("a"), QString(), QStringLiteral("c")),
                 std::optional<bool>(true));
        QCOMPARE(object->property("last").toString(), QStringLiteral("a//c"));
    }

    // PlasmaZones calls it, and opens a sheet of its own when the answer is
    // not true.
    void theSheetOfTheShortcutsAnswersWithABoolean()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto ask = [&shell] {
            return shell.call(QStringLiteral("cheatsheet.toggleForScreen"), {QStringLiteral("DP-1")});
        };
        QCOMPARE(ask().result, QJsonValue(true));
        QCOMPARE(shell.scene->calls, QStringList{QStringLiteral("toggle cheatsheet DP-1")});

        // Locked: the scene is not asked.
        shell.setLocked(true);
        QCOMPARE(ask().result, QJsonValue(true));
        QCOMPARE(shell.scene->calls.size(), 1);
        shell.setLocked(false);

        shell.openDialog(QStringLiteral("polkit"));
        QCOMPARE(ask().result, QJsonValue(true));

        // With no scene, nothing takes the request.
        shell.scene.reset();
        QCOMPARE(ask().result, QJsonValue(false));
    }

    // The sheet is a dialog itself. Its own functions still work on it.
    void theOpenSheetDoesNotBlockItself()
    {
        Shell shell;
        QVERIFY(shell.start());
        shell.openDialog(QStringLiteral("cheatsheet"));
        QVERIFY(!shell.call(QStringLiteral("cheatsheet.show")).isError());
        QVERIFY(!shell.call(QStringLiteral("cheatsheet.toggle")).isError());
    }

    // A reload destroys the scene and makes a new one.
    void aReloadKeepsTheTargetsAndTheSubscriptions()
    {
        Shell shell;
        QVERIFY(shell.start());
        QList<QJsonObject> events;
        connect(&shell.client, &PhosphorIpc::IpcClient::eventReceived, &shell.client,
                [&events](qint64, const QString&, const QString&, const QJsonArray& arguments) {
                    events.append(arguments.at(0).toObject());
                });
        QSignalSpy ended(&shell.client, &PhosphorIpc::IpcClient::subscriptionEnded);
        std::optional<IpcReply> subscribed;
        shell.client.subscribe(QStringLiteral("appearance"), QStringLiteral("changed"),
                               [&subscribed](const IpcReply& r) {
                                   subscribed = r;
                               });
        QTRY_VERIFY(subscribed.has_value());
        QVERIFY2(!subscribed->isError(), qPrintable(subscribed->errorMessage));

        shell.setLocked(true);
        shell.scene.reset();
        QVERIFY(!shell.shellScene.hasScene());
        // The lock stays until the next scene tells its own.
        QCOMPARE(shell.call(QStringLiteral("launcher.show")).errorCode, QStringLiteral("SESSION_LOCKED"));
        QVERIFY(!shell.call(QStringLiteral("launcher.hide")).isError());

        shell.scene = std::make_unique<FakeScene>(&shell.popouts);
        FakeScene old(&shell.popouts);
        shell.shellScene.attach(&old);
        shell.shellScene.attach(shell.scene.get());
        shell.setLocked(false);
        // The scene before it can go later.
        shell.shellScene.setSceneLocked(&old, true);
        shell.shellScene.detach(&old);
        QVERIFY(!shell.call(QStringLiteral("launcher.show")).isError());
        QCOMPARE(shell.scene->calls, QStringList{QStringLiteral("show launcher")});

        // The event gives what the appearance socket gives.
        AppearanceSnapshot snapshot;
        snapshot.focusStop = 1;
        snapshot.roles.insert(QStringLiteral("primary"), QColor(0x33, 0x66, 0x99));
        shell.publisher.publish(snapshot);
        QTRY_COMPARE(events.size(), 1);
        QCOMPARE(events.at(0), Appearance::toJson(snapshot));
        QCOMPARE(shell.call(QStringLiteral("appearance.get")).result.toObject(), events.at(0));
        shell.publisher.withdraw();
        QTRY_COMPARE(events.size(), 2);
        QVERIFY(shell.call(QStringLiteral("appearance.get")).result.toObject().isEmpty());
        QCOMPARE(ended.count(), 0);
    }

    void withNoSceneTheSurfacesAreUnavailable()
    {
        Shell shell;
        QVERIFY(shell.start());
        QVERIFY(!shell.call(QStringLiteral("dock.pin"), {kApp}).isError());
        shell.scene.reset();
        const QStringList others{QStringLiteral("appearance.show"),      QStringLiteral("lock.lock"),
                                 QStringLiteral("picker.show"),          QStringLiteral("picker.toggle"),
                                 QStringLiteral("filepicker.open"),      QStringLiteral("filepicker.save"),
                                 QStringLiteral("filepicker.saveFiles"), QStringLiteral("filepicker.folder")};
        for (const Row& row : rows(m_image)) {
            if (row.dialogBlocks || others.contains(row.name)) {
                const IpcReply reply = shell.call(row.name, row.arguments);
                QVERIFY2(reply.errorCode == QLatin1String("UNAVAILABLE"), qPrintable(row.name + reply.errorCode));
            }
        }
        // Nothing started that no surface shows.
        QVERIFY(!AppearanceStore::create(nullptr, nullptr)->editing());
        QVERIFY(!shell.fileChooser.isActive());
    }

    void anInvalidArgumentNamesTheArgument_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QJsonArray>("arguments");
        QTest::addColumn<QString>("argument");
        const auto row = [](const char* name, const QJsonArray& arguments, const char* argument) {
            QTest::newRow(name) << QString::fromLatin1(name) << arguments << QString::fromLatin1(argument);
        };
        const QString bad = QStringLiteral("none-such");
        row("appearance.edge", {bad}, "name");
        row("appearance.preset", {bad}, "name");
        row("appearance.colorMode", {bad}, "mode");
        row("appearance.palette", {bad}, "name");
        row("appearance.wallpaper", {QStringLiteral("red.png")}, "path");
        row("appearance.font", {bad, QStringLiteral("Inter")}, "kind");
        row("appearance.widget", {QStringLiteral("clock"), bad, 0}, "region");
        row("appearance.visualizer", {bad}, "name");
        row("dock.edge", {bad}, "name");
        row("dock.autoHide", {bad}, "mode");
        row("dock.iconSize", {400}, "size");
        row("dock.magnify", {20}, "percent");
        row("dock.scope", {bad}, "mode");
        row("dock.grouping", {bad}, "mode");
        row("filepicker.saveFiles", {QString(), QJsonArray{QStringLiteral("../a")}, QString()}, "files");
        row("osd.show", {bad, 1}, "kind");
        row("status-icons.show", {bad}, "page");
    }
    void anInvalidArgumentNamesTheArgument()
    {
        QFETCH(QString, name);
        QFETCH(QJsonArray, arguments);
        QFETCH(QString, argument);
        Shell shell;
        QVERIFY(shell.start());
        const QByteArray before = settingsFile();
        const IpcReply reply = shell.call(name, arguments);
        QCOMPARE(reply.errorCode, QStringLiteral("INVALID_ARG"));
        QCOMPARE(reply.errorDetail.value(QStringLiteral("argument")).toString(), argument);
        QCOMPARE(settingsFile(), before);
    }

    // The function table has the values and the ranges of the settings, and
    // the store decides. A value that only one of them has fails here.
    void theTablesHaveTheValuesOfTheStore_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("key");
        QTest::newRow("bar edge") << QStringLiteral("appearance.edge") << QStringLiteral("edge");
        QTest::newRow("palette") << QStringLiteral("appearance.palette") << QStringLiteral("palette");
        QTest::newRow("visualizer") << QStringLiteral("appearance.visualizer") << QStringLiteral("visualizer");
        QTest::newRow("dock edge") << QStringLiteral("dock.edge") << QStringLiteral("dockEdge");
        QTest::newRow("auto hide") << QStringLiteral("dock.autoHide") << QStringLiteral("dockAutoHide");
        QTest::newRow("scope") << QStringLiteral("dock.scope") << QStringLiteral("appsScope");
        QTest::newRow("grouping") << QStringLiteral("dock.grouping") << QStringLiteral("appsGrouping");
        QTest::newRow("icon size") << QStringLiteral("dock.iconSize") << QStringLiteral("dockIconSize");
        QTest::newRow("magnify") << QStringLiteral("dock.magnify") << QStringLiteral("dockMagnify");
    }
    void theTablesHaveTheValuesOfTheStore()
    {
        QFETCH(QString, name);
        QFETCH(QString, key);
        Shell shell;
        const auto valid = [&key](const QVariant& value) {
            QVariantMap values{{key, value}};
            if (value == QLatin1String("library")) {
                values.insert(QStringLiteral("libraryPaletteName"), QStringLiteral("Evening"));
                values.insert(QStringLiteral("libraryPalette"),
                              QVariantMap{{QStringLiteral("surface"), QStringLiteral("#181b29")},
                                          {QStringLiteral("primary"), QStringLiteral("#e6a361")}});
            }
            QVariantMap result;
            return AppearanceStore::validate(values, result);
        };
        const auto infos = shell.router.functionInfo(name.section(u'.', 0, 0));
        const auto info = std::ranges::find(infos, name.section(u'.', 1), &PhosphorIpc::IpcFunctionInfo::name);
        QVERIFY(info != infos.cend());
        const auto& argument = info->arguments.constFirst();
        for (const auto& value : argument.allowedValues) {
            QVERIFY2(valid(value.toVariant()), qPrintable(value.toString()));
        }
        if (argument.minimum) {
            const int minimum = int(*argument.minimum);
            const int maximum = int(*argument.maximum);
            QVERIFY(valid(minimum) && valid(maximum));
            QVERIFY(!valid(minimum - 1) && !valid(maximum + 1));
        } else {
            QVERIFY(!argument.allowedValues.isEmpty());
        }
    }

    void anUnknownObjectHasItsOwnError()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QString bad = QStringLiteral("org.example.None");
        for (const char* name : {"dock.pin", "dock.unpin", "dock.openApp"}) {
            QVERIFY2(shell.call(QString::fromLatin1(name), {bad}).errorCode == QLatin1String("NO_APP"), name);
            QVERIFY2(shell.call(QString::fromLatin1(name), {QString()}).errorCode == QLatin1String("NO_APP"), name);
        }
        QVERIFY(setting("pinnedApps").toList().isEmpty() || !setting("pinnedApps").toList().contains(bad));
        QCOMPARE(shell.call(QStringLiteral("appearance.widget"), {bad, QStringLiteral("left"), 0}).errorCode,
                 QStringLiteral("NO_WIDGET"));
        QCOMPARE(shell.call(QStringLiteral("appearance.palette"), {QStringLiteral("library")}).errorCode,
                 QStringLiteral("NO_PALETTE"));
        QCOMPARE(shell.call(QStringLiteral("appearance.apply")).errorCode, QStringLiteral("NO_PREVIEW"));
    }

    // The app is known by the ID of its file, the name of the file, and the
    // last part of the ID, in any case.
    void anAppIsPinnedByEachOfItsNames()
    {
        Shell shell;
        QVERIFY(shell.start());
        for (const QString& name : {kApp, QString(kApp + QStringLiteral(".desktop")), QStringLiteral("editor")}) {
            QVERIFY2(!shell.call(QStringLiteral("dock.pin"), {name}).isError(), qPrintable(name));
            QVERIFY(setting("pinnedApps").toList().contains(kApp));
            QVERIFY(!shell.call(QStringLiteral("dock.unpin"), {name}).isError());
            QVERIFY(!setting("pinnedApps").toList().contains(kApp));
        }
        // The pin of an app that is gone can go too.
        const QString gone = QStringLiteral("org.example.Gone");
        QVERIFY(AppearanceStore::create(nullptr, nullptr)->setValue(QStringLiteral("pinnedApps"), QVariantList{gone}));
        QVERIFY(shell.launcher.appStrip()->isPinned(gone));
        QVERIFY(!shell.call(QStringLiteral("dock.unpin"), {gone}).isError());
        QVERIFY(setting("pinnedApps").toList().isEmpty());
    }

    // The command sets the wallpaper as Appearance does, with the colors of
    // the image, so a shell that follows the wallpaper takes them.
    void theWallpaperBringsTheColorsOfTheImage()
    {
        Shell shell;
        QVERIFY(shell.start());
        auto* store = AppearanceStore::create(nullptr, nullptr);
        QVERIFY(store->setValue(QStringLiteral("wallpaperColors"),
                                QVariantList{QStringLiteral("#41d4e8"), QStringLiteral("#6e9cfd"),
                                             QStringLiteral("#b68aee"), QStringLiteral("#f390b3")}));
        const auto path = [] {
            return setting("wallpapers").toMap().value(QString()).toMap().value(QStringLiteral("path")).toString();
        };
        QVERIFY(!shell.call(QStringLiteral("appearance.wallpaper"), {m_image}).isError());
        QTRY_COMPARE(path(), m_image);
        const auto colors = setting("wallpaperColors").toList();
        QVERIFY(!colors.isEmpty());
        QCOMPARE(QColor(colors.first().toString()).hue(), QColor(0xc0, 0x30, 0x30).hue());

        // A file that is no image fails at once, and the wallpaper stays.
        const IpcReply missing =
            shell.call(QStringLiteral("appearance.wallpaper"), {m_images.filePath(QStringLiteral("missing.png"))});
        QCOMPARE(missing.errorCode, QStringLiteral("INVALID_ARG"));
        QVERIFY(!missing.errorMessage.isEmpty());
        QCOMPARE(path(), m_image);

        // In a preview, an apply before the wallpaper lands is refused: the
        // end of the preview would drop the wallpaper.
        const QString second = m_images.filePath(QStringLiteral("blue.png"));
        QImage blue(2048, 2048, QImage::Format_RGB32);
        blue.fill(QColor(0x30, 0x40, 0xc0));
        QVERIFY(blue.save(second));
        QVERIFY(!shell.call(QStringLiteral("appearance.show")).isError());
        QVERIFY(store->editing());
        // The library lands the image in the event loop, so the two calls go
        // with no loop between them.
        shell.router.invoke(QStringLiteral("appearance"), QStringLiteral("wallpaper"), {second});
        QVERIFY(library()->busy());
        shell.router.invoke(QStringLiteral("appearance"), QStringLiteral("apply"), {});
        QVERIFY(store->editing());
        QTRY_VERIFY(!library()->busy());
        QVERIFY(!shell.call(QStringLiteral("appearance.apply")).isError());
        QVERIFY(!store->editing());
        QCOMPARE(path(), second);
    }

    void aFailedWriteIsAnError()
    {
        Shell shell;
        QVERIFY(shell.start());
        // The store writes a new file and renames it, so it is the directory
        // that must refuse.
        const QString directory = QFileInfo(AppearanceStore::singletonPath()).absolutePath();
        const auto permissions = QFile::permissions(directory);
        QVERIFY(QFile::setPermissions(directory, QFile::ReadOwner | QFile::ExeOwner));
        if (QFile probe(directory + QStringLiteral("/probe")); probe.open(QIODevice::WriteOnly)) {
            probe.remove();
            QFile::setPermissions(directory, permissions);
            QSKIP("This user can write to a directory that has no permission for it.");
        }
        const IpcReply edge = shell.call(QStringLiteral("dock.edge"), {QStringLiteral("top")});
        const IpcReply mode = shell.call(QStringLiteral("appearance.colorMode"), {QStringLiteral("light")});
        const IpcReply pin = shell.call(QStringLiteral("dock.pin"), {kApp});
        QVERIFY(QFile::setPermissions(directory, permissions));
        for (const IpcReply& reply : {edge, mode, pin}) {
            QCOMPARE(reply.errorCode, QStringLiteral("WRITE_FAILED"));
            QVERIFY(!reply.errorMessage.isEmpty());
        }
    }

    void aDisplayThatCannotShowIsAnError()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto show = [&shell] {
            return shell.call(QStringLiteral("osd.show"), {QStringLiteral("volume"), 10}).errorCode;
        };
        QCOMPARE(show(), QString());
        shell.osdHost.accepts = false;
        QCOMPARE(show(), QStringLiteral("PANEL_OPEN"));
        shell.osd.detachHost(&shell.osdHost);
        QCOMPARE(show(), QStringLiteral("UNAVAILABLE"));
    }

    void appearanceNeedsAScreen()
    {
        Shell shell;
        QVERIFY(shell.start());
        shell.screens.none = true;
        for (const char* name : {"appearance.show", "picker.show", "picker.toggle"}) {
            const IpcReply reply = shell.call(QString::fromLatin1(name));
            QVERIFY2(reply.errorCode == QLatin1String("UNAVAILABLE"), name);
            QVERIFY(!reply.errorMessage.isEmpty());
        }
    }

    // The test has no settings portal.
    void aSystemWithoutAColorPreferenceIsAnError()
    {
        Shell shell;
        QVERIFY(shell.start());
        QVERIFY(!shell.colorMode.systemAvailable());
        QCOMPARE(shell.call(QStringLiteral("appearance.colorMode"), {QStringLiteral("system")}).errorCode,
                 QStringLiteral("UNAVAILABLE"));
        QVERIFY(!setting("followSystemColorScheme").toBool());
    }

    void aCompositorWithoutALockIsAnError()
    {
        Shell shell;
        QVERIFY(shell.start());
        shell.scene->lockSupported = false;
        QCOMPARE(shell.call(QStringLiteral("lock.lock")).errorCode, QStringLiteral("NOT_SUPPORTED"));
    }

    // The file dialog belongs to an app: a command does not take it over.
    void theFileDialogOfAnAppIsBusy()
    {
        Shell shell;
        QVERIFY(shell.start());
        QVERIFY(!shell.call(QStringLiteral("filepicker.folder"), {QString(), QString()}).isError());
        shell.fileChooser.cancel();
        QDBusMessage request = QDBusMessage::createMethodCall(
            kPortal, QString::fromLatin1(FileChooserPortal::kDesktopObjectPath),
            QString::fromLatin1(FileChooserPortal::kFileChooserInterface), QStringLiteral("OpenFile"));
        request << QVariant::fromValue(QDBusObjectPath(QStringLiteral("/request/1"))) << kApp << QString()
                << QStringLiteral("Secret title") << QVariantMap{};
        QVERIFY(shell.fileChooser.registerPortal());
        QDBusConnection app = QDBusConnection::connectToBus(QDBusConnection::SessionBus, QStringLiteral("app"));
        const QDBusPendingCall answer = app.asyncCall(request);
        QTRY_VERIFY2(shell.fileChooser.isActive(), qPrintable(answer.error().message()));
        shell.openDialog(QStringLiteral("filepicker"));
        for (const Row& row : rows(m_image)) {
            if (row.name.startsWith(QLatin1String("filepicker.")) && !row.arguments.isEmpty()) {
                QVERIFY2(shell.call(row.name, row.arguments).errorCode == QLatin1String("BUSY"), qPrintable(row.name));
            }
        }
        // The status tells nothing about the app or its files, also while the
        // session is locked.
        for (const bool locked : {false, true}) {
            shell.setLocked(locked);
            const QJsonObject status = shell.call(QStringLiteral("filepicker.status")).result.toObject();
            QCOMPARE(status.keys(),
                     (QStringList{QStringLiteral("active"), QStringLiteral("lastOutcome"), QStringLiteral("mode")}));
            QCOMPARE(status.value(QStringLiteral("active")), QJsonValue(true));
        }
        shell.fileChooser.abortAll();
        QDBusConnection::disconnectFromBus(QStringLiteral("app"));
    }

    void theStatusOfTheShortcutsIsPrivateWhileLocked()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto keys = [&shell] {
            const QStringList names = shell.call(QStringLiteral("globalshortcuts.status")).result.toObject().keys();
            return QSet<QString>(names.cbegin(), names.cend());
        };
        QSet<QString> all;
        QSet<QString> secret;
        const auto infos = shell.router.functionInfo(QStringLiteral("globalshortcuts"));
        for (const auto& info : infos) {
            if (info.name != QLatin1String("status")) {
                continue;
            }
            for (const auto& field : info.result.fields) {
                all.insert(field.name);
                if (field.isPrivate) {
                    secret.insert(field.name);
                }
            }
        }
        QCOMPARE(secret.size(), 3);
        QCOMPARE(keys(), all);
        shell.setLocked(true);
        QCOMPARE(keys(), all - secret);
    }

    // The file of the shell and the list of ShellScene are two places.
    void shellQmlHasEveryFunctionOfTheScene()
    {
        QFile file(QFINDTESTDATA("../shell/shell.qml"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray source = file.readAll();
        const qsizetype from = source.indexOf("id: ipcScene");
        const qsizetype to = source.indexOf("\n    }\n", from);
        QVERIFY(from >= 0 && to > from);
        const QByteArray scene = source.mid(from, to - from);
        for (const QByteArrayView function : ShellScene::functions()) {
            const QRegularExpression declaration(
                QStringLiteral("function %1\\([^)]*\\): bool \\{").arg(QLatin1StringView(function)));
            QVERIFY2(declaration.match(QString::fromUtf8(scene)).hasMatch(), function.constData());
        }
        QVERIFY(scene.contains("ShellScene.attach(ipcScene);"));
        QVERIFY(scene.contains("ShellScene.detach(ipcScene)"));
        QVERIFY(source.contains("onSessionLockedChanged: ShellScene.setSceneLocked(ipcScene, root.sessionLocked)"));
        // The reloads wait for the second one, also right after a reload.
        QVERIFY(source.contains("onLockInUseChanged: ShellScene.setLockInUse(ipcScene, root.lockInUse)"));
        QVERIFY(scene.contains("ShellScene.setLockInUse(ipcScene, root.lockInUse);"));
        QVERIFY(source.contains("readonly property bool lockInUse: sessionCoordinator.lockInUse"));
        // A target in QML would end with the scene, and have no lock class.
        QVERIFY(!source.contains("IpcTarget {"));
    }
};

QTEST_MAIN(TestShellIpc)
#include "test_shell_ipc.moc"
