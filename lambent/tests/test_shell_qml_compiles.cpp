// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Every QML file the shell ships must COMPILE.
//
// Three times in this branch a single assignment to a property that does
// not exist — Accessible.value, Accessible.onShowMenuAction, detailPanelId
// on SliderTile — took a whole file out. That is not a warning in QML: the
// file fails to compile, the factory returns null, and the widget or tile
// simply is not there. The media chip was missing for weeks that way,
// because a chip that hides itself when nothing is playing and a chip that
// never mounted look identical.
//
// qmllint does report it. It was missed anyway, because the output for a
// shell QML file is dominated by unresolved Phosphor.Service.* imports —
// those modules are registered at runtime by the shell process, so a
// static lint cannot see them — and the one real line reads as more of the
// same. This test has the modules linked in and the service types
// registered, so an import resolves and the only thing left to fail on is
// the file itself.
//
// It LOADS each file rather than instantiating it. Loading is where the
// QML is compiled, so it is where a bad property assignment is caught, and
// it needs no window, no D-Bus and no service daemon. What a component
// costs to actually build is test_panel_open_cost's job.

#include "AppearanceIpcTarget.h"
#include "AppearancePublisher.h"
#include "AppearanceSnapshot.h"
#include "ControlCenterController.h"
#include "FileChooserPortal.h"
#include "ToastController.h"
#include <PhosphorControl/LocalizedContext.h>
#include <PhosphorIpc/IpcClient.h>
#include <PhosphorIpc/IpcEngine.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorShellNotifications/NotificationRulesModel.h>

#include <PhosphorServiceBluetooth/QmlRegistration.h>
#include <PhosphorServiceBrightness/QmlRegistration.h>
#include <PhosphorServiceIconTheme/QmlRegistration.h>
#include <PhosphorServiceMpris/QmlRegistration.h>
#include <PhosphorServiceNetwork/QmlRegistration.h>
#include <PhosphorServiceNotifications/QmlRegistration.h>
#include <PhosphorServicePipeWire/QmlRegistration.h>
#include <PhosphorServicePolkit/QmlRegistration.h>
#include <PhosphorServiceSession/QmlRegistration.h>
#include <PhosphorServiceSni/QmlRegistration.h>
#include <PhosphorServiceUPower/QmlRegistration.h>
#include <PhosphorShell/QmlRegistration.h>
#include <PhosphorShell/SystemStats.h>
#include <PhosphorShellFilePicker/QmlRegistration.h>
#include <PhosphorTheme/AppearanceStore.h>
#include <PhosphorTheme/WallpaperScheme.h>

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QScopeGuard>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJSValue>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlPropertyMap>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QStringList>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <functional>
#include <memory>
#include <optional>

class FakePopoutController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool modalActive READ modalActive CONSTANT)

public:
    explicit FakePopoutController(QQmlEngine* engine, QObject* parent = nullptr)
        : QObject(parent)
        , m_engine(engine)
    {
    }

    ~FakePopoutController() override
    {
        if (m_content) {
            if (auto* item = qobject_cast<QQuickItem*>(m_content.data())) {
                item->setParentItem(nullptr);
            }
            const std::unique_ptr<QObject> owned(m_content.data());
            m_content.clear();
        }
    }

    [[nodiscard]] bool modalActive() const
    {
        return false;
    }

    Q_INVOKABLE bool isOpen(const QString& popoutId) const
    {
        return !m_content.isNull() && m_lastSpec.value(QStringLiteral("popoutId")).toString() == popoutId;
    }

    Q_INVOKABLE QString handleFor(const QString& popoutId) const
    {
        return isOpen(popoutId) ? m_lastHandle : QString();
    }

    Q_INVOKABLE QString open(const QVariantMap& spec)
    {
        auto* component = spec.value(QStringLiteral("content")).value<QQmlComponent*>();
        if (!component || !m_engine) {
            return {};
        }
        m_lastSpec = spec;
        m_lastHandle = QStringLiteral("fp-%1").arg(++m_seq);
        const QVariantMap props = spec.value(QStringLiteral("props")).toMap();
        // Match LayerPopoutTransport: instantiate in the engine root context.
        QObject* created = component->beginCreate(m_engine->rootContext());
        if (!created) {
            return {};
        }
        if (!props.isEmpty()) {
            component->setInitialProperties(created, props);
        }
        component->completeCreate();
        if (component->isError()) {
            created->deleteLater();
            return {};
        }
        m_content = created;
        return m_lastHandle;
    }

    Q_INVOKABLE void close(const QString& handle)
    {
        m_closedHandles.append(handle);
        if (handle == m_lastHandle && m_content) {
            if (m_deferDelete) {
                return;
            }
            if (auto* item = qobject_cast<QQuickItem*>(m_content.data())) {
                item->setParentItem(nullptr);
            }
            m_content->deleteLater();
            m_content = nullptr;
        }
    }

    void setDeferDelete(bool defer)
    {
        m_deferDelete = defer;
    }

    void finishDeferredClose()
    {
        if (m_content) {
            if (auto* item = qobject_cast<QQuickItem*>(m_content.data())) {
                item->setParentItem(nullptr);
            }
            m_content->deleteLater();
            m_content = nullptr;
        }
    }

    void emitExternalClose(const QString& popoutId, const QString& handle)
    {
        if (handle == m_lastHandle && m_content) {
            if (auto* item = qobject_cast<QQuickItem*>(m_content.data())) {
                item->setParentItem(nullptr);
            }
            m_content->deleteLater();
            m_content = nullptr;
        }
        Q_EMIT popoutClosed(popoutId, handle);
    }

    QObject* content() const
    {
        return m_content.data();
    }

    QString lastHandle() const
    {
        return m_lastHandle;
    }

    QVariantMap lastSpec() const
    {
        return m_lastSpec;
    }

    QStringList closedHandles() const
    {
        return m_closedHandles;
    }

Q_SIGNALS:
    void popoutClosed(const QString& popoutId, const QString& handle);

private:
    QQmlEngine* m_engine = nullptr;
    int m_seq = 0;
    QString m_lastHandle;
    QVariantMap m_lastSpec;
    QStringList m_closedHandles;
    QPointer<QObject> m_content;
    bool m_deferDelete = false;
};

class FakeCompositorLive : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool connected READ connected WRITE setConnected NOTIFY connectedChanged)
    Q_PROPERTY(QVariantList shortcutRows READ shortcutRows WRITE setShortcutRows NOTIFY bindsChanged)
    Q_PROPERTY(QVariantMap shellBindings READ shellBindings WRITE setShellBindings NOTIFY bindsChanged)

public:
    explicit FakeCompositorLive(QObject* parent = nullptr)
        : QObject(parent)
    {
    }

    [[nodiscard]] bool connected() const
    {
        return m_connected;
    }
    void setConnected(bool connected)
    {
        if (m_connected == connected) {
            return;
        }
        m_connected = connected;
        Q_EMIT connectedChanged();
    }

    [[nodiscard]] QVariantList shortcutRows() const
    {
        return m_shortcutRows;
    }
    void setShortcutRows(const QVariantList& rows)
    {
        if (m_shortcutRows == rows) {
            return;
        }
        m_shortcutRows = rows;
        Q_EMIT bindsChanged();
    }

    [[nodiscard]] QVariantMap shellBindings() const
    {
        return m_shellBindings;
    }
    void setShellBindings(const QVariantMap& bindings)
    {
        if (m_shellBindings == bindings) {
            return;
        }
        m_shellBindings = bindings;
        Q_EMIT bindsChanged();
    }

    Q_INVOKABLE QVariantList mergeShortcutCatalog(const QVariantList& daemonRows) const
    {
        QVariantList merged = daemonRows;
        merged.append(m_shortcutRows);
        return merged;
    }

    Q_INVOKABLE void refreshBinds()
    {
        ++m_refreshCount;
    }

    [[nodiscard]] int refreshCount() const
    {
        return m_refreshCount;
    }

Q_SIGNALS:
    void connectedChanged();
    void bindsChanged();

private:
    bool m_connected = false;
    QVariantList m_shortcutRows;
    QVariantMap m_shellBindings;
    int m_refreshCount = 0;
};

class TestShellQmlCompiles : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void everyShippedFileCompiles_data();
    void everyShippedFileCompiles();
    void aBadPropertyAssignmentIsCaught();
    void statsPagesHaveWorkingLiveBindings();
    void quickSettingsForwardsAppearanceFromForeignContext();
    void detailPanelsForwardReturnFromForeignContext();
    void theAppearanceTargetGivesThePublishedAppearance();
    void filePickerSurfaceCompiles();
    void globalShortcutsSurfaceCompiles();
    void notificationRulesSurfaceAndPanel();
    void aToastUnderAnOsdKeepsItsNotification();
    void aToastUnderThePointerDoesNotExpire();
    void aCriticalToastStaysUntilTheUserActs();
    void aCriticalToastShowsInDoNotDisturb();
    void aRuleTimesACriticalToast();
    void anOpenToastFollowsThePreviewSetting();
    void aTransientPanelLeavesTheBodyOfABarOpen();
    void theServicesShowTheirDisplays();
    void cheatsheetSurfaceWiresShellBindings();
    void theThemeAndTheShellDrawTheSameGlass();
    void theThemeAndTheShellOpenTheSameGlass();
    void aSettingThatIsNotAColorLeavesTheThemeAlone();

private:
    std::unique_ptr<QQmlEngine> m_engine;
};

namespace {
// A NotificationRegistry stand-in that records the expiry pause calls.
constexpr char kNotificationRegistryStub[] = R"(
        import QtQuick
        QtObject {
            property bool doNotDisturb: false
            property bool popupsSuppressed: false
            property bool serverActive: true
            property int count: 0
            property int unreadCount: 0
            property bool canUndo: false
            property var pausedCalls: []
            signal entriesChanged
            function setExpiryPaused(id, paused, holder) {
                pausedCalls = pausedCalls.concat([{ "id": id, "paused": paused, "holder": holder }]);
            }
            function presentation(unreadOnly, byApp, expandedGroups) { return []; }
            function send(summary, body) { return 1; }
        }
    )";
constexpr auto kModuleRoot = ":/qt/qml/Phosphor";
class PickerFixture : public QQmlPropertyMap
{
public:
    PickerFixture()
        : QQmlPropertyMap(this, nullptr)
    {
    }
};

QQuickItem* namedItem(QQuickItem* root, const QString& name)
{
    if (root->objectName() == name)
        return root;
    for (auto* child : root->childItems()) {
        if (auto* found = namedItem(child, name))
            return found;
    }
    return nullptr;
}

/// The files that must be among those collected. Guard for the guard: the
/// enumeration below walks a resource tree, and a tree that stopped being
/// populated — a module dropped from the link line, a Qt change to the
/// qrc layout — would collect nothing and pass vacuously forever. These
/// three are the files whose real breakage prompted this test.
const QStringList& sentinels()
{
    static const QStringList files{
        QStringLiteral(":/qt/qml/Phosphor/Bar/Media.qml"),
        QStringLiteral(":/qt/qml/Phosphor/ControlCenter/Tile.qml"),
        QStringLiteral(":/qt/qml/Phosphor/ControlCenter/SliderTile.qml"),
    };
    return files;
}

/// A singleton is not loadable as an ordinary component: QQmlComponent
/// refuses a file carrying `pragma Singleton` with "is not a type", which
/// says nothing about whether it compiles. The engine resolves those
/// through the module's qmldir instead, and every file here that imports
/// one exercises them anyway.
bool isSingleton(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return false;
    }
    return file.readAll().contains("pragma Singleton");
}

QStringList shippedFiles()
{
    QStringList paths;
    QDirIterator it(QLatin1String(kModuleRoot), QStringList{QStringLiteral("*.qml")}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (!isSingleton(path)) {
            paths << path;
        }
    }
    paths.sort();
    return paths;
}
} // namespace

void TestShellQmlCompiles::initTestCase()
{
    // The same registrations src/shell/main.cpp makes. Without them every
    // widget that imports a service module fails for the WRONG reason and
    // the test says nothing about the file's own correctness. Clipboard, Idle
    // and Lock are left out: no file under Phosphor/ imports them, and linking a
    // service to register types nothing asks for would only slow the case
    // down. If a future file imports one, this test says so by name rather
    // than passing.
    //
    // PhosphorShell::registerQmlTypes() is the one that is easy to forget
    // and the reason several files here would otherwise fail for nothing:
    // PanelWindow, SystemClock and SystemUsage are C++ types the shell
    // registers into Phosphor.Shell at startup, not QML files in a module,
    // so the module being linked is not enough to resolve them.
    PhosphorShell::registerQmlTypes();
    PhosphorServiceSession::registerQmlTypes();
    PhosphorServiceSni::registerQmlTypes();
    PhosphorServiceIconTheme::registerQmlTypes();
    PhosphorServiceUPower::registerQmlTypes();
    PhosphorServiceMpris::registerQmlTypes();
    PhosphorServicePipeWire::registerQmlTypes();
    PhosphorServiceNetwork::registerQmlTypes();
    PhosphorServiceBluetooth::registerQmlTypes();
    PhosphorServiceBrightness::registerQmlTypes();
    PhosphorServiceNotifications::registerQmlTypes();
    PhosphorServicePolkit::registerQmlTypes();
    PhosphorShellFilePicker::registerQmlTypes();

    m_engine = std::make_unique<QQmlEngine>();

    const QStringList files = shippedFiles();
    for (const QString& sentinel : sentinels()) {
        QVERIFY2(files.contains(sentinel),
                 qPrintable(QStringLiteral("%1 was not collected; the enumeration is not seeing the shipped "
                                           "modules and this test is vacuous")
                                .arg(sentinel)));
    }
}

void TestShellQmlCompiles::everyShippedFileCompiles_data()
{
    QTest::addColumn<QString>("path");

    // One row per file, so a failure names the file rather than aborting
    // the whole sweep at the first bad one.
    const QStringList files = shippedFiles();
    for (const QString& path : files) {
        QTest::newRow(qPrintable(path.mid(QString::fromLatin1(kModuleRoot).size() + 1))) << path;
    }
}

void TestShellQmlCompiles::everyShippedFileCompiles()
{
    QFETCH(QString, path);

    QQmlComponent component(m_engine.get(), QUrl(QStringLiteral("qrc") + path));
    QVERIFY2(!component.isError(), qPrintable(component.errorString()));
}

void TestShellQmlCompiles::aBadPropertyAssignmentIsCaught()
{
    // The exact shape of the three bugs this file exists for, so the
    // detection itself is proven rather than assumed. If QML ever demotes
    // this to a warning, this case fails and the sweep above stops being
    // load-bearing without anyone noticing.
    QQmlComponent component(m_engine.get());
    component.setData("import QtQuick\nItem { thisPropertyDoesNotExist: 1 }\n",
                      QUrl(QStringLiteral("qrc:/badassignment.qml")));

    QVERIFY(component.isError());
    QVERIFY2(component.errorString().contains(QLatin1String("non-existent property")),
             qPrintable(component.errorString()));
}

