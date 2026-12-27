// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The switches on the first page of Quick Settings, and the notification of a change that is refused. The radios are
// on a private bus, so no test changes a real one.
#include "AirplaneController.h"
#include "ColorModeController.h"
#include "FakeQuickSettings.h"
#include "FakeRadios.h"
#include "NotificationController.h"
#include "QuickSettingsController.h"
#include "StatusIconsController.h"
#include "TileSwitches.h"

#include <PhosphorServiceNightLight/NightLight.h>
#include <PhosphorServiceNotifications/NotificationServer.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QDBusConnectionInterface>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>
#include <utility>

using namespace PhosphorShellApp;
using PhosphorServiceNightLight::NightLight;
using PhosphorServiceNotifications::NotificationServer;
using PhosphorTheme::AppearanceStore;

class TestTileSwitches : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        m_daemon.start(QStringLiteral(LAMBENT_DBUS_DAEMON),
                       {QStringLiteral("--config-file=" LAMBENT_TEST_BUS_CONFIG), QStringLiteral("--nofork"),
                        QStringLiteral("--print-address=1")});
        QVERIFY(m_daemon.waitForReadyRead());
        m_address = QString::fromUtf8(m_daemon.readLine()).trimmed();
        // The icons of the bar read the system bus, which is the private bus here.
        QVERIFY(qputenv("DBUS_SYSTEM_BUS_ADDRESS", m_address.toUtf8()));
    }
    void init()
    {
        m_folder = std::make_unique<QTemporaryDir>();
        m_service = std::make_unique<QDBusConnection>(QDBusConnection::connectToBus(m_address, serviceName));
        m_client = std::make_unique<QDBusConnection>(QDBusConnection::connectToBus(m_address, clientName));
        QVERIFY(m_service->isConnected() && m_client->isConnected());
        m_radios = std::make_unique<RadioTestSupport::RadioFixture>(*m_service);
        QVERIFY(m_service->registerVirtualObject(QStringLiteral("/"), m_radios.get(), QDBusConnection::SubPath));
        QVERIFY(m_service->registerService(RadioTestSupport::manager));
        QVERIFY(m_service->registerService(RadioTestSupport::bluez));

        auto light = std::make_unique<NightLight>(std::make_unique<QuickSettingsTestSupport::FakeGamma>(), [] {
            return QDateTime(QDate(2026, 12, 27), QTime(12, 0));
        });
        light->setFadeDuration(0);
        m_quickSettings =
            std::make_unique<QuickSettingsController>(*m_client, std::move(light), filePath("nightlight.json"));
        m_store = std::make_unique<AppearanceStore>(filePath("appearance.json"));
        m_colorMode = std::make_unique<ColorModeController>(m_store.get(), *m_client, QStringLiteral("test.NoPortal"));
        m_airplane = std::make_unique<AirplaneController>(*m_client);
        m_server = std::make_unique<NotificationServer>(*m_client, QStringLiteral("test.Notifications"));
        m_notifications = std::make_unique<NotificationController>(m_server.get());
        m_switches = std::make_unique<TileSwitches>(*m_quickSettings, *m_colorMode, *m_airplane, *m_notifications,
                                                    filePath("appearance.json"));
    }
    void cleanup()
    {
        m_switches.reset();
        m_notifications.reset();
        m_server.reset();
        m_airplane.reset();
        m_colorMode.reset();
        m_store.reset();
        m_quickSettings.reset();
        m_service->unregisterService(RadioTestSupport::manager);
        m_service->unregisterService(RadioTestSupport::bluez);
        m_service->unregisterObject(QStringLiteral("/"), QDBusConnection::UnregisterTree);
        m_radios.reset();
        m_client.reset();
        m_service.reset();
        QDBusConnection::disconnectFromBus(clientName);
        QDBusConnection::disconnectFromBus(serviceName);
    }
    void cleanupTestCase()
    {
        m_daemon.terminate();
        QVERIFY(m_daemon.waitForFinished());
    }

    void aSavedChangeSendsNoMessage()
    {
        m_switches->toggleNightLight();
        QVERIFY(m_quickSettings->nightLightEnabled());
        m_switches->toggleNightLight();
        QVERIFY(!m_quickSettings->nightLightEnabled());
        const bool wasDark = m_colorMode->effectiveDark();
        m_switches->toggleDarkMode();
        QCOMPARE(m_colorMode->effectiveDark(), !wasDark);
        QTRY_VERIFY(m_airplane->wifiAvailable());
        m_switches->toggleAirplaneMode();
        QTRY_VERIFY(!m_airplane->pending());
        QVERIFY(m_airplane->enabled());
        QCOMPARE(messages(), QStringList{});
    }

    void aRefusedNightLightTellsTheReason()
    {
        m_switches->toggleNightLight();
        QVERIFY(m_quickSettings->nightLightEnabled());
        write("nightlight.json", "{\"enabled\": true,}");
        // Each press replaces the message of the one before.
        for (int press = 0; press < 3; ++press) {
            m_switches->toggleNightLight();
            QCOMPARE(messages(),
                     QStringList{QStringLiteral("Could not turn off the night light: nightlight.json has a mistake.")});
        }
        QVERIFY(m_quickSettings->nightLightEnabled());
        QVERIFY(QFile::remove(filePath("nightlight.json")));
        m_switches->toggleNightLight();
        QVERIFY(!m_quickSettings->nightLightEnabled());
    }

    void theReasonIsTheStateOfTheNightLightFile()
    {
        // A file that is good JSON, but too large.
        write("nightlight.json", "{\"note\": \"" + QByteArray(70 * 1024, 'x') + "\"}");
        m_switches->toggleNightLight();
        const QString title = QStringLiteral("Could not turn on the night light: ");
        QCOMPARE(messages(), QStringList{title + QStringLiteral("nightlight.json has a mistake.")});
        QVERIFY(QFile::remove(filePath("nightlight.json")));
        QVERIFY(QDir(m_folder->path()).mkdir(QStringLiteral("nightlight.json")));
        m_switches->toggleNightLight();
        QCOMPARE(messages(), QStringList{title + QStringLiteral("nightlight.json cannot be read.")});
        QVERIFY(!m_quickSettings->nightLightEnabled());
    }

    void aRefusedDarkModeTellsTheReason_data()
    {
        QTest::addColumn<QByteArray>("text");
        QTest::newRow("no JSON") << QByteArray("{\"version\": 1,}");
        QTest::newRow("another version") << QByteArray("{\"version\": 2, \"settings\": {}}");
        QTest::newRow("settings that are no object") << QByteArray("{\"version\": 1, \"settings\": 3}");
    }
    void aRefusedDarkModeTellsTheReason()
    {
        QFETCH(const QByteArray, text);
        const bool wasDark = m_colorMode->effectiveDark();
        // The store reads a file that it did not write at its next start.
        write("appearance.json", text);
        m_switches.reset();
        m_colorMode.reset();
        m_store = std::make_unique<AppearanceStore>(filePath("appearance.json"));
        m_colorMode = std::make_unique<ColorModeController>(m_store.get(), *m_client, QStringLiteral("test.NoPortal"));
        m_switches = std::make_unique<TileSwitches>(*m_quickSettings, *m_colorMode, *m_airplane, *m_notifications,
                                                    filePath("appearance.json"));
        m_switches->toggleDarkMode();
        QCOMPARE(m_colorMode->effectiveDark(), wasDark);
        QCOMPARE(messages(),
                 QStringList{QStringLiteral("Could not turn %1 dark mode: appearance.json has a mistake.")
                                 .arg(wasDark ? QStringLiteral("off") : QStringLiteral("on"))});
    }

    void aRefusedAirplaneModeTellsTheReason()
    {
        QTRY_VERIFY(m_airplane->wifiAvailable());
        QTRY_VERIFY(m_airplane->bluetoothEnabled());
        m_radios->denied = QStringLiteral("Powered");
        expectRadioWarning();
        m_switches->toggleAirplaneMode();
        // A second press waits for no answer of its own.
        m_switches->toggleAirplaneMode();
        QTRY_VERIFY(!m_airplane->pending());
        QCOMPARE(messages(), QStringList{QStringLiteral("Could not turn on airplane mode: The system refused it.")});
    }

    void anEndOfTheRadioServiceIsAShortReason()
    {
        QTRY_VERIFY(m_airplane->wifiAvailable());
        QTRY_VERIFY(m_airplane->bluetoothEnabled());
        m_radios->delayed = true;
        m_switches->toggleAirplaneMode();
        QVERIFY(m_airplane->pending());
        m_service->unregisterService(RadioTestSupport::manager);
        QTRY_VERIFY(!m_airplane->pending());
        QCOMPARE(messages(),
                 QStringList{QStringLiteral("Could not turn on airplane mode: The radio service stopped.")});
    }

    void aRefusedEndOfAirplaneModeTellsTheReason()
    {
        QTRY_VERIFY(m_airplane->wifiAvailable());
        QTRY_VERIFY(m_airplane->bluetoothEnabled());
        m_switches->toggleAirplaneMode();
        QTRY_VERIFY(m_airplane->enabled());
        m_radios->denied = QStringLiteral("Powered");
        expectRadioWarning();
        m_switches->toggleAirplaneMode();
        QTRY_VERIFY(!m_airplane->pending());
        QCOMPARE(messages(), QStringList{QStringLiteral("Could not turn off airplane mode: The system refused it.")});
    }

    void aBusErrorIsAShortReason_data()
    {
        QTest::addColumn<QString>("error");
        QTest::addColumn<QString>("reason");
        const QString silent = QStringLiteral("The radios did not answer.");
        QTest::newRow("no reply") << QStringLiteral("org.freedesktop.DBus.Error.NoReply") << silent;
        QTest::newRow("time is over") << QStringLiteral("org.freedesktop.DBus.Error.Timeout") << silent;
        QTest::newRow("no service") << QStringLiteral("org.freedesktop.DBus.Error.ServiceUnknown")
                                    << QStringLiteral("The radio service is not available.");
        QTest::newRow("another") << QStringLiteral("org.freedesktop.NetworkManager.PermissionDenied")
                                 << QStringLiteral("The system refused it.");
    }
    void aBusErrorIsAShortReason()
    {
        QFETCH(const QString, error);
        QFETCH(const QString, reason);
        QTRY_VERIFY(m_airplane->wifiAvailable());
        QTRY_VERIFY(m_airplane->bluetoothEnabled());
        m_radios->delayed = true;
        m_switches->toggleAirplaneMode();
        QTRY_COMPARE(m_radios->held.size(), 3);
        for (const QDBusMessage& call : std::exchange(m_radios->held, {})) {
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("Could not change.*Technical text")));
            m_service->send(call.createErrorReply(error, QStringLiteral("Technical text")));
        }
        QTRY_VERIFY(!m_airplane->pending());
        QCOMPARE(messages(), QStringList{QStringLiteral("Could not turn on airplane mode: ") + reason});
    }

    void radiosThatDoNotAnswerAreAReason()
    {
        QTRY_VERIFY(m_airplane->wifiAvailable());
        QTRY_VERIFY(m_airplane->bluetoothEnabled());
        m_radios->delayed = true;
        m_airplane->setAnswerTime(100);
        m_switches->toggleAirplaneMode();
        QTRY_VERIFY(!m_airplane->pending());
        QCOMPARE(messages(),
                 QStringList{QStringLiteral("Could not turn on airplane mode: The radios did not answer.")});
    }

    void aRemovedAdapterIsAReason()
    {
        QTRY_VERIFY(m_airplane->wifiAvailable());
        QTRY_VERIFY(m_airplane->bluetoothEnabled());
        m_radios->delayed = true;
        m_switches->toggleAirplaneMode();
        QTRY_COMPARE(m_radios->held.size(), 3);
        auto removed = QDBusMessage::createSignal(QStringLiteral("/"), RadioTestSupport::objectManager,
                                                  QStringLiteral("InterfacesRemoved"));
        removed << QVariant::fromValue(QDBusObjectPath(RadioTestSupport::firstAdapter))
                << QStringList{RadioTestSupport::adapterInterface};
        m_service->send(removed);
        QTRY_VERIFY(!m_airplane->pending());
        QCOMPARE(messages(),
                 QStringList{QStringLiteral("Could not turn on airplane mode: A Bluetooth adapter was disconnected.")});
    }

    void noRadiosAreAReason()
    {
        QTRY_VERIFY(m_airplane->wifiAvailable());
        QTRY_VERIFY(m_airplane->bluetoothEnabled());
        m_service->unregisterService(RadioTestSupport::manager);
        m_service->unregisterService(RadioTestSupport::bluez);
        QTRY_VERIFY(!m_airplane->available());
        m_switches->toggleAirplaneMode();
        QCOMPARE(messages(),
                 QStringList{QStringLiteral(
                     "Could not turn on airplane mode: The radios of this computer are not available.")});
    }

    void aRadioThatCameOnIsAReason()
    {
        QTRY_VERIFY(m_airplane->wifiAvailable());
        QTRY_VERIFY(m_airplane->bluetoothEnabled());
        m_service->unregisterService(RadioTestSupport::manager);
        QTRY_VERIFY(!m_airplane->wifiAvailable());
        m_radios->delayed = true;
        m_switches->toggleAirplaneMode();
        QTRY_COMPARE(m_radios->held.size(), 1);
        // NetworkManager starts, and its Wi-Fi is on.
        QVERIFY(m_service->registerService(RadioTestSupport::manager));
        QTRY_VERIFY(m_airplane->wifiEnabled());
        QVERIFY(m_airplane->pending());
        m_radios->releaseWrites();
        QTRY_VERIFY(!m_airplane->pending());
        QVERIFY(!m_airplane->enabled());
        QCOMPARE(messages(), QStringList{QStringLiteral("Could not turn on airplane mode: Another radio is on.")});
    }

    void anUnsavedDoNotDisturbTellsTheReason()
    {
        m_switches->toggleDoNotDisturb();
        QVERIFY(m_notifications->doNotDisturb());
        QCOMPARE(messages(), QStringList{});
        m_switches->toggleDoNotDisturb();
        blockStateFile();
        expectStateWarning();
        m_switches->toggleDoNotDisturb();
        QVERIFY(m_notifications->doNotDisturb());
        const QStringList told{QStringLiteral("Could not save do not disturb: notifications.json cannot be saved.")};
        QCOMPARE(messages(), told);
        // Also from the notification center or the bar, and while do not disturb is on.
        QSignalSpy arrived(m_notifications.get(), &NotificationController::notificationArrived);
        expectStateWarning();
        m_notifications->setDoNotDisturbUntilTomorrow();
        QVERIFY(m_notifications->doNotDisturb());
        QCOMPARE(messages(), told);
        QCOMPARE(arrived.count(), 1);
    }

    void thePageWithTheTilesShowsTheMessageItself()
    {
        QObject panel;
        QObject secondPanel;
        QSignalSpy changed(m_switches.get(), &TileSwitches::refusalChanged);
        m_switches->setTilesShown(&panel, true);
        m_switches->setTilesShown(&secondPanel, true);
        write("nightlight.json", "{\"enabled\": true,}");
        m_switches->toggleNightLight();
        const QString text = QStringLiteral("Could not turn on the night light. nightlight.json has a mistake.");
        QCOMPARE(m_switches->refusal(), text);
        QCOMPARE(changed.count(), 1);
        // The same text goes and comes, so that a screen reader reads it again.
        m_switches->toggleNightLight();
        QCOMPARE(m_switches->refusal(), text);
        QCOMPARE(changed.count(), 3);

        // The next refusal replaces it.
        blockStateFile();
        expectStateWarning();
        m_switches->toggleDoNotDisturb();
        QCOMPARE(m_switches->refusal(),
                 QStringLiteral("Could not save do not disturb. notifications.json cannot be saved."));

        // A tile that works takes it away.
        m_switches->toggleDarkMode();
        QCOMPARE(m_switches->refusal(), QString());

        // It goes with the last panel, also when that one is destroyed.
        m_switches->toggleNightLight();
        m_switches->setTilesShown(&panel, false);
        QCOMPARE(m_switches->refusal(), text);
        m_switches->setTilesShown(&secondPanel, false);
        QCOMPARE(m_switches->refusal(), QString());
        // Tiles that open on another monitor start without the message.
        m_switches->setTilesShown(&panel, true);
        m_switches->toggleNightLight();
        QCOMPARE(m_switches->refusal(), text);
        m_switches->setTilesShown(&secondPanel, true);
        QCOMPARE(m_switches->refusal(), QString());
        m_switches->setTilesShown(&panel, false);
        m_switches->setTilesShown(&secondPanel, false);
        {
            QObject shortLived;
            m_switches->setTilesShown(&shortLived, true);
            m_switches->toggleNightLight();
            QCOMPARE(m_switches->refusal(), text);
        }
        QCOMPARE(m_switches->refusal(), QString());
        QCOMPARE(messages(), QStringList{});
    }

    void aRefusedRadioTellsTheReason_data()
    {
        QTest::addColumn<QString>("tile");
        QTest::addColumn<QString>("icon");
        QTest::addColumn<QString>("key");
        QTest::addColumn<QString>("name");
        QTest::newRow("Wi-Fi") << QStringLiteral("network") << QStringLiteral("wifi")
                               << QStringLiteral("WirelessEnabled") << QStringLiteral("Wi-Fi");
        QTest::newRow("Bluetooth") << QStringLiteral("bluetooth") << QStringLiteral("bluetooth")
                                   << QStringLiteral("Powered") << QStringLiteral("Bluetooth");
    }
    void aRefusedRadioTellsTheReason()
    {
        QFETCH(const QString, tile);
        QFETCH(const QString, icon);
        QFETCH(const QString, key);
        QFETCH(const QString, name);
        QTRY_VERIFY(m_airplane->wifiAvailable());
        QTRY_VERIFY(m_airplane->bluetoothEnabled());
        const QString title = QStringLiteral("Could not turn off ") + name;
        m_radios->denied = key;
        QObject panel;
        m_switches->setTilesShown(&panel, true);
        expectRadioWarning();
        m_switches->changeRadio(tile, false);
        QTRY_COMPARE(m_switches->refusal(), title + QStringLiteral(". The system refused it."));
        QCOMPARE(messages(), QStringList{});
        // The panel is closed when the user presses the icon of the bar.
        m_switches->setTilesShown(&panel, false);
        expectRadioWarning();
        QVERIFY(m_switches->toggleIcon(icon));
        const QStringList told{title + QStringLiteral(": The system refused it.")};
        QTRY_COMPARE(messages(), told);
        // The next change works, and takes the message away.
        m_radios->denied.clear();
        QVERIFY(m_switches->toggleIcon(icon));
        QTRY_VERIFY(!m_airplane->pending());
        QCOMPARE(messages(), QStringList{});
        QVERIFY(tile == QLatin1String("network") ? !m_airplane->wifiEnabled() : !m_airplane->bluetoothEnabled());
    }

    void aPressDuringAChangeRunsAfterIt_data()
    {
        QTest::addColumn<bool>("isFirstRefused");
        QTest::newRow("the first works") << false;
        QTest::newRow("the first is refused") << true;
    }
    void aPressDuringAChangeRunsAfterIt()
    {
        QFETCH(const bool, isFirstRefused);
        QTRY_VERIFY(m_airplane->wifiAvailable());
        QTRY_VERIFY(m_airplane->bluetoothEnabled());
        if (isFirstRefused) {
            m_radios->denied = QStringLiteral("WirelessEnabled");
            expectRadioWarning();
        }
        m_switches->changeRadio(QStringLiteral("network"), false);
        QVERIFY(m_airplane->pending());
        m_switches->changeRadio(QStringLiteral("bluetooth"), false);
        QTRY_VERIFY(!m_airplane->bluetoothEnabled() && !m_airplane->pending());
        QCOMPARE(m_airplane->wifiEnabled(), isFirstRefused);
        // The second one does not hide the refusal of the first.
        QCOMPARE(messages(),
                 isFirstRefused ? QStringList{QStringLiteral("Could not turn off Wi-Fi: The system refused it.")}
                                : QStringList{});
    }

    /// The radio stays off, so airplane mode stays on.
    void aRefusedRadioKeepsAirplaneMode_data()
    {
        QTest::addColumn<QString>("tile");
        QTest::addColumn<QString>("key");
        QTest::newRow("Wi-Fi") << QStringLiteral("network") << QStringLiteral("WirelessEnabled");
        QTest::newRow("Bluetooth") << QStringLiteral("bluetooth") << QStringLiteral("Powered");
    }
    void aRefusedRadioKeepsAirplaneMode()
    {
        QFETCH(const QString, tile);
        QFETCH(const QString, key);
        QTRY_VERIFY(m_airplane->wifiAvailable());
        QTRY_VERIFY(m_airplane->bluetoothEnabled());
        m_switches->toggleAirplaneMode();
        QTRY_VERIFY(m_airplane->enabled());
        m_radios->denied = key;
        // One warning for each Bluetooth adapter.
        expectRadioWarning();
        if (tile == QLatin1String("bluetooth"))
            expectRadioWarning();
        m_switches->changeRadio(tile, true);
        QTRY_COMPARE(messages().size(), 1);
        QVERIFY(!m_airplane->pending());
        QVERIFY(m_airplane->enabled());
        // A new adapter goes off, as airplane mode wants.
        m_radios->denied.clear();
        const auto added = QStringLiteral("/org/bluez/hci2");
        m_radios->addAdapter(added);
        QTRY_VERIFY(!m_radios->adapters[added].value(QStringLiteral("Powered")).toBool());
        QTRY_VERIFY(!m_airplane->pending() && !m_airplane->bluetoothEnabled());
        QVERIFY(m_airplane->enabled());
        m_switches->toggleAirplaneMode();
        QTRY_VERIFY(!m_airplane->pending());
        QVERIFY(m_airplane->wifiEnabled() && m_airplane->bluetoothEnabled());
    }

    void aSwitchOfTheComputerIsAReason()
    {
        QTRY_VERIFY(m_airplane->wifiAvailable());
        m_radios->property(RadioTestSupport::networkPath, QStringLiteral("WirelessEnabled"), false);
        m_radios->property(RadioTestSupport::networkPath, QStringLiteral("WirelessHardwareEnabled"), false);
        QTRY_VERIFY(!m_airplane->wifiHardwareEnabled() && !m_airplane->wifiEnabled());
        m_switches->changeRadio(QStringLiteral("network"), true);
        QCOMPARE(messages(),
                 QStringList{QStringLiteral("Could not turn on Wi-Fi: A switch on the computer turns it off.")});
        QCOMPARE(m_radios->writes, QStringList{});
    }

    void aPressOnAnIconOfTheBarUsesTheSwitches()
    {
        // Only the fakes can be on the bus that the icons read.
        QCOMPARE(QDBusConnection::systemBus().interface()->serviceOwner(RadioTestSupport::bluez).value(),
                 m_service->baseService());
        StatusIconsController icons(m_store.get(), m_quickSettings.get(), m_airplane.get(), m_notifications.get(),
                                    m_switches.get());
        QTRY_VERIFY(m_airplane->wifiAvailable());
        QTRY_VERIFY(m_airplane->bluetoothEnabled());
        m_radios->denied = QStringLiteral("Powered");
        expectRadioWarning();
        QVERIFY(icons.toggle(QStringLiteral("bluetooth")));
        QTRY_COMPARE(messages(), QStringList{QStringLiteral("Could not turn off Bluetooth: The system refused it.")});
        m_radios->denied = QStringLiteral("WirelessEnabled");
        expectRadioWarning();
        QVERIFY(icons.toggle(QStringLiteral("wifi")));
        QTRY_COMPARE(messages(), QStringList{QStringLiteral("Could not turn off Wi-Fi: The system refused it.")});
        QVERIFY(m_airplane->bluetoothEnabled());
        QVERIFY(m_airplane->wifiEnabled());
        // The menus of the icons have no button for the way back.
        expectRadioWarning();
        QVERIFY(icons.toggle(QStringLiteral("airplane")));
        QTRY_VERIFY(m_airplane->restoreAvailable());
        const QString menuError = QStringLiteral("Some radios did not confirm the change. Check their states.");
        const auto errors = [&icons] {
            QMap<QString, QString> all;
            for (const auto& icon : icons.icons()) {
                const auto entry = icon.toMap();
                all.insert(entry.value(QStringLiteral("id")).toString(),
                           entry.value(QStringLiteral("error")).toString());
            }
            return all;
        };
        for (const auto& id : {QStringLiteral("wifi"), QStringLiteral("bluetooth"), QStringLiteral("airplane")})
            QTRY_COMPARE(errors().value(id), menuError);
    }

    /// Quick Settings of each of two monitors opens and closes around a press on an icon of the bar.
    void twoMonitorsGiveOneNotification()
    {
        QTRY_VERIFY(m_airplane->wifiAvailable());
        QObject firstPanel;
        QObject secondPanel;
        m_switches->setTilesShown(&firstPanel, true);
        m_switches->setTilesShown(&secondPanel, true);
        m_switches->setTilesShown(&firstPanel, false);
        m_switches->setTilesShown(&secondPanel, false);
        m_radios->denied = QStringLiteral("WirelessEnabled");
        expectRadioWarning();
        QVERIFY(m_switches->toggleIcon(QStringLiteral("wifi")));
        const QStringList once{QStringLiteral("Could not turn off Wi-Fi: The system refused it.")};
        QTRY_COMPARE(messages(), once);
        QCOMPARE(m_notifications->unreadCount(), 1);
        for (auto* panel : {&firstPanel, &secondPanel}) {
            m_switches->setTilesShown(panel, true);
            QCOMPARE(m_switches->refusal(), QString());
            m_switches->setTilesShown(panel, false);
        }
        QCOMPARE(messages(), once);
        QCOMPARE(m_notifications->unreadCount(), 1);
    }

    void theOtherIconsUseTheSameSwitches()
    {
        QVERIFY(m_switches->toggleIcon(QStringLiteral("nightlight")));
        QVERIFY(m_quickSettings->nightLightEnabled());
        QVERIFY(m_quickSettings->setNightLightPaused(true));
        write("nightlight.json", "{\"enabled\": true,}");
        m_switches->toggleNightLight();
        QCOMPARE(messages(),
                 QStringList{QStringLiteral("Could not turn off the night light: nightlight.json has a mistake.")});
        // The icon ends a pause of the night light, which also answers the message.
        QVERIFY(m_switches->toggleIcon(QStringLiteral("nightlight")));
        QVERIFY(!m_quickSettings->nightLightPaused());
        QCOMPARE(messages(), QStringList{});
        QVERIFY(m_switches->toggleIcon(QStringLiteral("nightlight")));
        QCOMPARE(messages(),
                 QStringList{QStringLiteral("Could not turn off the night light: nightlight.json has a mistake.")});
        QVERIFY(m_switches->toggleIcon(QStringLiteral("focus")));
        QVERIFY(m_notifications->doNotDisturb());
        QCOMPARE(messages(), QStringList{});
        QTRY_VERIFY(m_airplane->wifiAvailable());
        QVERIFY(m_switches->toggleIcon(QStringLiteral("airplane")));
        QTRY_VERIFY(m_airplane->enabled());
        QVERIFY(!m_switches->toggleIcon(QStringLiteral("audio")));
    }

    void aNewPressTakesTheNotificationAway()
    {
        QTRY_VERIFY(m_airplane->wifiAvailable());
        QTRY_VERIFY(m_airplane->bluetoothEnabled());
        // The answer comes while a page hides the tiles, so a popup waits for the panel to close.
        m_radios->denied = QStringLiteral("Powered");
        expectRadioWarning();
        m_switches->toggleAirplaneMode();
        QTRY_COMPARE(messages().size(), 1);
        QObject panel;
        m_switches->setTilesShown(&panel, true);
        // The user did not see it yet.
        QCOMPARE(messages().size(), 1);
        QCOMPARE(m_notifications->unreadCount(), 1);
        QSignalSpy counts(m_notifications.get(), &PhosphorShellApp::NotificationController::countChanged);
        m_radios->denied.clear();
        m_switches->toggleAirplaneMode();
        QCOMPARE(messages(), QStringList{});
        QCOMPARE(m_notifications->unreadCount(), 0);
        QCOMPARE(counts.size(), 1);
        QTRY_VERIFY(!m_airplane->pending());
        QVERIFY(m_airplane->enabled());

        // Another refusal of the shell stays.
        m_notifications->tellRefusal(QStringLiteral("Could not sleep"), QStringLiteral("Files is blocking it."));
        m_switches->toggleNightLight();
        QCOMPARE(messages(), QStringList{QStringLiteral("Could not sleep: Files is blocking it.")});
    }

    void aLateSuccessKeepsTheMessageOfAnotherTile()
    {
        QTRY_VERIFY(m_airplane->wifiAvailable());
        QTRY_VERIFY(m_airplane->bluetoothEnabled());
        QObject panel;
        m_switches->setTilesShown(&panel, true);
        m_radios->delayed = true;
        m_switches->toggleAirplaneMode();
        QTRY_COMPARE(m_radios->held.size(), 3);
        write("nightlight.json", "{\"enabled\": true,}");
        m_switches->toggleNightLight();
        const QString text = m_switches->refusal();
        QVERIFY(!text.isEmpty());
        m_radios->releaseWrites();
        QTRY_VERIFY(!m_airplane->pending());
        QVERIFY(m_airplane->enabled());
        QCOMPARE(m_switches->refusal(), text);
        m_switches->setTilesShown(&panel, false);
    }

    void aLateAnswerAfterThePanelClosedIsANotification()
    {
        QTRY_VERIFY(m_airplane->wifiAvailable());
        QTRY_VERIFY(m_airplane->bluetoothEnabled());
        QObject panel;
        m_switches->setTilesShown(&panel, true);
        m_radios->denied = QStringLiteral("Powered");
        m_radios->delayed = true;
        m_switches->toggleAirplaneMode();
        QTRY_COMPARE(m_radios->held.size(), 3);
        QCOMPARE(m_switches->refusal(), QString());
        m_switches->setTilesShown(&panel, false);
        expectRadioWarning();
        m_radios->releaseWrites();
        QTRY_VERIFY(!m_airplane->pending());
        QCOMPARE(m_switches->refusal(), QString());
        QCOMPARE(messages(), QStringList{QStringLiteral("Could not turn on airplane mode: The system refused it.")});
    }

