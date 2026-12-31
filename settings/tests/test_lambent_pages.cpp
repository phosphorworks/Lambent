// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The QML pages of the control module, with the mouse and the keys of the user, over settings files in a folder of the
// test.

#include "lambentpages.h"
#include "lambentsettings.h"
#include "notificationspage.h"
#include "trayapps.h"

#include <PhosphorControl/ApplicationController.h>
#include <PhosphorServiceUPower/UPowerHost.h>
#include <PhosphorShell/SystemStats.h>

#include <QAccessible>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusVirtualObject>
#include <QDir>
#include <QFile>
#include <QFont>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlAbstractUrlInterceptor>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QPointer>
#include <QQmlPropertyMap>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QtQml/QQmlExtensionPlugin>

#include <algorithm>
#include <memory>
#include <tuple>
#include <utility>

Q_IMPORT_QML_PLUGIN(Phosphor_DesignPlugin)
Q_IMPORT_QML_PLUGIN(Phosphor_StylePlugin)
Q_IMPORT_QML_PLUGIN(Phosphor_SettingsPlugin)
Q_IMPORT_QML_PLUGIN(org_phosphor_controlPlugin)
Q_IMPORT_QML_PLUGIN(org_phosphor_lambent_controlmodulePlugin)

/// Opens a page, and ends the test when it does not load.
#define OPEN(id)                                                                                                       \
    do {                                                                                                               \
        open(id);                                                                                                      \
        if (QTest::currentTestFailed()) {                                                                              \
            return;                                                                                                    \
        }                                                                                                              \
    } while (false)

using namespace Lambent::ControlModule;

namespace {

const QString kService = QStringLiteral("org.phosphor_works.Test.UPower");
const QString kUPowerPath = QStringLiteral("/org/freedesktop/UPower");
const QString kDisplayPath = QStringLiteral("/org/freedesktop/UPower/devices/DisplayDevice");

} // namespace

/// The pages use no Kirigami, and a computer can be without it. So the engine finds none here, also when it is
/// installed.
class NoKirigami : public QQmlAbstractUrlInterceptor
{
public:
    QUrl intercept(const QUrl& url, DataType) override
    {
        return url.path().contains(QLatin1String("/org/kde/kirigami")) ? QUrl() : url;
    }
};

/// The display device of UPower. A computer with no battery has one too, which is not present.
class FakeDisplayDevice : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.UPower.Device")
    Q_PROPERTY(bool IsPresent MEMBER isPresent)

public:
    bool isPresent = true;
};

class FakeUPower : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.UPower")
    Q_PROPERTY(bool OnBattery MEMBER isOnBattery)

public:
    bool isOnBattery = false;

public Q_SLOTS:
    QDBusObjectPath GetDisplayDevice()
    {
        return QDBusObjectPath(kDisplayPath);
    }
    QList<QDBusObjectPath> EnumerateDevices()
    {
        return {};
    }
};

/// The tray of the shell, with the apps in it.
class FakeTray : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.StatusNotifierWatcher")
    Q_PROPERTY(QStringList RegisteredStatusNotifierItems MEMBER items)

public:
    QStringList items;

Q_SIGNALS:
    void StatusNotifierItemRegistered(const QString& item);
    void StatusNotifierItemUnregistered(const QString& item);
};

class FakeTrayApp : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.StatusNotifierItem")
    Q_PROPERTY(QString Id MEMBER id)
    Q_PROPERTY(QString Title MEMBER title)

public:
    FakeTrayApp(const QString& appId, const QString& appTitle)
        : id(appId)
        , title(appTitle)
    {
    }
    QString id;
    QString title;
};

namespace {

template<typename Predicate>
[[nodiscard]] QQuickItem* findItem(QQuickItem* root, const Predicate& matches)
{
    if (matches(root)) {
        return root;
    }
    for (QQuickItem* const child : root->childItems()) {
        if (QQuickItem* const found = findItem(child, matches)) {
            return found;
        }
    }
    return nullptr;
}

} // namespace

/// An app that hangs: it takes each call and does not answer.
class HungApp : public QDBusVirtualObject
{
    Q_OBJECT

public:
    [[nodiscard]] QString introspect(const QString&) const override
    {
        return {};
    }
    bool handleMessage(const QDBusMessage&, const QDBusConnection&) override
    {
        return true;
    }
};

class TestLambentPages : public QObject
{
    Q_OBJECT

    FakeUPower m_upower;
    FakeDisplayDevice m_display;
    FakeTray m_tray;
    FakeTrayApp m_chat{QStringLiteral("chat"), QStringLiteral("Chat")};
    FakeTrayApp m_mail{QStringLiteral("mail"), QStringLiteral("Mail")};
    std::unique_ptr<TrayApps> m_trayApps;
    HungApp m_hung;
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<LambentSettings> m_settings;
    std::unique_ptr<PhosphorServiceUPower::UPowerHost> m_power;
    std::unique_ptr<NotificationRules> m_rules;
    std::unique_ptr<LambentPageController> m_controller;
    /// The other one of "idle" and "battery", when the page is one of them
    std::unique_ptr<LambentPageController> m_other;
    std::unique_ptr<PhosphorControl::ApplicationController> m_app;
    NoKirigami m_noKirigami;
    std::unique_ptr<QQmlEngine> m_engine;
    std::unique_ptr<QQuickWindow> m_window;
    /// The page, or the page of another module that has the section or the tab
    QQuickItem* m_page = nullptr;

