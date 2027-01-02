// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The targets of `lambentctl` over a real socket: each function of each
// target with the session unlocked, locked, and with a dialog open. The
// controllers are the ones of the shell. Only the QML scene is a stand-in.

#include "AirplaneController.h"
#include "AppearanceIpcTarget.h"
#include "AppearancePublisher.h"
#include "AppearanceTemplateFanout.h"
#include "AudioControl.h"
#include "BarController.h"
#include "ColorModeController.h"
#include "DesktopSettings.h"
#include "FakeQuickSettings.h"
#include "FakeRadios.h"
#include "FakeServices.h"
#include "FakeSession.h"
#include "FileChooserPortal.h"
#include "GlobalShortcutsPortal.h"
#include "IdleController.h"
#include "IdleHolds.h"
#include "KeepAwakeController.h"
#include "InhibitPortal.h"
#include "LauncherController.h"
#include "NotificationController.h"
#include "OsdController.h"
#include "PhosphorLiveController.h"
#include "PickerController.h"
#include "PortalDesktopHost.h"
#include "PowerPolicyController.h"
#include "QuickSettingsController.h"
#include "SessionEnd.h"
#include "SessionPower.h"
#include "SettingsFiles.h"
#include "StatusIconsController.h"
#include "StatusIconsSource.h"
#include "SystemBellController.h"
#include "ipc/AppearanceControlTarget.h"
#include "ipc/PanelIpcTargets.h"
#include "ipc/SessionIpcTargets.h"
#include "ipc/ShellIpc.h"
#include "version.h"

#include <PhosphorIpc/IpcClient.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorIpc/IpcSchemaFile.h>
#include <PhosphorLayer/IScreenProvider.h>
#include <PhosphorPaths/SuiteDirectories.h>
#include <PhosphorPopout/IPopoutTransport.h>
#include <PhosphorPopout/PopoutController.h>
#include <PhosphorPopout/PopoutRequest.h>
#include <PhosphorServiceBrightness/BrightnessDevice.h>
#include <PhosphorServiceBrightness/BrightnessHost.h>
#include <PhosphorServiceMpris/MprisHost.h>
#include <PhosphorServiceMpris/MprisPlayer.h>
#include <PhosphorServiceNotifications/NotificationModel.h>
#include <PhosphorServiceNotifications/NotificationServer.h>
#include <PhosphorServiceClipboard/ClipboardService.h>
#include <PhosphorServiceLock/LockService.h>
#include <PhosphorServiceSni/StatusNotifierItem.h>
#include <PhosphorServiceSni/TrayItems.h>
#include <PhosphorShellLauncher/AppStripModel.h>
#include <PhosphorShellNotifications/NotificationRulesModel.h>
#include <PhosphorShell/ShellEngine.h>
#include <PhosphorShellPicker/AppearanceLibrary.h>
#include <PhosphorRegistry/IBarWidgetFactory.h>
#include <PhosphorTheme/AppearanceStore.h>
#include <PhosphorServiceNetwork/NetworkDevice.h>
#include <PhosphorServiceNetwork/NetworkHost.h>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusVirtualObject>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJSValue>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QScreen>
#include <QStandardPaths>
#include <QSet>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QMutex>
#include <QThread>
#include <QTest>
#include <QTimeZone>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <vector>

using namespace PhosphorShellApp;
using PhosphorIpc::IpcReply;
using PhosphorTheme::AppearanceStore;

namespace ShellIpcTest {

const QString kPortal = QStringLiteral("org.example.TestPortal");
const QString kInhibitPortal = QStringLiteral("org.example.InhibitPortal");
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
    Q_INVOKABLE bool showOverview()
    {
        return opens(QStringLiteral("show overview"));
    }
    Q_INVOKABLE bool toggleOverview()
    {
        return opens(QStringLiteral("toggle overview"));
    }
    Q_INVOKABLE bool closeDrawer()
    {
        return notes(QStringLiteral("close drawer"));
    }
    Q_INVOKABLE bool lockSession()
    {
        return notes(QStringLiteral("lock")) && lockSupported;
    }
    /// What the scene does with the app.
    std::function<void()> useTrayApp = [] { };
    Q_INVOKABLE bool activateTrayApp(const QString& key)
    {
        useTrayApp();
        return opens(QStringLiteral("activate ") + key);
    }
    Q_INVOKABLE bool showTrayMenu(const QString& key, const QString& output)
    {
        useTrayApp();
        return opens(QStringLiteral("menu %1/%2").arg(key, output));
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

/// The background apps of a tray, without the apps.
class FakeTray
{
public:
    using Status = PhosphorServiceSni::StatusNotifierItem::Status;
    FakeTray()
    {
        QHash<int, QByteArray> names;
        for (const char* name :
             {"item", "dbusService", "dbusPath", "itemId", "title", "toolTipTitle", "status", "menuPath"}) {
            names.insert(Qt::UserRole + 1 + int(names.size()), name);
        }
        m_model.setItemRoleNames(names);
        items.setSource(&m_model);
    }
    /// The key of the app is "<id>|/Item".
    void add(const QString& id, const QVariantMap& values)
    {
        auto item = std::make_unique<QStandardItem>();
        // The model of the tray leaves out a row without an object.
        m_apps.push_back(std::make_unique<QObject>());
        QVariantMap roles{{QStringLiteral("item"), QVariant::fromValue(m_apps.back().get())},
                          {QStringLiteral("dbusService"), id},
                          {QStringLiteral("dbusPath"), QStringLiteral("/Item")},
                          {QStringLiteral("itemId"), id},
                          {QStringLiteral("status"), int(Status::Active)}};
        roles.insert(values);
        const QHash<int, QByteArray> names = m_model.roleNames();
        for (auto it = names.cbegin(); it != names.cend(); ++it) {
            item->setData(roles.value(QString::fromLatin1(it.value())), it.key());
        }
        m_model.appendRow(item.release());
    }
    void setTitle(int row, const QString& title)
    {
        m_model.item(row)->setData(title, m_model.roleNames().key("title"));
    }
    void removeFirst()
    {
        m_model.removeRow(0);
    }

private:
    std::vector<std::unique_ptr<QObject>> m_apps;
    QStandardItemModel m_model;

public:
    PhosphorServiceSni::TrayItems items;
};
const QString kTrayApp = QStringLiteral("org.example.Chat|/Item");

/// A background app on the bus of the test. It notes what the tray asks of it.
///
/// It answers from a thread of its own, because an item reads its properties with calls that block.
class FakeTrayApp
{
public:
    FakeTrayApp()
    {
        m_thread.start();
        m_item.moveToThread(&m_thread);
        QMetaObject::invokeMethod(
            &m_item,
            [this] {
                QDBusConnection bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, Name);
                bus.registerVirtualObject(QStringLiteral("/Item"), &m_item);
                m_service = bus.baseService();
            },
            Qt::BlockingQueuedConnection);
    }
    ~FakeTrayApp()
    {
        QMetaObject::invokeMethod(
            &m_item,
            [this] {
                QDBusConnection(Name).unregisterObject(QStringLiteral("/Item"));
                QDBusConnection::disconnectFromBus(Name);
                m_item.moveToThread(nullptr);
            },
            Qt::BlockingQueuedConnection);
        m_thread.quit();
        m_thread.wait();
    }
    Q_DISABLE_COPY_MOVE(FakeTrayApp)

    [[nodiscard]] QString service() const
    {
        return m_service;
    }
    [[nodiscard]] QStringList calls() const
    {
        const QMutexLocker lock(&m_item.mutex);
        return m_item.calls;
    }
    void clearCalls()
    {
        const QMutexLocker lock(&m_item.mutex);
        m_item.calls.clear();
    }

private:
    struct Item : QDBusVirtualObject
    {
        [[nodiscard]] QString introspect(const QString&) const override
        {
            return {};
        }
        bool handleMessage(const QDBusMessage& message, const QDBusConnection& connection) override
        {
            if (message.interface() != QLatin1String("org.kde.StatusNotifierItem")) {
                return false;
            }
            {
                const QMutexLocker lock(&mutex);
                calls.append(message.member() == QLatin1String("ProvideXdgActivationToken")
                                 ? message.arguments().constFirst().toString()
                                 : message.member());
            }
            return connection.send(message.createReply());
        }
        mutable QMutex mutex;
        QStringList calls;
    };

    inline static const QString Name = QStringLiteral("fake-tray-app");
    QThread m_thread;
    Item m_item;
    QString m_service;
};

/// The part of the compositor that gives a command its activation token.
class FakeCompositor : public QObject
{
    Q_OBJECT
public:
    FakeCompositor()
    {
        QVERIFY(dir.isValid());
        QVERIFY(router.registerTarget(QStringLiteral("windows"), this));
        QVERIFY(router.registerTarget(QStringLiteral("effects"), this));
        QVERIFY(router.start(socket()));
    }
    [[nodiscard]] QString socket() const
    {
        return dir.filePath(QStringLiteral("phosphor.sock"));
    }
    Q_INVOKABLE QJsonObject createActivationToken(const QString& appId)
    {
        appIds.append(appId);
        return {{QStringLiteral("token"), QStringLiteral("token %1").arg(appIds.size())}};
    }
    Q_INVOKABLE bool setOverview(bool active)
    {
        overviews.append(active);
        return active;
    }
    QStringList appIds;
    QList<bool> overviews;

private:
    QTemporaryDir dir;
    PhosphorIpc::IpcRouter router;
};

/// The directory of the clipboard history, which is in the sandbox of the test.
QDir clipboardStore()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u'/'
                + PhosphorPaths::commonDataSubdir(QStringLiteral("clipboard")));
}

