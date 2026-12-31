// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The settings of the control module: the draft of the user, the files, and the edits of others in them.

#include "appearancefile.h"
#include "lambentpages.h"
#include "lambentsettings.h"
#include "notificationspage.h"

#include <PhosphorConfig/Schema.h>
#include <PhosphorControl/Notice.h>
#include <PhosphorTheme/AppearanceStore.h>
#include <PhosphorTheme/PaletteStore.h>

#include <QFile>
#include <QGuiApplication>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlPropertyMap>
#include <QSet>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace Lambent::ControlModule;
using PhosphorTheme::AppearanceStore;

namespace {

const QString kLook = SettingsGroup::Appearance;
const QString kIdle = SettingsGroup::Idle;
const QString kPower = SettingsGroup::PowerPolicy;
const QString kNight = SettingsGroup::NightLight;
const QString kLow = QStringLiteral("lowBatteryThresholdPct");
const QString kCritical = QStringLiteral("criticalBatteryThresholdPct");
const QString kLockTime = QStringLiteral("ac.lockTimeoutSec");
const QString kPalette = QStringLiteral("palette");
const QString kMode = QStringLiteral("colorMode");
const QString kFollow = QStringLiteral("followSystemColorScheme");

} // namespace

class TestLambentModuleSettings : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;

    [[nodiscard]] QString path(const char* name) const
    {
        return m_dir->filePath(QString::fromLatin1(name));
    }
    void write(const char* name, const QByteArray& text) const
    {
        QFile file(path(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(text), text.size());
    }
    [[nodiscard]] QByteArray bytes(const char* name) const
    {
        QFile file(path(name));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    [[nodiscard]] QJsonObject json(const char* name) const
    {
        return QJsonDocument::fromJson(bytes(name)).object();
    }
    [[nodiscard]] static const PageData& page(const char* id)
    {
        return *std::ranges::find(lambentPages(), QString::fromLatin1(id), &PageData::id);
    }

private Q_SLOTS:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
    }

    // The module and AppearanceStore must agree, or a page offers a value that the shell refuses.
    void theRangesAndChoicesAreThoseOfTheShell()
    {
        const LambentSettings settings(m_dir->path());
        int ranges = 0;
        int choices = 0;
        for (const auto& [group, key] : settings.keys()) {
            if (group != kLook) {
                continue;
            }
            const PhosphorConfig::KeyDef& def = *settings.keyDef(group, key);
            QCOMPARE(def.defaultValue, AppearanceStore::defaults().value(key));
            const auto fits = [&key](const QVariant& value) {
                return AppearanceStore::checkSetting(key, value).has_value();
            };
            // The reason names what the shell takes.
            const QString reason =
                AppearanceStore::checkSetting(key, QVariant(QStringLiteral("?"))).error_or(QString());
            if (const auto range = def.range()) {
                ++ranges;
                QVERIFY2(fits(range->minimum) && fits(range->maximum), qPrintable(key));
                QVERIFY2(!fits(range->minimum.toInt() - 1) && !fits(range->maximum.toInt() + 1), qPrintable(key));
            } else if (!def.choices.isEmpty()) {
                ++choices;
                QStringList names;
                for (const PhosphorConfig::ChoiceDef& choice : def.choices) {
                    QVERIFY2(fits(choice.value), qPrintable(key + choice.token));
                    names.append(choice.token);
                }
                QStringList taken =
                    reason.section(QStringLiteral("must be one of: "), 1).chopped(1).split(QStringLiteral(", "));
                names.sort();
                taken.sort();
                QCOMPARE(names, taken);
            } else {
                QVERIFY2(!reason.contains(QLatin1String("one of: ")) || key == QLatin1String("statsMetrics"),
                         qPrintable(reason));
                QVERIFY2(!reason.contains(QLatin1String("whole number")), qPrintable(reason));
            }
        }
        QCOMPARE(ranges, 9);
        QVERIFY(choices > 10);
    }

    void eachSettingIsOnOnePage()
    {
        LambentSettings settings(m_dir->path());
        QSet<std::pair<QString, QString>> shown;
        qsizetype count = 0;
        for (const PageData& data : lambentPages()) {
            const LambentPageController controller(data.id, settings, data.entries);
            // It leaves out an anchor with no setting and one that is there twice.
            QCOMPARE(controller.anchors().size(), data.entries.size());
            QVERIFY(controller.customized().isEmpty());
            for (const auto& key : controller.keys()) {
                shown.insert(key);
                ++count;
            }
        }
        QCOMPARE(shown.size(), count);
        for (const auto& key : settings.keys()) {
            QVERIFY2(shown.contains(key)
                         || key == std::pair(QString(SettingsGroup::Bell), QStringLiteral("minIntervalMs")),
                     qPrintable(key.second));
        }

        // The settings of the shell without a row, by the reason. A person decides about each new one.
        const QHash<QString, QStringList> withoutRow{
            {QStringLiteral("the page of the wallpaper is not here yet"),
             {QStringLiteral("wallpapers"), QStringLiteral("paletteScreen")}},
            {QStringLiteral("the shell makes it from the wallpaper"),
             {QStringLiteral("wallpaperColors"), QStringLiteral("wallpaperPalette"),
              QStringLiteral("wallpaperTraits")}},
            {QStringLiteral("a part of the choice of the palette"),
             {QStringLiteral("includedPalette"), QStringLiteral("paletteBeforeWallpaper"),
              QStringLiteral("libraryPalette"), QStringLiteral("libraryPaletteName"),
              QStringLiteral("libraryPaletteFormat")}},
            {QStringLiteral("a copy of the value of the compositor"), {QStringLiteral("gap")}},
            {QStringLiteral("its row belongs on a page of another module, and no such row is here yet"),
             {QStringLiteral("monoFont"), QStringLiteral("motion")}},
        };
        QStringList decided;
        for (const QStringList& keys : withoutRow) {
            decided += keys;
        }
        for (const auto& [group, key] : shown) {
            if (group == kLook) {
                decided.append(key);
            }
        }
        decided.sort();
        // A key that is there twice, or that the shell does not have, fails here too.
        QCOMPARE(decided, AppearanceStore::defaults().keys());
        QVERIFY(QDir(m_dir->path()).isEmpty());
    }

    // A settings app reads the pages and the search from the metadata, without the plugin.
    void theMetadataNamesEachSetting()
    {
        QFile file(QStringLiteral(LAMBENT_MODULE_METADATA));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject metadata = QJsonDocument::fromJson(file.readAll()).object();
        QSet<QString> searchable;
        for (const QJsonValue& entry : metadata.value(QLatin1String("Search")).toArray()) {
            const QJsonValue page = entry[QLatin1String("Page")];
            searchable.insert((page.isString() ? page : entry[QLatin1String("Extension")]).toString() + QLatin1Char('#')
                              + entry[QLatin1String("Anchor")].toString());
        }
        for (const bool isExtension : {false, true}) {
            const QJsonArray pages = metadata.value(QLatin1String(isExtension ? "Extensions" : "Pages")).toArray();
            QList<PageData> shown = lambentPages();
            shown.removeIf([isExtension](const PageData& page) {
                return page.qmlFile.isEmpty() || page.slot.isEmpty() == isExtension;
            });
            QCOMPARE(pages.size(), shown.size());
            for (qsizetype i = 0; i < pages.size(); ++i) {
                const PageData& page = shown.at(i);
                QCOMPARE(pages.at(i)[QLatin1String("Id")].toString(), page.id);
                if (isExtension) {
                    // The host says nothing when no page has this place.
                    QCOMPARE(pages.at(i)[QLatin1String("Target")].toString(), QStringLiteral("phosphor:session"));
                    QCOMPARE(pages.at(i)[QLatin1String("Slot")].toString(), page.slot);
                    QCOMPARE(pages.at(i)[QLatin1String("TargetVersion")].toInt(), 1);
                }
                const QStringList anchors = pages.at(i)[QLatin1String("Anchors")].toVariant().toStringList();
                for (const PhosphorControl::ConfigEntry& entry : page.entries) {
                    QVERIFY2(anchors.contains(entry.anchor), qPrintable(entry.anchor));
                    QVERIFY2(anchors.contains(entry.section), qPrintable(entry.section));
                    QVERIFY2(searchable.contains(page.id + QLatin1Char('#') + entry.anchor), qPrintable(entry.anchor));
                }
            }
        }
    }

    void aChangeGoesToTheFileWithApply()
    {
        write("idle.json", R"({"mine": 1, "battery": {"lockTimeoutSec": 60}})");
        LambentSettings settings(m_dir->path());
        LambentPageController idle(QStringLiteral("idle"), settings, page("idle").entries);
        QSignalSpy dirty(&idle, &LambentPageController::dirtyChanged);
        QSignalSpy applied(&idle, &LambentPageController::applyResult);
        QCOMPARE(idle.customized(), QStringList{QStringLiteral("onBatteryLock")});
        QCOMPARE(idle.values()->value(QStringLiteral("onBatteryLock")), QVariant(60));

        settings.setValue(kIdle, kLockTime, 900.0);
        QCOMPARE(settings.value(kIdle, kLockTime), QVariant(900));
        QVERIFY(idle.isDirty());
        QVERIFY(idle.isModified(QStringLiteral("pluggedInLock")));
        QVERIFY(!json("idle.json").contains(QLatin1String("ac")));

        idle.apply();
        QCOMPARE(applied.takeFirst().at(0), QVariant(true));
        QVERIFY(!idle.isDirty());
        QCOMPARE(dirty.count(), 2);
        const QJsonObject saved = json("idle.json");
        QCOMPARE(saved.value(QLatin1String("ac")).toObject(), (QJsonObject{{QStringLiteral("lockTimeoutSec"), 900}}));
        // What the user wrote there stays.
        QCOMPARE(saved.value(QLatin1String("mine")), QJsonValue(1));

        // The default needs no entry in the file.
        idle.resetToDefaults();
        QVERIFY(idle.isDirty());
        idle.apply();
        QCOMPARE(json("idle.json"), (QJsonObject{{QStringLiteral("mine"), 1}}));
        QVERIFY(idle.customized().isEmpty());

        settings.setValue(kIdle, kLockTime, 7);
        idle.discard();
        QVERIFY(!idle.isDirty());
        QCOMPARE(settings.value(kIdle, kLockTime), QVariant(300));
    }

    // A page offers steps and choices, and a file can hold any value of the range. Only a change of that row changes
    // it.
    void aValueBetweenTheStepsStays()
    {
        const QJsonObject look{
            {QStringLiteral("dockIconSize"), 37},
            {QStringLiteral("trayOrder"), QJsonArray{QStringLiteral("id:Steam")}},
            {QStringLiteral("trayVisibility"), QJsonObject{{QStringLiteral("id:Gone"), QStringLiteral("pinned")}}},
            {QStringLiteral("statsGpuId"), QStringLiteral("0000:99:00.0")}};
        write("appearance.json",
              QJsonDocument(QJsonObject{{QStringLiteral("version"), 1}, {QStringLiteral("settings"), look}}).toJson());
        write("idle.json", R"({"ac": {"dimTimeoutSec": 95, "suspendTimeoutSec": 80000}})");
        write("nightlight.json", R"({"latitude": 52.3702, "longitude": 4.8952})");
        LambentSettings settings(m_dir->path());
        QCOMPARE(settings.value(kLook, QStringLiteral("dockIconSize")), QVariant(37));
        QCOMPARE(settings.value(kIdle, QStringLiteral("ac.dimTimeoutSec")), QVariant(95));
        QCOMPARE(settings.value(kNight, QStringLiteral("latitude")), QVariant(52.3702));

        settings.setValue(kLook, QStringLiteral("trayLimit"), 3);
        settings.setValue(kIdle, kLockTime, 600);
        settings.setValue(kNight, QStringLiteral("temperature"), 4000);
        QVERIFY(settings.commit());
        const QJsonObject saved = json("appearance.json").value(QLatin1String("settings")).toObject();
        for (auto it = look.begin(); it != look.end(); ++it) {
            QCOMPARE(saved.value(it.key()), it.value());
        }
        QCOMPARE(saved.value(QLatin1String("trayLimit")), QJsonValue(3));
        QCOMPARE(json("idle.json").value(QLatin1String("ac")).toObject(),
                 (QJsonObject{{QStringLiteral("dimTimeoutSec"), 95},
                              {QStringLiteral("lockTimeoutSec"), 600},
                              {QStringLiteral("suspendTimeoutSec"), 80000}}));
        QCOMPARE(json("nightlight.json").value(QLatin1String("latitude")), QJsonValue(52.3702));
        QCOMPARE(json("nightlight.json").value(QLatin1String("longitude")), QJsonValue(4.8952));
    }

    void aValueThatTheShellRefusesChangesNothing()
    {
        LambentSettings settings(m_dir->path());
        QSignalSpy moved(&settings, &LambentSettings::valueChanged);
        settings.setValue(kIdle, kLockTime, -1);
        settings.setValue(kPower, kCritical, 15);
        settings.setValue(kLook, QStringLiteral("edge"), QStringLiteral("left"));
        settings.setValue(kLook, QStringLiteral("radius"), 3);
        settings.setValue(kNight, QStringLiteral("morning"), QStringLiteral("18:00"));
        settings.setValue(kNight, QStringLiteral("latitude"), 91.0);
        settings.setValue(kLook, QStringLiteral("notASetting"), 1);
        settings.setValue(QStringLiteral("noFile"), kLow, 20);
        // There is no palette of the user yet.
        QVERIFY(!settings.appearance().hasOwnPalette());
        settings.setValue(kLook, kPalette, QStringLiteral("library"));
        QCOMPARE(moved.count(), 0);

        // The critical level stays below the low one.
        settings.setValue(kPower, kLow, 4);
        QCOMPARE(settings.value(kPower, kCritical), QVariant(3));
        settings.discard({{kPower, kLow}, {kPower, kCritical}});
        QCOMPARE(settings.value(kPower, kCritical), QVariant(5));

        // A number that can have no value.
        const QString latitude = QStringLiteral("latitude");
        settings.setValue(kNight, latitude, 52.5);
        QVERIFY(settings.commit());
        QCOMPARE(json("nightlight.json").value(latitude), QJsonValue(52.5));
        settings.setValue(kNight, latitude, QVariant());
        QVERIFY(!settings.value(kNight, latitude).isValid());
        QVERIFY(settings.commit());
        QVERIFY(!json("nightlight.json").contains(latitude));
    }

    // A palette sets the color mode that it is made for, as in Appearance.
    void aPaletteBringsItsColorMode()
    {
        write("appearance.json",
              R"({"version": 1, "settings": {"palette": "wallpaper", "followSystemColorScheme": true}})");
        LambentSettings settings(m_dir->path());
        LookPageController look(QStringLiteral("look"), settings, page("look").entries);
        const auto choices = settings.keyDef(kLook, kPalette)->choices;
        QString light;
        for (const auto& choice : choices) {
            settings.setValue(kLook, kPalette, choice.value);
            if (settings.value(kLook, kMode) == QVariant(QStringLiteral("light"))) {
                light = choice.token;
                break;
            }
        }
        QVERIFY(!light.isEmpty());
        QCOMPARE(settings.value(kLook, kFollow), QVariant(false));

        look.discard();
        QVERIFY(!look.isDirty());
        QCOMPARE(settings.value(kLook, kFollow), QVariant(true));
        // Nothing is left that a later save would write.
        const QByteArray before = bytes("appearance.json");
        QVERIFY(settings.commit());
        QCOMPARE(bytes("appearance.json"), before);

        // The mode of the user ends the one of the system, also when the color is the same.
        settings.setValue(kLook, kMode, settings.value(kLook, kMode));
        QCOMPARE(settings.value(kLook, kFollow), QVariant(false));
        look.apply();
        const QJsonObject saved = json("appearance.json").value(QLatin1String("settings")).toObject();
        QCOMPARE(saved.value(kFollow), QJsonValue(false));
        QCOMPARE(saved.value(kPalette), QJsonValue(QStringLiteral("wallpaper")));
    }

    // The shell writes the same files while the pages are open.
    void anEditOfAnotherProgramKeepsTheChangesOfTheUser()
    {
        LambentSettings settings(m_dir->path());
        settings.setValue(kIdle, kLockTime, 900);
        settings.setValue(kLook, QStringLiteral("radius"), 9);
        write("idle.json", R"({"ac": {"lockTimeoutSec": 60, "dimTimeoutSec": 30}})");
        AppearanceStore shell(path("appearance.json"));
        QVERIFY(shell.setValue(QStringLiteral("edge"), QStringLiteral("bottom")));

        QTRY_COMPARE(settings.value(kIdle, QStringLiteral("ac.dimTimeoutSec")), QVariant(30));
        QTRY_COMPARE(settings.value(kLook, QStringLiteral("edge")), QVariant(QStringLiteral("bottom")));
        QCOMPARE(settings.value(kIdle, kLockTime), QVariant(900));
        QVERIFY(settings.isModified(kIdle, kLockTime));
        QVERIFY(!settings.isModified(kLook, QStringLiteral("edge")));

        QVERIFY(settings.commit());
        const QJsonObject times = json("idle.json").value(QLatin1String("ac")).toObject();
        QCOMPARE(times.value(QLatin1String("lockTimeoutSec")), QJsonValue(900));
        QCOMPARE(times.value(QLatin1String("dimTimeoutSec")), QJsonValue(30));
        const QJsonObject look = json("appearance.json").value(QLatin1String("settings")).toObject();
        QCOMPARE(look.value(QLatin1String("radius")), QJsonValue(9));
        QCOMPARE(look.value(QLatin1String("edge")), QJsonValue(QStringLiteral("bottom")));

        // The change of the user does not fit to the new value, so the file wins.
        settings.setValue(kPower, kCritical, 12);
        write("power-policy.json", R"({"lowBatteryThresholdPct": 10})");
        QTRY_COMPARE(settings.value(kPower, kLow), QVariant(10));
        QCOMPARE(settings.value(kPower, kCritical), QVariant(5));
        QVERIFY(!settings.isModified(kPower, kCritical));

        // Only the change that does not fit goes.
        settings.setValue(kPower, kCritical, 8);
        settings.setValue(kPower, QStringLiteral("criticalGraceSec"), 45);
        write("power-policy.json", R"({"lowBatteryThresholdPct": 7})");
        QTRY_COMPARE(settings.value(kPower, kLow), QVariant(7));
        QCOMPARE(settings.value(kPower, kCritical), QVariant(5));
        QCOMPARE(settings.value(kPower, QStringLiteral("criticalGraceSec")), QVariant(45));
    }

    // A setting with no entry in the file can depend on another one. The page shows what the shell uses after Apply.
    void theCriticalLevelFollowsTheLowOne()
    {
        write("power-policy.json", R"({"lowBatteryThresholdPct": 4})");
        LambentSettings settings(m_dir->path());
        QCOMPARE(settings.value(kPower, kCritical), QVariant(3));
        settings.setValue(kPower, kLow, 25);
        QCOMPARE(settings.value(kPower, kCritical), QVariant(5));
        QVERIFY(settings.commit());
        QCOMPARE(settings.value(kPower, kCritical), QVariant(5));

        // The user takes the level that the file gave before, which has no entry there.
        write("power-policy.json", R"({"lowBatteryThresholdPct": 4})");
        QTRY_COMPARE(settings.value(kPower, kCritical), QVariant(3));
        settings.setValue(kPower, kLow, 25);
        settings.setValue(kPower, kCritical, 3);
        QVERIFY(settings.commit());
        QCOMPARE(settings.value(kPower, kCritical), QVariant(3));
        QCOMPARE(json("power-policy.json").value(kCritical), QJsonValue(3));

        // A level that only follows the low one gets no entry.
        settings.reset({{kPower, kLow}, {kPower, kCritical}});
        settings.setValue(kPower, kLow, 4);
        QCOMPARE(settings.value(kPower, kCritical), QVariant(3));
        QVERIFY(settings.commit());
        QCOMPARE(settings.value(kPower, kCritical), QVariant(3));
        QVERIFY(!json("power-policy.json").contains(kCritical));
        settings.setValue(kPower, kLow, 25);

        // The reset of one row does the same as the default from the user.
        settings.setValue(kPower, kCritical, 20);
        QVERIFY(settings.commit());
        settings.reset({{kPower, kLow}});
        QCOMPARE(settings.value(kPower, kLow), QVariant(15));
        QCOMPARE(settings.value(kPower, kCritical), QVariant(14));
        settings.discard({{kPower, kLow}});
        QCOMPARE(settings.value(kPower, kCritical), QVariant(20));
        QVERIFY(!settings.isModified(kPower, kCritical));
        // A slider that goes down and back changes nothing.
        settings.setValue(kPower, kLow, 6);
        QCOMPARE(settings.value(kPower, kCritical), QVariant(5));
        settings.setValue(kPower, kLow, 25);
        QCOMPARE(settings.value(kPower, kCritical), QVariant(20));

        // Both fit together, also when the first one alone does not fit to the file any more.
        settings.setValue(kPower, kCritical, 22);
        settings.setValue(kPower, kLow, 30);
        write("power-policy.json", R"({"lowBatteryThresholdPct": 10, "criticalGraceSec": 45})");
        QTRY_COMPARE(settings.value(kPower, QStringLiteral("criticalGraceSec")), QVariant(45));
        QCOMPARE(settings.value(kPower, kLow), QVariant(30));
        QCOMPARE(settings.value(kPower, kCritical), QVariant(22));
    }

    // The shell saves the value that the user has on the page. Its next value counts then.
    void anEditThatTheFileHasIsNoEditAnyMore()
    {
        const QString radius = QStringLiteral("radius");
        LambentSettings settings(m_dir->path());
        settings.setValue(kLook, radius, 9);
        AppearanceStore shell(path("appearance.json"));
        QVERIFY(shell.setValue(radius, 9));
        QTRY_VERIFY(!settings.isModified(kLook, radius));
        QVERIFY(shell.setValue(radius, 12));
        QTRY_COMPARE(settings.value(kLook, radius), QVariant(12));
        QVERIFY(!settings.isModified(kLook, radius));
    }

    // Each step fits only after the one before.
    void theTimesOfTheUserChangePlaces()
    {
        const QString evening = QStringLiteral("evening");
        const QString morning = QStringLiteral("morning");
        LambentSettings settings(m_dir->path());
        const QVariant first = settings.value(kNight, evening);
        const QVariant second = settings.value(kNight, morning);
        settings.setValue(kNight, evening, QStringLiteral("12:00"));
        settings.setValue(kNight, morning, first);
        settings.setValue(kNight, evening, second);
        write("nightlight.json", R"({"enabled": true})");
        QTRY_COMPARE(settings.value(kNight, QStringLiteral("enabled")), QVariant(true));
        QCOMPARE(settings.value(kNight, evening), second);
        QCOMPARE(settings.value(kNight, morning), first);
    }

    // The user takes the mode that the system has now. The system changes it before Apply.
    void theColorModeOfTheUserStays()
    {
        write("appearance.json",
              R"({"version": 1, "settings": {"colorMode": "dark", "followSystemColorScheme": true}})");
        LambentSettings settings(m_dir->path());
        settings.setValue(kLook, kMode, QStringLiteral("dark"));
        QVERIFY(!settings.isModified(kLook, kMode));
        AppearanceStore shell(path("appearance.json"));
        QVERIFY(shell.updateSystemColorScheme(false));
        QCOMPARE(json("appearance.json").value(QLatin1String("settings")).toObject().value(kMode),
                 QJsonValue(QStringLiteral("light")));
        QTRY_VERIFY(settings.isModified(kLook, kMode));
        QCOMPARE(settings.value(kLook, kMode), QVariant(QStringLiteral("dark")));
        QCOMPARE(settings.value(kLook, kFollow), QVariant(false));

        // A palette with no mode of its own leaves the newer mode alone.
        settings.discard({{kLook, kMode}});
        QCOMPARE(settings.value(kLook, kMode), QVariant(QStringLiteral("light")));
        settings.setValue(kLook, kPalette, QStringLiteral("ember"));
        QVERIFY(shell.updateSystemColorScheme(true));
        QTRY_COMPARE(settings.value(kLook, kMode), QVariant(QStringLiteral("dark")));
        QCOMPARE(settings.value(kLook, kPalette), QVariant(QStringLiteral("ember")));
        QCOMPARE(settings.value(kLook, kFollow), QVariant(true));
        // The reset of the mode ends the one of the system.
        settings.reset({{kLook, kMode}});
        QCOMPARE(settings.value(kLook, kFollow), QVariant(false));
    }

    // A palette changes values that no page shows. A discard of the page takes them back, also beside other changes.
    void aDiscardOfThePaletteLeavesNothing()
    {
        write("appearance.json", R"({"version": 1, "settings": {"palette": "wallpaper"}})");
        LambentSettings settings(m_dir->path());
        LookPageController look(QStringLiteral("look"), settings, page("look").entries);
        const QString included = QStringLiteral("includedPalette");
        const QVariant before = AppearanceStore(path("appearance.json")).values().value(included);
        const QVariant ember = QStringLiteral("ember");
        QVERIFY(before != ember);
        settings.setValue(kLook, kPalette, ember);
        settings.setValue(kLook, QStringLiteral("edge"), QStringLiteral("bottom"));
        look.discard();
        QVERIFY(settings.isModified(kLook, QStringLiteral("edge")));
        QVERIFY(settings.commit());
        QCOMPARE(AppearanceStore(path("appearance.json")).values().value(included), before);

        // The user tries a palette and goes back.
        settings.setValue(kLook, kPalette, ember);
        settings.setValue(kLook, kPalette, QStringLiteral("wallpaper"));
        settings.setValue(kLook, QStringLiteral("radius"), 9);
        QVERIFY(settings.commit());
        QCOMPARE(AppearanceStore(path("appearance.json")).values().value(included), before);
    }

    // The shell saves a palette of the user while the page is open.
    void aNewPaletteOfTheUserIsAChoiceAtOnce()
    {
        LambentSettings settings(m_dir->path());
        LookPageController look(QStringLiteral("look"), settings, page("look").entries);
        QSignalSpy changed(&look, &LookPageController::paletteStateChanged);
        settings.setValue(kLook, kPalette, QStringLiteral("ember"));
        QVERIFY(!look.hasOwnPalette());
        AppearanceStore shell(path("appearance.json"));
        QVERIFY2(shell.setLibraryPalette(QStringLiteral("Mine"), PhosphorTheme::PaletteStore::defaultPalette()),
                 qPrintable(shell.error()));
        QTRY_VERIFY(look.hasOwnPalette());
        QCOMPARE(changed.count(), 1);
        QCOMPARE(settings.value(kLook, kPalette), QVariant(QStringLiteral("ember")));
    }

    void aFaultyFileIsNotReplaced_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QString>("group");
        QTest::addColumn<QString>("key");
        QTest::addColumn<QVariant>("value");
        QTest::addColumn<QByteArray>("wrongValue");
        QTest::newRow("a file with rules") << QStringLiteral("idle.json") << kIdle << kLockTime << QVariant(900)
                                           << QByteArray(R"({"ac": {"dimTimeoutSec": "soon"}})");
        QTest::newRow("the appearance") << QStringLiteral("appearance.json") << kLook << QStringLiteral("radius")
                                        << QVariant(9) << QByteArray(R"({"version": 1, "settings": {"edge": "left"}})");
    }

    void aFaultyFileIsNotReplaced()
    {
        QFETCH(const QString, file);
        QFETCH(const QString, group);
        QFETCH(const QString, key);
        QFETCH(const QVariant, value);
        QFETCH(const QByteArray, wrongValue);
        const QByteArray name = file.toLatin1();
        const QByteArray faulty = "{ no json";
        write(name.constData(), faulty);
        LambentSettings settings(m_dir->path());
        const auto shown = [&settings, &file] {
            QStringList details;
            for (const PhosphorControl::Notice* const notice : settings.notices()) {
                if (!notice->text().isEmpty()) {
                    details.append(notice->detail());
                }
            }
            return details.size() == 1 && details.constFirst().contains(file);
        };
        QTRY_VERIFY(shown());

        settings.setValue(group, key, value);
        const auto saved = settings.save({{group, key}});
        QVERIFY(!saved);
        QVERIFY2(!saved.error().isEmpty(), "no reason");
        QCOMPARE(bytes(name.constData()), faulty);
        QVERIFY(settings.isModified(group, key));

        // The other files do not wait for it.
        settings.setValue(kNight, QStringLiteral("enabled"), true);
        QVERIFY(!settings.commit());
        QVERIFY(!settings.isModified(kNight, QStringLiteral("enabled")));

        // One wrong value has a message too, and the message goes when the file is good.
        const auto isQuiet = [&settings] {
            return std::ranges::all_of(settings.notices(), [](const PhosphorControl::Notice* notice) {
                return notice->text().isEmpty();
            });
        };
        const QByteArray good = "{\"version\": 1, \"settings\": {}}";
        write(name.constData(), good);
        QTRY_VERIFY(isQuiet());
        write(name.constData(), wrongValue);
        QTRY_VERIFY(shown());
        write(name.constData(), good);
        QTRY_VERIFY(isQuiet());
        QCOMPARE(settings.value(group, key), value);
        QVERIFY(settings.commit());
    }

    void theRulesKeepTheirOrderAndTheirRows()
    {
        const char* const file = "notification-rules.json";
        NotificationRules rules(path(file));
        const auto order = [&rules] {
            QStringList apps;
            for (const QVariant& rule : rules.model()->rules()) {
                apps.append(rule.toMap().value(QStringLiteral("appId")).toString());
            }
            return apps;
        };
        QVERIFY(rules.model()->addRule(QStringLiteral("web")));
        QVERIFY(rules.model()->addRule(QStringLiteral("chat")));
        const QStringList both{QStringLiteral("chat"), QStringLiteral("web")};
        QSignalSpy resets(rules.model(), &QAbstractItemModel::modelReset);
        QSignalSpy removals(rules.model(), &QAbstractItemModel::rowsRemoved);
        rules.apply();
        QCOMPARE(order(), both);
        {
            PhosphorShellNotifications::NotificationRulesModel shell;
            shell.setStateFilePath(path(file));
            QCOMPARE(shell.rules(), rules.model()->rules());
            // The shell changes one rule and adds a different one.
            QVERIFY(shell.updateRule(QStringLiteral("web"), true, 0));
            QVERIFY(shell.addRule(QStringLiteral("mail")));
        }
        QTRY_COMPARE(order(), QStringList(QStringLiteral("mail")) + both);
        QCOMPARE(rules.model()->ruleFor(QStringLiteral("web")).value(QStringLiteral("suppress")), QVariant(true));
        QVERIFY(rules.model()->updateRule(QStringLiteral("chat"), false, 5000));
        rules.discard();
        QCOMPARE(rules.model()->ruleFor(QStringLiteral("chat")).value(QStringLiteral("timeout")), QVariant(-1));
        QCOMPARE(resets.count(), 0);
        QCOMPARE(removals.count(), 0);

        // A removed rule goes back to its place.
        QVERIFY(rules.model()->removeRule(QStringLiteral("chat")));
        rules.discard();
        QCOMPARE(order(), QStringList(QStringLiteral("mail")) + both);
    }

    void theRulesOfTheAppsWaitForApply()
    {
        const char* const file = "notification-rules.json";
        NotificationRules rules(path(file));
        QSignalSpy dirty(&rules, &NotificationRules::dirtyChanged);
        QSignalSpy applied(&rules, &NotificationRules::applyResult);
        QVERIFY(rules.model()->addRule(QStringLiteral("org.example.Chat"), QStringLiteral("Chat"), true, -1,
                                       QStringLiteral("globe")));
        QVERIFY(rules.isDirty());
        QVERIFY(!QFile::exists(path(file)));
        rules.apply();
        QCOMPARE(applied.takeFirst().at(0), QVariant(true));
        QVERIFY(!rules.isDirty());
        QCOMPARE(dirty.count(), 2);
        const QJsonObject saved = json(file).value(QLatin1String("rules")).toArray().at(0).toObject();
        QCOMPARE(saved.value(QLatin1String("appName")), QJsonValue(QStringLiteral("Chat")));
        QCOMPARE(saved.value(QLatin1String("suppress")), QJsonValue(true));
        QCOMPARE(saved.value(QLatin1String("icon")), QJsonValue(QStringLiteral("globe")));

        // The shell adds a rule while the user changes another one.
        QVERIFY(rules.model()->updateRule(QStringLiteral("org.example.Chat"), false, 3000));
        {
            PhosphorShellNotifications::NotificationRulesModel shell;
            shell.setStateFilePath(path(file));
            QVERIFY(shell.addRule(QStringLiteral("org.example.Mail")));
        }
        QTRY_VERIFY(rules.model()->hasRule(QStringLiteral("org.example.Mail")));
        QCOMPARE(rules.model()->ruleFor(QStringLiteral("org.example.Chat")).value(QStringLiteral("timeout")),
                 QVariant(3000));
        rules.discard();
        QVERIFY(!rules.isDirty());
        QCOMPARE(rules.model()->rowCount(), 2);
        QCOMPARE(rules.model()->ruleFor(QStringLiteral("org.example.Chat")).value(QStringLiteral("timeout")),
                 QVariant(-1));

        // The reset removes the rules with Apply. A file with a mistake stays.
        rules.resetToDefaults();
        QVERIFY(rules.isDirty());
        const QByteArray good = bytes(file);
        write(file, "{ no json");
        rules.apply();
        QCOMPARE(applied.constLast().at(0), QVariant(false));
        QVERIFY(applied.constLast().at(1).toString().contains(QLatin1String(file)));
        QCOMPARE(bytes(file), QByteArray("{ no json"));
        QVERIFY(rules.isDirty());
        QTRY_VERIFY(!rules.notice()->text().isEmpty());
        write(file, good);
        QTRY_VERIFY(rules.notice()->text().isEmpty());
        QVERIFY(rules.isDirty());
        rules.apply();
        QCOMPARE(applied.constLast().at(0), QVariant(true));
        QVERIFY(json(file).value(QLatin1String("rules")).toArray().isEmpty());
    }
};

QTEST_MAIN(TestLambentModuleSettings)
#include "test_lambent_module_settings.moc"