void TestShellQmlCompiles::statsPagesHaveWorkingLiveBindings()
{
    // Unlike the compilation sweep, exercise the async snapshot, delegate
    // scopes, adaptive layouts and keyboard navigation in the real panel.
    QSignalSpy warnings(m_engine.get(), &QQmlEngine::warnings);
    QQmlComponent component(m_engine.get());
    component.setData("import Phosphor.Bar\nStatsPanel { width: 320; height: 420 }\n",
                      QUrl(QStringLiteral("qrc:/stats-runtime.qml")));
    std::unique_ptr<QObject> object(component.create());
    QVERIFY2(object, qPrintable(component.errorString()));
    auto* panel = qobject_cast<QQuickItem*>(object.get());
    QVERIFY(panel);
    QQuickWindow window;
    window.resize(320, 420);
    panel->setParentItem(window.contentItem());
    window.show();
    auto* service = m_engine->singletonInstance<PhosphorShell::SystemStats*>(QStringLiteral("Phosphor.Shell"),
                                                                             QStringLiteral("SystemStats"));
    QVERIFY(service);
    QTRY_VERIFY(service->revision() > 1);
    auto* scroller = panel->findChild<QQuickItem*>(QStringLiteral("statsScroll"));
    QVERIFY(scroller);
    // Each row opens in the same scroll area. A computer in CI can have no
    // graphics card and no drive, so those two have no row there.
    QVERIFY(panel->setProperty("page", QStringLiteral("overview")));
    const auto contentHeight = [scroller] {
        return scroller->property("contentHeight").toReal();
    };
    QTest::qWait(25);
    const qreal closedHeight = contentHeight();
    for (const auto& page : {QStringLiteral("cpu"), QStringLiteral("memory"), QStringLiteral("network")}) {
        QVERIFY(panel->setProperty("page", page));
        QTRY_VERIFY2(contentHeight() > closedHeight + 20, qPrintable(page));
    }
    QVERIFY(panel->setProperty("page", QStringLiteral("cpu")));
    auto* pause = namedItem(panel, QStringLiteral("statsPause"));
    QVERIFY(pause);
    QVERIFY(QMetaObject::invokeMethod(pause, "clicked"));
    QVERIFY(service->paused());
    QVERIFY(QMetaObject::invokeMethod(pause, "clicked"));
    QVERIFY(!service->paused());
    auto* store = PhosphorTheme::AppearanceStore::create(nullptr, nullptr);
    QVERIFY(store->beginPreview());
    // Three metrics are the most, so the page takes no other one.
    QVERIFY(store->setValue(QStringLiteral("statsMetrics"),
                            QVariantList{QStringLiteral("cpu"), QStringLiteral("gpu"), QStringLiteral("memory")}));
    panel->setProperty("page", QStringLiteral("customize"));
    QTest::qWait(25);
    QVERIFY(!scroller->isVisible());
    auto* style = namedItem(panel, QStringLiteral("statsStyle"));
    QVERIFY(style);
    for (const auto& value : {QStringLiteral("meters"), QStringLiteral("numbers"), QStringLiteral("traces")}) {
        QVERIFY(QMetaObject::invokeMethod(style, "picked", Q_ARG(QVariant, value)));
        QCOMPARE(store->values().value(QStringLiteral("statsStyle")).toString(), value);
        QCOMPARE(style->property("value").toString(), value);
    }
    auto* memory = namedItem(panel, QStringLiteral("statsMetric_memory"));
    auto* network = namedItem(panel, QStringLiteral("statsMetric_network"));
    QVERIFY(memory);
    QVERIFY(network);
    QVERIFY(!network->property("enabled").toBool());
    QVERIFY(QMetaObject::invokeMethod(memory, "clicked"));
    QCOMPARE(store->values().value(QStringLiteral("statsMetrics")).toList().size(), 2);
    QVERIFY(network->property("enabled").toBool());
    QVERIFY(QMetaObject::invokeMethod(network, "clicked"));
    QVERIFY(store->values().value(QStringLiteral("statsMetrics")).toList().contains(QStringLiteral("network")));
    QCOMPARE(store->values().value(QStringLiteral("statsMetrics")).toList().size(), 3);
    store->endPreview();
    QVERIFY(panel->setProperty("page", QStringLiteral("overview")));
    QSignalSpy closed(panel, SIGNAL(closeRequested()));
    panel->forceActiveFocus();
    QTest::keyClick(&window, Qt::Key_Escape);
    QCOMPARE(closed.size(), 1);
    panel->setParentItem(nullptr);
    QStringList messages;
    for (const auto& warning : warnings) {
        for (const auto& error : qvariant_cast<QList<QQmlError>>(warning.first()))
            messages.append(error.toString());
    }
    QVERIFY2(messages.isEmpty(), qPrintable(messages.join(QLatin1Char('\n'))));
}

void TestShellQmlCompiles::quickSettingsForwardsAppearanceFromForeignContext()
{
    PhosphorShellApp::ControlCenterController controller;
    QQmlEngine engine;
    auto* localized = new PhosphorControl::LocalizedContext(&engine);
    localized->setTranslationContext(QStringLiteral("phosphorshell"));
    engine.rootContext()->setContextObject(localized);
    engine.rootContext()->setContextProperty(QStringLiteral("ControlCenterRegistry"), &controller);
    engine.rootContext()->setContextProperty(QStringLiteral("NotificationRegistry"),
                                             QVariantMap{{QStringLiteral("doNotDisturb"), false},
                                                         {QStringLiteral("serverActive"), false},
                                                         {QStringLiteral("unreadCount"), 0}});
    engine.rootContext()->setContextProperty(
        QStringLiteral("QuickSettings"),
        QVariantMap{
            {QStringLiteral("nightLightEnabled"), false},
            {QStringLiteral("nightLightAvailable"), true},
            {QStringLiteral("nightLightRunning"), false},
            {QStringLiteral("nightLightInhibited"), false},
            {QStringLiteral("nightLightPaused"), false},
            {QStringLiteral("nightLightScheduleAvailable"), true},
            {QStringLiteral("nightLightTemperature"), 4500},
            {QStringLiteral("nightLightSchedule"), QStringLiteral("automatic")},
            {QStringLiteral("nightLightMorning"), QStringLiteral("06:00")},
            {QStringLiteral("nightLightEvening"), QStringLiteral("18:00")},
            {QStringLiteral("nightLightPending"), false},
            {QStringLiteral("nightLightNeedsLocation"), false},
            {QStringLiteral("nightLightError"), QString()},
            {QStringLiteral("powerAvailable"), true},
            {QStringLiteral("powerPending"), false},
            {QStringLiteral("powerProfile"), QStringLiteral("balanced")},
            {QStringLiteral("performanceDegraded"), QString()},
            {QStringLiteral("powerProfiles"), QStringList{QStringLiteral("balanced"), QStringLiteral("power-saver")}},
            {QStringLiteral("powerError"), QString()}});
    engine.rootContext()->setContextProperty(QStringLiteral("ColorMode"),
                                             QVariantMap{{QStringLiteral("mode"), QStringLiteral("dark")},
                                                         {QStringLiteral("effectiveDark"), true},
                                                         {QStringLiteral("systemAvailable"), true},
                                                         {QStringLiteral("systemKnown"), false},
                                                         {QStringLiteral("systemDark"), true},
                                                         {QStringLiteral("previewActive"), false},
                                                         {QStringLiteral("error"), QString()}});
    engine.rootContext()->setContextProperty(QStringLiteral("Airplane"),
                                             QVariantMap{{QStringLiteral("available"), true},
                                                         {QStringLiteral("enabled"), false},
                                                         {QStringLiteral("pending"), false},
                                                         {QStringLiteral("error"), QString()},
                                                         {QStringLiteral("restoreAvailable"), false},
                                                         {QStringLiteral("wifiAvailable"), true},
                                                         {QStringLiteral("wifiEnabled"), true},
                                                         {QStringLiteral("wifiHardwareEnabled"), true},
                                                         {QStringLiteral("wwanAvailable"), false},
                                                         {QStringLiteral("wwanEnabled"), false},
                                                         {QStringLiteral("wwanHardwareEnabled"), true},
                                                         {QStringLiteral("bluetoothAvailable"), true},
                                                         {QStringLiteral("bluetoothEnabled"), true}});
    PickerFixture picker;
    picker.insert(QStringLiteral("page"), QString());
    picker.insert(QStringLiteral("selectedScreen"), QString());
    engine.rootContext()->setContextProperty(QStringLiteral("PickerRegistry"), &picker);
    QSignalSpy requests(&controller, &PhosphorShellApp::ControlCenterController::panelRequested);
    QSignalSpy warnings(&engine, &QQmlEngine::warnings);
    const auto source = QFINDTESTDATA("../shell/QuickSettingsSurface.qml");
    QVERIFY(!source.isEmpty());
    QQmlComponent hostComponent(&engine);
    hostComponent.setData(
        R"(
        import QtQuick
        import "."
        Item {
            id: owner
            property string requestedPanel: ""
            property Component popup: Component { QuickSettingsSurface { tileIds: [] } }
            Connections {
                target: ControlCenterRegistry
                function onPanelRequested(panelId: string): void { owner.requestedPanel = panelId; }
            }
        }
    )",
        QUrl::fromLocalFile(QFileInfo(source).absolutePath() + QStringLiteral("/request-routing-test.qml")));
    std::unique_ptr<QObject> host(hostComponent.create());
    QVERIFY2(host, qPrintable(hostComponent.errorString()));
    auto* popup = host->property("popup").value<QQmlComponent*>();
    QVERIFY(popup);

    // Match LayerPopoutTransport, which intentionally does not use the
    // declaring component's context. The popup cannot access `owner` here.
    std::unique_ptr<QObject> content(popup->beginCreate(engine.rootContext()));
    popup->completeCreate();
    QVERIFY2(content, qPrintable(popup->errorString()));
    auto* item = qobject_cast<QQuickItem*>(content.get());
    QVERIFY(item);
    auto* appearance = namedItem(item, QStringLiteral("quickSettingsAppearance"));
    QVERIFY(appearance);
    QVERIFY(QMetaObject::invokeMethod(appearance, "clicked"));
    QCOMPARE(requests.size(), 1);
    QCOMPARE(requests.first().first().toString(), QStringLiteral("appearance"));
    QCOMPARE(host->property("requestedPanel").toString(), QStringLiteral("appearance"));
    QVERIFY(QMetaObject::invokeMethod(appearance, "clicked"));
    QCOMPARE(requests.size(), 2);
    // Exercise the shipped component factories in the same foreign context,
    // including links that cross service pages and enter Appearance.
    for (const auto& id : {QStringLiteral("microphone"), QStringLiteral("nightlight"), QStringLiteral("power"),
                           QStringLiteral("airplane"), QStringLiteral("darkmode"), QStringLiteral("wallpaper"),
                           QStringLiteral("battery")}) {
        QVariant opened;
        QVERIFY(
            QMetaObject::invokeMethod(content.get(), "openPanel", Q_RETURN_ARG(QVariant, opened), Q_ARG(QVariant, id)));
        QVERIFY(opened.toBool());
        QCOMPARE(content->property("detailPanelId").toString(), id);
        auto* loader = namedItem(item, QStringLiteral("quickDetailLoader"));
        QVERIFY(loader);
        auto* panel = loader->property("item").value<QObject*>();
        QVERIFY(panel);
        if (id == QLatin1String("wallpaper")) {
            // The user has chosen no picture, so the page shows the one of the shell.
            const QUrl picture = panel->property("defaultImage").toUrl();
            QVERIFY2(QFileInfo::exists(picture.toLocalFile()), qPrintable(picture.toString()));
        }
        if (id == QLatin1String("microphone"))
            QCOMPARE(panel->property("tab").toString(), QStringLiteral("input"));
        if (id == QLatin1String("darkmode") || id == QLatin1String("wallpaper")) {
            const auto page = id == QLatin1String("darkmode") ? QStringLiteral("style") : QStringLiteral("wallpaper");
            QVERIFY(QMetaObject::invokeMethod(panel, "appearanceRequested", Q_ARG(QString, page)));
            QCOMPARE(picker.value(QStringLiteral("page")).toString(), page);
            QCOMPARE(requests.last().first().toString(), QStringLiteral("appearance"));
        }
        if (id == QLatin1String("battery")) {
            QVERIFY(QMetaObject::invokeMethod(panel, "panelRequested", Q_ARG(QString, QStringLiteral("power"))));
            QCOMPARE(content->property("detailPanelId").toString(), QStringLiteral("power"));
            panel = loader->property("item").value<QObject*>();
            QVERIFY(panel);
        }
        QVERIFY(QMetaObject::invokeMethod(panel, "backRequested"));
        QVERIFY(content->property("detailPanelId").toString().isEmpty());
    }

    std::unique_ptr<QObject> direct(popup->beginCreate(engine.rootContext()));
    popup->setInitialProperties(direct.get(), {{QStringLiteral("initialPanel"), QStringLiteral("power")}});
    popup->completeCreate();
    QVERIFY2(direct, qPrintable(popup->errorString()));
    QCOMPARE(direct->property("detailPanelId").toString(), QStringLiteral("power"));

    // The surface says which services are there.
    QVERIFY(direct->property("airplaneAvailable").toBool());
    QVERIFY(direct->property("powerAvailable").toBool());
    for (const auto& name : {QStringLiteral("Airplane"), QStringLiteral("QuickSettings")}) {
        auto service = engine.rootContext()->contextProperty(name).toMap();
        service.insert(QStringLiteral("available"), false);
        service.insert(QStringLiteral("powerAvailable"), false);
        engine.rootContext()->setContextProperty(name, service);
    }
    std::unique_ptr<QObject> without(popup->beginCreate(engine.rootContext()));
    popup->completeCreate();
    QVERIFY2(without, qPrintable(popup->errorString()));
    QVERIFY(!without->property("airplaneAvailable").toBool());
    QVERIFY(!without->property("powerAvailable").toBool());

    QStringList messages;
    for (const auto& warning : warnings)
        for (const auto& error : qvariant_cast<QList<QQmlError>>(warning.first()))
            messages.append(error.toString());
    QVERIFY2(messages.isEmpty(), qPrintable(messages.join(QLatin1Char('\n'))));
}