private:
    static inline const QString serviceName = QStringLiteral("tiles-service");
    static inline const QString clientName = QStringLiteral("tiles-client");

    [[nodiscard]] QString filePath(const char* name) const
    {
        return m_folder->filePath(QString::fromLatin1(name));
    }
    void write(const char* name, const QByteArray& text) const
    {
        QFile file(filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(text) == text.size());
    }
    /// Gives do not disturb a file that nothing can save: its folder is a file.
    void blockStateFile() const
    {
        write("state", "");
        m_notifications->setStateFilePath(filePath("state/notifications.json"));
    }
    static void expectStateWarning()
    {
        QTest::ignoreMessage(QtWarningMsg,
                             QRegularExpression(QStringLiteral("Could not save the state of do not disturb")));
    }
    /// The error of the bus is only in the log.
    static void expectRadioWarning()
    {
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("AccessDenied.*Fixture refusal")));
    }
    /// The title and the text of each message, the newest first.
    [[nodiscard]] QStringList messages() const
    {
        QStringList all;
        for (int row = 0; row < m_notifications->rowCount(); ++row) {
            const QModelIndex index = m_notifications->index(row, 0);
            all.append(index.data(NotificationController::SummaryRole).toString() + QStringLiteral(": ")
                       + index.data(NotificationController::BodyRole).toString());
        }
        return all;
    }

    QProcess m_daemon;
    QString m_address;
    std::unique_ptr<QTemporaryDir> m_folder;
    std::unique_ptr<QDBusConnection> m_service;
    std::unique_ptr<QDBusConnection> m_client;
    std::unique_ptr<RadioTestSupport::RadioFixture> m_radios;
    std::unique_ptr<QuickSettingsController> m_quickSettings;
    std::unique_ptr<AppearanceStore> m_store;
    std::unique_ptr<ColorModeController> m_colorMode;
    std::unique_ptr<AirplaneController> m_airplane;
    std::unique_ptr<NotificationServer> m_server;
    std::unique_ptr<NotificationController> m_notifications;
    std::unique_ptr<TileSwitches> m_switches;
};

QTEST_GUILESS_MAIN(TestTileSwitches)
#include "test_tile_switches.moc"
