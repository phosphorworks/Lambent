// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The targets of `lambentctl` over a real socket: each function of each
// target with the session unlocked, locked, and with a dialog open. The
// controllers are the ones of the shell. Only the QML scene is a stand-in.

#include "AppearanceIpcTarget.h"
#include "AppearancePublisher.h"
#include "AudioControl.h"
#include "BarController.h"
#include "ColorModeController.h"
#include "FileChooserPortal.h"
#include "GlobalShortcutsPortal.h"
#include "LauncherController.h"
#include "NotificationController.h"
#include "OsdController.h"
#include "PickerController.h"
#include "ipc/AppearanceControlTarget.h"
#include "ipc/PanelIpcTargets.h"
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
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QScreen>
#include <QSet>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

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
    /// The name of the focused screen. Empty: the primary one.
    QString focusedName;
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
        const QList<QScreen*> all = screens();
        const auto found = std::ranges::find(all, focusedName, &QScreen::name);
        return found == all.cend() ? primary() : *found;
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

    Q_INVOKABLE bool showPanel(const QString& id, const QString& page, const QString& output)
    {
        return opens(QStringLiteral("show %1/%2/%3").arg(id, page, output)) && page != QLatin1String("none-such");
    }
    Q_INVOKABLE bool togglePanel(const QString& id, const QString& page, const QString& output)
    {
        return opens(QStringLiteral("toggle %1/%2/%3").arg(id, page, output)) && page != QLatin1String("none-such");
    }
    Q_INVOKABLE bool hidePanel(const QString& id)
    {
        return notes(QStringLiteral("hide ") + id);
    }
    Q_INVOKABLE bool openLauncher(const QString& query, const QString& filter, const QString& category,
                                  const QString& output)
    {
        return opens(QStringLiteral("launcher %1/%2/%3/%4").arg(query, filter, category, output));
    }
    Q_INVOKABLE bool openAppWindows(const QString& appId)
    {
        return opens(QStringLiteral("app ") + appId);
    }
    Q_INVOKABLE bool showCheatsheet(const QString& output)
    {
        return notes(QStringLiteral("show cheatsheet ") + output);
    }
    Q_INVOKABLE bool toggleCheatsheet(const QString& screenName)
    {
        return notes(QStringLiteral("toggle cheatsheet ") + screenName);
    }
    Q_INVOKABLE bool hideCheatsheet()
    {
        return notes(QStringLiteral("hide cheatsheet"));
    }
    Q_INVOKABLE bool showOverview(const QString& output)
    {
        return opens(QStringLiteral("show overview ") + output);
    }
    Q_INVOKABLE bool toggleOverview(const QString& output)
    {
        return opens(QStringLiteral("toggle overview ") + output);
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
    /// The kinds that it was asked for while it accepts none.
    QStringList refused;
    /// Each display as "kind/value/active/output".
    QStringList shown;
    Q_INVOKABLE QVariant show(const QVariant& kind, const QVariant& value, const QVariant& active,
                              const QVariant& output)
    {
        if (accepts) {
            kinds.append(kind.toString());
            shown.append(
                QStringList{kind.toString(), value.toString(), active.toString(), output.toString()}.join(u'/'));
        } else {
            refused.append(kind.toString());
        }
        return accepts;
    }
};

/// Two outputs, an input and two apps that play. It makes no sound.
class FakeAudio final : public AudioControl
{
    Q_OBJECT
public:
    AudioState now{.available = true,
                   .outputId = QStringLiteral("speaker"),
                   .inputId = QStringLiteral("mic"),
                   .outputs = {{QStringLiteral("speaker"), QStringLiteral("Speaker"), 40, false},
                               {QStringLiteral("hdmi"), QStringLiteral("Monitor"), 80, true}},
                   .inputs = {{QStringLiteral("mic"), QStringLiteral("Microphone"), 60, false}},
                   .streams = {{QStringLiteral("71"), QStringLiteral("Player"), QStringLiteral("Halcyon"), 100, false,
                                QString(), true},
                               {QStringLiteral("72"), QStringLiteral("Game"), QStringLiteral("Sound"), 50, false,
                                QStringLiteral("hdmi"), false}}};
    int writes = 0;

    [[nodiscard]] AudioState state() const override
    {
        return now;
    }
    void setVolume(Kind kind, const QString& id, int percent) override
    {
        change(kind, id, [percent](auto& entry) {
            entry.volume = percent;
        });
    }
    void setMuted(Kind kind, const QString& id, bool muted) override
    {
        change(kind, id, [muted](auto& entry) {
            entry.muted = muted;
        });
    }
    void setDefault(Kind kind, const QString& id) override
    {
        (kind == Kind::Output ? now.outputId : now.inputId) = id;
        ++writes;
        Q_EMIT changed();
    }
    bool moves = true;
    [[nodiscard]] bool setStreamOutput(const QString& id, const QString& outputId) override
    {
        if (!moves) {
            return false;
        }
        std::ranges::find(now.streams, id, &AudioStream::id)->outputId = outputId;
        ++writes;
        Q_EMIT changed();
        return true;
    }

private:
    template<typename Change>
    void change(Kind kind, const QString& id, const Change& change)
    {
        if (kind == Kind::Stream) {
            change(*std::ranges::find(now.streams, id, &AudioStream::id));
        } else {
            change(*std::ranges::find(kind == Kind::Output ? now.outputs : now.inputs, id, &AudioDevice::id));
        }
        ++writes;
        Q_EMIT changed();
    }
};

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

/// The objects that main() makes, in its order, and a client.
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
                            .screens = &screens,
                            .popouts = &popouts,
                            .bar = &bar,
                            .osd = &osd,
                            .audio = &audio,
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
    FakeAudio audio;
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