void TestShellQmlCompiles::detailPanelsForwardReturnFromForeignContext()
{
    // LayerPopoutTransport creates these detail panels against the engine
    // root context. Their handlers must use the registry bridge, never an
    // id from shell.qml, or Back silently dies with a ReferenceError.
    PhosphorShellApp::ControlCenterController controller;
    QQmlEngine engine;
    auto* localized = new PhosphorControl::LocalizedContext(&engine);
    localized->setTranslationContext(QStringLiteral("phosphorshell"));
    engine.rootContext()->setContextObject(localized);
    engine.rootContext()->setContextProperty(QStringLiteral("ControlCenterRegistry"), &controller);
    QSignalSpy requests(&controller, &PhosphorShellApp::ControlCenterController::controlCenterRequested);
    QSignalSpy warnings(&engine, &QQmlEngine::warnings);
    QQmlComponent hostComponent(&engine);
    hostComponent.setData(
        R"(
        import QtQuick
        Item {
            property Component network: Component {
                QtObject { signal backRequested; onBackRequested: ControlCenterRegistry.requestControlCenter("network") }
            }
            property Component bluetooth: Component {
                QtObject { signal backRequested; onBackRequested: ControlCenterRegistry.requestControlCenter("bluetooth") }
            }
            property Component audio: Component {
                QtObject { signal backRequested; onBackRequested: ControlCenterRegistry.requestControlCenter("audio") }
            }
            property Component battery: Component {
                QtObject { signal backRequested; onBackRequested: ControlCenterRegistry.requestControlCenter("battery") }
            }
            property Component stats: Component {
                QtObject { signal networkSettingsRequested; onNetworkSettingsRequested: ControlCenterRegistry.requestControlCenter("systemmetrics") }
            }
        }
        )",
        QUrl(QStringLiteral("qrc:/detail-routing-test.qml")));
    std::unique_ptr<QObject> host(hostComponent.create());
    QVERIFY2(host, qPrintable(hostComponent.errorString()));

    const auto shellPath = QFINDTESTDATA("../shell/shell.qml");
    QVERIFY(!shellPath.isEmpty());
    QFile shellFile(shellPath);
    QVERIFY(shellFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const auto shellSource = shellFile.readAll();
    QCOMPARE(shellSource.count("root.toggleControlCenter(root._lastPanelSource)"), 1);
    for (const auto& panelId : {QByteArray("network"), QByteArray("bluetooth"), QByteArray("audio"),
                                QByteArray("battery"), QByteArray("systemmetrics")}) {
        QByteArray needle("ControlCenterRegistry.requestControlCenter(\"");
        needle += panelId;
        needle += QByteArray("\")");
        QCOMPARE(shellSource.count(needle), 1);
    }

    const auto make = [&host](const char* propertyName) {
        auto* component = host->property(propertyName).value<QQmlComponent*>();
        auto object = std::unique_ptr<QObject>(component->beginCreate(component->engine()->rootContext()));
        component->completeCreate();
        return object;
    };
    const auto invoke = [&requests](QObject* object, const char* signal, const QString& panelId) {
        QVERIFY(object);
        QVERIFY(QMetaObject::invokeMethod(object, signal));
        QCOMPARE(requests.size(), 1);
        QCOMPARE(requests.last().first().toString(), panelId);
    };

    // Keep each object alive until its signal has been delivered, and reset
    // the spy so one broken route cannot make the next one look healthy.
    auto battery = make("battery");
    invoke(battery.get(), "backRequested", QStringLiteral("battery"));
    requests.clear();
    auto network = make("network");
    invoke(network.get(), "backRequested", QStringLiteral("network"));
    requests.clear();
    auto bluetooth = make("bluetooth");
    invoke(bluetooth.get(), "backRequested", QStringLiteral("bluetooth"));
    requests.clear();
    auto audio = make("audio");
    invoke(audio.get(), "backRequested", QStringLiteral("audio"));
    requests.clear();
    auto stats = make("stats");
    invoke(stats.get(), "networkSettingsRequested", QStringLiteral("systemmetrics"));

    QStringList messages;
    for (const auto& warning : warnings)
        for (const auto& error : qvariant_cast<QList<QQmlError>>(warning.first()))
            messages.append(error.toString());
    QVERIFY2(messages.isEmpty(), qPrintable(messages.join(QLatin1Char('\n'))));
}

// PickerRegistry for AppearanceIpc.qml: what the commands call.
class FakePicker : public QObject
{
    Q_OBJECT
public:
    int applied = 0;
    int discarded = 0;
    Q_INVOKABLE bool show()
    {
        return true;
    }
    Q_INVOKABLE bool apply(bool close)
    {
        applied += close ? 1 : 100;
        return true;
    }
    Q_INVOKABLE void discard()
    {
        ++discarded;
    }
};

// ColorMode for AppearanceIpc.qml.
class FakeColorMode : public QObject
{
    Q_OBJECT
public:
    QStringList modes;
    Q_INVOKABLE bool setMode(const QString& mode)
    {
        modes.append(mode);
        return mode != QLatin1String("system");
    }
};

// The target `appearance` of the shell socket, through real calls: its
// commands still work, and get() and the event `changed` give the appearance
// that the process publishes, as the appearance socket does.
void TestShellQmlCompiles::theAppearanceTargetGivesThePublishedAppearance()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    PhosphorIpc::IpcRouter router;
    QVERIFY(router.start(dir.filePath(QStringLiteral("shell.sock"))));
    PhosphorShellApp::AppearancePublisher publisher;
    PhosphorShellApp::AppearanceSnapshot first;
    first.dark = false;
    first.focusStop = 1;
    first.roles.insert(QStringLiteral("primary"), QColor(0x33, 0x66, 0x99));
    publisher.publish(first);
    PhosphorShellApp::AppearanceIpcTarget published(&publisher);
    FakePicker picker;
    FakeColorMode colorMode;

    QQmlEngine engine;
    PhosphorIpc::IpcEngine::install(&engine, &router);
    engine.rootContext()->setContextProperty(QStringLiteral("PublishedAppearance"), &published);
    engine.rootContext()->setContextProperty(QStringLiteral("PickerRegistry"), &picker);
    engine.rootContext()->setContextProperty(QStringLiteral("ColorMode"), &colorMode);
    QSignalSpy warnings(&engine, &QQmlEngine::warnings);
    const auto source = QFINDTESTDATA("../shell/AppearanceIpc.qml");
    QVERIFY(!source.isEmpty());
    QQmlComponent component(&engine, QUrl::fromLocalFile(source));
    std::unique_ptr<QObject> target(component.create());
    QVERIFY2(target, qPrintable(component.errorString()));
    QCOMPARE(router.listTargets(), QStringList{QStringLiteral("appearance")});

    PhosphorIpc::IpcClient client;
    QList<QJsonObject> events;
    connect(&client, &PhosphorIpc::IpcClient::eventReceived, &client,
            [&events](qint64, const QString&, const QString& name, const QJsonArray& arguments) {
                if (name == QLatin1String("changed"))
                    events.append(arguments.at(0).toObject());
            });
    client.connectToServer(router.socketPath());
    const auto call = [&client](const QString& fn, const QJsonArray& arguments) {
        std::optional<PhosphorIpc::IpcReply> reply;
        client.call(QStringLiteral("appearance"), fn, arguments, [&reply](const PhosphorIpc::IpcReply& r) {
            reply = r;
        });
        const bool answered = QTest::qWaitFor([&reply] {
            return reply.has_value();
        });
        return answered ? *reply : PhosphorIpc::IpcReply{{}, QStringLiteral("NO_ANSWER"), {}, {}, true};
    };
    std::optional<PhosphorIpc::IpcReply> subscribed;
    client.subscribe(QStringLiteral("appearance"), QStringLiteral("changed"),
                     [&subscribed](const PhosphorIpc::IpcReply& r) {
                         subscribed = r;
                     });
    QTRY_VERIFY(subscribed.has_value());
    QVERIFY2(!subscribed->isError(), qPrintable(subscribed->errorMessage));

    // get(): the wire form of what the process publishes.
    auto reply = call(QStringLiteral("get"), {});
    QVERIFY2(!reply.isError(), qPrintable(reply.errorMessage));
    QCOMPARE(reply.result.toObject(), PhosphorShellApp::Appearance::toJson(first));
    QCOMPARE(
        reply.result.toObject().value(QStringLiteral("roles")).toObject().value(QStringLiteral("primary")).toString(),
        QStringLiteral("#ff336699"));

    // A change: one event with the same object.
    auto second = first;
    second.dark = true;
    publisher.publish(second);
    QTRY_COMPARE(events.size(), 1);
    QCOMPARE(events.at(0), PhosphorShellApp::Appearance::toJson(second));
    QCOMPARE(call(QStringLiteral("get"), {}).result.toObject(), events.at(0));

    // The withdrawal: an empty object.
    publisher.withdraw();
    QTRY_COMPARE(events.size(), 2);
    QVERIFY(events.at(1).isEmpty());
    QVERIFY(call(QStringLiteral("get"), {}).result.toObject().isEmpty());

    // A command of the target, beside them.
    auto* store = engine.singletonInstance<PhosphorTheme::AppearanceStore*>("Phosphor.Theme", "AppearanceStore");
    QVERIFY(store);
    const bool motion = store->values().value(QStringLiteral("motion")).toBool();
    reply = call(QStringLiteral("motion"), {!motion});
    QVERIFY2(!reply.isError(), qPrintable(reply.errorMessage));
    QCOMPARE(store->values().value(QStringLiteral("motion")).toBool(), !motion);
    QVERIFY(store->setValue(QStringLiteral("motion"), motion));

    // The palette and the wallpaper, and the two ends of a preview.
    const QString palette = store->values().value(QStringLiteral("palette")).toString();
    QCOMPARE(call(QStringLiteral("palette"), {QStringLiteral("ember")}).result.toBool(), true);
    QCOMPARE(store->values().value(QStringLiteral("palette")).toString(), QStringLiteral("ember"));
    QCOMPARE(call(QStringLiteral("palette"), {QStringLiteral("no such palette")}).result.toBool(), false);
    QVERIFY(store->setValue(QStringLiteral("palette"), palette));
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(Qt::darkCyan);
    const QString picture = dir.filePath(QStringLiteral("picture.png"));
    QVERIFY(image.save(picture));
    QCOMPARE(call(QStringLiteral("wallpaper"), {picture}).result.toBool(), true);
    QCOMPARE(store->values()
                 .value(QStringLiteral("wallpapers"))
                 .toMap()
                 .value(QString())
                 .toMap()
                 .value(QStringLiteral("path")),
             QVariant(picture));
    QCOMPARE(call(QStringLiteral("wallpaper"), {dir.filePath(QStringLiteral("absent.png"))}).result.toBool(), false);
    // A relative path: the shell does not know the working directory of the caller.
    reply = call(QStringLiteral("wallpaper"), {QStringLiteral("picture.png")});
    QVERIFY(reply.isError());
    QVERIFY2(reply.errorMessage.contains(QLatin1String("absolute")), qPrintable(reply.errorMessage));
    QVERIFY(store->setValue(QStringLiteral("wallpapers"), QVariantMap{}));
    QCOMPARE(call(QStringLiteral("colorMode"), {QStringLiteral("light")}).result.toBool(), true);
    QCOMPARE(call(QStringLiteral("colorMode"), {QStringLiteral("system")}).result.toBool(), false);
    QCOMPARE(colorMode.modes, (QStringList{QStringLiteral("light"), QStringLiteral("system")}));
    QCOMPARE(call(QStringLiteral("apply"), {}).result.toBool(), true);
    QCOMPARE(picker.applied, 1);
    QVERIFY(!call(QStringLiteral("discard"), {}).isError());
    QCOMPARE(picker.discarded, 1);

    QStringList messages;
    for (const auto& warning : warnings)
        for (const auto& error : qvariant_cast<QList<QQmlError>>(warning.first()))
            messages.append(error.toString());
    QVERIFY2(messages.isEmpty(), qPrintable(messages.join(QLatin1Char('\n'))));
}

void TestShellQmlCompiles::filePickerSurfaceCompiles()
{
    QQmlEngine engine;
    FakePopoutController popouts(&engine);
    PhosphorShellApp::FileChooserPortal portal{QDBusConnection(QString{}), QString{}};
    engine.rootContext()->setContextProperty(QStringLiteral("Popouts"), &popouts);
    engine.rootContext()->setContextProperty(QStringLiteral("FileChooserRegistry"), &portal);

    QSignalSpy warnings(&engine, &QQmlEngine::warnings);
    const auto source = QFINDTESTDATA("../shell/FilePickerSurface.qml");
    QVERIFY(!source.isEmpty());
    QQmlComponent component(&engine, QUrl::fromLocalFile(source));
    QVERIFY2(!component.isError(), qPrintable(component.errorString()));

    std::unique_ptr<QObject> surface(component.create());
    QVERIFY2(surface, qPrintable(component.errorString()));

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    QFile notes(tempDir.filePath(QStringLiteral("notes.txt")));
    QVERIFY(notes.open(QIODevice::WriteOnly));
    notes.write("hello");
    notes.close();

    // Opening an interactive save dialog opens the modal in a foreign context with frozen props.
    QVERIFY(portal.openInteractive(QStringLiteral("save"), tempDir.path(), QStringLiteral("Save copy"), false,
                                   QStringLiteral("notes.txt")));
    QTRY_VERIFY(popouts.content() != nullptr);
    const QVariantMap props = popouts.lastSpec().value(QStringLiteral("props")).toMap();
    QCOMPARE(props.value(QStringLiteral("mode")).toString(), QStringLiteral("save"));
    QCOMPARE(props.value(QStringLiteral("title")).toString(), QStringLiteral("Save copy"));
    QCOMPARE(props.value(QStringLiteral("fileName")).toString(), QStringLiteral("notes.txt"));

    // Escape inside the mounted FilePicker cancels the request and closes the popout.
    auto* picker = qobject_cast<QQuickItem*>(popouts.content());
    QVERIFY(picker);
    QQuickWindow window;
    window.resize(900, 620);
    picker->setParentItem(window.contentItem());
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    picker->forceActiveFocus();
    QTest::keyClick(&window, Qt::Key_Escape);
    QTRY_VERIFY(!portal.isActive());
    QCOMPARE(portal.lastOutcome(), QStringLiteral("canceled"));
    QVERIFY(popouts.closedHandles().contains(popouts.lastHandle()));

    // Unexpected external popout teardown aborts (response 2 / "closed") rather than canceling.
    QVERIFY(portal.openInteractive(QStringLiteral("open"), tempDir.path(), QStringLiteral("Open file"), false, {}));
    QTRY_VERIFY(popouts.content() != nullptr);
    const QString secondHandle = popouts.lastHandle();
    popouts.emitExternalClose(QStringLiteral("filepicker"), secondHandle);
    QVERIFY(!portal.isActive());
    QCOMPARE(portal.lastOutcome(), QStringLiteral("closed"));

    // Locking the session aborts any active picker session via abortAll().
    QVERIFY(portal.openInteractive(QStringLiteral("folder"), tempDir.path(), QStringLiteral("Pick folder"), false, {}));
    QTRY_VERIFY(popouts.content() != nullptr);
    QVERIFY(surface->setProperty("locked", true));
    QVERIFY(!portal.isActive());
    QCOMPARE(portal.lastOutcome(), QStringLiteral("closed"));

    surface.reset();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    QStringList messages;
    for (const auto& warning : warnings) {
        for (const auto& error : qvariant_cast<QList<QQmlError>>(warning.first())) {
            messages.append(error.toString());
        }
    }
    QVERIFY2(messages.isEmpty(), qPrintable(messages.join(QLatin1Char('\n'))));
}

