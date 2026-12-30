// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ConfigFile: a settings file that the user edits by hand while the shell runs.

#include "ConfigFile.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <array>
#include <memory>

using namespace PhosphorShellApp;
using Kind = ConfigRule::Kind;

namespace {

constexpr QLatin1StringView kOn("on");
constexpr QLatin1StringView kHigh("high");
constexpr QLatin1StringView kLow("low");
constexpr QLatin1StringView kAction("action");
constexpr QLatin1StringView kSound("sound");
constexpr QLatin1StringView kTime("battery.time");
constexpr QLatin1StringView kNorth("north");
constexpr QLatin1StringView kStart("start");
constexpr QLatin1StringView kEnd("end");

constexpr std::array kActions{QLatin1StringView("suspend"), QLatin1StringView("ignore")};
constexpr std::array kRules{
    ConfigRule{.path = kOn, .fallback = 1},
    ConfigRule{.path = kHigh, .kind = Kind::Integer, .fallback = 20, .minimum = 2, .maximum = 50},
    ConfigRule{.path = kLow, .kind = Kind::Integer, .fallback = 5, .minimum = 1, .maximum = 49, .below = kHigh},
    ConfigRule{.path = kAction, .kind = Kind::Choice, .choices = kActions},
    ConfigRule{.path = kSound, .kind = Kind::Text, .maximum = 10},
    ConfigRule{.path = kTime, .kind = Kind::Integer, .fallback = 60, .maximum = 100},
    ConfigRule{.path = kNorth, .kind = Kind::Number, .minimum = -90, .maximum = 90},
    ConfigRule{.path = kStart, .kind = Kind::Time, .fallback = 18 * 60},
    ConfigRule{.path = kEnd, .kind = Kind::Time, .fallback = 6 * 60 + 30, .unlike = kStart},
};

/// The message about a file that cannot be read waits 1 second for a better one.
constexpr int kLongerThanTheWait = 2000;

} // namespace