/// A call with arguments that are valid, in the order of a session that works. A
/// function can have more than one row.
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
    const QString output = QGuiApplication::screens().constLast()->name();
    return {
        {QStringLiteral("appearance.get"), {}, allowed},
        {QStringLiteral("appearance.set"), {QStringLiteral("edge"), QStringLiteral("top")}},
        {QStringLiteral("appearance.applyPreset"), {QStringLiteral("paper")}},
        {QStringLiteral("appearance.setColorMode"), {QStringLiteral("dark")}, allowed},
        {QStringLiteral("appearance.setPalette"), {QStringLiteral("fjord")}},
        {QStringLiteral("appearance.setWallpaper"), {image}},
        {QStringLiteral("appearance.moveWidget"), {QStringLiteral("clock"), QStringLiteral("left"), -1}},
        // The setters fail while Appearance is open, so it opens after them.
        {QStringLiteral("panels.show"), {QStringLiteral("appearance")}},
        {QStringLiteral("appearance.apply"), {}},
        {QStringLiteral("appearance.discard"), {}},
        {QStringLiteral("audio.status"), {}, allowed},
        {QStringLiteral("audio.outputs"), {}, allowed},
        {QStringLiteral("audio.inputs"), {}, allowed},
        {QStringLiteral("audio.streams"), {}},
        {QStringLiteral("audio.setVolume"), {50, false}, allowed},
        {QStringLiteral("audio.changeVolume"), {5, false}, allowed},
        {QStringLiteral("audio.setMuted"), {true, false}, allowed},
        {QStringLiteral("audio.toggleMuted"), {false}, allowed},
        {QStringLiteral("audio.setInputVolume"), {50, false}, allowed},
        {QStringLiteral("audio.changeInputVolume"), {-5, false}, allowed},
        {QStringLiteral("audio.setInputMuted"), {true, false}, allowed},
        {QStringLiteral("audio.toggleInputMuted"), {false}, allowed},
        {QStringLiteral("audio.setOutput"), {QStringLiteral("hdmi")}, allowed},
        {QStringLiteral("audio.setInput"), {QStringLiteral("mic")}, allowed},
        {QStringLiteral("audio.setStreamVolume"), {QStringLiteral("71"), 30}},
        {QStringLiteral("audio.setStreamMuted"), {QStringLiteral("71"), true}},
        {QStringLiteral("audio.setStreamOutput"), {QStringLiteral("71")}},
        {QStringLiteral("audio.setStreamOutput"), {QStringLiteral("71"), QStringLiteral("hdmi")}},
        {QStringLiteral("bar.activate"), {QStringLiteral("clock")}, refused, {}, true},
        {QStringLiteral("cheatsheet.show"), {}, refused, {}, true},
        {QStringLiteral("cheatsheet.show"), {output}, refused, {}, true},
        {QStringLiteral("cheatsheet.toggle"), {}, refused, {}, true},
        {QStringLiteral("cheatsheet.toggle"), {output}, refused, {}, true},
        {QStringLiteral("cheatsheet.toggleForScreen"), {QStringLiteral("DP-1")}, Lock::Reduced},
        {QStringLiteral("cheatsheet.hide"), {}, allowed},
        {QStringLiteral("dashboard.show"), {}, refused, {}, true},
        {QStringLiteral("dashboard.show"), {output}, refused, {}, true},
        {QStringLiteral("dashboard.toggle"), {}, refused, {}, true},
        {QStringLiteral("dashboard.toggle"), {output}, refused, {}, true},
        {QStringLiteral("dashboard.hide"), {}, allowed},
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
        {QStringLiteral("launcher.show"), {output}, refused, {}, true},
        {QStringLiteral("launcher.open"), {}, refused, {}, true},
        {QStringLiteral("launcher.open"),
         {QStringLiteral("fire"), QStringLiteral("emoji"), QString(), output},
         refused,
         {},
         true},
        {QStringLiteral("launcher.toggle"), {}, refused, {}, true},
        {QStringLiteral("launcher.toggle"), {output}, refused, {}, true},
        {QStringLiteral("launcher.hide"), {}, allowed},
        {QStringLiteral("lock.lock"), {}, allowed},
        {QStringLiteral("notifications.send"), {QStringLiteral("Build"), QStringLiteral("done")}, allowed},
        {QStringLiteral("notifications.send"),
         {QStringLiteral("Build"), QStringLiteral("done"),
          QJsonObject{{QStringLiteral("urgency"), QStringLiteral("low")}}},
         allowed},
        {QStringLiteral("osd.show"), {QStringLiteral("volume"), 40}, refused},
        {QStringLiteral("osd.show"), {QStringLiteral("volume"), 40, true, output}, refused},
        {QStringLiteral("panels.show"), {QStringLiteral("power")}, refused, {}, true},
        {QStringLiteral("panels.show"), {QStringLiteral("status"), QStringLiteral("wifi")}, refused, {}, true},
        {QStringLiteral("panels.show"),
         {QStringLiteral("quick-settings"), QStringLiteral("audio"), output},
         refused,
         {},
         true},
        {QStringLiteral("panels.toggle"), {QStringLiteral("notifications")}, refused, {}, true},
        {QStringLiteral("panels.toggle"), {QStringLiteral("whats-new"), QString(), output}, refused, {}, true},
        // Appearance opens over another surface.
        {QStringLiteral("panels.show"), {QStringLiteral("appearance")}},
        {QStringLiteral("panels.toggle"), {QStringLiteral("appearance")}},
        {QStringLiteral("panels.hide"), {}, allowed},
        {QStringLiteral("panels.hide"), {QStringLiteral("notifications")}, allowed},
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
            expected.removeDuplicates();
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
        QCOMPARE(shell.osdHost.shown,
                 (QStringList{QStringLiteral("volume/40//"),
                              QString(QStringLiteral("volume/0//") + QGuiApplication::screens().constLast()->name())}));
        const QString output = QGuiApplication::screens().constLast()->name();
        for (const QString& call :
             {QStringLiteral("show launcher//"), QString(QStringLiteral("toggle launcher//") + output),
              QStringLiteral("launcher ///"), QString(QStringLiteral("launcher fire/emoji//") + output),
              QString(QStringLiteral("app ") + kApp), QStringLiteral("toggle cheatsheet DP-1"),
              QString(QStringLiteral("show cheatsheet ") + output), QString(QStringLiteral("show overview ") + output),
              QStringLiteral("toggle notification//"), QStringLiteral("lock"), QStringLiteral("show power//"),
              QStringLiteral("show status-icons/wifi/"), QString(QStringLiteral("show controlcenter/audio/") + output),
              QString(QStringLiteral("toggle whats-new//") + output), QStringLiteral("hide "),
              QStringLiteral("hide notification")}) {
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
        QVERIFY(shell.call(QStringLiteral("appearance.setColorMode"), {QStringLiteral("light")}).errorCode.isEmpty());
        compositor ? shell.shellScene.setCompositorLocked(true) : shell.setLocked(true);
        // The scene shows no display over the lock.
        shell.osdHost.accepts = false;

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
            QVERIFY2(settingsFile() == before || row.name == QLatin1String("appearance.setColorMode"),
                     qPrintable(row.name));
        }
        QCOMPARE(setting("colorMode").toString(), QStringLiteral("dark"));
        QVERIFY(!shell.picker.openScreen().size());
        QVERIFY(!shell.fileChooser.isActive());
        // No row above asks for a display. A change of the volume does, and the
        // change is made when the scene refuses the display.
        QCOMPARE(shell.osdHost.refused, QStringList{});
        QCOMPARE(shell.call(QStringLiteral("audio.setVolume"), {20}).result.toObject().value(QStringLiteral("volume")),
                 QJsonValue(20));
        QCOMPARE(shell.osdHost.refused, QStringList{QStringLiteral("volume")});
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

    void theVolumeChanges()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto call = [&shell](const char* name, const QJsonArray& arguments = {}) {
            const IpcReply reply = shell.call(QStringLiteral("audio.") + QLatin1StringView(name), arguments);
            return reply.isError()
                ? reply.errorCode
                : QStringLiteral("%1 %2 %3")
                      .arg(reply.result.toObject().value(QStringLiteral("id")).toString(),
                           QString::number(reply.result.toObject().value(QStringLiteral("volume")).toInt()),
                           reply.result.toObject().value(QStringLiteral("muted")).toBool() ? QStringLiteral("off")
                                                                                           : QStringLiteral("on"));
        };
        QStringList& shown = shell.osdHost.shown;
        QCOMPARE(call("setVolume", {55}), QStringLiteral("speaker 55 on"));
        QCOMPARE(call("changeVolume", {5}), QStringLiteral("speaker 60 on"));
        QCOMPARE(call("changeVolume", {-100}), QStringLiteral("speaker 0 on"));
        QCOMPARE(call("changeVolume", {100}), QStringLiteral("speaker 100 on"));
        // The ends are no error, and nothing is written there.
        const int writes = shell.audio.writes;
        QCOMPARE(call("changeVolume", {5}), QStringLiteral("speaker 100 on"));
        QCOMPARE(shell.audio.writes, writes);
        QCOMPARE(call("toggleMuted"), QStringLiteral("speaker 100 off"));
        QCOMPARE(call("setMuted", {false}), QStringLiteral("speaker 100 on"));
        QCOMPARE(
            shown,
            (QStringList{QStringLiteral("volume/55//"), QStringLiteral("volume/60//"), QStringLiteral("volume/0//"),
                         QStringLiteral("volume/100//"), QStringLiteral("volume/100//"), QStringLiteral("volume/0//"),
                         QStringLiteral("volume/100//")}));
        shown.clear();
        QCOMPARE(call("setInputVolume", {30}), QStringLiteral("mic 30 on"));
        QCOMPARE(call("changeInputVolume", {10}), QStringLiteral("mic 40 on"));
        QCOMPARE(call("toggleInputMuted"), QStringLiteral("mic 40 off"));
        QCOMPARE(call("setInputMuted", {false}), QStringLiteral("mic 40 on"));
        QCOMPARE(shown,
                 (QStringList{QStringLiteral("mic/1/true/"), QStringLiteral("mic/1/true/"),
                              QStringLiteral("mic/0/false/"), QStringLiteral("mic/1/true/")}));
        shown.clear();
        QCOMPARE(call("setVolume", {20, false}), QStringLiteral("speaker 20 on"));
        QCOMPARE(shown, QStringList{});
        // The change counts when nothing can show.
        shell.osdHost.accepts = false;
        QCOMPARE(call("setVolume", {25}), QStringLiteral("speaker 25 on"));

        // An amplified volume does not go down with a step up.
        shell.audio.now.outputs.first().volume = 130;
        QCOMPARE(call("changeVolume", {5}), QStringLiteral("speaker 130 on"));
        QCOMPARE(call("changeVolume", {0}), QStringLiteral("speaker 130 on"));
        QCOMPARE(call("changeVolume", {-5}), QStringLiteral("speaker 100 on"));

        QCOMPARE(call("setOutput", {QStringLiteral("hdmi")}), QStringLiteral("hdmi 80 off"));
        QCOMPARE(call("setVolume", {10}), QStringLiteral("hdmi 10 off"));
        for (const char* name : {"setOutput", "setInput"}) {
            QCOMPARE(call(name, {QStringLiteral("none")}), QStringLiteral("NO_DEVICE"));
            QCOMPARE(call(name, {QString()}), QStringLiteral("NO_DEVICE"));
        }
        for (const char* name : {"setVolume", "setInputVolume"}) {
            QCOMPARE(call(name, {101}), QStringLiteral("INVALID_ARG"));
            QCOMPARE(call(name, {-1}), QStringLiteral("INVALID_ARG"));
        }
        QCOMPARE(call("changeVolume", {101}), QStringLiteral("INVALID_ARG"));

        // No default device, and then no service.
        shell.audio.now.outputId.clear();
        shell.audio.now.inputId.clear();
        const char* const setters[] = {"toggleMuted", "toggleInputMuted"};
        for (const char* name : setters) {
            QCOMPARE(call(name), QStringLiteral("NO_DEVICE"));
        }
        shell.audio.now = {};
        for (const char* name : setters) {
            QCOMPARE(call(name), QStringLiteral("UNAVAILABLE"));
        }
        for (const char* name : {"outputs", "inputs", "streams"}) {
            QCOMPARE(call(name), QStringLiteral("UNAVAILABLE"));
        }
        const QJsonObject status = shell.call(QStringLiteral("audio.status")).result.toObject();
        QCOMPARE(status,
                 (QJsonObject{{QStringLiteral("available"), false},
                              {QStringLiteral("output"), QJsonValue::Null},
                              {QStringLiteral("input"), QJsonValue::Null}}));
    }

    void theListsOfTheSound()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QJsonObject status = shell.call(QStringLiteral("audio.status")).result.toObject();
        QCOMPARE(status.value(QStringLiteral("output")).toObject(),
                 (QJsonObject{{QStringLiteral("id"), QStringLiteral("speaker")},
                              {QStringLiteral("name"), QStringLiteral("Speaker")},
                              {QStringLiteral("volume"), 40},
                              {QStringLiteral("muted"), false}}));
        const QJsonArray outputs = shell.call(QStringLiteral("audio.outputs")).result.toArray();
        QCOMPARE(outputs.size(), 2);
        QCOMPARE(outputs.at(1).toObject(),
                 (QJsonObject{{QStringLiteral("id"), QStringLiteral("hdmi")},
                              {QStringLiteral("name"), QStringLiteral("Monitor")},
                              {QStringLiteral("default"), false}}));
        QVERIFY(outputs.at(0).toObject().value(QStringLiteral("default")).toBool());
        QCOMPARE(shell.call(QStringLiteral("audio.inputs")).result.toArray().size(), 1);

        const QString first = QStringLiteral("71");
        const auto stream = [&shell](const char* name, const QJsonArray& arguments) {
            return shell.call(QStringLiteral("audio.") + QLatin1StringView(name), arguments);
        };
        QCOMPARE(stream("setStreamVolume", {first, 30}).result.toObject().value(QStringLiteral("volume")).toInt(), 30);
        QVERIFY(stream("setStreamMuted", {first, true}).result.toObject().value(QStringLiteral("muted")).toBool());
        const auto outputOf = [](const IpcReply& reply) {
            return reply.result.toObject().value(QStringLiteral("outputId")).toString();
        };
        QCOMPARE(outputOf(stream("setStreamOutput", {first, QStringLiteral("hdmi")})), QStringLiteral("hdmi"));
        const IpcReply back = stream("setStreamOutput", {first});
        QVERIFY(!back.isError());
        QCOMPARE(outputOf(back), QString());
        QCOMPARE(stream("setStreamOutput", {first, QStringLiteral("mic")}).errorCode, QStringLiteral("NO_DEVICE"));
        QCOMPARE(stream("setStreamOutput", {QStringLiteral("72")}).errorCode, QStringLiteral("NOT_SUPPORTED"));
        QCOMPARE(stream("setStreamMuted", {QStringLiteral("9"), true}).errorCode, QStringLiteral("NO_STREAM"));
        QCOMPARE(stream("setStreamVolume", {first, 101}).errorCode, QStringLiteral("INVALID_ARG"));
        const QJsonArray streams = shell.call(QStringLiteral("audio.streams")).result.toArray();
        QCOMPARE(streams.at(0).toObject().value(QStringLiteral("title")).toString(), QStringLiteral("Halcyon"));
        QCOMPARE(shell.osdHost.shown, QStringList{});

        // A move that the service refuses is an error.
        shell.audio.moves = false;
        QCOMPARE(stream("setStreamOutput", {first, QStringLiteral("hdmi")}).errorCode, QStringLiteral("UNAVAILABLE"));
        // A volume that is not known is no 0, and a step does not start there.
        shell.audio.now.outputs.first().volume.reset();
        shell.audio.now.streams.first().volume.reset();
        const int writes = shell.audio.writes;
        QCOMPARE(shell.call(QStringLiteral("audio.status"))
                     .result.toObject()
                     .value(QStringLiteral("output"))
                     .toObject()
                     .value(QStringLiteral("volume")),
                 QJsonValue(QJsonValue::Null));
        QCOMPARE(stream("changeVolume", {5}).errorCode, QStringLiteral("UNAVAILABLE"));
        QCOMPARE(stream("setStreamVolume", {first, 5}).errorCode, QStringLiteral("UNAVAILABLE"));
        QCOMPARE(stream("setStreamMuted", {first, true}).errorCode, QStringLiteral("UNAVAILABLE"));
        QCOMPARE(shell.audio.writes, writes);
        // A move needs no volume.
        shell.audio.moves = true;
        QVERIFY(!stream("setStreamOutput", {first, QStringLiteral("hdmi")}).isError());
    }

    // The event comes for a change of the default devices only, once for each,
    // also for the change of another program.
    void theSoundTellsItsChanges()
    {
        Shell shell;
        QVERIFY(shell.start());
        QList<QJsonObject> events;
        connect(&shell.client, &PhosphorIpc::IpcClient::eventReceived, &shell.client,
                [&events](qint64, const QString&, const QString&, const QJsonArray& arguments) {
                    events.append(arguments.at(0).toObject());
                });
        std::optional<IpcReply> subscribed;
        shell.client.subscribe(QStringLiteral("audio"), QStringLiteral("changed"), [&subscribed](const IpcReply& r) {
            subscribed = r;
        });
        QTRY_VERIFY(subscribed.has_value());
        QVERIFY2(!subscribed->isError(), qPrintable(subscribed->errorMessage));
        QVERIFY(!shell.call(QStringLiteral("audio.setVolume"), {70}).isError());
        QTRY_COMPARE(events.size(), 1);
        QCOMPARE(events.at(0),
                 (QJsonObject{{QStringLiteral("output"),
                               QJsonObject{{QStringLiteral("id"), QStringLiteral("speaker")},
                                           {QStringLiteral("volume"), 70},
                                           {QStringLiteral("muted"), false}}},
                              {QStringLiteral("input"),
                               QJsonObject{{QStringLiteral("id"), QStringLiteral("mic")},
                                           {QStringLiteral("volume"), 60},
                                           {QStringLiteral("muted"), false}}}}));
        // Not for an app, or for a device that is not the default.
        shell.audio.setVolume(AudioControl::Kind::Stream, QStringLiteral("71"), 10);
        shell.audio.setVolume(AudioControl::Kind::Output, QStringLiteral("hdmi"), 10);
        shell.audio.setMuted(AudioControl::Kind::Input, QStringLiteral("mic"), true);
        QTRY_COMPARE(events.size(), 2);
        QVERIFY(events.at(1).value(QStringLiteral("input")).toObject().value(QStringLiteral("muted")).toBool());
    }

    // Each monitor has a bar with the widget.
    void aWidgetOpensOnTheFocusedMonitor()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QString id = QStringLiteral("tray-of-two");
        shell.bar.registry().registerFactory(std::make_shared<FakeWidgetFactory>(id));
        const QList<QScreen*> screens = QGuiApplication::screens();
        QVERIFY(screens.size() >= 2);
        std::vector<std::unique_ptr<QQuickWindow>> windows;
        QHash<QString, QQuickItem*> widgets;
        for (QScreen* screen : screens) {
            auto& window = windows.emplace_back(std::make_unique<QQuickWindow>());
            window->setScreen(screen);
            QQmlEngine::setContextForObject(window->contentItem(), shell.engine.rootContext());
            QQuickItem* widget = shell.bar.createWidgetFor(id, window->contentItem());
            QVERIFY(widget);
            widget->setParentItem(window->contentItem());
            widgets.insert(screen->name(), widget);
        }
        QSignalSpy activated(&shell.bar, &BarController::widgetActivated);
        for (QScreen* screen : screens) {
            shell.screens.focusedName = screen->name();
            QCOMPARE(shell.call(QStringLiteral("bar.activate"), {id}).errorCode, QString());
            QCOMPARE(activated.takeLast().at(1).value<QQuickItem*>(), widgets.value(screen->name()));
        }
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
                function showPanel(id: string, page: string, output: string): bool {
                    last = id;
                    return id === "launcher";
                }
                function openLauncher(query: string, filter: string, category: string, output: string): bool {
                    last = query + "/" + filter + "/" + category + "/" + output;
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
        QCOMPARE(scene.ask("showPanel", QStringLiteral("launcher"), QString(), QString()), std::optional<bool>(true));
        QCOMPARE(scene.ask("showPanel", QStringLiteral("power"), QString(), QString()), std::optional<bool>(false));
        QCOMPARE(scene.ask("openLauncher", QStringLiteral("a"), QString(), QStringLiteral("c"), QStringLiteral("d")),
                 std::optional<bool>(true));
        QCOMPARE(object->property("last").toString(), QStringLiteral("a//c/d"));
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
        QCOMPARE(shell.scene->calls, QStringList{QStringLiteral("show launcher//")});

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
        const QStringList others{QStringLiteral("lock.lock"), QStringLiteral("filepicker.open"),
                                 QStringLiteral("filepicker.save"), QStringLiteral("filepicker.saveFiles"),
                                 QStringLiteral("filepicker.folder")};
        for (const Row& row : rows(m_image)) {
            if (row.dialogBlocks || others.contains(row.name) || row.arguments.contains(QStringLiteral("appearance"))) {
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
            QTest::addRow("%s %s", name, QJsonDocument(arguments).toJson(QJsonDocument::Compact).constData())
                << QString::fromLatin1(name) << arguments << QString::fromLatin1(argument);
        };
        const QString bad = QStringLiteral("none-such");
        row("appearance.set", {bad, 1}, "key");
        row("appearance.set", {QStringLiteral("edge"), bad}, "value");
        row("appearance.set", {QStringLiteral("dockIconSize"), 400}, "value");
        row("appearance.set", {QStringLiteral("motion"), bad}, "value");
        row("appearance.applyPreset", {bad}, "id");
        row("appearance.setColorMode", {bad}, "mode");
        row("appearance.setPalette", {bad}, "name");
        row("appearance.setWallpaper", {QStringLiteral("red.png")}, "path");
        row("appearance.moveWidget", {QStringLiteral("clock"), bad, 0}, "region");
        const auto option = [&row](const char* name, const QJsonValue& value) {
            row("notifications.send", {QStringLiteral("a"), QString(), QJsonObject{{QString::fromLatin1(name), value}}},
                "options");
        };
        option("none-such", 1);
        option("icon", 1);
        option("urgency", QStringLiteral("high"));
        option("urgency", 1);
        option("timeout", -2);
        option("timeout", 1.5);
        option("timeout", QStringLiteral("10"));
        option("replacesId", 4294967296.0);
        row("panels.show", {bad}, "id");
        row("panels.show", {QString()}, "id");
        row("panels.toggle", {bad}, "id");
        row("panels.hide", {bad}, "id");
        row("panels.show", {QStringLiteral("power"), bad}, "page");
        row("panels.show", {QStringLiteral("quick-settings"), bad}, "page");
        row("panels.show", {QStringLiteral("status"), bad}, "page");
        row("panels.toggle", {QStringLiteral("status"), bad}, "page");
        row("filepicker.saveFiles", {QString(), QJsonArray{QStringLiteral("../a")}, QString()}, "files");
        row("osd.show", {bad, 1}, "kind");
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

    // The function table has the palettes and the color modes, and the store
    // decides. A value that only one of them has fails here.
    void theTablesHaveTheValuesOfTheStore()
    {
        Shell shell;
        const auto infos = shell.router.functionInfo(QStringLiteral("appearance"));
        const auto valuesOf = [&infos](QLatin1StringView function) {
            const auto info = std::ranges::find(infos, function, &PhosphorIpc::IpcFunctionInfo::name);
            return info == infos.cend() ? QJsonArray() : info->arguments.constFirst().allowedValues;
        };
        const QJsonArray palettes = valuesOf(QLatin1StringView("setPalette"));
        QVERIFY(!palettes.isEmpty());
        for (const auto& value : palettes) {
            QVariantMap values{{QStringLiteral("palette"), value.toVariant()}};
            if (value == QLatin1String("library")) {
                values.insert(QStringLiteral("libraryPaletteName"), QStringLiteral("Evening"));
                values.insert(QStringLiteral("libraryPalette"),
                              QVariantMap{{QStringLiteral("surface"), QStringLiteral("#181b29")},
                                          {QStringLiteral("primary"), QStringLiteral("#e6a361")}});
            }
            QVariantMap result;
            QVERIFY2(AppearanceStore::validate(values, result), qPrintable(value.toString()));
        }
        const QJsonArray keys = valuesOf(QLatin1StringView("set"));
        QCOMPARE(keys, QJsonArray::fromStringList(AppearanceControlTarget::plainKeys()));
        QVERIFY(keys.contains(QStringLiteral("dockEdge")));
        QVERIFY(!keys.contains(QStringLiteral("palette")));
    }

    // Each key goes over the socket with a value of its own, so the numbers and
    // the maps survive the JSON.
    void setWritesEachPlainSetting()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QVariantMap defaults = AppearanceStore::defaults();
        for (const QString& key : AppearanceControlTarget::plainKeys()) {
            const IpcReply reply =
                shell.call(QStringLiteral("appearance.set"), {key, QJsonValue::fromVariant(defaults.value(key))});
            QVERIFY2(!reply.isError(), qPrintable(key + reply.errorMessage));
        }
        const QList<std::pair<const char*, QJsonValue>> changes{
            {"edge", QStringLiteral("bottom")},
            {"uiFont", QStringLiteral("Inter")},
            {"motion", false},
            {"dockIconSize", 48},
            {"gap", 12},
            {"dockEdge", QStringLiteral("left")},
        };
        for (const auto& [key, value] : changes) {
            QVERIFY2(!shell.call(QStringLiteral("appearance.set"), {QString::fromLatin1(key), value}).isError(), key);
            QCOMPARE(QJsonValue::fromVariant(setting(key)), value);
        }
        // The reason names the values that the setting takes.
        const IpcReply wrong =
            shell.call(QStringLiteral("appearance.set"), {QStringLiteral("edge"), QStringLiteral("left")});
        QVERIFY2(wrong.errorMessage.contains(QStringLiteral("top, bottom")), qPrintable(wrong.errorMessage));
    }

    // A setting with more steps, or one that the shell computes.
    void setRefusesTheSettingsWithMoreSteps()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QList<std::pair<const char*, const char*>> keys{
            {"palette", "setPalette"},
            {"includedPalette", "setPalette"},
            {"colorMode", "setColorMode"},
            {"followSystemColorScheme", "setColorMode"},
            {"wallpapers", "setWallpaper"},
            {"paletteScreen", "computes"},
            {"paletteBeforeWallpaper", "computes"},
            {"libraryPaletteFormat", "computes"},
            {"wallpaperColors", "computes"},
            {"wallpaperPalette", "computes"},
            {"wallpaperTraits", "computes"},
        };
        const QVariantMap defaults = AppearanceStore::defaults();
        for (const auto& [name, hint] : keys) {
            const QString key = QString::fromLatin1(name);
            QVERIFY2(defaults.contains(key), name);
            const IpcReply reply =
                shell.call(QStringLiteral("appearance.set"), {key, QJsonValue::fromVariant(defaults.value(key))});
            QCOMPARE(reply.errorCode, QStringLiteral("INVALID_ARG"));
            QCOMPARE(reply.errorDetail.value(QStringLiteral("argument")).toString(), QStringLiteral("key"));
            QVERIFY2(reply.errorMessage.contains(QLatin1StringView(hint)), qPrintable(reply.errorMessage));
        }
        QCOMPARE(qsizetype(keys.size()) + AppearanceControlTarget::plainKeys().size(), defaults.size());
    }

    // A change would go into the preview of the user, and Discard would drop it.
    void anOpenAppearanceRefusesEachSetter()
    {
        Shell shell;
        QVERIFY(shell.start());
        QVERIFY(!shell.call(QStringLiteral("dock.pin"), {kApp}).isError());
        QVERIFY(!shell.call(QStringLiteral("panels.show"), {QStringLiteral("appearance")}).isError());
        auto* store = AppearanceStore::create(nullptr, nullptr);
        QVERIFY(store->editing());
        const QByteArray before = settingsFile();
        const QVariantMap preview = store->values();
        int setters = 0;
        for (const Row& row : rows(m_image)) {
            if (!row.name.startsWith(QLatin1String("appearance.set"))
                && row.name != QLatin1String("appearance.applyPreset")
                && row.name != QLatin1String("appearance.moveWidget") && row.name != QLatin1String("dock.pin")
                && row.name != QLatin1String("dock.unpin")) {
                continue;
            }
            ++setters;
            const IpcReply reply = shell.call(row.name, row.arguments);
            QVERIFY2(reply.errorCode == QLatin1String("BUSY"), qPrintable(row.name + reply.errorCode));
            QVERIFY2(reply.errorMessage.contains(QStringLiteral("Appearance is open")), qPrintable(reply.errorMessage));
        }
        QCOMPARE(setters, 8);
        QCOMPARE(settingsFile(), before);
        QCOMPARE(store->values(), preview);
        QVERIFY(!shell.call(QStringLiteral("appearance.discard")).isError());
        QVERIFY(!shell.call(QStringLiteral("appearance.set"), {QStringLiteral("glow"), false}).isError());
    }

    void anUnknownMonitorIsAnError()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QString bad = QStringLiteral("NONE-1");
        const QList<std::pair<const char*, QJsonArray>> calls{
            {"launcher.show", {bad}},
            {"launcher.toggle", {bad}},
            {"launcher.open", {QString(), QString(), QString(), bad}},
            {"cheatsheet.show", {bad}},
            {"cheatsheet.toggle", {bad}},
            {"dashboard.show", {bad}},
            {"dashboard.toggle", {bad}},
            {"panels.show", {QStringLiteral("power"), QString(), bad}},
            {"panels.toggle", {QStringLiteral("appearance"), QString(), bad}},
        };
        for (const auto& [name, arguments] : calls) {
            const IpcReply reply = shell.call(QString::fromLatin1(name), arguments);
            QVERIFY2(reply.errorCode == QLatin1String("NO_OUTPUT"), name);
            QCOMPARE(reply.errorDetail.value(QStringLiteral("argument")).toString(), QStringLiteral("output"));
            QVERIFY(reply.errorMessage.contains(QGuiApplication::primaryScreen()->name()));
        }
        QCOMPARE(shell.scene->calls, QStringList{});
    }

    void appearanceOpensOnTheFocusedMonitor()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QString first = QGuiApplication::screens().constFirst()->name();
        const QString last = QGuiApplication::screens().constLast()->name();
        const auto call = [&shell](const char* name, const QString& output = {}) {
            return !shell.call(QString::fromLatin1(name), {QStringLiteral("appearance"), QString(), output}).isError();
        };
        shell.screens.focusedName = last;
        QVERIFY(call("panels.show"));
        QCOMPARE(shell.picker.openScreen(), last);
        // The window can change the focus. It stays, and a toggle closes it.
        shell.screens.focusedName = first;
        QVERIFY(call("panels.show"));
        QCOMPARE(shell.picker.openScreen(), last);
        QVERIFY(call("panels.toggle"));
        QCOMPARE(shell.picker.openScreen(), QString());
        QVERIFY(call("panels.show"));
        QCOMPARE(shell.picker.openScreen(), first);
        QVERIFY(call("panels.toggle", last));
        QCOMPARE(shell.picker.openScreen(), last);
        QVERIFY(!shell.call(QStringLiteral("panels.hide"), {QStringLiteral("power")}).isError());
        QCOMPARE(shell.picker.openScreen(), last);
        QVERIFY(!shell.call(QStringLiteral("panels.hide")).isError());
        QCOMPARE(shell.picker.openScreen(), QString());
        // Also while the user looks at the desktop.
        for (const char* command : {"panels.hide", "panels.toggle"}) {
            QVERIFY(!shell.call(QStringLiteral("panels.show"), {QStringLiteral("appearance")}).isError());
            QVERIFY(shell.picker.setProperty("desktopPreview", true));
            QVERIFY(!shell.call(QString::fromLatin1(command), {QStringLiteral("appearance")}).isError());
            QCOMPARE(shell.picker.openScreen(), QString());
            QVERIFY(!shell.picker.property("desktopPreview").toBool());
        }
    }

    void aNotificationTakesItsOptions()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto send = [&shell](const QString& summary, const QJsonObject& options) {
            return shell.call(QStringLiteral("notifications.send"), {summary, QStringLiteral("text"), options});
        };
        const IpcReply first = send(QStringLiteral("one"),
                                    {{QStringLiteral("urgency"), QStringLiteral("critical")},
                                     {QStringLiteral("icon"), QStringLiteral("battery")},
                                     {QStringLiteral("timeout"), 0}});
        QVERIFY2(!first.isError(), qPrintable(first.errorMessage));
        const int id = first.result.toObject().value(QStringLiteral("id")).toInt();
        QVERIFY(id > 0);
        const auto cell = [&shell](const char* role) {
            const int key = shell.notifications.roleNames().key(role, -1);
            return shell.notifications.data(shell.notifications.index(0), key);
        };
        QCOMPARE(shell.notifications.rowCount(), 1);
        QCOMPARE(cell("urgency").toInt(), 2);
        // The next one takes its place.
        const IpcReply second = send(QStringLiteral("two"), {{QStringLiteral("replacesId"), id}});
        QCOMPARE(second.result.toObject().value(QStringLiteral("id")).toInt(), id);
        QCOMPARE(shell.notifications.rowCount(), 1);
        QCOMPARE(cell("summary").toString(), QStringLiteral("two"));
        QCOMPARE(cell("urgency").toInt(), 1);
    }

    // The page names are in the target and in the surface.
    void quickSettingsHasEachPage()
    {
        QFile file(QFINDTESTDATA("../shell/QuickSettingsSurface.qml"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString source = QString::fromUtf8(file.readAll());
        const qsizetype from = source.indexOf(QStringLiteral("detailPanels: ({"));
        const QString table = source.mid(from, source.indexOf(QStringLiteral("})"), from) - from);
        QStringList pages;
        static const QRegularExpression entry(QStringLiteral("\"(\\w+)\": \\w+"));
        for (const auto& match : entry.globalMatch(table)) {
            pages.append(match.captured(1));
        }
        QCOMPARE(pages, PanelsIpcTarget::quickSettingsPages());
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
        QCOMPARE(shell.call(QStringLiteral("appearance.moveWidget"), {bad, QStringLiteral("left"), 0}).errorCode,
                 QStringLiteral("NO_WIDGET"));
        QCOMPARE(shell.call(QStringLiteral("appearance.setPalette"), {QStringLiteral("library")}).errorCode,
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
        QVERIFY(!shell.call(QStringLiteral("appearance.setWallpaper"), {m_image}).isError());
        QTRY_COMPARE(path(), m_image);
        const auto colors = setting("wallpaperColors").toList();
        QVERIFY(!colors.isEmpty());
        QCOMPARE(QColor(colors.first().toString()).hue(), QColor(0xc0, 0x30, 0x30).hue());

        // A file that is no image fails at once, and the wallpaper stays.
        const IpcReply missing =
            shell.call(QStringLiteral("appearance.setWallpaper"), {m_images.filePath(QStringLiteral("missing.png"))});
        QCOMPARE(missing.errorCode, QStringLiteral("INVALID_ARG"));
        QVERIFY(!missing.errorMessage.isEmpty());
        QCOMPARE(path(), m_image);

        // In a preview, an apply before the wallpaper lands is refused: the
        // end of the preview would drop the wallpaper.
        const QString second = m_images.filePath(QStringLiteral("blue.png"));
        QImage blue(2048, 2048, QImage::Format_RGB32);
        blue.fill(QColor(0x30, 0x40, 0xc0));
        QVERIFY(blue.save(second));
        QVERIFY(!shell.call(QStringLiteral("panels.show"), {QStringLiteral("appearance")}).isError());
        QVERIFY(store->editing());
        // Appearance chooses the wallpaper itself. The library lands the image in
        // the event loop, so the call goes with no loop between them.
        QVERIFY(library()->chooseWallpaper(second, QString(), QStringLiteral("fill")));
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
        const IpcReply edge =
            shell.call(QStringLiteral("appearance.set"), {QStringLiteral("dockEdge"), QStringLiteral("top")});
        const IpcReply mode = shell.call(QStringLiteral("appearance.setColorMode"), {QStringLiteral("light")});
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
        for (const char* name : {"panels.show", "panels.toggle"}) {
            const IpcReply reply = shell.call(QString::fromLatin1(name), {QStringLiteral("appearance")});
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
        QCOMPARE(shell.call(QStringLiteral("appearance.setColorMode"), {QStringLiteral("system")}).errorCode,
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

    // The functions of the drawer are the text of shell.qml itself.
    void thePanelsOfTheScene()
    {
        QFile file(QFINDTESTDATA("../shell/shell.qml"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString source = QString::fromUtf8(file.readAll());
        QString functions;
        const auto take = [&](const QString& name, int indent) {
            const QString space(indent, u' ');
            const QString close = u'\n' + space + QStringLiteral("}\n");
            const qsizetype from = source.indexOf(u'\n' + space + QStringLiteral("function ") + name + u'(');
            const qsizetype to = from < 0 ? -1 : source.indexOf(close, from);
            if (to >= 0) {
                functions += source.mid(from, to + close.size() - from);
            }
            return to >= 0;
        };
        for (const char* name : {"openDrawer", "toggleDrawer", "togglePowerMenu", "toggleControlCenter",
                                 "openLauncherWith", "toggleLauncher", "closeDrawer"}) {
            QVERIFY2(take(QString::fromLatin1(name), 4), name);
        }
        for (const char* name :
             {"showPanel", "togglePanel", "outputFor", "drawerHasScreen", "shows", "hidePanel", "openLauncher"}) {
            QVERIFY2(take(QString::fromLatin1(name), 8), name);
        }
        functions.replace(QStringLiteral("ipcScene."), QStringLiteral("root."));
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(QStringLiteral(R"(
import QtQuick
Item {
    id: root
    property bool sessionLocked: false
    property bool modal: false
    property int _drawerRevision: 0
    property Item _lastPanelSource: null
    property var drawerSpec: null
    property string focused: "A"
    property string gone: ""
    property int popupsClosed: 0
    readonly property string drawerId: root.drawerSpec ? String(root.drawerSpec.id || "") : ""
    readonly property string drawerScreen: root.drawerSpec ? String(root.drawerSpec.screen || "") : ""
    // The page on the screen. A click in the panel changes it.
    property string page: ""
    onDrawerSpecChanged: page = root.drawerSpec ? String(root.drawerSpec.props.initialPanel || "") : ""
    property alias _quickSettingsPage: root.page
    readonly property bool _transientDrawerOpen: root.drawerId === "osd" || root.drawerId === "toast"
    readonly property var popouts: ({ "modalActive": root.modal })
    function named(name) {
        return { "name": name, "geometry": Qt.rect(0, 0, 100, 100) };
    }
    readonly property var bar: ({
        "screenNamed": name => name === root.gone ? null : root.named(name),
        "screenOf": source => root.named(root.focused),
        "anchorCenterFor": source => -1,
        "setOpenPanel": (id, source) => {}
    })
    readonly property var transientDrawer: ({ "stop": () => {}, "dropToast": () => {} })
    readonly property var notificationSurfaces: ({ "handleAllCritical": () => root.popupsClosed += 1 })
    readonly property var sessionCoordinator: ({ "session": null })
    readonly property var statusSurfaces: ({
        "openPage": root.page,
        "show": (page, source, output) => page !== "none" && root.openDrawer("status-icons", "", null, { "initialPanel": page }, source, output, {})
    })
    property Component powerMenuComponent
    property Component paneComponent
    property Component launcherComponent
    function openWhatsNew(source, output): bool {
        return root.openDrawer("whats-new", "", null, {}, source, output, {});
    }
    function toggleWidgetPanel(id: string, source: Item, output: string): bool {
        return root.toggleDrawer(id, "", null, {}, source, output, {});
    }
%1}
)")
                              .arg(functions.replace(QStringLiteral("Popouts."), QStringLiteral("root.popouts."))
                                       .replace(QStringLiteral("ControlCenterRegistry."), QStringLiteral("root.bar."))
                                       .replace(QStringLiteral("BarRegistry."), QStringLiteral("root.bar.")))
                              .toUtf8(),
                          QUrl(QStringLiteral("qrc:/panels-test.qml")));
        const std::unique_ptr<QObject> scene(component.create());
        QVERIFY2(scene, qPrintable(component.errorString()));
        const auto call = [&scene](const char* function, const QString& id, const QString& page = {},
                                   const QString& output = {}) {
            bool done = false;
            return QMetaObject::invokeMethod(scene.get(), function, qReturnArg(done), id, page, output) && done;
        };
        const auto hide = [&scene](const QString& id) {
            bool done = false;
            return QMetaObject::invokeMethod(scene.get(), "hidePanel", qReturnArg(done), id) && done;
        };
        const auto drawer = [&scene] {
            return QStringList{scene->property("drawerId").toString(), scene->property("drawerScreen").toString(),
                               scene->property("page").toString()}
                .join(u'/');
        };
        const auto focus = [&scene](const char* output) {
            return scene->setProperty("focused", QString::fromLatin1(output));
        };
        for (const char* name : {"launcher", "power", "controlcenter", "status-icons", "whats-new", "notification"}) {
            const QString id = QString::fromLatin1(name);
            const QString first = id == QLatin1String("status-icons") ? QStringLiteral("settings") : QString();
            const QString onB = id + QStringLiteral("/B/") + first;
            // Without a name, it opens on the focused monitor. A show never
            // closes it, and moves it only when the call names a monitor.
            QVERIFY(focus("B"));
            QVERIFY(call("showPanel", id));
            QCOMPARE(drawer(), onB);
            const int revision = scene->property("_drawerRevision").toInt();
            QVERIFY(focus("A"));
            QVERIFY(call("showPanel", id));
            QVERIFY(call("showPanel", id, {}, QStringLiteral("B")));
            QCOMPARE(drawer(), onB);
            QCOMPARE(scene->property("_drawerRevision").toInt(), revision);
            // A toggle without a name closes it on each monitor.
            QVERIFY(call("togglePanel", id));
            QCOMPARE(drawer(), QStringLiteral("//"));
            QVERIFY(call("togglePanel", id));
            QCOMPARE(drawer(), QString(id + QStringLiteral("/A/") + first));
            QVERIFY(call("togglePanel", id, {}, QStringLiteral("B")));
            QCOMPARE(drawer(), onB);
            QVERIFY(call("togglePanel", id, {}, QStringLiteral("B")));
            QCOMPARE(drawer(), QStringLiteral("//"));
        }

        // Another page changes the open panel, and its own page closes it.
        const QString center = QStringLiteral("controlcenter");
        const QString audio = QStringLiteral("audio");
        QVERIFY(call("togglePanel", center));
        QVERIFY(call("togglePanel", center, audio));
        QCOMPARE(drawer(), QStringLiteral("controlcenter/A/audio"));
        QVERIFY(call("showPanel", center, audio));
        QCOMPARE(drawer(), QStringLiteral("controlcenter/A/audio"));
        QVERIFY(call("togglePanel", center, audio));
        QCOMPARE(drawer(), QStringLiteral("//"));

        // It stays on its monitor, also when the panel took the focus. The page
        // on the screen counts, not the one that the panel opened with.
        QVERIFY(focus("B"));
        QVERIFY(call("showPanel", center));
        QVERIFY(focus("A"));
        QVERIFY(call("showPanel", center, audio));
        QCOMPARE(drawer(), QStringLiteral("controlcenter/B/audio"));
        QVERIFY(scene->setProperty("page", QString()));
        QVERIFY(call("showPanel", center, audio));
        QCOMPARE(drawer(), QStringLiteral("controlcenter/B/audio"));
        QVERIFY(scene->setProperty("page", QStringLiteral("network")));
        QVERIFY(call("togglePanel", center, QStringLiteral("network")));
        QCOMPARE(drawer(), QStringLiteral("//"));

        // The monitor of the open panel goes. The panel opens on another one.
        QVERIFY(focus("B"));
        QVERIFY(call("showPanel", center, audio));
        QVERIFY(scene->setProperty("gone", QStringLiteral("B")));
        QVERIFY(focus("A"));
        QVERIFY(call("showPanel", center, audio));
        QCOMPARE(drawer(), QStringLiteral("controlcenter/A/audio"));
        QVERIFY(scene->setProperty("gone", QStringLiteral("A")));
        QVERIFY(focus("B"));
        QVERIFY(call("togglePanel", center, audio));
        QCOMPARE(drawer(), QStringLiteral("controlcenter/B/audio"));
        QVERIFY(scene->setProperty("gone", QString()));
        QVERIFY(call("togglePanel", center, audio));
        QCOMPARE(drawer(), QStringLiteral("//"));

        // A hide takes only its own panel, and an empty ID each one.
        QVERIFY(focus("A"));
        QVERIFY(call("showPanel", QStringLiteral("power")));
        QVERIFY(hide(center));
        QCOMPARE(drawer(), QStringLiteral("power/A/"));
        QVERIFY(hide(QString()));
        QCOMPARE(drawer(), QStringLiteral("//"));
        const auto toast = [&scene] {
            return scene->setProperty(
                "drawerSpec",
                QVariantMap{{QStringLiteral("id"), QStringLiteral("toast")}, {QStringLiteral("props"), QVariantMap()}});
        };
        QVERIFY(toast());
        QVERIFY(hide(QString()));
        QCOMPARE(scene->property("drawerId").toString(), QStringLiteral("toast"));
        QCOMPARE(scene->property("popupsClosed").toInt(), 0);
        QVERIFY(hide(QStringLiteral("notification")));
        QCOMPARE(scene->property("drawerId").toString(), QString());
        QCOMPARE(scene->property("popupsClosed").toInt(), 1);

        QVERIFY(scene->setProperty("modal", true));
        QVERIFY(!call("showPanel", QStringLiteral("power")));
        QVERIFY(!call("togglePanel", QStringLiteral("launcher")));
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