void TestShellQmlCompiles::globalShortcutsSurfaceCompiles()
{
    QQmlEngine engine;
    FakePopoutController popouts(&engine);
    PhosphorIpc::IpcRouter ipcRouter;
    PhosphorIpc::IpcEngine::install(&engine, &ipcRouter);

    // Lightweight QML stub matching GlobalShortcutsPortal's QML contract so
    // GlobalShortcutsSurface + GlobalShortcutsDialog compile and run headless
    // without needing a dbus-daemon in this QML compile test.
    QQmlComponent stubComp(&engine);
    stubComp.setData(
        R"(
        import QtQuick
        QtObject {
            id: reg
            property bool configureOpen: false
            property bool configureSaving: false
            property string configureSessionHandle: "/org/freedesktop/portal/desktop/session/test/s1"
            property string configureAppId: "org.example.Voice"
            property string configureParentWindow: ""
            property var configureShortcuts: [
                {
                    "id": "push_to_talk",
                    "description": "Push to talk",
                    "trigger": "CTRL+ALT+p",
                    "triggerDescription": "Ctrl+Alt+P",
                    "originalTrigger": "CTRL+ALT+p",
                    "modified": false,
                    "conflict": false,
                    "conflictWith": ""
                },
                {
                    "id": "toggle_mute",
                    "description": "Toggle mute",
                    "trigger": "",
                    "triggerDescription": "",
                    "originalTrigger": "",
                    "modified": false,
                    "conflict": false,
                    "conflictWith": ""
                }
            ]
            property string configureError: ""
            property bool configureHasConflicts: false
            property bool configureHasChanges: false
            property int saveCount: 0
            property int cancelCount: 0
            property var clearedIds: []
            property var resetIds: []
            property var capturedCalls: []

            signal configureStateChanged
            signal configureFocusRequested

            function _cloneWith(id: string, trigger: string, desc: string, modified: bool): void {
                const next = [];
                for (let i = 0; i < configureShortcuts.length; ++i) {
                    const row = configureShortcuts[i];
                    if (row.id === id) {
                        next.push({
                            "id": row.id,
                            "description": row.description,
                            "trigger": trigger,
                            "triggerDescription": desc,
                            "originalTrigger": row.originalTrigger,
                            "modified": modified,
                            "conflict": false,
                            "conflictWith": ""
                        });
                    } else {
                        next.push({
                            "id": row.id,
                            "description": row.description,
                            "trigger": row.trigger,
                            "triggerDescription": row.triggerDescription,
                            "originalTrigger": row.originalTrigger,
                            "modified": row.modified,
                            "conflict": row.conflict,
                            "conflictWith": row.conflictWith
                        });
                    }
                }
                configureShortcuts = next;
            }
            function open(): void {
                configureSessionHandle = "/org/freedesktop/portal/desktop/session/test/s1";
                configureAppId = "org.example.Voice";
                configureOpen = true;
                configureStateChanged();
            }
            function isModifierKey(qtKey: int): bool {
                return qtKey === Qt.Key_Control || qtKey === Qt.Key_Shift || qtKey === Qt.Key_Alt || qtKey === Qt.Key_Meta;
            }
            function setConfigureShortcutTrigger(id: string, trigger: string): bool {
                if (trigger === "")
                    clearedIds = clearedIds.concat([id]);
                _cloneWith(id, trigger, trigger, true);
                return true;
            }
            function captureConfigureShortcutKey(id: string, qtKey: int, qtMods: int): bool {
                capturedCalls = capturedCalls.concat([{ "id": id, "key": qtKey, "mods": qtMods }]);
                _cloneWith(id, "CTRL+SHIFT+m", "Ctrl+Shift+M", true);
                return true;
            }
            function resetConfigureShortcut(id: string): bool {
                resetIds = resetIds.concat([id]);
                for (let i = 0; i < configureShortcuts.length; ++i) {
                    if (configureShortcuts[i].id === id) {
                        _cloneWith(id, configureShortcuts[i].originalTrigger, configureShortcuts[i].originalTrigger, false);
                        break;
                    }
                }
                return true;
            }
            function commitConfigure(): bool {
                saveCount += 1;
                configureOpen = false;
                configureSessionHandle = "";
                configureAppId = "";
                configureShortcuts = [];
                configureStateChanged();
                return true;
            }
            function cancelConfigure(): void {
                cancelCount += 1;
                configureOpen = false;
                configureSessionHandle = "";
                configureAppId = "";
                configureShortcuts = [];
                configureStateChanged();
            }
            function status(): var {
                return { "version": 2, "configureOpen": configureOpen };
            }
        }
        )",
        QUrl(QStringLiteral("qrc:/gs-registry-stub.qml")));
    std::unique_ptr<QObject> registry(stubComp.create());
    QVERIFY2(registry, qPrintable(stubComp.errorString()));
    // Assign a real C++ QVariantList (like GlobalShortcutsPortal::configureShortcuts())
    // so bindings that check `shortcuts.length` are verified against Qt's QVariantList wrapper.
    registry->setProperty("configureShortcuts",
                          QVariantList{
                              QVariantMap{
                                  {QStringLiteral("id"), QStringLiteral("push_to_talk")},
                                  {QStringLiteral("description"), QStringLiteral("Push to talk")},
                                  {QStringLiteral("trigger"), QStringLiteral("CTRL+ALT+p")},
                                  {QStringLiteral("triggerDescription"), QStringLiteral("Ctrl+Alt+P")},
                                  {QStringLiteral("originalTrigger"), QStringLiteral("CTRL+ALT+p")},
                                  {QStringLiteral("modified"), false},
                                  {QStringLiteral("conflict"), false},
                                  {QStringLiteral("conflictWith"), QString()},
                              },
                              QVariantMap{
                                  {QStringLiteral("id"), QStringLiteral("toggle_mute")},
                                  {QStringLiteral("description"), QStringLiteral("Toggle mute")},
                                  {QStringLiteral("trigger"), QString()},
                                  {QStringLiteral("triggerDescription"), QString()},
                                  {QStringLiteral("originalTrigger"), QString()},
                                  {QStringLiteral("modified"), false},
                                  {QStringLiteral("conflict"), false},
                                  {QStringLiteral("conflictWith"), QString()},
                              },
                          });

    engine.rootContext()->setContextProperty(QStringLiteral("Popouts"), &popouts);
    engine.rootContext()->setContextProperty(QStringLiteral("GlobalShortcutsRegistry"), registry.get());

    QSignalSpy warnings(&engine, &QQmlEngine::warnings);
    const auto source = QFINDTESTDATA("../shell/GlobalShortcutsSurface.qml");
    QVERIFY(!source.isEmpty());
    QQmlComponent component(&engine, QUrl::fromLocalFile(source));
    QVERIFY2(!component.isError(), qPrintable(component.errorString()));

    std::unique_ptr<QObject> surface(component.create());
    QVERIFY2(surface, qPrintable(component.errorString()));

    // Opening configure state mounts GlobalShortcutsDialog in a modal popout.
    QVERIFY(QMetaObject::invokeMethod(registry.get(), "open"));
    QTRY_VERIFY(popouts.content() != nullptr);
    auto* dialog = qobject_cast<QQuickItem*>(popouts.content());
    QVERIFY(dialog);

    QQuickWindow window;
    window.resize(700, 620);
    dialog->setParentItem(window.contentItem());
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    // Clicking / pressing Enter on a shortcut recorder starts capture; Escape cancels capture
    // without closing the dialog.
    auto* recorder = namedItem(dialog, QStringLiteral("recordShortcut_toggle_mute"));
    QVERIFY(recorder);
    recorder->forceActiveFocus();
    QTest::keyClick(&window, Qt::Key_Return);
    QCOMPARE(dialog->property("capturingId").toString(), QStringLiteral("toggle_mute"));
    QTest::keyClick(&window, Qt::Key_Escape);
    QCOMPARE(dialog->property("capturingId").toString(), QString());
    QCOMPARE(registry->property("configureOpen").toBool(), true);

    // Capturing a modifier+key invokes captureConfigureShortcutKey, replaces the
    // configureShortcuts model (recreating Repeater delegates), exits capture mode,
    // and restores focus to the recreated row recorder via Qt.callLater.
    QTest::keyClick(&window, Qt::Key_Space);
    QCOMPARE(dialog->property("capturingId").toString(), QStringLiteral("toggle_mute"));
    QTest::keyClick(&window, Qt::Key_M, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(dialog->property("capturingId").toString(), QString());
    QCOMPARE(registry->property("capturedCalls").toList().size(), 1);
    QTRY_VERIFY([&]() {
        auto* recreated = namedItem(dialog, QStringLiteral("recordShortcut_toggle_mute"));
        return recreated != nullptr && recreated->hasActiveFocus();
    }());

    // Pressing Return on the focused Reset button resets the modified shortcut.
    auto* resetBtn = namedItem(dialog, QStringLiteral("resetShortcut_toggle_mute"));
    QVERIFY(resetBtn);
    QVERIFY(resetBtn->isVisible());
    resetBtn->forceActiveFocus();
    QTest::keyClick(&window, Qt::Key_Return);
    QCOMPARE(registry->property("resetIds").toList().size(), 1);
    QTRY_VERIFY([&]() {
        auto* recreated = namedItem(dialog, QStringLiteral("recordShortcut_toggle_mute"));
        return recreated != nullptr && recreated->hasActiveFocus();
    }());

    // Backspace during capture clears the shortcut, and focus restores after model update.
    QTest::keyClick(&window, Qt::Key_Return);
    QCOMPARE(dialog->property("capturingId").toString(), QStringLiteral("toggle_mute"));
    QTest::keyClick(&window, Qt::Key_Backspace);
    QCOMPARE(dialog->property("capturingId").toString(), QString());
    QCOMPARE(registry->property("clearedIds").toList().size(), 1);
    QTRY_VERIFY([&]() {
        auto* recreated = namedItem(dialog, QStringLiteral("recordShortcut_toggle_mute"));
        return recreated != nullptr && recreated->hasActiveFocus();
    }());

    // Pressing Escape outside capture cancels and closes the dialog, while keeping
    // the dialog's displayed appId and shortcuts frozen during popout close fade-out.
    QPointer<QQuickItem> dialogGuard(dialog);
    popouts.setDeferDelete(true);
    QTest::keyClick(&window, Qt::Key_Escape);
    QTRY_COMPARE(registry->property("configureOpen").toBool(), false);
    QCOMPARE(registry->property("cancelCount").toInt(), 1);
    QVERIFY(dialogGuard);
    QCOMPARE(dialogGuard->property("appId").toString(), QStringLiteral("org.example.Voice"));
    const QVariant rawShortcuts = dialogGuard->property("shortcuts");
    const QVariantList frozenShortcuts = rawShortcuts.canConvert<QJSValue>()
        ? rawShortcuts.value<QJSValue>().toVariant().toList()
        : rawShortcuts.toList();
    QCOMPARE(frozenShortcuts.size(), 2);
    popouts.setDeferDelete(false);
    popouts.finishDeferredClose();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    // Locking the session closes an open dialog via cancelConfigure().
    QVERIFY(QMetaObject::invokeMethod(registry.get(), "open"));
    QTRY_VERIFY(popouts.content() != nullptr);
    QVERIFY(surface->setProperty("locked", true));
    QCOMPARE(registry->property("configureOpen").toBool(), false);
    QCOMPARE(registry->property("cancelCount").toInt(), 2);

    surface.reset();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    QStringList messages;
    for (const auto& warning : warnings) {
        for (const auto& error : qvariant_cast<QList<QQmlError>>(warning.first())) {
            messages.append(error.toString());
        }
    }
    QVERIFY2(messages.isEmpty(), qPrintable(messages.join(QLatin1Char('\n'))));
}

void TestShellQmlCompiles::notificationRulesSurfaceAndPanel()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString rulesPath = tempDir.filePath(QStringLiteral("notification-rules.json"));

    PhosphorShellNotifications::NotificationRulesModel rules;
    rules.setStateFilePath(rulesPath);
    QVERIFY(rules.addRule(QStringLiteral("org.example.silent"), QStringLiteral("Silent App"), true, -1));
    QVERIFY(rules.addRule(QStringLiteral("org.example.fast"), QStringLiteral("Fast App"), false, 3000));
    QVERIFY(rules.addRule(QStringLiteral("org.example.stay"), QStringLiteral("Stay App"), false, 0));

    PhosphorIpc::IpcRouter ipcRouter;
    PhosphorShellApp::ToastController toastController;
    QQmlEngine engine;
    PhosphorIpc::IpcEngine::install(&engine, &ipcRouter);

    // Minimal NotificationRegistry stand-in tracking expiry pause calls.
    QQmlComponent notifStubComp(&engine);
    notifStubComp.setData(kNotificationRegistryStub, QUrl(QStringLiteral("qrc:/notif-stub.qml")));
    std::unique_ptr<QObject> notifStub(notifStubComp.create());
    QVERIFY2(notifStub, qPrintable(notifStubComp.errorString()));

    engine.rootContext()->setContextProperty(QStringLiteral("NotificationRegistry"), notifStub.get());
    engine.rootContext()->setContextProperty(QStringLiteral("NotificationRulesRegistry"), &rules);
    engine.rootContext()->setContextProperty(QStringLiteral("ToastRegistry"), &toastController);

    QSignalSpy warnings(&engine, &QQmlEngine::warnings);

    // 1. Exercise NotificationSurfaces.qml with real NotificationRulesModel + ToastController.
    const auto surfaceSource = QFINDTESTDATA("../shell/NotificationSurfaces.qml");
    QVERIFY(!surfaceSource.isEmpty());
    QQmlComponent surfaceComp(&engine, QUrl::fromLocalFile(surfaceSource));
    QVERIFY2(!surfaceComp.isError(), qPrintable(surfaceComp.errorString()));
    std::unique_ptr<QObject> surface(surfaceComp.create());
    QVERIFY2(surface, qPrintable(surfaceComp.errorString()));
    QVERIFY(surface->setProperty("rules", QVariant::fromValue(&rules)));
    QCOMPARE(toastController.hostCount(), 1);

    QSignalSpy flashSpy(surface.get(), SIGNAL(toastFlashRequested(QVariant, int)));
    QSignalSpy updateSpy(surface.get(), SIGNAL(toastUpdateRequested(QVariant, int)));

    // Suppressed app drops popup without flashing.
    const int suppressedId =
        toastController.show({{QStringLiteral("id"), 10},
                              {QStringLiteral("desktopEntry"), QStringLiteral("org.example.silent")},
                              {QStringLiteral("appName"), QStringLiteral("Silent App")},
                              {QStringLiteral("summary"), QStringLiteral("Quiet")}});
    QCOMPARE(suppressedId, -1);
    QCOMPARE(flashSpy.count(), 0);

    // The rule of the user is stronger than an app that marks each notification
    // as critical, with do not disturb and without it.
    for (const bool quiet : {false, true}) {
        QVERIFY(notifStub->setProperty("doNotDisturb", quiet));
        const QVariantMap critical{{QStringLiteral("id"), 15},
                                   {QStringLiteral("desktopEntry"), QStringLiteral("org.example.silent")},
                                   {QStringLiteral("appName"), QStringLiteral("Silent App")},
                                   {QStringLiteral("urgency"), 2}};
        QCOMPARE(toastController.show(critical), -1);
        toastController.update(critical);
        QCoreApplication::processEvents();
        QCOMPARE(flashSpy.count(), 0);
        // One that comes on the lock screen does not show after it.
        QVERIFY(surface->setProperty("locked", true));
        QCOMPARE(toastController.show(critical), -1);
        toastController.update(critical);
        QVERIFY(surface->setProperty("locked", false));
        QCoreApplication::processEvents();
        QCOMPARE(flashSpy.count(), 0);
    }
    QVERIFY(notifStub->setProperty("doNotDisturb", false));

    // Custom 3 s timeout flashes with 3000 ms and pauses server auto-expiry.
    const int fastId = toastController.show({{QStringLiteral("id"), 11},
                                             {QStringLiteral("desktopEntry"), QStringLiteral("org.example.fast")},
                                             {QStringLiteral("appName"), QStringLiteral("Fast App")},
                                             {QStringLiteral("summary"), QStringLiteral("Fast")}});
    QCOMPARE(fastId, 11);
    QCOMPARE(flashSpy.count(), 1);
    QCOMPARE(flashSpy.last().at(1).toInt(), 3000);
    QVERIFY(surface->setProperty("toastOpen", true));
    QVERIFY(surface->setProperty("toastOpen", false));

    // Stay (0) flashes with 0 ms and pauses server auto-expiry.
    const int stayId = toastController.show({{QStringLiteral("id"), 12},
                                             {QStringLiteral("desktopEntry"), QStringLiteral("org.example.stay")},
                                             {QStringLiteral("appName"), QStringLiteral("Stay App")},
                                             {QStringLiteral("summary"), QStringLiteral("Stay")}});
    QCOMPARE(stayId, 12);
    QCOMPARE(flashSpy.count(), 2);
    QCOMPARE(flashSpy.last().at(1).toInt(), 0);

    // Unmatched app uses default (-1) and releases the prior paused toast.
    const int otherId = toastController.show({{QStringLiteral("id"), 13},
                                              {QStringLiteral("desktopEntry"), QStringLiteral("org.example.other")},
                                              {QStringLiteral("appName"), QStringLiteral("Other")},
                                              {QStringLiteral("summary"), QStringLiteral("Default")}});
    QCOMPARE(otherId, 13);
    QCOMPARE(flashSpy.count(), 3);
    QCOMPARE(flashSpy.last().at(1).toInt(), -1);

    // Updating the active toast syncs pause/resume when the rule timeout
    // changes. An update asks for the toast again, apart from a new toast,
    // so that an OSD over the toast keeps its time.
    QVERIFY(rules.addRule(QStringLiteral("org.example.other"), QStringLiteral("Other"), false, 5000));
    toastController.update({{QStringLiteral("id"), 13},
                            {QStringLiteral("desktopEntry"), QStringLiteral("org.example.other")},
                            {QStringLiteral("appName"), QStringLiteral("Other")},
                            {QStringLiteral("summary"), QStringLiteral("Updated custom")}});
    QCOMPARE(flashSpy.count(), 3);
    QCOMPARE(updateSpy.count(), 1);
    QCOMPARE(updateSpy.last().at(1).toInt(), 5000);

    QVERIFY(rules.setTimeout(QStringLiteral("org.example.other"), -1));
    toastController.update({{QStringLiteral("id"), 13},
                            {QStringLiteral("desktopEntry"), QStringLiteral("org.example.other")},
                            {QStringLiteral("appName"), QStringLiteral("Other")},
                            {QStringLiteral("summary"), QStringLiteral("Updated default")}});
    QCOMPARE(flashSpy.count(), 3);
    QCOMPARE(updateSpy.count(), 2);
    QCOMPARE(updateSpy.last().at(1).toInt(), -1);

    // Blocked popups return -1 without pausing server auto-expiry or flashing.
    QVERIFY(surface->setProperty("popupBlocked", true));
    const int blockedId = toastController.show({{QStringLiteral("id"), 14},
                                                {QStringLiteral("desktopEntry"), QStringLiteral("org.example.fast")},
                                                {QStringLiteral("appName"), QStringLiteral("Fast App")},
                                                {QStringLiteral("summary"), QStringLiteral("Blocked")}});
    QCOMPARE(blockedId, -1);
    QCOMPARE(flashSpy.count(), 3);
    QVERIFY(surface->setProperty("popupBlocked", false));

    const QVariantList pausedCalls = notifStub->property("pausedCalls").toList();
    QCOMPARE(pausedCalls.size(), 6);
    QCOMPARE(pausedCalls.at(0).toMap().value(QStringLiteral("id")).toInt(), 11);
    QCOMPARE(pausedCalls.at(0).toMap().value(QStringLiteral("paused")).toBool(), true);
    QCOMPARE(pausedCalls.at(1).toMap().value(QStringLiteral("id")).toInt(), 11);
    QCOMPARE(pausedCalls.at(1).toMap().value(QStringLiteral("paused")).toBool(), false);
    QCOMPARE(pausedCalls.at(2).toMap().value(QStringLiteral("id")).toInt(), 12);
    QCOMPARE(pausedCalls.at(2).toMap().value(QStringLiteral("paused")).toBool(), true);
    QCOMPARE(pausedCalls.at(3).toMap().value(QStringLiteral("id")).toInt(), 12);
    QCOMPARE(pausedCalls.at(3).toMap().value(QStringLiteral("paused")).toBool(), false);
    QCOMPARE(pausedCalls.at(4).toMap().value(QStringLiteral("id")).toInt(), 13);
    QCOMPARE(pausedCalls.at(4).toMap().value(QStringLiteral("paused")).toBool(), true);
    QCOMPARE(pausedCalls.at(5).toMap().value(QStringLiteral("id")).toInt(), 13);
    QCOMPARE(pausedCalls.at(5).toMap().value(QStringLiteral("paused")).toBool(), false);

    // 2. Exercise NotificationPanel with NotificationRulesRegistry -> switch to rules sub-view and back.
    QQmlComponent panelComp(&engine);
    panelComp.setData("import Phosphor.Bar\nNotificationPanel { width: 444; height: 640 }\n",
                      QUrl(QStringLiteral("qrc:/notif-panel-rules-test.qml")));
    std::unique_ptr<QObject> panelObj(panelComp.create());
    QVERIFY2(panelObj, qPrintable(panelComp.errorString()));
    auto* panel = qobject_cast<QQuickItem*>(panelObj.get());
    QVERIFY(panel);
    auto* rulesButton = namedItem(panel, QStringLiteral("notificationRulesButton"));
    QVERIFY(rulesButton);
    QVERIFY(rulesButton->isVisible());
    QVERIFY(QMetaObject::invokeMethod(rulesButton, "clicked"));
    QCOMPARE(panel->property("showingRules").toBool(), true);
    auto* rulesLoader = namedItem(panel, QStringLiteral("notificationRulesLoader"));
    QVERIFY(rulesLoader);
    QTRY_VERIFY(rulesLoader->property("item").value<QObject*>() != nullptr);
    QVERIFY(QMetaObject::invokeMethod(rulesLoader->property("item").value<QObject*>(), "back"));
    QCOMPARE(panel->property("showingRules").toBool(), false);

    // Persisted file exists inside tempDir only.
    QVERIFY(QFile::exists(rulesPath));

    panelObj.reset();
    surface.reset();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    QStringList messages;
    for (const auto& warning : warnings) {
        for (const auto& error : qvariant_cast<QList<QQmlError>>(warning.first())) {
            messages.append(error.toString());
        }
    }
    QVERIFY2(messages.isEmpty(), qPrintable(messages.join(QLatin1Char('\n'))));
}

