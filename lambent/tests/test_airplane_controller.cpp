// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "AirplaneController.h"
#include "FakeRadios.h"

#include <PhosphorServiceBluetooth/BluetoothAdapter.h>
#include <PhosphorServiceBluetooth/BluetoothHost.h>

#include <QProcess>
#include <QTest>

#include <algorithm>
#include <memory>
#include <utility>

using namespace RadioTestSupport;

class TestAirplaneController : public QObject
{
    Q_OBJECT
    QProcess m_daemon;
    QString m_address;
    std::unique_ptr<QDBusConnection> m_service;
    std::unique_ptr<QDBusConnection> m_client;
    std::unique_ptr<RadioFixture> m_fixture;
private Q_SLOTS:
    void initTestCase()
    {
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
            QDBusConnection::connectToBus(m_address, QStringLiteral("airplane-service")));
        m_client = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("airplane-client")));
        QVERIFY(m_service->isConnected());
        m_fixture = std::make_unique<RadioFixture>(*m_service);
        QVERIFY(m_service->registerVirtualObject(QStringLiteral("/"), m_fixture.get(), QDBusConnection::SubPath));
        QVERIFY(m_service->registerService(manager));
        QVERIFY(m_service->registerService(bluez));
    }
    void cleanup()
    {
        m_service->unregisterService(manager);
        m_service->unregisterService(bluez);
        m_service->unregisterObject(QStringLiteral("/"), QDBusConnection::UnregisterTree);
        m_fixture.reset();
        m_client.reset();
        m_service.reset();
        QDBusConnection::disconnectFromBus(QStringLiteral("airplane-client"));
        QDBusConnection::disconnectFromBus(QStringLiteral("airplane-service"));
    }
    void cleanupTestCase()
    {
        m_daemon.terminate();
        QVERIFY(m_daemon.waitForFinished());
    }
    void restoresEachRadioAndPreservesWiredNetworking()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.wwanAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        QVERIFY(m_fixture->writes.isEmpty());
        controller.setEnabled(true);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.enabled());
        QVERIFY(!controller.wifiEnabled());
        QVERIFY(!controller.wwanEnabled());
        QVERIFY(!controller.bluetoothEnabled());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(!controller.enabled());
        QVERIFY(controller.wifiEnabled());
        QVERIFY(controller.wwanEnabled());
        QVERIFY(controller.bluetoothEnabled());
        QVERIFY(!m_fixture->adapters.value(secondAdapter).value(QStringLiteral("Powered")).toBool());
        QVERIFY(m_fixture->network.value(QStringLiteral("NetworkingEnabled")).toBool());
        QVERIFY(!m_fixture->writes.contains(QStringLiteral("FORBIDDEN_GLOBAL_ENABLE")));
    }
    void bluetoothExceptionAndExternalWifiChange()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        controller.setBluetoothEnabled(true);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.enabled());
        QVERIFY(controller.bluetoothEnabled());
        m_fixture->property(networkPath, QStringLiteral("WirelessEnabled"), true);
        QTRY_VERIFY(!controller.enabled());
        QVERIFY(!controller.restoreAvailable());
        QVERIFY(!controller.wwanEnabled());
    }
    void partialFailureCanRestoreSuccessfulWrites()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_fixture->denied = QStringLiteral("Powered");
        controller.setEnabled(true);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(!controller.enabled());
        QVERIFY(!controller.error().isEmpty());
        QVERIFY(controller.restoreAvailable());
        QTRY_VERIFY(!controller.wifiEnabled());
        QVERIFY(controller.bluetoothEnabled());
        m_fixture->denied.clear();
        controller.restoreRadios();
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
        QVERIFY(controller.wwanEnabled());
        QVERIFY(!controller.restoreAvailable());
        QVERIFY(controller.error().isEmpty());
    }
    void ignoresRepeatedClicksUntilChangesAreConfirmed()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_fixture->delayed = true;
        controller.setEnabled(true);
        controller.setEnabled(true);
        controller.setEnabled(false);
        QTRY_COMPARE(m_fixture->held.size(), 3);
        QVERIFY(controller.pending());
        QVERIFY(!controller.enabled());
        m_fixture->releaseWrites();
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.enabled());
        QCOMPARE(m_fixture->writes.size(), 3);
    }
    void hotpluggedAdapterIsDisabledAndRestored()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        const auto added = QStringLiteral("/org/bluez/hci2");
        m_fixture->addAdapter(added);
        QTRY_VERIFY(!m_fixture->adapters.value(added).value(QStringLiteral("Powered")).toBool());
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.enabled());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(m_fixture->adapters.value(added).value(QStringLiteral("Powered")).toBool());
    }
    void aNewAdapterGetsTheStateThatItsServiceWants_data()
    {
        QTest::addColumn<bool>("comesOn");
        QTest::newRow("the adapter stays off") << false;
        QTest::newRow("the service turns it on") << true;
    }
    /// The user plugs an adapter in during airplane mode. BlueZ shows it off, and turns it on after that.
    void aNewAdapterGetsTheStateThatItsServiceWants()
    {
        QFETCH(const bool, comesOn);
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        const auto added = QStringLiteral("/org/bluez/hci2");
        const auto isOn = [this, &added] {
            return m_fixture->adapters.value(added).value(QStringLiteral("Powered")).toBool();
        };
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        if (comesOn) {
            m_fixture->property(added, QStringLiteral("Powered"), true);
            QTRY_VERIFY(!isOn());
        }
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.enabled());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QCOMPARE(isOn(), comesOn);
    }
    void aNewAdapterComesOnAfterAirplaneMode_data()
    {
        QTest::addColumn<bool>("isRestoring");
        QTest::addColumn<bool>("appearsLate");
        QTest::newRow("airplane mode is off") << false << false;
        QTest::newRow("the other radios still go back on") << true << false;
        QTest::newRow("the adapter appears while the other radios go back on") << true << true;
    }
    /// Airplane mode ends before BlueZ turns the new adapter on.
    void aNewAdapterComesOnAfterAirplaneMode()
    {
        QFETCH(const bool, isRestoring);
        QFETCH(const bool, appearsLate);
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        const auto added = QStringLiteral("/org/bluez/hci2");
        const auto plugIn = [this, &added] {
            m_fixture->addAdapter(added, false);
        };
        if (!appearsLate) {
            plugIn();
            QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
            QTRY_VERIFY(!controller.pending());
        }
        m_fixture->delayed = isRestoring;
        controller.setEnabled(false);
        if (isRestoring)
            QTRY_COMPARE(m_fixture->held.size(), 3);
        else
            QTRY_VERIFY(!controller.pending());
        if (appearsLate) {
            plugIn();
            QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        }
        const auto isOn = [&controller, &added] {
            return std::ranges::any_of(controller.bluetooth()->adapters(), [&added](const auto* adapter) {
                return adapter->dbusPath() == added && adapter->powered();
            });
        };
        m_fixture->property(added, QStringLiteral("Powered"), true);
        QTRY_VERIFY(isOn());
        m_fixture->delayed = false;
        m_fixture->releaseWrites();
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.error().isEmpty());
        QVERIFY(controller.wifiEnabled());
        // A write to turn it off would arrive before this answer.
        controller.setBluetoothEnabled(true);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.error().isEmpty());
        QVERIFY(isOn());
        QCOMPARE(m_fixture->writesOff, 3);
    }
    /// Airplane mode failed. The user plugs an adapter in and tries again before BlueZ turns the adapter on.
    void aNewAdapterBeforeARetryGetsTheStateThatItsServiceWants()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_fixture->denied = QStringLiteral("WirelessEnabled");
        controller.setEnabled(true);
        QTRY_VERIFY(!controller.pending() && !controller.error().isEmpty());
        m_fixture->denied.clear();
        const auto added = QStringLiteral("/org/bluez/hci2");
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        m_fixture->property(added, QStringLiteral("Powered"), true);
        const auto isOn = [this, &added] {
            return m_fixture->adapters.value(added).value(QStringLiteral("Powered")).toBool();
        };
        QTRY_VERIFY(!isOn());
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.enabled());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(isOn());
    }
    /// The user turns a new adapter off after airplane mode failed. The next airplane mode keeps this choice, also when
    /// the adapter is away for a moment.
    void aChoiceForANewAdapterStays()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        const auto added = QStringLiteral("/org/bluez/hci2");
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        QTRY_VERIFY(!controller.pending() && controller.enabled());
        m_service->unregisterService(manager);
        QTRY_VERIFY(!controller.enabled() && !controller.wifiAvailable());
        QVERIFY(m_service->registerService(manager));
        QTRY_VERIFY(controller.wifiAvailable());
        for (const bool isOn : {true, false}) {
            controller.setBluetoothEnabled(isOn);
            QTRY_VERIFY(!controller.pending() && controller.bluetoothEnabled() == isOn);
        }
        controller.setEnabled(true);
        QTRY_VERIFY(!controller.pending() && controller.enabled());
        m_fixture->removeAdapter(added);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 2);
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        const auto isOn = [this, &added] {
            return m_fixture->adapters.value(added).value(QStringLiteral("Powered")).toBool();
        };
        m_fixture->property(added, QStringLiteral("Powered"), true);
        QTRY_VERIFY(!isOn());
        QTRY_VERIFY(!controller.pending() && controller.enabled());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(!isOn());
    }
    /// The user plugs a new adapter in and out during airplane mode, and in again after it.
    void aNewAdapterThatWasAwayStaysOn()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        const auto added = QStringLiteral("/org/bluez/hci2");
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        QTRY_VERIFY(!controller.pending());
        m_fixture->removeAdapter(added);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 2);
        QVERIFY(controller.enabled());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        const auto isOn = [&controller, &added] {
            return std::ranges::any_of(controller.bluetooth()->adapters(), [&added](const auto* adapter) {
                return adapter->dbusPath() == added && adapter->powered();
            });
        };
        m_fixture->property(added, QStringLiteral("Powered"), true);
        QTRY_VERIFY(isOn());
        // A write to turn it off would arrive before this answer.
        QTRY_VERIFY(!controller.pending());
        controller.setBluetoothEnabled(true);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.error().isEmpty());
        QCOMPARE(m_fixture->writesOff, 3);
    }
    void aRefusedRadioKeepsAirplaneMode()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        for (const bool isWifi : {true, false}) {
            m_fixture->denied = isWifi ? QStringLiteral("WirelessEnabled") : QStringLiteral("Powered");
            if (isWifi)
                controller.setWifiEnabled(true);
            else
                controller.setBluetoothEnabled(true);
            QTRY_VERIFY(!controller.pending());
            QVERIFY(controller.enabled());
            // The panel shows no button for the way back now.
            QVERIFY(!controller.restoreAvailable());
            QCOMPARE(controller.error(),
                     isWifi
                         ? QStringLiteral("Wi-Fi did not change.")
                         : QStringLiteral("Some Bluetooth adapters did not confirm the change. Check their states."));
        }
        m_fixture->denied.clear();
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
        QVERIFY(controller.bluetoothEnabled());
    }
    void theErrorNamesTheWayBackOnlyWithItsButton()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_fixture->denied = QStringLiteral("WirelessEnabled");
        controller.setWifiEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(!controller.restoreAvailable());
        QCOMPARE(controller.error(), QStringLiteral("Wi-Fi did not change."));
        controller.setEnabled(true);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.restoreAvailable());
        QCOMPARE(controller.error(),
                 QStringLiteral("Some radios did not confirm the change. Check their states. "
                                "You can also restore the previous settings."));
        // The menu of an icon has no button for the way back.
        QCOMPARE(controller.plainError(),
                 QStringLiteral("Some radios did not confirm the change. Check their states."));
        controller.setWifiEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.restoreAvailable());
        QCOMPARE(controller.error(),
                 QStringLiteral("Wi-Fi did not change. You can also restore the previous settings."));
    }
    void theWayBackWaitsForTheNetworkService()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        m_service->unregisterService(manager);
        QTRY_VERIFY(!controller.wifiAvailable() && !controller.enabled() && !controller.pending());
        QVERIFY(controller.restoreAvailable());
        controller.restoreRadios();
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.restoreAvailable());
        QCOMPARE(controller.plainError(), QStringLiteral("The network service is not available."));
        QCOMPARE(
            controller.error(),
            QStringLiteral("The network service is not available. Restore the previous settings when it returns."));
        QVERIFY(m_service->registerService(manager));
        QTRY_COMPARE(controller.error(), QString{});
        QVERIFY(controller.restoreAvailable());
    }
    /// The service refuses to turn its only adapter on, but it can still turn it on itself.
    void anAdapterThatCanStillComeOnIsNotCalledUnchanged()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        m_fixture->removeAdapter(firstAdapter);
        m_fixture->removeAdapter(secondAdapter);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 0);
        m_fixture->addAdapter(QStringLiteral("/org/bluez/hci2"), false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 1);
        QTRY_VERIFY(!controller.pending());
        m_fixture->denied = QStringLiteral("Powered");
        controller.setBluetoothEnabled(true);
        QTRY_VERIFY(!controller.pending());
        QCOMPARE(controller.plainError(), QStringLiteral("Bluetooth did not confirm the change. Check its state."));
    }
    /// The service refuses to turn a new adapter on. The user turns airplane mode on again, and then the service turns
    /// the adapter on itself.
    void airplaneModeAfterARefusalStaysOn()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        const auto added = QStringLiteral("/org/bluez/hci2");
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        QTRY_VERIFY(!controller.pending());
        m_fixture->denied = QStringLiteral("Powered");
        controller.setBluetoothEnabled(true);
        QTRY_VERIFY(!controller.pending() && !controller.enabled());
        m_fixture->denied.clear();
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled() && !controller.pending());
        const auto writes = m_fixture->writes.size();
        m_fixture->property(added, QStringLiteral("Powered"), true);
        QTRY_VERIFY(m_fixture->writes.size() > writes);
        QTRY_VERIFY(!controller.pending() && !controller.bluetoothEnabled());
        QVERIFY(controller.enabled());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
        QVERIFY(m_fixture->adapters.value(added).value(QStringLiteral("Powered")).toBool());
    }
    /// The service refuses a new adapter and then turns it on itself, while another adapter still changes.
    void anAdapterThatComesOnDuringTheChangeStaysOn()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        const auto added = QStringLiteral("/org/bluez/hci2");
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        QTRY_VERIFY(!controller.pending());
        m_fixture->delayed = true;
        controller.setBluetoothEnabled(true);
        QTRY_COMPARE(m_fixture->held.size(), 3);
        const auto write = std::ranges::find(m_fixture->held, added, &QDBusMessage::path);
        QVERIFY(write != m_fixture->held.end());
        m_fixture->denied = QStringLiteral("Powered");
        m_fixture->finishWrite(*write);
        m_fixture->held.erase(write);
        m_fixture->denied.clear();
        // On the same connection, so the refusal arrives first.
        m_fixture->property(added, QStringLiteral("Powered"), true);
        QTRY_VERIFY(controller.bluetoothEnabled());
        QVERIFY(controller.pending());
        m_fixture->delayed = false;
        m_fixture->releaseWrites();
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.restoreAvailable());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
        QVERIFY(m_fixture->adapters.value(added).value(QStringLiteral("Powered")).toBool());
    }
    void aRadioWithNoAnswerIsNotCalledUnchanged()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        controller.setCallTime(50);
        m_fixture->delayed = true;
        controller.setWifiEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QCOMPARE(controller.error(), QStringLiteral("Wi-Fi did not confirm the change. Check its state."));
    }
    void anAdapterThatComesOnBesideARefusalStaysOn_data()
    {
        QTest::addColumn<bool>("isWifi");
        QTest::newRow("Wi-Fi is refused") << true;
        QTest::newRow("the adapter itself is refused") << false;
    }
    /// The user plugs a new adapter in during airplane mode and turns a radio on. The service refuses that, and turns
    /// the adapter on itself after it.
    void anAdapterThatComesOnBesideARefusalStaysOn()
    {
        QFETCH(const bool, isWifi);
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        const auto added = QStringLiteral("/org/bluez/hci2");
        const auto plugIn = [this, &added, &controller] {
            m_fixture->addAdapter(added, false);
            return QTest::qWaitFor([&controller] {
                return controller.bluetooth()->adapterCount() == 3;
            });
        };
        m_fixture->denied = isWifi ? QStringLiteral("WirelessEnabled") : QStringLiteral("Powered");
        m_fixture->delayed = true;
        if (isWifi) {
            controller.setWifiEnabled(true);
            QTRY_COMPARE(m_fixture->held.size(), 1);
            QVERIFY(plugIn());
        } else {
            QVERIFY(plugIn());
            QTRY_VERIFY(!controller.pending());
            controller.setBluetoothEnabled(true);
            QTRY_COMPARE(m_fixture->held.size(), 3);
        }
        m_fixture->delayed = false;
        m_fixture->releaseWrites();
        QTRY_VERIFY(!controller.pending());
        QVERIFY(!controller.error().isEmpty());
        m_fixture->denied.clear();
        const auto isOn = [&controller, &added] {
            return std::ranges::any_of(controller.bluetooth()->adapters(), [&added](const auto* adapter) {
                return adapter->dbusPath() == added && adapter->powered();
            });
        };
        m_fixture->property(added, QStringLiteral("Powered"), true);
        QTRY_VERIFY(isOn());
        QTRY_VERIFY(!controller.pending());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
        QVERIFY(isOn());
    }
    /// The adapter was off before airplane mode. The user turns it on, and the service refuses that. Then another
    /// program turns it on.
    void anAdapterThatTheUserWantsOnStaysOn()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        const auto adapterCount = [&controller] {
            return controller.bluetooth()->adapterCount();
        };
        const auto added = QStringLiteral("/org/bluez/hci2");
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(adapterCount(), 3);
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        // The user plugs it out and in.
        m_fixture->removeAdapter(added);
        QTRY_COMPARE(adapterCount(), 2);
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(adapterCount(), 3);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.enabled());
        m_fixture->denied = QStringLiteral("Powered");
        controller.setBluetoothEnabled(true);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.restoreAvailable());
        m_fixture->denied.clear();
        const auto isOn = [&controller, &added] {
            return std::ranges::any_of(controller.bluetooth()->adapters(), [&added](const auto* adapter) {
                return adapter->dbusPath() == added && adapter->powered();
            });
        };
        m_fixture->property(added, QStringLiteral("Powered"), true);
        QTRY_VERIFY(isOn());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
        QVERIFY(isOn());
    }
    void anAdapterThatComesOnBeforeItsAnswerStaysOn_data()
    {
        QTest::addColumn<QString>("error");
        QTest::addColumn<bool>("isNew");
        QTest::newRow("refused") << QStringLiteral("org.freedesktop.DBus.Error.AccessDenied") << true;
        QTest::newRow("refused, off before airplane mode")
            << QStringLiteral("org.freedesktop.DBus.Error.AccessDenied") << false;
        QTest::newRow("busy") << QStringLiteral("org.bluez.Error.Busy") << true;
    }
    /// The user turns Bluetooth on. The service turns an adapter on itself before it answers the write.
    void anAdapterThatComesOnBeforeItsAnswerStaysOn()
    {
        QFETCH(const QString, error);
        QFETCH(const bool, isNew);
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        const auto added = QStringLiteral("/org/bluez/hci2");
        if (!isNew) {
            m_fixture->addAdapter(added, false);
            QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        }
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        if (!isNew) {
            m_fixture->removeAdapter(added);
            QTRY_COMPARE(controller.bluetooth()->adapterCount(), 2);
        }
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        QTRY_VERIFY(!controller.pending());
        m_fixture->delayed = true;
        controller.setBluetoothEnabled(true);
        QTRY_COMPARE(m_fixture->held.size(), 3);
        m_fixture->property(added, QStringLiteral("Powered"), true);
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_fixture->delayed = false;
        for (const auto& write : std::exchange(m_fixture->held, {})) {
            m_fixture->denied = write.path() == added ? QStringLiteral("Powered") : QString{};
            m_fixture->deniedError = error;
            m_fixture->finishWrite(write);
        }
        m_fixture->denied.clear();
        QTRY_VERIFY(!controller.pending());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
        QVERIFY(m_fixture->adapters.value(added).value(QStringLiteral("Powered")).toBool());
    }
    /// An adapter was off before airplane mode, and its service turns it on during the way back.
    void anAdapterThatComesOnDuringTheWayBackGoesOff()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        const auto added = QStringLiteral("/org/bluez/hci2");
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        m_fixture->removeAdapter(added);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 2);
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        QTRY_VERIFY(!controller.pending());
        m_fixture->delayed = true;
        controller.setEnabled(false);
        QTRY_VERIFY(!m_fixture->held.isEmpty());
        const auto isTurnedOff = [this, &added] {
            return std::ranges::contains(m_fixture->held, added, &QDBusMessage::path);
        };
        QVERIFY(!isTurnedOff());
        m_fixture->property(added, QStringLiteral("Powered"), true);
        QTRY_VERIFY(isTurnedOff());
        m_fixture->delayed = false;
        m_fixture->releaseWrites();
        QTRY_VERIFY(!controller.pending());
        QCOMPARE(controller.error(), QString{});
        QVERIFY(controller.wifiEnabled());
        QVERIFY(!m_fixture->adapters.value(added).value(QStringLiteral("Powered")).toBool());
    }
    /// The network service comes back while the way back waits for Bluetooth.
    void theErrorDoesNotNameAServiceThatIsBack()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        m_service->unregisterService(manager);
        QTRY_VERIFY(!controller.wifiAvailable() && !controller.enabled() && !controller.pending());
        m_fixture->delayed = true;
        controller.restoreRadios();
        QTRY_VERIFY(!m_fixture->held.isEmpty());
        QVERIFY(m_service->registerService(manager));
        QTRY_VERIFY(controller.wifiAvailable());
        QVERIFY(controller.pending());
        m_fixture->delayed = false;
        m_fixture->releaseWrites();
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.restoreAvailable());
        QCOMPARE(controller.plainError(),
                 QStringLiteral("Some radios did not confirm the change. Check their states."));
    }
    void bluetoothOffHoldsForAnAdapterThatComesOn_data()
    {
        QTest::addColumn<bool>("isInTime");
        QTest::newRow("its service turns it on") << true;
        QTest::newRow("somebody turns it on later") << false;
    }
    /// Airplane mode failed, and the user turns Bluetooth off while a new adapter is still off.
    void bluetoothOffHoldsForAnAdapterThatComesOn()
    {
        QFETCH(const bool, isInTime);
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_fixture->denied = QStringLiteral("WirelessEnabled");
        controller.setEnabled(true);
        QTRY_VERIFY(!controller.pending() && !controller.error().isEmpty());
        m_fixture->denied.clear();
        if (!isInTime)
            controller.setLateTime(500);
        const auto added = QStringLiteral("/org/bluez/hci2");
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        controller.setBluetoothEnabled(false);
        QTRY_VERIFY(!controller.pending());
        if (!isInTime)
            QTest::qWait(600);
        const auto isOn = [this, &added] {
            return m_fixture->adapters.value(added).value(QStringLiteral("Powered")).toBool();
        };
        m_fixture->property(added, QStringLiteral("Powered"), true);
        if (!isInTime) {
            QTRY_VERIFY(controller.bluetoothEnabled());
            QVERIFY(!controller.pending());
            QVERIFY(isOn());
            return;
        }
        QTRY_VERIFY(!isOn());
        QTRY_VERIFY(!controller.pending() && !controller.bluetoothEnabled());
        // The shell does it once. Now somebody turns it on.
        m_fixture->property(added, QStringLiteral("Powered"), true);
        QTRY_VERIFY(controller.bluetoothEnabled());
        QVERIFY(!controller.pending());
        QVERIFY(isOn());
    }
    void theLastRequestDecidesForANewAdapter_data()
    {
        QTest::addColumn<QString>("last");
        QTest::addColumn<bool>("isOnAfter");
        QTest::newRow("on in the Bluetooth page") << QStringLiteral("page") << true;
        QTest::newRow("the way back") << QStringLiteral("way back") << true;
        QTest::newRow("airplane mode and the way back") << QStringLiteral("airplane") << false;
    }
    /// Airplane mode failed. The user turns Bluetooth off and does one more thing before a new adapter comes on.
    void theLastRequestDecidesForANewAdapter()
    {
        QFETCH(const QString, last);
        QFETCH(const bool, isOnAfter);
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_fixture->denied = QStringLiteral("WirelessEnabled");
        controller.setEnabled(true);
        QTRY_VERIFY(!controller.pending() && !controller.error().isEmpty());
        m_fixture->denied.clear();
        const auto added = QStringLiteral("/org/bluez/hci2");
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        controller.setBluetoothEnabled(false);
        QTRY_VERIFY(!controller.pending());
        if (last == QLatin1String("page")) {
            controller.noteAdapterRequest(added, true);
        } else if (last == QLatin1String("way back")) {
            controller.restoreRadios();
            QTRY_VERIFY(!controller.pending() && !controller.restoreAvailable());
        } else {
            controller.setEnabled(true);
            QTRY_VERIFY(!controller.pending() && controller.enabled());
        }
        const auto isOn = [&controller, &added] {
            return std::ranges::any_of(controller.bluetooth()->adapters(), [&added](const auto* adapter) {
                return adapter->dbusPath() == added && adapter->powered();
            });
        };
        const auto writes = m_fixture->writes.size();
        m_fixture->property(added, QStringLiteral("Powered"), true);
        if (last == QLatin1String("airplane")) {
            QTRY_VERIFY(m_fixture->writes.size() > writes);
            QTRY_VERIFY(!controller.pending() && !isOn());
            controller.setEnabled(false);
        } else {
            QTRY_VERIFY(isOn());
        }
        QTRY_VERIFY(!controller.pending());
        QCOMPARE(isOn(), isOnAfter);
        QCOMPARE(m_fixture->adapters.value(added).value(QStringLiteral("Powered")).toBool(), isOnAfter);
    }
    /// The user turns Bluetooth on, and the change fails because another adapter goes away.
    void aNewAdapterStaysOnAfterAnotherOneGoesAway()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        const auto added = QStringLiteral("/org/bluez/hci2");
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        QTRY_VERIFY(!controller.pending());
        m_fixture->delayed = true;
        controller.setBluetoothEnabled(true);
        QTRY_COMPARE(m_fixture->held.size(), 3);
        m_fixture->held.clear();
        m_fixture->removeAdapter(secondAdapter);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.restoreAvailable());
        m_fixture->delayed = false;
        m_fixture->property(added, QStringLiteral("Powered"), true);
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
        QVERIFY(m_fixture->adapters.value(added).value(QStringLiteral("Powered")).toBool());
    }
    void theLastBluetoothRequestDecidesAfterNoAnswer_data()
    {
        QTest::addColumn<QString>("second");
        QTest::addColumn<bool>("isOnAfter");
        QTest::newRow("on, no answer again") << QStringLiteral("no answer") << true;
        QTest::newRow("on, another adapter refuses") << QStringLiteral("another refuses") << true;
        QTest::newRow("off, refused") << QStringLiteral("off") << false;
    }
    /// The user turns Bluetooth on during airplane mode, and a new adapter does not answer. The next request fails too.
    void theLastBluetoothRequestDecidesAfterNoAnswer()
    {
        QFETCH(const QString, second);
        QFETCH(const bool, isOnAfter);
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        const auto added = QStringLiteral("/org/bluez/hci2");
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        QTRY_VERIFY(!controller.pending());
        const auto isOn = [&controller, &added] {
            return std::ranges::any_of(controller.bluetooth()->adapters(), [&added](const auto* adapter) {
                return adapter->dbusPath() == added && adapter->powered();
            });
        };
        const bool isOff = second == QLatin1String("off");
        m_fixture->delayed = true;
        controller.setCallTime(500);
        controller.setBluetoothEnabled(true);
        QTRY_COMPARE(m_fixture->held.size(), 3);
        for (const auto& write : std::exchange(m_fixture->held, {})) {
            if (isOff && write.path() != added)
                m_fixture->finishWrite(write);
        }
        QTRY_VERIFY(!controller.pending() && !controller.error().isEmpty());
        QVERIFY(!isOn());
        if (second != QLatin1String("no answer"))
            controller.setCallTime(PhosphorShellApp::AirplaneController::kCallMs);
        controller.setBluetoothEnabled(!isOff);
        QTRY_COMPARE(m_fixture->held.size(), 3);
        const auto writes = std::exchange(m_fixture->held, {});
        if (second == QLatin1String("another refuses")) {
            m_fixture->property(added, QStringLiteral("Powered"), true);
            QTRY_VERIFY(isOn());
        }
        if (second != QLatin1String("no answer")) {
            const auto refused = isOff ? added : QString(secondAdapter);
            for (const auto& write : writes) {
                m_fixture->denied = write.path() == refused ? QStringLiteral("Powered") : QString{};
                m_fixture->finishWrite(write);
            }
            m_fixture->denied.clear();
        }
        QTRY_VERIFY(!controller.pending());
        QVERIFY(!controller.error().isEmpty());
        controller.setCallTime(PhosphorShellApp::AirplaneController::kCallMs);
        m_fixture->delayed = false;
        m_fixture->property(added, QStringLiteral("Powered"), true);
        QTRY_VERIFY(isOn());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
        QCOMPARE(m_fixture->adapters.value(added).value(QStringLiteral("Powered")).toBool(), isOnAfter);
    }
    /// The user turns a new adapter on in the Bluetooth page while airplane mode turns it off.
    void aRequestOfThePageDoesNotStopAirplaneMode()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_fixture->denied = QStringLiteral("WirelessEnabled");
        controller.setEnabled(true);
        QTRY_VERIFY(!controller.pending() && !controller.error().isEmpty());
        m_fixture->denied.clear();
        const auto added = QStringLiteral("/org/bluez/hci2");
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        m_fixture->delayed = true;
        controller.setEnabled(true);
        QTRY_VERIFY(!m_fixture->held.isEmpty());
        QVERIFY(controller.pending());
        m_fixture->delayed = false;
        controller.noteAdapterRequest(added, true);
        m_fixture->property(added, QStringLiteral("Powered"), true);
        QTRY_VERIFY(!m_fixture->adapters.value(added).value(QStringLiteral("Powered")).toBool());
        m_fixture->releaseWrites();
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.enabled());
    }
    /// A refusal does not give the service of a new adapter more time.
    void bluetoothOffHoldsOnlyForTheTimeOfTheService()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        controller.setLateTime(1000);
        const auto added = QStringLiteral("/org/bluez/hci2");
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        QTRY_VERIFY(!controller.pending());
        controller.setLateTime(PhosphorShellApp::AirplaneController::kCallMs);
        m_fixture->denied = QStringLiteral("Powered");
        controller.setBluetoothEnabled(true);
        QTRY_VERIFY(!controller.pending() && !controller.enabled());
        m_fixture->denied.clear();
        controller.setBluetoothEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QTest::qWait(1100);
        m_fixture->property(added, QStringLiteral("Powered"), true);
        QTRY_VERIFY(controller.bluetoothEnabled());
        QVERIFY(!controller.pending());
    }
    /// The service is busy with the only adapter, but it never turns it on in time.
    void aBusyAdapterThatNeverComesOnKeepsTheWayBack()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        m_fixture->removeAdapter(firstAdapter);
        m_fixture->removeAdapter(secondAdapter);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 0);
        const auto added = QStringLiteral("/org/bluez/hci2");
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 1);
        QTRY_VERIFY(!controller.pending());
        m_fixture->denied = QStringLiteral("Powered");
        m_fixture->deniedError = QStringLiteral("org.bluez.Error.Busy");
        controller.setLateTime(100);
        controller.setAnswerTime(500);
        controller.setBluetoothEnabled(true);
        QTRY_VERIFY(!controller.pending());
        controller.setAnswerTime(PhosphorShellApp::AirplaneController::kAnswerMs);
        m_fixture->property(added, QStringLiteral("Powered"), true);
        QTRY_VERIFY(controller.bluetoothEnabled());
        QVERIFY(controller.restoreAvailable());
        m_fixture->denied.clear();
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
    }
    void aBusyAdapterBesideARefusalStaysOn_data()
    {
        QTest::addColumn<bool>("isAirplaneAgain");
        QTest::newRow("the way back") << false;
        QTest::newRow("airplane mode again") << true;
    }
    /// The service is busy with a new adapter that it turns on, and refuses another adapter. Airplane mode that the
    /// user turns on again before that turns the adapter off, and stays on.
    void aBusyAdapterBesideARefusalStaysOn()
    {
        QFETCH(const bool, isAirplaneAgain);
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        const auto added = QStringLiteral("/org/bluez/hci2");
        m_fixture->addAdapter(added, false);
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 3);
        QTRY_VERIFY(!controller.pending());
        m_fixture->delayed = true;
        controller.setBluetoothEnabled(true);
        QTRY_COMPARE(m_fixture->held.size(), 3);
        m_fixture->delayed = false;
        m_fixture->denied = QStringLiteral("Powered");
        const auto refused = m_fixture->deniedError;
        for (const auto& write : std::exchange(m_fixture->held, {})) {
            m_fixture->deniedError = write.path() == added ? QStringLiteral("org.bluez.Error.Busy") : refused;
            m_fixture->finishWrite(write);
        }
        m_fixture->deniedError = refused;
        m_fixture->denied.clear();
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.restoreAvailable());
        if (isAirplaneAgain) {
            controller.setEnabled(true);
            QTRY_VERIFY(controller.enabled());
        }
        m_fixture->property(added, QStringLiteral("Powered"), true);
        if (isAirplaneAgain) {
            QTRY_VERIFY(!m_fixture->adapters.value(added).value(QStringLiteral("Powered")).toBool());
            QTRY_VERIFY(!controller.pending());
            QVERIFY(controller.enabled());
        } else {
            QTRY_VERIFY(controller.bluetoothEnabled());
        }
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
        QVERIFY(m_fixture->adapters.value(added).value(QStringLiteral("Powered")).toBool());
    }
    /// Bluetooth does not answer in time during airplane mode, and comes on after that. The other radios still go back.
    void aRadioWithNoAnswerKeepsTheWayBack()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        controller.setCallTime(50);
        m_fixture->delayed = true;
        controller.setBluetoothEnabled(true);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(!controller.error().isEmpty());
        controller.setCallTime(PhosphorShellApp::AirplaneController::kCallMs);
        QTRY_COMPARE(m_fixture->held.size(), 2);
        m_fixture->delayed = false;
        m_fixture->releaseWrites();
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
    }
    /// BlueZ is busy, but it does not turn this adapter on itself.
    void aBusyAdapterIsAFailure()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_fixture->denied = QStringLiteral("Powered");
        m_fixture->deniedError = QStringLiteral("org.bluez.Error.Busy");
        controller.setBluetoothEnabled(true);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(!controller.error().isEmpty());
    }
    void serviceRestartInvalidatesPendingReplies()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_fixture->delayed = true;
        controller.setEnabled(true);
        QTRY_COMPARE(m_fixture->held.size(), 3);
        QVERIFY(m_service->unregisterService(manager));
        QTRY_VERIFY(!controller.pending());
        QVERIFY(!controller.enabled());
        QVERIFY(!controller.error().isEmpty());
        m_fixture->releaseWrites();
        QTest::qWait(30);
        QVERIFY(!controller.enabled());
        QVERIFY(m_service->registerService(manager));
        QTRY_VERIFY(controller.wifiAvailable());
        QVERIFY(!controller.enabled());
        m_fixture->delayed = false;
        controller.restoreRadios();
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
    }
    void aRequestTellsItsEnd()
    {
        using PhosphorShellApp::RadioError;
        using Result = std::expected<void, RadioError>;
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        QList<Result> results;
        const auto done = [&results] {
            return [&results](Result result) {
                results.append(result);
            };
        };
        controller.requestRestore(done());
        QCOMPARE(results, QList<Result>{std::unexpected(RadioError::NothingToRestore)});
        controller.requestAirplaneMode(true, done());
        controller.requestWifi(true, done());
        QCOMPARE(results.size(), 2);
        QCOMPARE(results.at(1), Result(std::unexpected(RadioError::Busy)));
        QTRY_COMPARE(results.size(), 3);
        QVERIFY(results.at(2).has_value());
        QVERIFY(controller.enabled());
        // A service that does not answer.
        m_fixture->delayed = true;
        controller.setAnswerTime(200);
        controller.requestAirplaneMode(false, done());
        QTRY_COMPARE(results.size(), 4);
        QCOMPARE(results.at(3), Result(std::unexpected(RadioError::Failed)));
        QVERIFY(controller.restoreAvailable());
        // The late error of the old request ends nothing.
        controller.setAnswerTime(PhosphorShellApp::AirplaneController::kAnswerMs);
        const auto old = std::exchange(m_fixture->held, {});
        QVERIFY(!old.isEmpty());
        controller.requestRestore(done());
        QTRY_VERIFY(!m_fixture->held.isEmpty());
        for (const auto& message : old)
            m_service->send(message.createErrorReply(QStringLiteral("org.freedesktop.DBus.Error.AccessDenied"),
                                                     QStringLiteral("Fixture refusal")));
        QTest::qWait(50);
        QCOMPARE(results.size(), 4);
        QVERIFY(controller.pending());
        m_fixture->delayed = false;
        m_fixture->releaseWrites();
        QTRY_COMPARE(results.size(), 5);
        QVERIFY(results.at(4).has_value());
    }
    void aRequestCanFollowAtTheEndOfAnother()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QStringList ends;
        bool isFollowed = false;
        controller.requestWifi(false, [&ends](std::expected<void, PhosphorShellApp::RadioError>) {
            ends.append(QStringLiteral("first"));
        });
        QVERIFY(controller.pending());
        connect(&controller, &PhosphorShellApp::AirplaneController::changed, this, [&] {
            if (isFollowed || controller.pending())
                return;
            isFollowed = true;
            controller.requestWifi(true, [&ends](std::expected<void, PhosphorShellApp::RadioError>) {
                ends.append(QStringLiteral("second"));
            });
        });
        QTRY_COMPARE(ends, (QStringList{QStringLiteral("first"), QStringLiteral("second")}));
        QVERIFY(controller.wifiEnabled());
    }
    void offAfterAFailedStartGoesBack()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_fixture->denied = QStringLiteral("Powered");
        controller.setEnabled(true);
        QTRY_VERIFY(!controller.pending());
        QTRY_VERIFY(!controller.wifiEnabled());
        m_fixture->denied.clear();
        bool isDone = false;
        controller.requestAirplaneMode(false, [&isDone](std::expected<void, PhosphorShellApp::RadioError> result) {
            isDone = result.has_value();
        });
        QTRY_VERIFY(isDone);
        QVERIFY(controller.wifiEnabled());
    }
    void aRadioThatCameOnLeavesNoOldState()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_service->unregisterService(manager);
        QTRY_VERIFY(!controller.wifiAvailable());
        m_fixture->delayed = true;
        controller.setEnabled(true);
        QTRY_COMPARE(m_fixture->held.size(), 1);
        QVERIFY(m_service->registerService(manager));
        QTRY_VERIFY(controller.wifiEnabled());
        m_fixture->delayed = false;
        m_fixture->releaseWrites();
        QTRY_VERIFY(!controller.pending());
        QVERIFY(!controller.enabled());
        QTRY_VERIFY(!controller.bluetoothEnabled());
        QVERIFY(!controller.error().isEmpty());
        // The user turns Bluetooth on and off again. The next airplane mode brings back this state, not the old one.
        for (const bool isOn : {true, false}) {
            controller.setBluetoothEnabled(isOn);
            QTRY_VERIFY(!controller.pending() && controller.bluetoothEnabled() == isOn);
        }
        controller.setEnabled(true);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.enabled());
        QVERIFY(!controller.wifiEnabled());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
        QVERIFY(!controller.bluetoothEnabled());
    }
    void aRadioThatCameOnKeepsTheWayBack()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_service->unregisterService(manager);
        QTRY_VERIFY(!controller.wifiAvailable());
        m_fixture->delayed = true;
        controller.setEnabled(true);
        QTRY_COMPARE(m_fixture->held.size(), 1);
        QVERIFY(m_service->registerService(manager));
        QTRY_VERIFY(controller.wifiEnabled());
        m_fixture->delayed = false;
        m_fixture->releaseWrites();
        QTRY_VERIFY(!controller.pending());
        QVERIFY(!controller.enabled());
        QTRY_VERIFY(!controller.bluetoothEnabled());
        // The next try turns the new radio off too, and the end brings both back.
        controller.setEnabled(true);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.enabled());
        QVERIFY(!controller.wifiEnabled());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
        QVERIFY(controller.bluetoothEnabled());
    }
    void aLaterChoiceReplacesTheSavedState_data()
    {
        QTest::addColumn<QString>("choice");
        QTest::addColumn<bool>("isShell");
        for (const auto& choice :
             {QStringLiteral("wifi on"), QStringLiteral("wifi on and off"), QStringLiteral("bluetooth off")}) {
            QTest::newRow(qPrintable(choice + QStringLiteral(" in the shell"))) << choice << true;
            QTest::newRow(qPrintable(choice + QStringLiteral(" in another program"))) << choice << false;
        }
    }
    /// Airplane mode fails, and the user then changes a radio. The end of the next airplane mode keeps that choice, and
    /// the other radios go back to their states from before the failure.
    void aLaterChoiceReplacesTheSavedState()
    {
        QFETCH(const QString, choice);
        QFETCH(const bool, isShell);
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.wwanEnabled());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_fixture->denied = QStringLiteral("Powered");
        controller.setEnabled(true);
        QTRY_VERIFY(!controller.pending());
        QTRY_VERIFY(!controller.wifiEnabled() && !controller.wwanEnabled());
        QVERIFY(controller.bluetoothEnabled());
        m_fixture->denied.clear();
        const auto setWifi = [&](bool value) {
            if (isShell)
                controller.setWifiEnabled(value);
            else
                m_fixture->property(networkPath, QStringLiteral("WirelessEnabled"), value);
            return QTest::qWaitFor([&] {
                return !controller.pending() && controller.wifiEnabled() == value;
            });
        };
        if (choice == QLatin1String("bluetooth off")) {
            if (isShell)
                controller.setBluetoothEnabled(false);
            else
                m_fixture->property(firstAdapter, QStringLiteral("Powered"), false);
            QTRY_VERIFY(!controller.pending() && !controller.bluetoothEnabled());
        } else {
            QVERIFY(setWifi(true));
            if (choice.endsWith(QLatin1String("off")))
                QVERIFY(setWifi(false));
        }
        controller.setEnabled(true);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.enabled());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QCOMPARE(controller.wifiEnabled(), choice != QLatin1String("wifi on and off"));
        QCOMPARE(controller.bluetoothEnabled(), choice != QLatin1String("bluetooth off"));
        QVERIFY(controller.wwanEnabled());
    }
    /// A radio that was off comes on with its service. This is no choice of the user, so the way back turns it off.
    void aServiceThatRestartsKeepsTheSavedStates_data()
    {
        QTest::addColumn<bool>("isLate");
        QTest::newRow("the adapter appears on") << false;
        QTest::newRow("the adapter comes on after it appears") << true;
    }
    void aServiceThatRestartsKeepsTheSavedStates()
    {
        QFETCH(const bool, isLate);
        PhosphorShellApp::AirplaneController controller(*m_client);
        const auto isOn = [&controller](const QString& path) {
            return std::ranges::any_of(controller.bluetooth()->adapters(), [&path](const auto* adapter) {
                return adapter->dbusPath() == path && adapter->powered();
            });
        };
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(isOn(firstAdapter));
        QVERIFY(!isOn(secondAdapter));
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        m_service->unregisterService(bluez);
        QTRY_VERIFY(!controller.bluetoothAvailable());
        QTRY_VERIFY(!controller.enabled());
        if (!isLate)
            m_fixture->adapters[secondAdapter].insert(QStringLiteral("Powered"), true);
        QVERIFY(m_service->registerService(bluez));
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 2);
        if (isLate)
            m_fixture->property(secondAdapter, QStringLiteral("Powered"), true);
        QTRY_VERIFY(isOn(secondAdapter));
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
        QVERIFY(isOn(firstAdapter));
        QVERIFY(!isOn(secondAdapter));
    }
    void aLateAnswerIsNoChoice_data()
    {
        QTest::addColumn<bool>("isRestart");
        QTest::addColumn<bool>("isOtherRadioChanged");
        QTest::newRow("no answer") << false << false;
        QTest::newRow("no answer, and the user changes another radio") << false << true;
        QTest::newRow("another service restarts") << true << false;
        QTest::newRow("another service restarts, and the user changes another radio") << true << true;
    }
    /// Airplane mode fails, and the network service turns its radios off after that. The way back turns them on.
    void aLateAnswerIsNoChoice()
    {
        QFETCH(const bool, isRestart);
        QFETCH(const bool, isOtherRadioChanged);
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.wwanEnabled());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_fixture->delayed = true;
        if (!isRestart)
            controller.setCallTime(50);
        controller.setEnabled(true);
        QTRY_COMPARE(m_fixture->held.size(), 3);
        if (isRestart) {
            m_service->unregisterService(bluez);
            QTRY_VERIFY(!controller.bluetoothAvailable());
            QVERIFY(m_service->registerService(bluez));
            QTRY_VERIFY(controller.bluetoothEnabled());
        }
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
        controller.setCallTime(PhosphorShellApp::AirplaneController::kCallMs);
        m_fixture->delayed = false;
        // The Bluetooth service never does its part.
        m_fixture->held.removeIf([](const QDBusMessage& write) {
            return write.path() != networkPath;
        });
        QCOMPARE(m_fixture->held.size(), 2);
        if (isOtherRadioChanged) {
            controller.setBluetoothEnabled(false);
            QTRY_VERIFY(!controller.pending() && !controller.bluetoothEnabled());
        }
        m_fixture->releaseWrites();
        QTRY_VERIFY(!controller.wifiEnabled() && !controller.wwanEnabled());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
        QVERIFY(controller.wwanEnabled());
        QCOMPARE(controller.bluetoothEnabled(), !isOtherRadioChanged);
    }
    /// The way back runs before the late answer, which would undo it.
    void theWayBackFollowsALateAnswer()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.wwanEnabled());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_fixture->delayed = true;
        controller.setCallTime(50);
        controller.setEnabled(true);
        QTRY_COMPARE(m_fixture->held.size(), 3);
        QTRY_VERIFY(!controller.pending());
        controller.setCallTime(PhosphorShellApp::AirplaneController::kCallMs);
        controller.setEnabled(false);
        QVERIFY(controller.pending());
        QTRY_COMPARE(m_fixture->held.size(), 6);
        m_fixture->delayed = false;
        m_fixture->releaseWrites();
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
        QVERIFY(controller.wwanEnabled());
        QVERIFY(controller.bluetoothEnabled());
    }
    /// A service gives no answer, refuses the next try, and then does the first one.
    void aRefusedRetryKeepsTheLateAnswer()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_fixture->delayed = true;
        controller.setCallTime(50);
        controller.setEnabled(true);
        QTRY_COMPARE(m_fixture->held.size(), 3);
        QTRY_VERIFY(!controller.pending());
        const auto first = std::exchange(m_fixture->held, {});
        controller.setCallTime(PhosphorShellApp::AirplaneController::kCallMs);
        m_fixture->delayed = false;
        m_fixture->denied = QStringLiteral("Powered");
        controller.setEnabled(true);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.bluetoothEnabled());
        m_fixture->denied.clear();
        m_fixture->held = first;
        m_fixture->releaseWrites();
        QTRY_VERIFY(!controller.bluetoothEnabled());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.bluetoothEnabled());
        QVERIFY(controller.wifiEnabled());
    }
    /// The refusal comes after the change failed for another reason. Then a change of this radio is a choice.
    void aLateRefusalIsNoLateAnswer()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_fixture->delayed = true;
        controller.setEnabled(true);
        QTRY_COMPARE(m_fixture->held.size(), 3);
        m_service->unregisterService(bluez);
        QTRY_VERIFY(!controller.pending() && !controller.bluetoothAvailable());
        m_fixture->delayed = false;
        m_fixture->denied = QStringLiteral("WirelessEnabled");
        m_fixture->held.removeIf([](const QDBusMessage& write) {
            return write.path() != networkPath || write.arguments().at(1) != QStringLiteral("WirelessEnabled");
        });
        QCOMPARE(m_fixture->held.size(), 1);
        m_fixture->releaseWrites();
        m_fixture->denied.clear();
        // The signal comes after the refusal on the same connection.
        m_fixture->property(networkPath, QStringLiteral("WirelessEnabled"), false);
        QTRY_VERIFY(!controller.wifiEnabled());
        QVERIFY(m_service->registerService(bluez));
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(!controller.wifiEnabled());
        QVERIFY(controller.bluetoothEnabled());
    }
    /// An adapter appears off during airplane mode, and its service turns it on a moment later.
    void anAdapterThatComesOnKeepsAirplaneMode()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        m_service->unregisterService(bluez);
        QTRY_VERIFY(!controller.enabled() && !controller.bluetoothAvailable());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        QVERIFY(m_service->registerService(bluez));
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 2);
        const auto writes = m_fixture->writes.size();
        m_fixture->property(firstAdapter, QStringLiteral("Powered"), true);
        QTRY_VERIFY(m_fixture->writes.size() > writes);
        QTRY_VERIFY(!controller.pending() && !controller.bluetoothEnabled());
        QVERIFY(controller.enabled());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.wifiEnabled());
        QVERIFY(controller.bluetoothEnabled());
    }
    void anAdapterThatWasAwayGetsItsStateBack_data()
    {
        QTest::addColumn<bool>("comesOn");
        QTest::newRow("the adapters stay off") << false;
        QTest::newRow("the service turns them on") << true;
    }
    /// Airplane mode ends while the Bluetooth service is away.
    void anAdapterThatWasAwayGetsItsStateBack()
    {
        QFETCH(const bool, comesOn);
        PhosphorShellApp::AirplaneController controller(*m_client);
        const auto isOn = [&controller](const QString& path) {
            return std::ranges::any_of(controller.bluetooth()->adapters(), [&path](const auto* adapter) {
                return adapter->dbusPath() == path && adapter->powered();
            });
        };
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(isOn(firstAdapter));
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        m_service->unregisterService(bluez);
        QTRY_VERIFY(!controller.enabled() && !controller.bluetoothAvailable());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending() && controller.wifiEnabled());
        QVERIFY(m_service->registerService(bluez));
        QTRY_COMPARE(controller.bluetooth()->adapterCount(), 2);
        if (comesOn) {
            const auto writes = m_fixture->writes.size();
            m_fixture->property(secondAdapter, QStringLiteral("Powered"), true);
            QTRY_VERIFY(m_fixture->writes.size() > writes);
        }
        QTRY_VERIFY(isOn(firstAdapter));
        QTRY_VERIFY(!controller.pending() && !isOn(secondAdapter));
        QVERIFY(controller.wifiEnabled());
        QVERIFY(!controller.canRestore());
    }
    /// An adapter comes back after airplane mode, and BlueZ refuses the write because it turns the adapter on itself.
    void anAdapterThatItsServiceTurnsOnIsNoFailure()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        m_service->unregisterService(bluez);
        QTRY_VERIFY(!controller.enabled() && !controller.bluetoothAvailable());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending() && controller.wifiEnabled());
        QStringList errors;
        connect(&controller, &PhosphorShellApp::AirplaneController::changed, &controller, [&controller, &errors] {
            if (!controller.error().isEmpty())
                errors.append(controller.error());
        });
        m_fixture->denied = QStringLiteral("Powered");
        m_fixture->deniedError = QStringLiteral("org.bluez.Error.Busy");
        const auto writes = m_fixture->writes.size();
        QVERIFY(m_service->registerService(bluez));
        QTRY_VERIFY(m_fixture->writes.size() > writes);
        // On the same connection, so the refusal arrives first.
        m_fixture->property(firstAdapter, QStringLiteral("Powered"), true);
        QTRY_VERIFY(controller.bluetoothEnabled());
        QTRY_VERIFY(!controller.pending());
        QCOMPARE(errors, QStringList{});
    }
    /// The network service comes while airplane mode turns a new adapter off.
    void aServiceThatStartsDuringAChangeKeepsTheWayBack()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_service->unregisterService(manager);
        QTRY_VERIFY(!controller.wifiAvailable());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        m_fixture->delayed = true;
        m_fixture->addAdapter(QStringLiteral("/org/bluez/hci2"));
        QTRY_COMPARE(m_fixture->held.size(), 1);
        QVERIFY(m_service->registerService(manager));
        QTRY_VERIFY(controller.wifiEnabled());
        QVERIFY(controller.pending());
        m_fixture->delayed = false;
        m_fixture->releaseWrites();
        QTRY_VERIFY(!controller.pending());
        QVERIFY(!controller.enabled());
        QTRY_VERIFY(!controller.bluetoothEnabled());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(m_fixture->adapters[firstAdapter].value(QStringLiteral("Powered")).toBool());
        QVERIFY(m_fixture->adapters[QStringLiteral("/org/bluez/hci2")].value(QStringLiteral("Powered")).toBool());
    }
    void aServiceThatStartsKeepsTheWayBack()
    {
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QTRY_VERIFY(controller.bluetoothEnabled());
        m_service->unregisterService(manager);
        QTRY_VERIFY(!controller.wifiAvailable());
        controller.setEnabled(true);
        QTRY_VERIFY(controller.enabled());
        QVERIFY(m_service->registerService(manager));
        QTRY_VERIFY(controller.wifiEnabled());
        QVERIFY(!controller.enabled());
        controller.setEnabled(false);
        QTRY_VERIFY(!controller.pending());
        QVERIFY(controller.bluetoothEnabled());
        QVERIFY(controller.wifiEnabled());
    }
    void hardwareBlockedRadioCannotBeEnabled()
    {
        m_fixture->network.insert(QStringLiteral("WirelessEnabled"), false);
        m_fixture->network.insert(QStringLiteral("WirelessHardwareEnabled"), false);
        PhosphorShellApp::AirplaneController controller(*m_client);
        QTRY_VERIFY(controller.wifiAvailable());
        QVERIFY(!controller.wifiHardwareEnabled());
        controller.setWifiEnabled(true);
        QVERIFY(m_fixture->writes.isEmpty());
        QVERIFY(!controller.pending());
    }
};

QTEST_GUILESS_MAIN(TestAirplaneController)
#include "test_airplane_controller.moc"