/// Writes a history with one text. The next shell loads it.
bool copyBeforeTheStart(const QString& text)
{
    const QDir store = clipboardStore();
    const QByteArray bytes = text.toUtf8();
    const QString hash = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    const QJsonObject entry{{QStringLiteral("mime"), QStringLiteral("text/plain")},
                            {QStringLiteral("preview"), text},
                            {QStringLiteral("blob"), hash}};
    const auto write = [&store](const QString& name, const QByteArray& content) {
        QFile file(store.filePath(name));
        return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
    };
    return store.mkpath(QStringLiteral("blobs")) && write(QStringLiteral("blobs/") + hash, bytes)
        && write(QStringLiteral("index.json"), QJsonDocument(QJsonArray{entry}).toJson());
}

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
    Q_INVOKABLE QVariant showText(const QVariant& icon, const QVariant& text, const QVariant& output)
    {
        if (accepts) {
            shown.append(QStringList{icon.toString(), text.toString(), output.toString()}.join(u'/'));
        } else {
            refused.append(QStringLiteral("text"));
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

const QString kHeadphones = QStringLiteral("00:1A:7D:DA:71:13");
const QString kNewKeyboard = QStringLiteral("00:1A:7D:DA:71:14");
const QString kHeadphonesPath = RadioTestSupport::firstAdapter + QStringLiteral("/dev_00_1A_7D_DA_71_13");
const QString kNewKeyboardPath = RadioTestSupport::firstAdapter + QStringLiteral("/dev_00_1A_7D_DA_71_14");

/// NetworkManager and BlueZ with some networks and devices.
class SampleRadios final : public RadioTestSupport::RadioFixture
{
public:
    explicit SampleRadios(const QDBusConnection& connection)
        : RadioFixture(connection)
    {
        const auto point = [this](const char* path, const QString& ssid, int strength, bool isSecured) {
            points.insert(RadioTestSupport::networkPath + QLatin1String(path),
                          {.ssid = ssid, .strength = strength, .isSecured = isSecured});
        };
        const QString home = QStringLiteral("Home");
        const QString twin = QStringLiteral("Twin");
        point("/AccessPoint/1", home, 40, true);
        point("/AccessPoint/2", QStringLiteral("Cafe"), 60, false);
        point("/AccessPoint/3", home, 80, true);
        point("/AccessPoint/4", QStringLiteral("Office"), 50, true);
        point("/AccessPoint/5", twin, 30, false);
        point("/AccessPoint/6", QString(), 90, true);
        const QString wifi = QStringLiteral("802-11-wireless");
        profiles = {{.uuid = QStringLiteral("uuid-home"), .name = home, .type = wifi, .ssid = home, .isSecured = true},
                    {.uuid = QStringLiteral("uuid-cable"),
                     .name = QStringLiteral("Cable"),
                     .type = QStringLiteral("802-3-ethernet"),
                     .ssid = QString()},
                    {.uuid = QStringLiteral("uuid-twin"), .name = twin, .type = wifi, .ssid = twin, .isSecured = true}};
        activeProfiles = {QStringLiteral("uuid-cable")};
        const auto device = [](const QString& address, const QString& name, const QString& icon, bool isPaired) {
            return QVariantMap{
                {QStringLiteral("Address"), address},
                {QStringLiteral("Alias"), name},
                {QStringLiteral("Icon"), icon},
                {QStringLiteral("Paired"), isPaired},
                {QStringLiteral("Adapter"), QVariant::fromValue(QDBusObjectPath(RadioTestSupport::firstAdapter))}};
        };
        devices = {
            {kHeadphonesPath, device(kHeadphones, QStringLiteral("Headphones"), QStringLiteral("audio-headset"), true)},
            {kNewKeyboardPath, device(kNewKeyboard, QStringLiteral("Keyboard"), QString(), false)}};
        batteries = {{kHeadphonesPath, 70}};
    }
};

/// The objects that main() makes, in its order, and a client.
enum class Lights {
    All,
    OnlyTheKeyboard,
    /// logind has no session for the shell, so it can change no light.
    NoSession,
};

/// The status icons of a computer that has Wi-Fi and sound.
class FakeStatusIcons final : public StatusIconsSource
{
public:
    [[nodiscard]] StatusIconsSnapshot snapshot() const override
    {
        StatusIconsSnapshot snapshot;
        for (const QString& id : {QStringLiteral("wifi"), QStringLiteral("audio")}) {
            StatusIconState state;
            state.summary = id;
            state.available = true;
            snapshot.states.insert(id, state);
        }
        return snapshot;
    }
    bool toggle(const QString&) override
    {
        return false;
    }
    bool setVolume(int) override
    {
        return false;
    }
    bool selectOutput(const QString&) override
    {
        return false;
    }
    bool setPowerProfile(const QString&) override
    {
        return false;
    }
    void setAudioHost(PhosphorServicePipeWire::PipeWireHost*) override
    {
    }
};

/// QTest::qWaitFor() sleeps 10 ms after each pass of the event loop, and the many calls of these tests add that up.
/// This one looks again as soon as an event comes, and at least each 10 ms.
template<typename Predicate>
bool waitFor(Predicate isDone, std::chrono::milliseconds timeout = std::chrono::seconds(5))
{
    const QDeadlineTimer deadline(timeout);
    QTimer wake;
    wake.start(10);
    while (!isDone()) {
        if (deadline.hasExpired()) {
            return false;
        }
        QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    return true;
}

struct Shell
{
    explicit Shell(bool testMode = false, Lights which = Lights::All)
        : popouts(&transport)
        , picker(&screens)
        , lights(dir.filePath(QStringLiteral("sys")), which != Lights::OnlyTheKeyboard)
        , brightness(dir.filePath(QStringLiteral("sys")), QDBusConnection::sessionBus(), lights.service(),
                     which == Lights::NoSession ? QString() : QString::fromLatin1(FakeLights::kPath))
        , colorMode(AppearanceStore::create(nullptr, nullptr))
        , power(dir.filePath(QStringLiteral("config/power-policy.json")), PowerPolicyController::SystemBackend{})
        , idle(dir.filePath(QStringLiteral("config/idle.json")), IdleController::PowerBackend{})
        , bell(dir.filePath(QStringLiteral("config/bell.json")), SystemBellController::SoundPlayer{})
        , desktop(dir.filePath(QStringLiteral("config/desktop.json")))
        , published(&publisher)
        , templates(&publisher, dir.filePath(QStringLiteral("config/templates.json")))
        , scene(std::make_unique<FakeScene>(&popouts))
    {
        // A test that runs no event loop leaves the signals of its services in the queue. They would tell this
        // shell that its own services are gone.
        (void)QDBusConnection::sessionBus().interface()->isServiceRegistered(RadioTestSupport::manager);
        QCoreApplication::processEvents();
        auto gamma = std::make_unique<QuickSettingsTestSupport::FakeGamma>();
        fakeGamma = gamma.get();
        auto light =
            std::make_unique<PhosphorServiceNightLight::NightLight>(std::move(gamma), &QDateTime::currentDateTimeUtc);
        light->setFadeDuration(0);
        profileBus.registerVirtualObject(QStringLiteral("/"), &fakeProfiles, QDBusConnection::SubPath);
        profileBus.registerService(QuickSettingsTestSupport::powerService);
        quickSettings = std::make_unique<QuickSettingsController>(QDBusConnection::sessionBus(), std::move(light),
                                                                  nightLightFile());
        radioBus.registerVirtualObject(QStringLiteral("/"), &fakeRadios, QDBusConnection::SubPath);
        radioBus.registerService(RadioTestSupport::manager);
        radioBus.registerService(RadioTestSupport::bluez);
        airplane = std::make_unique<AirplaneController>();
        launcher.attachAppearanceStore(AppearanceStore::create(nullptr, nullptr));
        notifications.setStateFilePath(dir.filePath(QStringLiteral("state/notifications.json")));
        rules.setStateFilePath(dir.filePath(QStringLiteral("config/rules.json")));
        shortcuts.setSocketPathOverride(QString());
        osd.attachHost(&osdHost);
        shellScene.attach(scene.get());
        (void)inhibit.registerPortal();
        followCompositor(idleHolds, compositor);
        tray.add(
            QStringLiteral("org.example.Chat"),
            {{QStringLiteral("title"), QStringLiteral("Chat")}, {QStringLiteral("menuPath"), QStringLiteral("/Menu")}});
        shellScene.setTray(scene.get(), &tray.items);
        QQmlEngine::setContextForObject(&barItem, engine.rootContext());
        for (const QString& id : {QStringLiteral("clock"), QStringLiteral("placementmap")}) {
            bar.registry().unregisterFactory(id);
            bar.registry().registerFactory(std::make_shared<FakeWidgetFactory>(id));
            (void)bar.createWidgetFor(id, &barItem);
        }
        targets = registerShellIpcTargets(
            &router,
            ShellIpcContext{.scene = &shellScene,
                            .screens = &screens,
                            .popouts = &popouts,
                            .bar = &bar,
                            .osd = &osd,
                            .audio = &audio,
                            .media = &media,
                            .brightness = &brightness,
                            .picker = &picker,
                            .launcher = &launcher,
                            .notifications = &notifications,
                            .notificationRules = &rules,
                            .colorMode = &colorMode,
                            .quickSettings = quickSettings.get(),
                            .power = &power,
                            .idle = &idle,
                            .idleHolds = &idleHolds,
                            .keepAwake = &keepAwake,
                            .sessionPower = &sessionPower,
                            .sessionEnd = &sessionEnd,
                            .bell = &bell,
                            .desktop = &desktop,
                            .compositor = &compositor,
                            .portals = &portals,
                            .airplane = airplane.get(),
                            .statusIcons = &statusIcons,
                            .fileChooser = &fileChooser,
                            .globalShortcuts = &shortcuts,
                            .publishedAppearance = &published,
                            .templates = &templates,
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
        return waitFor([this] {
                   return client.state() == PhosphorIpc::IpcClient::State::Connected && launcher.knowsApp(kApp)
                       && media.playerCount() == 1 && media.playerAt(0)->canControl()
                       && quickSettings->powerAvailable();
               })
            && waitFor([this] {
                   // Each of them loads its objects in several steps.
                   const QJsonArray networks = call(QStringLiteral("network.accessPoints")).result.toArray();
                   return airplane->wwanAvailable() && airplane->bluetoothEnabled() && networks.size() == 4
                       && networks.at(0).toObject().value(QStringLiteral("saved")).toBool()
                       && call(QStringLiteral("network.connections")).result.toArray().size() == 3
                       && call(QStringLiteral("bluetooth.devices")).result.toArray().size() == 2;
               });
    }

    ~Shell()
    {
        profileBus.unregisterService(QuickSettingsTestSupport::powerService);
        profileBus.unregisterObject(QStringLiteral("/"), QDBusConnection::UnregisterTree);
        QDBusConnection::disconnectFromBus(profileBus.name());
        radioBus.unregisterService(RadioTestSupport::manager);
        radioBus.unregisterService(RadioTestSupport::bluez);
        radioBus.unregisterObject(QStringLiteral("/"), QDBusConnection::UnregisterTree);
        QDBusConnection::disconnectFromBus(radioBus.name());
    }

    QString nightLightFile() const
    {
        return dir.filePath(QStringLiteral("config/nightlight.json"));
    }

    /// The events of `target.changed`, in their order.
    template<typename State = QJsonObject>
    std::shared_ptr<QList<State>> changesOf(const QString& target, const QString& event = QStringLiteral("changed"))
    {
        auto events = std::make_shared<QList<State>>();
        QObject::connect(
            &client, &PhosphorIpc::IpcClient::eventReceived, &client,
            [events, target, event](qint64, const QString& from, const QString& sent, const QJsonArray& arguments) {
                if (from == target && sent == event) {
                    if constexpr (std::is_same_v<State, QJsonArray>) {
                        events->append(arguments.at(0).toArray());
                    } else {
                        events->append(arguments.at(0).toObject());
                    }
                }
            });
        std::optional<IpcReply> subscribed;
        client.subscribe(target, event, [&subscribed](const IpcReply& reply) {
            subscribed = reply;
        });
        const bool answered = waitFor([&subscribed] {
            return subscribed.has_value();
        });
        return answered && !subscribed->isError() ? events : nullptr;
    }

    /// Starts a call. The reply comes later.
    std::shared_ptr<std::optional<IpcReply>> begin(const QString& name, const QJsonArray& arguments = {})
    {
        auto reply = std::make_shared<std::optional<IpcReply>>();
        client.call(name.section(u'.', 0, 0), name.section(u'.', 1), arguments, [reply](const IpcReply& r) {
            *reply = r;
        });
        return reply;
    }

    /// The reply of `target.function`.
    IpcReply call(const QString& name, const QJsonArray& arguments = {})
    {
        std::optional<IpcReply> reply;
        client.call(name.section(u'.', 0, 0), name.section(u'.', 1), arguments, [&reply](const IpcReply& r) {
            reply = r;
        });
        const bool answered = waitFor([&reply] {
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
    FakePlayer player{QStringLiteral("sample")};
    PhosphorServiceMpris::MprisHost media;
    FakeLights lights;
    PhosphorServiceBrightness::BrightnessHost brightness;
    LauncherController launcher;
    NotificationController notifications;
    PhosphorShellNotifications::NotificationRulesModel rules;
    ColorModeController colorMode;
    QDBusConnection profileBus =
        QDBusConnection::connectToBus(QDBusConnection::SessionBus, QStringLiteral("power-profiles"));
    QuickSettingsTestSupport::QuickSettingsFixture fakeProfiles{profileBus};
    QuickSettingsTestSupport::FakeGamma* fakeGamma = nullptr;
    std::unique_ptr<QuickSettingsController> quickSettings;
    PowerPolicyController power;
    IdleController idle;
    SystemBellController bell;
    DesktopSettings desktop;
    PhosphorLiveController compositor;
    IdleHolds idleHolds{&idle, QDBusConnection::sessionBus(), phosphorIdle(compositor)};
    KeepAwakeController keepAwake{idleHolds};
    SessionTestSupport::FakeLogind logind;
    SessionPower sessionPower{QDBusConnection::sessionBus(), SessionTestSupport::FakeLogind::Service};
    // Not on the connection of the file dialog, which has the same object path.
    InhibitPortal inhibit{QDBusConnection::connectToBus(QDBusConnection::SessionBus, QStringLiteral("inhibit")),
                          kInhibitPortal};
    SessionEnd sessionEnd{&inhibit, &sessionPower, [this](const QString& id) {
                              return launcher.appName(id);
                          }};
    PortalDesktopHost portals;
    QDBusConnection radioBus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, QStringLiteral("radios"));
    SampleRadios fakeRadios{radioBus};
    std::unique_ptr<AirplaneController> airplane;
    FakeStatusIcons statusSource;
    StatusIconsController statusIcons{AppearanceStore::create(nullptr, nullptr), &statusSource};
    // The test runs on a bus of its own.
    FileChooserPortal fileChooser{QDBusConnection::sessionBus(), kPortal};
    GlobalShortcutsPortal shortcuts;
    AppearancePublisher publisher;
    AppearanceIpcTarget published;
    AppearanceTemplateFanout templates;
    FakeTray tray;
    ShellScene shellScene;
    PhosphorIpc::IpcRouter router;
    std::vector<std::unique_ptr<ShellIpcTarget>> targets;
    std::unique_ptr<FakeScene> scene;
    PhosphorIpc::IpcClient client;
};

/// lambentctl as a child process. The event loop runs while the test waits,
/// because the shell is in this process.
class Ctl
{
public:
    Ctl(const QString& socket, const QStringList& arguments)
    {
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("LAMBENT_SOCKET"), socket);
        m_process.setProcessEnvironment(environment);
        QObject::connect(&m_process, &QProcess::readyReadStandardOutput, &m_process, [this] {
            output += m_process.readAllStandardOutput();
        });
        QObject::connect(&m_process, &QProcess::readyReadStandardError, &m_process, [this] {
            errors += m_process.readAllStandardError();
        });
        m_process.start(QStringLiteral(LAMBENTCTL_PROGRAM), arguments);
        m_process.closeWriteChannel();
    }

    /// The exit code, or -1 for a program that did not start or did not end
    /// by itself.
    int wait()
    {
        const bool ended = waitFor(
            [this] {
                return m_process.state() == QProcess::NotRunning;
            },
            std::chrono::seconds(10));
        if (!ended) {
            m_process.kill();
            m_process.waitForFinished();
            return -1;
        }
        const bool started = m_process.error() != QProcess::FailedToStart;
        return started && m_process.exitStatus() == QProcess::NormalExit ? m_process.exitCode() : -1;
    }

    QByteArray output;
    QByteArray errors;

private:
    QProcess m_process;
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
    const QString noOverview = QStringLiteral("NOT_SUPPORTED");
    const QString output = QGuiApplication::screens().constLast()->name();
    const QString look = image + QStringLiteral(".json");
    return {
        {QStringLiteral("appearance.get"), {}, allowed},
        {QStringLiteral("appearance.set"), {QStringLiteral("edge"), QStringLiteral("top")}},
        {QStringLiteral("appearance.settings"), {}},
        {QStringLiteral("appearance.setting"), {QStringLiteral("edge")}},
        {QStringLiteral("appearance.presets"), {}},
        {QStringLiteral("appearance.savePreset"), {QStringLiteral("Evening"), true}},
        {QStringLiteral("appearance.exportPreset"), {QStringLiteral("ember"), look, true}},
        // The file has the name of a preset of the shell.
        {.name = QStringLiteral("appearance.importPreset"),
         .arguments = {look},
         .error = QStringLiteral("INVALID_ARG")},
        {.name = QStringLiteral("appearance.removePreset"),
         .arguments = {QStringLiteral("none")},
         .error = QStringLiteral("NO_PRESET")},
        {QStringLiteral("appearance.applyPreset"), {QStringLiteral("paper")}},
        {QStringLiteral("appearance.toggleColorMode"), {}, allowed},
        {QStringLiteral("appearance.setColorMode"), {QStringLiteral("dark")}, allowed},
        {QStringLiteral("appearance.setPalette"), {QStringLiteral("fjord")}},
        {QStringLiteral("appearance.setWallpaper"), {image}},
        {QStringLiteral("appearance.setWallpaper"), {image, output, QStringLiteral("fit")}},
        {QStringLiteral("appearance.wallpapers"), {}},
        {QStringLiteral("appearance.clearWallpaper"), {output}},
        {QStringLiteral("appearance.clearWallpaper"), {}},
        {QStringLiteral("appearance.moveWidget"), {QStringLiteral("clock"), QStringLiteral("left"), -1}},
        {QStringLiteral("appearance.resetBarLayout"), {}},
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
        {QStringLiteral("bar.list"), {}, allowed},
        {QStringLiteral("bar.activate"), {QStringLiteral("clock")}, refused, {}, true},
        {QStringLiteral("battery.status"), {}, allowed},
        {QStringLiteral("bluetooth.status"), {}, allowed},
        {QStringLiteral("bluetooth.devices"), {}, Lock::Reduced},
        {QStringLiteral("bluetooth.scan"), {1}},
        {QStringLiteral("bluetooth.connect"), {kHeadphones}},
        {QStringLiteral("bluetooth.setTrusted"), {kHeadphones, true}},
        {QStringLiteral("bluetooth.disconnect"), {kHeadphones}},
        {QStringLiteral("bluetooth.forget"), {kHeadphones, true}},
        {QStringLiteral("brightness.list"), {}, allowed},
        {QStringLiteral("brightness.set"), {50, QString(), false}, allowed},
        {QStringLiteral("brightness.change"), {-10, QString(), false}, allowed},
        {QStringLiteral("cheatsheet.show"), {}, refused, {}, true},
        {QStringLiteral("cheatsheet.show"), {output}, refused, {}, true},
        {QStringLiteral("cheatsheet.toggle"), {}, refused, {}, true},
        {QStringLiteral("cheatsheet.toggle"), {output}, refused, {}, true},
        {QStringLiteral("cheatsheet.hide"), {}, allowed},
        {QStringLiteral("clipboard.status"), {}},
        {QStringLiteral("clipboard.show"), {}, refused, {}, true},
        {QStringLiteral("clipboard.show"), {output}, refused, {}, true},
        {QStringLiteral("clipboard.clear"), {true}},
        {QStringLiteral("config.list"), {}},
        {QStringLiteral("config.get"), {QStringLiteral("idle.ac.lockTimeoutSec")}},
        {QStringLiteral("config.set"), {QStringLiteral("bell.minIntervalMs"), 200}},
        {QStringLiteral("config.unset"), {QStringLiteral("bell.minIntervalMs")}},
        {QStringLiteral("config.validate"), {}},
        {QStringLiteral("config.validate"), {QStringLiteral("power")}},
        {QStringLiteral("config.diagnostics"), {}},
        {QStringLiteral("dashboard.show"), {}, refused, noOverview},
        {QStringLiteral("dashboard.show"), {output}, refused, noOverview},
        {QStringLiteral("dashboard.toggle"), {}, refused, noOverview},
        {QStringLiteral("dashboard.toggle"), {output}, refused, noOverview},
        {QStringLiteral("dashboard.hide"), {}, allowed, noOverview},
        {QStringLiteral("dock.status"), {}},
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
        {QStringLiteral("idle.status"), {}, Lock::Reduced},
        {QStringLiteral("idle.inhibit"), {QStringLiteral("Film")}, allowed},
        {QStringLiteral("idle.release"), {QStringLiteral("1")}, allowed},
        {QStringLiteral("idle.setKeepAwake"), {true, 30}, allowed},
        {QStringLiteral("idle.toggleInhibit"), {}, allowed},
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
        {QStringLiteral("launcher.filters"), {}, allowed},
        {QStringLiteral("lock.lock"), {}, allowed},
        {QStringLiteral("lock.status"), {}, allowed},
        {QStringLiteral("media.list"), {}, allowed},
        {QStringLiteral("media.status"), {}, Lock::Reduced},
        {QStringLiteral("media.play"), {}, allowed},
        {QStringLiteral("media.pause"), {}, allowed},
        {QStringLiteral("media.playPause"), {}, allowed},
        {QStringLiteral("media.next"), {}, allowed},
        {QStringLiteral("media.previous"), {}, allowed},
        {QStringLiteral("media.seek"), {-5}, allowed},
        {QStringLiteral("media.setPosition"), {30.5}, allowed},
        {QStringLiteral("media.setShuffle"), {true}, allowed},
        {QStringLiteral("media.setLoop"), {QStringLiteral("track")}, allowed},
        {QStringLiteral("media.setVolume"), {40, QStringLiteral("sample")}, allowed},
        {QStringLiteral("media.stop"), {}, allowed},
        {QStringLiteral("network.status"), {}, Lock::Reduced},
        {QStringLiteral("network.accessPoints"), {}, Lock::Reduced},
        {QStringLiteral("network.connections"), {}, Lock::Reduced},
        {QStringLiteral("network.scan"), {}},
        {QStringLiteral("network.connect"), {QStringLiteral("Home")}},
        {QStringLiteral("network.disconnect"), {}},
        {QStringLiteral("nightlight.status"), {}, allowed},
        {QStringLiteral("nightlight.setEnabled"), {true}, allowed},
        {QStringLiteral("nightlight.setPaused"), {true}, allowed},
        {QStringLiteral("nightlight.toggle"), {}, allowed},
        {QStringLiteral("nightlight.setTemperature"), {3200}, allowed},
        {QStringLiteral("nightlight.setTimes"), {QStringLiteral("06:30"), QStringLiteral("21:00")}, allowed},
        {QStringLiteral("nightlight.setLocation"), {52.5, 13.4}, allowed},
        {QStringLiteral("nightlight.setSchedule"), {QStringLiteral("automatic")}, allowed},
        {QStringLiteral("notifications.send"), {QStringLiteral("Build"), QStringLiteral("done")}, allowed},
        {QStringLiteral("notifications.send"),
         {QStringLiteral("Build"), QStringLiteral("done"),
          QJsonObject{{QStringLiteral("urgency"), QStringLiteral("low")}}},
         allowed},
        {QStringLiteral("notifications.status"), {}, allowed},
        {QStringLiteral("notifications.list"), {}},
        {QStringLiteral("notifications.list"), {1}},
        {QStringLiteral("notifications.setDoNotDisturb"), {true, 30}},
        {QStringLiteral("notifications.toggleDoNotDisturb"), {}},
        {QStringLiteral("notifications.markAllRead"), {}},
        // The rows above sent two. No app waits for an answer to them.
        {QStringLiteral("notifications.invoke"), {1}, refused, QStringLiteral("INVALID_ARG")},
        {QStringLiteral("notifications.dismiss"), {1}},
        {QStringLiteral("notifications.dismissLatest"), {}},
        {QStringLiteral("notifications.undoClear"), {}},
        {QStringLiteral("notifications.clear"), {}},
        {QStringLiteral("notifications.setRule"), {kApp, true, 4000}},
        {QStringLiteral("notifications.rules"), {}},
        {QStringLiteral("notifications.removeRule"), {kApp}},
        {QStringLiteral("osd.show"), {QStringLiteral("volume"), 40}, refused},
        {QStringLiteral("osd.show"), {QStringLiteral("volume"), 40, true, output}, refused},
        {QStringLiteral("osd.showText"), {QStringLiteral("camera"), QStringLiteral("Saved")}, refused},
        {QStringLiteral("osd.showText"), {QStringLiteral("camera"), QStringLiteral("Saved"), output}, refused},
        {QStringLiteral("panels.list"), {}, allowed},
        {QStringLiteral("panels.status"), {}, allowed},
        {QStringLiteral("panels.show"), {QStringLiteral("clock")}, refused, {}, true},
        {QStringLiteral("panels.show"), {QStringLiteral("power")}, refused, {}, true},
        {QStringLiteral("panels.show"), {QStringLiteral("status"), QStringLiteral("wifi")}, refused, {}, true},
        {QStringLiteral("panels.show"),
         {QStringLiteral("quick-settings"), QStringLiteral("audio"), output},
         refused,
         {},
         true},
        {QStringLiteral("panels.toggle"), {QStringLiteral("notifications")}, refused, {}, true},
        {QStringLiteral("panels.toggle"), {QStringLiteral("whats-new"), QString(), output}, refused, {}, true},
        {QStringLiteral("powerprofile.status"), {}, allowed},
        {QStringLiteral("powerprofile.set"), {QStringLiteral("performance")}, allowed},
        {QStringLiteral("powerprofile.cycle"), {}, allowed},
        {QStringLiteral("radios.status"), {}, allowed},
        {QStringLiteral("radios.setAirplaneMode"), {true}},
        {QStringLiteral("radios.restore"), {}},
        {QStringLiteral("radios.setWifi"), {true}},
        {QStringLiteral("radios.setBluetooth"), {true}},
        {QStringLiteral("radios.setWwan"), {true}},
        {QStringLiteral("session.status"), {}, allowed},
        {QStringLiteral("session.suspend"), {}, allowed},
        {QStringLiteral("session.hibernate"), {}, allowed},
        {QStringLiteral("session.logout"), {true}},
        {QStringLiteral("session.reboot"), {true}},
        {QStringLiteral("session.powerOff"), {true}},
        {QStringLiteral("shell.status"), {}, allowed},
        {QStringLiteral("shell.reload"), {}},
        {QStringLiteral("tray.status"), {}},
        {QStringLiteral("tray.list"), {}},
        {QStringLiteral("tray.activate"), {kTrayApp}, refused, {}, true},
        {QStringLiteral("tray.menu"), {kTrayApp}, refused, {}, true},
        {QStringLiteral("tray.menu"), {kTrayApp, output}, refused, {}, true},
        // Appearance opens over another surface.
        {QStringLiteral("panels.show"), {QStringLiteral("appearance")}},
        {QStringLiteral("panels.toggle"), {QStringLiteral("appearance")}},
        {QStringLiteral("panels.hide"), {}, allowed},
        {QStringLiteral("panels.hide"), {QStringLiteral("notifications")}, allowed},
    };
}

/// The names of the fields of an answer. A field in another one is "outer.inner",
/// as in the tables, also for the entries of a list.
QSet<QString> fieldsOf(const QJsonValue& value, const QString& prefix = {})
{
    QSet<QString> names;
    const QJsonArray entries = value.isArray() ? value.toArray() : QJsonArray{value};
    for (const QJsonValue& entry : entries) {
        const QJsonObject object = entry.toObject();
        for (auto it = object.begin(); it != object.end(); ++it) {
            const QString name = prefix + it.key();
            names.insert(name);
            names.unite(fieldsOf(it.value(), name + u'.'));
        }
    }
    return names;
}

QStringList sorted(const QSet<QString>& names)
{
    QStringList list = names.values();
    list.sort();
    return list;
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
        // The network and Bluetooth services use the system bus, which is the
        // bus of the test here.
        qputenv("DBUS_SYSTEM_BUS_ADDRESS", qgetenv("DBUS_SESSION_BUS_ADDRESS"));
        PhosphorPaths::setAppDirectoryName(Lambent::APP_DIRECTORY_NAME);
        qDBusRegisterMetaType<QList<QVariantMap>>();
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
        const QVariantList presets = library()->presets();
        for (const QVariant& preset : presets) {
            if (!preset.toMap().value(QStringLiteral("builtIn")).toBool()) {
                QVERIFY(library()->deletePreset(preset.toMap().value(QStringLiteral("id")).toString()));
            }
        }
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
        // The router of the appearance socket has the check too.
        Shell shell;
        PhosphorIpc::IpcRouter appearance;
        QVERIFY(attachAppearanceTarget(&appearance, &shell.published, &shell.shellScene));
        QVERIFY(appearance.hasAccessCheck());
        QCOMPARE(appearance.functionsWithoutClass(), QStringList{});
    }

    // Without the event, a caller that asked while the session was locked does
    // not know that the names are there again.
    void anAnswerWithoutPrivateFieldsBringsAnEventAfterTheUnlock_data()
    {
        QTest::addColumn<QString>("function");
        for (const char* function : {"network.status", "network.accessPoints", "network.connections",
                                     "bluetooth.devices", "idle.status", "globalshortcuts.status"}) {
            QTest::newRow(function) << QString::fromLatin1(function);
        }
    }

    void anAnswerWithoutPrivateFieldsBringsAnEventAfterTheUnlock()
    {
        QFETCH(QString, function);
        Shell shell;
        QVERIFY(shell.start());
        QVERIFY(!shell.call(QStringLiteral("idle.inhibit"), {QStringLiteral("Film")}).isError());
        QVERIFY(!shell.call(QStringLiteral("network.connect"), {QStringLiteral("Home")}).isError());
        const auto events = shell.changesOf(function.section(u'.', 0, 0));
        QVERIFY(events);
        QTRY_VERIFY(shell.idle.isInhibited());
        // Until no more events come from the two calls.
        for (qsizetype before = -1; before != events->size();) {
            before = events->size();
            QTest::qWait(200);
        }
        events->clear();

        // Nobody asked, so nothing was left out.
        shell.setLocked(true);
        shell.setLocked(false);
        QTest::qWait(100);
        QCOMPARE(events->size(), 0);

        shell.setLocked(true);
        QVERIFY(!shell.call(function).isError());
        QTest::qWait(100);
        QCOMPARE(events->size(), 0);
        shell.setLocked(false);
        QTRY_COMPARE(events->size(), 1);
        QVERIFY(!events->constFirst().isEmpty());
        // One event for each lock.
        shell.setLocked(true);
        shell.setLocked(false);
        QTest::qWait(100);
        QCOMPARE(events->size(), 1);
    }

    // A program reads from the table which fields it does not get while the
    // session is locked, so the table must tell exactly those.
    void theTablesMarkWhatALockedAnswerLeavesOut()
    {
        Shell shell;
        QVERIFY(shell.start());
        QVERIFY(!shell.call(QStringLiteral("idle.inhibit"), {QStringLiteral("Film")}).isError());
        QVERIFY(!shell.call(QStringLiteral("network.connect"), {QStringLiteral("Home")}).isError());
        QTRY_VERIFY(shell.idle.isInhibited());
        QStringList reduced;
        for (const QString& target : shell.router.listTargets()) {
            for (const PhosphorIpc::IpcFunctionInfo& info : shell.router.functionInfo(target)) {
                if (info.lockClass != PhosphorIpc::IpcLockClass::Reduced) {
                    continue;
                }
                const QString function = target + u'.' + info.name;
                reduced.append(function);
                QSet<QString> marked;
                for (const PhosphorIpc::IpcResultField& field : info.result.fields) {
                    if (field.isPrivate) {
                        marked.insert(field.name);
                    }
                }
                const QSet<QString> open = fieldsOf(shell.call(function).result);
                QVERIFY2(!open.isEmpty(), qPrintable(function));
                shell.setLocked(true);
                const QSet<QString> locked = fieldsOf(shell.call(function).result);
                shell.setLocked(false);
                QVERIFY2(!locked.isEmpty(), qPrintable(function));
                QCOMPARE((QStringList{function} + sorted(open - locked)), (QStringList{function} + sorted(marked)));
            }
        }
        QCOMPARE(reduced.size(), 7);
    }

    // A caller that keeps an answer needs to know when it is another one.
    void eachQueryHasAnEvent()
    {
        // They do something, and answer with the result.
        const QStringList actions{
            QStringLiteral("audio.setVolume"),
            QStringLiteral("audio.changeVolume"),
            QStringLiteral("audio.setMuted"),
            QStringLiteral("audio.toggleMuted"),
            QStringLiteral("audio.setInputVolume"),
            QStringLiteral("audio.changeInputVolume"),
            QStringLiteral("audio.setInputMuted"),
            QStringLiteral("audio.toggleInputMuted"),
            QStringLiteral("audio.setOutput"),
            QStringLiteral("audio.setInput"),
            QStringLiteral("audio.setStreamVolume"),
            QStringLiteral("audio.setStreamMuted"),
            QStringLiteral("audio.setStreamOutput"),
            QStringLiteral("bluetooth.scan"),
            QStringLiteral("bluetooth.connect"),
            QStringLiteral("bluetooth.disconnect"),
            QStringLiteral("bluetooth.setTrusted"),
            QStringLiteral("bluetooth.forget"),
            QStringLiteral("brightness.set"),
            QStringLiteral("brightness.change"),
            QStringLiteral("network.scan"),
            QStringLiteral("network.connect"),
            QStringLiteral("network.disconnect"),
            QStringLiteral("notifications.send"),
            QStringLiteral("notifications.dismissLatest"),
            QStringLiteral("powerprofile.set"),
            QStringLiteral("powerprofile.cycle"),
            QStringLiteral("radios.setAirplaneMode"),
            QStringLiteral("radios.setWifi"),
            QStringLiteral("radios.setBluetooth"),
            QStringLiteral("radios.setWwan"),
            QStringLiteral("radios.restore"),
        };
        // The description of each one gives the reason, or the event that covers it.
        const QStringList withoutEvent{
            QStringLiteral("appearance.setting"), QStringLiteral("config.get"),
            QStringLiteral("config.validate"),    QStringLiteral("globalshortcuts.shortcuts"),
            QStringLiteral("launcher.filters"),   QStringLiteral("panels.list"),
            QStringLiteral("session.status"),
        };
        Shell shell;
        QStringList left = actions + withoutEvent;
        for (const QString& target : shell.router.listTargets()) {
            const QJsonObject schema = shell.router.schemaFor(target);
            const QJsonArray events = schema.value(QStringLiteral("signals")).toArray();
            const QJsonArray functions = schema.value(QStringLiteral("functions")).toArray();
            QStringList told;
            for (const QJsonValue& event : events) {
                told.append(event[QLatin1String("query")].toString());
            }
            QStringList names;
            for (const QJsonValue& function : functions) {
                const QString name = function[QLatin1String("name")].toString();
                names.append(name);
                // A function with an effect changes something.
                if (function[QLatin1String("returns")].isUndefined() || !function[QLatin1String("effect")].isUndefined()
                    || told.contains(name)) {
                    continue;
                }
                const QString full = target + u'.' + name;
                QVERIFY2(left.removeOne(full), qPrintable(full + QStringLiteral(" has no event")));
                if (withoutEvent.contains(full)) {
                    QVERIFY2(function[QLatin1String("description")].toString().contains(QLatin1String("event")),
                             qPrintable(full + QStringLiteral(" does not tell why it has no event")));
                }
            }
            for (const QString& query : std::as_const(told)) {
                QVERIFY2(names.contains(query), qPrintable(target + QStringLiteral(" has no query ") + query));
            }
        }
        QCOMPARE(left, QStringList{});
    }

    void theSoundTellsTheChangesOfItsLists()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QString audio = QStringLiteral("audio");
        const auto outputs = shell.changesOf<QJsonArray>(audio, QStringLiteral("outputsChanged"));
        const auto inputs = shell.changesOf<QJsonArray>(audio, QStringLiteral("inputsChanged"));
        const auto streams = shell.changesOf<QJsonArray>(audio, QStringLiteral("streamsChanged"));
        QVERIFY(outputs && inputs && streams);
        const auto device = [](const char* id, bool isDefault) {
            return QJsonObject{{QStringLiteral("id"), QLatin1String(id)}, {QStringLiteral("default"), isDefault}};
        };
        QVERIFY(!shell.call(QStringLiteral("audio.setOutput"), {QStringLiteral("hdmi")}).isError());
        QTRY_COMPARE(outputs->size(), 1);
        QCOMPARE(outputs->at(0), (QJsonArray{device("speaker", false), device("hdmi", true)}));
        // The volume is not in the list, and the event does not tell the new name.
        QVERIFY(!shell.call(QStringLiteral("audio.setVolume"), {41}).isError());
        shell.audio.now.outputs[0].name = QStringLiteral("Secret");
        Q_EMIT shell.audio.changed();
        QTRY_COMPARE(outputs->size(), 2);
        QCOMPARE(outputs->at(1), outputs->at(0));

        shell.audio.now.inputs.append({QStringLiteral("usb"), QStringLiteral("Desk"), 50, false});
        Q_EMIT shell.audio.changed();
        QTRY_COMPARE(inputs->size(), 1);
        QCOMPARE(inputs->at(0), (QJsonArray{device("mic", true), device("usb", false)}));

        QVERIFY(!shell.call(QStringLiteral("audio.setStreamVolume"), {QStringLiteral("72"), 30}).isError());
        QTRY_COMPARE(streams->size(), 1);
        QCOMPARE(streams->at(0).at(1).toObject(),
                 (QJsonObject{{QStringLiteral("id"), QStringLiteral("72")},
                              {QStringLiteral("volume"), 30},
                              {QStringLiteral("muted"), false},
                              {QStringLiteral("outputId"), QStringLiteral("hdmi")}}));
        shell.audio.now.available = false;
        Q_EMIT shell.audio.changed();
        QTRY_COMPARE(streams->size(), 2);
        QCOMPARE(streams->constLast(), QJsonArray());
        QTRY_COMPARE(outputs->size(), 3);
        QTRY_COMPARE(inputs->size(), 2);
    }

    void thePlayersTellTheirChanges()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto events = shell.changesOf<QJsonArray>(QStringLiteral("media"), QStringLiteral("playersChanged"));
        QVERIFY(events);
        const auto list = [&shell] {
            return shell.call(QStringLiteral("media.list")).result.toArray();
        };
        shell.player.change(QStringLiteral("PlaybackStatus"), QStringLiteral("Playing"));
        QTRY_COMPARE(events->size(), 1);
        QCOMPARE(events->constLast(), list());
        QCOMPARE(events->constLast().at(0)[QLatin1String("state")].toString(), QStringLiteral("playing"));
        FakePlayer other(QStringLiteral("other"));
        QVERIFY(other.isRegistered());
        QTRY_COMPARE(events->constLast().size(), 2);
        QTRY_COMPARE(events->constLast(), list());
        QVERIFY(other.leave());
        QTRY_COMPARE(events->constLast().size(), 1);
        QCOMPARE(events->constLast(), list());
        // The volume is not in the list.
        const auto before = events->size();
        shell.player.change(QStringLiteral("Volume"), 0.5);
        QTRY_COMPARE(shell.call(QStringLiteral("media.status")).result[QLatin1String("volume")], QJsonValue(50));
        QTest::qWait(50);
        QCOMPARE(events->size(), before);
        // The end of the queue is a change of the status without another track.
        const auto states = shell.changesOf(QStringLiteral("media"));
        QVERIFY(states);
        shell.player.change(QStringLiteral("CanGoNext"), false);
        QTRY_COMPARE(states->size(), 1);
        QCOMPARE(states->at(0)[QLatin1String("canGoNext")], QJsonValue(false));
    }

    // The name and the address of a device, and the name of a network, are private.
    void theRadiosTellTheChangesOfTheirLists()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QString network = QStringLiteral("network");
        const auto devices = shell.changesOf<QJsonArray>(QStringLiteral("bluetooth"), QStringLiteral("devicesChanged"));
        const auto points = shell.changesOf<QJsonArray>(network, QStringLiteral("accessPointsChanged"));
        const auto connections = shell.changesOf(network, QStringLiteral("connectionsChanged"));
        QVERIFY(devices && points && connections);
        const auto locked = [&shell](const char* query) {
            shell.setLocked(true);
            const QJsonArray answer = shell.call(QLatin1String(query)).result.toArray();
            shell.setLocked(false);
            return answer;
        };
        // The last properties of the start.
        QTest::qWait(200);
        devices->clear();
        points->clear();
        connections->clear();

        shell.fakeRadios.setBattery(kHeadphonesPath, 55);
        QTRY_COMPARE(devices->size(), 1);
        QCOMPARE(devices->at(0).at(0)[QLatin1String("battery")].toInt(), 55);
        // The answer in a locked session is what the event tells. The caller can ask for the names after the unlock.
        QCOMPARE(locked("bluetooth.devices"), devices->at(0));
        QTRY_COMPARE(devices->size(), 2);
        QCOMPARE(devices->at(1), devices->at(0));
        shell.fakeRadios.removeDevice(kNewKeyboardPath);
        QTRY_COMPARE(devices->size(), 3);
        QCOMPARE(devices->constLast().size(), 1);

        const QString point = RadioTestSupport::networkPath + QStringLiteral("/AccessPoint/");
        // Another order of the strengths is no other list.
        shell.fakeRadios.setStrength(point + u'2', 99);
        QTRY_COMPARE(
            shell.call(QStringLiteral("network.accessPoints")).result.toArray().at(0)[QLatin1String("strength")],
            QJsonValue(99));
        QTest::qWait(50);
        QCOMPARE(points->size(), 0);
        shell.fakeRadios.addPoint(point + u'7',
                                  {.ssid = QStringLiteral("Library"), .strength = 20, .isSecured = false});
        QTRY_COMPARE(points->size(), 1);
        QCOMPARE(locked("network.accessPoints"), points->at(0));
        QTRY_COMPARE(points->size(), 2);
        QCOMPARE(connections->size(), 0);

        shell.fakeRadios.addProfile({.uuid = QStringLiteral("uuid-library"),
                                     .name = QStringLiteral("Library"),
                                     .type = QStringLiteral("802-11-wireless"),
                                     .ssid = QStringLiteral("Library")});
        const QJsonObject four{{QStringLiteral("count"), 4}};
        QTRY_VERIFY(!connections->isEmpty());
        QTRY_COMPARE(connections->constLast(), four);
        // The network is a saved one now.
        QTRY_COMPARE(points->size(), 3);
        // The user gives the profile another network, and it keeps its name.
        shell.fakeRadios.setProfileSsid(3, QStringLiteral("Archive"));
        QTRY_COMPARE(points->size(), 4);
        QCOMPARE(points->at(3), points->at(1));
        QTest::qWait(50);
        const auto before = connections->size();
        QVERIFY(!shell.call(QStringLiteral("network.connect"), {QStringLiteral("Home")}).isError());
        QTRY_VERIFY(connections->size() > before);
        QCOMPARE(connections->constLast(), four);
        // The connections have a mark of their own for the unlock.
        QTest::qWait(50);
        connections->clear();
        QCOMPARE(locked("network.connections").size(), 4);
        QTRY_COMPARE(*connections, QList<QJsonObject>{four});
    }

    void theOtherListsTellTheirChanges()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QString event = QStringLiteral("listChanged");
        const QString appearance = QStringLiteral("appearance");
        const auto tray = shell.changesOf(QStringLiteral("tray"), event);
        const auto notifications = shell.changesOf(QStringLiteral("notifications"), event);
        const auto presets = shell.changesOf(appearance, QStringLiteral("presetsChanged"));
        const auto wallpapers = shell.changesOf(appearance, QStringLiteral("wallpapersChanged"));
        QVERIFY(tray && notifications && presets && wallpapers);
        const auto count = [](qsizetype number) {
            return QJsonObject{{QStringLiteral("count"), number}};
        };

        shell.tray.setTitle(0, QStringLiteral("Secret"));
        QTRY_COMPARE(*tray, QList<QJsonObject>{count(1)});

        const QString send = QStringLiteral("notifications.send");
        const IpcReply first = shell.call(send, {QStringLiteral("Build"), QStringLiteral("one")});
        QTRY_COMPARE(notifications->size(), 1);
        const QJsonObject one{{QStringLiteral("count"), 1}, {QStringLiteral("unread"), 1}};
        QCOMPARE(notifications->at(0), one);
        // Another text of the same notification leaves the numbers.
        const QJsonObject replaces{{QStringLiteral("replacesId"), first.result[QLatin1String("id")]}};
        QVERIFY(!shell.call(send, {QStringLiteral("Build"), QStringLiteral("two"), replaces}).isError());
        QTRY_COMPARE(notifications->size(), 2);
        QCOMPARE(notifications->at(1), one);

        const auto size = [&shell](const char* query) {
            return shell.call(QLatin1String(query)).result.toArray().size();
        };
        const auto before = size("appearance.presets");
        QVERIFY(!shell.call(QStringLiteral("appearance.savePreset"), {QStringLiteral("Listed")}).isError());
        QTRY_VERIFY(!presets->isEmpty());
        QCOMPARE(presets->constLast(), count(before + 1));
        QVERIFY(!shell.call(QStringLiteral("appearance.setWallpaper"), {m_image}).isError());
        QTRY_VERIFY(!wallpapers->isEmpty());
        QTRY_COMPARE(wallpapers->constLast(), count(size("appearance.wallpapers")));
        // The same images, but no monitor shows this one now.
        wallpapers->clear();
        QVERIFY(!shell.call(QStringLiteral("appearance.clearWallpaper")).isError());
        QTRY_VERIFY(!wallpapers->isEmpty());
    }

    // The shortcuts portal and the file dialog tell no name of an app or a file.
    void thePortalsTellTheirState()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto files = shell.changesOf(QStringLiteral("filepicker"));
        QVERIFY(files);
        QVERIFY(!shell.call(QStringLiteral("filepicker.folder"), {QString(), QStringLiteral("Secret")}).isError());
        QTRY_COMPARE(files->size(), 1);
        QCOMPARE(files->constLast(), shell.call(QStringLiteral("filepicker.status")).result.toObject());
        QCOMPARE(files->constLast().value(QStringLiteral("active")), QJsonValue(true));
        QCOMPARE(files->constLast().value(QStringLiteral("mode")), QJsonValue(QStringLiteral("folder")));
        shell.fileChooser.cancel();
        QTRY_COMPARE(files->size(), 2);
        QCOMPARE(files->constLast().value(QStringLiteral("active")), QJsonValue(false));

        const auto shortcuts = shell.changesOf(QStringLiteral("globalshortcuts"));
        QVERIFY(shortcuts);
        shell.shortcuts.setSocketPathOverride(shell.dir.filePath(QStringLiteral("no-such.sock")));
        QTRY_COMPARE(shortcuts->size(), 1);
        QCOMPARE(shortcuts->constLast().value(QStringLiteral("ipcAvailable")), QJsonValue(true));
        QCOMPARE(shortcuts->constLast().size(), 8);
        for (const char* field : {"configureSessionHandle", "configureAppId", "configureError"}) {
            QVERIFY2(!shortcuts->constLast().contains(QLatin1StringView(field)), field);
        }
        // The event tells that the list or the error is another one, without a text of it.
        const QJsonObject same = shortcuts->constLast();
        Q_EMIT shell.shortcuts.configureShortcutsChanged();
        QTRY_COMPARE(shortcuts->size(), 2);
        Q_EMIT shell.shortcuts.configureErrorChanged();
        QTRY_COMPARE(shortcuts->size(), 3);
        QCOMPARE(shortcuts->at(1), same);
        QCOMPARE(shortcuts->at(2), same);
    }

    // docs/lambentctl.md and the man page come from this file. After a change of
    // a function, build this test, run it with LAMBENT_WRITE_SCHEMAS=1 and
    // build the target lambentctl_page.
    void theSchemaFileHasEachTarget()
    {
        Shell shell;
        QList<QJsonObject> schemas;
        for (const QString& target : shell.router.listTargets()) {
            schemas.append(shell.router.schemaFor(target));
        }
        const QString path = QStringLiteral(LAMBENT_SCHEMAS_FILE);
        if (qEnvironmentVariableIsSet("LAMBENT_WRITE_SCHEMAS")) {
            const auto written = PhosphorIpc::IpcSchemaFile::write(path, schemas);
            QVERIFY2(written, qPrintable(written.error_or(QString())));
        }
        const auto same = PhosphorIpc::IpcSchemaFile::check(path, schemas);
        QVERIFY2(same, qPrintable(same.error_or(QString())));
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
        QCOMPARE(
            shell.osdHost.shown,
            (QStringList{QStringLiteral("volume/40//"),
                         QString(QStringLiteral("volume/0//") + QGuiApplication::screens().constLast()->name()),
                         QStringLiteral("camera/Saved/"),
                         QString(QStringLiteral("camera/Saved/") + QGuiApplication::screens().constLast()->name())}));
        const QString output = QGuiApplication::screens().constLast()->name();
        for (const QString& call : {QStringLiteral("show launcher//"),
                                    QString(QStringLiteral("toggle launcher//") + output),
                                    QStringLiteral("launcher ///"),
                                    QString(QStringLiteral("launcher fire/emoji//") + output),
                                    QString(QStringLiteral("app ") + kApp),
                                    QString(QStringLiteral("toggle cheatsheet ") + output),
                                    QString(QStringLiteral("show cheatsheet ") + output),
                                    QStringLiteral("toggle notification//"),
                                    QStringLiteral("lock"),
                                    QStringLiteral("show power//"),
                                    QStringLiteral("show status-icons/wifi/"),
                                    QString(QStringLiteral("show controlcenter/audio/") + output),
                                    QString(QStringLiteral("toggle whats-new//") + output),
                                    QStringLiteral("hide "),
                                    QStringLiteral("hide notification"),
                                    QStringLiteral("launcher /clipboard//"),
                                    QString(QStringLiteral("launcher /clipboard//") + output),
                                    QString(QStringLiteral("activate ") + kTrayApp),
                                    QString(QStringLiteral("menu %1/").arg(kTrayApp)),
                                    QString(QStringLiteral("menu %1/%2").arg(kTrayApp, output))}) {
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
                QVERIFY2(reply.errorCode == row.error, qPrintable(row.name + reply.errorCode));
            }
            // Of the settings, only the color mode changes.
            QVERIFY2(settingsFile() == before || row.name.endsWith(QLatin1String("ColorMode")), qPrintable(row.name));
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
            const bool blocked = row.dialogBlocks || row.name.startsWith(QLatin1String("osd."));
            const IpcReply reply = shell.call(row.name, row.arguments);
            QVERIFY2(reply.errorCode == (blocked ? QStringLiteral("DIALOG_OPEN") : row.error),
                     qPrintable(QStringLiteral("%1: %2 %3").arg(row.name, reply.errorCode, reply.errorMessage)));
        }
    }

    // Only Phosphor has an overview. Another compositor gives an error that names the reason.
    void theOverviewIsTheOneOfPhosphor()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QStringList functions{QStringLiteral("show"), QStringLiteral("toggle"), QStringLiteral("hide")};
        const auto call = [&shell](const QString& function) {
            return shell.call(QStringLiteral("dashboard.") + function);
        };
        for (const QString& function : functions) {
            const IpcReply reply = call(function);
            QCOMPARE(reply.errorCode, QStringLiteral("NOT_SUPPORTED"));
            QVERIFY(reply.errorMessage.contains(QStringLiteral("not connected to Phosphor")));
        }
        QCOMPARE(shell.scene->calls, QStringList{});

        FakeCompositor phosphor;
        shell.compositor.setSocketPathOverride(phosphor.socket());
        shell.compositor.start();
        QTRY_VERIFY(shell.compositor.connected());
        for (const QString& function : functions) {
            const IpcReply reply = call(function);
            QVERIFY2(!reply.isError(), qPrintable(reply.errorMessage));
        }
        QCOMPARE(shell.scene->calls, (QStringList{QStringLiteral("show overview"), QStringLiteral("toggle overview")}));

        // A dialog blocks the start of the overview.
        QVERIFY(!shell.openDialog(QStringLiteral("polkit")).isEmpty());
        QCOMPARE(call(QStringLiteral("show")).errorCode, QStringLiteral("DIALOG_OPEN"));
        // An end needs no scene.
        shell.shellScene.detach(shell.scene.get());
        QCOMPARE(call(QStringLiteral("hide")).errorCode, QString());
        QTRY_COMPARE(phosphor.overviews, (QList<bool>{false, false}));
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
                 (QStringList{QStringLiteral("micLevel/30//"), QStringLiteral("micLevel/40//"),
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

    void thePlayers()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto call = [&shell](const char* name, const QJsonArray& arguments = {}) {
            return shell.call(QStringLiteral("media.") + QLatin1StringView(name), arguments).errorCode;
        };
        const auto status = [&shell](const QJsonArray& arguments = {}) {
            return shell.call(QStringLiteral("media.status"), arguments).result.toObject();
        };
        QCOMPARE(status(),
                 (QJsonObject{{QStringLiteral("player"), QStringLiteral("sample")},
                              {QStringLiteral("state"), QStringLiteral("paused")},
                              {QStringLiteral("position"), 10},
                              {QStringLiteral("length"), 200},
                              {QStringLiteral("shuffle"), false},
                              {QStringLiteral("loop"), QStringLiteral("none")},
                              {QStringLiteral("volume"), 100},
                              {QStringLiteral("canSeek"), true},
                              {QStringLiteral("canGoNext"), true},
                              {QStringLiteral("canGoPrevious"), true},
                              {QStringLiteral("title"), QStringLiteral("Halcyon")},
                              {QStringLiteral("artist"), QStringLiteral("Orbital")},
                              {QStringLiteral("album"), QStringLiteral("Sample")},
                              {QStringLiteral("artUrl"), QStringLiteral("file:///sample/cover.png")}}));

        QCOMPARE(call("next"), QString());
        QCOMPARE(call("previous"), QString());
        QCOMPARE(call("seek", {-5}), QString());
        QCOMPARE(call("setPosition", {30.5}), QString());
        QCOMPARE(call("setShuffle", {true}), QString());
        QCOMPARE(call("setLoop", {QStringLiteral("playlist")}), QString());
        QCOMPARE(call("setVolume", {40}), QString());
        QCOMPARE(call("play"), QString());
        QTRY_COMPARE(
            shell.player.calls,
            (QStringList{QStringLiteral("Next"), QStringLiteral("Previous"), QStringLiteral("Seek -5000000"),
                         QStringLiteral("SetPosition /track/1 30500000"), QStringLiteral("Shuffle=true"),
                         QStringLiteral("LoopStatus=Playlist"), QStringLiteral("Volume=0.4"), QStringLiteral("Play")}));
        QTRY_COMPARE(status().value(QStringLiteral("state")).toString(), QStringLiteral("playing"));
        QCOMPARE(status().value(QStringLiteral("loop")).toString(), QStringLiteral("playlist"));
        QCOMPARE(status().value(QStringLiteral("shuffle")).toBool(), true);
        QCOMPARE(status().value(QStringLiteral("volume")).toInt(), 40);

        QCOMPARE(call("setPosition", {201}), QStringLiteral("INVALID_ARG"));
        QCOMPARE(call("setPosition", {-1}), QStringLiteral("INVALID_ARG"));
        QCOMPARE(call("setVolume", {101}), QStringLiteral("INVALID_ARG"));
        QCOMPARE(call("setLoop", {QStringLiteral("song")}), QStringLiteral("INVALID_ARG"));
        QCOMPARE(call("play", {QStringLiteral("none")}), QStringLiteral("NO_PLAYER"));
        shell.player.change(QStringLiteral("CanGoNext"), false);
        shell.player.change(QStringLiteral("CanSeek"), false);
        QTRY_COMPARE(call("next"), QStringLiteral("NOT_SUPPORTED"));
        QTRY_COMPARE(call("seek", {5}), QStringLiteral("NOT_SUPPORTED"));

        // The track is private while the session is locked.
        shell.setLocked(true);
        const QJsonObject locked = status();
        QCOMPARE(locked.value(QStringLiteral("player")).toString(), QStringLiteral("sample"));
        for (const char* field : {"title", "artist", "album", "artUrl"}) {
            QVERIFY2(!locked.contains(QLatin1StringView(field)), field);
        }
        shell.setLocked(false);

        // An empty ID is the player that the media panel shows.
        {
            FakePlayer second(QStringLiteral("another"));
            QVERIFY(second.isRegistered());
            QTRY_COMPARE(shell.call(QStringLiteral("media.list")).result.toArray().size(), 2);
            const auto player = [&status] {
                return status().value(QStringLiteral("player")).toString();
            };
            // A command for another player does not select it.
            QTRY_VERIFY(shell.media.playerAt(1)->canControl());
            QCOMPARE(call("pause", {QStringLiteral("another")}), QString());
            QCOMPARE(player(), QStringLiteral("sample"));
            shell.media.setCurrentPlayer(shell.media.playerAt(1));
            QCOMPARE(player(), QStringLiteral("another"));
            QCOMPARE(call("setVolume", {30}), QString());
            QTRY_COMPARE(second.calls, (QStringList{QStringLiteral("Pause"), QStringLiteral("Volume=0.3")}));
        }
        QTRY_COMPARE(status().value(QStringLiteral("player")).toString(), QStringLiteral("sample"));
    }

    // A player can leave out a property. Then it ignores a write to it.
    void aPlayerWithoutTheProperties()
    {
        Shell shell;
        QVERIFY(shell.start());
        FakePlayer simple(QStringLiteral("simple"));
        for (const char* property : {"Shuffle", "LoopStatus", "Volume", "Metadata"}) {
            simple.properties.remove(QString::fromLatin1(property));
        }
        QTRY_COMPARE(shell.media.playerCount(), 2);
        QTRY_VERIFY(shell.media.playerAt(1)->canControl());
        const QString id = QStringLiteral("simple");
        const auto call = [&shell](const char* name, const QJsonArray& arguments) {
            return shell.call(QStringLiteral("media.") + QLatin1StringView(name), arguments).errorCode;
        };
        QCOMPARE(call("setShuffle", {true, id}), QStringLiteral("NOT_SUPPORTED"));
        QCOMPARE(call("setLoop", {QStringLiteral("track"), id}), QStringLiteral("NOT_SUPPORTED"));
        QCOMPARE(call("setVolume", {40, id}), QStringLiteral("NOT_SUPPORTED"));
        // The player can seek, but a position needs the ID of a track.
        QCOMPARE(call("setPosition", {5, id}), QStringLiteral("NOT_SUPPORTED"));
        QCOMPARE(call("seek", {5, id}), QString());
        QTRY_COMPARE(simple.calls, QStringList{QStringLiteral("Seek 5000000")});
    }

    void noPlayer()
    {
        Shell shell;
        QVERIFY(shell.start());
        shell.player.change(QStringLiteral("CanControl"), false);
        QTRY_COMPARE(shell.call(QStringLiteral("media.play")).errorCode, QStringLiteral("NOT_SUPPORTED"));
        QVERIFY(shell.player.leave());
        QTRY_COMPARE(shell.media.playerCount(), 0);
        for (const char* name : {"media.play", "media.playPause", "media.status"}) {
            QCOMPARE(shell.call(QString::fromLatin1(name)).errorCode, QStringLiteral("NO_PLAYER"));
        }
        QCOMPARE(shell.call(QStringLiteral("media.list")).result.toArray(), QJsonArray());
    }

    void theLights()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QString keyboard = QStringLiteral("sample::kbd_backlight");
        const auto call = [&shell](const char* name, const QJsonArray& arguments) {
            const IpcReply reply = shell.call(QStringLiteral("brightness.") + QLatin1StringView(name), arguments);
            return reply.isError() ? reply.errorCode
                                   : reply.result.toObject().value(QStringLiteral("device")).toString() + u' '
                    + QString::number(reply.result.toObject().value(QStringLiteral("percent")).toInt());
        };
        QCOMPARE(shell.call(QStringLiteral("brightness.list")).result.toArray(),
                 (QJsonArray{QJsonObject{{QStringLiteral("device"), QStringLiteral("panel")},
                                         {QStringLiteral("kind"), QStringLiteral("display")},
                                         {QStringLiteral("percent"), 40}},
                             QJsonObject{{QStringLiteral("device"), keyboard},
                                         {QStringLiteral("kind"), QStringLiteral("keyboard")},
                                         {QStringLiteral("percent"), 33}}}));
        // Two steps before the system answers both count.
        shell.lights.waits = true;
        QCOMPARE(call("change", {5}), QStringLiteral("panel 45"));
        QCOMPARE(call("change", {5}), QStringLiteral("panel 50"));
        QCOMPARE(shell.brightness.devices().constFirst()->brightness(), 40);
        shell.lights.carryOut();
        QTRY_COMPARE(shell.brightness.devices().constFirst()->brightness(), 50);
        QCOMPARE(call("change", {-100}), QStringLiteral("panel 1"));
        QCOMPARE(call("set", {0}), QStringLiteral("panel 0"));
        // A step down does not make a dark display light.
        QCOMPARE(call("change", {-5}), QStringLiteral("panel 0"));
        QCOMPARE(call("change", {100}), QStringLiteral("panel 100"));
        QCOMPARE(call("set", {101}), QStringLiteral("INVALID_ARG"));
        QCOMPARE(call("change", {-101}), QStringLiteral("INVALID_ARG"));
        QCOMPARE(call("set", {50, QStringLiteral("none")}), QStringLiteral("NO_DEVICE"));
        // The keyboard has 3 steps, and a small one still moves it.
        QCOMPARE(call("change", {5, keyboard}), keyboard + QStringLiteral(" 67"));
        QCOMPARE(call("change", {-5, keyboard}), keyboard + QStringLiteral(" 33"));
        QCOMPARE(call("change", {-5, keyboard}), keyboard + QStringLiteral(" 0"));
        QCOMPARE(call("set", {60, keyboard, false}), keyboard + QStringLiteral(" 67"));
        QTRY_COMPARE(shell.lights.calls.size(), 9);
        QCOMPARE(shell.lights.calls.constLast(), keyboard + QStringLiteral(" 2"));
        QCOMPARE(shell.osdHost.shown,
                 (QStringList{QStringLiteral("brightness/45//"), QStringLiteral("brightness/50//"),
                              QStringLiteral("brightness/1//"), QStringLiteral("brightness/0//"),
                              QStringLiteral("brightness/0//"), QStringLiteral("brightness/100//"),
                              QStringLiteral("keyboard/67//"), QStringLiteral("keyboard/33//"),
                              QStringLiteral("keyboard/0//")}));
        // The display that follows the keyboard leaves the change out.
        QVERIFY(!shell.osd.takeExpected(QStringLiteral("brightness"), 67));
        QVERIFY(!shell.osd.takeExpected(QStringLiteral("keyboard"), 100));
        QVERIFY(shell.osd.takeExpected(QStringLiteral("keyboard"), 0));
        QVERIFY(shell.osd.takeExpected(QStringLiteral("keyboard"), 67));
        QVERIFY(!shell.osd.takeExpected(QStringLiteral("keyboard"), 67));

        // The change comes back when the system refuses it.
        QTRY_COMPARE(shell.brightness.devices().constFirst()->brightness(), 100);
        shell.lights.refuses = true;
        QCOMPARE(call("set", {20}), QStringLiteral("panel 20"));
        QTRY_COMPARE(shell.call(QStringLiteral("brightness.list"))
                         .result.toArray()
                         .at(0)
                         .toObject()
                         .value(QStringLiteral("percent"))
                         .toInt(),
                     100);
        // Then a later change of the keyboard is one of another program.
        QSignalSpy failed(shell.brightness.devices().constLast(),
                          &PhosphorServiceBrightness::BrightnessDevice::writeFailed);
        QCOMPARE(call("set", {100, keyboard}), keyboard + QStringLiteral(" 100"));
        QTRY_COMPARE(failed.count(), 1);
        QVERIFY(!shell.osd.takeExpected(QStringLiteral("keyboard"), 100));

        // The change works while the session is locked, also when the shell then
        // refuses the display.
        shell.lights.refuses = false;
        shell.osdHost.accepts = false;
        shell.setLocked(true);
        QCOMPARE(call("set", {30}), QStringLiteral("panel 30"));
    }

    // The kernel does not tell each change, so a command reads the light first.
    void aStepStartsAtTheLightOfNow()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto target = std::ranges::find(shell.targets, QStringLiteral("brightness"), [](const auto& entry) {
            return entry->name();
        });
        QVERIFY(target != shell.targets.end());
        // The display that follows the keyboard asks at each change of it.
        auto* keyboard = shell.brightness.devices().constLast();
        QList<bool> hidden;
        connect(keyboard, &PhosphorServiceBrightness::BrightnessDevice::brightnessChanged, &shell.osd, [&] {
            hidden.append(shell.osd.takeExpected(QStringLiteral("keyboard"), 100));
        });
        // No event loop runs between the two, so the shell was not told.
        shell.lights.write(QStringLiteral("leds/sample::kbd_backlight"), QStringLiteral("brightness"), 3);
        QJsonArray lights;
        QVERIFY(QMetaObject::invokeMethod(target->get(), "list", Qt::DirectConnection, qReturnArg(lights)));
        QCOMPARE(lights.at(1).toObject().value(QStringLiteral("percent")).toInt(), 100);
        QCOMPARE(hidden, QList<bool>{true});
        // A later change of another program shows again.
        shell.lights.write(QStringLiteral("leds/sample::kbd_backlight"), QStringLiteral("brightness"), 0);
        QTRY_COMPARE(hidden, (QList<bool>{true, false}));

        shell.lights.write(QStringLiteral("backlight/panel"), QStringLiteral("brightness"), 80);
        QJsonObject state;
        QVERIFY(QMetaObject::invokeMethod(target->get(), "change", Qt::DirectConnection, qReturnArg(state), 5));
        QCOMPARE(state.value(QStringLiteral("percent")).toInt(), 85);
    }

    void noLight()
    {
        {
            Shell shell(false, Lights::OnlyTheKeyboard);
            QVERIFY(shell.start());
            // A command without a device must not change the keyboard.
            QCOMPARE(shell.call(QStringLiteral("brightness.set"), {50}).errorCode, QStringLiteral("NO_DEVICE"));
            QCOMPARE(shell.call(QStringLiteral("brightness.list")).result.toArray().size(), 1);
            QCOMPARE(shell.lights.calls, QStringList());
        }
        Shell shell(false, Lights::NoSession);
        QVERIFY(shell.start());
        QCOMPARE(shell.call(QStringLiteral("brightness.set"), {50}).errorCode, QStringLiteral("UNAVAILABLE"));
        QCOMPARE(shell.osdHost.shown, QStringList());
        QCOMPARE(shell.call(QStringLiteral("brightness.list"))
                     .result.toArray()
                     .at(0)
                     .toObject()
                     .value(QStringLiteral("percent"))
                     .toInt(),
                 40);
    }

    void thePlayersAndTheLightsTellTheirChanges()
    {
        Shell shell;
        QVERIFY(shell.start());
        QStringList events;
        connect(&shell.client, &PhosphorIpc::IpcClient::eventReceived, &shell.client,
                [&events](qint64, const QString& target, const QString&, const QJsonArray& arguments) {
                    const QJsonObject state = arguments.at(0).toObject();
                    const bool light = target == QLatin1String("brightness");
                    events.append(target + u' '
                                  + (light ? QString::number(state.value(QStringLiteral("percent")).toInt())
                                           : state.value(QStringLiteral("state")).toString() + u' '
                                             + state.value(QStringLiteral("player")).toString())
                                  + u' ' + QString::number(state.size()));
                });
        int subscribed = 0;
        for (const QString& target : {QStringLiteral("media"), QStringLiteral("brightness")}) {
            shell.client.subscribe(target, QStringLiteral("changed"), [&subscribed](const IpcReply& reply) {
                subscribed += reply.isError() ? 0 : 1;
            });
        }
        QTRY_COMPARE(subscribed, 2);
        // Waits for one event and takes it.
        const auto next = [&events] {
            return waitFor([&events] {
                return !events.isEmpty();
            })
                ? events.takeFirst()
                : QString();
        };
        // By a command, and by another program.
        QVERIFY(!shell.call(QStringLiteral("brightness.set"), {70}).isError());
        QCOMPARE(next(), QStringLiteral("brightness 70 2"));
        QTRY_COMPARE(shell.brightness.devices().constFirst()->brightness(), 70);
        shell.lights.write(QStringLiteral("backlight/panel"), QStringLiteral("brightness"), 25);
        QCOMPARE(next(), QStringLiteral("brightness 25 2"));
        QVERIFY(!shell.call(QStringLiteral("media.play")).isError());
        QCOMPARE(next(), QStringLiteral("media playing sample 8"));
        shell.player.change(QStringLiteral("PlaybackStatus"), QStringLiteral("Stopped"));
        QCOMPARE(next(), QStringLiteral("media stopped sample 8"));
        // A new track is a change, but the event does not tell it.
        QVariantMap metadata = shell.player.properties.value(QStringLiteral("Metadata")).toMap();
        metadata.insert(QStringLiteral("xesam:title"), QStringLiteral("Another"));
        shell.player.change(QStringLiteral("Metadata"), metadata);
        QCOMPARE(next(), QStringLiteral("media stopped sample 8"));

        // It comes while the session is locked too. After the unlock, it comes
        // again when a status left the track out, and only then.
        shell.setLocked(true);
        shell.player.change(QStringLiteral("PlaybackStatus"), QStringLiteral("Paused"));
        QCOMPARE(next(), QStringLiteral("media paused sample 8"));
        shell.setLocked(false);
        QTest::qWait(100);
        QCOMPARE(events, QStringList());
        shell.setLocked(true);
        QVERIFY(!shell.call(QStringLiteral("media.status")).isError());
        shell.setLocked(false);
        QCOMPARE(next(), QStringLiteral("media paused sample 8"));

        QVERIFY(shell.player.leave());
        QCOMPARE(next(), QStringLiteral("media stopped  8"));
        QTest::qWait(100);
        QCOMPARE(events, QStringList());
    }

    void lambentctlReadsAndCallsTheShell()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QString socket = shell.router.socketPath();

        Ctl list(socket, {QStringLiteral("list"), QStringLiteral("--all")});
        QCOMPARE(list.wait(), 0);
        const QList<QByteArray> lines = list.output.trimmed().split('\n');
        QCOMPARE(lines.size(), shell.functions().size());
        QVERIFY2(list.output.contains("audio.setVolume <percent> [showOsd]\n"), list.output.constData());

        Ctl help(socket, {QStringLiteral("help"), QStringLiteral("audio.setVolume")});
        QCOMPARE(help.wait(), 0);
        QVERIFY2(help.output.contains("Sets the volume of the default output."), help.output.constData());

        Ctl call(socket, {QStringLiteral("call"), QStringLiteral("audio.setVolume"), QStringLiteral("55")});
        QCOMPARE(call.wait(), 0);
        QCOMPARE(QJsonDocument::fromJson(call.output).object().value(QStringLiteral("volume")).toInt(), 55);
        QCOMPARE(shell.audio.now.outputs.constFirst().volume, 55);
        QCOMPARE(call.errors, QByteArray());
    }

    // The first line is the state, so the subscription is there when it comes.
    void lambentctlPrintsTheChanges()
    {
        Shell shell;
        QVERIFY(shell.start());
        Ctl subscribe(shell.router.socketPath(),
                      {QStringLiteral("subscribe"), QStringLiteral("audio.changed"), QStringLiteral("--initial"),
                       QStringLiteral("--count"), QStringLiteral("1")});
        QTRY_COMPARE(subscribe.output.count('\n'), 1);
        shell.audio.setVolume(AudioControl::Kind::Output, QStringLiteral("speaker"), 33);
        QCOMPARE(subscribe.wait(), 0);
        const QJsonObject event = QJsonDocument::fromJson(subscribe.output.split('\n').at(1)).object();
        QCOMPARE(event.value(QStringLiteral("event")).toString(), QStringLiteral("changed"));
        const QJsonObject state = event.value(QStringLiteral("args")).toArray().at(0).toObject();
        QCOMPARE(state.value(QStringLiteral("output")).toObject().value(QStringLiteral("volume")).toInt(), 33);
    }

    // The exit codes that docs/RUN.md and the reference page have.
    void lambentctlTellsEachFailure()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QString socket = shell.router.socketPath();
        const QStringList setVolume{QStringLiteral("call"), QStringLiteral("audio.setVolume")};

        Ctl refused(socket, setVolume + QStringList{QStringLiteral("101")});
        QCOMPARE(refused.wait(), 1);
        QVERIFY2(refused.errors.contains("INVALID_ARG"), refused.errors.constData());
        shell.setLocked(true);
        Ctl locked(socket, {QStringLiteral("launcher"), QStringLiteral("toggle")});
        QCOMPARE(locked.wait(), 1);
        QVERIFY2(locked.errors.contains("SESSION_LOCKED"), locked.errors.constData());

        Ctl usage(socket, {QStringLiteral("call")});
        QCOMPARE(usage.wait(), 2);

        Ctl nobody(shell.dir.filePath(QStringLiteral("none.sock")), setVolume + QStringList{QStringLiteral("5")});
        QCOMPARE(nobody.wait(), 3);

        // It takes the connection and never answers.
        QLocalServer silent;
        QVERIFY(silent.listen(shell.dir.filePath(QStringLiteral("silent.sock"))));
        Ctl late(silent.fullServerName(),
                 setVolume + QStringList{QStringLiteral("5"), QStringLiteral("--timeout"), QStringLiteral("0.2")});
        QCOMPARE(late.wait(), 4);
        for (const Ctl* const failed : {&refused, &locked, &usage, &nobody, &late}) {
            QCOMPARE(failed->output, QByteArray());
            QVERIFY(!failed->errors.isEmpty());
        }
        QCOMPARE(shell.audio.writes, 0);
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
        // The call names the monitor.
        for (QScreen* screen : screens) {
            QCOMPARE(shell.call(QStringLiteral("bar.activate"), {id, screen->name()}).errorCode, QString());
            QCOMPARE(activated.takeLast().at(1).value<QQuickItem*>(), widgets.value(screen->name()));
        }
        // The bar of that monitor does not have it.
        windows.pop_back();
        QCOMPARE(shell.call(QStringLiteral("bar.activate"), {id, screens.constLast()->name()}).errorCode,
                 QStringLiteral("NO_WIDGET"));
        QCOMPARE(activated.count(), 0);
    }

    void theWidgetsOfEachBar()
    {
        Shell shell;
        QVERIFY(shell.start());
        auto* store = AppearanceStore::create(nullptr, nullptr);
        // Two groups in one region, and a widget that this shell does not have.
        const QVariantMap layout{{QStringLiteral("left"),
                                  QVariantList{QVariantList{QStringLiteral("launcher"), QStringLiteral("none-such")},
                                               QVariantList{QStringLiteral("clock")}}},
                                 {QStringLiteral("center"), QVariantList{}},
                                 {QStringLiteral("right"), QVariantList{QVariantList{QStringLiteral("power")}}}};
        QVERIFY(store->setValue(QStringLiteral("barLayout"), layout));
        QJsonArray expected;
        const QList<QScreen*> screens = QGuiApplication::screens();
        for (const QScreen* screen : screens) {
            const auto add = [&](const char* id, const char* region, int index) {
                expected.append(QJsonObject{{QStringLiteral("id"), QLatin1String(id)},
                                            {QStringLiteral("region"), QLatin1String(region)},
                                            {QStringLiteral("index"), index},
                                            {QStringLiteral("output"), screen->name()}});
            };
            add("launcher", "left", 0);
            add("clock", "left", 2);
            add("power", "right", 0);
        }
        QCOMPARE(shell.call(QStringLiteral("bar.list")).result.toArray(), expected);

        // Each change is one event, and a setting of something else is none.
        QList<QJsonArray> events;
        connect(&shell.client, &PhosphorIpc::IpcClient::eventReceived, &shell.client,
                [&events](qint64, const QString&, const QString&, const QJsonArray& arguments) {
                    events.append(arguments.at(0).toArray());
                });
        std::optional<IpcReply> subscribed;
        shell.client.subscribe(QStringLiteral("bar"), QStringLiteral("changed"), [&subscribed](const IpcReply& reply) {
            subscribed = reply;
        });
        QTRY_VERIFY(subscribed.has_value());
        QVERIFY2(!subscribed->isError(), qPrintable(subscribed->errorMessage));
        QVERIFY(store->setValue(QStringLiteral("radius"), 7));
        QTest::qWait(100);
        QCOMPARE(events.size(), 0);
        shell.shellScene.detach(shell.scene.get());
        QCOMPARE(shell.call(QStringLiteral("bar.list")).result.toArray(), QJsonArray());
        QTRY_COMPARE(events.size(), 1);
        QCOMPARE(events.constLast(), QJsonArray());
        shell.shellScene.attach(shell.scene.get());
        QTRY_COMPARE(events.size(), 2);
        QCOMPARE(events.constLast(), expected);
        QVariantMap shorter = layout;
        shorter.insert(QStringLiteral("right"), QVariantList{});
        QVERIFY(store->setValue(QStringLiteral("barLayout"), shorter));
        QTRY_COMPARE(events.size(), 3);
        QCOMPARE(events.constLast().size(), 2 * screens.size());
        shell.screens.none = true;
        Q_EMIT shell.screens.changes.screensChanged();
        QTRY_COMPARE(events.size(), 4);
        QCOMPARE(events.constLast(), QJsonArray());
    }

    void theDockTellsItsState()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto events = shell.changesOf(QStringLiteral("dock"));
        QVERIFY(events);
        QJsonObject state{{QStringLiteral("enabled"), false},
                          {QStringLiteral("edge"), QStringLiteral("bottom")},
                          {QStringLiteral("pinned"), QJsonArray()}};
        QCOMPARE(shell.call(QStringLiteral("dock.status")).result.toObject(), state);
        QVERIFY(!shell.call(QStringLiteral("dock.pin"), {kApp}).isError());
        state[QStringLiteral("pinned")] = QJsonArray{kApp};
        QTRY_COMPARE(events->size(), 1);
        QCOMPARE(events->constLast(), state);
        auto* store = AppearanceStore::create(nullptr, nullptr);
        QVERIFY(store->setValue(QStringLiteral("dockEnabled"), true));
        QVERIFY(store->setValue(QStringLiteral("dockEdge"), QStringLiteral("left")));
        state[QStringLiteral("enabled")] = true;
        state[QStringLiteral("edge")] = QStringLiteral("left");
        QTRY_COMPARE(events->size(), 2);
        QCOMPARE(events->constLast(), state);
        QCOMPARE(shell.call(QStringLiteral("dock.status")).result.toObject(), state);
        // Another setting is no change of the dock.
        QVERIFY(store->setValue(QStringLiteral("glow"), false));
        QVERIFY(store->setValue(QStringLiteral("dockEnabled"), false));
        QTRY_COMPARE(events->size(), 3);
        QCOMPARE(events->constLast().value(QStringLiteral("enabled")).toBool(), false);
    }

    void theFiltersOfTheLauncher()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QJsonObject known = shell.call(QStringLiteral("launcher.filters")).result.toObject();
        const QJsonArray filters = known.value(QStringLiteral("filters")).toArray();
        const QJsonArray categories = known.value(QStringLiteral("categories")).toArray();
        QVERIFY(filters.contains(QStringLiteral("apps")));
        QVERIFY(filters.contains(QStringLiteral("emoji")));
        QCOMPARE(categories.first().toString(), QStringLiteral("recent"));
        QVERIFY(categories.size() > 5);
        for (const auto& filter : filters) {
            QVERIFY(!shell.call(QStringLiteral("launcher.open"), {QString(), filter}).isError());
        }
        for (const auto& category : categories) {
            QVERIFY(
                !shell.call(QStringLiteral("launcher.open"), {QString(), QStringLiteral("emoji"), category}).isError());
        }
        QCOMPARE(shell.scene->calls.size(), filters.size() + categories.size());
        // The error lists the values.
        const IpcReply reply = shell.call(QStringLiteral("launcher.open"), {QString(), QStringLiteral("none-such")});
        QVERIFY2(reply.errorMessage.contains(QStringLiteral("emoji")), qPrintable(reply.errorMessage));
    }

    // Each panel and each page that the list has opens.
    void eachPanelOfTheListOpens()
    {
        Shell shell;
        QVERIFY(shell.start());
        QStringList ids;
        const QJsonArray panels = shell.call(QStringLiteral("panels.list")).result.toArray();
        for (const auto& entry : panels) {
            const QString id = entry.toObject().value(QStringLiteral("id")).toString();
            ids.append(id);
            QJsonArray pages = entry.toObject().value(QStringLiteral("pages")).toArray();
            if (id == QLatin1String("status")) {
                // Each icon has a page, also one that this computer does not have.
                QJsonArray expected{QStringLiteral("settings"), QStringLiteral("overflow")};
                const QVariantList order = setting("statusOrder").toList();
                QCOMPARE(order.size(), 10);
                for (const QVariant& icon : order) {
                    expected.append(icon.toString());
                }
                QCOMPARE(pages, expected);
            } else if (id != QLatin1String("quick-settings")) {
                QVERIFY2(pages.isEmpty(), qPrintable(id));
            }
            pages.append(QString());
            for (const auto& page : std::as_const(pages)) {
                const IpcReply reply = shell.call(QStringLiteral("panels.show"), {id, page});
                QVERIFY2(!reply.isError(), qPrintable(id + u'/' + page.toString() + reply.errorMessage));
            }
        }
        QCOMPARE(ids,
                 (QStringList{QStringLiteral("quick-settings"), QStringLiteral("power"), QStringLiteral("status"),
                              QStringLiteral("whats-new"), QStringLiteral("notifications"), QStringLiteral("network"),
                              QStringLiteral("bluetooth"), QStringLiteral("audio"), QStringLiteral("battery"),
                              QStringLiteral("media"), QStringLiteral("clock"), QStringLiteral("tray"),
                              QStringLiteral("systemmetrics"), QStringLiteral("appearance")}));
        QVERIFY(shell.scene->calls.contains(QStringLiteral("show systemmetrics//")));
        QVERIFY(shell.scene->calls.contains(QStringLiteral("show notification//")));
    }

    void theOpenPanel()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto events = shell.changesOf(QStringLiteral("panels"));
        QVERIFY(events);
        const auto state = [](const char* open, const char* page = "", const char* output = "") {
            return QJsonObject{{QStringLiteral("open"), QLatin1String(open)},
                               {QStringLiteral("page"), QLatin1String(page)},
                               {QStringLiteral("output"), QLatin1String(output)}};
        };
        const auto status = [&shell] {
            return shell.call(QStringLiteral("panels.status")).result.toObject();
        };
        const auto tell = [&shell](const char* id, const char* page = "", const char* output = "") {
            shell.shellScene.setOpenSurface(shell.scene.get(), QLatin1String(id), QLatin1String(page),
                                            QLatin1String(output));
        };
        QCOMPARE(status(), state(""));
        tell("controlcenter", "audio", "A");
        QTRY_COMPARE(events->size(), 1);
        QCOMPARE(events->constLast(), state("quick-settings", "audio", "A"));
        QCOMPARE(status(), state("quick-settings", "audio", "A"));
        // A drawer has another name in the scene.
        const std::array names{std::pair{"notification", "notifications"},
                               std::pair{"status-icons", "status"},
                               std::pair{"appstrip-windows", "app-windows"},
                               std::pair{"appstrip-more", "more-apps"},
                               std::pair{"launcher", "launcher"},
                               std::pair{"cheatsheet", "cheatsheet"},
                               std::pair{"dashboard", "dashboard"},
                               std::pair{"appearance", "appearance"},
                               std::pair{"clock", "clock"}};
        for (const auto& [drawer, id] : names) {
            tell(drawer);
            QCOMPARE(status(), state(id));
        }
        // An object that is not the scene changes nothing, and nothing is open without a scene.
        QObject other;
        shell.shellScene.setOpenSurface(&other, QStringLiteral("power"), QString(), QString());
        QCOMPARE(status(), state("clock"));
        shell.shellScene.detach(shell.scene.get());
        QCOMPARE(status(), state(""));
        QTRY_COMPARE(events->constLast(), state(""));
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

    // The lock has three sources. It ends when the last one of them ends.
    void theSceneTellsTheLock()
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
        QStringList told;
        connect(&scene, &ShellScene::lockedChanged, &scene, [&] {
            told.append(scene.isLocked() ? QStringLiteral("locked") : QStringLiteral("open"));
        });
        scene.setLockInUse(&object, true);
        QCOMPARE(told, QStringList());
        holds = true;
        scene.setSceneLocked(&object, true);
        scene.setCompositorLocked(true);
        QCOMPARE(told, QStringList{QStringLiteral("locked")});
        scene.setSceneLocked(&object, false);
        scene.setCompositorLocked(false);
        QCOMPARE(told.size(), 1);
        holds = false;
        scene.setLockInUse(&object, false);
        QCOMPARE(told, (QStringList{QStringLiteral("locked"), QStringLiteral("open")}));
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

    // Phosphor and PlasmaZones call it with the name of a monitor. The code of
    // the error tells them whether to open a sheet of their own.
    void theSheetOfTheShortcutsTellsWhyItDoesNotOpen()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QString output = QGuiApplication::screens().constLast()->name();
        const auto ask = [&shell](const QString& name) {
            return shell.call(QStringLiteral("cheatsheet.toggle"), {name}).errorCode;
        };
        QCOMPARE(ask(output), QString());
        QCOMPARE(shell.scene->calls, QStringList{QString(QStringLiteral("toggle cheatsheet ") + output)});
        QCOMPARE(ask(QStringLiteral("no-such-monitor")), QStringLiteral("NO_OUTPUT"));
        // Older versions of both call a function that is gone. They open their
        // own sheet after this code.
        QCOMPARE(shell.call(QStringLiteral("cheatsheet.toggleForScreen"), {output}).errorCode,
                 QStringLiteral("NO_SUCH_FN"));

        shell.setLocked(true);
        QCOMPARE(ask(output), QStringLiteral("SESSION_LOCKED"));
        shell.setLocked(false);

        shell.openDialog(QStringLiteral("polkit"));
        QCOMPARE(ask(output), QStringLiteral("DIALOG_OPEN"));
        QCOMPARE(ask(QStringLiteral("no-such-monitor")), QStringLiteral("DIALOG_OPEN"));
        // None of the refused calls reached the scene.
        QCOMPARE(shell.scene->calls.size(), 1);

        // With no scene, the shell shows nothing.
        shell.scene.reset();
        shell.popouts.closeAll();
        QCOMPARE(ask(output), QStringLiteral("UNAVAILABLE"));
    }

    // The sheet is a dialog itself. Its own functions still work on it.
    void theOpenSheetDoesNotBlockItself()
    {
        Shell shell;
        QVERIFY(shell.start());
        shell.openDialog(QStringLiteral("cheatsheet"));
        QVERIFY(!shell.call(QStringLiteral("cheatsheet.show")).isError());
        QVERIFY(!shell.call(QStringLiteral("cheatsheet.toggle")).isError());
        // It closes for a monitor that the shell does not know too.
        QVERIFY(!shell.call(QStringLiteral("cheatsheet.toggle"), {QStringLiteral("no-such-monitor")}).isError());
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
        row("appearance.setColorMode", {bad}, "mode");
        row("appearance.setPalette", {bad}, "name");
        row("appearance.setWallpaper", {QStringLiteral("red.png")}, "path");
        row("appearance.setWallpaper", {QStringLiteral("/none/red.png")}, "path");
        row("appearance.setWallpaper", {QStringLiteral("/none/red.png"), QString(), bad}, "fit");
        row("appearance.setting", {bad}, "key");
        row("appearance.setting", {QStringLiteral("wallpaperPalette")}, "key");
        row("appearance.savePreset", {QStringLiteral(" ")}, "name");
        // A preset of the shell has the name.
        row("appearance.savePreset", {QStringLiteral("EMBER"), true}, "name");
        row("appearance.exportPreset", {QStringLiteral("ember"), QStringLiteral("look.json")}, "path");
        row("appearance.exportPreset", {QStringLiteral("ember"), QStringLiteral("/"), true}, "path");
        row("appearance.importPreset", {QStringLiteral("look.json")}, "path");
        row("appearance.importPreset", {QStringLiteral("/none/look.json")}, "path");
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
        row("panels.show", {QStringLiteral("network"), QStringLiteral("wifi")}, "page");
        row("launcher.open", {QString(), bad}, "filter");
        row("launcher.open", {QString(), QStringLiteral("emoji"), bad}, "category");
        row("filepicker.saveFiles", {QString(), QJsonArray{QStringLiteral("../a")}, QString()}, "files");
        row("osd.showText", {QStringLiteral("camera"), QStringLiteral(" ")}, "text");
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
            static const QStringList others{
                QStringLiteral("appearance.clearWallpaper"), QStringLiteral("appearance.savePreset"),
                QStringLiteral("appearance.removePreset"), QStringLiteral("appearance.importPreset"),
                QStringLiteral("appearance.resetBarLayout")};
            const bool isSetter = row.name.startsWith(QLatin1String("appearance.set"))
                && !row.name.startsWith(QLatin1String("appearance.setting"));
            if (!isSetter && !others.contains(row.name) && row.name != QLatin1String("appearance.applyPreset")
                && row.name != QLatin1String("appearance.toggleColorMode")
                && row.name != QLatin1String("appearance.moveWidget") && row.name != QLatin1String("dock.pin")
                && row.name != QLatin1String("dock.unpin")) {
                continue;
            }
            ++setters;
            const IpcReply reply = shell.call(row.name, row.arguments);
            QVERIFY2(reply.errorCode == QLatin1String("BUSY"), qPrintable(row.name + reply.errorCode));
            QVERIFY2(reply.errorMessage.contains(QStringLiteral("Appearance is open")), qPrintable(reply.errorMessage));
        }
        QCOMPARE(setters, 16);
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
            {"bar.activate", {QStringLiteral("clock"), bad}},
            {"panels.toggle", {QStringLiteral("appearance"), QString(), bad}},
            {"clipboard.show", {bad}},
            {"tray.menu", {kTrayApp, bad}},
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
        // Each program of the user can send one, so it is not a message of the shell.
        QCOMPARE(cell("payload").toMap().value(QStringLiteral("fromShell")), QVariant(false));
        // The next one takes its place.
        const IpcReply second = send(QStringLiteral("two"), {{QStringLiteral("replacesId"), id}});
        QCOMPARE(second.result.toObject().value(QStringLiteral("id")).toInt(), id);
        QCOMPARE(shell.notifications.rowCount(), 1);
        QCOMPARE(cell("summary").toString(), QStringLiteral("two"));
        QCOMPARE(cell("urgency").toInt(), 1);
    }

    void theListOfTheNotifications()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto call = [&shell](const char* name, const QJsonArray& arguments = {}) {
            return shell.call(QStringLiteral("notifications.") + QLatin1StringView(name), arguments);
        };
        const auto summaries = [&call] {
            QStringList names;
            const QJsonArray entries = call("list").result.toArray();
            for (const auto& entry : entries) {
                names.append(entry.toObject().value(QStringLiteral("summary")).toString());
            }
            return names.join(u' ');
        };
        const auto send = [&call](const QString& summary, const QString& urgency = QStringLiteral("normal")) {
            return call("send", {summary, QStringLiteral("text"), QJsonObject{{QStringLiteral("urgency"), urgency}}})
                .result.toObject()
                .value(QStringLiteral("id"));
        };
        QCOMPARE(call("list").result.toArray(), QJsonArray());
        for (const char* name : {"dismissLatest", "undoClear"}) {
            QCOMPARE(call(name).errorCode, QStringLiteral("NO_NOTIFICATION"));
        }
        QVERIFY(!call("clear").isError());

        const QDateTime before = QDateTime::currentDateTimeUtc().addSecs(-1);
        const QJsonValue one = send(QStringLiteral("one"), QStringLiteral("low"));
        const QJsonValue two = send(QStringLiteral("two"));
        send(QStringLiteral("three"), QStringLiteral("critical"));
        const QJsonArray newest = call("list", {1}).result.toArray();
        QCOMPARE(newest.size(), 1);
        QJsonObject entry = newest.at(0).toObject();
        const QDateTime time = QDateTime::fromString(entry.take(QStringLiteral("time")).toString(), Qt::ISODate);
        QVERIFY(time.timeSpec() == Qt::UTC && time >= before);
        entry.remove(QStringLiteral("id"));
        QCOMPARE(entry,
                 (QJsonObject{{QStringLiteral("app"), QStringLiteral("Phosphor")},
                              {QStringLiteral("name"), QStringLiteral("Phosphor")},
                              {QStringLiteral("summary"), QStringLiteral("three")},
                              {QStringLiteral("body"), QStringLiteral("text")},
                              {QStringLiteral("urgency"), QStringLiteral("critical")},
                              {QStringLiteral("unread"), true},
                              {QStringLiteral("actions"), QJsonArray()}}));
        QCOMPARE(summaries(), QStringLiteral("three two one"));
        for (const int limit : {0, 51}) {
            QCOMPARE(call("list", {limit}).errorCode, QStringLiteral("INVALID_ARG"));
        }

        QVERIFY(!call("dismiss", {two}).isError());
        QCOMPARE(summaries(), QStringLiteral("three one"));
        QCOMPARE(call("dismiss", {two}).errorCode, QStringLiteral("NO_NOTIFICATION"));
        QCOMPARE(call("dismiss", {-1}).errorCode, QStringLiteral("NO_NOTIFICATION"));
        QVERIFY(!call("undoClear").isError());
        QCOMPARE(summaries(), QStringLiteral("three two one"));
        QVERIFY(!call("dismissLatest").isError());
        QCOMPARE(summaries(), QStringLiteral("two one"));
        QVERIFY(!call("markAllRead").isError());
        QCOMPARE(call("status").result.toObject().value(QStringLiteral("unread")).toInt(-1), 0);
        QVERIFY(!call("clear").isError());
        QCOMPARE(summaries(), QString());
        QVERIFY(!call("undoClear").isError());
        QCOMPARE(summaries(), QStringLiteral("two one"));
        QCOMPARE(call("invoke", {one}).errorCode, QStringLiteral("NOT_SUPPORTED"));
    }

    // The action goes to the app that sent the notification.
    void anActionOfANotification()
    {
        Shell shell;
        QVERIFY(shell.start());
        auto* server = shell.notifications.liveModel()->server();
        QVERIFY(server);
        const uint id =
            server->Notify(QStringLiteral("Mail"), 0, QString(), QStringLiteral("New"), QString(),
                           {QStringLiteral("default"), QStringLiteral("Open"), QStringLiteral("read"),
                            QStringLiteral("Mark as read"), QStringLiteral("inline-reply"), QStringLiteral("Reply")},
                           {{QStringLiteral("desktop-entry"), QStringLiteral("org.example.Mail")}}, 0);
        QStringList invoked;
        connect(server, &PhosphorServiceNotifications::NotificationServer::ActionInvoked, server,
                [&invoked](uint, const QString& key) {
                    invoked.append(key);
                });
        const auto invoke = [&shell](const QJsonArray& arguments) {
            return shell.call(QStringLiteral("notifications.invoke"), arguments);
        };
        const QJsonArray entries = shell.call(QStringLiteral("notifications.list")).result.toArray();
        QCOMPARE(entries.at(0).toObject().value(QStringLiteral("app")).toString(), QStringLiteral("org.example.Mail"));
        QCOMPARE(entries.at(0).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("Mail"));
        QCOMPARE(entries.at(0).toObject().value(QStringLiteral("actions")).toArray(),
                 (QJsonArray{QJsonObject{{QStringLiteral("key"), QStringLiteral("default")},
                                         {QStringLiteral("label"), QStringLiteral("Open")}},
                             QJsonObject{{QStringLiteral("key"), QStringLiteral("read")},
                                         {QStringLiteral("label"), QStringLiteral("Mark as read")}},
                             QJsonObject{{QStringLiteral("key"), QStringLiteral("inline-reply")},
                                         {QStringLiteral("label"), QStringLiteral("Reply")}}}));
        // A reply needs its text. The refused call does not mark the notification as read.
        QCOMPARE(invoke({qint64(id), QStringLiteral("inline-reply")}).errorCode, QStringLiteral("NOT_SUPPORTED"));
        QCOMPARE(shell.notifications.unreadCount(), 1);
        const IpcReply unknown = invoke({qint64(id), QStringLiteral("delete")});
        QCOMPARE(unknown.errorCode, QStringLiteral("INVALID_ARG"));
        QVERIFY2(unknown.errorMessage.contains(QLatin1String("default, read.")), qPrintable(unknown.errorMessage));
        QCOMPARE(invoke({qint64(id) + 1}).errorCode, QStringLiteral("NO_NOTIFICATION"));
        QCOMPARE(invoked, QStringList());
        QVERIFY(!invoke({qint64(id)}).isError());
        QTRY_COMPARE(invoked, QStringList{QStringLiteral("default")});
    }

    // A command has no input event, so the app gets a token that the compositor makes for commands.
    void aCommandLetsAnAppTakeTheFocus()
    {
        Shell shell;
        QVERIFY(shell.start());
        FakeCompositor phosphor;
        shell.compositor.setSocketPathOverride(phosphor.socket());
        shell.compositor.start();
        QTRY_VERIFY(shell.compositor.connected());

        auto* server = shell.notifications.liveModel()->server();
        const uint id = server->Notify(QStringLiteral("Mail"), 0, QString(), QStringLiteral("New"), QString(),
                                       {QStringLiteral("default"), QStringLiteral("Open")},
                                       {{QStringLiteral("desktop-entry"), QStringLiteral("org.example.Mail")}}, 0);
        QStringList tokens;
        connect(server, &PhosphorServiceNotifications::NotificationServer::ActivationToken, server,
                [&tokens](uint, const QString& token) {
                    tokens.append(token);
                });
        QVERIFY(!shell.call(QStringLiteral("notifications.invoke"), {qint64(id)}).isError());
        QTRY_COMPARE(tokens, QStringList{QStringLiteral("token 1")});
        QCOMPARE(phosphor.appIds, QStringList{QStringLiteral("org.example.Mail")});

        FakeTrayApp app;
        PhosphorServiceSni::StatusNotifierItem item(app.service(), QStringLiteral("/Item"));
        shell.tray.add(QStringLiteral("notes"),
                       {{QStringLiteral("item"), QVariant::fromValue(static_cast<QObject*>(&item))}});
        const QString key = QStringLiteral("notes|/Item");
        shell.scene->useTrayApp = [&item] {
            item.activate(1, 2);
        };
        const auto call = [&shell, &key](const char* function) {
            return shell.call(QString::fromLatin1(function), {key});
        };
        // QTRY_VERIFY can call it more than one time.
        QVERIFY(waitFor([&call] {
            return !call("tray.activate").isError();
        }));
        QTRY_COMPARE(app.calls().join(QLatin1Char(' ')), QStringLiteral("token 2 Activate"));
        shell.scene->useTrayApp = [&item] {
            item.contextMenu(1, 2);
        };
        app.clearCalls();
        QVERIFY(!call("tray.menu").isError());
        QTRY_COMPARE(app.calls().join(QLatin1Char(' ')), QStringLiteral("token 3 ContextMenu"));

        // A click after a command has its own token.
        app.clearCalls();
        item.activate(1, 2);
        QTRY_COMPARE(app.calls().size(), 1);
        QCOMPARE(app.calls(), QStringList{QStringLiteral("Activate")});
        QCOMPARE(phosphor.appIds.size(), 3);
    }

    void doNotDisturbWithAnEnd()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QDateTime now(QDate(2026, 3, 1), QTime(12, 0), QTimeZone::UTC);
        shell.notifications.setClock([now] {
            return now;
        });
        // "on until", or the error.
        const auto call = [&shell](const char* name, const QJsonArray& arguments = {}) {
            const IpcReply reply = shell.call(QStringLiteral("notifications.") + QLatin1StringView(name), arguments);
            const QJsonObject state = reply.result.toObject();
            return reply.isError() ? reply.errorCode
                                   : (state.value(QStringLiteral("doNotDisturb")).toBool() ? QStringLiteral("on ")
                                                                                           : QStringLiteral("off "))
                    + state.value(QStringLiteral("doNotDisturbUntil")).toString(QStringLiteral("-"));
        };
        QCOMPARE(call("setDoNotDisturb", {true, 45}), QStringLiteral("on 2026-03-01T12:45:00Z"));
        QCOMPARE(call("status"), QStringLiteral("on 2026-03-01T12:45:00Z"));
        QCOMPARE(call("setDoNotDisturb", {true}), QStringLiteral("on -"));
        QCOMPARE(call("toggleDoNotDisturb"), QStringLiteral("off -"));
        QCOMPARE(call("toggleDoNotDisturb"), QStringLiteral("on -"));
        QCOMPARE(call("setDoNotDisturb", {true, 1441}), QStringLiteral("INVALID_ARG"));
        QCOMPARE(call("setDoNotDisturb", {true, -1}), QStringLiteral("INVALID_ARG"));
        QCOMPARE(call("setDoNotDisturb", {false, 5}), QStringLiteral("INVALID_ARG"));
        QCOMPARE(call("status"), QStringLiteral("on -"));

        // A state that is not saved does not change.
        const QString file = shell.dir.filePath(QStringLiteral("state/notifications.json"));
        QFile saved(file);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        const QByteArray bytes = saved.readAll();
        QVERIFY(bytes.contains("\"doNotDisturb\": true"));
        saved.close();
        QVERIFY(QFile::remove(file) && QDir().mkpath(file));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("Could not save the state")));
        QCOMPARE(call("setDoNotDisturb", {false}), QStringLiteral("WRITE_FAILED"));
        QCOMPARE(call("status"), QStringLiteral("on -"));
    }

    void theRulesOfTheApps()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto call = [&shell](const char* name, const QJsonArray& arguments = {}) {
            return shell.call(QStringLiteral("notifications.") + QLatin1StringView(name), arguments);
        };
        const auto rule = [](bool suppress, int timeout) {
            return QJsonObject{{QStringLiteral("app"), kApp},
                               {QStringLiteral("name"), kApp},
                               {QStringLiteral("suppress"), suppress},
                               {QStringLiteral("timeout"), timeout}};
        };
        QCOMPARE(call("rules").result.toArray(), QJsonArray());
        QCOMPARE(call("setRule", {kApp, true}).result.toObject(), QJsonObject());
        // It replaces the rule, also by another spelling of the ID, and gives the old one.
        QCOMPARE(call("setRule", {QString(kApp.toLower() + QStringLiteral(".desktop")), false, 4000}).result.toObject(),
                 rule(true, -1));
        QCOMPARE(call("rules").result.toArray(), QJsonArray{rule(false, 4000)});
        QCOMPARE(call("setRule", {QStringLiteral(" "), true}).errorCode, QStringLiteral("INVALID_ARG"));
        QCOMPARE(call("setRule", {QString(200, u'a'), true}).errorCode, QStringLiteral("INVALID_ARG"));
        QCOMPARE(call("setRule", {kApp, true, -2}).errorCode, QStringLiteral("INVALID_ARG"));
        QCOMPARE(call("setRule", {kApp, true, 3600001}).errorCode, QStringLiteral("INVALID_ARG"));
        QCOMPARE(call("removeRule", {QStringLiteral("other")}).errorCode, QStringLiteral("NO_APP"));

        // The file cannot be written, so the rules stay. A link does that for root too.
        const QString path = shell.dir.filePath(QStringLiteral("config/rules.json"));
        QCOMPARE(shell.rules.stateFilePath(), path);
        const QString real = shell.dir.filePath(QStringLiteral("real.json"));
        QVERIFY(QFile::rename(path, real) && QFile::link(real, path));
        QCOMPARE(call("setRule", {kApp, true}).errorCode, QStringLiteral("WRITE_FAILED"));
        QCOMPARE(call("setRule", {QStringLiteral("other"), true}).errorCode, QStringLiteral("WRITE_FAILED"));
        QCOMPARE(call("removeRule", {kApp}).errorCode, QStringLiteral("WRITE_FAILED"));
        QCOMPARE(call("rules").result.toArray(), QJsonArray{rule(false, 4000)});
        QVERIFY(QFile::remove(path) && QFile::rename(real, path));

        // A file with a mistake stays, and the error tells what to do.
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray good = file.readAll();
        file.close();
        const auto write = [&file](const QByteArray& text) {
            const bool isWritten = file.open(QIODevice::WriteOnly) && file.write(text) == text.size();
            file.close();
            return isWritten;
        };
        for (const auto& [text, reason] :
             {std::pair(QByteArrayLiteral("{\"rules\": 1}"),
                        "saved. rules.json: rules must be a list. Correct the file"),
              std::pair(QByteArray(), "saved. rules.json: the file is empty. Correct the file")}) {
            QVERIFY(write(text));
            const IpcReply faulty = call("setRule", {kApp, true});
            QCOMPARE(faulty.errorCode, QStringLiteral("WRITE_FAILED"));
            QVERIFY2(faulty.errorMessage.contains(QLatin1String(reason)), qPrintable(faulty.errorMessage));
            QCOMPARE(call("rules").result.toArray(), QJsonArray{rule(false, 4000)});
        }
        QVERIFY(write(good));

        // A name finds the rule that the panel made, and not a second one.
        QVERIFY(shell.rules.addRule(QStringLiteral("org.example.Fox"), QStringLiteral("Fox")));
        QCOMPARE(
            call("setRule", {QStringLiteral("fox"), true}).result.toObject().value(QStringLiteral("app")).toString(),
            QStringLiteral("org.example.Fox"));
        QCOMPARE(call("rules").result.toArray().size(), 2);
        QVERIFY(shell.rules.addRule(QStringLiteral("com.example.Fox"), QStringLiteral("Fox")));
        const IpcReply twoApps = call("removeRule", {QStringLiteral("Fox")});
        QCOMPARE(twoApps.errorCode, QStringLiteral("INVALID_ARG"));
        QVERIFY2(twoApps.errorMessage.contains(QLatin1String("org.example.Fox")), qPrintable(twoApps.errorMessage));
        QVERIFY(!call("removeRule", {QStringLiteral("com.example.Fox")}).isError());
        QVERIFY(!call("removeRule", {QStringLiteral("Fox")}).isError());
        QVERIFY(!call("removeRule", {kApp}).isError());
        QCOMPARE(call("rules").result.toArray(), QJsonArray());
    }

    // The name of an app in a rule can be a text of the user, so the event has
    // only the number of the rules.
    void theRulesOfTheAppsTellTheirChanges()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto events = shell.changesOf(QStringLiteral("notifications"), QStringLiteral("rulesChanged"));
        QVERIFY(events);
        const auto count = [](int number) {
            return QJsonObject{{QStringLiteral("count"), number}};
        };
        const auto setRule = [&shell](const QJsonArray& arguments) {
            return !shell.call(QStringLiteral("notifications.setRule"), arguments).isError();
        };
        QVERIFY(setRule({kApp, true}));
        QTRY_COMPARE(*events, QList<QJsonObject>{count(1)});
        // Another value is a change too, and the same one is none.
        QVERIFY(setRule({kApp, false, 4000}));
        QTRY_COMPARE(*events, (QList<QJsonObject>{count(1), count(1)}));
        QVERIFY(setRule({kApp, false, 4000}));
        QTest::qWait(100);
        QCOMPARE(events->size(), 2);

        // The panel makes a rule.
        QVERIFY(shell.rules.addRule(QStringLiteral("org.example.Fox"), QStringLiteral("Secret")));
        QTRY_COMPARE(events->size(), 3);
        QCOMPARE(events->constLast(), count(2));
        // The changes that come together are one event.
        QVERIFY(shell.rules.removeRule(QStringLiteral("org.example.Fox")));
        QVERIFY(shell.rules.removeRule(kApp));
        QTRY_COMPARE(events->size(), 4);
        QCOMPARE(events->constLast(), count(0));

        // The user edits the file.
        shell.rules.followFile();
        QFile file(shell.rules.stateFilePath());
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(R"({"version": 1, "rules": [{"appId": "org.example.Fox", "suppress": true}]})") > 0);
        file.close();
        QTRY_COMPARE(events->size(), 5);
        QCOMPARE(events->constLast(), count(1));
        QCOMPARE(shell.call(QStringLiteral("notifications.rules")).result.toArray().size(), 1);
    }

    // No event has the text of a notification.
    void theNotificationsTellTheirChanges()
    {
        Shell shell;
        QVERIFY(shell.start());
        QList<QJsonObject> events;
        connect(&shell.client, &PhosphorIpc::IpcClient::eventReceived, &shell.client,
                [&events](qint64, const QString&, const QString&, const QJsonArray& arguments) {
                    events.append(arguments.at(0).toObject());
                });
        std::optional<IpcReply> subscribed;
        shell.client.subscribe(QStringLiteral("notifications"), QStringLiteral("changed"),
                               [&subscribed](const IpcReply& reply) {
                                   subscribed = reply;
                               });
        QTRY_VERIFY(subscribed.has_value() && !subscribed->isError());
        const auto state = [](int count, int unread, bool quiet, bool undo) {
            return QJsonObject{{QStringLiteral("count"), count},
                               {QStringLiteral("unread"), unread},
                               {QStringLiteral("doNotDisturb"), quiet},
                               {QStringLiteral("doNotDisturbUntil"), QJsonValue::Null},
                               {QStringLiteral("canUndo"), undo}};
        };
        // By a command, by another program and by the panel.
        QVERIFY(!shell.call(QStringLiteral("notifications.send"), {QStringLiteral("secret"), QString()}).isError());
        QTRY_COMPARE(events, QList<QJsonObject>{state(1, 1, false, false)});
        shell.notifications.liveModel()->server()->Notify(QStringLiteral("Mail"), 0, QString(),
                                                          QStringLiteral("secret"), QString(), {}, {}, 0);
        QTRY_COMPARE(events.size(), 2);
        QCOMPARE(events.at(1), state(2, 2, false, false));
        shell.notifications.setDoNotDisturb(true);
        QTRY_COMPARE(events.size(), 3);
        QCOMPARE(events.at(2), state(2, 2, true, false));
        // The changes that come together are one event.
        shell.notifications.clear();
        QTRY_COMPARE(events.size(), 4);
        QCOMPARE(events.at(3), state(0, 0, true, true));
        shell.notifications.markAllRead();
        QTest::qWait(100);
        QCOMPARE(events.size(), 4);
    }

    void theTray()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto call = [&shell](const char* function, const QJsonArray& arguments = {}) {
            return shell.call(QStringLiteral("tray.") + QLatin1String(function), arguments);
        };
        const auto count = [](int apps) {
            return QJsonObject{{QStringLiteral("count"), apps}};
        };
        const auto app = [](const char* key, const char* title, const char* status, bool hasMenu) {
            return QJsonObject{{QStringLiteral("key"), QString::fromLatin1(key)},
                               {QStringLiteral("title"), QString::fromLatin1(title)},
                               {QStringLiteral("status"), QString::fromLatin1(status)},
                               {QStringLiteral("hasMenu"), hasMenu}};
        };
        const auto events = shell.changesOf(QStringLiteral("tray"));
        QVERIFY(events);
        QCOMPARE(call("status").result.toObject(), count(1));
        shell.tray.add(QStringLiteral("sync"),
                       {{QStringLiteral("toolTipTitle"), QStringLiteral("Files")},
                        {QStringLiteral("status"), int(FakeTray::Status::NeedsAttention)},
                        {QStringLiteral("menuPath"), QStringLiteral("/")}});
        shell.tray.add(QStringLiteral("backup"), {{QStringLiteral("status"), int(FakeTray::Status::Passive)}});
        // The two are one event.
        QTRY_COMPARE(*events, QList<QJsonObject>{count(3)});
        QCOMPARE(call("status").result.toObject(), count(3));
        const QJsonArray apps{app("org.example.Chat|/Item", "Chat", "active", true),
                              app("sync|/Item", "Files", "attention", false),
                              app("backup|/Item", "backup", "passive", false)};
        QCOMPARE(call("list").result.toArray(), apps);

        for (const QString& bad : {QString(), QStringLiteral("sync")}) {
            QCOMPARE(call("activate", {bad}).errorCode, QStringLiteral("NO_TRAY_APP"));
            QCOMPARE(call("menu", {bad}).errorCode, QStringLiteral("NO_TRAY_APP"));
        }
        QCOMPARE(shell.scene->calls, QStringList{});
        shell.tray.removeFirst();
        QTRY_COMPARE(events->size(), 2);
        QCOMPARE(events->constLast(), count(2));
        QCOMPARE(call("activate", {kTrayApp}).errorCode, QStringLiteral("NO_TRAY_APP"));

        // The user takes the tray out of the bar.
        shell.shellScene.setTray(shell.scene.get(), nullptr);
        QTRY_COMPARE(events->size(), 3);
        QCOMPARE(events->constLast(), count(0));
        QCOMPARE(call("list").result.toArray(), QJsonArray());
        QCOMPARE(call("menu", {QStringLiteral("sync|/Item")}).errorCode, QStringLiteral("NO_TRAY_APP"));
        // An old scene changes nothing.
        QObject old;
        shell.shellScene.setTray(&old, &shell.tray.items);
        QVERIFY(!shell.shellScene.tray());
        shell.shellScene.setTray(shell.scene.get(), &shell.tray.items);
        QTRY_COMPARE(events->size(), 4);
        QCOMPARE(events->constLast(), count(2));
        // The next scene brings its own.
        shell.shellScene.detach(shell.scene.get());
        QTRY_COMPARE(events->size(), 5);
        QCOMPARE(events->constLast(), count(0));
    }

    void theClipboard()
    {
        QVERIFY(copyBeforeTheStart(QStringLiteral("copied text")));
        const auto removeHistory = qScopeGuard([] {
            clipboardStore().removeRecursively();
        });
        Shell shell;
        QVERIFY(shell.start());
        const auto count = [&shell] {
            return shell.call(QStringLiteral("clipboard.status")).result;
        };
        const auto clear = [&shell](const QJsonArray& arguments) {
            return shell.call(QStringLiteral("clipboard.clear"), arguments).errorCode;
        };
        const QJsonObject one{{QStringLiteral("count"), 1}};
        const auto events = shell.changesOf(QStringLiteral("clipboard"));
        QVERIFY(events);
        QCOMPARE(count(), QJsonValue(one));
        QCOMPARE(clear({}), QStringLiteral("NOT_CONFIRMED"));
        QCOMPARE(clear({false}), QStringLiteral("NOT_CONFIRMED"));
        shell.setLocked(true);
        QCOMPARE(clear({true}), QStringLiteral("SESSION_LOCKED"));
        shell.setLocked(false);
        QCOMPARE(count(), QJsonValue(one));

        // A directory in the place of the file refuses the write.
        const QDir store = clipboardStore();
        const QString index = QStringLiteral("index.json");
        QVERIFY(QFile::remove(store.filePath(index)));
        QVERIFY(store.mkpath(index));
        const IpcReply failed = shell.call(QStringLiteral("clipboard.clear"), {true});
        QCOMPARE(failed.errorCode, QStringLiteral("WRITE_FAILED"));
        QVERIFY(!failed.errorMessage.contains(QLatin1String("copied text")) && failed.errorDetail.isEmpty());
        QCOMPARE(count(), QJsonValue(one));
        QVERIFY(store.rmdir(index));
        QCOMPARE(clear({true}), QString());
        const QJsonObject none{{QStringLiteral("count"), 0}};
        QCOMPARE(count(), QJsonValue(none));
        QTRY_COMPARE(events->size(), 1);
        QCOMPARE(events->constFirst(), none);
        QVERIFY(QDir(store.filePath(QStringLiteral("blobs"))).isEmpty());
    }

    // Each event of each target, and each answer of the clipboard.
    void noEventHasATextOfTheUser()
    {
        const QString copied = QStringLiteral("copied-secret");
        const QString sent = QStringLiteral("sent-secret");
        QVERIFY(copyBeforeTheStart(copied));
        const auto removeHistory = qScopeGuard([] {
            clipboardStore().removeRecursively();
        });
        Shell shell;
        QVERIFY(shell.start());
        QStringList from;
        QByteArray told;
        connect(&shell.client, &PhosphorIpc::IpcClient::eventReceived, &shell.client,
                [&from, &told](qint64, const QString& target, const QString& event, const QJsonArray& arguments) {
                    from.append(target + u'.' + event);
                    told += QJsonDocument(arguments).toJson();
                });
        int asked = 0;
        int answered = 0;
        for (const QString& target : shell.router.listTargets()) {
            const QJsonArray events = shell.router.schemaFor(target).value(QStringLiteral("signals")).toArray();
            for (const QJsonValue& event : events) {
                ++asked;
                shell.client.subscribe(target, event.toObject().value(QStringLiteral("name")).toString(),
                                       [&answered](const IpcReply& reply) {
                                           answered += reply.isError() ? 0 : 1;
                                       });
            }
        }
        QVERIFY(asked > 10);
        QTRY_COMPARE(answered, asked);
        QVERIFY(!shell.call(QStringLiteral("notifications.send"), {sent, sent}).isError());
        told += QJsonDocument(shell.call(QStringLiteral("clipboard.status")).result.toObject()).toJson();
        QVERIFY(!shell.call(QStringLiteral("clipboard.show")).isError());
        QVERIFY(!shell.call(QStringLiteral("clipboard.clear"), {true}).isError());
        shell.tray.removeFirst();
        QTRY_VERIFY(from.contains(QStringLiteral("notifications.changed"))
                    && from.contains(QStringLiteral("tray.changed")));
        QTest::qWait(100);
        QVERIFY2(!told.contains(copied.toUtf8()) && !told.contains(sent.toUtf8()), told.constData());
    }

    void theNightLight()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto events = shell.changesOf(QStringLiteral("nightlight"));
        QVERIFY(events);
        const auto call = [&shell](const char* function, const QJsonArray& arguments = {}) {
            return shell.call(QStringLiteral("nightlight.") + QLatin1String(function), arguments);
        };
        QJsonObject state{
            {QStringLiteral("available"), true},
            {QStringLiteral("enabled"), false},
            {QStringLiteral("running"), false},
            {QStringLiteral("paused"), false},
            {QStringLiteral("temperature"), PhosphorServiceNightLight::NightLight::DefaultNightTemperature},
            {QStringLiteral("schedule"), QStringLiteral("custom")},
            {QStringLiteral("morning"), QStringLiteral("06:00")},
            {QStringLiteral("evening"), QStringLiteral("18:00")},
            {QStringLiteral("needsLocation"), false}};
        QCOMPARE(call("status").result.toObject(), state);
        const auto change = [&state](const char* key, const QJsonValue& value) {
            state.insert(QLatin1String(key), value);
        };
        // Nothing to pause.
        QCOMPARE(call("setPaused", {true}).errorCode, QStringLiteral("NOT_SUPPORTED"));
        QCOMPARE(call("setPaused", {false}).result.toObject(), state);

        change("schedule", QStringLiteral("manual"));
        QCOMPARE(call("setSchedule", {QStringLiteral("manual")}).result.toObject(), state);
        QTRY_COMPARE(events->size(), 1);
        change("enabled", true);
        change("running", true);
        QCOMPARE(call("toggle").result.toObject(), state);
        QVERIFY(shell.fakeGamma->active);
        // One event for the change, and none for a command that changes nothing.
        QCOMPARE(call("setEnabled", {true}).result.toObject(), state);
        QTRY_COMPARE(events->size(), 2);
        QCOMPARE(events->at(1), state);
        change("paused", true);
        change("running", false);
        QCOMPARE(call("setPaused", {true}).result.toObject(), state);
        change("paused", false);
        change("running", true);
        QCOMPARE(call("setPaused", {false}).result.toObject(), state);
        change("temperature", 3200);
        QCOMPARE(call("setTemperature", {3200}).result.toObject(), state);

        // The schedule automatic needs a location, and the state does not tell it.
        QCOMPARE(call("setSchedule", {QStringLiteral("automatic")}).errorCode, QStringLiteral("LOCATION_REQUIRED"));
        QCOMPARE(call("status").result.toObject(), state);
        QCOMPARE(call("setLocation", {52.5, 13.4}).result.toObject(), state);
        QCOMPARE(call("setSchedule", {QStringLiteral("automatic")})
                     .result.toObject()
                     .value(QStringLiteral("schedule"))
                     .toString(),
                 QStringLiteral("automatic"));
        const QJsonObject times =
            call("setTimes", {QStringLiteral("07:30"), QStringLiteral("21:15")}).result.toObject();
        QCOMPARE(times.value(QStringLiteral("schedule")).toString(), QStringLiteral("custom"));
        QCOMPARE(times.value(QStringLiteral("morning")).toString(), QStringLiteral("07:30"));
        QCOMPARE(times.value(QStringLiteral("evening")).toString(), QStringLiteral("21:15"));
        // One event for each of the seven changes, in their order.
        QTRY_VERIFY(!events->isEmpty() && events->constLast() == times);
        QCOMPARE(events->size(), 7);
        QCOMPARE(QuickSettingsTestSupport::savedSettings(shell.nightLightFile())
                     .value(QStringLiteral("latitude"))
                     .toDouble(),
                 52.5);
        for (const QJsonObject& event : *events) {
            QVERIFY(!event.contains(QStringLiteral("latitude")));
        }
    }

    void aNightLightThatCannotChange()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto refused = [&shell](const char* function, const QJsonArray& arguments, const char* argument) {
            const IpcReply reply = shell.call(QStringLiteral("nightlight.") + QLatin1String(function), arguments);
            return reply.errorCode == QLatin1String("INVALID_ARG")
                && reply.errorDetail.value(QStringLiteral("argument")).toString() == QLatin1String(argument);
        };
        QVERIFY(refused("setTemperature", {900}, "kelvin"));
        QVERIFY(refused("setSchedule", {QStringLiteral("sometimes")}, "name"));
        QVERIFY(refused("setTimes", {QStringLiteral("25:00"), QStringLiteral("21:00")}, "morning"));
        QVERIFY(refused("setTimes", {QStringLiteral("06:00"), QStringLiteral("evening")}, "evening"));
        QVERIFY(refused("setTimes", {QStringLiteral("06:00"), QStringLiteral("06:00")}, "evening"));
        QVERIFY(refused("setLocation", {91, 0}, "latitude"));
        QVERIFY(refused("setLocation", {0, -181}, "longitude"));
        QVERIFY(!QFile::exists(shell.nightLightFile()));

        shell.fakeGamma->setAvailable(false);
        QCOMPARE(shell.call(QStringLiteral("nightlight.toggle")).errorCode, QStringLiteral("UNAVAILABLE"));
        QCOMPARE(shell.call(QStringLiteral("nightlight.setPaused"), {true}).errorCode, QStringLiteral("UNAVAILABLE"));
        QVERIFY(!shell.quickSettings->nightLightEnabled());
        shell.fakeGamma->setAvailable(true);

        // A file with a mistake stays, and the night light too.
        QVERIFY(QDir(shell.dir.path()).mkpath(QStringLiteral("config")));
        QFile file(shell.nightLightFile());
        for (const QByteArray& text : {QByteArrayLiteral("{"), QByteArray()}) {
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(text);
            file.close();
            QCOMPARE(shell.call(QStringLiteral("nightlight.toggle")).errorCode, QStringLiteral("WRITE_FAILED"));
            QVERIFY(!shell.quickSettings->nightLightEnabled());
        }
    }

    void thePowerProfile()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto events = shell.changesOf(QStringLiteral("powerprofile"));
        QVERIFY(events);
        const auto profile = [](const IpcReply& reply) {
            return reply.result.toObject().value(QStringLiteral("profile")).toString();
        };
        const QString status = QStringLiteral("powerprofile.status");
        const QString set = QStringLiteral("powerprofile.set");
        const QString cycle = QStringLiteral("powerprofile.cycle");
        const QJsonObject before = shell.call(status).result.toObject();
        QCOMPARE(before.value(QStringLiteral("available")).toBool(), true);
        QCOMPARE(before.value(QStringLiteral("profiles")).toArray().size(), 3);
        QVERIFY(before.value(QStringLiteral("degraded")).isNull());
        QCOMPARE(profile(shell.call(status)), QStringLiteral("balanced"));
        QCOMPARE(profile(shell.call(cycle)), QStringLiteral("performance"));
        // The state is new when the command answers.
        QCOMPARE(profile(shell.call(status)), QStringLiteral("performance"));
        QCOMPARE(profile(shell.call(cycle)), QStringLiteral("power-saver"));
        QCOMPARE(profile(shell.call(set, {QStringLiteral("power-saver")})), QStringLiteral("power-saver"));
        QCOMPARE(shell.fakeProfiles.profileWrites.size(), 2);
        QTRY_COMPARE(events->size(), 2);
        QCOMPARE(shell.call(set, {QStringLiteral("turbo")}).errorCode, QStringLiteral("INVALID_ARG"));

        // A second command while the first one waits.
        shell.fakeProfiles.delayPowerWrites = true;
        std::optional<IpcReply> first;
        shell.client.call(QStringLiteral("powerprofile"), QStringLiteral("set"), {QStringLiteral("balanced")},
                          [&first](const IpcReply& reply) {
                              first = reply;
                          });
        QTRY_COMPARE(shell.fakeProfiles.heldWrites.size(), 1);
        QCOMPARE(shell.call(cycle).errorCode, QStringLiteral("BUSY"));
        QVERIFY(!first);
        shell.fakeProfiles.finishPowerWrite(shell.fakeProfiles.heldWrites.constFirst(), true);
        QTRY_VERIFY(first.has_value());
        QCOMPARE(first->errorCode, QStringLiteral("UNAVAILABLE"));
        QCOMPARE(profile(shell.call(status)), QStringLiteral("power-saver"));

        shell.fakeProfiles.profiles = {QStringLiteral("power-saver"), QStringLiteral("balanced")};
        shell.fakeProfiles.changed();
        QTRY_COMPARE(shell.quickSettings->powerProfiles().size(), 2);
        QCOMPARE(shell.call(set, {QStringLiteral("performance")}).errorCode, QStringLiteral("NOT_SUPPORTED"));
        QVERIFY(shell.profileBus.unregisterService(QuickSettingsTestSupport::powerService));
        QTRY_VERIFY(!shell.quickSettings->powerAvailable());
        QCOMPARE(shell.call(set, {QStringLiteral("balanced")}).errorCode, QStringLiteral("UNAVAILABLE"));
        QCOMPARE(shell.call(cycle).errorCode, QStringLiteral("UNAVAILABLE"));
        QVERIFY(shell.call(status).result.toObject().value(QStringLiteral("profile")).isNull());
    }

    void theBattery()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto events = shell.changesOf(QStringLiteral("battery"));
        QVERIFY(events);
        const auto state = [](bool present, bool onBattery, bool charging, const QJsonValue& percent,
                              const QJsonValue& toEmpty, const QJsonValue& toFull, const char* warning) {
            return QJsonObject{{QStringLiteral("present"), present},
                               {QStringLiteral("onBattery"), onBattery},
                               {QStringLiteral("charging"), charging},
                               {QStringLiteral("percent"), percent},
                               {QStringLiteral("secondsToEmpty"), toEmpty},
                               {QStringLiteral("secondsToFull"), toFull},
                               {QStringLiteral("warning"), QLatin1String(warning)}};
        };
        const QJsonValue unknown(QJsonValue::Null);
        const auto status = [&shell] {
            return shell.call(QStringLiteral("battery.status")).result.toObject();
        };
        QCOMPARE(status(), state(false, false, false, unknown, unknown, unknown, "none"));
        shell.power.setCriticalAction(PowerPolicyController::CriticalAction::Ignore);
        shell.power.applyBatterySnapshot(
            {.hasBattery = true, .percentage = 60.4, .charging = true, .secondsToFull = 1800});
        QCOMPARE(status(), state(true, false, true, 60, unknown, 1800, "none"));
        QTRY_COMPARE(events->size(), 1);
        QCOMPARE(events->at(0), status());
        // The same number of percent is no change.
        shell.power.applyBatterySnapshot(
            {.hasBattery = true, .percentage = 60.2, .charging = true, .secondsToFull = 1800});
        QCOMPARE(status(), events->at(0));
        shell.power.applyBatterySnapshot(
            {.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 12, .secondsToEmpty = 900});
        QCOMPARE(status(), state(true, true, false, 12, 900, unknown, "low"));
        QTRY_COMPARE(events->size(), 2);
        QCOMPARE(events->at(1), status());
        shell.power.applyBatterySnapshot(
            {.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 3, .secondsToEmpty = 200});
        QCOMPARE(status(), state(true, true, false, 3, 200, unknown, "critical"));
    }

    void theRadios()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto events = shell.changesOf(QStringLiteral("radios"));
        QVERIFY(events);
        const auto state = [](bool airplaneMode, bool wifi, bool bluetooth, bool wwan, bool canRestore) {
            const auto radio = [](bool enabled) {
                return QJsonObject{{QStringLiteral("available"), true}, {QStringLiteral("enabled"), enabled}};
            };
            return QJsonObject{{QStringLiteral("airplaneMode"), airplaneMode},
                               {QStringLiteral("wifi"), radio(wifi)},
                               {QStringLiteral("bluetooth"), radio(bluetooth)},
                               {QStringLiteral("wwan"), radio(wwan)},
                               {QStringLiteral("restoreAvailable"), canRestore}};
        };
        const auto change = [](const QJsonObject& previous, const QJsonObject& now) {
            return QJsonObject{{QStringLiteral("previous"), previous}, {QStringLiteral("state"), now}};
        };
        const QString status = QStringLiteral("radios.status");
        const QString airplaneMode = QStringLiteral("radios.setAirplaneMode");
        const QString restore = QStringLiteral("radios.restore");
        const QJsonObject on = state(false, true, true, true, false);
        const QJsonObject off = state(true, false, false, false, true);
        QCOMPARE(shell.call(status).result.toObject(), on);
        QCOMPARE(shell.call(restore).errorCode, QStringLiteral("NOT_SUPPORTED"));
        // Nothing to change is no error.
        QCOMPARE(shell.call(airplaneMode, {false}).result.toObject(), change(on, on));
        QCOMPARE(shell.call(airplaneMode, {true}).result.toObject(), change(on, off));
        QCOMPARE(shell.call(status).result.toObject(), off);
        QTRY_VERIFY(events->contains(off));
        QCOMPARE(shell.call(airplaneMode, {false}).result.toObject(), change(off, on));
        QCOMPARE(shell.call(QStringLiteral("radios.setWwan"), {false}).result.toObject(),
                 change(on, state(false, true, true, false, false)));

        // A service that refuses, and one that does not answer.
        shell.fakeRadios.denied = QStringLiteral("WirelessEnabled");
        QCOMPARE(shell.call(QStringLiteral("radios.setWifi"), {false}).errorCode, QStringLiteral("CALL_FAILED"));
        shell.fakeRadios.denied.clear();
        shell.fakeRadios.delayed = true;
        const auto first = shell.begin(QStringLiteral("radios.setBluetooth"), {false});
        QTRY_COMPARE(shell.fakeRadios.held.size(), 1);
        QCOMPARE(shell.call(QStringLiteral("radios.setWifi"), {false}).errorCode, QStringLiteral("BUSY"));
        shell.airplane->setAnswerTime(100);
        QTRY_VERIFY(first->has_value());
        QCOMPARE((*first)->errorCode, QStringLiteral("CALL_FAILED"));
        shell.fakeRadios.delayed = false;

        shell.fakeRadios.property(RadioTestSupport::networkPath, QStringLiteral("WirelessEnabled"), false);
        shell.fakeRadios.property(RadioTestSupport::networkPath, QStringLiteral("WirelessHardwareEnabled"), false);
        QTRY_VERIFY(!shell.airplane->wifiHardwareEnabled());
        const IpcReply blocked = shell.call(QStringLiteral("radios.setWifi"), {true});
        QCOMPARE(blocked.errorCode, QStringLiteral("UNAVAILABLE"));
        QVERIFY(blocked.errorMessage.contains(QLatin1String("switch")));
        QVERIFY(!shell.fakeRadios.writes.contains(QStringLiteral("FORBIDDEN_GLOBAL_ENABLE")));
    }

    void theNetworks()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto events = shell.changesOf(QStringLiteral("network"));
        QVERIFY(events);
        const auto network = [](const char* ssid, int strength, bool secured, bool saved, bool connected) {
            return QJsonObject{{QStringLiteral("ssid"), QLatin1String(ssid)},
                               {QStringLiteral("strength"), strength},
                               {QStringLiteral("secured"), secured},
                               {QStringLiteral("saved"), saved},
                               {QStringLiteral("connected"), connected}};
        };
        const QJsonArray networks{network("Home", 80, true, true, false), network("Cafe", 60, false, false, false),
                                  network("Office", 50, true, false, false), network("Twin", 30, false, false, false)};
        const QString accessPoints = QStringLiteral("network.accessPoints");
        QCOMPARE(shell.call(accessPoints).result.toArray(), networks);
        QCOMPARE(shell.call(QStringLiteral("network.scan")).result.toArray(), networks);
        // A network that comes after the end of the search is in the list too.
        shell.fakeRadios.newPoint = {.ssid = QStringLiteral("Library"), .strength = 10, .isSecured = false};
        QJsonArray more = networks;
        more.append(network("Library", 10, false, false, false));
        QCOMPARE(shell.call(QStringLiteral("network.scan")).result.toArray(), more);
        shell.fakeRadios.refused = {QStringLiteral("RequestScan")};
        QCOMPARE(shell.call(QStringLiteral("network.scan")).errorCode, QStringLiteral("CALL_FAILED"));
        shell.fakeRadios.refused.clear();

        const QJsonArray connections = shell.call(QStringLiteral("network.connections")).result.toArray();
        QCOMPARE(connections.size(), 3);
        QCOMPARE(connections.at(1).toObject(),
                 (QJsonObject{{QStringLiteral("id"), QStringLiteral("uuid-cable")},
                              {QStringLiteral("name"), QStringLiteral("Cable")},
                              {QStringLiteral("type"), QStringLiteral("802-3-ethernet")},
                              {QStringLiteral("active"), true}}));
        QCOMPARE(connections.at(0).toObject().value(QStringLiteral("active")), QJsonValue(false));
        shell.fakeRadios.activeProfiles.clear();
        QCOMPARE(shell.call(QStringLiteral("network.connections"))
                     .result.toArray()
                     .at(1)
                     .toObject()
                     .value(QStringLiteral("active")),
                 QJsonValue(false));

        // The session locks while the reply waits.
        shell.fakeRadios.activeProfiles = {QStringLiteral("uuid-home")};
        shell.fakeRadios.holdsReads = true;
        const auto waiting = shell.begin(QStringLiteral("network.connections"));
        QTRY_COMPARE(shell.fakeRadios.heldReads.size(), 1);
        shell.setLocked(true);
        shell.fakeRadios.releaseReads();
        QTRY_VERIFY(waiting->has_value());
        QCOMPARE((*waiting)->result.toArray().at(0).toObject(),
                 (QJsonObject{{QStringLiteral("type"), QStringLiteral("802-11-wireless")},
                              {QStringLiteral("active"), true}}));
        shell.setLocked(false);
        // The names were left out of that late reply too.
        QTRY_COMPARE(events->size(), 1);
        events->clear();

        shell.fakeRadios.setConnectivity(2, QStringLiteral("802-11-wireless"));
        QTRY_COMPARE(events->size(), 1);
        QCOMPARE(events->at(0),
                 (QJsonObject{{QStringLiteral("connectivity"), QStringLiteral("portal")},
                              {QStringLiteral("connected"), true},
                              {QStringLiteral("wifi"), QJsonValue()},
                              {QStringLiteral("wired"), false},
                              {QStringLiteral("wwan"), false}}));

        // While the session is locked, no answer has the name of a network.
        QVERIFY(!shell.call(QStringLiteral("network.connect"), {QStringLiteral("Home")}).isError());
        shell.setLocked(true);
        QJsonObject nameless = shell.call(QStringLiteral("network.status")).result.toObject();
        QCOMPARE(nameless.value(QStringLiteral("wifi")).toObject(), (QJsonObject{{QStringLiteral("strength"), 80}}));
        for (const char* function : {"accessPoints", "connections"}) {
            const QJsonArray entries =
                shell.call(QStringLiteral("network.") + QLatin1String(function)).result.toArray();
            QVERIFY(entries.size() >= 3);
            for (const QJsonValue& entry : entries) {
                QVERIFY(!entry.toObject().contains(QStringLiteral("ssid")));
                QVERIFY(!entry.toObject().contains(QStringLiteral("name")));
                QVERIFY(!entry.toObject().contains(QStringLiteral("id")));
            }
        }
        shell.fakeRadios.refused = {QStringLiteral("GetAll")};
        QCOMPARE(shell.call(QStringLiteral("network.connections")).errorCode, QStringLiteral("UNAVAILABLE"));
        shell.fakeRadios.refused.clear();
        shell.radioBus.unregisterService(RadioTestSupport::manager);
        QTRY_COMPARE(shell.call(QStringLiteral("network.connections")).errorCode, QStringLiteral("UNAVAILABLE"));
    }

    // The name of the network stays out of the event, and its strength alone brings none.
    void anotherConnectionBringsAnEvent()
    {
        using namespace RadioTestSupport;
        Shell shell;
        QVERIFY(shell.start());
        QVERIFY(!shell.call(QStringLiteral("network.connect"), {QStringLiteral("Home")}).isError());
        const auto events = shell.changesOf(QStringLiteral("network"));
        QVERIFY(events);
        const auto settle = [&events] {
            for (qsizetype before = -1; before != events->size();) {
                before = events->size();
                QTest::qWait(200);
            }
        };
        settle();
        events->clear();
        const auto wifi = [&events] {
            return events->value(events->size() - 1).value(QStringLiteral("wifi"));
        };
        const auto strength = [&shell] {
            return shell.call(QStringLiteral("network.status"))
                .result[QLatin1String("wifi")][QLatin1String("strength")];
        };
        const auto point = [](int number) {
            return networkPath + QStringLiteral("/AccessPoint/%1").arg(number);
        };

        shell.fakeRadios.setStrength(point(3), 71);
        QTRY_COMPARE(strength(), QJsonValue(71));
        // Another access point of the same network.
        shell.fakeRadios.setActivePoint(point(1));
        QTRY_COMPARE(strength(), QJsonValue(40));
        // And one that comes at that moment, so its name is not there yet.
        shell.fakeRadios.addPoint(point(7), {.ssid = QStringLiteral("Home"), .strength = 55, .isSecured = true});
        shell.fakeRadios.setActivePoint(point(7));
        QTRY_COMPARE(strength(), QJsonValue(55));
        settle();
        QCOMPARE(events->size(), 0);

        // The session unlocks before the name is there. The event after it is not the last one.
        shell.setLocked(true);
        QVERIFY(!shell.call(QStringLiteral("network.status")).isError());
        shell.fakeRadios.heldPath = point(8);
        shell.fakeRadios.holdsReads = true;
        shell.fakeRadios.addPoint(point(8), {.ssid = QStringLiteral("Home"), .strength = 65, .isSecured = true});
        shell.fakeRadios.setActivePoint(point(8));
        QTRY_VERIFY(!shell.fakeRadios.heldReads.isEmpty());
        shell.setLocked(false);
        QTRY_COMPARE(events->size(), 1);
        shell.fakeRadios.releaseReads();
        QTRY_COMPARE(wifi(), QJsonValue(QJsonObject{{QStringLiteral("strength"), 65}}));

        // NetworkManager lets the device go and takes it back.
        for (const bool isManaged : {false, true}) {
            shell.fakeRadios.changed(wifiPath, deviceInterface, {{QStringLiteral("Managed"), isManaged}});
            settle();
        }
        QTRY_VERIFY(wifi().isObject());
        events->clear();

        shell.fakeRadios.setActivePoint(point(2));
        QTRY_COMPARE(events->size(), 1);
        QCOMPARE(wifi(), QJsonValue(QJsonObject{{QStringLiteral("strength"), 60}}));

        // The cable, and then no Wi-Fi.
        shell.fakeRadios.changed(modemPath, deviceInterface,
                                 {{QStringLiteral("DeviceType"), 1u}, {QStringLiteral("State"), uint(Activated)}});
        QTRY_COMPARE(events->size(), 2);
        QCOMPARE(events->constLast().value(QStringLiteral("wired")), QJsonValue(true));
        shell.fakeRadios.changed(modemPath, deviceInterface, {{QStringLiteral("State"), uint(Disconnected)}});
        QTRY_COMPARE(events->size(), 3);
        QCOMPARE(events->constLast().value(QStringLiteral("wired")), QJsonValue(false));
        shell.fakeRadios.setWifiState(Disconnected);
        QTRY_COMPARE(events->size(), 4);
        QVERIFY(wifi().isNull());
        for (const QJsonObject& event : std::as_const(*events)) {
            QVERIFY(!QJsonDocument(event).toJson().contains("Cafe"));
        }
    }

    void theConnectedWifiDeviceCounts()
    {
        Shell shell;
        shell.fakeRadios.secondWifiState = RadioTestSupport::Disconnected;
        QVERIFY(shell.start());
        const auto wifi = [&shell] {
            return shell.call(QStringLiteral("network.status")).result.toObject().value(QStringLiteral("wifi"));
        };
        QVERIFY(wifi().isNull());
        // A search keeps its device, and the other one counts after it.
        shell.fakeRadios.silent = {QStringLiteral("RequestScan")};
        const auto search = shell.begin(QStringLiteral("network.scan"));
        // Each Wi-Fi device searches.
        QTRY_COMPARE(shell.fakeRadios.calls.size(), 2);
        shell.fakeRadios.joinSecondWifi(shell.fakeRadios.points.firstKey());
        QTRY_VERIFY(std::ranges::any_of(shell.airplane->network()->devices(), [](const auto* device) {
            return device->state() == PhosphorServiceNetwork::NetworkDevice::Activated;
        }));
        QVERIFY(wifi().isNull());
        shell.fakeRadios.finishSearch();
        QTRY_VERIFY(search->has_value());
        QVERIFY(!(*search)->isError());
        QTRY_VERIFY(wifi().isObject());
    }

    void joiningANetwork()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QString connect = QStringLiteral("network.connect");
        const QString disconnect = QStringLiteral("network.disconnect");
        const QString home = QStringLiteral("Home");
        const auto ssid = [](const IpcReply& reply) {
            return reply.result.toObject()
                .value(QStringLiteral("wifi"))
                .toObject()
                .value(QStringLiteral("ssid"))
                .toString();
        };
        QCOMPARE(shell.call(connect, {QString()}).errorCode, QStringLiteral("INVALID_ARG"));
        QCOMPARE(shell.call(connect, {QStringLiteral("Nowhere")}).errorCode, QStringLiteral("NO_NETWORK"));
        const IpcReply office = shell.call(connect, {QStringLiteral("Office")});
        QCOMPARE(office.errorCode, QStringLiteral("PASSWORD_REQUIRED"));
        QVERIFY(office.errorMessage.contains(QLatin1String("panels.show quick-settings network")));
        // An open network with the name of a saved one that has a password.
        QCOMPARE(shell.call(connect, {QStringLiteral("Twin")}).errorCode, QStringLiteral("NO_NETWORK"));
        shell.fakeRadios.calls.clear();
        QVERIFY(!shell.call(disconnect).isError());
        QCOMPARE(shell.fakeRadios.calls, QStringList{});

        QCOMPARE(ssid(shell.call(connect, {home})), home);
        QCOMPARE(ssid(shell.call(QStringLiteral("network.status"))), home);
        QCOMPARE(ssid(shell.call(connect, {home})), home);
        QCOMPARE(shell.fakeRadios.calls, QStringList{QStringLiteral("ActivateConnection")});
        QCOMPARE(ssid(shell.call(connect, {QStringLiteral("Cafe")})), QStringLiteral("Cafe"));
        QCOMPARE(shell.fakeRadios.calls.constLast(), QStringLiteral("AddAndActivateConnection"));
        QVERIFY(shell.call(disconnect).result.toObject().value(QStringLiteral("wifi")).isNull());

        const auto wifiDevice = [&shell] {
            const auto devices = shell.airplane->network()->devices();
            return *std::ranges::find_if(devices, [](const auto* device) {
                return device->dbusPath() == RadioTestSupport::wifiPath;
            });
        };
        const auto wifiReaches = [&](uint state, uint reason = 0) {
            shell.fakeRadios.setWifiState(state, reason);
            return waitFor([&] {
                return uint(wifiDevice()->state()) == state && uint(wifiDevice()->stateReason()) == reason;
            });
        };
        // A disconnect ends a connect that waits.
        shell.fakeRadios.isWifiSlow = true;
        const auto waiting = shell.begin(connect, {home});
        QTRY_COMPARE(shell.fakeRadios.calls.constLast(), QStringLiteral("ActivateConnection"));
        QCOMPARE(shell.call(connect, {home}).errorCode, QStringLiteral("BUSY"));
        QVERIFY(wifiReaches(RadioTestSupport::Prepare));
        QVERIFY(!shell.call(disconnect).isError());
        QTRY_VERIFY(waiting->has_value());
        QCOMPARE((*waiting)->errorCode, QStringLiteral("CANCELED"));

        // The session locks while the network connects.
        const qsizetype beforeLock = shell.fakeRadios.calls.size();
        const auto locked = shell.begin(connect, {home});
        QTRY_COMPARE(shell.fakeRadios.calls.size(), beforeLock + 1);
        shell.setLocked(true);
        shell.fakeRadios.isWifiSlow = false;
        shell.fakeRadios.joinWifi(home);
        QTRY_VERIFY(locked->has_value());
        QCOMPARE((*locked)->errorCode, QStringLiteral("SESSION_LOCKED"));
        QVERIFY((*locked)->result.isUndefined() || (*locked)->result.isNull());
        shell.setLocked(false);
        QVERIFY(!shell.call(disconnect).isError());
        shell.fakeRadios.isWifiSlow = true;

        // The device still joins another network when the command comes.
        for (const bool isDeactivating : {true, false}) {
            QVERIFY(wifiReaches(RadioTestSupport::Prepare));
            const qsizetype asked = shell.fakeRadios.calls.size();
            const auto second = shell.begin(connect, {home});
            QTRY_VERIFY(shell.fakeRadios.calls.size() > asked);
            shell.fakeRadios.setStrength(RadioTestSupport::networkPath + QStringLiteral("/AccessPoint/2"),
                                         isDeactivating ? 61 : 62);
            if (isDeactivating)
                shell.fakeRadios.setWifiState(110, 60);
            shell.fakeRadios.setWifiState(RadioTestSupport::Disconnected, 60);
            shell.fakeRadios.isWifiSlow = false;
            shell.fakeRadios.joinWifi(home);
            QTRY_VERIFY(second->has_value());
            QCOMPARE(ssid(**second), home);
            QVERIFY(!shell.call(disconnect).isError());
            shell.fakeRadios.isWifiSlow = true;
        }

        // NetworkManager answers the canceled request after the next one came.
        shell.fakeRadios.late = {QStringLiteral("ActivateConnection")};
        const auto canceled = shell.begin(connect, {home});
        QTRY_COMPARE(shell.fakeRadios.heldCalls.size(), 1);
        QVERIFY(!shell.call(disconnect).isError());
        QTRY_VERIFY(canceled->has_value());
        QCOMPARE((*canceled)->errorCode, QStringLiteral("CANCELED"));
        const auto next = shell.begin(connect, {home});
        QTRY_COMPARE(shell.fakeRadios.heldCalls.size(), 2);
        shell.fakeRadios.bus.send(shell.fakeRadios.heldCalls.at(0).createErrorReply(
            QStringLiteral("org.freedesktop.DBus.Error.AccessDenied"), QStringLiteral("Fixture refusal")));
        // The network from before fails before NetworkManager starts the new one.
        shell.fakeRadios.setWifiState(RadioTestSupport::Prepare);
        shell.fakeRadios.setWifiState(RadioTestSupport::Failed, 53);
        shell.fakeRadios.setWifiState(RadioTestSupport::Disconnected);
        QTest::qWait(100);
        QVERIFY(!next->has_value());
        shell.fakeRadios.bus.send(shell.fakeRadios.heldCalls.at(1).createReply(
            QVariant::fromValue(QDBusObjectPath(RadioTestSupport::activePath + QStringLiteral("0")))));
        shell.fakeRadios.late.clear();
        shell.fakeRadios.isWifiSlow = false;
        shell.fakeRadios.joinWifi(home);
        QTRY_VERIFY(next->has_value());
        QCOMPARE(ssid(**next), home);

        // The disconnect comes while the device changes to another network.
        QCOMPARE(ssid(shell.call(connect, {QStringLiteral("Cafe")})), QStringLiteral("Cafe"));
        shell.fakeRadios.isWifiSlow = true;
        const qsizetype beforeChange = shell.fakeRadios.calls.size();
        const auto change = shell.begin(connect, {home});
        QTRY_COMPARE(shell.fakeRadios.calls.size(), beforeChange + 1);
        QVERIFY(wifiReaches(110, 60));
        shell.fakeRadios.silent = {QStringLiteral("Disconnect")};
        const auto stop = shell.begin(disconnect);
        QTRY_COMPARE(shell.fakeRadios.calls.size(), beforeChange + 2);
        shell.fakeRadios.silent.clear();
        shell.fakeRadios.setWifiState(RadioTestSupport::Disconnected, 60);
        shell.fakeRadios.setWifiState(RadioTestSupport::Prepare);
        QTRY_VERIFY(stop->has_value());
        QVERIFY(!(*stop)->isError());
        QCOMPARE(shell.fakeRadios.calls.size(), beforeChange + 3);
        QCOMPARE(shell.fakeRadios.wifiState, uint(RadioTestSupport::Disconnected));
        QTRY_VERIFY(change->has_value());
        QCOMPARE((*change)->errorCode, QStringLiteral("CANCELED"));

        // No other network follows, and NetworkManager refuses the second request.
        QVERIFY(wifiReaches(110, 60));
        shell.fakeRadios.late = {QStringLiteral("Disconnect")};
        shell.fakeRadios.heldCalls.clear();
        const auto alone = shell.begin(disconnect);
        QTRY_COMPARE(shell.fakeRadios.heldCalls.size(), 1);
        QVERIFY(wifiReaches(RadioTestSupport::Disconnected, 60));
        const auto refuse = [&shell](qsizetype index) {
            shell.fakeRadios.bus.send(shell.fakeRadios.heldCalls.at(index).createErrorReply(
                QStringLiteral("org.freedesktop.DBus.Error.AccessDenied"), QStringLiteral("Fixture refusal")));
        };
        refuse(0);
        QTRY_VERIFY(alone->has_value());
        QVERIFY(!(*alone)->isError());
        // While the device is connected, the refusal is the answer.
        QVERIFY(wifiReaches(RadioTestSupport::Prepare));
        const auto denied = shell.begin(disconnect);
        QTRY_COMPARE(shell.fakeRadios.heldCalls.size(), 2);
        refuse(1);
        QTRY_VERIFY(denied->has_value());
        QCOMPARE((*denied)->errorCode, QStringLiteral("CALL_FAILED"));
        shell.fakeRadios.late.clear();
        QVERIFY(!shell.call(disconnect).isError());

        // The answers of two kinds of requests come in the other order.
        shell.fakeRadios.late = {QStringLiteral("ActivateConnection"), QStringLiteral("AddAndActivateConnection")};
        shell.fakeRadios.heldCalls.clear();
        const auto cafe = shell.begin(connect, {QStringLiteral("Cafe")});
        QTRY_COMPARE(shell.fakeRadios.heldCalls.size(), 1);
        QVERIFY(!shell.call(disconnect).isError());
        QTRY_VERIFY(cafe->has_value());
        const auto other = shell.begin(connect, {home});
        QTRY_COMPARE(shell.fakeRadios.heldCalls.size(), 2);
        refuse(1);
        QTRY_VERIFY(other->has_value());
        QCOMPARE((*other)->errorCode, QStringLiteral("CALL_FAILED"));
        refuse(0);
        shell.fakeRadios.late.clear();

        const auto failing = [&](uint state, uint reason) {
            const qsizetype before = shell.fakeRadios.calls.size();
            const auto reply = shell.begin(connect, {home});
            const bool asked = waitFor([&] {
                return shell.fakeRadios.calls.size() > before;
            });
            shell.fakeRadios.setWifiState(RadioTestSupport::Prepare);
            shell.fakeRadios.setWifiState(state, reason);
            const bool answered = waitFor([&] {
                return reply->has_value();
            });
            shell.fakeRadios.setWifiState(RadioTestSupport::Disconnected);
            return asked && answered ? (*reply)->errorCode : QString();
        };
        QCOMPARE(failing(RadioTestSupport::Failed, 7), QStringLiteral("PASSWORD_REQUIRED"));
        QCOMPARE(failing(RadioTestSupport::Failed, 53), QStringLiteral("CALL_FAILED"));
        QCOMPARE(failing(RadioTestSupport::Disconnected, 0), QStringLiteral("CALL_FAILED"));
        shell.fakeRadios.refused = {QStringLiteral("ActivateConnection")};
        QCOMPARE(shell.call(connect, {home}).errorCode, QStringLiteral("CALL_FAILED"));

        shell.fakeRadios.property(RadioTestSupport::networkPath, QStringLiteral("WirelessEnabled"), false);
        QTRY_VERIFY(!shell.airplane->wifiEnabled());
        for (const QString& function : {connect, disconnect, QStringLiteral("network.scan")}) {
            const QJsonArray arguments = function == connect ? QJsonArray{home} : QJsonArray{};
            QCOMPARE(shell.call(function, arguments).errorCode, QStringLiteral("UNAVAILABLE"));
        }
        shell.radioBus.unregisterService(RadioTestSupport::manager);
        QTRY_COMPARE(shell.call(QStringLiteral("network.connections")).errorCode, QStringLiteral("UNAVAILABLE"));
    }

    void theBluetoothDevices()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto events = shell.changesOf(QStringLiteral("bluetooth"));
        QVERIFY(events);
        const auto device = [](bool trusted, bool connected) {
            return QJsonObject{{QStringLiteral("address"), kHeadphones},
                               {QStringLiteral("name"), QStringLiteral("Headphones")},
                               {QStringLiteral("kind"), QStringLiteral("audio-headset")},
                               {QStringLiteral("paired"), true},
                               {QStringLiteral("trusted"), trusted},
                               {QStringLiteral("connected"), connected},
                               {QStringLiteral("battery"), 70}};
        };
        const QString devices = QStringLiteral("bluetooth.devices");
        const QString connect = QStringLiteral("bluetooth.connect");
        const QString disconnect = QStringLiteral("bluetooth.disconnect");
        const QString trust = QStringLiteral("bluetooth.setTrusted");
        const QString forget = QStringLiteral("bluetooth.forget");
        const QJsonArray known = shell.call(devices).result.toArray();
        QCOMPARE(known.at(0).toObject(), device(false, false));
        QVERIFY(known.at(1).toObject().value(QStringLiteral("battery")).isNull());
        QVERIFY(known.at(1).toObject().value(QStringLiteral("kind")).isNull());

        QCOMPARE(shell.call(connect, {QStringLiteral("00:00:00:00:00:00")}).errorCode, QStringLiteral("NO_DEVICE"));
        const IpcReply unpaired = shell.call(connect, {kNewKeyboard});
        QCOMPARE(unpaired.errorCode, QStringLiteral("NOT_PAIRED"));
        QVERIFY(unpaired.errorMessage.contains(QLatin1String("panels.show quick-settings bluetooth")));
        QCOMPARE(shell.fakeRadios.calls, QStringList{});
        QCOMPARE(shell.call(connect, {kHeadphones.toLower()}).result.toObject(), device(false, true));
        QTRY_COMPARE(events->size(), 1);
        QCOMPARE(events->at(0).value(QStringLiteral("connectedCount")), QJsonValue(1));
        QCOMPARE(shell.call(trust, {kHeadphones, true}).result.toObject(), device(true, true));
        QCOMPARE(shell.call(disconnect, {kHeadphones}).result.toObject(), device(true, false));
        // A device that is not connected needs no change.
        QCOMPARE(shell.call(disconnect, {kHeadphones}).result.toObject(), device(true, false));
        QCOMPARE(shell.fakeRadios.calls, (QStringList{QStringLiteral("Connect"), QStringLiteral("Disconnect")}));

        shell.fakeRadios.refused = {QStringLiteral("Connect"), QStringLiteral("RemoveDevice")};
        QCOMPARE(shell.call(connect, {kHeadphones}).errorCode, QStringLiteral("CALL_FAILED"));
        QCOMPARE(shell.call(forget, {kHeadphones, true}).errorCode, QStringLiteral("CALL_FAILED"));
        shell.fakeRadios.refused.clear();
        shell.fakeRadios.silent = {QStringLiteral("Connect")};
        const auto waiting = shell.begin(connect, {kHeadphones});
        QTRY_COMPARE(shell.fakeRadios.calls.constLast(), QStringLiteral("Connect"));
        QCOMPARE(shell.call(trust, {kHeadphones, false}).errorCode, QStringLiteral("BUSY"));

        QCOMPARE(shell.call(forget, {kNewKeyboard}).errorCode, QStringLiteral("NOT_CONFIRMED"));
        QCOMPARE(shell.call(devices).result.toArray().size(), 2);
        QCOMPARE(shell.call(forget, {kNewKeyboard, true}).result.toObject(),
                 (QJsonObject{{QStringLiteral("address"), kNewKeyboard}}));
        QCOMPARE(shell.call(devices).result.toArray().size(), 1);

        shell.setLocked(true);
        const QJsonObject nameless = shell.call(devices).result.toArray().at(0).toObject();
        QVERIFY(!nameless.contains(QStringLiteral("address")));
        QVERIFY(!nameless.contains(QStringLiteral("name")));
        QCOMPARE(nameless.value(QStringLiteral("paired")), QJsonValue(true));
        shell.setLocked(false);

        // BlueZ stops before it answers the removal. The pairing can still be there.
        shell.fakeRadios.silent = {QStringLiteral("RemoveDevice")};
        shell.fakeRadios.devices.insert(kNewKeyboardPath, shell.fakeRadios.devices.value(kHeadphonesPath));
        shell.fakeRadios.devices[kNewKeyboardPath].insert(QStringLiteral("Address"), kNewKeyboard);
        shell.fakeRadios.addObject(kNewKeyboardPath, RadioTestSupport::bluetoothInterface,
                                   shell.fakeRadios.devices.value(kNewKeyboardPath));
        QTRY_COMPARE(shell.call(devices).result.toArray().size(), 2);
        const qsizetype beforeRemoval = shell.fakeRadios.calls.size();
        const auto removal = shell.begin(forget, {kNewKeyboard, true});
        QTRY_COMPARE(shell.fakeRadios.calls.size(), beforeRemoval + 1);
        QCOMPARE(shell.fakeRadios.calls.constLast(), QStringLiteral("RemoveDevice"));
        shell.radioBus.unregisterService(RadioTestSupport::bluez);
        QTRY_VERIFY(removal->has_value());
        QCOMPARE((*removal)->errorCode, QStringLiteral("CALL_FAILED"));
        // The device goes away while the connect waits.
        QTRY_VERIFY(waiting->has_value());
        QCOMPARE((*waiting)->errorCode, QStringLiteral("NO_DEVICE"));
    }

    void aSearchForBluetoothDevicesEnds()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QString scan = QStringLiteral("bluetooth.scan");
        QCOMPARE(shell.call(scan, {0}).errorCode, QStringLiteral("INVALID_ARG"));
        QCOMPARE(shell.call(scan, {61}).errorCode, QStringLiteral("INVALID_ARG"));
        shell.fakeRadios.refused = {QStringLiteral("StartDiscovery")};
        QCOMPARE(shell.call(scan, {60}).errorCode, QStringLiteral("CALL_FAILED"));
        shell.fakeRadios.refused.clear();

        const auto reply = shell.begin(scan, {3});
        // Only the adapter that is on searches.
        QTRY_COMPARE(shell.fakeRadios.searches.size(), 1);
        QVERIFY(!reply->has_value());
        QCOMPARE(shell.call(scan, {1}).errorCode, QStringLiteral("BUSY"));
        const QString owner = shell.fakeRadios.searches.constFirst();
        QVERIFY(owner != QDBusConnection::systemBus().baseService());
        QVERIFY(shell.radioBus.interface()->isServiceRegistered(owner));
        QTRY_VERIFY_WITH_TIMEOUT(reply->has_value(), 10000);
        QCOMPARE((*reply)->result.toArray().size(), 2);
        // The end of its connection ends the search.
        QTRY_VERIFY(!shell.radioBus.interface()->isServiceRegistered(owner));

        shell.fakeRadios.property(RadioTestSupport::firstAdapter, QStringLiteral("Powered"), false);
        QTRY_VERIFY(!shell.airplane->bluetoothEnabled());
        QCOMPARE(shell.call(scan, {1}).errorCode, QStringLiteral("UNAVAILABLE"));
        QCOMPARE(shell.call(QStringLiteral("bluetooth.connect"), {kHeadphones}).errorCode,
                 QStringLiteral("UNAVAILABLE"));
    }

    void theColorModeChangesOver()
    {
        Shell shell;
        QVERIFY(shell.start());
        QVERIFY(!shell.call(QStringLiteral("appearance.setColorMode"), {QStringLiteral("dark")}).isError());
        const QString toggle = QStringLiteral("appearance.toggleColorMode");
        QCOMPARE(shell.call(toggle).result.toObject().value(QStringLiteral("mode")).toString(),
                 QStringLiteral("light"));
        QCOMPARE(setting("colorMode").toString(), QStringLiteral("light"));
        QCOMPARE(shell.call(toggle).result.toObject().value(QStringLiteral("mode")).toString(), QStringLiteral("dark"));
        // From system, the opposite of the mode that shows.
        QVERIFY(AppearanceStore::create(nullptr, nullptr)->setColorMode(QStringLiteral("system"), false));
        const bool isDark = shell.colorMode.effectiveDark();
        QCOMPARE(shell.call(toggle).result.toObject().value(QStringLiteral("mode")).toString(),
                 isDark ? QStringLiteral("light") : QStringLiteral("dark"));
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

    void theSettingsAreTheOnesThatAreSaved()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto ask = [&shell] {
            return shell.call(QStringLiteral("appearance.settings")).result.toObject();
        };
        QCOMPARE(ask().keys(), AppearanceControlTarget::readableKeys());
        // What the shell computes is not there.
        for (const char* key : {"wallpaperColors", "wallpaperPalette", "wallpaperTraits", "paletteScreen",
                                "paletteBeforeWallpaper", "libraryPaletteFormat", "followSystemColorScheme"}) {
            QVERIFY2(!ask().contains(QLatin1StringView(key)), key);
        }
        QList<QStringList> events;
        connect(&shell.client, &PhosphorIpc::IpcClient::eventReceived, &shell.client,
                [&events](qint64, const QString&, const QString& name, const QJsonArray& arguments) {
                    QCOMPARE(name, QStringLiteral("settingsChanged"));
                    events.append(arguments.at(0).toVariant().toStringList());
                });
        std::optional<IpcReply> subscribed;
        shell.client.subscribe(QStringLiteral("appearance"), QStringLiteral("settingsChanged"),
                               [&subscribed](const IpcReply& r) {
                                   subscribed = r;
                               });
        QTRY_VERIFY(subscribed.has_value());
        QVERIFY2(!subscribed->isError(), qPrintable(subscribed->errorMessage));

        auto* store = AppearanceStore::create(nullptr, nullptr);
        QVERIFY(store->setValue(QStringLiteral("followSystemColorScheme"), true));
        QTRY_COMPARE(events, QList<QStringList>{{QStringLiteral("colorMode")}});
        QCOMPARE(ask().value(QStringLiteral("colorMode")).toString(), QStringLiteral("system"));
        QCOMPARE(shell.call(QStringLiteral("appearance.setting"), {QStringLiteral("colorMode")}).result.toString(),
                 QStringLiteral("system"));

        // A draft is no setting. The changes that come together are one event.
        events.clear();
        QVERIFY(store->beginPreview());
        QVERIFY(store->setValue(QStringLiteral("edge"), QStringLiteral("bottom")));
        QVERIFY(store->setValue(QStringLiteral("radius"), 12));
        QCOMPARE(ask().value(QStringLiteral("edge")).toString(), QStringLiteral("top"));
        QTest::qWait(50);
        QVERIFY(events.isEmpty());
        QVERIFY(store->applyPreview());
        QTRY_COMPARE(events, (QList<QStringList>{{QStringLiteral("edge"), QStringLiteral("radius")}}));
        QCOMPARE(ask().value(QStringLiteral("edge")).toString(), QStringLiteral("bottom"));
        QCOMPARE(shell.call(QStringLiteral("appearance.setting"), {QStringLiteral("radius")}).result.toInt(), 12);
    }

    void aMonitorHasItsOwnWallpaper()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QString first = QGuiApplication::screens().constFirst()->name();
        const QString last = QGuiApplication::screens().constLast()->name();
        const QString blue = m_images.filePath(QStringLiteral("small blue.png"));
        QImage image(64, 64, QImage::Format_RGB32);
        image.fill(QColor(0x30, 0x40, 0xc0));
        QVERIFY(image.save(blue));
        const auto outputsOf = [&shell](const QString& path) {
            const QJsonArray wallpapers = shell.call(QStringLiteral("appearance.wallpapers")).result.toArray();
            for (const auto& wallpaper : wallpapers) {
                if (wallpaper[QStringLiteral("path")].toString() == path) {
                    return wallpaper[QStringLiteral("outputs")].toVariant().toStringList();
                }
            }
            return QStringList{QStringLiteral("not in the list")};
        };
        QVERIFY(!shell.call(QStringLiteral("appearance.setWallpaper"), {m_image}).isError());
        QVERIFY(outputsOf(m_image).contains(first) && outputsOf(m_image).contains(last));
        const IpcReply own =
            shell.call(QStringLiteral("appearance.setWallpaper"), {blue, last, QStringLiteral("center")});
        QVERIFY2(!own.isError(), qPrintable(own.errorMessage));
        QCOMPARE(outputsOf(blue), QStringList{last});
        QVERIFY(outputsOf(m_image).contains(first) && !outputsOf(m_image).contains(last));
        QCOMPARE(setting("wallpapers").toMap().value(last).toMap().value(QStringLiteral("fit")).toString(),
                 QStringLiteral("center"));

        QCOMPARE(shell.call(QStringLiteral("appearance.setWallpaper"), {blue, QStringLiteral("none")}).errorCode,
                 QStringLiteral("NO_OUTPUT"));
        QCOMPARE(shell.call(QStringLiteral("appearance.clearWallpaper"), {QStringLiteral("none")}).errorCode,
                 QStringLiteral("NO_OUTPUT"));
        QVERIFY(!shell.call(QStringLiteral("appearance.clearWallpaper"), {last}).isError());
        QVERIFY(!setting("wallpapers").toMap().contains(last));
        QVERIFY(outputsOf(m_image).contains(first) && !outputsOf(m_image).contains(last));

        // Only the last of two choices counts, and the first one says so.
        const auto replaced = shell.begin(QStringLiteral("appearance.setWallpaper"), {m_image});
        const IpcReply done = shell.call(QStringLiteral("appearance.setWallpaper"), {blue});
        QVERIFY(!done.isError());
        QVERIFY(replaced->has_value());
        QCOMPARE((*replaced)->errorCode, QStringLiteral("CANCELED"));
        QVERIFY(!shell.call(QStringLiteral("appearance.clearWallpaper")).isError());
        QVERIFY(setting("wallpapers").toMap().isEmpty());
    }

    void aPresetIsSavedExportedImportedAndRemoved()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto call = [&shell](const char* function, const QJsonArray& arguments = {}) {
            return shell.call(QStringLiteral("appearance.") + QLatin1StringView(function), arguments);
        };
        const QString name = QStringLiteral("Evening");
        const QString file = m_images.filePath(QStringLiteral("evening.json"));
        QVERIFY(!call("set", {QStringLiteral("radius"), 12}).isError());
        const IpcReply saved = call("savePreset", {name});
        QVERIFY2(!saved.isError(), qPrintable(saved.errorMessage));
        const QString id = saved.result[QStringLiteral("id")].toString();
        QCOMPARE(call("presets").result.toArray().last().toObject(),
                 (QJsonObject{{QStringLiteral("id"), id},
                              {QStringLiteral("name"), name},
                              {QStringLiteral("included"), false}}));
        QCOMPARE(call("presets").result.toArray().first().toObject().value(QStringLiteral("included")).toBool(), true);
        QVERIFY(!call("exportPreset", {id, file}).isError());

        // A name and a file that exist stay without `replace`.
        QVERIFY(!call("set", {QStringLiteral("radius"), 16}).isError());
        QCOMPARE(call("savePreset", {name}).errorCode, QStringLiteral("ALREADY_EXISTS"));
        QCOMPARE(call("exportPreset", {id, file}).errorCode, QStringLiteral("ALREADY_EXISTS"));
        QCOMPARE(call("importPreset", {file}).errorCode, QStringLiteral("ALREADY_EXISTS"));
        QVERIFY(!call("applyPreset", {id}).isError());
        QCOMPARE(setting("radius").toInt(), 12);
        QVERIFY(!call("set", {QStringLiteral("radius"), 16}).isError());
        QCOMPARE(call("savePreset", {name, true}).result[QStringLiteral("id")].toString(), id);
        QCOMPARE(call("importPreset", {file, true}).result[QStringLiteral("id")].toString(), id);
        // An import changes no setting.
        QCOMPARE(setting("radius").toInt(), 16);
        QVERIFY(!call("applyPreset", {id}).isError());
        QCOMPARE(setting("radius").toInt(), 12);

        QCOMPARE(call("removePreset", {QStringLiteral("ember")}).errorCode, QStringLiteral("NOT_SUPPORTED"));
        QVERIFY(!call("removePreset", {id}).isError());
        for (const char* function : {"removePreset", "applyPreset"}) {
            QCOMPARE(call(function, {id}).errorCode, QStringLiteral("NO_PRESET"));
        }
        QCOMPARE(call("exportPreset", {id, file, true}).errorCode, QStringLiteral("NO_PRESET"));

        // A preset with a wallpaper that is gone changes nothing.
        const QString gone = m_images.filePath(QStringLiteral("gone.png"));
        QVERIFY(QFile::copy(m_image, gone));
        QVERIFY(!call("setWallpaper", {gone}).isError());
        const QString withImage = call("savePreset", {name}).result[QStringLiteral("id")].toString();
        QVERIFY(!call("clearWallpaper").isError());
        QVERIFY(QFile::remove(gone));
        const QByteArray before = settingsFile();
        QCOMPARE(call("applyPreset", {withImage}).errorCode, QStringLiteral("UNAVAILABLE"));
        QCOMPARE(settingsFile(), before);
    }

    // The list does not leave out the presets of the user without a word.
    void aFileOfPresetsThatCannotBeReadIsAnError()
    {
        const QString path = PhosphorPaths::appDataDir() + QStringLiteral("/appearance/presets.json");
        QFile file(path);
        QByteArray good;
        QString id;
        {
            Shell before;
            QVERIFY(before.start());
            QVERIFY(AppearanceStore::create(nullptr, nullptr)->setValue(QStringLiteral("radius"), 16));
            const IpcReply saved = before.call(QStringLiteral("appearance.savePreset"), {QStringLiteral("Mine")});
            QVERIFY2(!saved.isError(), qPrintable(saved.errorMessage));
            id = saved.result[QStringLiteral("id")].toString();
            QVERIFY(file.open(QIODevice::ReadOnly));
            good = file.readAll();
            file.close();
        }
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write("{") == 1);
        file.close();
        // The next one starts with this file.
        std::unique_ptr<PhosphorShellPicker::AppearanceLibrary>(library()).reset();
        Shell shell;
        QVERIFY(shell.start());
        const auto call = [&shell](const char* function, const QJsonArray& arguments = {}) {
            return shell.call(QStringLiteral("appearance.") + QLatin1StringView(function), arguments);
        };
        for (const IpcReply& reply : {call("presets"), call("applyPreset", {id})}) {
            QCOMPARE(reply.errorCode, QStringLiteral("UNAVAILABLE"));
            QVERIFY2(reply.errorMessage.contains(QLatin1String("presets.json")), qPrintable(reply.errorMessage));
        }
        QCOMPARE(call("savePreset", {QStringLiteral("Evening")}).errorCode, QStringLiteral("WRITE_FAILED"));
        // A preset of the shell needs no file.
        QVERIFY(!call("applyPreset", {QStringLiteral("paper")}).isError());
        const qsizetype included = library()->presets().size();

        // The user corrects the file.
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(good) == good.size());
        file.close();
        const QJsonArray presets = call("presets").result.toArray();
        QCOMPARE(presets.size(), included + 1);
        QCOMPARE(presets.last()[QStringLiteral("id")].toString(), id);
        QVERIFY(!call("applyPreset", {id}).isError());
        QCOMPARE(setting("radius").toInt(), 16);
    }

    void theBarGoesBackToItsFirstPlaces()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QVariant first = AppearanceStore::defaults().value(QStringLiteral("barLayout"));
        QVERIFY(
            !shell.call(QStringLiteral("appearance.moveWidget"), {QStringLiteral("clock"), QStringLiteral("left"), 0})
                 .isError());
        QVERIFY(setting("barLayout") != first);
        QVERIFY(!shell.call(QStringLiteral("appearance.resetBarLayout")).isError());
        QCOMPARE(setting("barLayout"), first);
    }

    // The shell takes an edit of the file at once, and tells each save with a mistake one time.
    void aMistakeInTheFileIsANotification()
    {
        Shell shell;
        QVERIFY(shell.start());
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("appearance.json"));
        const auto save = [&path](const QByteArray& bytes) {
            QSaveFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
        };
        const auto bodies = [&shell] {
            QStringList texts;
            const QJsonArray entries = shell.call(QStringLiteral("notifications.list")).result.toArray();
            for (const auto& entry : entries) {
                if (entry[QStringLiteral("summary")].toString() == QLatin1String("Mistake in a settings file")) {
                    texts.append(entry[QStringLiteral("body")].toString());
                }
            }
            return texts;
        };
        AppearanceStore store(path);
        QVERIFY(store.setValue(QStringLiteral("radius"), 12));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray good = file.readAll();
        const QByteArray other = QByteArray(good).replace("\"radius\": 12", "\"radius\": 16");
        const QByteArray wrong = QByteArray(good).replace("\"radius\": 12", "\"radius\": 1000");
        QVERIFY(other != good && wrong != good);
        const auto radius = [&store] {
            return store.values().value(QStringLiteral("radius")).toInt();
        };

        // It has no scene, so no reload waits.
        PhosphorShell::ShellEngine engine{PhosphorShell::ShellEngine::Deps{}};
        followSettingsFile(store, shell.shellScene, engine, shell.notifications);
        QVERIFY(save(other));
        QTRY_COMPARE(radius(), 16);
        QCOMPARE(bodies(), QStringList{});
        QVERIFY(save(wrong));
        QTRY_COMPARE(bodies().size(), 1);
        QVERIFY2(bodies().constFirst().startsWith(QLatin1String("appearance.json: "))
                     && bodies().constFirst().endsWith(QLatin1String(". Keeping the current value.")),
                 qPrintable(bodies().constFirst()));
        QCOMPARE(radius(), 16);
        QVERIFY(save("{"));
        QTRY_COMPARE(bodies().size(), 2);
        // The newest one is first.
        QVERIFY2(bodies().constFirst().endsWith(QLatin1String(" Keeping the current settings.")),
                 qPrintable(bodies().constFirst()));
        QVERIFY(save(good));
        QTRY_COMPARE(radius(), 12);

        // In a locked session, neither the change nor the message comes, also while the scene still uses its lock.
        // A mistake that is gone before the end of the lock gives no message.
        shell.shellScene.setLockInUse(shell.scene.get(), true);
        shell.setLocked(true);
        // The message about a file that cannot be read waits 1 second for a better one.
        constexpr int longerThanTheWait = 2000;
        QVERIFY(save("{"));
        QTest::qWait(longerThanTheWait);
        QCOMPARE(shell.notifications.rowCount(), 2);
        QVERIFY(save(other));
        QTest::qWait(500);
        QCOMPARE(radius(), 12);
        shell.setLocked(false);
        QTest::qWait(200);
        QCOMPARE(radius(), 12);
        shell.shellScene.setLockInUse(shell.scene.get(), false);
        QTRY_COMPARE(radius(), 16);
        QCOMPARE(bodies().size(), 2);
        shell.setLocked(true);
        QVERIFY(save(wrong));
        QTest::qWait(longerThanTheWait);
        QCOMPARE(shell.notifications.rowCount(), 2);
        shell.setLocked(false);
        QTRY_COMPARE(bodies().size(), 3);
        QTest::qWait(longerThanTheWait);
        QCOMPARE(bodies().size(), 3);
        QCOMPARE(radius(), 16);

        // The store writes in the locked session, and the file also has a change that loads the scene again. The
        // message waits for that reload.
        shell.setLocked(true);
        QVERIFY(save(QByteArray(wrong).replace("\"radius\": 1000", "\"edge\": \"bottom\", \"radius\": 1000")));
        QTest::qWait(longerThanTheWait);
        QVERIFY(store.setValue(QStringLiteral("colorMode"), QStringLiteral("light")));
        connect(&store, &AppearanceStore::geometryChanged, &engine, &PhosphorShell::ShellEngine::requestReload);
        shell.setLocked(false);
        QCOMPARE(store.values().value(QStringLiteral("edge")).toString(), QStringLiteral("bottom"));
        QCoreApplication::processEvents();
        QVERIFY(engine.isReloadPending());
        QCOMPARE(shell.notifications.rowCount(), 3);
    }

    void configChangesOneSetting()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto get = [&shell](const QString& path) {
            return shell.call(QStringLiteral("config.get"), {path}).result.toObject();
        };
        const auto answer = [](const QJsonValue& value, const QJsonValue& first, bool saved, const QString& owner) {
            return QJsonObject{{QStringLiteral("value"), value},
                               {QStringLiteral("default"), first},
                               {QStringLiteral("saved"), saved},
                               {QStringLiteral("owner"), owner}};
        };
        const QString lambent = QStringLiteral("lambent");
        QJsonArray sent;
        connect(&shell.client, &PhosphorIpc::IpcClient::eventReceived, &shell.client,
                [&sent](qint64, const QString& target, const QString&, const QJsonArray& arguments) {
                    QCOMPARE(target, QStringLiteral("config"));
                    // One argument, which is the list.
                    QCOMPARE(arguments.size(), 1);
                    sent.append(arguments.at(0));
                });
        std::optional<IpcReply> subscribed;
        shell.client.subscribe(QStringLiteral("config"), QStringLiteral("changed"),
                               [&subscribed](const IpcReply& reply) {
                                   subscribed = reply;
                               });
        QTRY_VERIFY(subscribed.has_value());
        QVERIFY(!subscribed->isError());

        // Each path of the list is a path of get.
        const QJsonObject list = shell.call(QStringLiteral("config.list")).result.toObject();
        QCOMPARE(list.keys(),
                 (QStringList{QStringLiteral("bell"), QStringLiteral("desktop"), QStringLiteral("idle"),
                              QStringLiteral("power")}));
        int settings = 0;
        for (auto section = list.begin(); section != list.end(); ++section) {
            const QJsonObject values = section.value().toObject();
            for (auto entry = values.begin(); entry != values.end(); ++entry) {
                ++settings;
                QCOMPARE(get(section.key() + u'.' + entry.key()), answer(entry.value(), entry.value(), false, lambent));
            }
        }
        QCOMPARE(settings, 29);

        // The setter of the menu and the command take the same way.
        QVERIFY(!shell.call(QStringLiteral("config.set"), {QStringLiteral("desktop.iconSize"), QStringLiteral("large")})
                     .isError());
        QCOMPARE(shell.desktop.iconSize(), DesktopSettings::IconSize::Large);
        shell.desktop.setIconSize(DesktopSettings::IconSize::Medium);
        QTRY_COMPARE(sent.size(), 2);
        sent = {};

        const QString interval = QStringLiteral("bell.minIntervalMs");
        QVERIFY(!shell.call(QStringLiteral("config.set"), {interval, 200}).isError());
        QCOMPARE(shell.bell.minIntervalMs(), 200);
        QCOMPARE(get(interval), answer(200, SystemBellController::DefaultMinIntervalMs, true, lambent));
        QTRY_COMPARE(sent, QJsonArray{QJsonValue(QJsonArray{interval})});
        QCOMPARE(
            shell.call(QStringLiteral("config.list")).result[QLatin1String("bell")][QLatin1String("minIntervalMs")],
            QJsonValue(200));

        // A wrong value and a path that is not known change nothing.
        const IpcReply wrong = shell.call(QStringLiteral("config.set"), {interval, -1});
        QCOMPARE(wrong.errorCode, QStringLiteral("INVALID_ARG"));
        QCOMPARE(wrong.errorMessage, QStringLiteral("minIntervalMs must be a whole number from 0 to 60000."));
        for (const char* function : {"config.get", "config.set", "config.unset"}) {
            const QString name = QString::fromLatin1(function);
            for (const QString& path : {QStringLiteral("bell"), QStringLiteral("idle.lockTimeoutSec"), QString()}) {
                const QJsonArray arguments =
                    name == QLatin1String("config.set") ? QJsonArray{path, 1} : QJsonArray{path};
                QCOMPARE(shell.call(name, arguments).errorCode, QStringLiteral("INVALID_ARG"));
            }
        }
        QCOMPARE(shell.bell.minIntervalMs(), 200);
        QVERIFY(!shell.call(QStringLiteral("config.unset"), {interval}).isError());
        QCOMPARE(shell.bell.minIntervalMs(), SystemBellController::DefaultMinIntervalMs);
        QTRY_COMPARE(sent.size(), 2);

        // Two settings that change together are one event.
        QVERIFY(
            !shell.call(QStringLiteral("config.set"), {QStringLiteral("power.lowBatteryThresholdPct"), 4}).isError());
        QCOMPARE(shell.power.criticalBatteryThresholdPct(), 3);
        QTRY_COMPARE(sent.size(), 3);
        QCOMPARE(sent.at(2),
                 QJsonValue(QJsonArray{QStringLiteral("power.lowBatteryThresholdPct"),
                                       QStringLiteral("power.criticalBatteryThresholdPct")}));
    }

    // While Phosphor runs the idle times, those of the shell have no effect, also those of the user.
    void configNamesTheOwnerOfTheIdleTimes()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QString lock = QStringLiteral("idle.battery.lockTimeoutSec");
        const auto owner = [&shell](const QString& path) {
            return shell.call(QStringLiteral("config.get"), {path}).result[QLatin1String("owner")].toString();
        };
        shell.idle.setCompositorOwnsIdle(true);
        QCOMPARE(owner(lock), QStringLiteral("phosphor"));
        QCOMPARE(owner(QStringLiteral("bell.enabled")), QStringLiteral("lambent"));
        for (const auto& [name, text] :
             {std::pair{"battery.lockTimeoutSec", "session.idleLockTimeoutSec"},
              std::pair{"ac.dpmsTimeoutSec", "session.idleDpmsTimeoutSec"}, std::pair{"ac.dimTimeoutSec", "no setting"},
              std::pair{"battery.suspendTimeoutSec", "no setting"}}) {
            const IpcReply reply =
                shell.call(QStringLiteral("config.set"), {QString(QStringLiteral("idle.") + QLatin1String(name)), 90});
            QCOMPARE(reply.errorCode, QStringLiteral("NOT_SUPPORTED"));
            QVERIFY2(reply.errorMessage.contains(QLatin1String(text)), qPrintable(reply.errorMessage));
        }
        QVERIFY(!shell.call(QStringLiteral("config.set"), {QStringLiteral("bell.enabled"), false}).isError());

        shell.idle.setCompositorOwnsIdle(false);
        QCOMPARE(owner(lock), QStringLiteral("lambent"));
        QVERIFY(!shell.call(QStringLiteral("config.set"), {lock, 90}).isError());
        // A wrong edit keeps the time of the user, and the command corrects it.
        QFile file(shell.idle.config().path());
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(R"({"battery": {"lockTimeoutSec": "90s"}})") > 0);
        file.close();
        shell.idle.config().load();
        QCOMPARE(owner(lock), QStringLiteral("lambent"));
        QVERIFY(!shell.idle.stages().isEmpty());
        QVERIFY(!shell.call(QStringLiteral("config.set"), {lock, 90}).isError());
        shell.idle.setCompositorOwnsIdle(true);
        QCOMPARE(owner(lock), QStringLiteral("phosphor"));
        QVERIFY(!shell.call(QStringLiteral("config.unset"), {lock}).isError());
    }

    void configTellsTheMistakesInTheFiles()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto ask = [&shell](const QString& function, const QJsonArray& arguments = {}) {
            return shell.call(QStringLiteral("config.") + function, arguments).result.toArray();
        };
        const QString validate = QStringLiteral("validate");
        const QString diagnostics = QStringLiteral("diagnostics");
        const auto events = shell.changesOf(QStringLiteral("config"), QStringLiteral("diagnosticsChanged"));
        QVERIFY(events);
        const auto count = [](int number) {
            return QJsonObject{{QStringLiteral("count"), number}};
        };
        QCOMPARE(ask(validate), QJsonArray{});
        QCOMPARE(ask(diagnostics), QJsonArray{});
        const auto write = [](const QString& path, const QByteArray& text) {
            QSaveFile file(path);
            return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly)
                && file.write(text) == text.size() && file.commit();
        };
        const QString bell = shell.bell.config().path();
        QVERIFY(write(bell, R"({"enabled": 1})"));
        QVERIFY(write(shell.power.config().path(), "{\n\"criticalGraceSec\" 5}"));
        const QJsonObject wrong{{QStringLiteral("section"), QStringLiteral("bell")},
                                {QStringLiteral("file"), bell},
                                {QStringLiteral("line"), 0},
                                {QStringLiteral("reason"), QStringLiteral("enabled must be true or false")}};
        QCOMPARE(ask(validate, {QStringLiteral("bell")}), QJsonArray{wrong});
        QCOMPARE(ask(validate, {QStringLiteral("idle")}), QJsonArray{});
        QCOMPARE(ask(validate).size(), 2);
        QCOMPARE(ask(validate).at(0)[QLatin1String("line")], QJsonValue(2));
        QCOMPARE(shell.call(QStringLiteral("config.validate"), {QStringLiteral("no")}).errorCode,
                 QStringLiteral("INVALID_ARG"));
        // The shell did not read these files yet.
        QCOMPARE(ask(diagnostics), QJsonArray{});
        QCOMPARE(events->size(), 0);
        shell.bell.config().followFile();
        QTRY_COMPARE(ask(diagnostics), QJsonArray{wrong});
        QTRY_COMPARE(*events, QList<QJsonObject>{count(1)});
        const IpcReply refused =
            shell.call(QStringLiteral("config.set"), {QStringLiteral("power.criticalGraceSec"), 5});
        QCOMPARE(refused.errorCode, QStringLiteral("WRITE_FAILED"));
        QVERIFY2(refused.errorMessage.startsWith(QLatin1String("power-policy.json, line 2: ")),
                 qPrintable(refused.errorMessage));

        // The rules of the apps have a file too.
        QVERIFY(write(shell.rules.stateFilePath(), "{"));
        shell.rules.followFile();
        QTRY_COMPARE(ask(diagnostics).size(), 2);
        QCOMPARE(ask(diagnostics).at(1)[QLatin1String("section")].toString(), QStringLiteral("notifications"));
        QTRY_COMPARE(events->constLast(), count(2));

        // No text of a mistake has the location.
        QVERIFY(write(shell.nightLightFile(), R"({"latitude": 91.25, "longitude": 13.4})"));
        shell.quickSettings->nightLightConfig().load();
        QVERIFY(write(shell.templates.manifestPath(), "{"));
        shell.templates.followFile();
        QTRY_COMPARE(ask(diagnostics).size(), 4);
        const QJsonArray all = ask(diagnostics);
        QCOMPARE(all.at(1)[QLatin1String("section")].toString(), QStringLiteral("nightlight"));
        QCOMPARE(all.at(1)[QLatin1String("reason")].toString(),
                 QStringLiteral("latitude must be a number from -90 to 90"));
        QCOMPARE(shell.call(QStringLiteral("config.get"), {QStringLiteral("nightlight.latitude")}).errorCode,
                 QStringLiteral("INVALID_ARG"));
        const QJsonDocument listed(shell.call(QStringLiteral("config.list")).result.toObject());
        QVERIFY(!listed.isEmpty());
        QVERIFY(!listed.toJson().contains("latitude"));
        QCOMPARE(all.at(3)[QLatin1String("section")].toString(), QStringLiteral("templates"));
        // The night light only read its file, so its mistake has no message.
        QTRY_COMPARE(events->constLast(), count(4));
        // A correction is a change too, also when no setting has another value.
        QVERIFY(QFile::remove(shell.templates.manifestPath()));
        QTRY_COMPARE(events->constLast(), count(3));
        QVERIFY(write(bell, "{}"));
        QTRY_COMPARE(events->constLast(), count(2));
        // A command removes a wrong entry of a setting that never had a value, so no setting changes.
        QVERIFY(write(shell.idle.config().path(), R"({"battery": {"lockTimeoutSec": "90s"}})"));
        shell.idle.config().load();
        QTRY_COMPARE(events->constLast(), count(3));
        QVERIFY(!shell.call(QStringLiteral("config.unset"), {QStringLiteral("idle.battery.lockTimeoutSec")}).isError());
        QTRY_COMPARE(events->constLast(), count(2));
    }

    // Each file with settings has the message, and the change of one file does not touch the others.
    void eachSettingsFileIsFollowed()
    {
        Shell shell;
        QVERIFY(shell.start());
        PhosphorShell::ShellEngine engine{PhosphorShell::ShellEngine::Deps{}};
        const auto follow = [&](auto& settings) {
            followSettingsFile(settings, shell.shellScene, engine, shell.notifications);
        };
        follow(shell.idle.config());
        follow(shell.power.config());
        follow(shell.bell.config());
        follow(shell.rules);
        follow(shell.quickSettings->nightLightConfig());
        follow(shell.templates);
        const auto write = [](const QString& path, const QByteArray& text) {
            QSaveFile file(path);
            return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly)
                && file.write(text) == text.size() && file.commit();
        };
        QVERIFY(write(shell.idle.config().path(), R"({"ac": {"lockTimeoutSec": 77}})"));
        QTRY_COMPARE(shell.idle.lockTimeoutSec(), 77);
        QVERIFY(write(shell.power.config().path(), R"({"criticalGraceSec": 7})"));
        QTRY_COMPARE(shell.power.criticalGraceSec(), 7);
        QVERIFY(write(shell.bell.config().path(), R"({"audible": false})"));
        QTRY_VERIFY(!shell.bell.audible());
        QVERIFY(write(shell.nightLightFile(), R"({"temperature": 3100})"));
        QTRY_COMPARE(shell.quickSettings->nightLightTemperature(), 3100);
        QCOMPARE(shell.notifications.rowCount(), 0);

        // The session is locked: nothing changes, and the messages come after it.
        shell.setLocked(true);
        const QStringList paths{shell.idle.config().path(), shell.power.config().path(),
                                shell.bell.config().path(), shell.rules.stateFilePath(),
                                shell.nightLightFile(),     shell.templates.manifestPath()};
        for (const QString& path : paths) {
            QVERIFY(write(path, "{"));
        }
        QTest::qWait(2000);
        QCOMPARE(shell.notifications.rowCount(), 0);
        shell.setLocked(false);
        QTRY_COMPARE(shell.notifications.rowCount(), paths.size());
        QCOMPARE(shell.idle.lockTimeoutSec(), 77);
        QCOMPARE(shell.power.criticalGraceSec(), 7);
        QVERIFY(!shell.bell.audible());
        QCOMPARE(shell.quickSettings->nightLightTemperature(), 3100);
    }

    void theStatusOfTheShell()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QJsonObject status = shell.call(QStringLiteral("shell.status")).result.toObject();
        QCOMPARE(status[QLatin1String("version")].toString(), QCoreApplication::applicationVersion());
        QCOMPARE(status[QLatin1String("compositor")][QLatin1String("connected")], QJsonValue(false));
        QCOMPARE(status[QLatin1String("portals")], QJsonValue(false));
        QCOMPARE(status[QLatin1String("outputs")].toArray().size(), QGuiApplication::screens().size());

        const auto events = shell.changesOf(QStringLiteral("shell"));
        QVERIFY(events);
        shell.screens.none = true;
        Q_EMIT shell.screens.changes.screensChanged();
        QTRY_COMPARE(events->size(), 1);
        QCOMPARE(events->constFirst(), shell.call(QStringLiteral("shell.status")).result.toObject());
        QCOMPARE(events->constFirst().value(QStringLiteral("outputs")), QJsonValue(QJsonArray()));
        shell.screens.none = false;

        QSignalSpy reloads(&shell.shellScene, &ShellScene::reloadRequested);
        shell.setLocked(true);
        QCOMPARE(shell.call(QStringLiteral("shell.reload")).errorCode, QStringLiteral("SESSION_LOCKED"));
        QCOMPARE(reloads.count(), 0);
        shell.setLocked(false);
        QVERIFY(!shell.call(QStringLiteral("shell.reload")).isError());
        QCOMPARE(reloads.count(), 1);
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
        // The answer comes with the wallpaper.
        QCOMPARE(path(), m_image);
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

    void theLockTellsItsState()
    {
        using State = PhosphorServiceLock::LockService::State;
        Shell shell;
        QVERIFY(shell.start());
        QList<bool> told;
        connect(&shell.client, &PhosphorIpc::IpcClient::eventReceived, &shell.client,
                [&told](qint64, const QString& target, const QString& event, const QJsonArray& arguments) {
                    if (target == QLatin1String("lock") && event == QLatin1String("lockedChanged")) {
                        told.append(arguments.at(0).toObject().value(QStringLiteral("locked")).toBool());
                    }
                });
        std::optional<IpcReply> subscribed;
        shell.client.subscribe(QStringLiteral("lock"), QStringLiteral("lockedChanged"),
                               [&subscribed](const IpcReply& reply) {
                                   subscribed = reply;
                               });
        QTRY_VERIFY(subscribed && !subscribed->isError());
        const auto status = [&shell] {
            const QJsonObject state = shell.call(QStringLiteral("lock.status")).result.toObject();
            return QStringLiteral("%1 %2 %3")
                .arg(state.value(QStringLiteral("locked")).toBool())
                .arg(state.value(QStringLiteral("state")).toString())
                .arg(state.value(QStringLiteral("supported")).toBool());
        };
        const auto steps = shell.changesOf(QStringLiteral("lock"), QStringLiteral("stateChanged"));
        QVERIFY(steps);
        const auto step = [](const char* name) {
            return QJsonObject{{QStringLiteral("state"), QLatin1String(name)}, {QStringLiteral("supported"), true}};
        };
        QCOMPARE(status(), QStringLiteral("0 unlocked 0"));
        shell.shellScene.setLockState(shell.scene.get(), int(State::Unlocked), true);
        QCOMPARE(status(), QStringLiteral("0 unlocked 1"));
        QTRY_COMPARE(*steps, QList<QJsonObject>{step("unlocked")});
        shell.setLocked(true);
        shell.shellScene.setLockState(shell.scene.get(), int(State::Authenticating), true);
        QCOMPARE(status(), QStringLiteral("1 authenticating 1"));
        // Another scene, such as the one before a reload, changes nothing.
        QObject other;
        shell.shellScene.setLockState(&other, int(State::Unlocked), false);
        QCOMPARE(status(), QStringLiteral("1 authenticating 1"));
        shell.setLocked(false);
        QTRY_COMPARE(told, (QList<bool>{true, false}));
        QCOMPARE(*steps, (QList<QJsonObject>{step("unlocked"), step("authenticating")}));
    }

    // Two holds, and keep awake with the key. Each ends alone.
    void aHoldKeepsTheSessionAwake()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto events = shell.changesOf(QStringLiteral("idle"));
        QVERIFY(events);
        const auto hold = [&shell](const QString& reason) {
            return shell.call(QStringLiteral("idle.inhibit"), {reason}).result[QLatin1String("id")].toString();
        };
        const auto toggle = [&shell] {
            return shell.call(QStringLiteral("idle.toggleInhibit")).result[QLatin1String("inhibited")];
        };
        const auto status = [&shell] {
            return shell.call(QStringLiteral("idle.status")).result.toObject();
        };
        QCOMPARE(status().value(QStringLiteral("inhibited")), QJsonValue(false));
        QCOMPARE(status().value(QStringLiteral("owner")), QJsonValue(QStringLiteral("shell")));
        QCOMPARE(status().value(QStringLiteral("timeouts")).toObject().value(QStringLiteral("lock")),
                 QJsonValue(shell.idle.lockTimeoutSec()));
        const QString film = hold(QStringLiteral(" Film "));
        const QString copy = hold(QStringLiteral("Copy"));
        QVERIFY(!film.isEmpty() && !copy.isEmpty() && film != copy);
        const QJsonObject first = status().value(QStringLiteral("inhibitors")).toArray().at(0).toObject();
        QCOMPARE(first.value(QStringLiteral("reason")), QJsonValue(QStringLiteral("Film")));
        QCOMPARE(first.value(QStringLiteral("kind")), QJsonValue(QStringLiteral("command")));
        QCOMPARE(first.value(QStringLiteral("app")),
                 QJsonValue(QFileInfo(QCoreApplication::applicationFilePath()).fileName()));
        shell.setLocked(true);
        QVERIFY(!QJsonDocument(status()).toJson().contains("Film"));
        shell.setLocked(false);

        QVERIFY(!shell.call(QStringLiteral("idle.release"), {film}).isError());
        QVERIFY(shell.idle.isInhibited());
        QCOMPARE(shell.call(QStringLiteral("idle.release"), {film}).errorCode, QStringLiteral("NO_IDLE_HOLD"));
        QCOMPARE(toggle(), QJsonValue(true));
        QVERIFY(!shell.call(QStringLiteral("idle.release"), {copy}).isError());
        QVERIFY(shell.idle.isInhibited());
        QCOMPARE(toggle(), QJsonValue(false));
        QVERIFY(!shell.idle.isInhibited());
        QTRY_COMPARE(events->last().value(QStringLiteral("inhibited")), QJsonValue(false));
        QCOMPARE(events->last().value(QStringLiteral("inhibitorCount")), QJsonValue(0));
        for (const QJsonObject& event : std::as_const(*events)) {
            QVERIFY(!event.contains(QStringLiteral("inhibitors")));
        }

        // An app has its own hold, and a command does not end it.
        const QString app =
            shell.idleHolds.add({.app = kApp, .reason = QStringLiteral("Slides"), .source = IdleHolds::Source::Portal});
        QCOMPARE(shell.call(QStringLiteral("idle.release"), {app}).errorCode, QStringLiteral("NO_IDLE_HOLD"));
        QVERIFY(shell.idle.isInhibited());
        QCOMPARE(status().value(QStringLiteral("inhibitors")).toArray().at(0).toObject().value(QStringLiteral("kind")),
                 QJsonValue(QStringLiteral("portal")));

        for (const QJsonArray& wrong : {QJsonArray{QStringLiteral("  ")}, QJsonArray{QStringLiteral("a"), -1},
                                        QJsonArray{QStringLiteral("a"), 7 * 24 * 60 + 1}}) {
            QCOMPARE(shell.call(QStringLiteral("idle.inhibit"), wrong).errorCode, QStringLiteral("INVALID_ARG"));
        }
        QCOMPARE(shell.idleHolds.holds().size(), 1);
        QVERIFY(shell.idleHolds.release(app));

        // A hold with a time ends by itself.
        const QString shortHold =
            shell.idleHolds.add({.app = kApp, .reason = {}, .duration = std::chrono::milliseconds(50)});
        QVERIFY(shell.idleHolds.contains(shortHold));
        QVERIFY(shell.idle.isInhibited());
        QTRY_VERIFY(!shell.idleHolds.contains(shortHold));
        QVERIFY(!shell.idle.isInhibited());
    }

    // The key, the command and the tile of the user have one state, and a hold of a script is separate.
    void keepAwakeIsOneState()
    {
        Shell shell;
        QVERIFY(shell.start());
        const QDateTime now(QDate(2026, 12, 23), QTime(10, 24), QTimeZone::UTC);
        shell.keepAwake.setClock([now] {
            return now;
        });
        const auto events = shell.changesOf(QStringLiteral("idle"));
        QVERIFY(events);
        const auto set = [&shell](const QJsonArray& arguments) {
            return shell.call(QStringLiteral("idle.setKeepAwake"), arguments);
        };
        const auto state = [&shell] {
            return shell.call(QStringLiteral("idle.status")).result[QLatin1String("keepAwake")].toObject();
        };
        const QJsonObject off{{QStringLiteral("enabled"), false}, {QStringLiteral("until"), QJsonValue::Null}};
        const QJsonObject on{{QStringLiteral("enabled"), true}, {QStringLiteral("until"), QJsonValue::Null}};
        const QJsonObject timed{{QStringLiteral("enabled"), true},
                                {QStringLiteral("until"), QStringLiteral("2026-12-23T10:54:00Z")}};
        QCOMPARE(state(), off);
        QCOMPARE(set({true, 30}).result.toObject(), timed);
        QCOMPARE(state(), timed);
        QVERIFY(shell.keepAwake.isOn());
        QVERIFY(shell.idle.isInhibited());
        QTRY_VERIFY(!events->isEmpty() && events->last().value(QStringLiteral("keepAwake")) == timed);
        QCOMPARE(set({true}).result.toObject(), on);

        // A script cannot turn off the choice of the user.
        const QJsonObject hold =
            shell.call(QStringLiteral("idle.status")).result[QLatin1String("inhibitors")][0].toObject();
        QCOMPARE(hold.value(QStringLiteral("kind")), QJsonValue(QStringLiteral("keepAwake")));
        QCOMPARE(shell.call(QStringLiteral("idle.release"), {hold.value(QStringLiteral("id"))}).errorCode,
                 QStringLiteral("NO_IDLE_HOLD"));
        QCOMPARE(state(), on);

        QCOMPARE(shell.call(QStringLiteral("idle.toggleInhibit")).result[QLatin1String("inhibited")],
                 QJsonValue(false));
        QCOMPARE(state(), off);
        QVERIFY(!shell.idle.isInhibited());
        QCOMPARE(shell.call(QStringLiteral("idle.toggleInhibit")).result[QLatin1String("inhibited")], QJsonValue(true));
        QCOMPARE(state(), on);
        QCOMPARE(set({false}).result.toObject(), off);
        QTRY_COMPARE(events->last().value(QStringLiteral("keepAwake")), QJsonValue(off));

        for (const QJsonArray& wrong : {QJsonArray{true, -1}, QJsonArray{true, 24 * 60 + 1}, QJsonArray{false, 5}}) {
            QCOMPARE(set(wrong).errorCode, QStringLiteral("INVALID_ARG"));
        }
        QCOMPARE(state(), off);
    }

    // Two programs with idle times lock the session two times, and no program leaves it open.
    void oneProgramRunsTheIdleTimes()
    {
        SessionTestSupport::FakePhosphorIdle phosphor;
        QVERIFY(phosphor.start());
        Shell shell;
        QVERIFY(shell.start());
        followCompositor(shell.idle, shell.compositor);
        const auto shellRuns = [&shell] {
            return !shell.idle.stages().isEmpty();
        };
        const auto owner = [&shell] {
            return shell.call(QStringLiteral("idle.status")).result[QLatin1String("owner")].toString();
        };
        // Without Phosphor, only the shell has idle times.
        QVERIFY(shellRuns());

        // Each start of the times of the shell needs the claim.
        bool isDouble = false;
        connect(&shell.idle, &IdleController::stagesChanged, &shell.idle, [&] {
            isDouble = isDouble || (shell.compositor.available() && shellRuns() && phosphor.claims.isEmpty());
        });
        // A time of the user changes nothing here.
        shell.idle.setLockTimeoutSec(60);
        shell.compositor.setSocketPathOverride(phosphor.socket());
        QVERIFY(!shellRuns());
        QCOMPARE(owner(), QStringLiteral("compositor"));

        // Phosphor accepted the claim, and the shell does not know it yet.
        phosphor.silentClaims = true;
        shell.compositor.start();
        QTRY_COMPARE(phosphor.claims.size(), 1);
        QTRY_VERIFY(shell.compositor.sessionStatusKnown());
        QVERIFY(!shellRuns());
        phosphor.waitingClaim.finish(true);
        QTRY_VERIFY(shellRuns());
        QCOMPARE(owner(), QStringLiteral("shell"));
        phosphor.silentClaims = false;
        QCOMPARE(shell.idle.stages().size(), 4);

        // A window that Phosphor knows stops the times of the shell too.
        phosphor.holds.insert(QStringLiteral("video"), QString());
        phosphor.tellIdle(false);
        const auto inhibited = [&shell] {
            return shell.call(QStringLiteral("idle.status")).result[QLatin1String("inhibited")];
        };
        QTRY_COMPARE(inhibited(), QJsonValue(true));
        phosphor.holds.clear();
        phosphor.tellIdle(false);
        QTRY_COMPARE(inhibited(), QJsonValue(false));

        // The scene of the shell is gone, so the shell cannot lock. Then it is back.
        shell.compositor.setClaimsIdle(false);
        QVERIFY(!shellRuns());
        QTRY_VERIFY(phosphor.claims.isEmpty());
        QTRY_VERIFY(shell.compositor.sessionStatusKnown());
        QVERIFY(!shellRuns());
        QVERIFY(phosphor.claims.isEmpty());
        shell.compositor.setClaimsIdle(true);
        QTRY_VERIFY(shellRuns());
        QCOMPARE(phosphor.claims.size(), 1);

        // Phosphor goes and comes back.
        phosphor.stop();
        QTRY_VERIFY(!shellRuns());
        QCOMPARE(owner(), QStringLiteral("compositor"));
        QVERIFY(phosphor.start());
        QTRY_VERIFY_WITH_TIMEOUT(shellRuns(), 15000);
        QCOMPARE(phosphor.claims.size(), 1);

        // Only the connection ends.
        shell.compositor.stop();
        QVERIFY(!shellRuns());
        QTRY_VERIFY(phosphor.claims.isEmpty());

        // Phosphor refuses the claim, and accepts the one of the next connection.
        phosphor.refusesClaims = true;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("Phosphor keeps the idle times")));
        shell.compositor.start();
        QTRY_VERIFY(shell.compositor.sessionStatusKnown());
        QVERIFY(phosphor.claims.isEmpty());
        QVERIFY(!shellRuns());
        QCOMPARE(owner(), QStringLiteral("compositor"));
        phosphor.refusesClaims = false;
        shell.compositor.stop();
        // This Phosphor is a window in another session: the shell locks it, and does not touch the computer.
        phosphor.isFullSession = false;
        shell.compositor.start();
        QTRY_VERIFY(shellRuns());
        QTRY_VERIFY(shell.compositor.sessionStatusKnown());
        QCOMPARE(phosphor.claims.size(), 1);
        QVERIFY(shell.idle.effectiveLockTimeoutSec() > 0);
        QVERIFY(shell.idle.effectiveDpmsTimeoutSec() > 0);
        QCOMPARE(shell.idle.effectiveDimTimeoutSec(), 0);
        QCOMPARE(shell.idle.effectiveSuspendTimeoutSec(), 0);
        QVERIFY(!shell.idle.controlsComputer());
        QVERIFY(!isDouble);
    }

    // Phosphor has idle times of its own, so the command works only when it holds them too.
    void aHoldReachesPhosphor()
    {
        SessionTestSupport::FakePhosphorIdle phosphor;
        QVERIFY(phosphor.start());
        Shell shell;
        QVERIFY(shell.start());
        // This hold is from the time before the connection.
        const QString early = shell.idleHolds.add({.app = kApp, .reason = {}, .source = IdleHolds::Source::Portal});
        shell.compositor.setSocketPathOverride(phosphor.socket());
        shell.compositor.start();
        QTRY_VERIFY(shell.compositor.sessionStatusKnown());
        shell.idle.setCompositorOwnsIdle(true);
        QTRY_COMPARE(phosphor.holds.size(), 1);
        QVERIFY(!phosphor.holds.constBegin()->isEmpty());

        const IpcReply film = shell.call(QStringLiteral("idle.inhibit"), {QStringLiteral("Film")});
        QVERIFY2(!film.isError(), qPrintable(film.errorMessage));
        QVERIFY(phosphor.holds.values().contains(QStringLiteral("Film")));
        const auto status = [&shell](const char* field) {
            return shell.call(QStringLiteral("idle.status")).result[QLatin1String(field)];
        };
        QCOMPARE(status("owner"), QJsonValue(QStringLiteral("compositor")));
        QCOMPARE(status("timeouts")[QLatin1String("lock")], QJsonValue(300));
        QCOMPARE(status("timeouts")[QLatin1String("dpms")], QJsonValue(600));

        // Phosphor starts again, and its holds are gone.
        phosphor.stop();
        QTRY_VERIFY(!shell.compositor.connected());
        QCOMPARE(shell.idleHolds.holds().size(), 2);
        QVERIFY(phosphor.start());
        QTRY_COMPARE_WITH_TIMEOUT(phosphor.holds.size(), 2, 15000);
        QVERIFY(phosphor.holds.values().contains(QStringLiteral("Film")));
        QVERIFY(!shell.call(QStringLiteral("idle.release"), {film.result[QLatin1String("id")]}).isError());
        QTRY_COMPARE(phosphor.holds.size(), 1);
        QVERIFY(shell.idleHolds.release(early));
        QTRY_COMPARE(phosphor.holds.size(), 0);
        QTRY_COMPARE(status("inhibited"), QJsonValue(false));

        // Another app holds it, or the session is idle: Phosphor tells it.
        phosphor.holds.insert(QStringLiteral("other"), QString());
        phosphor.tellIdle(true);
        QTRY_COMPARE(status("inhibited"), QJsonValue(true));
        QCOMPARE(status("idle"), QJsonValue(true));
        phosphor.holds.clear();

        phosphor.refuses = true;
        // The app of the portal has its answer already, so its hold stays for the timers of the shell.
        const QString video = shell.idleHolds.add({.app = kApp, .reason = {}, .source = IdleHolds::Source::Portal});
        const IpcReply refused = shell.call(QStringLiteral("idle.inhibit"), {QStringLiteral("Film")});
        QCOMPARE(refused.errorCode, QStringLiteral("UNAVAILABLE"));
        QCOMPARE(refused.errorMessage, QStringLiteral("There are 256 holds already."));
        // Phosphor answers in order, so its answer for the portal is there too.
        QCOMPARE(phosphor.refused, 2);
        QVERIFY(shell.idleHolds.contains(video));
        QVERIFY(shell.idle.isInhibited());
        QVERIFY(shell.idleHolds.release(video));
        QVERIFY(!shell.idle.isInhibited());
        QCOMPARE(shell.call(QStringLiteral("idle.toggleInhibit")).errorCode, QStringLiteral("UNAVAILABLE"));
        QCOMPARE(shell.call(QStringLiteral("idle.setKeepAwake"), {true}).errorCode, QStringLiteral("UNAVAILABLE"));
        QVERIFY(!shell.keepAwake.isOn());
        phosphor.refuses = false;
        QCOMPARE(shell.call(QStringLiteral("idle.toggleInhibit")).result[QLatin1String("inhibited")], QJsonValue(true));
        QCOMPARE(phosphor.holds.size(), 1);
        QCOMPARE(shell.call(QStringLiteral("idle.toggleInhibit")).result[QLatin1String("inhibited")],
                 QJsonValue(false));
        QTRY_COMPARE(phosphor.holds.size(), 0);

        // The key again, before Phosphor answers: no hold stays.
        phosphor.silent = true;
        const auto on = shell.begin(QStringLiteral("idle.toggleInhibit"));
        QTRY_COMPARE(phosphor.holds.size(), 1);
        QCOMPARE(shell.call(QStringLiteral("idle.toggleInhibit")).result[QLatin1String("inhibited")],
                 QJsonValue(false));
        QTRY_VERIFY(on->has_value());
        QCOMPARE((*on)->errorCode, QStringLiteral("UNAVAILABLE"));
        phosphor.answer();
        QTRY_COMPARE(phosphor.holds.size(), 0);
        QVERIFY(!shell.idle.isInhibited());

        // No answer at all.
        const auto silent = shell.begin(QStringLiteral("idle.inhibit"), {QStringLiteral("Film")});
        QTRY_VERIFY_WITH_TIMEOUT(silent->has_value(), IdleHolds::kAnswerMs + 3000);
        QCOMPARE((*silent)->errorCode, QStringLiteral("UNAVAILABLE"));
        QCOMPARE(shell.idleHolds.holds().size(), 0);
    }

    // The answers of logind while a program blocks the action. systemd 256 and 257 answer "challenge", and systemd 263
    // has a word for each policy.
    void aBlockIsNoMissingAbility_data()
    {
        QTest::addColumn<QString>("answer");
        for (const char* answer : {"challenge", "inhibited", "inhibitor-blocked", "challenge-inhibitor-blocked"}) {
            QTest::newRow(answer) << QString::fromLatin1(answer);
        }
    }
    void aBlockIsNoMissingAbility()
    {
        QFETCH(const QString, answer);
        Shell shell;
        QVERIFY(shell.start());
        for (const char* action : {"Suspend", "Hibernate", "Reboot", "PowerOff"}) {
            shell.logind.can.insert(QString::fromLatin1(action), answer);
        }
        const QJsonObject status = shell.call(QStringLiteral("session.status")).result.toObject();
        QCOMPARE(status,
                 (QJsonObject{{QStringLiteral("canSuspend"), true},
                              {QStringLiteral("canHibernate"), true},
                              {QStringLiteral("canReboot"), true},
                              {QStringLiteral("canPowerOff"), true}}));
    }

    void theComputerSleepsAndEnds()
    {
        Shell shell;
        QVERIFY(shell.start());
        const auto code = [&shell](const char* function, const QJsonArray& arguments = {}) {
            return shell.call(QStringLiteral("session.") + QLatin1String(function), arguments).errorCode;
        };
        shell.logind.can = {{QStringLiteral("Hibernate"), QStringLiteral("na")},
                            {QStringLiteral("Reboot"), QStringLiteral("challenge")},
                            {QStringLiteral("PowerOff"), QStringLiteral("no")}};
        const QJsonObject status = shell.call(QStringLiteral("session.status")).result.toObject();
        QCOMPARE(status,
                 (QJsonObject{{QStringLiteral("canSuspend"), true},
                              {QStringLiteral("canHibernate"), false},
                              {QStringLiteral("canReboot"), true},
                              {QStringLiteral("canPowerOff"), false}}));
        QCOMPARE(code("suspend"), QString());
        QCOMPARE(code("hibernate"), QStringLiteral("NOT_SUPPORTED"));
        QCOMPARE(code("powerOff", {true}), QStringLiteral("NOT_SUPPORTED"));
        QCOMPARE(code("reboot"), QStringLiteral("NOT_CONFIRMED"));
        QCOMPARE(code("powerOff"), QStringLiteral("NOT_CONFIRMED"));
        QCOMPARE(code("reboot", {true}), QString());
        QCOMPARE(shell.logind.actions, (QStringList{QStringLiteral("Suspend true"), QStringLiteral("Reboot true")}));

        // The question for a password cannot show over the lock screen.
        shell.logind.actions.clear();
        shell.setLocked(true);
        QCOMPARE(code("suspend"), QString());
        QCOMPARE(shell.logind.actions, QStringList{QStringLiteral("Suspend false")});
        shell.setLocked(false);

        // A program that only wants time does not block. The one that blocks has its name in the error.
        const QString burner = QStringLiteral("Disc burner");
        const QString why = QStringLiteral("Writes holiday.iso");
        shell.logind.inhibitors = {
            {.what = QStringLiteral("sleep:shutdown"),
             .who = QStringLiteral("Shell"),
             .why = QString(),
             .mode = QStringLiteral("delay")},
            {.what = QStringLiteral("idle:sleep"), .who = burner, .why = why, .mode = QStringLiteral("block")}};
        const IpcReply blocked = shell.call(QStringLiteral("session.suspend"));
        QCOMPARE(blocked.errorCode, QStringLiteral("BLOCKED"));
        QCOMPARE(blocked.errorDetail.value(QStringLiteral("app")), QJsonValue(burner));
        QCOMPARE(blocked.errorDetail.value(QStringLiteral("reason")), QJsonValue(why));
        QVERIFY(blocked.errorMessage.contains(burner));
        QCOMPARE(code("reboot", {true}), QString());
        shell.setLocked(true);
        const IpcReply locked = shell.call(QStringLiteral("session.suspend"));
        QCOMPARE(locked.errorDetail, (QJsonObject{{QStringLiteral("app"), burner}}));
        QVERIFY(!locked.errorMessage.contains(why));
        shell.setLocked(false);
        shell.logind.inhibitors.clear();

        // An app of the portal, which logind does not know. It has no say in a restart.
        shell.sessionPower.setSleepBlocker([] {
            return std::optional(SessionPower::Failure{.kind = SessionPower::Failure::Kind::Blocked, .app = kApp});
        });
        shell.logind.actions.clear();
        const IpcReply portal = shell.call(QStringLiteral("session.suspend"));
        QCOMPARE(portal.errorCode, QStringLiteral("BLOCKED"));
        QCOMPARE(portal.errorDetail, (QJsonObject{{QStringLiteral("app"), kApp}}));
        QCOMPARE(code("hibernate"), QStringLiteral("BLOCKED"));
        QCOMPARE(code("reboot", {true}), QString());
        QCOMPARE(shell.logind.actions, QStringList{QStringLiteral("Reboot true")});
        shell.sessionPower.setSleepBlocker({});

        shell.logind.refuses = true;
        QCOMPARE(shell.call(QStringLiteral("session.suspend")).errorMessage, QStringLiteral("Not today"));
        shell.logind.silent = true;
        const auto state = shell.begin(QStringLiteral("session.status"));
        const auto sleep = shell.begin(QStringLiteral("session.suspend"));
        QTRY_VERIFY_WITH_TIMEOUT(state->has_value() && sleep->has_value(), SessionPower::kAnswerMs + 3000);
        QCOMPARE((*state)->errorCode, QStringLiteral("UNAVAILABLE"));
        QCOMPARE((*sleep)->errorCode, QStringLiteral("UNAVAILABLE"));
    }

    void thePowerAnswersWithoutASystemBus()
    {
        SessionPower power{QDBusConnection(QStringLiteral("no such bus"))};
        std::optional<SessionPower::Failure::Kind> abilities;
        std::optional<SessionPower::Failure::Kind> sleep;
        power.askAbilities([&abilities](const std::expected<SessionPower::Abilities, SessionPower::Failure>& done) {
            abilities = done ? SessionPower::Failure::Kind::Refused : done.error().kind;
        });
        power.run(SessionPower::Action::Suspend, true,
                  [&sleep](const std::expected<void, SessionPower::Failure>& done) {
                      sleep = done ? SessionPower::Failure::Kind::Refused : done.error().kind;
                  });
        QTRY_VERIFY(abilities && sleep);
        QCOMPARE(*abilities, SessionPower::Failure::Kind::NoAnswer);
        QCOMPARE(*sleep, SessionPower::Failure::Kind::NoAnswer);
    }

    // Each command that ends the session asks the apps of the portal, and names the one that holds it.
    void anAppHoldsTheEndOfTheSession_data()
    {
        QTest::addColumn<QString>("code");
        QTest::newRow("logout") << QStringLiteral("CANCELED");
        QTest::newRow("reboot") << QStringLiteral("BLOCKED");
        QTest::newRow("powerOff") << QStringLiteral("BLOCKED");
    }
    void anAppHoldsTheEndOfTheSession()
    {
        QFETCH(const QString, code);
        const QString function = QStringLiteral("session.") + QString::fromLatin1(QTest::currentDataTag());
        Shell shell;
        QVERIFY(shell.start());
        const QSignalSpy granted(&shell.sessionEnd, &SessionEnd::logoutGranted);
        QCOMPARE(shell.call(function).errorCode, QStringLiteral("NOT_CONFIRMED"));

        SessionTestSupport::PortalApp app(kInhibitPortal, kApp);
        app.watch();
        app.hold(QStringLiteral("Not saved: letter.txt"));
        QTRY_VERIFY(shell.inhibit.monitorCount() == 1 && shell.inhibit.isLogoutInhibited());
        auto reply = shell.begin(function, {true});
        QTRY_VERIFY(shell.inhibit.isQueryEndActive());
        QVERIFY(!reply->has_value());
        app.answer();
        QTRY_VERIFY(reply->has_value());
        QCOMPARE((*reply)->errorCode, code);
        QCOMPARE((*reply)->errorDetail.value(QStringLiteral("app")), QJsonValue(kApp));
        QCOMPARE(granted.size(), 0);
        QVERIFY(shell.logind.actions.isEmpty());
        QCOMPARE(shell.inhibit.sessionState(), InhibitPortal::SessionState::Running);

        app.letGo();
        QTRY_VERIFY(!shell.inhibit.isLogoutInhibited());
        reply = shell.begin(function, {true});
        QTRY_VERIFY(shell.inhibit.isQueryEndActive());
        app.answer();
        QTRY_VERIFY(reply->has_value());
        QVERIFY2(!(*reply)->isError(), qPrintable((*reply)->errorMessage));
        QCOMPARE(granted.size() + shell.logind.actions.size(), 1);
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

    // The drawer uses one panel again, so each display sets each property.
    void theDisplaysOfTheScene()
    {
        QFile file(QFINDTESTDATA("../shell/shell.qml"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString source = QString::fromUtf8(file.readAll());
        const QString id = QStringLiteral("id: osdDrawerBridge\n");
        const qsizetype from = source.indexOf(id);
        const qsizetype to = from < 0 ? -1 : source.indexOf(QStringLiteral("\n    }\n"), from);
        QVERIFY(to >= 0);
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(QStringLiteral(R"(
import QtQuick
Item {
    id: root
    property Component osdDrawerComponent
    property var shown: ({})
    function flashDrawer(id, chip, content, props, screen, time, options) {
        root.shown = Object.assign({ "screen": screen }, root.shown, props, { "screen": screen });
        return true;
    }
    property QtObject bridge: QtObject {
        %1
    }
    function show(kind, value, active, output) { return osdDrawerBridge.show(kind, value, active, output); }
    function showText(icon, text, output) { return osdDrawerBridge.showText(icon, text, output); }
}
)")
                              .arg(source.mid(from, to - from))
                              .toUtf8(),
                          QUrl());
        const std::unique_ptr<QObject> scene(component.create());
        QVERIFY2(scene, qPrintable(component.errorString()));
        const auto shown = [&scene](const char* key) {
            return scene->property("shown").value<QJSValue>().property(QString::fromLatin1(key)).toString();
        };
        OsdController osd;
        osd.attachHost(scene.get());
        QVERIFY(osd.showText(QStringLiteral("camera"), QStringLiteral("Saved"), QStringLiteral("A")));
        QCOMPARE(shown("kind"), QStringLiteral("text"));
        QCOMPARE(shown("icon"), QStringLiteral("camera"));
        QCOMPARE(shown("text"), QStringLiteral("Saved"));
        QCOMPARE(shown("screen"), QStringLiteral("A"));
        QVERIFY(osd.show(QStringLiteral("volume"), 40));
        QCOMPARE(shown("kind"), QStringLiteral("volume"));
        QCOMPARE(shown("value"), QStringLiteral("40"));
        QCOMPARE(shown("icon"), QString());
        QCOMPARE(shown("text"), QString());
        QCOMPARE(shown("screen"), QString());
    }

    // Without the keyboard, Escape does not close a panel, and Tab does not find its controls.
    void eachPanelOfAChipTakesTheKeyboard()
    {
        QFile file(QFINDTESTDATA("../shell/shell.qml"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString source = QString::fromUtf8(file.readAll());
        const qsizetype from = source.indexOf(QStringLiteral("readonly property var widgetPanels: ({"));
        QVERIFY(from >= 0);
        const QString panels = source.mid(from, source.indexOf(QStringLiteral("\n    })"), from) - from);
        static const QRegularExpression panel(
            QStringLiteral("\"(\\w+)\": \\{\\s*\"component\": [^}]*\"keyboard\": (\\w+)\\s*\\}"));
        int count = 0;
        for (auto it = panel.globalMatch(panels); it.hasNext(); ++count) {
            const QRegularExpressionMatch match = it.next();
            QVERIFY2(match.capturedView(2) == QLatin1String("true"), qPrintable(match.captured(1)));
        }
        QCOMPARE(count, panels.count(QStringLiteral("\"component\":")));
        QVERIFY(count > 0);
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
                                 "openLauncherWith", "toggleLauncher", "closeDrawer", "toggleOverview"}) {
            QVERIFY2(take(QString::fromLatin1(name), 4), name);
        }
        for (const char* name :
             {"findOpenSurface", "openPageOf", "showPanel", "togglePanel", "outputFor", "drawerHasScreen", "shows",
              "hidePanel", "openLauncher", "activateTrayApp", "showTrayMenu", "middleOf", "showOverview"}) {
            QVERIFY2(take(QString::fromLatin1(name), 8), name);
        }
        for (const char* name : {"onPopoutOpened", "onPopoutClosed", "onControlCenterRequested"}) {
            QVERIFY2(take(QString::fromLatin1(name), 8), name);
        }
        // toggleWidgetPanel() of this scene takes each ID, and the one of the shell only these.
        const qsizetype panelsAt = source.indexOf(QStringLiteral("readonly property var widgetPanels: ({"));
        QVERIFY(panelsAt >= 0);
        const QString widgetPanels =
            source.mid(panelsAt, source.indexOf(QStringLiteral("\n    })"), panelsAt) - panelsAt);
        for (const char* id : {"network", "bluetooth", "audio", "battery", "media", "clock", "tray", "systemmetrics"}) {
            QVERIFY2(widgetPanels.contains(u'"' + QLatin1String(id) + QStringLiteral("\": {")), id);
        }
        functions.replace(QStringLiteral("ipcScene."), QStringLiteral("root."));
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(
            QStringLiteral(R"(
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
    property string sheet: ""
    readonly property var popouts: ({ "modalActive": root.modal, "isOpen": id => root.sheet === id })
    property string polkitHandle: ""
    property var polkitRequest: null
    property bool _cheatsheetOpen: false
    property bool nativeOverviewAvailable: true
    property bool overview: false
    property string picker: ""
    readonly property var live: ({
        "overviewActive": root.overview,
        "setOverview": active => { root.overview = active; return true; },
        "toggleOverview": () => { root.overview = !root.overview; return true; }
    })
    readonly property var pickerRegistry: ({
        "openScreen": root.picker,
        "screens": ["A", "B"].filter(name => name !== root.gone).map(name => ({ "value": name }))
    })
    readonly property var cheatsheet: ({ "openScreen": "D" })
    readonly property string open: root.findOpenSurface().join("/")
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
    // The apps by their key, and what the shell asked of them.
    property list<string> trayCalls: []
    readonly property var trayModel: ({
        "lookup": key => ({
            "click": { "key": key, "itemIsMenu": false, "menuPath": "/Menu" },
            "menu": { "key": key, "itemIsMenu": true, "menuPath": "/Menu" },
            "own": { "key": key, "itemIsMenu": true, "menuPath": "/" }
        })[key],
        "primary": (entry, point) => root.trayCalls.push("primary " + entry.key + " " + point.x + "/" + point.y),
        "context": (entry, point) => root.trayCalls.push("context " + entry.key + " " + point.x + "/" + point.y)
    })
    readonly property var widgetPanels: ({ "tray": { "anchor": "tray", "component": null, "keyboard": true } })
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
                         .replace(QStringLiteral("BarRegistry."), QStringLiteral("root.bar."))
                         .replace(QStringLiteral("CompositorLive."), QStringLiteral("root.live."))
                         .replace(QStringLiteral("TrayModel."), QStringLiteral("root.trayModel."))
                         .replace(QStringLiteral("PickerRegistry."), QStringLiteral("root.pickerRegistry.")))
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
        QCOMPARE(scene->property("open").toString(), QStringLiteral("controlcenter/audio/B"));
        QVERIFY(scene->setProperty("gone", QStringLiteral("B")));
        QCOMPARE(scene->property("open").toString(), QStringLiteral("//"));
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

        // The overview opens only on Phosphor, without a lock and without a dialog. It takes the place of the drawer.
        const auto overview = [&scene](const char* function) {
            bool done = false;
            return QMetaObject::invokeMethod(scene.get(), function, qReturnArg(done)) && done;
        };
        const auto isOverview = [&scene] {
            return scene->property("overview").toBool();
        };
        for (const char* function : {"showOverview", "toggleOverview"}) {
            for (const auto& [name, blocks] : {std::pair{"sessionLocked", true}, std::pair{"modal", true},
                                               std::pair{"nativeOverviewAvailable", false}}) {
                QVERIFY(scene->setProperty(name, blocks));
                QVERIFY2(!overview(function) && !isOverview(), name);
                QVERIFY(scene->setProperty(name, !blocks));
            }
            QVERIFY(call("showPanel", QStringLiteral("clock")));
            QVERIFY(overview(function));
            QVERIFY(isOverview());
            QCOMPARE(drawer(), QStringLiteral("//"));
            QVERIFY(overview(function));
            QCOMPARE(isOverview(), qstrcmp(function, "showOverview") == 0);
            QVERIFY(scene->setProperty("overview", false));
        }

        // What panels.status tells follows each part.
        const auto open = [&scene] {
            return scene->property("open").toString();
        };
        QCOMPARE(open(), QStringLiteral("//"));
        QVERIFY(focus("A"));
        QVERIFY(call("showPanel", center, audio));
        QCOMPARE(open(), QStringLiteral("controlcenter/audio/A"));
        QVERIFY(scene->setProperty("page", QStringLiteral("network")));
        QCOMPARE(open(), QStringLiteral("controlcenter/network/A"));
        QVERIFY(call("showPanel", QStringLiteral("clock")));
        QCOMPARE(open(), QStringLiteral("clock//A"));
        QVERIFY(scene->setProperty("picker", QStringLiteral("B")));
        QCOMPARE(open(), QStringLiteral("appearance//B"));
        QVERIFY(scene->setProperty("overview", true));
        QCOMPARE(open(), QStringLiteral("dashboard//"));
        const auto popout = [&scene](const char* handler, const QString& id) {
            return QMetaObject::invokeMethod(scene.get(), handler, id, QStringLiteral("handle"));
        };
        QVERIFY(scene->setProperty("sheet", QStringLiteral("cheatsheet")));
        QVERIFY(popout("onPopoutOpened", QStringLiteral("cheatsheet")));
        QCOMPARE(open(), QStringLiteral("cheatsheet//D"));
        // The end of another one, and a dialog above it, change nothing.
        QVERIFY(popout("onPopoutClosed", QStringLiteral("filepicker")));
        QVERIFY(popout("onPopoutOpened", QStringLiteral("polkit")));
        QCOMPARE(open(), QStringLiteral("cheatsheet//D"));
        QVERIFY(scene->setProperty("sheet", QString()));
        QVERIFY(popout("onPopoutClosed", QStringLiteral("cheatsheet")));
        QVERIFY(scene->setProperty("overview", false));
        QVERIFY(scene->setProperty("picker", QString()));
        QCOMPARE(open(), QStringLiteral("clock//A"));
        QVERIFY(scene->setProperty(
            "drawerSpec",
            QVariantMap{{QStringLiteral("id"), QStringLiteral("osd")}, {QStringLiteral("props"), QVariantMap()}}));
        QCOMPARE(open(), QStringLiteral("//"));

        // Back in a panel goes to Quick Settings on the same monitor.
        QVERIFY(focus("A"));
        QVERIFY(call("showPanel", QStringLiteral("network"), QString(), QStringLiteral("B")));
        QVERIFY(QMetaObject::invokeMethod(scene.get(), "onControlCenterRequested", QString()));
        QCOMPARE(drawer(), QStringLiteral("controlcenter/B/"));

        // A hide takes only its own panel, and an empty ID each one.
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

        // The apps of the tray. An app that has only a menu opens it, and an app without one draws its own.
        const auto activate = [&scene](const char* key) {
            bool done = false;
            return QMetaObject::invokeMethod(scene.get(), "activateTrayApp", qReturnArg(done), QString::fromLatin1(key))
                && done;
        };
        const auto menu = [&scene](const char* key, const QString& output) {
            bool done = false;
            return QMetaObject::invokeMethod(scene.get(), "showTrayMenu", qReturnArg(done), QString::fromLatin1(key),
                                             output)
                && done;
        };
        const auto prop = [&scene](const char* name) {
            return scene->property("drawerSpec")
                .value<QJSValue>()
                .property(QStringLiteral("props"))
                .property(QString::fromLatin1(name));
        };
        QVERIFY(activate("click"));
        QCOMPARE(drawer(), QStringLiteral("//"));
        QVERIFY(activate("menu"));
        QCOMPARE(scene->property("drawerId").toString(), QStringLiteral("tray"));
        QCOMPARE(prop("initialMenuKey").toString(), QStringLiteral("menu"));
        QVERIFY(menu("click", QStringLiteral("B")));
        QCOMPARE(scene->property("drawerScreen").toString(), QStringLiteral("B"));
        QCOMPARE(prop("initialMenuKey").toString(), QStringLiteral("click"));
        // The panel stays, and the number tells it that this is a new request for the same menu.
        const int revision = prop("openRevision").toInt();
        QVERIFY(revision > 0);
        QVERIFY(menu("click", QStringLiteral("B")));
        QVERIFY(prop("openRevision").toInt() > revision);
        QVERIFY(activate("own"));
        const QStringList trayCalls{QStringLiteral("primary click 50/50"), QStringLiteral("context own 50/50")};
        QCOMPARE(scene->property("trayCalls").toStringList(), trayCalls);

        QVERIFY(scene->setProperty("modal", true));
        QVERIFY(!activate("click") && !menu("click", QString()));
        QCOMPARE(scene->property("trayCalls").toStringList(), trayCalls);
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
        QVERIFY(scene.contains("ipcScene.tellOpenSurface();"));
        QVERIFY(scene.contains("ipcScene.tellLockState();"));
        QVERIFY(source.contains("on_LockStateChanged: ipcScene.tellLockState()"));
        QVERIFY(source.contains("on_LockSupportedChanged: ipcScene.tellLockState()"));
        // The power menu asks the apps, and the message shows the holders.
        QVERIFY(source.contains("onEndRequested: id => sessionHoldMessage.ask(id, root.drawerScreen)"));
        QVERIFY(source.contains("onSleepRequested: id => SessionEndRegistry.sleep(id)"));
        QVERIFY(source.contains("sessionEnd: SessionEndRegistry"));
        QVERIFY(scene.contains("ShellScene.setTray(ipcScene, ipcScene.tray);"));
        // Only a surface that shows the tray makes the model. Without one, an app would close its window into nothing.
        QVERIFY(
            scene.contains("readonly property bool barHasTray: "
                           "JSON.stringify(Appearance.settings.barLayout).includes('\"tray\"')\n"));
        QVERIFY(
            scene.contains("readonly property QtObject tray: ipcScene.barHasTray || root.drawerId === \"tray\" ? "
                           "TrayModel.presentation : null\n"));
        QCOMPARE(scene.count("TrayModel.presentation"), 1);
        // The menu of the bar, as the one of the scene.
        QVERIFY(source.contains(
            "\"initialMenuKey\": directMenu,\n            \"openRevision\": root._drawerRevision + 1\n"));
        QFile appearance(QFINDTESTDATA("../shell/AppearanceSurfaces.qml"));
        QVERIFY(appearance.open(QIODevice::ReadOnly));
        const QByteArray surfaces = appearance.readAll();
        QVERIFY(
            surfaces.contains("trayApps: !JSON.stringify(Appearance.settings.barLayout).includes('\"tray\"') ? [] : "
                              "TrayModel.items."));
        QCOMPARE(surfaces.count("TrayModel.items"), 1);
        QVERIFY(scene.contains("onTrayChanged: ShellScene.setTray(ipcScene, ipcScene.tray)"));
        QVERIFY(scene.contains("onOpenSurfaceChanged: ipcScene.tellOpenSurface()"));
        // A target in QML would end with the scene, and have no lock class.
        QVERIFY(!source.contains("IpcTarget {"));
    }
};

QTEST_MAIN(TestShellIpc)
#include "test_shell_ipc.moc"