// The drawer's toast and OSD as shell.qml wires them to the notification
// host: an OSD over a toast keeps the toast's notification, an update of that
// notification waits for the end of the OSD, and a removed notification does
// not come back.
void TestShellQmlCompiles::aToastUnderAnOsdKeepsItsNotification()
{
    PhosphorIpc::IpcRouter ipcRouter;
    PhosphorShellApp::ToastController toastController;
    QQmlEngine engine;
    PhosphorIpc::IpcEngine::install(&engine, &ipcRouter);
    QQmlComponent notifStubComp(&engine);
    notifStubComp.setData(kNotificationRegistryStub, QUrl(QStringLiteral("qrc:/notif-stub.qml")));
    std::unique_ptr<QObject> notifStub(notifStubComp.create());
    QVERIFY2(notifStub, qPrintable(notifStubComp.errorString()));
    engine.rootContext()->setContextProperty(QStringLiteral("NotificationRegistry"), notifStub.get());
    engine.rootContext()->setContextProperty(QStringLiteral("ToastRegistry"), &toastController);
    QSignalSpy warnings(&engine, &QQmlEngine::warnings);

    // shell.qml's wiring of TransientDrawer and NotificationSurfaces, with a
    // spec in place of the drawer. The file sits beside both types.
    const QString surfaceSource = QFINDTESTDATA("../shell/NotificationSurfaces.qml");
    QVERIFY(!surfaceSource.isEmpty());
    QQmlComponent wiringComp(&engine);
    wiringComp.setData(
        R"(
        import QtQuick
        Item {
            id: shell
            property var shown: null
            readonly property int activeToastId: surfaces.activeToastId
            function show(spec, durationMs) {
                drawer.flash(spec, durationMs, shell.shown);
                shell.shown = spec;
            }
            function osd() {
                shell.show({ "id": "osd" }, 400);
            }
            function hide() {
                surfaces.closeCenterRequested();
            }
            function duration(timeoutMs) {
                return timeoutMs === 0 ? 0 : (timeoutMs > 0 ? timeoutMs : 4000);
            }
            TransientDrawer {
                id: drawer
                onEnded: {
                    drawer.stop();
                    shell.shown = null;
                }
                onToastReturned: (spec, durationMs) => shell.show(spec, durationMs)
            }
            NotificationSurfaces {
                id: surfaces
                toastOpen: drawer.toastShown
                osdOpen: shell.shown?.id === "osd"
                onCloseCenterRequested: {
                    surfaces.handleAllCritical();
                    drawer.dropToast();
                    if (shell.shown?.id === "toast") {
                        shell.shown = null;
                        drawer.stop();
                    }
                }
                onToastFlashRequested: (notification, timeoutMs) => shell.show({ "id": "toast", "notification": notification }, shell.duration(timeoutMs))
                onToastUpdateRequested: (notification, timeoutMs) => {
                    const spec = { "id": "toast", "notification": notification };
                    if (!drawer.replaceHeld(spec, shell.duration(timeoutMs)))
                        shell.show(spec, shell.duration(timeoutMs));
                }
                onToastDismissRequested: drawer.dropToast()
            }
        }
    )",
        QUrl::fromLocalFile(QFileInfo(surfaceSource).absolutePath() + QStringLiteral("/toast-under-osd-test.qml")));
    std::unique_ptr<QObject> shell(wiringComp.create());
    QVERIFY2(shell, qPrintable(wiringComp.errorString()));
    QCOMPARE(toastController.hostCount(), 1);
    const auto shownId = [&shell] {
        return shell->property("shown").toMap().value(QStringLiteral("id")).toString();
    };
    const auto shownSummary = [&shell] {
        return shell->property("shown")
            .toMap()
            .value(QStringLiteral("notification"))
            .toMap()
            .value(QStringLiteral("summary"))
            .toString();
    };
    const auto notification = [](const QString& summary) {
        return QVariantMap{{QStringLiteral("id"), 21},
                           {QStringLiteral("appName"), QStringLiteral("Builder")},
                           {QStringLiteral("summary"), summary}};
    };

    QCOMPARE(toastController.show(notification(QStringLiteral("Build finished"))), 21);
    QCOMPARE(shownId(), QStringLiteral("toast"));
    QVERIFY(QMetaObject::invokeMethod(shell.get(), "osd"));
    QCOMPARE(shownId(), QStringLiteral("osd"));
    QCOMPARE(shell->property("activeToastId").toInt(), 21);

    // An update while the OSD shows: the OSD stays.
    toastController.update(notification(QStringLiteral("Build finished again")));
    QCOMPARE(shownId(), QStringLiteral("osd"));
    QTRY_COMPARE_WITH_TIMEOUT(shownId(), QStringLiteral("toast"), 3000);
    QCOMPARE(shownSummary(), QStringLiteral("Build finished again"));
    QCOMPARE(shell->property("activeToastId").toInt(), 21);

    // A notification that goes while the OSD covers its toast.
    QVERIFY(QMetaObject::invokeMethod(shell.get(), "osd"));
    toastController.remove(21);
    QCOMPARE(shell->property("activeToastId").toInt(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(!shell->property("shown").isValid() || shell->property("shown").isNull(), 3000);
    QTest::qWait(100);
    QVERIFY(!shell->property("shown").isValid() || shell->property("shown").isNull());

    // The user hides two critical toasts, and an OSD covers the shown one.
    // None comes back, also not the older one.
    const auto critical = [](int id) {
        return QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("urgency"), 2}};
    };
    const auto nothingShows = [&shell] {
        return !shell->property("shown").isValid() || shell->property("shown").isNull();
    };
    for (const bool underOsd : {false, true}) {
        const int first = underOsd ? 40 : 30;
        QCOMPARE(toastController.show(critical(first)), first);
        QCOMPARE(toastController.show(critical(first + 1)), first + 1);
        QCOMPARE(shownId(), QStringLiteral("toast"));
        if (underOsd)
            QVERIFY(QMetaObject::invokeMethod(shell.get(), "osd"));
        QVERIFY(QMetaObject::invokeMethod(shell.get(), "hide"));
        QTRY_VERIFY_WITH_TIMEOUT(nothingShows(), 3000);
        QTest::qWait(100);
        QVERIFY(nothingShows());
    }

    shell.reset();

    // shell.qml wires the same calls as the copy above. The drawer closes
    // when the shell cannot show the returned toast (a modal or the lock).
    QFile shellFile(QFileInfo(surfaceSource).absolutePath() + QStringLiteral("/shell.qml"));
    QVERIFY(shellFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QByteArray shellSource = shellFile.readAll();
    for (const QByteArray& needle :
         {QByteArray("toastOpen: transientDrawer.toastShown"), QByteArray("notificationSurfaces.handleCritical(id);"),
          QByteArray("root._barHosts.some(host => host.ownBodyOpen)"), QByteArray("osdOpen: root.drawerId === \"osd\""),
          QByteArray("if (!transientDrawer.replaceHeld(spec, duration))"),
          QByteArray("root._showTransient(spec, durationMs);\n            if (root.drawerId "
                     "=== \"osd\")\n                root.closeDrawer();"),
          QByteArray("onToastDismissRequested: {\n            transientDrawer.dropToast();"),
          QByteArray("onCloseCenterRequested: {\n            // Before the end of the toast, or the next critical one "
                     "shows.\n            notificationSurfaces.handleAllCritical();\n            // A hide also takes "
                     "the toast "
                     "that an OSD covers.\n            transientDrawer.dropToast();")})
        QVERIFY2(shellSource.count(needle) == 1, needle.constData());

    QStringList messages;
    for (const auto& warning : warnings) {
        for (const auto& error : qvariant_cast<QList<QQmlError>>(warning.first()))
            messages.append(error.toString());
    }
    QVERIFY2(messages.isEmpty(), qPrintable(messages.join(QLatin1Char('\n'))));
}

void TestShellQmlCompiles::aToastUnderThePointerDoesNotExpire()
{
    PhosphorShellApp::ToastController toastController;
    QQmlEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/qt/qml"));
    QQmlComponent registryComp(&engine);
    registryComp.setData(kNotificationRegistryStub, QUrl());
    std::unique_ptr<QObject> registry(registryComp.create());
    QVERIFY2(registry, qPrintable(registryComp.errorString()));
    engine.rootContext()->setContextProperty(QStringLiteral("NotificationRegistry"), registry.get());
    engine.rootContext()->setContextProperty(QStringLiteral("ToastRegistry"), &toastController);
    QQmlComponent surfaceComp(&engine, QUrl::fromLocalFile(QFINDTESTDATA("../shell/NotificationSurfaces.qml")));
    std::unique_ptr<QObject> surface(surfaceComp.create());
    QVERIFY2(surface, qPrintable(surfaceComp.errorString()));

    const auto calls = [&registry] {
        QStringList out;
        for (const QVariant& call : registry->property("pausedCalls").toList()) {
            const QVariantMap map = call.toMap();
            out.append(QStringLiteral("%1 %2 %3")
                           .arg(map.value(QStringLiteral("holder")).toString(),
                                map.value(QStringLiteral("id")).toString(),
                                map.value(QStringLiteral("paused")).toString()));
        }
        return out;
    };
    QCOMPARE(toastController.show({{QStringLiteral("id"), 31}, {QStringLiteral("summary"), QStringLiteral("One")}}),
             31);
    QVERIFY(surface->setProperty("toastOpen", true));
    QVERIFY(surface->setProperty("toastPaused", true));
    QCOMPARE(calls(), QStringList{QStringLiteral("toast-pointer 31 true")});
    // A newer toast under the pointer takes the pause over.
    QCOMPARE(toastController.show({{QStringLiteral("id"), 32}, {QStringLiteral("summary"), QStringLiteral("Two")}}),
             32);
    QCOMPARE(calls().mid(1),
             (QStringList{QStringLiteral("toast-pointer 31 false"), QStringLiteral("toast-pointer 32 true")}));
    QVERIFY(surface->setProperty("toastPaused", false));
    QCOMPARE(calls().last(), QStringLiteral("toast-pointer 32 false"));
}

