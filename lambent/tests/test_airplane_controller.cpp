// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "AirplaneController.h"
#include "FakeRadios.h"

#include <QProcess>
#include <QTest>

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
