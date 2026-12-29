// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "FakeQuickSettings.h"
#include "QuickSettingsController.h"

#include <PhosphorServiceNightLight/NightLight.h>

#include <QDBusMetaType>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>

#include <expected>
#include <memory>
#include <optional>
#include <utility>

using namespace QuickSettingsTestSupport;
using PhosphorServiceNightLight::NightLight;

class TestQuickSettingsController : public QObject
{
    Q_OBJECT
    QProcess m_daemon;
    QString m_address;
    std::unique_ptr<QDBusConnection> m_service;
    std::unique_ptr<QDBusConnection> m_client;
    std::unique_ptr<QTemporaryDir> m_directory;
    std::unique_ptr<QuickSettingsFixture> m_fixture;
    // The night light's backend and clock in the controller controller() last
    // built. The clock is read through m_now, which a test moves on.
    FakeGamma* m_gamma = nullptr;
    QDateTime m_now;

    QString configPath() const
    {
        return m_directory->filePath(QStringLiteral("lambent/nightlight.json"));
    }
    std::unique_ptr<PhosphorShellApp::QuickSettingsController> controller(const QString& path = {})
    {
        auto gamma = std::make_unique<FakeGamma>();
        m_gamma = gamma.get();
        auto light = std::make_unique<NightLight>(std::move(gamma), [this] {
            return m_now;
        });
        // Changes apply at once, so a test reads the state it asked for.
        light->setFadeDuration(0);
        return std::make_unique<PhosphorShellApp::QuickSettingsController>(*m_client, std::move(light),
                                                                           path.isEmpty() ? configPath() : path);
    }

    void writeFile(const QByteArray& text)
    {
        QVERIFY(QDir().mkpath(QFileInfo(configPath()).absolutePath()));
        QFile file(configPath());
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(text) == text.size());
    }