// A critical toast has no time and does not expire. A newer toast, a drawer or
// the lock screen covers it, and it comes back until the user acts on it.
void TestShellQmlCompiles::aCriticalToastStaysUntilTheUserActs()
{
    PhosphorShellApp::ToastController toastController;
    QQmlEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/qt/qml"));
    QQmlComponent registryComp(&engine);
    registryComp.setData(kNotificationRegistryStub, QUrl());
    std::unique_ptr<QObject> registry(registryComp.create());
    QVERIFY2(registry, qPrintable(registryComp.errorString()));
    engine.rootContext()->setContextProperty(QStringLiteral("NotificationRegistry"), registry.get());
    engine.rootContext()->setContextProperty(QStringLiteral("ToastRegistry"), &toastController);
    QQmlComponent surfaceComp(&engine, QUrl::fromLocalFile(QFINDTESTDATA("../shell/NotificationSurfaces.qml")));
    std::unique_ptr<QObject> surface(surfaceComp.create());
    QVERIFY2(surface, qPrintable(surfaceComp.errorString()));
    // As the shell does it: a request shows the drawer.
    QSignalSpy flashed(surface.get(), SIGNAL(toastFlashRequested(QVariant, int)));
    QSignalSpy updated(surface.get(), SIGNAL(toastUpdateRequested(QVariant, int)));
    const auto notification = [](int id, int urgency, const QString& summary = QStringLiteral("Text")) {
        return QVariantMap{{QStringLiteral("id"), id},
                           {QStringLiteral("urgency"), urgency},
                           {QStringLiteral("summary"), summary}};
    };
    const auto last = [&flashed] {
        const auto map = flashed.last().at(0).toMap();
        return QStringLiteral("%1 %2").arg(map.value(QStringLiteral("id")).toInt()).arg(flashed.last().at(1).toInt());
    };
    const auto open = [&surface](bool shown) {
        QVERIFY(surface->setProperty("toastOpen", shown));
        QCoreApplication::processEvents();
    };
    const auto act = [&surface, &open](int id) {
        QVERIFY(QMetaObject::invokeMethod(surface.get(), "handleCritical", Q_ARG(int, id)));
        open(false);
    };
    // The notifications that do not expire now.
    const auto held = [&registry] {
        QSet<int> ids;
        for (const QVariant& call : registry->property("pausedCalls").toList()) {
            const QVariantMap map = call.toMap();
            if (map.value(QStringLiteral("holder")) != QStringLiteral("toast-critical"))
                continue;
            const int id = map.value(QStringLiteral("id")).toInt();
            if (map.value(QStringLiteral("paused")).toBool())
                ids.insert(id);
            else
                ids.remove(id);
        }
        return ids;
    };

    // A normal toast has the default time, and it does not come back.
    QCOMPARE(toastController.show(notification(1, 1)), 1);
    QCOMPARE(last(), QStringLiteral("1 -1"));
    open(true);
    open(false);
    QCOMPARE(flashed.count(), 1);

    // Two critical ones: each has no time. The older one returns after the newer one.
    QCOMPARE(toastController.show(notification(2, 2)), 2);
    QCOMPARE(last(), QStringLiteral("2 0"));
    open(true);
    QCOMPARE(toastController.show(notification(3, 2)), 3);
    QCOMPARE(last(), QStringLiteral("3 0"));
    QCOMPARE(held(), (QSet<int>{2, 3}));
    // A normal one covers them for its time.
    QCOMPARE(toastController.show(notification(4, 1)), 4);
    QCOMPARE(last(), QStringLiteral("4 -1"));
    open(false);
    QCOMPARE(last(), QStringLiteral("3 0"));
    QCOMPARE(surface->property("activeToastId").toInt(), 3);
    open(true);
    // The covered one changes, and it comes back with the change.
    toastController.update(notification(2, 2, QStringLiteral("New text")));
    QCOMPARE(updated.count(), 0);
    act(3);
    QCOMPARE(last(), QStringLiteral("2 0"));
    QCOMPARE(flashed.last().at(0).toMap().value(QStringLiteral("summary")).toString(), QStringLiteral("New text"));
    QCOMPARE(held(), QSet<int>{2});
    open(true);

    // A drawer covers it. One that arrives behind the drawer waits too.
    QVERIFY(surface->setProperty("popupBlocked", true));
    open(false);
    QCOMPARE(toastController.show(notification(5, 2)), -1);
    QCOMPARE(last(), QStringLiteral("2 0"));
    QVERIFY(surface->setProperty("popupBlocked", false));
    QCoreApplication::processEvents();
    QCOMPARE(last(), QStringLiteral("5 0"));
    open(true);

    // An OSD shows when the app takes the shown one back. The next waits for it.
    QVERIFY(surface->setProperty("osdOpen", true));
    const auto shownBeforeOsd = flashed.count();
    open(false);
    QCOMPARE(flashed.count(), shownBeforeOsd);
    QVERIFY(surface->setProperty("osdOpen", false));
    QCoreApplication::processEvents();
    QCOMPARE(flashed.count(), shownBeforeOsd + 1);
    open(true);

    // The lock screen covers them. The app takes one back.
    QVERIFY(surface->setProperty("locked", true));
    toastController.clear();
    open(false);
    toastController.remove(5);
    QCOMPARE(held(), QSet<int>{2});
    const auto shownBeforeUnlock = flashed.count();
    QVERIFY(surface->setProperty("locked", false));
    QCoreApplication::processEvents();
    QCOMPARE(flashed.count(), shownBeforeUnlock + 1);
    QCOMPARE(last(), QStringLiteral("2 0"));
    open(true);

    // After the user acted, an update of it brings no toast.
    act(2);
    QCOMPARE(held(), QSet<int>());
    const auto shownBeforeUpdate = flashed.count();
    toastController.update(notification(2, 2));
    QCoreApplication::processEvents();
    QCOMPARE(flashed.count(), shownBeforeUpdate);

    // One that arrives on the lock screen shows after it.
    QVERIFY(surface->setProperty("locked", true));
    QCOMPARE(toastController.show(notification(6, 2)), -1);
    QCOMPARE(flashed.count(), shownBeforeUpdate);
    QVERIFY(surface->setProperty("locked", false));
    QCoreApplication::processEvents();
    QCOMPARE(last(), QStringLiteral("6 0"));
    open(true);

    // One that becomes critical later shows at once, over an older critical one.
    toastController.update(notification(1, 2));
    QCOMPARE(last(), QStringLiteral("1 0"));
    QCOMPARE(held(), (QSet<int>{1, 6}));
    // The notification center shows them all, so nothing comes back.
    QVERIFY(surface->setProperty("centerOpen", true));
    toastController.clear();
    open(false);
    QCOMPARE(held(), QSet<int>());
    const auto shownBeforeCenter = flashed.count();
    // One that arrives or becomes critical there is seen too.
    QCOMPARE(toastController.show(notification(7, 2)), -1);
    toastController.update(notification(4, 2));
    QVERIFY(surface->setProperty("centerOpen", false));
    toastController.update(notification(7, 2));
    toastController.update(notification(4, 2));
    QCoreApplication::processEvents();
    QCOMPARE(flashed.count(), shownBeforeCenter);
    QCOMPARE(held(), QSet<int>());
}

// Do not disturb stops the toasts, but not a critical one: not when it arrives,
// not when it shows already, and not behind the lock screen.
void TestShellQmlCompiles::aCriticalToastShowsInDoNotDisturb()
{
    PhosphorShellApp::ToastController toastController;
    QQmlEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/qt/qml"));
    QQmlComponent registryComp(&engine);
    registryComp.setData(kNotificationRegistryStub, QUrl());
    std::unique_ptr<QObject> registry(registryComp.create());
    QVERIFY2(registry, qPrintable(registryComp.errorString()));
    engine.rootContext()->setContextProperty(QStringLiteral("NotificationRegistry"), registry.get());
    engine.rootContext()->setContextProperty(QStringLiteral("ToastRegistry"), &toastController);
    QQmlComponent surfaceComp(&engine, QUrl::fromLocalFile(QFINDTESTDATA("../shell/NotificationSurfaces.qml")));
    std::unique_ptr<QObject> surface(surfaceComp.create());
    QVERIFY2(surface, qPrintable(surfaceComp.errorString()));
    QSignalSpy flashed(surface.get(), SIGNAL(toastFlashRequested(QVariant, int)));
    QSignalSpy dismissed(surface.get(), SIGNAL(toastDismissRequested()));
    const auto notification = [](int id, int urgency) {
        return QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("urgency"), urgency}};
    };
    const auto lastId = [&flashed] {
        return flashed.last().at(0).toMap().value(QStringLiteral("id")).toInt();
    };
    const auto open = [&surface](bool shown) {
        QVERIFY(surface->setProperty("toastOpen", shown));
        QCoreApplication::processEvents();
    };
    const auto act = [&surface, &open](int id) {
        QVERIFY(QMetaObject::invokeMethod(surface.get(), "handleCritical", Q_ARG(int, id)));
        open(false);
    };
    // As the controller does it.
    const auto quiet = [&registry, &toastController](bool on) {
        if (on)
            toastController.clear();
        QVERIFY(registry->setProperty("doNotDisturb", on));
    };

    // The banner: a normal toast goes, and no other one shows. A critical one shows and stays.
    QCOMPARE(toastController.show(notification(1, 1)), 1);
    open(true);
    quiet(true);
    QCOMPARE(dismissed.count(), 1);
    open(false);
    QCOMPARE(toastController.show(notification(2, 1)), -1);
    QCOMPARE(toastController.show(notification(3, 0)), -1);
    QCOMPARE(flashed.count(), 1);
    QCOMPARE(toastController.show(notification(4, 2)), 4);
    QCOMPARE(lastId(), 4);
    QCOMPARE(flashed.last().at(1).toInt(), 0);
    open(true);

    // One that becomes critical shows too, for example a low battery that is now almost empty.
    toastController.update(notification(2, 2));
    QCOMPARE(lastId(), 2);
    act(2);
    QCOMPARE(lastId(), 4);
    open(true);

    // It stays when do not disturb comes on.
    quiet(false);
    quiet(true);
    QCOMPARE(dismissed.count(), 1);
    QCOMPARE(surface->property("activeToastId").toInt(), 4);

    // When a normal one covers it, the normal one goes and the critical one returns.
    quiet(false);
    QCOMPARE(toastController.show(notification(5, 1)), 5);
    quiet(true);
    QCOMPARE(dismissed.count(), 2);
    open(false);
    QCOMPARE(lastId(), 4);
    open(true);

    // The lock screen: no toast shows on it. The critical ones show after it, the newest first.
    QVERIFY(surface->setProperty("locked", true));
    toastController.clear();
    open(false);
    const auto beforeLock = flashed.count();
    QCOMPARE(toastController.show(notification(6, 2)), -1);
    QCOMPARE(toastController.show(notification(7, 1)), -1);
    QCoreApplication::processEvents();
    QCOMPARE(flashed.count(), beforeLock);
    QVERIFY(surface->setProperty("locked", false));
    QCoreApplication::processEvents();
    QCOMPARE(flashed.count(), beforeLock + 1);
    QCOMPARE(lastId(), 6);
    open(true);
    act(6);
    QCOMPARE(lastId(), 4);
    open(true);

    // The list: the user sees them in the notification center, so none returns.
    QVERIFY(surface->setProperty("centerOpen", true));
    toastController.clear();
    open(false);
    const auto beforeCenter = flashed.count();
    QVERIFY(surface->setProperty("centerOpen", false));
    QCoreApplication::processEvents();
    QCOMPARE(flashed.count(), beforeCenter);
}

// A time of a rule applies to a critical toast. A time of 0 is no limit.
void TestShellQmlCompiles::aRuleTimesACriticalToast()
{
    PhosphorShellApp::ToastController toastController;
    QQmlEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/qt/qml"));
    QQmlComponent registryComp(&engine);
    registryComp.setData(kNotificationRegistryStub, QUrl());
    std::unique_ptr<QObject> registry(registryComp.create());
    QVERIFY2(registry, qPrintable(registryComp.errorString()));
    engine.rootContext()->setContextProperty(QStringLiteral("NotificationRegistry"), registry.get());
    engine.rootContext()->setContextProperty(QStringLiteral("ToastRegistry"), &toastController);
    QQmlComponent rulesComp(&engine);
    rulesComp.setData(R"(
        import QtQuick
        QtObject {
            property int timeout: 0
            property bool suppress: false
            function evaluate(notification) { return { "timeout": timeout, "suppress": suppress }; }
        }
    )",
                      QUrl());
    std::unique_ptr<QObject> rules(rulesComp.create());
    QVERIFY2(rules, qPrintable(rulesComp.errorString()));
    QQmlComponent surfaceComp(&engine, QUrl::fromLocalFile(QFINDTESTDATA("../shell/NotificationSurfaces.qml")));
    std::unique_ptr<QObject> surface(
        surfaceComp.createWithInitialProperties({{QStringLiteral("rules"), QVariant::fromValue(rules.get())}}));
    QVERIFY2(surface, qPrintable(surfaceComp.errorString()));
    QSignalSpy flashed(surface.get(), SIGNAL(toastFlashRequested(QVariant, int)));
    const QVariantMap critical{{QStringLiteral("id"), 1}, {QStringLiteral("urgency"), 2}};
    const auto open = [&surface](bool shown) {
        QVERIFY(surface->setProperty("toastOpen", shown));
        QCoreApplication::processEvents();
    };

    QVERIFY(rules->setProperty("timeout", 900));
    QCOMPARE(toastController.show(critical), 1);
    QCOMPARE(flashed.last().at(1).toInt(), 900);
    open(true);
    // Do not disturb comes on: the toast keeps its time.
    QSignalSpy dismissed(surface.get(), SIGNAL(toastDismissRequested()));
    toastController.clear();
    QVERIFY(registry->setProperty("doNotDisturb", true));
    QCOMPARE(dismissed.count(), 0);
    open(false);
    QCOMPARE(flashed.count(), 1);

    // A rule that mutes the app is stronger than a critical notification.
    QVERIFY(rules->setProperty("suppress", true));
    QCOMPARE(toastController.show(critical), -1);
    QCOMPARE(flashed.count(), 1);
    QVERIFY(rules->setProperty("suppress", false));
    QVERIFY(registry->setProperty("doNotDisturb", false));

    QVERIFY(rules->setProperty("timeout", 0));
    QCOMPARE(toastController.show(critical), 1);
    QCOMPARE(flashed.last().at(1).toInt(), 0);
    open(true);
    open(false);
    QCOMPARE(flashed.count(), 3);

    // The user changes the rule while a drawer covers the toast.
    open(true);
    QVERIFY(surface->setProperty("popupBlocked", true));
    open(false);
    QVERIFY(rules->setProperty("suppress", true));
    toastController.show(QVariantMap{{QStringLiteral("id"), 2}});
    QVERIFY(surface->setProperty("activeToastId", 0));
    toastController.update(critical);
    QVERIFY(surface->setProperty("popupBlocked", false));
    QCoreApplication::processEvents();
    QCOMPARE(flashed.count(), 3);
}

