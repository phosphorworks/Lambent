// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The tables of the settings files. The expected values are literals, so a change of a default or of a range fails
// here. The test of each controller checks that the controller uses its table.

#include "SettingsTables.h"

#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <optional>
#include <span>
#include <vector>

using namespace PhosphorShellApp;
using Kind = ConfigRule::Kind;

namespace {

/// One setting, as the user sees it.
struct Expected
{
    const char* path;
    Kind kind;
    QJsonValue value;
    int minimum = 0;
    int maximum = 0;
    QStringList choices = {};
    const char* below = "";
    const char* unlike = "";
};

struct Table
{
    const char* file;
    std::span<const ConfigRule> rules;
    std::vector<Expected> expected;
};

[[nodiscard]] std::vector<Table> tables()
{
    const auto text = [](const char* value) {
        return QJsonValue(QString::fromLatin1(value));
    };
    return {
        {"idle.json",
         IdleSettings::Rules,
         {{"ac.dimTimeoutSec", Kind::Integer, 300, 0, 86400},
          {"ac.lockTimeoutSec", Kind::Integer, 300, 0, 86400},
          {"ac.dpmsTimeoutSec", Kind::Integer, 600, 0, 86400},
          {"ac.suspendTimeoutSec", Kind::Integer, 900, 0, 86400},
          {"battery.dimTimeoutSec", Kind::Integer, 120, 0, 86400},
          {"battery.lockTimeoutSec", Kind::Integer, 300, 0, 86400},
          {"battery.dpmsTimeoutSec", Kind::Integer, 300, 0, 86400},
          {"battery.suspendTimeoutSec", Kind::Integer, 600, 0, 86400}}},
        {"power-policy.json",
         PowerPolicySettings::Rules,
         {{"lowBatteryThresholdPct", Kind::Integer, 15, 2, 50},
          {"criticalBatteryThresholdPct", Kind::Integer, 5, 1, 49, {}, "lowBatteryThresholdPct"},
          {"criticalGraceSec", Kind::Integer, 30, 0, 300},
          {"criticalAction",
           Kind::Choice,
           text("suspend"),
           0,
           0,
           {QStringLiteral("suspend"), QStringLiteral("hibernate"), QStringLiteral("ignore")}},
          {"overrideSuspendInhibitOnCritical", Kind::Boolean, true}}},
        {"bell.json",
         BellSettings::Rules,
         {{"enabled", Kind::Boolean, true},
          {"audible", Kind::Boolean, true},
          {"visual", Kind::Boolean, true},
          {"respectDoNotDisturb", Kind::Boolean, true},
          {"soundPath", Kind::Text, text(""), 0, 4096},
          {"minIntervalMs", Kind::Integer, 100, 0, 60000}}},
        {"nightlight.json",
         NightLightSettings::Rules,
         {{"enabled", Kind::Boolean, false},
          {"schedule",
           Kind::Choice,
           text("custom"),
           0,
           0,
           {QStringLiteral("custom"), QStringLiteral("manual"), QStringLiteral("automatic")}},
          {"temperature", Kind::Integer, 4500, 1000, 6500},
          {"evening", Kind::Time, text("18:00")},
          {"morning", Kind::Time, text("06:00"), 0, 0, {}, "", "evening"},
          {"latitude", Kind::Number, QJsonValue::Null, -90, 90},
          {"longitude", Kind::Number, QJsonValue::Null, -180, 180}}},
        {"desktop.json",
         DesktopSettingsTable::Rules,
         {{"iconSize",
           Kind::Choice,
           text("medium"),
           0,
           0,
           {QStringLiteral("small"), QStringLiteral("medium"), QStringLiteral("large")}},
          {"sortBy",
           Kind::Choice,
           text("name"),
           0,
           0,
           {QStringLiteral("name"), QStringLiteral("type"), QStringLiteral("size"), QStringLiteral("date")}},
          {"reverseOrder", Kind::Boolean, false},
          {"foldersFirst", Kind::Boolean, true},
          {"arrangeAutomatically", Kind::Boolean, false},
          {"alignToGrid", Kind::Boolean, true},
          {"lockPlaces", Kind::Boolean, false},
          {"previews", Kind::Boolean, true},
          {"showTrash", Kind::Boolean, true},
          {"showIcons", Kind::Boolean, true}}},
    };
}

/// The setting for the message of a failure.
[[nodiscard]] QByteArray nameOf(const Table& table, const ConfigRule& rule)
{
    return QStringLiteral("%1: %2").arg(QLatin1StringView(table.file), rule.path).toLocal8Bit();
}

} // namespace

class TestSettingsTables : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void eachSettingKeepsItsDefaultAndRange()
    {
        for (const Table& table : tables()) {
            QCOMPARE(table.rules.size(), table.expected.size());
            for (std::size_t i = 0; i < table.rules.size(); ++i) {
                const ConfigRule& rule = table.rules[i];
                const Expected& expected = table.expected[i];
                QVERIFY2(rule.path == QLatin1StringView(expected.path), nameOf(table, rule).constData());
                QVERIFY2(rule.kind == expected.kind, nameOf(table, rule).constData());
                QVERIFY2(rule.defaultValue() == expected.value, nameOf(table, rule).constData());
                QVERIFY2(rule.minimum == expected.minimum, nameOf(table, rule).constData());
                QVERIFY2(rule.maximum == expected.maximum, nameOf(table, rule).constData());
                QStringList choices;
                for (const QLatin1StringView choice : rule.choices) {
                    choices.append(choice);
                }
                QVERIFY2(choices == expected.choices, nameOf(table, rule).constData());
                QVERIFY2(rule.below == QLatin1StringView(expected.below), nameOf(table, rule).constData());
                QVERIFY2(rule.unlike == QLatin1StringView(expected.unlike), nameOf(table, rule).constData());
            }
        }
    }

    void aMissingAnEmptyAndAFaultyFileGiveTheDefaults_data()
    {
        QTest::addColumn<std::optional<QByteArray>>("content");
        QTest::addColumn<int>("mistakes");
        QTest::newRow("missing") << std::optional<QByteArray>() << 0;
        QTest::newRow("empty object") << std::optional<QByteArray>("{}") << 0;
        QTest::newRow("empty") << std::optional<QByteArray>("") << 1;
        QTest::newRow("no JSON") << std::optional<QByteArray>("{\"enabled\": ") << 1;
    }
    void aMissingAnEmptyAndAFaultyFileGiveTheDefaults()
    {
        QFETCH(std::optional<QByteArray>, content);
        QFETCH(int, mistakes);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        for (const Table& table : tables()) {
            const QString path = dir.filePath(QString::fromLatin1(table.file));
            if (content) {
                QFile file(path);
                QVERIFY(file.open(QIODevice::WriteOnly));
                QCOMPARE(file.write(*content), content->size());
            }
            const ConfigFile config(path, table.rules);
            QCOMPARE(config.mistakes().size(), mistakes);
            QVERIFY(!config.hasSavedValues());
            for (const Expected& expected : table.expected) {
                QCOMPARE(config.value(QLatin1StringView(expected.path)), expected.value);
            }
        }
    }
};

QTEST_GUILESS_MAIN(TestSettingsTables)
#include "test_settings_tables.moc"