private Q_SLOTS:
    void initTestCase()
    {
        qDBusRegisterMetaType<QList<QVariantMap>>();
        // A private bus from the test bus config, not --session: that reads the
        // system's session.conf, which a build sandbox (Nix) does not have.
        m_daemon.start(QStringLiteral(LAMBENT_DBUS_DAEMON),
                       {QStringLiteral("--config-file=" LAMBENT_TEST_BUS_CONFIG), QStringLiteral("--nofork"),
                        QStringLiteral("--print-address=1")});
        QVERIFY(m_daemon.waitForReadyRead());
        m_address = QString::fromUtf8(m_daemon.readLine()).trimmed();
    }

    void init()
    {
        m_service = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("quick-settings-service")));
        m_client = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("quick-settings-client")));
        QVERIFY(m_service->isConnected());
        QVERIFY(m_client->isConnected());
        m_directory = std::make_unique<QTemporaryDir>();
        QVERIFY(m_directory->isValid());
        m_fixture = std::make_unique<QuickSettingsFixture>(*m_service);
        QVERIFY(m_service->registerVirtualObject(QStringLiteral("/"), m_fixture.get(), QDBusConnection::SubPath));
        QVERIFY(m_service->registerService(powerService));
        // Noon, so the custom 18:00 to 06:00 hours are in their day.
        m_now = QDateTime(QDate(2026, 5, 4), QTime(12, 0), QTimeZone::UTC);
    }

    void cleanup()
    {
        m_service->unregisterService(powerService);
        m_service->unregisterObject(QStringLiteral("/"), QDBusConnection::UnregisterTree);
        m_fixture.reset();
        m_client.reset();
        m_service.reset();
        QDBusConnection::disconnectFromBus(QStringLiteral("quick-settings-client"));
        QDBusConnection::disconnectFromBus(QStringLiteral("quick-settings-service"));
        m_directory.reset();
        m_gamma = nullptr;
    }

    void cleanupTestCase()
    {
        m_daemon.terminate();
        QVERIFY(m_daemon.waitForFinished());
    }

    void startsFromDefaultsAndOnlyWritesOnRequest()
    {
        auto owner = controller();
        auto& settings = *owner;
        // The span of the shared table itself, not a copy of it.
        QCOMPARE(settings.nightLightConfig().rules().data(), PhosphorShellApp::NightLightSettings::Rules.data());
        QCOMPARE(settings.nightLightConfig().rules().size(), PhosphorShellApp::NightLightSettings::Rules.size());
        QVERIFY(settings.nightLightAvailable());
        QVERIFY(settings.nightLightScheduleAvailable());
        QVERIFY(!settings.nightLightEnabled());
        QVERIFY(!settings.nightLightRunning());
        QCOMPARE(settings.nightLightSchedule(), QStringLiteral("custom"));
        QCOMPARE(settings.nightLightEvening(), QStringLiteral("18:00"));
        QCOMPARE(settings.nightLightMorning(), QStringLiteral("06:00"));
        QCOMPARE(settings.nightLightTemperature(), NightLight::DefaultNightTemperature);
        QVERIFY(!QFileInfo::exists(configPath()));
        QTRY_VERIFY(settings.powerAvailable());
        QVERIFY(!QFileInfo::exists(configPath()));
        QVERIFY(m_fixture->profileWrites.isEmpty());
    }

    void enablingRunsAndPersists()
    {
        {
            auto owner = controller();
            auto& settings = *owner;
            settings.setNightLightSchedule(QStringLiteral("manual"));
            QVERIFY(!settings.nightLightRunning());
            settings.toggleNightLight();
            QVERIFY(settings.nightLightEnabled());
            QVERIFY(settings.nightLightRunning());
            QVERIFY(m_gamma->active);
            QVERIFY(settings.nightLightError().isEmpty());
            const auto saved = savedSettings(configPath());
            QCOMPARE(saved.value(QLatin1String("enabled")).toBool(), true);
            QCOMPARE(saved.value(QLatin1String("schedule")).toString(), QStringLiteral("manual"));
        }
        auto owner = controller();
        QVERIFY(owner->nightLightEnabled());
        QCOMPARE(owner->nightLightSchedule(), QStringLiteral("manual"));
        QVERIFY(owner->nightLightRunning());
    }

    void savesTemperatureHoursAndLocationForTheNextStart()
    {
        {
            auto owner = controller();
            auto& settings = *owner;
            settings.setNightLightTemperature(3200);
            settings.setNightLightTimes(QStringLiteral("07:30"), QStringLiteral("21:15"));
            settings.setNightLightLocation(52.5, 13.4);
            settings.setNightLightSchedule(QStringLiteral("automatic"));
            QVERIFY(settings.nightLightError().isEmpty());
        }
        const auto saved = savedSettings(configPath());
        QCOMPARE(saved.value(QLatin1String("temperature")).toInt(), 3200);
        QCOMPARE(saved.value(QLatin1String("morning")).toString(), QStringLiteral("07:30"));
        QCOMPARE(saved.value(QLatin1String("evening")).toString(), QStringLiteral("21:15"));
        QCOMPARE(saved.value(QLatin1String("schedule")).toString(), QStringLiteral("automatic"));
        QCOMPARE(saved.value(QLatin1String("latitude")).toDouble(), 52.5);
        QCOMPARE(saved.value(QLatin1String("longitude")).toDouble(), 13.4);
        auto owner = controller();
        QCOMPARE(owner->nightLightTemperature(), 3200);
        QCOMPARE(owner->nightLightMorning(), QStringLiteral("07:30"));
        QCOMPARE(owner->nightLightEvening(), QStringLiteral("21:15"));
        QCOMPARE(owner->nightLightSchedule(), QStringLiteral("automatic"));
        QVERIFY(!owner->nightLightNeedsLocation());
    }

    void customHoursSwitchToTheCustomSchedule()
    {
        auto owner = controller();
        auto& settings = *owner;
        settings.setNightLightSchedule(QStringLiteral("manual"));
        settings.setNightLightTimes(QStringLiteral("05:00"), QStringLiteral("22:00"));
        QCOMPARE(settings.nightLightSchedule(), QStringLiteral("custom"));
        settings.toggleNightLight();
        QVERIFY(!settings.nightLightRunning());
        m_now = QDateTime(QDate(2026, 5, 4), QTime(23, 0), QTimeZone::UTC);
        settings.refreshNightLight();
        QVERIFY(settings.nightLightRunning());
    }

    void automaticScheduleSaysWhenItNeedsALocation()
    {
        auto owner = controller();
        auto& settings = *owner;
        QSignalSpy changed(&settings, &PhosphorShellApp::QuickSettingsController::changed);
        QVERIFY(!settings.nightLightNeedsLocation());
        settings.setNightLightSchedule(QStringLiteral("automatic"));
        QVERIFY(settings.nightLightNeedsLocation());
        QVERIFY(!changed.isEmpty());
        settings.toggleNightLight();
        m_now = QDateTime(QDate(2026, 5, 4), QTime(23, 0), QTimeZone::UTC);
        settings.refreshNightLight();
        // Without a location the sunset schedule is permanent day.
        QVERIFY(!settings.nightLightRunning());
        settings.setNightLightLocation(52.5, 13.4);
        QVERIFY(!settings.nightLightNeedsLocation());
        QVERIFY(settings.nightLightRunning());
    }

    void invalidRequestsNeverTouchTheSettings()
    {
        auto owner = controller();
        auto& settings = *owner;
        settings.setNightLightTemperature(900);
        QVERIFY(!settings.nightLightError().isEmpty());
        settings.setNightLightSchedule(QStringLiteral("sometimes"));
        QVERIFY(!settings.nightLightError().isEmpty());
        settings.setNightLightTimes(QStringLiteral("08:00"), QStringLiteral("08:00"));
        QVERIFY(!settings.nightLightError().isEmpty());
        settings.setNightLightTimes(QStringLiteral("25:00"), QStringLiteral("08:00"));
        QVERIFY(!settings.nightLightError().isEmpty());
        settings.setNightLightLocation(91, 0);
        QVERIFY(!settings.nightLightError().isEmpty());
        QVERIFY(!QFileInfo::exists(configPath()));
        QCOMPARE(settings.nightLightTemperature(), NightLight::DefaultNightTemperature);
        QCOMPARE(settings.nightLightSchedule(), QStringLiteral("custom"));
        settings.setNightLightTemperature(4000);
        QVERIFY(settings.nightLightError().isEmpty());
    }

    void unsavableSettingsReportAnError()
    {
        // The settings file's directory is a regular file, so nothing can be saved.
        QFile blocker(m_directory->filePath(QStringLiteral("blocked")));
        QVERIFY(blocker.open(QIODevice::WriteOnly));
        blocker.close();
        auto owner = controller(m_directory->filePath(QStringLiteral("blocked/nightlight.json")));
        auto& settings = *owner;
        settings.toggleNightLight();
        settings.setNightLightTemperature(3000);
        settings.setNightLightLocation(52.5, 13.4);
        settings.setNightLightTimes(QStringLiteral("05:00"), QStringLiteral("22:00"));
        QVERIFY(settings.nightLightError().startsWith(QLatin1String("Could not save Night light settings. ")));
        // Nothing changes that the next start would not have.
        QVERIFY(!settings.nightLightEnabled());
        QVERIFY(!m_gamma->active);
        QCOMPARE(settings.nightLightTemperature(), NightLight::DefaultNightTemperature);
        QVERIFY(!settings.nightLightHasLocation());
        QCOMPARE(settings.nightLightMorning(), QStringLiteral("06:00"));
        // The error goes when a change is saved.
        QVERIFY(blocker.remove());
        settings.toggleNightLight();
        QVERIFY(settings.nightLightEnabled());
        QVERIFY(settings.nightLightError().isEmpty());
    }

    void aFileWithAMistakeStays()
    {
        const QByteArray text = "{\"latitude\": 52.5, \"longitude\": 13.4,}";
        writeFile(text);
        auto owner = controller();
        owner->toggleNightLight();
        QVERIFY(!owner->nightLightEnabled());
        QVERIFY(owner->nightLightError().contains(QLatin1String("nightlight.json")));
        QFile file(configPath());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), text);
    }

    void anEmptyFileStays()
    {
        writeFile("{\"temperature\": 3100}");
        auto owner = controller();
        for (const QByteArray& blank : {QByteArray(), QByteArrayLiteral(" \n")}) {
            writeFile(blank);
            owner->toggleNightLight();
            QVERIFY(!owner->nightLightEnabled());
            QCOMPARE(owner->nightLightTemperature(), 3100);
            QCOMPARE(owner->nightLightError(),
                     QStringLiteral("Could not save Night light settings. nightlight.json: the file is empty"));
            QFile file(configPath());
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), blank);
        }
        // The user corrects the file.
        writeFile("{\"temperature\": 3200}");
        owner->toggleNightLight();
        QVERIFY(owner->nightLightEnabled());
        QCOMPARE(owner->nightLightError(), QString());
        QFile file(configPath());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(file.readAll().contains("3200"));
    }

    void aChangeKeepsTheRestOfTheFile()
    {
        auto owner = controller();
        // The user edits the file while the shell runs.
        writeFile("{\"temperature\": 3100, \"mine\": [1]}");
        owner->toggleNightLight();
        QVERIFY(owner->nightLightEnabled());
        const auto saved = savedSettings(configPath());
        QCOMPARE(saved.value(QLatin1String("temperature")).toInt(), 3100);
        QCOMPARE(saved.value(QLatin1String("mine")).toArray().size(), 1);
        QCOMPARE(saved.value(QLatin1String("enabled")).toBool(), true);
        // A location that the user deleted does not come back.
        owner->setNightLightLocation(52.5, 13.4);
        writeFile("{\"enabled\": true}");
        owner->toggleNightLight();
        QCOMPARE(savedSettings(configPath()), (QJsonObject{{QLatin1String("enabled"), false}}));
        writeFile("{}");
        owner->toggleNightLight();
        QCOMPARE(savedSettings(configPath()), (QJsonObject{{QLatin1String("enabled"), true}}));
        QVERIFY(QFile::remove(configPath()));
        owner->toggleNightLight();
        QCOMPARE(savedSettings(configPath()), (QJsonObject{{QLatin1String("enabled"), false}}));
    }

    void eachRefusedChangeTellsThePanel()
    {
        auto owner = controller();
        auto& settings = *owner;
        settings.setNightLightSchedule(QStringLiteral("manual"));
        settings.toggleNightLight();
        writeFile("{");
        QSignalSpy changed(&settings, &PhosphorShellApp::QuickSettingsController::changed);
        settings.setNightLightTemperature(3000);
        QVERIFY(!settings.nightLightError().isEmpty());
        changed.clear();
        settings.setNightLightTemperature(3000);
        QVERIFY(!changed.isEmpty());
        QVERIFY(!settings.nightLightError().isEmpty());
        QCOMPARE(settings.nightLightTemperature(), NightLight::DefaultNightTemperature);
        // A pause writes nothing, so it works, and the old error goes.
        settings.toggleNightLightPause();
        QVERIFY(settings.nightLightPaused());
        QVERIFY(settings.nightLightError().isEmpty());
    }

    // The file can have another value than the program, which did not take an edit yet.
    void aChangeGoesIntoAFileWithAnotherValue()
    {
        writeFile("{");
        auto owner = controller();
        writeFile("{\"enabled\": true, \"schedule\": \"manual\", \"temperature\": \"warm\"}");
        QVERIFY(!owner->nightLightEnabled());
        owner->setNightLightEnabled(false);
        owner->setNightLightTimes(QStringLiteral("07:00"), QStringLiteral("21:00"));
        owner->setNightLightTemperature(NightLight::DefaultNightTemperature);
        QVERIFY(owner->nightLightError().isEmpty());
        const auto saved = savedSettings(configPath());
        QCOMPARE(saved.value(QLatin1String("enabled")), QJsonValue(false));
        QCOMPARE(saved.value(QLatin1String("schedule")).toString(), QStringLiteral("custom"));
        QCOMPARE(saved.value(QLatin1String("temperature")).toInt(), NightLight::DefaultNightTemperature);
    }

    // The schedule "automatic" needs the location at the next start too.
    void aLocationThatIsGoneFromTheFileDoesNotCount()
    {
        writeFile("{\"latitude\": 52.5, \"longitude\": 13.4}");
        auto owner = controller();
        QVERIFY(owner->nightLightHasLocation());
        writeFile("{\"latitude\": 52.5}");
        owner->nightLightConfig().load();
        QVERIFY(!owner->nightLightHasLocation());
        owner->setNightLightLocation(52.5, 13.4);
        QVERIFY(owner->nightLightHasLocation());
    }

    void aWrongValueKeepsItsDefault()
    {
        writeFile("{\"temperature\": \"warm\", \"latitude\": \"north\", \"longitude\": 13.4, \"enabled\": true}");
        auto owner = controller();
        QCOMPARE(owner->nightLightTemperature(), NightLight::DefaultNightTemperature);
        QVERIFY(!owner->nightLightHasLocation());
        QVERIFY(owner->nightLightEnabled());
    }

    void anEditOfTheFileCounts()
    {
        writeFile("{\"schedule\": \"manual\"}");
        auto owner = controller();
        auto& settings = *owner;
        QSignalSpy messages(&settings.nightLightConfig(), &PhosphorShellApp::ConfigFile::fileMistake);
        settings.nightLightConfig().followFile();
        writeFile("{\"schedule\": \"manual\", \"enabled\": true, \"temperature\": 3100, \"evening\": \"20:00\"}");
        QTRY_VERIFY(settings.nightLightRunning());
        QCOMPARE(settings.nightLightTemperature(), 3100);
        QCOMPARE(settings.nightLightEvening(), QStringLiteral("20:00"));
        QCOMPARE(m_gamma->active, true);
        QCOMPARE(messages.size(), 0);
        // The wrong value stays as it was, and the other changes count.
        writeFile("{\"schedule\": \"manual\", \"enabled\": true, \"temperature\": 9000, \"evening\": \"21:00\"}");
        QTRY_COMPARE(messages.size(), 1);
        QCOMPARE(messages.at(0).at(0).toString(),
                 QStringLiteral("nightlight.json: temperature must be a whole number from 1000 to 6500. Keeping the "
                                "current value."));
        QCOMPARE(settings.nightLightTemperature(), 3100);
        QCOMPARE(settings.nightLightEvening(), QStringLiteral("21:00"));
        writeFile("{\"enabled\": tru}");
        QTRY_COMPARE(messages.size(), 2);
        QVERIFY(messages.at(1).at(0).toString().endsWith(QLatin1String("Keeping the current settings.")));
        QVERIFY(settings.nightLightRunning());
        // Without the file, the defaults count, and there is no message.
        QVERIFY(QFile::remove(configPath()));
        QTRY_VERIFY(!settings.nightLightEnabled());
        QCOMPARE(settings.nightLightTemperature(), NightLight::DefaultNightTemperature);
        QCOMPARE(messages.size(), 2);
    }

    void aSaveFromThePanelGivesNoMessage()
    {
        auto owner = controller();
        auto& settings = *owner;
        QSignalSpy messages(&settings.nightLightConfig(), &PhosphorShellApp::ConfigFile::fileMistake);
        settings.nightLightConfig().followFile();
        // The first one also makes the file and its folder.
        settings.setNightLightSchedule(QStringLiteral("manual"));
        settings.toggleNightLight();
        for (int kelvin = 3000; kelvin < 4000; kelvin += 100)
            settings.setNightLightTemperature(kelvin);
        settings.setNightLightTimes(QStringLiteral("07:00"), QStringLiteral("21:00"));
        settings.setNightLightLocation(52.5, 13.4);
        // Longer than the wait of a message.
        QTest::qWait(2000);
        QCOMPARE(messages.size(), 0);
        QCOMPARE(settings.nightLightError(), QString());
        QVERIFY(settings.nightLightEnabled());
        QCOMPARE(settings.nightLightTemperature(), 3900);
        QCOMPARE(settings.nightLightEvening(), QStringLiteral("21:00"));
        QVERIFY(settings.nightLightHasLocation());
    }

    void anEditKeepsThePause()
    {
        m_now = QDateTime(QDate(2026, 5, 4), QTime(23, 0), QTimeZone::UTC);
        writeFile("{\"schedule\": \"manual\", \"enabled\": true}");
        auto owner = controller();
        auto& settings = *owner;
        QSignalSpy messages(&settings.nightLightConfig(), &PhosphorShellApp::ConfigFile::fileMistake);
        settings.nightLightConfig().followFile();
        settings.toggleNightLightPause();
        QVERIFY(settings.nightLightPaused());
        writeFile("{\"schedule\": \"manual\", \"enabled\": true, \"temperature\": 3100}");
        QTRY_COMPARE(settings.nightLightTemperature(), 3100);
        QVERIFY(settings.nightLightPaused());
        writeFile("{\"enabled\": tru}");
        QTRY_COMPARE(messages.size(), 1);
        QVERIFY(settings.nightLightPaused());
        // With a schedule, the pause ends at the next change of it.
        writeFile("{\"schedule\": \"custom\", \"enabled\": true}");
        QTRY_COMPARE(settings.nightLightSchedule(), QStringLiteral("custom"));
        QVERIFY(settings.nightLightPaused());
        QVERIFY(!settings.nightLightRunning());
        m_now = QDateTime(QDate(2026, 5, 5), QTime(19, 0), QTimeZone::UTC);
        settings.refreshNightLight();
        QVERIFY(!settings.nightLightPaused());
        QVERIFY(settings.nightLightRunning());
        // Off ends it at once.
        settings.toggleNightLightPause();
        QVERIFY(settings.nightLightPaused());
        writeFile("{\"schedule\": \"custom\", \"enabled\": false}");
        QTRY_VERIFY(!settings.nightLightEnabled());
        QVERIFY(!settings.nightLightPaused());
    }

    void aCorrectionOfTheFileEndsTheError()
    {
        const QByteArray good = "{\"temperature\": 3100}";
        writeFile(good);
        auto owner = controller();
        auto& settings = *owner;
        QSignalSpy messages(&settings.nightLightConfig(), &PhosphorShellApp::ConfigFile::fileMistake);
        settings.nightLightConfig().followFile();
        writeFile("{");
        QTRY_COMPARE(messages.size(), 1);
        settings.setNightLightTemperature(3000);
        QVERIFY(!settings.nightLightError().isEmpty());
        // No value changes, and the error still goes.
        writeFile(good);
        QTRY_COMPARE(settings.nightLightError(), QString());
        QCOMPARE(settings.nightLightTemperature(), 3100);
        // So does the removal of the faulty file.
        writeFile("{");
        QTRY_COMPARE(messages.size(), 2);
        settings.setNightLightTemperature(3000);
        QVERIFY(!settings.nightLightError().isEmpty());
        QVERIFY(QFile::remove(configPath()));
        QTRY_COMPARE(settings.nightLightError(), QString());
    }

    void aWrongValueAtTheStartGivesOneMessage()
    {
        writeFile("{\"temperature\": 9000}");
        auto owner = controller();
        QSignalSpy messages(&owner->nightLightConfig(), &PhosphorShellApp::ConfigFile::fileMistake);
        owner->nightLightConfig().followFile();
        QTRY_COMPARE(messages.size(), 1);
        QVERIFY(messages.at(0).at(0).toString().endsWith(QLatin1String("Using the default.")));
    }

    void pauseHoldsOneInhibitionUntilResumed()
    {
        auto owner = controller();
        auto& settings = *owner;
        settings.setNightLightSchedule(QStringLiteral("manual"));
        settings.toggleNightLightPause();
        QVERIFY2(!settings.nightLightPaused(), "nothing to pause while the night light is off");
        settings.toggleNightLight();
        settings.toggleNightLightPause();
        QVERIFY(settings.nightLightPaused());
        QVERIFY(settings.nightLightInhibited());
        QVERIFY(!settings.nightLightRunning());
        settings.toggleNightLightPause();
        QVERIFY(!settings.nightLightPaused());
        QVERIFY(!settings.nightLightInhibited());
        QVERIFY(settings.nightLightRunning());
    }

    void aManualPauseGetsTheEndOfTheSchedule()
    {
        auto owner = controller();
        auto& settings = *owner;
        m_now = QDateTime(QDate(2026, 5, 4), QTime(23, 0), QTimeZone::UTC);
        settings.setNightLightSchedule(QStringLiteral("manual"));
        settings.toggleNightLight();
        settings.toggleNightLightPause();
        settings.setNightLightSchedule(QStringLiteral("custom"));
        QVERIFY(settings.nightLightPaused());
        QVERIFY(!settings.nightLightRunning());
        m_now = QDateTime(QDate(2026, 5, 5), QTime(19, 0), QTimeZone::UTC);
        settings.refreshNightLight();
        QVERIFY(!settings.nightLightPaused());
        QVERIFY(settings.nightLightRunning());
    }

    void scheduledPauseEndsAtTheNextTransition()
    {
        auto owner = controller();
        auto& settings = *owner;
        m_now = QDateTime(QDate(2026, 5, 4), QTime(23, 0), QTimeZone::UTC);
        settings.refreshNightLight();
        settings.toggleNightLight();
        QVERIFY(settings.nightLightRunning());
        settings.toggleNightLightPause();
        QVERIFY(settings.nightLightPaused());
        // Past the morning transition and into the next evening's.
        m_now = QDateTime(QDate(2026, 5, 5), QTime(19, 0), QTimeZone::UTC);
        settings.refreshNightLight();
        QVERIFY(!settings.nightLightPaused());
        QVERIFY(!settings.nightLightInhibited());
        QVERIFY(settings.nightLightRunning());
    }

    void disablingAPausedNightLightReleasesItsInhibition()
    {
        auto owner = controller();
        auto& settings = *owner;
        settings.setNightLightSchedule(QStringLiteral("manual"));
        settings.toggleNightLight();
        settings.toggleNightLightPause();
        QVERIFY(settings.nightLightPaused());
        settings.setNightLightEnabled(false);
        QVERIFY(!settings.nightLightPaused());
        QVERIFY(!settings.nightLightInhibited());
        settings.setNightLightEnabled(true);
        QVERIFY(settings.nightLightRunning());
    }

    void followsTheBackendsAvailability()
    {
        auto owner = controller();
        auto& settings = *owner;
        QSignalSpy changed(&settings, &PhosphorShellApp::QuickSettingsController::changed);
        m_gamma->setAvailable(false);
        QVERIFY(!settings.nightLightAvailable());
        QVERIFY(!changed.isEmpty());
        settings.toggleNightLight();
        settings.toggleNightLightPause();
        QVERIFY(!settings.nightLightPaused());
        m_gamma->setAvailable(true);
        QVERIFY(settings.nightLightAvailable());
        settings.refreshNightLight();
        QVERIFY(m_gamma->retries > 0);
    }

    void powerProfilesFollowServiceCapabilities()
    {
        m_fixture->profiles = {QStringLiteral("balanced"), QStringLiteral("future-profile"),
                               QStringLiteral("power-saver"), QStringLiteral("balanced")};
        auto owner = controller();
        auto& settings = *owner;
        QTRY_VERIFY(settings.powerAvailable());
        QCOMPARE(settings.powerProfiles(), QStringList({QStringLiteral("balanced"), QStringLiteral("power-saver")}));
        QCOMPARE(settings.powerProfile(), QStringLiteral("balanced"));
        settings.setPowerProfile(QStringLiteral("performance"));
        QVERIFY(!settings.powerError().isEmpty());
        QVERIFY(!settings.powerPending());
        QVERIFY(m_fixture->profileWrites.isEmpty());
        settings.setPowerProfile(QStringLiteral("power-saver"));
        QTRY_COMPARE(settings.powerProfile(), QStringLiteral("power-saver"));
        QVERIFY(settings.powerError().isEmpty());
        QCOMPARE(m_fixture->profileWrites, QStringList{QStringLiteral("power-saver")});
    }

    void degradedPerformanceRemainsSelectable()
    {
        m_fixture->degradation = QStringLiteral("high-operating-temperature");
        auto owner = controller();
        auto& settings = *owner;
        QTRY_VERIFY(settings.powerAvailable());
        QCOMPARE(settings.performanceDegraded(), m_fixture->degradation);
        settings.setPowerProfile(QStringLiteral("performance"));
        QTRY_COMPARE(settings.powerProfile(), QStringLiteral("performance"));
        QVERIFY(settings.powerError().isEmpty());
        QCOMPARE(m_fixture->profileWrites, QStringList{QStringLiteral("performance")});
    }

    void powerWriteFailureKeepsConfirmedProfileAndAllowsRetry()
    {
        auto owner = controller();
        auto& settings = *owner;
        QTRY_VERIFY(settings.powerAvailable());
        m_fixture->refusePowerWrite = true;
        settings.setPowerProfile(QStringLiteral("power-saver"));
        QTRY_VERIFY(!settings.powerPending());
        QVERIFY(!settings.powerError().isEmpty());
        QCOMPARE(settings.powerProfile(), QStringLiteral("balanced"));
        // The choice of the active profile needs no change, so the error is over.
        settings.setPowerProfile(QStringLiteral("balanced"));
        QVERIFY(settings.powerError().isEmpty());
        m_fixture->refusePowerWrite = false;
        settings.setPowerProfile(QStringLiteral("power-saver"));
        QTRY_COMPARE(settings.powerProfile(), QStringLiteral("power-saver"));
        QVERIFY(settings.powerError().isEmpty());
    }

    void aPowerRequestTellsItsEnd()
    {
        using PhosphorShellApp::PowerProfileError;
        using Result = std::optional<std::expected<void, PowerProfileError>>;
        int answers = 0;
        auto owner = controller();
        auto& settings = *owner;
        const auto ask = [&settings, &answers](Result& result, const QString& profile) {
            settings.requestPowerProfile(profile, [&result, &answers](std::expected<void, PowerProfileError> done) {
                ++answers;
                result = done;
            });
        };
        Result early;
        ask(early, QStringLiteral("performance"));
        QVERIFY(early && early->error() == PowerProfileError::Unavailable);
        QTRY_VERIFY(settings.powerAvailable());
        Result unknown;
        ask(unknown, QStringLiteral("turbo"));
        QVERIFY(unknown && unknown->error() == PowerProfileError::NoProfile);
        // The caller has the error. The panel shows only the errors of its own changes.
        QVERIFY(settings.powerError().isEmpty());
        m_fixture->delayPowerWrites = true;
        Result first;
        Result second;
        ask(first, QStringLiteral("performance"));
        ask(second, QStringLiteral("power-saver"));
        QVERIFY(!first);
        QVERIFY(second && second->error() == PowerProfileError::Busy);
        QTRY_COMPARE(m_fixture->heldWrites.size(), 1);
        // The next read does not decide about the answer.
        m_fixture->delayPowerReads = true;
        m_fixture->finishPowerWrite(m_fixture->heldWrites.constFirst(), false);
        QTRY_VERIFY(first.has_value());
        QVERIFY(first->has_value());
        QCOMPARE(settings.powerProfile(), QStringLiteral("performance"));
        Result refused;
        ask(refused, QStringLiteral("balanced"));
        QTRY_COMPARE(m_fixture->heldWrites.size(), 2);
        m_fixture->finishPowerWrite(m_fixture->heldWrites.at(1), true);
        QTRY_VERIFY(refused.has_value());
        QVERIFY(refused->error() == PowerProfileError::Refused);
        QVERIFY(settings.powerError().isEmpty());
        Result gone;
        ask(gone, QStringLiteral("balanced"));
        QTRY_COMPARE(m_fixture->heldWrites.size(), 3);
        QVERIFY(m_service->unregisterService(powerService));
        QTRY_VERIFY(!settings.powerAvailable());
        m_fixture->finishPowerWrite(m_fixture->heldWrites.at(2), false);
        QTRY_VERIFY(gone.has_value());
        QVERIFY(gone->error() == PowerProfileError::Unavailable);
        QCOMPARE(answers, 6);
    }

    void duplicatePowerRequestsWaitForConfirmation()
    {
        auto owner = controller();
        auto& settings = *owner;
        QTRY_VERIFY(settings.powerAvailable());
        m_fixture->delayPowerWrites = true;
        settings.setPowerProfile(QStringLiteral("performance"));
        settings.setPowerProfile(QStringLiteral("performance"));
        settings.setPowerProfile(QStringLiteral("power-saver"));
        QTRY_COMPARE(m_fixture->heldWrites.size(), 1);
        QVERIFY(settings.powerPending());
        QCOMPARE(settings.powerProfile(), QStringLiteral("balanced"));
        m_fixture->finishPowerWrite(m_fixture->heldWrites.constFirst(), false);
        QTRY_COMPARE(settings.powerProfile(), QStringLiteral("performance"));
        QVERIFY(!settings.powerPending());
        QCOMPARE(m_fixture->profileWrites.size(), 1);
        settings.setPowerProfile(QStringLiteral("performance"));
        QCOMPARE(m_fixture->profileWrites.size(), 1);
    }

    void stalePowerReadCannotReplaceNewerState()
    {
        auto owner = controller();
        auto& settings = *owner;
        QTRY_VERIFY(settings.powerAvailable());
        m_fixture->delayPowerReads = true;
        settings.refreshPower();
        QTRY_COMPARE(m_fixture->heldReads.size(), 1);
        m_fixture->delayPowerReads = false;
        m_fixture->activeProfile = QStringLiteral("power-saver");
        settings.refreshPower();
        QTRY_COMPARE(settings.powerProfile(), QStringLiteral("power-saver"));
        m_service->send(
            m_fixture->heldReads.constFirst().createReply(QVariantList{m_fixture->heldReadValues.constFirst()}));
        QTest::qWait(30);
        QCOMPARE(settings.powerProfile(), QStringLiteral("power-saver"));
    }

    void powerRestartInvalidatesOldWriteWithoutClearingNewPendingRequest()
    {
        auto owner = controller();
        auto& settings = *owner;
        QTRY_VERIFY(settings.powerAvailable());
        m_fixture->delayPowerWrites = true;
        settings.setPowerProfile(QStringLiteral("power-saver"));
        QTRY_COMPARE(m_fixture->heldWrites.size(), 1);
        QVERIFY(m_service->unregisterService(powerService));
        QTRY_VERIFY(!settings.powerAvailable());
        QVERIFY(!settings.powerPending());
        QVERIFY(m_service->registerService(powerService));
        QTRY_VERIFY(settings.powerAvailable());
        settings.setPowerProfile(QStringLiteral("performance"));
        QTRY_COMPARE(m_fixture->heldWrites.size(), 2);
        m_fixture->finishPowerWrite(m_fixture->heldWrites.at(0), true);
        QTest::qWait(30);
        QVERIFY(settings.powerPending());
        QVERIFY(settings.powerError().isEmpty());
        m_fixture->finishPowerWrite(m_fixture->heldWrites.at(1), false);
        QTRY_COMPARE(settings.powerProfile(), QStringLiteral("performance"));
        QVERIFY(!settings.powerPending());
    }
};
QTEST_GUILESS_MAIN(TestQuickSettingsController)
#include "test_quick_settings_controller.moc"