// A critical toast stays open while the user turns the previews off in
// Appearance. Its text, its picture and its buttons go at that moment, and
// they come back with the setting.
void TestShellQmlCompiles::anOpenToastFollowsThePreviewSetting()
{
    PhosphorIpc::IpcRouter ipcRouter;
    PhosphorShellApp::ToastController toastController;
    QQmlEngine engine;
    PhosphorIpc::IpcEngine::install(&engine, &ipcRouter);
    QQmlComponent registryComp(&engine);
    registryComp.setData(kNotificationRegistryStub, QUrl(QStringLiteral("qrc:/notif-stub.qml")));
    std::unique_ptr<QObject> registry(registryComp.create());
    QVERIFY2(registry, qPrintable(registryComp.errorString()));
    engine.rootContext()->setContextProperty(QStringLiteral("NotificationRegistry"), registry.get());
    engine.rootContext()->setContextProperty(QStringLiteral("ToastRegistry"), &toastController);
    QSignalSpy warnings(&engine, &QQmlEngine::warnings);

    // The spec and the card are the text of shell.qml itself.
    const QString shellPath = QFINDTESTDATA("../shell/shell.qml");
    QVERIFY(!shellPath.isEmpty());
    QFile shellFile(shellPath);
    QVERIFY(shellFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString shellSource = QString::fromUtf8(shellFile.readAll());
    // The block of the shell's root object that starts with @p start.
    const auto block = [&shellSource](const QString& start) {
        const qsizetype from = shellSource.indexOf(start);
        const QString close = QStringLiteral("\n    }\n");
        const qsizetype to = from < 0 ? -1 : shellSource.indexOf(close, from);
        return to < 0 ? QString() : shellSource.mid(from, to + close.size() - from);
    };
    QString blocks;
    for (const QString& start :
         {QStringLiteral("    function _transientSpec("), QStringLiteral("    function _toastSpec("),
          QStringLiteral("    function _toastDuration("),
          QStringLiteral("    Component {\n        id: toastDrawerComponent\n")}) {
        const QString text = block(start);
        QVERIFY2(!text.isEmpty(), qPrintable(start));
        blocks += text;
    }

    // In place of the drawer, _showTransient mounts the content as BarHost
    // does: the props are the initial values of the card.
    const QString harness = QStringLiteral(R"(
import QtQuick
import Phosphor.Bar
import Phosphor.Theme
Item {
    id: root
    property string drawerId: ""
    property Item card: null
    function closeDrawer() {}
    function toggleWidgetPanel(id, source) {}
    function _showTransient(spec, durationMs) {
        transientDrawer.flash(spec, durationMs, null);
        root.drawerId = spec.id;
        root.card = spec.content.createObject(root, Object.assign({}, spec.props));
    }
    TransientDrawer {
        id: transientDrawer
    }
    NotificationSurfaces {
        id: notificationSurfaces
        toastOpen: transientDrawer.toastShown
        onToastFlashRequested: (notification, timeoutMs) => root._showTransient(root._toastSpec(notification), root._toastDuration(timeoutMs))
    }
%1}
)")
                                .arg(blocks);
    QQmlComponent shellComp(&engine);
    shellComp.setData(
        harness.toUtf8(),
        QUrl::fromLocalFile(QFileInfo(shellPath).absolutePath() + QStringLiteral("/toast-preview-test.qml")));
    std::unique_ptr<QObject> shell(shellComp.create());
    QVERIFY2(shell, qPrintable(shellComp.errorString()));

    auto* store = engine.singletonInstance<PhosphorTheme::AppearanceStore*>("Phosphor.Theme", "AppearanceStore");
    QVERIFY(store);
    const QVariantMap saved = store->values();
    const auto restore = qScopeGuard([store, saved] {
        store->setValues(saved);
    });
    QVERIFY(store->setValue(QStringLiteral("notificationPreviews"), true));

    const QUrl picture(QStringLiteral("qrc:/no-such-picture.png"));
    QCOMPARE(toastController.show({{QStringLiteral("id"), 51},
                                   {QStringLiteral("urgency"), 2},
                                   {QStringLiteral("summary"), QStringLiteral("Message")},
                                   {QStringLiteral("body"), QStringLiteral("The code is 1234")},
                                   {QStringLiteral("actions"),
                                    QVariantList{QVariantMap{{QStringLiteral("key"), QStringLiteral("copy")},
                                                             {QStringLiteral("label"), QStringLiteral("Copy 1234")}}}},
                                   {QStringLiteral("imageSource"), picture}}),
             51);
    auto* card = shell->property("card").value<QQuickItem*>();
    QVERIFY(card);
    // The item in the toast that shows the text.
    const std::function<QQuickItem*(QQuickItem*)> withBody = [&withBody](QQuickItem* parent) -> QQuickItem* {
        for (auto* child : parent->childItems()) {
            if (child->property("body").isValid() && child->property("title").isValid())
                return child;
            if (auto* found = withBody(child))
                return found;
        }
        return nullptr;
    };
    auto* face = withBody(card);
    QVERIFY(face);
    const auto shows = [&](bool shown) {
        QCOMPARE(face->property("body").toString(), shown ? QStringLiteral("The code is 1234") : QString());
        QCOMPARE(face->property("picture").toUrl(), shown ? picture : QUrl());
        QCOMPARE(namedItem(card, QStringLiteral("toastAction-copy")) != nullptr, shown);
    };
    shows(true);
    QVERIFY(store->setValue(QStringLiteral("notificationPreviews"), false));
    QCOMPARE(shell->property("card").value<QQuickItem*>(), card);
    shows(false);
    QVERIFY(store->setValue(QStringLiteral("notificationPreviews"), true));
    shows(true);

    shell.reset();
    QStringList messages;
    for (const auto& warning : warnings) {
        for (const auto& error : qvariant_cast<QList<QQmlError>>(warning.first()))
            messages.append(error.toString());
    }
    messages.removeIf([](const QString& message) {
        return message.contains(QLatin1String("no-such-picture.png"));
    });
    QVERIFY2(messages.isEmpty(), qPrintable(messages.join(QLatin1Char('\n'))));
}

// The map and the More menu belong to the bar, and not to the drawer. A display
// or a toast that comes while one of them is open must not close it.
void TestShellQmlCompiles::aTransientPanelLeavesTheBodyOfABarOpen()
{
    // The functions are the text of shell.qml itself.
    QFile shellFile(QFINDTESTDATA("../shell/shell.qml"));
    QVERIFY(shellFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString shellSource = QString::fromUtf8(shellFile.readAll());
    QString functions;
    for (const QString& start :
         {QStringLiteral("    function _showTransient("), QStringLiteral("    function _anyBarBodyOpen(")}) {
        const QString close = QStringLiteral("\n    }\n");
        const qsizetype from = shellSource.indexOf(start);
        const qsizetype to = from < 0 ? -1 : shellSource.indexOf(close, from);
        QVERIFY2(to >= 0, qPrintable(start));
        functions += shellSource.mid(from, to + close.size() - from);
    }

    const QString harness = QStringLiteral(R"(
import QtQml
QtObject {
    id: root
    property bool sessionLocked: false
    property int _drawerRevision: 0
    property var drawerSpec: null
    readonly property string drawerId: root.drawerSpec ? String(root.drawerSpec.id || "") : ""
    readonly property bool _transientDrawerOpen: root.drawerId === "osd" || root.drawerId === "toast"
    property QtObject bar: QtObject {
        property bool ownBodyOpen: false
    }
    property QtObject otherBar: QtObject {
        property bool ownBodyOpen: false
    }
    property var _barHosts: [root.otherBar, root.bar]
    property QtObject popouts: QtObject {
        property bool modalActive: false
    }
    property int flashes: 0
    property QtObject drawer: QtObject {
        function flash(spec, durationMs, previous) {
            root.flashes += 1;
        }
    }
    function show(id: string): void {
        root._showTransient({ "id": id }, 1500);
    }
%1}
)")
                                .arg(functions.replace(QStringLiteral("Popouts."), QStringLiteral("root.popouts."))
                                         .replace(QStringLiteral("transientDrawer."), QStringLiteral("root.drawer.")));
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(harness.toUtf8(), QUrl(QStringLiteral("qrc:/transient-body-test.qml")));
    std::unique_ptr<QObject> shell(component.create());
    QVERIFY2(shell, qPrintable(component.errorString()));
    auto* bar = shell->property("bar").value<QObject*>();
    QVERIFY(bar);
    const auto show = [&shell](const QString& id) {
        return QMetaObject::invokeMethod(shell.get(), "show", Q_ARG(QString, id));
    };

    QVERIFY(bar->setProperty("ownBodyOpen", true));
    for (const QString& id : {QStringLiteral("osd"), QStringLiteral("toast")}) {
        QVERIFY(show(id));
        QCOMPARE(shell->property("drawerId").toString(), QString());
        QCOMPARE(shell->property("flashes").toInt(), 0);
    }

    QVERIFY(bar->setProperty("ownBodyOpen", false));
    QVERIFY(show(QStringLiteral("osd")));
    QCOMPARE(shell->property("drawerId").toString(), QStringLiteral("osd"));
    QCOMPARE(shell->property("flashes").toInt(), 1);
}

void TestShellQmlCompiles::theServicesShowTheirDisplays()
{
    const QString source = QFINDTESTDATA("../shell/OsdTriggers.qml");
    QVERIFY(!source.isEmpty());
    QQmlComponent component(m_engine.get());
    component.setData(R"(
        import QtQml
        QtObject {
            id: test
            property var shown: []
            property QtObject keyboard: QtObject {
                property int brightness: 1
                property int maxBrightness: 4
            }
            property QtObject player: QtObject {
                property string serviceName: "one"
                property string trackTitle: "First"
                property string trackArtist: "Artist"
                property bool isPlaying: false
            }
            property QtObject other: QtObject {
                property string serviceName: "two"
                property string trackTitle: "Third"
                property string trackArtist: "Artist"
                property bool isPlaying: true
            }
            function addPlayer() {
                triggers.players = [player, other];
            }
            property OsdTriggers triggers: OsdTriggers {
                startTime: 600
                keyboards: [test.keyboard]
                players: [test.player]
                profile: "balanced"
                profileName: profile === "performance" ? "Performance" : "Balanced"
                onRequested: (kind, props) => test.shown = test.shown.concat([kind + " " + (props.text ?? props.value)])
            }
        }
    )",
                      QUrl::fromLocalFile(QFileInfo(source).absolutePath() + QStringLiteral("/osd-triggers-test.qml")));
    std::unique_ptr<QObject> test(component.create());
    QVERIFY2(test, qPrintable(component.errorString()));
    const auto shown = [&test] {
        return test->property("shown").toStringList();
    };
    auto* player = test->property("player").value<QObject*>();
    auto* keyboard = test->property("keyboard").value<QObject*>();
    auto* triggers = test->property("triggers").value<QObject*>();

    // The state at the start is no change, also when the player reports it late.
    QVERIFY(player->setProperty("isPlaying", true));
    QTest::qWait(900);
    QCOMPARE(shown(), QStringList());

    QVERIFY(keyboard->setProperty("brightness", 2));
    QCOMPARE(shown(), QStringList{QStringLiteral("keyboard 50")});

    QVERIFY(triggers->setProperty("profile", QStringLiteral("performance")));
    QTRY_COMPARE(shown().size(), 2);
    QCOMPARE(shown().last(), QStringLiteral("profile Performance"));
    // The service restarts with the same profile.
    QVERIFY(triggers->setProperty("profile", QString()));
    QVERIFY(triggers->setProperty("profile", QStringLiteral("performance")));

    // A pause and a resume of one track show nothing.
    QVERIFY(player->setProperty("isPlaying", false));
    QTest::qWait(400);
    QVERIFY(player->setProperty("isPlaying", true));
    QTest::qWait(400);
    QCOMPARE(shown().size(), 2);
    // The title and the artist come one after the other: one display.
    QVERIFY(player->setProperty("trackTitle", QStringLiteral("Second")));
    QVERIFY(player->setProperty("trackArtist", QStringLiteral("Other")));
    QTRY_COMPARE(shown().size(), 3);
    QCOMPARE(shown().last(), QStringLiteral("track Second"));
    QTest::qWait(400);
    QCOMPARE(shown().size(), 3);
    // A new player shows its track. The player that was there shows nothing.
    QVERIFY(QMetaObject::invokeMethod(test.get(), "addPlayer"));
    QTRY_COMPARE(shown().size(), 4);
    QCOMPARE(shown().last(), QStringLiteral("track Third"));
    QTest::qWait(400);
    QCOMPARE(shown().size(), 4);
}

void TestShellQmlCompiles::cheatsheetSurfaceWiresShellBindings()
{
    const auto extractKeycaps = [](const QVariant& value) {
        const QVariant normalized = value.canConvert<QJSValue>() ? value.value<QJSValue>().toVariant() : value;
        QList<QStringList> chords;
        for (const QVariant& entry : normalized.toList()) {
            const QVariant chordVariant = entry.canConvert<QJSValue>() ? entry.value<QJSValue>().toVariant() : entry;
            QStringList keys;
            for (const QVariant& part : chordVariant.toList()) {
                keys.append(part.toString());
            }
            chords.append(keys);
        }
        return chords;
    };

    PhosphorIpc::IpcRouter ipcRouter;
    FakeCompositorLive compositorLive;
    compositorLive.setConnected(true);
    compositorLive.setShortcutRows({});
    compositorLive.setShellBindings({
        {QStringLiteral("launcher.toggle"), QStringList{QStringLiteral("Meta")}},
        {QStringLiteral("lock.lock"), QStringList{QStringLiteral("Meta+L")}},
    });

    QQmlEngine engine;
    PhosphorIpc::IpcEngine::install(&engine, &ipcRouter);

    QQmlComponent chromeStubComp(&engine);
    chromeStubComp.setData("import QtQuick\nQtObject { property Component decorationComponent: null }\n",
                           QUrl(QStringLiteral("qrc:/chrome-stub.qml")));
    std::unique_ptr<QObject> chromeStub(chromeStubComp.create());
    QVERIFY2(chromeStub, qPrintable(chromeStubComp.errorString()));

    QQuickWindow window;
    window.resize(1280, 800);

    FakePopoutController popouts(&engine);

    engine.rootContext()->setContextProperty(QStringLiteral("Popouts"), &popouts);
    engine.rootContext()->setContextProperty(QStringLiteral("CompositorLive"), &compositorLive);
    engine.rootContext()->setContextProperty(QStringLiteral("ShellChrome"), chromeStub.get());
    engine.rootContext()->setContextProperty(QStringLiteral("ShellEffects"), QVariant::fromValue<QObject*>(nullptr));

    QSignalSpy warnings(&engine, &QQmlEngine::warnings);

    const auto surfaceSource = QFINDTESTDATA("../shell/CheatsheetSurface.qml");
    QVERIFY(!surfaceSource.isEmpty());
    QQmlComponent surfaceComp(&engine, QUrl::fromLocalFile(surfaceSource));
    QVERIFY2(!surfaceComp.isError(), qPrintable(surfaceComp.errorString()));

    std::unique_ptr<QObject> surface(surfaceComp.create());
    QVERIFY2(surface, qPrintable(surfaceComp.errorString()));

    bool opened = false;
    QVERIFY(QMetaObject::invokeMethod(surface.get(), "show", Q_RETURN_ARG(bool, opened), Q_ARG(QVariant, QString())));
    QVERIFY(opened);

    auto* sheet = qobject_cast<QQuickItem*>(popouts.content());
    QVERIFY(sheet);

    sheet->setParentItem(window.contentItem());
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    // Wait for ShortcutCatalog's async GetNameOwner probe to finish failing on the
    // isolated bus, then verify non-empty shellBindings still keep the sheet available.
    QTRY_VERIFY(!sheet->property("catalogLoading").toBool());
    QCOMPARE(sheet->property("catalogAvailable").toBool(), true);
    QCOMPARE(sheet->property("catalogError").toString(), QString());
    QCOMPARE(sheet->property("unavailable").toBool(), false);
    QCOMPARE(sheet->property("shellBindings").toMap().value(QStringLiteral("launcher.toggle")).toStringList(),
             QStringList{QStringLiteral("Meta")});

    QVERIFY(QMetaObject::invokeMethod(sheet, "selectScope", Q_ARG(QVariant, QStringLiteral("shell"))));
    QTRY_COMPARE(sheet->property("scope").toString(), QStringLiteral("shell"));

    QQuickItem* launcherKeys = nullptr;
    QTRY_VERIFY((launcherKeys = namedItem(sheet, QStringLiteral("shortcutBindings:launcher.toggle"))) != nullptr);
    QVERIFY(launcherKeys->isVisible());
    QCOMPARE(extractKeycaps(launcherKeys->property("bindings")), (QList<QStringList>{{QStringLiteral("Meta")}}));

    QQuickItem* lockKeys = namedItem(sheet, QStringLiteral("shortcutBindings:lock.lock"));
    QVERIFY(lockKeys);
    QVERIFY(lockKeys->isVisible());
    QCOMPARE(extractKeycaps(lockKeys->property("bindings")),
             (QList<QStringList>{{QStringLiteral("Meta"), QStringLiteral("L")}}));

    QQuickItem* powerKeys = namedItem(sheet, QStringLiteral("shortcutBindings:power.toggle"));
    QVERIFY(powerKeys);
    QVERIFY(!powerKeys->isVisible());
    QVERIFY(extractKeycaps(powerKeys->property("bindings")).isEmpty());

    // Live compositor bind updates propagate to rendered shell keycaps.
    compositorLive.setShellBindings({
        {QStringLiteral("launcher.toggle"), QStringList{QStringLiteral("Alt+Space")}},
    });
    const QList<QStringList> expectedUpdated{{QStringLiteral("Alt"), QStringLiteral("Space")}};
    QTRY_VERIFY([&]() {
        auto* item = namedItem(sheet, QStringLiteral("shortcutBindings:launcher.toggle"));
        return item != nullptr && extractKeycaps(item->property("bindings")) == expectedUpdated;
    }());
    QTRY_VERIFY([&]() {
        auto* item = namedItem(sheet, QStringLiteral("shortcutBindings:lock.lock"));
        return item != nullptr && !item->isVisible();
    }());

    // Disconnecting clears shellBindings and restores the unavailable state when chords is absent.
    compositorLive.setConnected(false);
    QTRY_VERIFY(sheet->property("shellBindings").toMap().isEmpty());
    QCOMPARE(sheet->property("catalogAvailable").toBool(), false);
    QVERIFY(!sheet->property("catalogError").toString().isEmpty());
    QCOMPARE(sheet->property("unavailable").toBool(), true);

    QVERIFY(QMetaObject::invokeMethod(surface.get(), "hide"));
    QVERIFY(popouts.content() == nullptr);
    surface.reset();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    QStringList messages;
    for (const auto& warning : warnings) {
        for (const auto& error : qvariant_cast<QList<QQmlError>>(warning.first())) {
            messages.append(error.toString());
        }
    }
    QVERIFY2(messages.isEmpty(), qPrintable(messages.join(QLatin1Char('\n'))));

    // Also verify CheatsheetSurface when CompositorLive is unset and when it is null.
    for (const bool setNullProperty : {false, true}) {
        PhosphorIpc::IpcRouter unsetRouter;
        QQmlEngine unsetEngine;
        PhosphorIpc::IpcEngine::install(&unsetEngine, &unsetRouter);

        QQmlComponent unsetChromeComp(&unsetEngine);
        unsetChromeComp.setData("import QtQuick\nQtObject { property Component decorationComponent: null }\n",
                                QUrl(QStringLiteral("qrc:/chrome-stub-unset.qml")));
        std::unique_ptr<QObject> unsetChrome(unsetChromeComp.create());
        QVERIFY2(unsetChrome, qPrintable(unsetChromeComp.errorString()));

        FakePopoutController unsetPopouts(&unsetEngine);
        unsetEngine.rootContext()->setContextProperty(QStringLiteral("Popouts"), &unsetPopouts);
        if (setNullProperty) {
            unsetEngine.rootContext()->setContextProperty(QStringLiteral("CompositorLive"),
                                                          QVariant::fromValue<QObject*>(nullptr));
        }
        unsetEngine.rootContext()->setContextProperty(QStringLiteral("ShellChrome"), unsetChrome.get());
        unsetEngine.rootContext()->setContextProperty(QStringLiteral("ShellEffects"),
                                                      QVariant::fromValue<QObject*>(nullptr));

        QSignalSpy unsetWarnings(&unsetEngine, &QQmlEngine::warnings);

        QQmlComponent unsetSurfaceComp(&unsetEngine, QUrl::fromLocalFile(surfaceSource));
        QVERIFY2(!unsetSurfaceComp.isError(), qPrintable(unsetSurfaceComp.errorString()));
        std::unique_ptr<QObject> unsetSurface(unsetSurfaceComp.create());
        QVERIFY2(unsetSurface, qPrintable(unsetSurfaceComp.errorString()));

        bool unsetOpened = false;
        QVERIFY(QMetaObject::invokeMethod(unsetSurface.get(), "show", Q_RETURN_ARG(bool, unsetOpened),
                                          Q_ARG(QVariant, QString())));
        QVERIFY(unsetOpened);

        auto* unsetSheet = qobject_cast<QQuickItem*>(unsetPopouts.content());
        QVERIFY(unsetSheet);
        QTRY_VERIFY(!unsetSheet->property("catalogLoading").toBool());
        QVERIFY(unsetSheet->property("shellBindings").toMap().isEmpty());
        QCOMPARE(unsetSheet->property("catalogAvailable").toBool(), false);
        QVERIFY(!unsetSheet->property("catalogError").toString().isEmpty());
        QCOMPARE(unsetSheet->property("unavailable").toBool(), true);

        QVERIFY(QMetaObject::invokeMethod(unsetSurface.get(), "hide"));
        QVERIFY(unsetPopouts.content() == nullptr);
        unsetSurface.reset();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        QStringList unsetMessages;
        for (const auto& warning : unsetWarnings) {
            for (const auto& error : qvariant_cast<QList<QQmlError>>(warning.first())) {
                unsetMessages.append(error.toString());
            }
        }
        QVERIFY2(unsetMessages.isEmpty(), qPrintable(unsetMessages.join(QLatin1Char('\n'))));
    }
}

// The shell draws its glass with WallpaperScheme::glassSurface, and every
// Phosphor.Design surface with Theme.glassSurface. The two give one color.
void TestShellQmlCompiles::theThemeAndTheShellDrawTheSameGlass()
{
    QQmlComponent component(m_engine.get());
    component.setData(R"(
import QtQuick
import Phosphor.Design as Design
QtObject {
    id: root
    // A Binding, not an assignment: when it ends, the theme gets back the
    // value or the binding that it had.
    property real luminance: -1
    property bool active: true
    property Binding backdrop: Binding {
        target: Design.Theme
        property: "backdropLuminance"
        value: root.luminance
        when: root.active
    }
    function glass(c: color, alpha: real, luminance: real): color {
        root.luminance = luminance;
        return Design.Theme.glassSurface(c, alpha);
    }
}
)",
                      QUrl(QStringLiteral("qrc:/glass.qml")));
    auto* theme = m_engine->singletonInstance<QObject*>("Phosphor.Design", "Theme");
    QVERIFY(theme);
    const double before = theme->property("backdropLuminance").toDouble();
    std::unique_ptr<QObject> object(component.create());
    QVERIFY2(object, qPrintable(component.errorString()));
    for (const QColor surface : {QColor(0x1b, 0x20, 0x22), QColor(0xf5, 0xfa, 0xfc), QColor(0x30, 0x60, 0xe0)}) {
        for (const double opacity : {-0.5, 0.0, 0.5, 0.9, 0.95, 1.0}) {
            for (const double luminance : {-1.0, 0.0, 0.05, 0.3, 0.9, 1.0}) {
                QColor qml;
                QVERIFY(QMetaObject::invokeMethod(object.get(), "glass", Q_RETURN_ARG(QColor, qml),
                                                  Q_ARG(QColor, surface), Q_ARG(double, opacity),
                                                  Q_ARG(double, luminance)));

                const QColor native = PhosphorTheme::WallpaperScheme::glassSurface(surface, opacity, luminance);
                const auto close = [](float a, float b) {
                    return std::abs(a - b) <= 1.5f / 255.0f;
                };
                QVERIFY2(close(qml.redF(), native.redF()) && close(qml.greenF(), native.greenF())
                             && close(qml.blueF(), native.blueF()) && close(qml.alphaF(), native.alphaF()),
                         qPrintable(QStringLiteral("%1 at %2 over %3: QML %4, C++ %5")
                                        .arg(surface.name())
                                        .arg(opacity)
                                        .arg(luminance)
                                        .arg(qml.name(QColor::HexArgb), native.name(QColor::HexArgb))));
            }
        }
    }
    object->setProperty("active", false);
    QCOMPARE(theme->property("backdropLuminance").toDouble(), before);
}