    void write(const char* name, const QByteArray& text) const
    {
        QFile file(m_dir->filePath(QString::fromLatin1(name)));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(text), text.size());
    }
    [[nodiscard]] QByteArray bytes(const char* name) const
    {
        QFile file(m_dir->filePath(QString::fromLatin1(name)));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

    void open(const char* id)
    {
        const PageData& data = *std::ranges::find(lambentPages(), QString::fromLatin1(id), &PageData::id);
        m_settings = std::make_unique<LambentSettings>(m_dir->path());
        if (!data.slot.isEmpty()) {
            m_power = std::make_unique<PhosphorServiceUPower::UPowerHost>(QDBusConnection::sessionBus(), kService);
            m_controller = std::make_unique<IdlePageController>(data.id, *m_settings, data.entries, m_power.get());
            const QSignalSpy changes(m_controller.get(), SIGNAL(hasBatteryChanged()));
            QTRY_VERIFY(m_power->available());
            // At once: a page never shows for a moment that a battery is not there.
            QCOMPARE(changes.count(), m_display.isPresent ? 0 : 1);
            QCOMPARE(m_controller->property("hasBattery").toBool(), m_display.isPresent);
            const PageData& other = *std::ranges::find_if(lambentPages(), [&data](const PageData& page) {
                return !page.slot.isEmpty() && page.id != data.id;
            });
            m_other = std::make_unique<IdlePageController>(other.id, *m_settings, other.entries, m_power.get());
            QVERIFY(m_app->setExtensionProvider(m_other.get(), [this](const QString& page, const QString& slot) {
                QVariantList parts;
                if (page != QLatin1String("phosphor:session")) {
                    return parts;
                }
                for (const PageData& part : lambentPages()) {
                    if (!part.slot.isEmpty() && part.slot == slot) {
                        LambentPageController* const domain =
                            part.id == m_controller->id() ? m_controller.get() : m_other.get();
                        parts.append(QVariantMap{{QStringLiteral("id"), QString(QStringLiteral("lambent:") + part.id)},
                                                 {QStringLiteral("moduleId"), QStringLiteral("lambent")},
                                                 {QStringLiteral("moduleName"), QStringLiteral("Lambent")},
                                                 {QStringLiteral("name"), part.id},
                                                 {QStringLiteral("qmlSource"), sourceOf(part)},
                                                 {QStringLiteral("domain"), QVariant::fromValue(domain)}});
                    }
                }
                return parts;
            }));
        } else if (data.id == QLatin1String("bar")) {
            m_trayApps = std::make_unique<TrayApps>(QDBusConnection::sessionBus());
            m_controller = std::make_unique<BarPageController>(
                data.id, *m_settings, data.entries, m_trayApps.get(),
                std::make_unique<PhosphorShell::SystemStats>(m_dir->filePath(QStringLiteral("proc")),
                                                             m_dir->filePath(QStringLiteral("sys"))));
            QTRY_COMPARE(m_trayApps->apps().size(), m_tray.items.size());
            // The page has no part below the window, so each click arrives.
            m_window->resize(800, 1800);
        } else if (data.id == QLatin1String("dock")) {
            m_controller = std::make_unique<DockPageController>(data.id, *m_settings, data.entries);
            m_window->resize(800, 1800);
        } else if (data.id == QLatin1String("notifications")) {
            m_rules = std::make_unique<NotificationRules>(m_dir->filePath(QStringLiteral("notification-rules.json")));
            m_controller =
                std::make_unique<NotificationsPageController>(data.id, *m_settings, data.entries, m_rules.get());
        } else {
            m_controller = std::make_unique<LambentPageController>(data.id, *m_settings, data.entries);
        }
        QQmlComponent component(m_engine.get());
        QVariantMap properties{{QStringLiteral("settingsApp"), QVariant::fromValue(m_app.get())}};
        if (!data.slot.isEmpty()) {
            // As the page Session and power of Phosphor
            component.setData(R"(
                import QtQuick
                import Phosphor.Settings
                import org.phosphor.control as PhosphorControl
                SettingsFlickable {
                    id: page
                    required property PhosphorControl.ApplicationController settingsApp
                    property alias currentTabId: tabs.currentTabId
                    naturalContentHeight: tabs.implicitHeight
                    TabExtensionSlot {
                        id: tabs
                        width: page.width
                        settingsApp: page.settingsApp
                        pageId: "phosphor:session"
                        builtInTabs: [
                            {
                                "tabId": "session",
                                "title": "Idle and lock",
                                "order": 0,
                                "tabComponent": session
                            }
                        ]
                    }
                    Component {
                        id: session
                        Column {
                            width: parent ? parent.width : 0
                            ExtensionSlot {
                                width: parent.width
                                settingsApp: page.settingsApp
                                pageId: "phosphor:session"
                                slot: "idle-lock"
                            }
                        }
                    }
                })",
                              QUrl());
            properties.insert(QStringLiteral("currentTabId"),
                              data.slot == QLatin1String("tabs") ? QString(QStringLiteral("lambent:") + data.id)
                                                                 : QStringLiteral("session"));
        } else {
            component.loadUrl(sourceOf(data));
            properties.insert(QStringLiteral("controller"), QVariant::fromValue(m_controller.get()));
        }
        QObject* const page = component.createWithInitialProperties(properties);
        QVERIFY2(page, qPrintable(component.errorString()));
        m_page = qobject_cast<QQuickItem*>(page);
        QVERIFY(m_page);
        m_page->setParent(m_window.get());
        m_page->setParentItem(m_window->contentItem());
        m_page->setSize(m_window->size());
        m_window->show();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
        if (!data.slot.isEmpty()) {
            QTRY_VERIFY(row(qPrintable(data.entries.constFirst().anchor)));
        }
    }
    [[nodiscard]] static QUrl sourceOf(const PageData& page)
    {
        return QUrl(QStringLiteral("qrc:/qt/qml/org/phosphor/lambent/controlmodule/qml/") + page.qmlFile);
    }

    /// The row of a setting.
    [[nodiscard]] QQuickItem* row(const char* anchor) const
    {
        return findItem(m_page, [anchor](const QQuickItem* item) {
            return item->property("anchor").toString() == QLatin1String(anchor);
        });
    }
    /// The first control of a Qt type below @p root.
    [[nodiscard]] static QQuickItem* control(QQuickItem* root, const char* type)
    {
        return findItem(root, [type](const QQuickItem* item) {
            return item->inherits(type);
        });
    }
    [[nodiscard]] static QQuickItem* named(QQuickItem* root, const char* text)
    {
        return findItem(root, [text](const QQuickItem* item) {
            return item->property("text").toString() == QLatin1String(text) && item->isVisible();
        });
    }
    [[nodiscard]] QQuickItem* object(const char* name) const
    {
        return findItem(m_page, [name](const QQuickItem* item) {
            return item->objectName() == QLatin1String(name);
        });
    }
    void addApp(const char* id, const char* name, const QByteArray& more) const
    {
        QVERIFY(QDir(m_dir->path()).mkpath(QStringLiteral("data/applications")));
        write(QByteArray(QByteArray("data/applications/") + id + ".desktop").constData(),
              QByteArray("[Desktop Entry]\nType=Application\nExec=true\nName=") + name + "\n" + more);
    }
    [[nodiscard]] QStringList appTexts(const char* list) const
    {
        QStringList texts;
        for (const QVariant& row : object(list)->property("model").toList()) {
            texts.append(row.toMap().value(QStringLiteral("text")).toString());
        }
        return texts;
    }
    /// Opens a tab of the page.
    void openTab(const char* id) const
    {
        click(object(QByteArray(QByteArray("tab-extension-button:") + id).constData()));
        // The rows of the tab get their places with the next frame.
        QVERIFY(!m_window->grabWindow().isNull());
    }
    /// A graphics card with no name of its own.
    void addCard(const char* id, const QByteArray& vendor) const
    {
        const QString device = QStringLiteral("sys/class/drm/%1/device").arg(QLatin1String(id));
        QVERIFY(QDir(m_dir->path()).mkpath(device));
        write(QByteArray(device.toUtf8() + "/vendor").constData(), vendor);
    }
    [[nodiscard]] QStringList trayKeys() const
    {
        QStringList keys;
        for (const TrayApps::App& app : m_trayApps->apps()) {
            keys.append(app.key);
        }
        return keys;
    }
    void useTray()
    {
        const QString service = QDBusConnection::sessionBus().baseService();
        m_tray.items = {service + QStringLiteral("/chat"), service + QStringLiteral("/mail")};
    }
    [[nodiscard]] static QStringList ids(const char* text, char separator = ' ')
    {
        return QString::fromLatin1(text).split(QLatin1Char(separator));
    }
    /// The widgets of a part of the bar, with no groups.
    [[nodiscard]] QStringList widgets(const char* part) const
    {
        QStringList ids;
        for (const QVariant& group : value("barLayout").toMap().value(QLatin1String(part)).toList()) {
            ids += group.toStringList();
        }
        return ids;
    }
    void click(QQuickItem* item) const
    {
        QVERIFY(item);
        QTRY_VERIFY(item->width() > 0);
        // A new row lies on the first one until the next frame, and would take the click.
        QVERIFY(!m_window->grabWindow().isNull());
        QTest::mouseClick(m_window.get(), Qt::LeftButton, Qt::NoModifier,
                          item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint());
    }
    void type(const char* text) const
    {
        QTest::keyClick(m_window.get(), Qt::Key_A, Qt::ControlModifier);
        for (const char* key = text; *key; ++key) {
            QTest::keyClick(m_window.get(), *key);
        }
    }
    [[nodiscard]] QVariant value(const char* anchor) const
    {
        return m_controller->values()->value(QLatin1String(anchor));
    }
    /// The text that a slider shows. The unit is not in it.
    [[nodiscard]] static QString readout(QQuickItem* slider)
    {
        QVariant text;
        QMetaObject::invokeMethod(slider, "_text", Q_RETURN_ARG(QVariant, text),
                                  Q_ARG(QVariant, slider->property("value")));
        return text.toString();
    }