class TestConfigFile : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
        m_path = m_dir->filePath(QStringLiteral("test.json"));
    }

    void eachKindHasItsValues_data()
    {
        QTest::addColumn<QString>("path");
        QTest::addColumn<QJsonValue>("good");
        QTest::addColumn<QJsonValue>("wrong");
        QTest::addColumn<QString>("reason");
        QTest::newRow("boolean") << QString(kOn) << QJsonValue(false) << QJsonValue(0)
                                 << QStringLiteral("on must be true or false");
        QTest::newRow("too large") << QString(kHigh) << QJsonValue(50) << QJsonValue(51)
                                   << QStringLiteral("high must be a whole number from 2 to 50");
        QTest::newRow("too small") << QString(kHigh) << QJsonValue(6) << QJsonValue(1)
                                   << QStringLiteral("high must be a whole number from 2 to 50");
        QTest::newRow("part of a number") << QString(kTime) << QJsonValue(0) << QJsonValue(1.5)
                                          << QStringLiteral("battery.time must be a whole number from 0 to 100");
        QTest::newRow("a number as a text") << QString(kTime) << QJsonValue(100) << QJsonValue(QStringLiteral("7"))
                                            << QStringLiteral("battery.time must be a whole number from 0 to 100");
        QTest::newRow("not below the other") << QString(kLow) << QJsonValue(19) << QJsonValue(20)
                                             << QStringLiteral("low must be a whole number from 1 to 19");
        QTest::newRow("choice") << QString(kAction) << QJsonValue(QStringLiteral("ignore"))
                                << QJsonValue(QStringLiteral("Ignore"))
                                << QStringLiteral("action must be one of: suspend, ignore");
        QTest::newRow("text") << QString(kSound) << QJsonValue(QStringLiteral("0123456789"))
                              << QJsonValue(QStringLiteral("0123456789a"))
                              << QStringLiteral("sound must be text with at most 10 characters");
        QTest::newRow("number") << QString(kNorth) << QJsonValue(-33.9) << QJsonValue(90.1)
                                << QStringLiteral("north must be a number from -90 to 90");
        QTest::newRow("a text as a number") << QString(kNorth) << QJsonValue(0) << QJsonValue(QStringLiteral("0"))
                                            << QStringLiteral("north must be a number from -90 to 90");
        QTest::newRow("time") << QString(kStart) << QJsonValue(QStringLiteral("21:15"))
                              << QJsonValue(QStringLiteral("24:00"))
                              << QStringLiteral("start must be a time such as 21:30");
        QTest::newRow("a number as a time") << QString(kStart) << QJsonValue(QStringLiteral("00:00")) << QJsonValue(21)
                                            << QStringLiteral("start must be a time such as 21:30");
        QTest::newRow("the same as the other")
            << QString(kEnd) << QJsonValue(QStringLiteral("18:01")) << QJsonValue(QStringLiteral("18:00"))
            << QStringLiteral("end must not be the same as start");
    }
    void eachKindHasItsValues()
    {
        QFETCH(QString, path);
        QFETCH(QJsonValue, good);
        QFETCH(QJsonValue, wrong);
        QFETCH(QString, reason);
        const QLatin1StringView key = ruleOf(path).path;

        ConfigFile config(m_path, kRules);
        const auto refused = config.save(key, wrong);
        QVERIFY(!refused);
        QCOMPARE(refused.error().kind, ConfigFile::SaveError::Kind::WrongValue);
        QCOMPARE(refused.error().reason, reason);
        QVERIFY(!QFile::exists(m_path));
        QVERIFY(!config.isSaved(key));

        QSignalSpy changed(&config, &ConfigFile::changed);
        QVERIFY(config.save(key, good));
        QCOMPARE(config.value(key), good);
        QVERIFY(config.isSaved(key));
        QCOMPARE(changed.count(), 1);
        QCOMPARE(changed.at(0).at(0).toStringList(), QStringList{path});
        QCOMPARE(ConfigFile(m_path, kRules).value(key), good);

        // The same value in the file, by hand.
        QVERIFY(put(path, wrong));
        QCOMPARE(reasons(config.check()), QStringList{reason});
        config.load();
        QCOMPARE(reasons(config.mistakes()), QStringList{reason});
        QCOMPARE(config.value(key), good);
        QVERIFY(!config.isSaved(key));

        QVERIFY(config.reset(key));
        QCOMPARE(config.value(key), ruleOf(path).defaultValue());
        QVERIFY(config.mistakes().isEmpty());
        QVERIFY(!config.hasSavedValues());
    }

    void aNumberWithoutADefaultIsNull()
    {
        ConfigFile config(m_path, kRules);
        QVERIFY(config.value(kNorth).isNull());
        QCOMPARE(config.value(kStart), QJsonValue(QStringLiteral("18:00")));
        QCOMPARE(config.value(kEnd), QJsonValue(QStringLiteral("06:30")));
        QVERIFY(!config.save(kNorth, qQNaN()));
        QVERIFY(!QFile::exists(m_path));
    }

    void severalSettingsAreOneWrite()
    {
        ConfigFile config(m_path, kRules);
        QSignalSpy changed(&config, &ConfigFile::changed);
        const QString early = QStringLiteral("06:30");
        const QString late = QStringLiteral("18:00");
        // One at a time, the first of the two would be refused.
        QVERIFY(config.save({{kStart, early}, {kEnd, late}}));
        QCOMPARE(changed.count(), 1);
        QCOMPARE(changed.at(0).at(0).toStringList(), (QStringList{kStart, kEnd}));
        const QByteArray before = bytes();
        // One wrong value: nothing changes.
        QVERIFY(!config.save({{kOn, false}, {kStart, QStringLiteral("late")}}));
        QVERIFY(!config.save({{kStart, late}, {kEnd, late}}));
        QVERIFY(!config.save(kStart, late));
        QVERIFY(!config.reset(kStart));
        QCOMPARE(bytes(), before);
        QCOMPARE(config.value(kOn), QJsonValue(true));
        QCOMPARE(config.value(kStart), QJsonValue(early));
        QCOMPARE(changed.count(), 1);

        // An undefined value takes its setting out of the file.
        QVERIFY(config.save({{kStart, QJsonValue::Undefined}, {kEnd, QStringLiteral("07:00")}, {kOn, false}}));
        QCOMPARE(changed.count(), 2);
        QVERIFY(!config.isSaved(kStart));
        QCOMPARE(config.value(kStart), QJsonValue(late));
        QCOMPARE(config.value(kEnd), QJsonValue(QStringLiteral("07:00")));
    }

    // An edit that makes the two the same keeps both from before.
    void twoTimesThatMustDiffer()
    {
        QVERIFY(write(R"({"start": "20:00", "end": "07:00"})"));
        ConfigFile config(m_path, kRules);
        QVERIFY(write(R"({"start": "05:00", "end": "05:00", "on": false})"));
        config.load();
        QCOMPARE(reasons(config.mistakes()), QStringList{QStringLiteral("end must not be the same as start")});
        QCOMPARE(config.value(kStart), QJsonValue(QStringLiteral("20:00")));
        QCOMPARE(config.value(kEnd), QJsonValue(QStringLiteral("07:00")));
        QCOMPARE(config.value(kOn), QJsonValue(false));
        // A default counts as a value of the file.
        QVERIFY(write(R"({"end": "18:00"})"));
        config.load();
        QCOMPARE(config.mistakes().size(), 1);
        QCOMPARE(config.value(kEnd), QJsonValue(QStringLiteral("07:00")));
    }

    void aSaveKeepsWhatTheUserWrote()
    {
        QVERIFY(write(R"({"on": "yes", "mine": [1], "battery": {"time": 7, "other": 1}})"));
        ConfigFile config(m_path, kRules);
        QCOMPARE(config.value(kOn), QJsonValue(true));
        QVERIFY(config.save(kHigh, 30));
        QJsonObject root = read();
        QCOMPARE(root[kOn], QJsonValue(QStringLiteral("yes")));
        QCOMPARE(root[QLatin1String("mine")], QJsonValue(QJsonArray{1}));
        QCOMPARE(root[QLatin1String("battery")],
                 QJsonValue(QJsonObject{{QStringLiteral("time"), 7}, {QStringLiteral("other"), 1}}));
        QCOMPARE(root[kHigh], QJsonValue(30));
        QVERIFY(config.reset(kTime));
        QCOMPARE(read()[QLatin1String("battery")], QJsonValue(QJsonObject{{QStringLiteral("other"), 1}}));
        // The user changes this setting with a program, so the mistake goes away.
        QVERIFY(config.save(kOn, false));
        QCOMPARE(read()[kOn], QJsonValue(false));
        QVERIFY(config.mistakes().isEmpty());
    }

    void theSmallerNumberGoesDownToo()
    {
        ConfigFile config(m_path, kRules);
        QVERIFY(config.save(kLow, 10));
        QSignalSpy changed(&config, &ConfigFile::changed);
        QVERIFY(config.save(kHigh, 8));
        QCOMPARE(config.value(kLow), QJsonValue(7));
        QCOMPARE(read()[kLow], QJsonValue(7));
        QCOMPARE(changed.count(), 1);
        QCOMPARE(changed.at(0).at(0).toStringList(), (QStringList{kHigh, kLow}));
        // A default that is too large for the other number fits too.
        QVERIFY(config.reset(kLow));
        QVERIFY(config.save(kHigh, 3));
        QCOMPARE(config.value(kLow), QJsonValue(2));
        QVERIFY(!config.isSaved(kLow));
    }

    // The value of the user counts after a wrong edit, until the entry goes away.
    void aWrongEditKeepsTheValueOfTheUser()
    {
        QVERIFY(write(R"({"battery": {"time": 60}})"));
        ConfigFile config(m_path, kRules);
        QVERIFY(config.hasSavedValues());
        for (const char* wrong : {R"({"battery": {"time": "60s"}})", R"({"battery": 3})", "{"}) {
            QVERIFY(write(wrong));
            config.load();
            QVERIFY(config.hasSavedValues());
        }
        // 60 is also the default, so only the owner of the value changes.
        QSignalSpy changed(&config, &ConfigFile::changed);
        QVERIFY(write("{}"));
        config.load();
        QVERIFY(!config.hasSavedValues());
        QCOMPARE(changed.count(), 1);
        // There is no value from before here.
        QVERIFY(write(R"({"battery": {"time": "60s"}})"));
        QVERIFY(!ConfigFile(m_path, kRules).hasSavedValues());
    }

    void aSaveFitsTheNumberInUse()
    {
        QVERIFY(write(R"({"high": 10})"));
        ConfigFile config(m_path, kRules);
        QVERIFY(write(R"({"high": "x"})"));
        config.load();
        const auto saved = config.save(kLow, 12);
        QVERIFY(!saved);
        QCOMPARE(saved.error().reason, QStringLiteral("low must be a whole number from 1 to 9"));
        QCOMPARE(bytes(), QByteArray(R"({"high": "x"})"));
        QVERIFY(config.save(kLow, 9));
        QCOMPARE(config.value(kLow), QJsonValue(9));
    }

    void aFileThatCannotBeReadRefusesASave_data()
    {
        QTest::addColumn<QByteArray>("text");
        QTest::newRow("not JSON") << QByteArray("{\n\"high\": 30,,\n}");
        QTest::newRow("a list") << QByteArray("[1]");
        QTest::newRow("too large") << QByteArray(R"({"high": 30})" + QByteArray(70 * 1024, ' '));
    }
    void aFileThatCannotBeReadRefusesASave()
    {
        QFETCH(QByteArray, text);
        ConfigFile config(m_path, kRules);
        QVERIFY(config.save(kHigh, 40));
        QVERIFY(write(text));
        config.load();
        QCOMPARE(config.value(kHigh), QJsonValue(40));
        QCOMPARE(config.mistakes().size(), 1);
        QCOMPARE(config.check().size(), 1);
        for (const auto& saved : {config.save(kHigh, 30), config.reset(kHigh)}) {
            QVERIFY(!saved);
            QCOMPARE(saved.error().kind, ConfigFile::SaveError::Kind::NotSaved);
            QVERIFY2(saved.error().reason.startsWith(QLatin1String("test.json")), qPrintable(saved.error().reason));
        }
        QCOMPARE(config.value(kHigh), QJsonValue(40));
        QCOMPARE(bytes(), text);
        QCOMPARE(ConfigFile(m_path, kRules).value(kHigh), QJsonValue(20));
    }

    void aGroupThatIsNoObjectRefusesASave()
    {
        QVERIFY(write(R"({"battery": 3})"));
        ConfigFile config(m_path, kRules);
        QCOMPARE(reasons(config.mistakes()), QStringList{QStringLiteral("battery must be an object")});
        QVERIFY(!config.save(kTime, 5));
        QCOMPARE(config.value(kTime), QJsonValue(60));
        QVERIFY(config.save(kHigh, 30));
        QCOMPARE(read()[QLatin1String("battery")], QJsonValue(3));
    }

    void aSaveThatFailsChangesNothing()
    {
        // A file is in the place of the folder, which also stops root.
        QVERIFY(write("{}"));
        ConfigFile config(m_path + QStringLiteral("/inner/test.json"), kRules);
        QSignalSpy changed(&config, &ConfigFile::changed);
        const auto saved = config.save(kHigh, 30);
        QVERIFY(!saved);
        QCOMPARE(saved.error().kind, ConfigFile::SaveError::Kind::NotSaved);
        QCOMPARE(config.value(kHigh), QJsonValue(20));
        QVERIFY(!config.isSaved(kHigh));
        QCOMPARE(changed.count(), 0);
    }

    // A save into an empty file would hold one setting, and each other setting in use would go to its default.
    void anEmptyFileStays()
    {
        for (const QByteArray& blank : {QByteArray(), QByteArrayLiteral(" \n")}) {
            QVERIFY(write(R"({"on": false})"));
            ConfigFile running(m_path, kRules);
            QVERIFY(write(blank));
            ConfigFile started(m_path, kRules);
            QCOMPARE(started.mistakes().size(), 1);
            for (ConfigFile* config : {&running, &started}) {
                const auto saved = config->save(kHigh, 30);
                QVERIFY(!saved);
                QCOMPARE(saved.error().kind, ConfigFile::SaveError::Kind::NotSaved);
                QCOMPARE(saved.error().reason, QStringLiteral("test.json: the file is empty"));
                QCOMPARE(config->value(kHigh), QJsonValue(20));
            }
            QCOMPARE(running.value(kOn), QJsonValue(false));
            QFile file(m_path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), blank);
            file.close();
            // The user corrects the file, and the next save keeps the rest of it.
            QVERIFY(write(R"({"on": false})"));
            QVERIFY(started.save(kHigh, 30));
            QCOMPARE(read()[kOn], QJsonValue(false));
            // A removed file is a new start.
            QVERIFY(QFile::remove(m_path));
            QVERIFY(started.save(kHigh, 30));
            QCOMPARE(read()[kHigh], QJsonValue(30));
        }
    }

    void theEditsOfTheUserCount()
    {
        QVERIFY(write(R"({"high": 30})"));
        ConfigFile config(m_path, kRules);
        QSignalSpy changed(&config, &ConfigFile::changed);
        QSignalSpy told(&config, &ConfigFile::fileMistake);
        config.followFile();

        QVERIFY(write(R"({"high": 31})"));
        QTRY_COMPARE(config.value(kHigh), QJsonValue(31));
        // The value from before stays, and the other change counts.
        QVERIFY(write(R"({"high": 1000, "on": false})"));
        QTRY_COMPARE(told.count(), 1);
        QCOMPARE(told.at(0).at(0).toString(),
                 QStringLiteral("test.json: high must be a whole number from 2 to 50. Keeping the current value."));
        QCOMPARE(config.value(kHigh), QJsonValue(31));
        QCOMPARE(config.value(kOn), QJsonValue(false));

        // The same mistake in a second save is told again.
        for (int saves = 2; saves <= 3; ++saves) {
            QVERIFY(write("{\n\"high\" 5}"));
            QTRY_COMPARE(told.count(), saves);
            const QString text = told.last().at(0).toString();
            QVERIFY2(text.startsWith(QLatin1String("test.json, line 2: "))
                         && text.endsWith(QLatin1String(" Keeping the current settings.")),
                     qPrintable(text));
        }
        QCOMPARE(config.value(kHigh), QJsonValue(31));

        // A file that is not there gives the defaults, and it is not a mistake.
        QVERIFY(QFile::remove(m_path));
        QTRY_COMPARE(config.value(kHigh), QJsonValue(20));
        QCOMPARE(config.value(kOn), QJsonValue(true));
        QVERIFY(config.mistakes().isEmpty());
        QCOMPARE(told.count(), 3);
        QVERIFY(changed.count() >= 3);
    }

    void aSaveOfTheShellIsOneChange()
    {
        QVERIFY(write(R"({"on": 1})"));
        ConfigFile config(m_path, kRules);
        QSignalSpy told(&config, &ConfigFile::fileMistake);
        config.followFile();
        QTRY_COMPARE(told.count(), 1);
        QCOMPARE(told.at(0).at(0).toString(),
                 QStringLiteral("test.json: on must be true or false. Using the default."));

        // The mistake stays in the file, but it is not new.
        QSignalSpy changed(&config, &ConfigFile::changed);
        QVERIFY(config.save(kHigh, 30));
        QTest::qWait(kLongerThanTheWait);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(told.count(), 1);
        // A second save that changes nothing does not make it new.
        QVERIFY(config.save(kHigh, 31));
        QVERIFY(config.save(kHigh, 31));
        QTest::qWait(kLongerThanTheWait);
        QCOMPARE(told.count(), 1);

        // The user saves a mistake, and the shell saves before it saw that.
        QVERIFY(write(R"({"high": 30, "action": "sleep"})"));
        QVERIFY(config.save(kTime, 5));
        QCOMPARE(told.count(), 2);
        QTest::qWait(kLongerThanTheWait);
        QCOMPARE(told.count(), 2);
        QCOMPARE(read()[kAction], QJsonValue(QStringLiteral("sleep")));
    }

    void aHeldFileWaits()
    {
        ConfigFile config(m_path, kRules);
        QSignalSpy told(&config, &ConfigFile::fileMistake);
        config.followFile();
        config.setFileHeld(true);
        QVERIFY(write(R"({"high": 30, "on": 1})"));
        QTest::qWait(kLongerThanTheWait);
        QCOMPARE(config.value(kHigh), QJsonValue(20));
        QCOMPARE(told.count(), 0);
        config.setFileHeld(false);
        QTRY_COMPARE(config.value(kHigh), QJsonValue(30));
        QTRY_COMPARE(told.count(), 1);

        // A save in the hold keeps the edit, and its mistake is told after the hold.
        config.setFileHeld(true);
        QVERIFY(write(R"({"high": 31, "on": 2})"));
        QVERIFY(config.save(kTime, 4));
        QVERIFY(config.save(kTime, 5));
        QTest::qWait(kLongerThanTheWait);
        QCOMPARE(told.count(), 1);
        config.setFileHeld(false);
        QTRY_COMPARE(told.count(), 2);
        QCOMPARE(config.value(kHigh), QJsonValue(31));
        QCOMPARE(config.value(kTime), QJsonValue(5));
    }

    void aMistakeAtTheStartIsTold_data()
    {
        QTest::addColumn<QByteArray>("text");
        QTest::addColumn<QString>("end");
        QTest::newRow("not JSON") << QByteArray("{") << QStringLiteral(" Using the defaults.");
        QTest::newRow("empty") << QByteArray() << QStringLiteral(" Using the defaults.");
        QTest::newRow("wrong value") << QByteArray(R"({"high": 0})") << QStringLiteral(" Using the default.");
    }
    void aMistakeAtTheStartIsTold()
    {
        QFETCH(QByteArray, text);
        QFETCH(QString, end);
        QVERIFY(write(text));
        ConfigFile config(m_path, kRules);
        QSignalSpy told(&config, &ConfigFile::fileMistake);
        config.followFile();
        QTRY_COMPARE(told.count(), 1);
        QVERIFY2(told.at(0).at(0).toString().endsWith(end), qPrintable(told.at(0).at(0).toString()));
        QTest::qWait(kLongerThanTheWait);
        QCOMPARE(told.count(), 1);
        QCOMPARE(bytes(), text);
    }

    // The values from the start count, also when the first edit comes in a hold.
    void theFirstEditInAHoldKeepsTheValues()
    {
        QVERIFY(write(R"({"high": 30})"));
        ConfigFile config(m_path, kRules);
        QSignalSpy told(&config, &ConfigFile::fileMistake);
        config.setFileHeld(true);
        config.followFile();
        QVERIFY(write(R"({"high": 0})"));
        config.setFileHeld(false);
        QTRY_COMPARE(told.count(), 1);
        QVERIFY(told.at(0).at(0).toString().endsWith(QLatin1String(" Keeping the current value.")));
        QCOMPARE(config.value(kHigh), QJsonValue(30));
    }

    // A save does not hide the mistake from the start.
    void aSaveInTheFirstHoldKeepsTheMessage()
    {
        QVERIFY(write(R"({"high": 0})"));
        ConfigFile config(m_path, kRules);
        QSignalSpy told(&config, &ConfigFile::fileMistake);
        config.setFileHeld(true);
        config.followFile();
        QVERIFY(config.save(kOn, false));
        config.setFileHeld(false);
        QTRY_COMPARE(told.count(), 1);
        QVERIFY(told.at(0).at(0).toString().endsWith(QLatin1String(" Using the default.")));
    }

    // The same wrong text again, after a text that could not be read, is another save of the user.
    void aSaveKeepsTheMessageOfARestoredFile()
    {
        const QByteArray wrong = R"({"high": 0})";
        QVERIFY(write(wrong));
        ConfigFile config(m_path, kRules);
        QSignalSpy told(&config, &ConfigFile::fileMistake);
        config.followFile();
        QTRY_COMPARE(told.count(), 1);
        QVERIFY(write("{"));
        QTRY_COMPARE(told.count(), 2);
        QVERIFY(write(wrong));
        QVERIFY(config.save(kOn, false));
        QCOMPARE(told.count(), 3);
        QTest::qWait(kLongerThanTheWait);
        QCOMPARE(told.count(), 3);
    }

    void noPathKeepsTheSettingsInMemory()
    {
        ConfigFile config(QString(), kRules);
        config.followFile();
        QVERIFY(config.save(kHigh, 30));
        QVERIFY(config.save(kTime, 7));
        QCOMPARE(config.value(kTime), QJsonValue(7));
        QCOMPARE(config.value(kHigh), QJsonValue(30));
    }