// With the darkest and the lightest part of the wallpaper, the shell opens
// its glass with WallpaperScheme::openGlassSurface, and Phosphor.Design with
// Theme.openGlassSurface. The two copies give one color, in each mode and
// without the two parts.
void TestShellQmlCompiles::theThemeAndTheShellOpenTheSameGlass()
{
    QQmlComponent component(m_engine.get());
    component.setData(R"(
import QtQuick
import Phosphor.Design as Design
QtObject {
    id: root
    property real luminance: -1
    property real low: -1
    property real high: -1
    property string scheme: "dark"
    property bool active: true
    property Binding schemeBinding: Binding {
        target: Design.Theme
        property: "scheme"
        value: root.scheme
        when: root.active
    }
    property Binding backdrop: Binding {
        target: Design.Theme
        property: "backdropLuminance"
        value: root.luminance
        when: root.active
    }
    property Binding backdropLow: Binding {
        target: Design.Theme
        property: "backdropLuminanceLow"
        value: root.low
        when: root.active
    }
    property Binding backdropHigh: Binding {
        target: Design.Theme
        property: "backdropLuminanceHigh"
        value: root.high
        when: root.active
    }
    function glass(c: color, alpha: real, luminance: real, low: real, high: real): color {
        root.luminance = luminance;
        root.low = low;
        root.high = high;
        return Design.Theme.openGlassSurface(c, alpha);
    }
}
)",
                      QUrl(QStringLiteral("qrc:/open-glass.qml")));
    auto* theme = m_engine->singletonInstance<QObject*>("Phosphor.Design", "Theme");
    QVERIFY(theme);
    const QVariant before[] = {theme->property("scheme"), theme->property("backdropLuminance"),
                               theme->property("backdropLuminanceLow"), theme->property("backdropLuminanceHigh")};
    std::unique_ptr<QObject> object(component.create());
    QVERIFY2(object, qPrintable(component.errorString()));
    struct Backdrop
    {
        double mean, low, high;
    };
    for (const QString& scheme : {QStringLiteral("dark"), QStringLiteral("light")}) {
        object->setProperty("scheme", scheme);
        const bool dark = theme->property("dark").toBool();
        QCOMPARE(dark, scheme == QLatin1String("dark"));
        const QColor text = theme->property("text").value<QColor>();
        const QColor muted = theme->property("muted").value<QColor>();
        for (const QColor& surface :
             {theme->property("surface").value<QColor>(), theme->property("card").value<QColor>()}) {
            for (const double opacity : {0.5, 0.78, 0.95}) {
                for (const Backdrop b : {Backdrop{0.05, 0.001, 0.08}, Backdrop{0.25, 0.01, 0.72},
                                         Backdrop{0.02, 0.0, 1.0}, Backdrop{0.6, 0.2, 1.0}, Backdrop{0.85, 0.7, 0.95},
                                         Backdrop{0.05, 0.3, 0.4}, Backdrop{0.3, -1, -1}}) {
                    QColor qml;
                    QVERIFY(QMetaObject::invokeMethod(
                        object.get(), "glass", Q_RETURN_ARG(QColor, qml), Q_ARG(QColor, surface),
                        Q_ARG(double, opacity), Q_ARG(double, b.mean), Q_ARG(double, b.low), Q_ARG(double, b.high)));
                    const QColor native = PhosphorTheme::WallpaperScheme::openGlassSurface(
                        surface, opacity, b.mean, dark ? b.high : b.low, text, muted, dark ? 0.6 : 0.12);
                    const auto close = [](float x, float y) {
                        return std::abs(x - y) <= 1.5f / 255.0f;
                    };
                    QVERIFY2(close(qml.redF(), native.redF()) && close(qml.greenF(), native.greenF())
                                 && close(qml.blueF(), native.blueF()) && close(qml.alphaF(), native.alphaF()),
                             qPrintable(QStringLiteral("%1 at %2 over %3/%4/%5: QML %6, C++ %7")
                                            .arg(surface.name())
                                            .arg(opacity)
                                            .arg(b.mean)
                                            .arg(b.low)
                                            .arg(b.high)
                                            .arg(qml.name(QColor::HexArgb), native.name(QColor::HexArgb))));
                }
            }
        }
    }
    object->setProperty("active", false);
    QCOMPARE(theme->property("scheme"), before[0]);
    QCOMPARE(theme->property("backdropLuminance"), before[1]);
    QCOMPARE(theme->property("backdropLuminanceLow"), before[2]);
    QCOMPARE(theme->property("backdropLuminanceHigh"), before[3]);
}

// Design.Theme computes its colors again only when a color of the shell
// changes. A setting such as the radius leaves its palette alone.
void TestShellQmlCompiles::aSettingThatIsNotAColorLeavesTheThemeAlone()
{
    QQmlComponent component(m_engine.get());
    component.setData(R"(
import QtQuick
import Phosphor.Theme
import Phosphor.Design as Design
QtObject {
    property int paletteChanges: 0
    property int shellPaletteChanges: 0
    // The palette of the shell, which Appearance reads from the store.
    readonly property var shellPalette: Appearance._palette
    onShellPaletteChanged: ++shellPaletteChanges
    // The readers that the shell has: the theme and the pages of the picker.
    readonly property var first: AppearanceStore.roles
    readonly property var second: AppearanceStore.roles
    readonly property color focus: Design.Theme.focus
    readonly property color danger: Design.Theme.danger
    property list<QtObject> parts: [
        Binding {
            target: Design.Theme
            property: "palette"
            value: AppearanceStore.roles
        },
        Connections {
            target: Design.Theme
            function onPaletteChanged() {
                ++paletteChanges;
            }
        }
    ]
}
)",
                      QUrl(QStringLiteral("qrc:/rolecost.qml")));
    std::unique_ptr<QObject> object(component.create());
    QVERIFY2(object, qPrintable(component.errorString()));
    auto* store = m_engine->singletonInstance<PhosphorTheme::AppearanceStore*>("Phosphor.Theme", "AppearanceStore");
    QVERIFY(store);
    // The material also turns off the follow of the system color scheme:
    // every value comes back, also when a check fails.
    const QVariantMap saved = store->values();
    const auto restore = qScopeGuard([store, saved] {
        store->setValues(saved);
    });
    object->setProperty("paletteChanges", 0);
    object->setProperty("shellPaletteChanges", 0);
    constexpr int kChanges = 200;
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < kChanges; ++i)
        QVERIFY(store->setValue(QStringLiteral("radius"), i % 2 ? 8 : 10));
    const qint64 elapsed = timer.nsecsElapsed();
    qInfo("setValue of a setting that is not a color: %.3f ms per change", elapsed / 1e6 / kChanges);
    QCOMPARE(object->property("paletteChanges").toInt(), 0);
    QCOMPARE(object->property("shellPaletteChanges").toInt(), 0);
    QVERIFY(store->setValue(QStringLiteral("colorMode"), QStringLiteral("light")));
    QVERIFY(object->property("paletteChanges").toInt() > 0);
    QVERIFY(object->property("shellPaletteChanges").toInt() > 0);
}

QTEST_MAIN(TestShellQmlCompiles)

#include "test_shell_qml_compiles.moc"