private Q_SLOTS:
    /// The sidebar draws the symbols of Phosphor.Design only. A name that it does not know leaves an
    /// empty space in front of the page.
    void moduleMetadataIconsAreInPhosphorDesign()
    {
        QQmlEngine engine;
        QObject* icons = engine.singletonInstance<QObject*>("Phosphor.Design", "Icons");
        QVERIFY(icons != nullptr);
        QFile file(QStringLiteral(LAMBENT_MODULE_METADATA));
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.errorString()));
        const QJsonObject metadata = QJsonDocument::fromJson(file.readAll()).object();
        QJsonArray entries = metadata.value(QLatin1String("Pages")).toArray();
        QVERIFY(!entries.isEmpty());
        entries.append(metadata);
        for (const QString& list : {QStringLiteral("Categories"), QStringLiteral("Extensions")}) {
            const QJsonArray optional = metadata.value(list).toArray();
            for (const QJsonValue& entry : optional) {
                if (entry.toObject().contains(QLatin1String("Icon"))) {
                    entries.append(entry);
                }
            }
        }
        QStringList unknown;
        for (const QJsonValue& entry : std::as_const(entries)) {
            const QString icon = entry.toObject().value(QLatin1String("Icon")).toString();
            bool isKnown = false;
            QVERIFY(QMetaObject::invokeMethod(icons, "has", Q_RETURN_ARG(bool, isKnown), Q_ARG(QString, icon)));
            if (!isKnown) {
                unknown.append(entry.toObject().value(QLatin1String("Id")).toString() + QLatin1String(": ") + icon);
            }
        }
        QCOMPARE(unknown, QStringList());
    }

    void initTestCase()
    {
        qDBusRegisterMetaType<QList<QDBusObjectPath>>();
        QDBusConnection bus = QDBusConnection::sessionBus();
        QVERIFY(bus.registerObject(kUPowerPath, &m_upower,
                                   QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllProperties));
        QVERIFY(bus.registerObject(kDisplayPath, &m_display, QDBusConnection::ExportAllProperties));
        QVERIFY(bus.registerService(kService));
        QVERIFY(bus.registerObject(QStringLiteral("/StatusNotifierWatcher"), &m_tray,
                                   QDBusConnection::ExportAllProperties | QDBusConnection::ExportAllSignals));
        QVERIFY(bus.registerObject(QStringLiteral("/chat"), &m_chat, QDBusConnection::ExportAllProperties));
        QVERIFY(bus.registerObject(QStringLiteral("/mail"), &m_mail, QDBusConnection::ExportAllProperties));
        QVERIFY(bus.registerService(QStringLiteral("org.kde.StatusNotifierWatcher")));
    }
    void init()
    {
        QTest::failOnWarning();
        m_display.isPresent = true;
        m_tray.items.clear();
        m_dir = std::make_unique<QTemporaryDir>();
        // The installed apps of the test.
        qputenv("XDG_DATA_HOME", m_dir->filePath(QStringLiteral("data")).toUtf8());
        qputenv("XDG_DATA_DIRS", m_dir->filePath(QStringLiteral("data-system")).toUtf8());
        m_app = std::make_unique<PhosphorControl::ApplicationController>();
        m_engine = std::make_unique<QQmlEngine>();
        m_engine->addUrlInterceptor(&m_noKirigami);
        m_window = std::make_unique<QQuickWindow>();
        m_window->resize(800, 900);
    }
    void cleanup()
    {
        m_page = nullptr;
        m_window.reset();
        m_engine.reset();
        m_other.reset();
        m_controller.reset();
        m_rules.reset();
        m_power.reset();
        m_trayApps.reset();
        m_settings.reset();
        m_app.reset();
    }

    // Each row of the module data is on the page, and the search finds it.
    void eachSettingHasItsRow_data()
    {
        QTest::addColumn<QByteArray>("id");
        QTest::addColumn<QByteArray>("file");
        QTest::addColumn<QByteArray>("text");
        QTest::newRow("lock screen") << QByteArray("lock-screen") << QByteArray() << QByteArray();
        QTest::newRow("night light") << QByteArray("night-light") << QByteArray() << QByteArray();
        QTest::newRow("night light with the sun")
            << QByteArray("night-light") << QByteArray("nightlight.json") << QByteArray(R"({"schedule": "automatic"})");
        QTest::newRow("bar") << QByteArray("bar") << QByteArray() << QByteArray();
        QTest::newRow("dock") << QByteArray("dock") << QByteArray() << QByteArray();
        QTest::newRow("notifications") << QByteArray("notifications") << QByteArray() << QByteArray();
        QTest::newRow("idle") << QByteArray("idle") << QByteArray() << QByteArray();
        QTest::newRow("battery") << QByteArray("battery") << QByteArray() << QByteArray();
    }
    void eachSettingHasItsRow()
    {
        QFETCH(const QByteArray, id);
        QFETCH(const QByteArray, file);
        if (!file.isEmpty()) {
            QFETCH(const QByteArray, text);
            write(file.constData(), text);
        }
        OPEN(id.constData());
        // The search has the name of the module before an anchor on a page of another module.
        const QString scope = m_other ? QStringLiteral("lambent:") : QString();
        for (const QString& anchor : m_controller->anchors()) {
            QTRY_VERIFY2(m_page->property("_searchAnchors").toMap().contains(scope + anchor), qPrintable(anchor));
        }
        QVERIFY(!m_controller->isDirty());
    }

    void aSwitchAndAChoiceWrite()
    {
        write("appearance.json", R"({"version": 1, "settings": {"dockIconSize": 37}})");
        OPEN("lock-screen");
        QQuickItem* const media = control(row("lockMedia"), "QQuickSwitch");
        QCOMPARE(media->property("checked"), QVariant(false));
        QCOMPARE(row("lockMedia")->property("modified"), QVariant(false));
        click(media);
        QCOMPARE(value("lockMedia"), QVariant(true));
        QCOMPARE(row("lockMedia")->property("modified"), QVariant(true));
        click(named(row("lockLayout"), "Split"));
        QCOMPARE(value("lockLayout"), QVariant(QStringLiteral("split")));

        const QQuickItem* const choice = findItem(row("lockLayout"), [](const QQuickItem* item) {
            return item->inherits("QQuickControl") && item->property("options").isValid();
        });
        QCOMPARE(choice->property("value"), QVariant(QStringLiteral("split")));

        // The controls follow the values again after the user used them.
        m_controller->discard();
        QCOMPARE(media->property("checked"), QVariant(false));
        QCOMPARE(choice->property("value"), QVariant(QStringLiteral("centered")));

        click(named(row("lockLayout"), "Split"));
        m_controller->apply();
        const QJsonObject saved =
            QJsonDocument::fromJson(bytes("appearance.json")).object().value(QLatin1String("settings")).toObject();
        QCOMPARE(saved.value(QLatin1String("lockLayout")), QJsonValue(QStringLiteral("split")));
        QCOMPARE(saved.value(QLatin1String("dockIconSize")), QJsonValue(37));
    }

    void theTabsHaveTheirOrderAndTheFirstIsOpen()
    {
        OPEN("bar");
        QVERIFY(!m_window->grabWindow().isNull());
        QVERIFY(object("tab-extension-pane:bar")->isVisible());
        qreal last = -1;
        for (const char* const id : {"bar", "tray", "usage", "media"}) {
            const QQuickItem* const button = object(QByteArray(QByteArray("tab-extension-button:") + id).constData());
            QVERIFY2(button, id);
            const qreal x = button->mapToItem(m_page, QPointF()).x();
            QVERIFY2(x > last, id);
            last = x;
        }
    }

    // The page names each widget that the shell has, and no other one.
    void thePageKnowsTheWidgetsOfTheShell()
    {
        QFile source(QStringLiteral(LAMBENT_BAR_SOURCE));
        QVERIFY(source.open(QIODevice::ReadOnly));
        const QString text = QString::fromUtf8(source.readAll());
        const QRegularExpression entry(
            QStringLiteral("\\{QStringLiteral\\(\"(\\w+)\"\\), QStringLiteral\\(\"[^\"]+\"\\), QStringLiteral"));
        QStringList inShell;
        for (const QRegularExpressionMatch& match : entry.globalMatch(text)) {
            inShell.append(match.captured(1));
        }
        QVERIFY(inShell.size() > 10);
        OPEN("bar");
        const QQuickItem* const editor = findItem(m_page, [](const QQuickItem* item) {
            return item->property("known").isValid();
        });
        QVERIFY(editor);
        QStringList onPage;
        for (const QVariant& widget : editor->property("known").toList()) {
            onPage.append(widget.toMap().value(QStringLiteral("id")).toString());
        }
        inShell.sort();
        onPage.sort();
        QCOMPARE(onPage, inShell);
    }

    void theWidgetsMoveAndGo()
    {
        write(
            "appearance.json",
            R"({"version": 1, "settings": {"barLayout": {"left": [["launcher", "strange"], ["clock"]], "center": [], "right": [["power"]]}}})");
        OPEN("bar");
        QCOMPARE(widgets("left"), ids("launcher strange clock"));
        QVERIFY(!m_controller->isDirty());
        // The page does not know this widget, so it shows the ID.
        QVERIFY(named(object("barWidgets"), "strange") || findItem(object("barWidgets"), [](const QQuickItem* item) {
                    return item->property("text").toString() == QLatin1String("strange");
                }));

        QVERIFY(QMetaObject::invokeMethod(object("barWidgets"), "move", Q_ARG(int, 2), Q_ARG(int, 0)));
        QCOMPARE(widgets("left"), ids("clock launcher strange"));
        // The list follows the value again after a move.
        m_controller->discard();
        QCOMPARE(object("barWidgets")->property("model").toList().first().toMap().value(QStringLiteral("id")),
                 QVariant(QStringLiteral("launcher")));

        click(object("remove-clock"));
        QCOMPARE(widgets("left"), ids("launcher strange"));
        QTRY_VERIFY(object("remove-strange")->hasActiveFocus());
        QCOMPARE(object("remove-strange")->property("text"), QVariant(QStringLiteral("Remove strange from the bar")));

        QCOMPARE(object("move-launcher")->property("text"), QVariant(QStringLiteral("Move Launcher to another part")));
        click(object("move-launcher"));
        QTRY_VERIFY(object("widgetMenu")->property("shown").toBool());
        QTest::keyClick(m_window.get(), Qt::Key_Return);
        QCOMPARE(widgets("center"), ids("launcher"));
        QCOMPARE(widgets("right"), ids("power"));

        click(named(object("barPart"), "Center"));
        QVERIFY(object("remove-launcher"));
        click(object("remove-launcher"));
        QCOMPARE(widgets("center"), QStringList());
        // No row is left, so the button for a new widget has the focus.
        QTRY_VERIFY(object("addWidget")->hasActiveFocus());
        QVERIFY(named(m_page, "No widgets in this section"));
    }

    void anAppIconHasAChoiceAndAPlace()
    {
        useTray();
        write("appearance.json",
              R"({"version": 1, "settings": {"trayVisibility": {"id:gone": "hidden", "id:chat": "pinned"}}})");
        OPEN("bar");
        openTab("tray");
        QTRY_VERIFY(object("policy-id:chat") && object("policy-id:mail"));
        // An app that does not run keeps its row.
        QCOMPARE(object("policy-id:gone")->property("policy"), QVariant(QStringLiteral("hidden")));
        QCOMPARE(object("policy-id:mail")->property("policy"), QVariant(QStringLiteral("auto")));

        QQuickItem* const list = control(object("policy-id:chat"), "QQuickComboBox");
        QCOMPARE(list->property("displayText"), QVariant(QStringLiteral("Pinned")));
        list->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(m_window.get(), Qt::Key_Up);
        // The usual choice has no entry.
        QCOMPARE(value("trayVisibility").toMap(), QVariantMap({{QStringLiteral("id:gone"), QStringLiteral("hidden")}}));
        QCOMPARE(list->property("displayText"), QVariant(QStringLiteral("Automatic")));

        const auto grip = [this](const char* name) {
            return findItem(object(name), [](const QQuickItem* item) {
                return item->property("iconName").toString() == QLatin1String("grip");
            });
        };
        grip("policy-id:chat")->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(m_window.get(), Qt::Key_Down, Qt::AltModifier);
        QCOMPARE(value("trayOrder").toStringList(), ids("id:mail id:chat id:gone"));
        QTRY_VERIFY(grip("policy-id:chat")->hasActiveFocus());
    }

    // A reset takes the only trace of an app that does not run. Its row stays until Apply.
    void aRowDoesNotGoUnderTheUser()
    {
        write("appearance.json",
              R"({"version": 1, "settings": {"trayVisibility": {"id:gone": "hidden", "id:zzz": "pinned"}}})");
        OPEN("bar");
        openTab("tray");
        QQuickItem* const list = control(object("policy-id:gone"), "QQuickComboBox");
        QVERIFY(list);
        list->forceActiveFocus(Qt::TabFocusReason);
        for (int i = 0; i < 3; ++i) {
            QTest::keyClick(m_window.get(), Qt::Key_Up);
        }
        QCOMPARE(value("trayVisibility").toMap(), QVariantMap({{QStringLiteral("id:zzz"), QStringLiteral("pinned")}}));
        QVERIFY(object("policy-id:gone"));
        QVERIFY(!m_window->grabWindow().isNull());
        QVERIFY(object("policy-id:gone")->y() < object("policy-id:zzz")->y());
        QVERIFY(list->hasActiveFocus());
        m_controller->apply();
        QTRY_VERIFY(!object("policy-id:gone"));
    }

    // An app that starts or stops changes only its own row.
    void theRowsStayWhenAnAppComesOrGoes()
    {
        useTray();
        const QString mail = m_tray.items.takeLast();
        OPEN("bar");
        openTab("tray");
        QTRY_VERIFY(object("policy-id:chat"));
        QVERIFY(!object("policy-id:mail"));
        const QPointer<QQuickItem> list = control(object("policy-id:chat"), "QQuickComboBox");
        list->forceActiveFocus(Qt::TabFocusReason);

        m_tray.items.prepend(mail);
        Q_EMIT m_tray.StatusNotifierItemRegistered(mail);
        QTRY_VERIFY(object("policy-id:mail"));
        QVERIFY(!m_window->grabWindow().isNull());
        QVERIFY(object("policy-id:mail")->y() < object("policy-id:chat")->y());
        QVERIFY(list && list->hasActiveFocus());

        m_tray.items.removeOne(mail);
        Q_EMIT m_tray.StatusNotifierItemUnregistered(mail);
        QTRY_VERIFY(!object("policy-id:mail"));
        QVERIFY(list && list->hasActiveFocus());
    }

    void theTrayCanStartAndStop()
    {
        QDBusConnection bus = QDBusConnection::sessionBus();
        const QString name = QStringLiteral("org.kde.StatusNotifierWatcher");
        QVERIFY(bus.unregisterService(name));
        useTray();
        m_trayApps = std::make_unique<TrayApps>(bus);
        // Longer than the read of a tray that is there.
        QTest::qWait(50);
        const bool isEmpty = m_trayApps->apps().isEmpty();
        QVERIFY(bus.registerService(name));
        QVERIFY(isEmpty);
        QTRY_COMPARE(trayKeys(), ids("id:chat id:mail"));
        QVERIFY(bus.unregisterService(name));
        QTRY_COMPARE(trayKeys(), QStringList());
        QVERIFY(bus.registerService(name));
        QTRY_COMPARE(trayKeys(), ids("id:chat id:mail"));
    }

    // An app that hangs, one that is gone, one with a second icon and one with a name that the store refuses.
    void aFaultyAppDoesNotHideTheOtherOnes()
    {
        const QString peer = QStringLiteral("hung");
        QDBusConnection other = QDBusConnection::connectToBus(QDBusConnection::SessionBus, peer);
        QVERIFY(other.registerVirtualObject(QStringLiteral("/hung"), &m_hung));
        FakeTrayApp faulty{QString(), QStringLiteral("two\nlines")};
        QDBusConnection bus = QDBusConnection::sessionBus();
        QVERIFY(bus.registerObject(QStringLiteral("/faulty"), &faulty, QDBusConnection::ExportAllProperties));
        useTray();
        const QString service = bus.baseService();
        m_tray.items = QStringList{other.baseService() + QStringLiteral("/hung"),
                                   QStringLiteral("org.phosphor_works.Test.Gone/item"),
                                   service + QStringLiteral("/faulty"), service + QStringLiteral("/chat")}
            + m_tray.items;
        m_trayApps = std::make_unique<TrayApps>(bus);
        QTRY_COMPARE(trayKeys(), ids("id:chat id:mail"));
        bus.unregisterObject(QStringLiteral("/faulty"));
        QDBusConnection::disconnectFromBus(peer);
    }

    // The cards come after the page. The list keeps the choice of the file, and one key goes to the next card.
    void theGraphicsCardsComeLater()
    {
        addCard("card0", "0x1002");
        addCard("card1", "0x1002");
        addCard("card2", "0x8086");
        write("appearance.json", R"({"version": 1, "settings": {"statsGpuId": "card1"}})");
        OPEN("bar");
        openTab("usage");
        QQuickItem* const list = control(row("statsGpuId"), "QQuickComboBox");
        QTRY_COMPARE(list->property("count"), QVariant(4));
        QCOMPARE(list->property("displayText"), QVariant(QStringLiteral("AMD GPU (card1)")));
        QCOMPARE(list->property("currentIndex"), QVariant(2));
        list->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(m_window.get(), Qt::Key_Down);
        QCOMPARE(value("statsGpuId"), QVariant(QStringLiteral("card2")));
        QCOMPARE(list->property("displayText"), QVariant(QStringLiteral("Intel GPU")));

        // The open list has the complete text of each card, also after the font grows.
        QObject* const popup = list->property("popup").value<QObject*>();
        const auto fits = [list, popup] {
            const QFontMetricsF metrics(list->property("font").value<QFont>());
            return popup->property("width").toReal() > metrics.horizontalAdvance(QStringLiteral("AMD GPU (card1)"));
        };
        QVERIFY(fits());
        QFont font = list->property("font").value<QFont>();
        font.setPixelSize(4 * font.pixelSize());
        QVERIFY(list->setProperty("font", font));
        QVERIFY(fits());
    }

    void aStatusIconHasAChoiceAndAPlace()
    {
        OPEN("bar");
        openTab("tray");
        const QStringList order = value("statusOrder").toStringList();
        QQuickItem* const wifi = object("policy-wifi");
        QVERIFY(wifi);
        const QString before = wifi->property("policy").toString();
        click(named(wifi, "Hidden"));
        QCOMPARE(value("statusVisibility").toMap().value(QStringLiteral("wifi")), QVariant(QStringLiteral("hidden")));
        QCOMPARE(wifi->property("modified"), QVariant(true));
        QVERIFY(QMetaObject::invokeMethod(wifi, "reset"));
        QCOMPARE(wifi->property("policy").toString(), before);
        QVERIFY(!m_controller->isDirty());
        // Each icon has a name that is not its ID.
        for (const QString& id : order) {
            const QQuickItem* const row = object((QStringLiteral("policy-") + id).toUtf8().constData());
            QVERIFY2(row, qPrintable(id));
            QVERIFY2(row->property("text").toString() != id, qPrintable(id));
        }
    }

    // The bar shows one value at least and three at most.
    void theShownValuesHaveLimits()
    {
        write("appearance.json", R"({"version": 1, "settings": {"statsMetrics": ["memory"]}})");
        OPEN("bar");
        openTab("usage");
        QVERIFY(!object("metric-memory")->isEnabled());
        click(control(object("metric-cpu"), "QQuickSwitch"));
        QVERIFY(object("metric-memory")->isEnabled());
        click(control(object("metric-gpu"), "QQuickSwitch"));
        QCOMPARE(value("statsMetrics").toStringList(), ids("memory cpu gpu"));
        QVERIFY(!object("metric-network")->isEnabled());
        click(control(object("metric-memory"), "QQuickSwitch"));
        QCOMPARE(value("statsMetrics").toStringList(), ids("cpu gpu"));
        QVERIFY(object("metric-network")->isEnabled());
    }

    // A change of another row leaves a value with no option or step of its own.
    void theBarShowsTheRealValues()
    {
        addCard("card0", "0x8086");
        write("appearance.json",
              R"({"version": 1, "settings": {"statsGpuId": "gone-card", "barInset": 7, "trayLimit": 3}})");
        OPEN("bar");
        openTab("usage");
        const QQuickItem* const cards = control(row("statsGpuId"), "QQuickComboBox");
        QTRY_COMPARE(cards->property("count"), QVariant(2));
        QCOMPARE(cards->property("displayText"), QVariant(QStringLiteral("gone-card")));
        QCOMPARE(cards->property("currentIndex"), QVariant(-1));
        openTab("tray");
        QQuickItem* const limit = control(row("trayLimit"), "QQuickSpinBox");
        QCOMPARE(limit->property("value"), QVariant(3));
        limit->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(m_window.get(), Qt::Key_Up);
        QCOMPARE(value("trayLimit"), QVariant(4));
        m_controller->discard();
        QCOMPARE(limit->property("value"), QVariant(3));

        openTab("media");
        click(named(row("visualizer"), "Halo"));
        m_controller->apply();
        const QJsonObject saved =
            QJsonDocument::fromJson(bytes("appearance.json")).object().value(QLatin1String("settings")).toObject();
        QCOMPARE(saved.value(QLatin1String("visualizer")), QJsonValue(QStringLiteral("halo")));
        QCOMPARE(saved.value(QLatin1String("statsGpuId")), QJsonValue(QStringLiteral("gone-card")));
        QCOMPARE(saved.value(QLatin1String("barInset")), QJsonValue(7));
        QCOMPARE(saved.value(QLatin1String("trayLimit")), QJsonValue(3));
    }

    // The dock is off until the user turns it on. A magnification of 100 % is none.
    void theDockShowsTheRealValues()
    {
        write("appearance.json", R"({"version": 1, "settings": {"dockIconSize": 37, "dockMagnify": 100}})");
        OPEN("dock");
        QQuickItem* const size = control(row("dockIconSize"), "QQuickSlider");
        QQuickItem* const magnify = control(row("dockMagnify"), "QQuickSlider");
        QVERIFY(!size->isEnabled());
        click(object("dockEnabled"));
        QCOMPARE(value("dockEnabled"), QVariant(true));
        QVERIFY(size->isEnabled());
        QCOMPARE(size->property("value"), QVariant(37.0));
        QCOMPARE(readout(magnify), QStringLiteral("Off"));
        m_controller->apply();
        const QJsonObject saved =
            QJsonDocument::fromJson(bytes("appearance.json")).object().value(QLatin1String("settings")).toObject();
        QCOMPARE(saved.value(QLatin1String("dockIconSize")), QJsonValue(37));
        QCOMPARE(saved.value(QLatin1String("dockMagnify")), QJsonValue(100));

        magnify->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(m_window.get(), Qt::Key_Right);
        QCOMPARE(value("dockMagnify"), QVariant(110));
        QCOMPARE(readout(magnify), QStringLiteral("110"));
        // The slider shows its unit for a number, and not for the word.
        const auto unit = [magnify] {
            return named(magnify, "%");
        };
        QTRY_VERIFY(unit());
        QTest::keyClick(m_window.get(), Qt::Key_Left);
        QCOMPARE(readout(magnify), QStringLiteral("Off"));
        QTRY_VERIFY(!unit());
    }

    void thePinnedAppsHaveTheirNames()
    {
        addApp("org.test.Web", "Web", "Categories=WebBrowser;\n");
        // The desktop hides this one, but it is there.
        addApp("org.test.Hidden", "Hidden", "NoDisplay=true\n");
        // This one is removed, and its file stays.
        addApp("org.test.Old", "Old", "TryExec=/none/old\n");
        write(
            "appearance.json",
            R"({"version": 1, "settings": {"pinnedApps": ["gone.app.Paint", "org.test.Old", "org.test.Hidden.desktop", "org.test.Web"]}})");
        OPEN("dock");
        QTRY_COMPARE(appTexts("pinnedApps"), ids("Paint (not installed)|Old (not installed)|Hidden|Web", '|'));
        QCOMPARE(object("remove-org.test.Web")->property("text"),
                 QVariant(QStringLiteral("Remove Web from the pinned apps")));
        const QVariantMap web = object("pinnedApps")->property("model").toList().last().toMap();
        QCOMPARE(web.value(QStringLiteral("icon")), QVariant(QStringLiteral("globe")));
        // There is no app to pin.
        QVERIFY(!object("pinApp")->isEnabled());
        QVERIFY(!m_controller->isDirty());

        // An app that comes later gets its name, and its row stays.
        const QPointer<QQuickItem> row = object("remove-org.test.Web");
        addApp("org.test.Notes", "Notes", "");
        QTRY_VERIFY(object("pinApp")->isEnabled());
        QVERIFY(row);
    }

    void theUserPinsAnApp()
    {
        addApp("org.test.Web", "Web", "");
        addApp("org.test.Notes", "notes", "");
        addApp("org.test.Mail", "Mail", "");
        // The shell refuses an ID with more than 128 characters.
        addApp(QByteArray(129, 'x').constData(), "Long", "");
        // The dock finds the app of an ID that has only the last part.
        write("appearance.json", R"({"version": 1, "settings": {"pinnedApps": ["Mail"], "dockIconSize": 37}})");
        OPEN("dock");
        QTRY_VERIFY(object("pinApp")->isEnabled());
        click(object("pinApp"));
        QTRY_VERIFY(object("pinMenu")->property("shown").toBool());
        QStringList labels;
        for (const QVariant& entry : object("pinMenu")->property("items").toList()) {
            labels.append(entry.toMap().value(QStringLiteral("label")).toString());
        }
        QCOMPARE(labels, ids("notes Web"));
        QTest::keyClick(m_window.get(), Qt::Key_Down);
        QTest::keyClick(m_window.get(), Qt::Key_Return);
        QCOMPARE(value("pinnedApps").toStringList(), ids("Mail org.test.Web"));
        QTRY_VERIFY(object("pinApp")->hasActiveFocus());

        QVERIFY(QMetaObject::invokeMethod(object("pinnedApps"), "move", Q_ARG(int, 1), Q_ARG(int, 0)));
        QCOMPARE(value("pinnedApps").toStringList(), ids("org.test.Web Mail"));
        m_controller->apply();
        const QJsonObject saved =
            QJsonDocument::fromJson(bytes("appearance.json")).object().value(QLatin1String("settings")).toObject();
        QCOMPARE(saved.value(QLatin1String("pinnedApps")),
                 QJsonValue(QJsonArray{QStringLiteral("org.test.Web"), QStringLiteral("Mail")}));

        // The new rows get their places with the next frame.
        QVERIFY(!m_window->grabWindow().isNull());
        click(object("remove-org.test.Web"));
        QCOMPARE(value("pinnedApps").toStringList(), ids("Mail"));
        QTRY_VERIFY(object("remove-Mail")->hasActiveFocus());
        click(object("remove-Mail"));
        QCOMPARE(value("pinnedApps").toStringList(), QStringList());
        QTRY_VERIFY(object("pinApp")->hasActiveFocus());
        QVERIFY(named(m_page, "No pinned apps"));
    }

    // The shell refuses a list with more than 64 apps.
    void theListOfPinnedAppsCanBeFull()
    {
        addApp("org.test.Web", "Web", "");
        QJsonArray pins;
        for (int i = 0; i < 64; ++i) {
            pins.append(QStringLiteral("app%1").arg(i));
        }
        const QJsonObject settings{{QStringLiteral("pinnedApps"), pins}};
        write("appearance.json",
              QJsonDocument(QJsonObject{{QStringLiteral("version"), 1}, {QStringLiteral("settings"), settings}})
                  .toJson());
        OPEN("dock");
        QTRY_COMPARE(appTexts("pinnedApps").first(), QStringLiteral("App0 (not installed)"));
        QVERIFY(!object("pinApp")->isEnabled());
        auto* const page = qobject_cast<DockPageController*>(m_controller.get());
        page->unpinApp(QStringLiteral("app0"));
        QVERIFY(object("pinApp")->isEnabled());
        page->pinApp(QStringLiteral("org.test.Web"));
        QVERIFY(!object("pinApp")->isEnabled());
        QCOMPARE(value("pinnedApps").toStringList().size(), 64);
        QCOMPARE(value("pinnedApps").toStringList().last(), QStringLiteral("org.test.Web"));
    }

    void theLastAppToPinLeavesTheFocusInTheList()
    {
        addApp("org.test.Web", "Web", "");
        OPEN("dock");
        QTRY_VERIFY(object("pinApp")->isEnabled());
        click(object("pinApp"));
        QTRY_VERIFY(object("pinMenu")->property("shown").toBool());
        QTest::keyClick(m_window.get(), Qt::Key_Return);
        QCOMPARE(value("pinnedApps").toStringList(), ids("org.test.Web"));
        QVERIFY(!object("pinApp")->isEnabled());
        QTRY_VERIFY(object("remove-org.test.Web")->hasActiveFocus());
    }

    // The section is the last one of the page, so its menu opens below the edge of a small window.
    void theMenuComesIntoView()
    {
        for (int i = 0; i < 40; ++i) {
            addApp(QByteArray("org.test.App" + QByteArray::number(i)).constData(), "App", "");
        }
        OPEN("dock");
        m_window->resize(800, 600);
        m_page->setSize(m_window->size());
        QTRY_VERIFY(object("pinApp")->isEnabled());
        QVERIFY(!m_window->grabWindow().isNull());
        m_page->setProperty("contentY", m_page->property("contentHeight").toReal() - m_page->height());
        const QVariant pageHeight = m_page->property("contentHeight");
        const auto bottomOf = [this](QQuickItem* item) {
            return item->mapToItem(m_page, QPointF(0, item->height())).y();
        };
        click(object("pinApp"));
        QTRY_VERIFY(object("pinMenu")->property("shown").toBool());
        QTRY_VERIFY(object("pinMenu")->height() > 200);
        QTRY_VERIFY(bottomOf(object("pinMenu")) <= m_page->height() + 1);
        QVERIFY(object("pinApp")->mapToItem(m_page, QPointF()).y() >= 0);
        // The space goes with the menu.
        QTest::keyClick(m_window.get(), Qt::Key_Escape);
        QTRY_COMPARE(m_page->property("contentHeight"), pageHeight);
        QTRY_VERIFY(m_page->property("contentY").toReal() <= pageHeight.toReal() - m_page->height() + 1);
    }

    // The end of the list is below the edge of the window, but the menu of its first row is not.
    void aMenuInViewDoesNotScrollThePage()
    {
        OPEN("bar");
        click(named(object("barPart"), "Right"));
        m_window->resize(800, 400);
        m_page->setSize(m_window->size());
        QVERIFY(!m_window->grabWindow().isNull());
        QQuickItem* const list = object("barWidgets");
        QVERIFY(list->mapToItem(m_page, QPointF(0, list->height())).y() > m_page->height());
        const QVariant position = m_page->property("contentY");
        const QString first = widgets("right").first();
        click(object(QByteArray("move-" + first.toUtf8()).constData()));
        QTRY_VERIFY(object("widgetMenu")->property("shown").toBool());
        QVERIFY(!m_window->grabWindow().isNull());
        QCOMPARE(m_page->property("contentY"), position);
    }

    // A long menu scrolls, and does not make the page as high as the menu.
    void aLongMenuScrolls()
    {
        for (int i = 0; i < 40; ++i) {
            addApp(QByteArray("org.test.App" + QByteArray::number(i)).constData(), "App", "");
        }
        OPEN("dock");
        QTRY_VERIFY(object("pinApp")->isEnabled());
        click(object("pinApp"));
        QTRY_VERIFY(object("pinMenu")->property("shown").toBool());
        QQuickItem* const flick = findItem(object("pinMenu"), [](const QQuickItem* item) {
            return item->objectName() == QLatin1String("menuFlick");
        });
        QTRY_VERIFY(flick->height() > 0);
        QVERIFY(flick->property("contentHeight").toReal() > 3 * flick->height());
        QVERIFY(flick->height() > 200);
    }

    void aRuleShowsTheRealTime()
    {
        write("notification-rules.json", R"({"version": 1, "rules": [
            {"appId": "org.test.Chat", "appName": "Chat", "icon": "chat", "suppress": false, "timeout": 7500},
            {"appId": "org.test.Game", "appName": "Game", "icon": "bell", "suppress": true, "timeout": 3000},
            {"appId": "org.test.Web", "appName": "Web", "icon": "globe", "suppress": false, "timeout": 0}
        ]})");
        OPEN("notifications");
        QQuickItem* const chat = control(object("rule-org.test.Chat"), "QQuickComboBox");
        QQuickItem* const game = control(object("rule-org.test.Game"), "QQuickComboBox");
        QCOMPARE(object("rule-org.test.Game")->property("text"), QVariant(QStringLiteral("Game")));
        QCOMPARE(chat->property("displayText"), QVariant(QStringLiteral("7.5 s")));
        QCOMPARE(game->property("displayText"), QVariant(QStringLiteral("Hidden")));
        QCOMPARE(control(object("rule-org.test.Web"), "QQuickComboBox")->property("displayText"),
                 QVariant(QStringLiteral("Until dismissed")));
        QVERIFY(!m_rules->isDirty());

        // From "Hidden", the key goes to the option before it.
        game->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(m_window.get(), Qt::Key_Up);
        QCOMPARE(game->property("displayText"), QVariant(QStringLiteral("Until dismissed")));
        QTest::keyClick(m_window.get(), Qt::Key_Up);
        QCOMPARE(game->property("displayText"), QVariant(QStringLiteral("10 s")));
        QVERIFY(m_rules->isDirty());
        // A hidden app keeps its time.
        QTest::keyClick(m_window.get(), Qt::Key_End);
        QCOMPARE(game->property("displayText"), QVariant(QStringLiteral("Hidden")));
        m_rules->apply();
        const QJsonArray saved =
            QJsonDocument::fromJson(bytes("notification-rules.json")).object().value(QLatin1String("rules")).toArray();
        QCOMPARE(saved.at(0)[QLatin1String("timeout")], QJsonValue(7500));
        QCOMPARE(saved.at(1)[QLatin1String("suppress")], QJsonValue(true));
        QCOMPARE(saved.at(1)[QLatin1String("timeout")], QJsonValue(10000));
    }

    void theUserAddsARule()
    {
        addApp("org.test.Web", "Web", "");
        addApp("org.test.Chat", "Chat", "");
        // The library cuts an ID with more than 128 characters.
        addApp(QByteArray(129, 'x').constData(), "Long", "");
        OPEN("notifications");
        QVERIFY(named(m_page, "No app rules"));
        QTRY_VERIFY(object("addFirstRule")->isEnabled());
        click(object("addFirstRule"));
        QTRY_VERIFY(object("ruleMenu")->property("shown").toBool());
        QStringList labels;
        for (const QVariant& entry : object("ruleMenu")->property("items").toList()) {
            labels.append(entry.toMap().value(QStringLiteral("label")).toString());
        }
        QCOMPARE(labels, ids("Chat Web"));
        QTest::keyClick(m_window.get(), Qt::Key_Return);
        QVERIFY(m_rules->model()->hasRule(QStringLiteral("org.test.Chat")));
        QVERIFY(!named(m_page, "No app rules"));
        QQuickItem* const chat = control(object("rule-org.test.Chat"), "QQuickComboBox");
        QCOMPARE(object("rule-org.test.Chat")->property("text"), QVariant(QStringLiteral("Chat")));
        QCOMPARE(chat->property("displayText"), QVariant(QStringLiteral("App default")));
        // The button that opened the menu is gone.
        QTRY_VERIFY(chat->hasActiveFocus());

        // The rows get their places with the next frame.
        QVERIFY(!m_window->grabWindow().isNull());
        click(object("addRule"));
        QTRY_VERIFY(object("ruleMenu")->property("shown").toBool());
        QTest::keyClick(m_window.get(), Qt::Key_Escape);
        QTRY_VERIFY(object("addRule")->hasActiveFocus());
        click(object("addRule"));
        QTRY_VERIFY(object("ruleMenu")->property("shown").toBool());
        QTest::keyClick(m_window.get(), Qt::Key_Return);
        QCOMPARE(m_rules->model()->rowCount(), 2);
        // Each app has a rule now.
        QVERIFY(!object("addRule")->isEnabled());

        QVERIFY(!m_window->grabWindow().isNull());
        click(object("remove-org.test.Web"));
        QCOMPARE(m_rules->model()->rowCount(), 1);
        QTRY_VERIFY(object("remove-org.test.Chat")->hasActiveFocus());
        click(object("remove-org.test.Chat"));
        QTRY_VERIFY(object("addFirstRule")->hasActiveFocus());
        QVERIFY(!m_rules->isDirty());
    }

    void aNewRuleComesIntoView()
    {
        QJsonArray rules;
        for (int i = 0; i < 40; ++i) {
            rules.append(QJsonObject{{QStringLiteral("appId"), QStringLiteral("app%1").arg(i)}});
        }
        write("notification-rules.json",
              QJsonDocument(QJsonObject{{QStringLiteral("version"), 1}, {QStringLiteral("rules"), rules}}).toJson());
        // Two apps with the same name have their IDs too.
        addApp("org.test.Web", "Web", "");
        addApp("web", "Web", "");
        OPEN("notifications");
        QTRY_VERIFY(object("addRule")->isEnabled());
        QVERIFY(!m_window->grabWindow().isNull());
        m_page->setProperty("contentY", m_page->property("contentHeight").toReal() - m_page->height());
        const auto isInView = [this](const char* name) {
            const QQuickItem* const item = object(name);
            const qreal top = item->mapToItem(m_page, QPointF()).y();
            return top >= 0 && top + item->height() <= m_page->height();
        };
        QTRY_VERIFY(isInView("addRule"));
        click(object("addRule"));
        QTRY_VERIFY(object("ruleMenu")->property("shown").toBool());
        QTest::keyClick(m_window.get(), Qt::Key_Return);
        const QVariantMap rule = m_rules->model()->rules().constFirst().toMap();
        const QString id = rule.value(QStringLiteral("appId")).toString();
        QCOMPARE(rule.value(QStringLiteral("app")), QVariant(QStringLiteral("Web (%1)").arg(id)));
        const QByteArray row = "rule-" + id.toUtf8();
        QTRY_VERIFY(control(object(row.constData()), "QQuickComboBox")->hasActiveFocus());
        QVERIFY(isInView(row.constData()));
    }

    void theBellHasAFileOfTheUser()
    {
        // The player of the test writes what it gets.
        QVERIFY(QDir(m_dir->path()).mkpath(QStringLiteral("bin")));
        const QString player = m_dir->filePath(QStringLiteral("bin/pw-play"));
        const QString played = m_dir->filePath(QStringLiteral("played"));
        write("bin/pw-play", "#!/bin/sh\nprintf '%s' \"$2\" > '" + played.toUtf8() + "'\n");
        QVERIFY(QFile::setPermissions(player, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const QByteArray path = qgetenv("PATH");
        const auto restore = qScopeGuard([&path] {
            qputenv("PATH", path);
        });
        qputenv("PATH", QByteArray(QFile::encodeName(m_dir->filePath(QStringLiteral("bin"))) + ':' + path));
        write("my bell.wav", "sound");
        write("bell.json", R"({"minIntervalMs": 250})");

        OPEN("notifications");
        openTab("bell");
        QQuickItem* const field = control(row("bellSoundPath"), "QQuickTextField");
        click(field);
        type("/none.wav");
        QCOMPARE(value("bellSoundPath"), QVariant(QStringLiteral("/none.wav")));
        QCOMPARE(field->property("errorText"), QVariant(QString()));
        object("playSound")->forceActiveFocus();
        QCOMPARE(field->property("errorText"), QVariant(QStringLiteral("No sound file at this path")));
        m_controller->discard();
        QCOMPARE(field->property("errorText"), QVariant(QString()));
        QCOMPARE(field->property("text"), QVariant(QString()));

        const QString sound = m_dir->filePath(QStringLiteral("my bell.wav"));
        click(object("browseSound"));
        QObject* const dialog = row("bellSoundPath")->findChild<QObject*>(QStringLiteral("soundDialog"));
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(dialog, "close"));
        QTRY_VERIFY(!dialog->property("visible").toBool());
        // As the dialog tells the file that the user selected in it.
        dialog->setProperty("selectedFile", QUrl::fromLocalFile(sound));
        QVERIFY(QMetaObject::invokeMethod(dialog, "accepted"));
        QCOMPARE(value("bellSoundPath"), QVariant(sound));
        QCOMPARE(field->property("text"), QVariant(sound));
        QCOMPARE(field->property("errorText"), QVariant(QString()));

        // The bell cannot play a file of the network.
        qobject_cast<NotificationsPageController*>(m_controller.get())
            ->setSoundFile(QUrl(QStringLiteral("sftp://host/bell.wav")));
        QCOMPARE(value("bellSoundPath"), QVariant(sound));
        click(object("playSound"));
        QTRY_COMPARE(bytes("played"), sound.toUtf8());
        m_controller->apply();
        const QJsonObject saved = QJsonDocument::fromJson(bytes("bell.json")).object();
        QCOMPARE(saved.value(QLatin1String("soundPath")), QJsonValue(sound));
        QCOMPARE(saved.value(QLatin1String("minIntervalMs")), QJsonValue(250));
    }

    // The slider has steps of 100 K, whole minutes or 5 s. The file can have more.
    void aSliderShowsTheRealValue()
    {
        write("nightlight.json", R"({"enabled": true, "temperature": 4550})");
        OPEN("night-light");
        QQuickItem* const slider = control(row("nightLightTemperature"), "QQuickSlider");
        QCOMPARE(readout(slider), QLocale().toString(4550));
        click(named(row("nightLightSchedule"), "Always"));
        QCOMPARE(value("nightLightSchedule"), QVariant(QStringLiteral("manual")));
        m_controller->apply();
        QVERIFY(bytes("nightlight.json").contains("\"temperature\": 4550"));

        slider->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(m_window.get(), Qt::Key_Right);
        QCOMPARE(value("nightLightTemperature"), QVariant(4650));
        m_controller->discard();
        QCOMPARE(slider->property("value"), QVariant(4550.0));
    }

    void anIdleTimeShowsTheRealValue()
    {
        write("idle.json", R"({"ac": {"dimTimeoutSec": 90, "lockTimeoutSec": 0, "dpmsTimeoutSec": 86400}})");
        OPEN("idle");
        QQuickItem* const dim = control(row("pluggedInDim"), "QQuickSlider");
        QQuickItem* const lock = control(row("pluggedInLock"), "QQuickSlider");
        QQuickItem* const screens = control(row("pluggedInScreensOff"), "QQuickSlider");
        QCOMPARE(readout(dim), QStringLiteral("90"));
        QCOMPARE(dim->property("suffix"), QVariant(QStringLiteral("s")));
        QCOMPARE(screens->property("suffix"), QVariant(QStringLiteral("min")));
        QCOMPARE(readout(lock), QStringLiteral("Never"));
        QCOMPARE(readout(screens), QLocale().toString(1440));
        QCOMPARE(readout(control(row("onBatteryDim"), "QQuickSlider")), QStringLiteral("2"));

        lock->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(m_window.get(), Qt::Key_Right);
        QCOMPARE(value("pluggedInLock"), QVariant(60));
        m_controller->apply();
        QVERIFY(!m_controller->isDirty());
        const QByteArray saved = bytes("idle.json");
        QVERIFY(saved.contains("\"lockTimeoutSec\": 60"));
        QVERIFY(saved.contains("\"dimTimeoutSec\": 90"));
        QVERIFY(saved.contains("\"dpmsTimeoutSec\": 86400"));

        // The range does not become smaller under the pointer, and it grows for a new version of the file.
        screens->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(m_window.get(), Qt::Key_Left);
        QCOMPARE(value("pluggedInScreensOff"), QVariant(1439 * 60));
        QCOMPARE(screens->property("to"), QVariant(1440.0));
        m_controller->discard();
        QCOMPARE(dim->property("to"), QVariant(240.0));
        write("idle.json", R"({"ac": {"dimTimeoutSec": 18000}})");
        QTRY_COMPARE(value("pluggedInDim"), QVariant(18000));
        QCOMPARE(dim->property("value"), QVariant(300.0));
        QCOMPARE(dim->property("suffix"), QVariant(QStringLiteral("min")));
        QCOMPARE(dim->property("to"), QVariant(300.0));
    }

    void theCriticalLevelStaysBelowTheLowOne()
    {
        write("power-policy.json", R"({"criticalGraceSec": 33})");
        OPEN("battery");
        QCOMPARE(readout(control(row("criticalDelay"), "QQuickSlider")), QStringLiteral("33"));
        QQuickItem* const slider = control(row("criticalBatteryLevel"), "QQuickSlider");
        slider->forceActiveFocus(Qt::TabFocusReason);
        for (int i = 0; i < 12; ++i) {
            QTest::keyClick(m_window.get(), Qt::Key_Right);
        }
        QCOMPARE(value("criticalBatteryLevel"), QVariant(14));
        QCOMPARE(slider->property("value"), QVariant(14.0));
        click(named(row("criticalAction"), "Do nothing"));
        QCOMPARE(value("criticalAction"), QVariant(QStringLiteral("ignore")));
        m_controller->apply();
        QVERIFY(!m_controller->isDirty());
        const QByteArray saved = bytes("power-policy.json");
        QVERIFY(saved.contains("\"criticalBatteryThresholdPct\": 14"));
        QVERIFY(saved.contains("\"criticalAction\": \"ignore\""));
        QVERIFY(saved.contains("\"criticalGraceSec\": 33"));
    }

    // One line for each stage, and nothing for the battery.
    void aComputerWithNoBattery()
    {
        m_display.isPresent = false;
        write("idle.json", R"({"battery": {"dimTimeoutSec": 77}})");
        OPEN("idle");
        QCOMPARE(row("pluggedInDim")->property("text"), QVariant(QStringLiteral("Dim screens")));
        QVERIFY(!row("onBatteryDim"));
        // The search finds the one time there is.
        const auto itemOf = [this](const char* anchor) {
            return m_page->property("_searchAnchors").toMap().value(QLatin1String(anchor)).value<QQuickItem*>();
        };
        QTRY_COMPARE(itemOf("lambent:onBatteryDim"), row("pluggedInDim"));
        QCOMPARE(itemOf("lambent:pluggedInDim"), row("pluggedInDim"));

        QQuickItem* const slider = control(row("pluggedInDim"), "QQuickSlider");
        slider->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(m_window.get(), Qt::Key_Right);
        QCOMPARE(value("pluggedInDim"), QVariant(360));
        m_controller->apply();
        QVERIFY(!m_controller->isDirty());
        QVERIFY(bytes("idle.json").contains("\"dimTimeoutSec\": 360"));
        QVERIFY(bytes("idle.json").contains("\"dimTimeoutSec\": 77"));

        // The rows stay as they are while UPower starts again.
        const QSignalSpy changes(m_controller.get(), SIGNAL(hasBatteryChanged()));
        m_power->refresh();
        QVERIFY(!m_power->available());
        QTRY_VERIFY(m_power->available());
        QCOMPARE(changes.count(), 0);
        QVERIFY(!row("onBatteryDim"));

        cleanup();
        init();
        m_display.isPresent = false;
        OPEN("battery");
        QVERIFY(!row("lowBatteryLevel")->isVisible());
        QVERIFY(named(m_page, "This computer has no battery"));
    }

    // The rows change while the page is open, and the search finds the new ones.
    void aBatteryComesAndGoes()
    {
        const auto setPresent = [this](bool isPresent) {
            m_display.isPresent = isPresent;
            QDBusMessage change = QDBusMessage::createSignal(
                kDisplayPath, QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("PropertiesChanged"));
            change << QStringLiteral("org.freedesktop.UPower.Device")
                   << QVariantMap{{QStringLiteral("IsPresent"), isPresent}} << QStringList();
            QVERIFY(QDBusConnection::sessionBus().send(change));
        };
        const auto itemOf = [this](const char* anchor) {
            return m_page->property("_searchAnchors").toMap().value(QLatin1String(anchor)).value<QQuickItem*>();
        };
        OPEN("idle");
        QTRY_COMPARE(itemOf("lambent:onBatteryDim"), row("onBatteryDim"));
        setPresent(false);
        QTRY_VERIFY(!row("onBatteryDim"));
        QTRY_COMPARE(itemOf("lambent:onBatteryDim"), row("pluggedInDim"));
        QVERIFY(!row("lowBatteryLevel")->property("visible").toBool());
        setPresent(true);
        QTRY_VERIFY(row("onBatteryDim"));
        QTRY_COMPARE(itemOf("lambent:onBatteryDim"), row("onBatteryDim"));
        QTRY_COMPARE(itemOf("lambent:pluggedInDim"), row("pluggedInDim"));
        QVERIFY(!m_controller->isDirty());
    }

    void aSearchOpensTheTabOfItsRow()
    {
        m_window->resize(800, 200);
        OPEN("idle");
        QTRY_VERIFY(m_page->property("_searchAnchors").toMap().contains(QStringLiteral("lambent:criticalDelay")));
        QVERIFY(!row("criticalDelay")->isVisible());
        QVERIFY(QMetaObject::invokeMethod(m_page, "revealAnchor",
                                          Q_ARG(QVariant, QStringLiteral("lambent:criticalDelay"))));
        QTRY_COMPARE(m_page->property("currentTabId"), QVariant(QStringLiteral("lambent:battery")));
        const auto isInView = [this] {
            const QQuickItem* const item = row("criticalDelay");
            const double top = item->mapToScene(QPointF()).y();
            return item->isVisible() && item->height() > 0 && top >= 0 && top + item->height() <= m_window->height();
        };
        QTRY_VERIFY(isInView());
        QTest::qWait(400);
        QVERIFY(isInView());
    }

    void anApplyLeavesTheFileOfTheOther()
    {
        const QByteArray power = R"({"mine": 1,  "criticalGraceSec": 33})";
        write("power-policy.json", power);
        OPEN("idle");
        m_controller->values()->setProperty("pluggedInDim", 120);
        m_other->values()->setProperty("lowBatteryLevel", 30);
        QVERIFY(m_controller->isDirty());
        QVERIFY(m_other->isDirty());
        m_controller->apply();
        QVERIFY(!m_controller->isDirty());
        QVERIFY(bytes("idle.json").contains("\"dimTimeoutSec\": 120"));
        QCOMPARE(bytes("power-policy.json"), power);
        QVERIFY(m_other->isDirty());
    }

    // The word for 0 is wider than a number, and the track stays in its place all the same.
    void aWordMovesNoTrack()
    {
        OPEN("idle");
        QQuickItem* const slider = control(row("pluggedInLock"), "QQuickSlider");
        const auto track = [slider] {
            return slider->mapToScene(QPointF()).x() + slider->property("availableWidth").toDouble();
        };
        const double before = track();
        QVERIFY(QMetaObject::invokeMethod(row("pluggedInLock"), "write", Q_ARG(QVariant, 0)));
        QCOMPARE(readout(slider), QStringLiteral("Never"));
        QTest::qWait(50);
        QCOMPARE(track(), before);
        QCOMPARE(QAccessible::queryAccessibleInterface(slider)->text(QAccessible::Description),
                 QStringLiteral("Never"));
    }

    void aTimeIsWrittenWhileTheUserTypes()
    {
        write("nightlight.json", R"({"enabled": true, "evening": "19:07"})");
        OPEN("night-light");
        QQuickItem* const field = control(row("nightLightMorning"), "QQuickTextField");
        const auto text = [field] {
            return field->property("text").toString();
        };
        QCOMPARE(text(), QStringLiteral("06:00"));
        click(field);
        type("7:30");
        QCOMPARE(text(), QStringLiteral("7:30"));
        QCOMPARE(value("nightLightMorning"), QVariant(QStringLiteral("07:30")));

        // The same time as the start, and no time. The last good time stays.
        type("19:07");
        QCOMPARE(value("nightLightMorning"), QVariant(QStringLiteral("07:30")));
        QCOMPARE(field->property("errorText"), QVariant(QStringLiteral("Start and end must be different")));
        type("25:00");
        QCOMPARE(text(), QStringLiteral("25:00"));
        QVERIFY(!field->property("errorText").toString().isEmpty());

        // The field shows the setting again, for a reset in the field and when the user leaves it.
        m_controller->resetAnchors({QStringLiteral("nightLightMorning")});
        QCOMPARE(text(), QStringLiteral("06:00"));
        type("8:15");
        control(row("nightLightTemperature"), "QQuickSlider")->forceActiveFocus(Qt::TabFocusReason);
        QCOMPARE(text(), QStringLiteral("08:15"));
        QCOMPARE(field->property("errorText"), QVariant(QString()));
        m_controller->apply();
        QVERIFY(bytes("nightlight.json").contains("\"evening\": \"19:07\""));
        QVERIFY(bytes("nightlight.json").contains("\"morning\": \"08:15\""));
        m_controller->resetToDefaults();
        QCOMPARE(text(), QStringLiteral("06:00"));
    }

    // The default of one time can be the other time.
    void aResetThatCannotBeGivesTheReason()
    {
        write("nightlight.json", R"({"enabled": true, "evening": "17:00", "morning": "18:00"})");
        OPEN("night-light");
        QQuickItem* const evening = row("nightLightEvening");
        const QQuickItem* const field = control(evening, "QQuickTextField");
        QMetaObject::invokeMethod(evening, "reset");
        QCOMPARE(value("nightLightEvening"), QVariant(QStringLiteral("17:00")));
        QCOMPARE(field->property("errorText"), QVariant(QStringLiteral("Start and end must be different")));
        QMetaObject::invokeMethod(row("nightLightMorning"), "reset");
        QCOMPARE(value("nightLightMorning"), QVariant(QStringLiteral("06:00")));
        QCOMPARE(field->property("errorText"), QVariant(QString()));
        QMetaObject::invokeMethod(evening, "reset");
        QCOMPARE(value("nightLightEvening"), QVariant(QStringLiteral("18:00")));
        QCOMPARE(field->property("errorText"), QVariant(QString()));

        m_controller->discard();
        m_controller->resetToDefaults();
        QCOMPARE(value("nightLightEvening"), QVariant(QStringLiteral("18:00")));
        QCOMPARE(value("nightLightMorning"), QVariant(QStringLiteral("06:00")));
    }

    // The file has a mistake, so the time from before is still in use. A reset takes the wrong entry out.
    void aResetRemovesAWrongEntry()
    {
        write("nightlight.json", R"({"enabled": true, "morning": "07:00"})");
        OPEN("night-light");
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("nightlight.json")));
        write("nightlight.json", R"({"enabled": true, "temperature": 5000, "morning": "xx"})");
        QTRY_COMPARE(value("nightLightTemperature"), QVariant(5000));
        QCOMPARE(value("nightLightMorning"), QVariant(QStringLiteral("07:00")));
        m_controller->resetAnchors({QStringLiteral("nightLightMorning")});
        m_controller->apply();
        QVERIFY(!bytes("nightlight.json").contains("morning"));
        QCOMPARE(value("nightLightMorning"), QVariant(QStringLiteral("06:00")));
    }

    // Each default is the other time, so no time can go first.
    void theDefaultsComeBackWhenTheTimesAreSwapped()
    {
        write("nightlight.json", R"({"enabled": true, "evening": "06:00", "morning": "18:00"})");
        OPEN("night-light");
        m_controller->resetToDefaults();
        QCOMPARE(value("nightLightEvening"), QVariant(QStringLiteral("18:00")));
        QCOMPARE(value("nightLightMorning"), QVariant(QStringLiteral("06:00")));
        // The reset stays on top of a new version of the file.
        write("nightlight.json",
              R"({"enabled": true, "evening": "06:00", "morning": "18:00", "schedule": "custom", "latitude": 5})");
        QTRY_COMPARE(value("nightLightLatitude"), QVariant(5.0));
        QCOMPARE(value("nightLightEvening"), QVariant(QStringLiteral("18:00")));
        QCOMPARE(value("nightLightMorning"), QVariant(QStringLiteral("06:00")));
        m_controller->apply();
        QVERIFY(!bytes("nightlight.json").contains("evening"));
        QVERIFY(!bytes("nightlight.json").contains("morning"));
        QCOMPARE(value("nightLightEvening"), QVariant(QStringLiteral("18:00")));
    }

    void aLocationShowsTheRealValue()
    {
        write("nightlight.json",
              R"({"enabled": true, "schedule": "automatic", "latitude": 52.3702157, "longitude": -4.5})");
        OPEN("night-light");
        QQuickItem* const place = named(m_page, "Location");
        QVERIFY(place);
        QList<QQuickItem*> boxes;
        std::ignore = findItem(m_page, [&boxes](QQuickItem* item) {
            if (item->inherits("QQuickSpinBox")) {
                boxes.append(item);
            }
            return false;
        });
        QCOMPARE(boxes.size(), 2);
        QCOMPARE(boxes.at(0)->property("displayText"), QVariant(QStringLiteral("52.3702157")));
        QCOMPARE(boxes.at(1)->property("displayText"), QVariant(QStringLiteral("-4.5")));

        click(boxes.at(1));
        type("13.25");
        QTest::keyClick(m_window.get(), Qt::Key_Return);
        QCOMPARE(value("nightLightLongitude"), QVariant(13.25));
        for (const auto& [typed, degrees] :
             {std::pair("999", 180.0), std::pair("-300", -180.0), std::pair("5,5", 5.5), std::pair("13.25", 13.25)}) {
            click(boxes.at(1));
            type(typed);
            QTest::keyClick(m_window.get(), Qt::Key_Return);
            QCOMPARE(value("nightLightLongitude"), QVariant(degrees));
        }
        m_controller->apply();
        QVERIFY(bytes("nightlight.json").contains("52.3702157"));
        QVERIFY(bytes("nightlight.json").contains("13.25"));

        // With no place, the boxes are empty. A 0 is a place, and the buttons give whole degrees.
        m_controller->resetAnchors({QStringLiteral("nightLightLatitude"), QStringLiteral("nightLightLongitude")});
        QCOMPARE(boxes.at(0)->property("displayText"), QVariant(QString()));
        QCOMPARE(boxes.at(1)->property("displayText"), QVariant(QString()));
        click(boxes.at(1));
        type("0");
        QTest::keyClick(m_window.get(), Qt::Key_Return);
        QCOMPARE(value("nightLightLongitude"), QVariant(0.0));
        QCOMPARE(boxes.at(1)->property("displayText"), QVariant(QStringLiteral("0")));
        QVERIFY(!value("nightLightLatitude").isValid());
        click(boxes.at(0));
        QTest::keyClick(m_window.get(), Qt::Key_Up);
        QCOMPARE(value("nightLightLatitude"), QVariant(1.0));
        QCOMPARE(boxes.at(0)->property("displayText"), QVariant(QStringLiteral("1")));
    }

    // The module of a compositor adds a switch for each screen, as rows at the end of the card.
    void anotherModuleAddsRowsToTheNightLight()
    {
        write("nightlight.json", R"({"enabled": true})");
        write("Screens.qml", R"(
import QtQuick
import Phosphor.Design
import Phosphor.Style as Style
ExpandRow {
    required property QtObject domain
    text: "Screens"
    expanded: true
    Repeater {
        model: ["DP-1", "DP-2"]
        SettingRow {
            id: screen
            required property string modelData
            text: modelData
            Style.Switch { checked: true; Accessible.name: screen.text }
        }
    }
}
)");
        QObject domain;
        bool isThere = true;
        QVERIFY(m_app->setExtensionProvider(&domain, [&](const QString& pageId, const QString& slot) -> QVariantList {
            if (!isThere || pageId != QLatin1String("lambent:night-light") || slot != QLatin1String("screens")) {
                return {};
            }
            return {QVariantMap{
                {QStringLiteral("id"), QStringLiteral("compositor:nightLightScreens")},
                {QStringLiteral("moduleId"), QStringLiteral("compositor")},
                {QStringLiteral("moduleName"), QStringLiteral("Compositor")},
                {QStringLiteral("name"), QStringLiteral("Screens")},
                {QStringLiteral("qmlSource"), QUrl::fromLocalFile(m_dir->filePath(QStringLiteral("Screens.qml")))},
                {QStringLiteral("domain"), QVariant::fromValue(&domain)}}};
        }));
        OPEN("night-light");
        QTRY_VERIFY(named(m_page, "Screens"));
        QQuickItem* const second = named(m_page, "DP-2");
        QVERIFY(second);
        QVERIFY(!named(m_page, "From Compositor"));
        // Below the hours, in the same card and as wide as the other rows.
        QQuickItem* const end = row("nightLightMorning");
        QQuickItem* const screens = named(m_page, "Screens");
        QTRY_COMPARE(screens->mapToScene(QPointF()).y(), end->mapToScene(QPointF(0, end->height())).y());
        QCOMPARE(screens->width(), row("nightLightSchedule")->width());
        QVERIFY(m_page->property("_searchAnchors").toMap().contains(QStringLiteral("compositor:nightLightScreens")));
        // They are off with the night light.
        QVERIFY(second->isEnabled());
        click(findItem(m_page, [](const QQuickItem* item) {
            return item->objectName() == QLatin1String("nightLightEnabled");
        }));
        QCOMPARE(value("nightLightEnabled"), QVariant(false));
        QVERIFY(!second->isEnabled());

        // The rows go with their module.
        isThere = false;
        Q_EMIT m_app->extensionsChanged(QStringLiteral("lambent:night-light"));
        QTRY_VERIFY(!named(m_page, "Screens"));
    }

    void rowsThatCannotShowLeaveSpaceBelowTheirMessage()
    {
        write("nightlight.json", R"({"enabled": true})");
        bool isThere = true;
        QVERIFY(m_app->setExtensionProvider(this, [&](const QString& pageId, const QString& slot) -> QVariantList {
            if (!isThere || pageId != QLatin1String("lambent:night-light") || slot != QLatin1String("screens")) {
                return {};
            }
            return {QVariantMap{{QStringLiteral("id"), QStringLiteral("compositor:nightLightScreens")},
                                {QStringLiteral("moduleId"), QStringLiteral("compositor")},
                                {QStringLiteral("moduleName"), QStringLiteral("Compositor")},
                                {QStringLiteral("name"), QStringLiteral("Screens")},
                                {QStringLiteral("failed"), true},
                                {QStringLiteral("moduleFailed"), true},
                                {QStringLiteral("error"), QStringLiteral("no library")}}};
        }));
        OPEN("night-light");
        const auto withName = [this](QLatin1String name) {
            return findItem(m_page, [name](const QQuickItem* item) {
                return item->objectName() == name;
            });
        };
        QTRY_VERIFY(withName(QLatin1String("module-extension-reason")));
        QQuickItem* const reason = withName(QLatin1String("module-extension-reason"));
        QQuickItem* const frame = withName(QLatin1String("module-extension:compositor:nightLightScreens"));
        QVERIFY(frame);
        QTRY_VERIFY(reason->isVisible() && reason->height() > 0);
        QTRY_VERIFY(frame->height() - (reason->y() + reason->height()) >= 8);

        // The rows go before the page does: a frame that closes with its page calls into it.
        isThere = false;
        Q_EMIT m_app->extensionsChanged(QStringLiteral("lambent:night-light"));
        QTRY_VERIFY(!withName(QLatin1String("module-extension-reason")));
    }

    void theHeadingTurnsTheNightLightOn()
    {
        OPEN("night-light");
        QQuickItem* const heading = findItem(m_page, [](const QQuickItem* item) {
            return item->objectName() == QLatin1String("nightLightEnabled");
        });
        QVERIFY(!row("nightLightTemperature")->isEnabled());
        click(heading);
        QCOMPARE(value("nightLightEnabled"), QVariant(true));
        QVERIFY(row("nightLightTemperature")->isEnabled());
        m_controller->discard();
        QCOMPARE(heading->property("checked"), QVariant(false));
    }
};

QTEST_MAIN(TestLambentPages)
#include "test_lambent_pages.moc"