private:
    static const ConfigRule& ruleOf(const QString& path)
    {
        return *std::ranges::find_if(kRules, [&path](const ConfigRule& rule) {
            return rule.path == path;
        });
    }
    static QStringList reasons(const QList<PhosphorFsLoader::SettingsFileMistake>& mistakes)
    {
        QStringList texts;
        for (const auto& mistake : mistakes) {
            texts.append(mistake.reason);
        }
        return texts;
    }
    /// As an editor does it: a new file takes the place of the old one.
    bool write(const QByteArray& text) const
    {
        QSaveFile file(m_path);
        return file.open(QIODevice::WriteOnly) && file.write(text) == text.size() && file.commit();
    }
    bool put(const QString& path, const QJsonValue& value) const
    {
        const QStringList parts = path.split(u'.');
        const QJsonObject inner{{parts.last(), value}};
        const QJsonObject root = parts.size() == 1 ? inner : QJsonObject{{parts.first(), inner}};
        return write(QJsonDocument(root).toJson());
    }
    QByteArray bytes() const
    {
        QFile file(m_path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("no file");
    }
    QJsonObject read() const
    {
        return QJsonDocument::fromJson(bytes()).object();
    }

    std::unique_ptr<QTemporaryDir> m_dir;
    QString m_path;
};

QTEST_GUILESS_MAIN(TestConfigFile)
#include "test_config_file.moc"
