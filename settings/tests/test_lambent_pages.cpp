// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The QML pages of the control module, with the mouse and the keys of the user, over settings files in a folder of the
// test.

#include "lambentpages.h"
#include "lambentsettings.h"

#include <PhosphorControl/ApplicationController.h>

#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlAbstractUrlInterceptor>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlPropertyMap>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>
#include <QtQml/QQmlExtensionPlugin>

#include <algorithm>
#include <memory>
#include <tuple>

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

class TestLambentPages : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<LambentSettings> m_settings;
    std::unique_ptr<LambentPageController> m_controller;
    std::unique_ptr<PhosphorControl::ApplicationController> m_app;
    NoKirigami m_noKirigami;
    std::unique_ptr<QQmlEngine> m_engine;
    std::unique_ptr<QQuickWindow> m_window;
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
        m_controller = std::make_unique<LambentPageController>(data.id, *m_settings, data.entries);
        QQmlComponent component(m_engine.get());
        component.loadUrl(QUrl(QStringLiteral("qrc:/qt/qml/org/phosphor/lambent/controlmodule/qml/") + data.qmlFile));
        const QVariantMap properties{{QStringLiteral("settingsApp"), QVariant::fromValue(m_app.get())},
                                     {QStringLiteral("controller"), QVariant::fromValue(m_controller.get())}};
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
    void init()
    {
        QTest::failOnWarning();
        m_dir = std::make_unique<QTemporaryDir>();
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
        m_controller.reset();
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
        for (const QString& anchor : m_controller->anchors()) {
            QTRY_VERIFY2(m_page->property("_searchAnchors").toMap().contains(anchor), qPrintable(anchor));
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

    // The slider has steps of 100 K. The file can have more.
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
