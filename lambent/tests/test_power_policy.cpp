// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "IdleController.h"
#include "IdleHolds.h"
#include "InhibitPortal.h"
#include "NotificationController.h"
#include "PowerPolicyController.h"

#include <PhosphorPaths/SuiteDirectories.h>
#include <PhosphorServiceIdle/IdleService.h>
#include <PhosphorServiceNotifications/NotificationServer.h>
#include <PhosphorServiceUPower/UPowerDevice.h>

#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QDateTime>
#include <QEventLoop>
#include <QFile>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <memory>
#include <optional>

namespace {

struct RecordedNotification
{
    uint id = 0;
    uint replacesId = 0;
    QString summary;
    QString body;
    QString icon;
    int urgency = 1;
};

struct RecordedSystemBackend
{
    bool suspendSupported = true;
    bool hibernateSupported = false;
    bool suspendResult = true;
    bool hibernateResult = true;
    bool dimAvailable = true;

    int suspendCalls = 0;
    int hibernateCalls = 0;
    QList<bool> dimCalls;
    QList<RecordedNotification> notifications;
    QList<uint> dismissedNotifications;
    uint nextNotificationId = 100;

    [[nodiscard]] PhosphorShellApp::PowerPolicyController::SystemBackend make()
    {
        return PhosphorShellApp::PowerPolicyController::SystemBackend{
            .canSuspend =
                [this]() {
                    return suspendSupported;
                },
            .canHibernate =
                [this]() {
                    return hibernateSupported;
                },
            .suspend =
                [this]() {
                    ++suspendCalls;
                    return suspendResult;
                },
            .hibernate =
                [this]() {
                    ++hibernateCalls;
                    return hibernateResult;
                },
            .setDimmed =
                [this](bool dimmed) {
                    dimCalls.append(dimmed);
                    return dimAvailable;
                },
            .notify =
                [this](const QString& summary, const QString& body, const QString& icon, int urgency, uint replacesId) {
                    const uint id = replacesId != 0 ? replacesId : ++nextNotificationId;
                    notifications.append(RecordedNotification{
                        .id = id,
                        .replacesId = replacesId,
                        .summary = summary,
                        .body = body,
                        .icon = icon,
                        .urgency = urgency,
                    });
                    return id;
                },
            .dismissNotification =
                [this](uint id) {
                    dismissedNotifications.append(id);
                },
        };
    }
};

PhosphorShellApp::IdleController::PowerBackend makeDpmsBackend(QList<bool>* dpmsCalls = nullptr)
{
    return PhosphorShellApp::IdleController::PowerBackend{
        .isAvailable =
            []() {
                return true;
            },
        .setAllPower =
            [dpmsCalls](bool on) {
                if (dpmsCalls) {
                    dpmsCalls->append(on);
                }
                return true;
            },
        .setOutputPower =
            [](const QString&, bool) {
                return true;
            },
    };
}

class PrivateBusFixture
{
public:
    bool start()
    {
        m_daemon.start(QStringLiteral(LAMBENT_DBUS_DAEMON),
                       {QStringLiteral("--config-file=%1").arg(QStringLiteral(LAMBENT_TEST_BUS_CONFIG)),
                        QStringLiteral("--print-address=1"), QStringLiteral("--nofork")});
        if (!m_daemon.waitForStarted(5000)) {
            return false;
        }
        if (!m_daemon.waitForReadyRead(5000)) {
            return false;
        }
        m_address = QString::fromUtf8(m_daemon.readLine()).trimmed();
        return !m_address.isEmpty();
    }

    ~PrivateBusFixture()
    {
        if (m_daemon.state() != QProcess::NotRunning) {
            m_daemon.terminate();
            if (!m_daemon.waitForFinished(3000)) {
                m_daemon.kill();
                m_daemon.waitForFinished(1000);
            }
        }
    }

    [[nodiscard]] QString address() const
    {
        return m_address;
    }

private:
    QProcess m_daemon;
    QString m_address;
};

class FakeUPowerRoot final : public QDBusVirtualObject
{
public:
    FakeUPowerRoot(QDBusConnection bus, QString displayPath)
        : QDBusVirtualObject(nullptr)
        , m_bus(std::move(bus))
        , m_displayPath(std::move(displayPath))
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return QStringLiteral(
            "<interface name=\"org.freedesktop.UPower\">"
            "  <method name=\"GetDisplayDevice\"><arg type=\"o\" direction=\"out\"/></method>"
            "  <method name=\"EnumerateDevices\"><arg type=\"ao\" direction=\"out\"/></method>"
            "  <property name=\"OnBattery\" type=\"b\" access=\"read\"/>"
            "</interface>");
    }

    bool handleMessage(const QDBusMessage& msg, const QDBusConnection& conn) override
    {
        const QString iface = msg.interface();
        const QString member = msg.member();
        if (iface == QLatin1String("org.freedesktop.UPower")) {
            if (member == QLatin1String("GetDisplayDevice")) {
                QDBusMessage reply = msg.createReply();
                reply << QVariant::fromValue(QDBusObjectPath(m_displayPath));
                conn.send(reply);
                return true;
            }
            if (member == QLatin1String("EnumerateDevices")) {
                QDBusMessage reply = msg.createReply();
                reply << QVariant::fromValue(QList<QDBusObjectPath>{QDBusObjectPath(m_displayPath)});
                conn.send(reply);
                return true;
            }
        }
        if (iface == QLatin1String("org.freedesktop.DBus.Properties") && member == QLatin1String("Get")) {
            if (msg.arguments().value(1).toString() == QLatin1String("OnBattery")) {
                QDBusMessage reply = msg.createReply();
                reply << QVariant::fromValue(QDBusVariant(onBattery));
                conn.send(reply);
                return true;
            }
        }
        return false;
    }

    void setOnBattery(bool value)
    {
        onBattery = value;
        QDBusMessage sig = QDBusMessage::createSignal(QStringLiteral("/org/freedesktop/UPower"),
                                                      QStringLiteral("org.freedesktop.DBus.Properties"),
                                                      QStringLiteral("PropertiesChanged"));
        sig << QStringLiteral("org.freedesktop.UPower") << QVariantMap{{QStringLiteral("OnBattery"), onBattery}}
            << QStringList{};
        m_bus.send(sig);
    }

    bool onBattery = false;

private:
    QDBusConnection m_bus;
    QString m_displayPath;
};

class FakeUPowerDisplayDevice final : public QDBusVirtualObject
{
public:
    FakeUPowerDisplayDevice(QDBusConnection bus, QString path)
        : QDBusVirtualObject(nullptr)
        , m_bus(std::move(bus))
        , m_path(std::move(path))
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return QStringLiteral("<interface name=\"org.freedesktop.UPower.Device\"/>");
    }

    bool handleMessage(const QDBusMessage& msg, const QDBusConnection& conn) override
    {
        if (msg.interface() == QLatin1String("org.freedesktop.DBus.Properties")) {
            if (msg.member() == QLatin1String("GetAll")) {
                QDBusMessage reply = msg.createReply();
                reply << properties();
                conn.send(reply);
                return true;
            }
            if (msg.member() == QLatin1String("Get")
                && msg.arguments().value(1).toString() == QLatin1String("WarningLevel")) {
                QDBusMessage reply = msg.createReply();
                reply << QVariant::fromValue(QDBusVariant(warningLevel));
                conn.send(reply);
                return true;
            }
        }
        return false;
    }

    QVariantMap properties() const
    {
        return QVariantMap{
            {QStringLiteral("Type"), static_cast<uint>(PhosphorServiceUPower::UPowerDevice::Battery)},
            {QStringLiteral("IsPresent"), isPresent},
            {QStringLiteral("PowerSupply"), true},
            {QStringLiteral("State"), static_cast<uint>(state)},
            {QStringLiteral("Percentage"), percentage},
            {QStringLiteral("TimeToFull"), qint64(1800)},
            {QStringLiteral("WarningLevel"), warningLevel},
        };
    }

    void update(double pct, PhosphorServiceUPower::UPowerDevice::DeviceState nextState, uint nextWarningLevel = 0u)
    {
        percentage = pct;
        state = nextState;
        warningLevel = nextWarningLevel;
        QDBusMessage sig = QDBusMessage::createSignal(m_path, QStringLiteral("org.freedesktop.DBus.Properties"),
                                                      QStringLiteral("PropertiesChanged"));
        sig << QStringLiteral("org.freedesktop.UPower.Device")
            << QVariantMap{{QStringLiteral("Percentage"), percentage},
                           {QStringLiteral("State"), static_cast<uint>(state)},
                           {QStringLiteral("WarningLevel"), warningLevel}}
            << QStringList{};
        m_bus.send(sig);
    }

    bool isPresent = true;
    double percentage = 80.0;
    uint warningLevel = 0u;
    PhosphorServiceUPower::UPowerDevice::DeviceState state = PhosphorServiceUPower::UPowerDevice::Charging;

private:
    QDBusConnection m_bus;
    QString m_path;
};

class FakeLogindManager final : public QDBusVirtualObject
{
public:
    explicit FakeLogindManager(QDBusConnection bus)
        : QDBusVirtualObject(nullptr)
        , m_bus(std::move(bus))
    {
    }

    void emitPrepareForSleep(bool beforeSleep)
    {
        QDBusMessage sig = QDBusMessage::createSignal(QStringLiteral("/org/freedesktop/login1"),
                                                      QStringLiteral("org.freedesktop.login1.Manager"),
                                                      QStringLiteral("PrepareForSleep"));
        sig << beforeSleep;
        m_bus.send(sig);
    }
    QString introspect(const QString& /*path*/) const override
    {
        return QStringLiteral(
            "<interface name=\"org.freedesktop.login1.Manager\">"
            "  <method name=\"CanSuspend\"><arg type=\"s\" direction=\"out\"/></method>"
            "  <method name=\"CanHibernate\"><arg type=\"s\" direction=\"out\"/></method>"
            "  <method name=\"Suspend\"><arg type=\"b\" name=\"interactive\" direction=\"in\"/></method>"
            "  <method name=\"Hibernate\"><arg type=\"b\" name=\"interactive\" direction=\"in\"/></method>"
            "</interface>");
    }

    bool handleMessage(const QDBusMessage& msg, const QDBusConnection& conn) override
    {
        if (msg.interface() != QLatin1String("org.freedesktop.login1.Manager")) {
            return false;
        }
        const QString member = msg.member();
        if (member == QLatin1String("CanSuspend")) {
            QDBusMessage reply = msg.createReply();
            reply << canSuspendReply;
            conn.send(reply);
            return true;
        }
        if (member == QLatin1String("CanHibernate")) {
            if (holdCanHibernate) {
                m_heldCanHibernate = msg;
                return true;
            }
            QDBusMessage reply = msg.createReply();
            reply << canHibernateReply;
            conn.send(reply);
            return true;
        }
        if (member == QLatin1String("Suspend")) {
            suspendInteractiveArgs.append(msg.arguments().value(0).toBool());
            if (failNextSuspend) {
                failNextSuspend = false;
                conn.send(msg.createErrorReply(QDBusError::Failed, QStringLiteral("Refused")));
                return true;
            }
            conn.send(msg.createReply());
            return true;
        }
        if (member == QLatin1String("Hibernate")) {
            hibernateInteractiveArgs.append(msg.arguments().value(0).toBool());
            if (failNextHibernate) {
                failNextHibernate = false;
                conn.send(msg.createErrorReply(QDBusError::Failed, QStringLiteral("No swap for hibernate")));
                return true;
            }
            conn.send(msg.createReply());
            return true;
        }
        return false;
    }

    QString canSuspendReply = QStringLiteral("yes");
    QString canHibernateReply = QStringLiteral("yes");
    bool failNextHibernate = false;
    bool failNextSuspend = false;
    bool holdCanHibernate = false;
    [[nodiscard]] bool holdsCanHibernate() const
    {
        return m_heldCanHibernate.type() == QDBusMessage::MethodCallMessage;
    }
    void answerCanHibernate()
    {
        QDBusMessage reply = m_heldCanHibernate.createReply();
        reply << canHibernateReply;
        m_bus.send(reply);
    }
    QList<bool> suspendInteractiveArgs;
    QList<bool> hibernateInteractiveArgs;

private:
    QDBusConnection m_bus;
    QDBusMessage m_heldCanHibernate;
};

QDBusMessage callAsync(QDBusConnection& bus, const QDBusMessage& msg, int timeoutMs = 5000)
{
    QDBusPendingCall pending = bus.asyncCall(msg, timeoutMs);
    QDBusPendingCallWatcher watcher(pending);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&watcher, &QDBusPendingCallWatcher::finished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(timeoutMs);
    if (!pending.isFinished()) {
        loop.exec();
    }
    return pending.reply();
}

} // namespace

class TestPowerPolicy final : public QObject
{
    Q_OBJECT

private:
    std::optional<QByteArray> m_savedSystemBus;
    std::optional<QByteArray> m_savedSessionId;

private Q_SLOTS:
    void initTestCase()
    {
        if (qEnvironmentVariableIsSet("DBUS_SYSTEM_BUS_ADDRESS")) {
            m_savedSystemBus = qgetenv("DBUS_SYSTEM_BUS_ADDRESS");
        }
        if (qEnvironmentVariableIsSet("XDG_SESSION_ID")) {
            m_savedSessionId = qgetenv("XDG_SESSION_ID");
        }
        qputenv("DBUS_SYSTEM_BUS_ADDRESS", QByteArrayLiteral("unix:path=/nonexistent"));
        qunsetenv("XDG_SESSION_ID");
        PhosphorPaths::setAppDirectoryName(QStringLiteral("lambent"));
    }

    void cleanupTestCase()
    {
        if (m_savedSystemBus.has_value()) {
            qputenv("DBUS_SYSTEM_BUS_ADDRESS", *m_savedSystemBus);
        } else {
            qunsetenv("DBUS_SYSTEM_BUS_ADDRESS");
        }
        if (m_savedSessionId.has_value()) {
            qputenv("XDG_SESSION_ID", *m_savedSessionId);
        } else {
            qunsetenv("XDG_SESSION_ID");
        }
    }

    void acBatterySwitchingReconfiguresIdleStages()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        PhosphorShellApp::IdleController idle(dir.filePath(QStringLiteral("idle.json")), makeDpmsBackend());
        RecordedSystemBackend sys;
        PhosphorShellApp::PowerPolicyController policy(dir.filePath(QStringLiteral("power-policy.json")), sys.make(),
                                                       &idle);

        QVERIFY(!idle.isOnBattery());
        QCOMPARE(idle.stages().size(), 4);
        QCOMPARE(idle.stages()[0].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 300000);
        QCOMPARE(idle.stages()[3].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 900000);

        // Unplugging AC switches IdleController immediately to battery timeouts.
        policy.applyBatterySnapshot({
            .hasBattery = true,
            .onBattery = true,
            .discharging = true,
            .percentage = 75.0,
        });
        QVERIFY(policy.isOnBattery());
        QVERIFY(idle.isOnBattery());
        QCOMPARE(idle.stages().size(), 4);
        QCOMPARE(idle.stages()[0].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 120000);
        QCOMPARE(idle.stages()[1].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 300000);
        QCOMPARE(idle.stages()[2].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 300000);
        QCOMPARE(idle.stages()[3].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 600000);

        // Plugging AC back in restores AC timeouts immediately.
        policy.applyBatterySnapshot({
            .hasBattery = true,
            .onBattery = false,
            .discharging = false,
            .percentage = 75.0,
        });
        QVERIFY(!policy.isOnBattery());
        QVERIFY(!idle.isOnBattery());
        QCOMPARE(idle.stages()[0].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 300000);
        QCOMPARE(idle.stages()[3].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 900000);
    }

    void idleAutoSuspendRespectsInhibitPortalAndResetsOnWake()
    {
        PrivateBusFixture busFixture;
        QVERIFY(busFixture.start());

        const QString serverConnName = QStringLiteral("power-policy-portal-server");
        const QString clientConnName = QStringLiteral("power-policy-portal-client");
        QDBusConnection serverBus = QDBusConnection::connectToBus(busFixture.address(), serverConnName);
        QDBusConnection clientBus = QDBusConnection::connectToBus(busFixture.address(), clientConnName);
        auto cleanupConns = qScopeGuard([&]() {
            QDBusConnection::disconnectFromBus(clientConnName);
            QDBusConnection::disconnectFromBus(serverConnName);
        });
        QVERIFY(serverBus.isConnected());
        QVERIFY(clientBus.isConnected());

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QList<bool> dpmsCalls;
        PhosphorShellApp::IdleController idle(dir.filePath(QStringLiteral("idle.json")), makeDpmsBackend(&dpmsCalls));
        const QString portalService = QStringLiteral("org.phosphor.test.InhibitPower");
        PhosphorShellApp::IdleHolds idleHolds(&idle, serverBus);
        PhosphorShellApp::InhibitPortal portal(serverBus, portalService, &idleHolds);
        QVERIFY(portal.registerPortal());

        RecordedSystemBackend sys;
        PhosphorShellApp::PowerPolicyController policy(dir.filePath(QStringLiteral("power-policy.json")), sys.make(),
                                                       &idle, &portal);

        // Acquire InhibitSuspend via D-Bus portal.
        const QString suspendHandle = QStringLiteral("/org/phosphor/test/req/suspend1");
        QDBusMessage inhibitSuspend = QDBusMessage::createMethodCall(
            portalService, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface), QStringLiteral("Inhibit"));
        inhibitSuspend << QVariant::fromValue(QDBusObjectPath(suspendHandle)) << QStringLiteral("org.example.Backup")
                       << QString() << static_cast<uint>(PhosphorShellApp::InhibitPortal::InhibitSuspend)
                       << QVariantMap{{QStringLiteral("reason"), QStringLiteral("Backup running")}};
        const QDBusMessage reply = callAsync(clientBus, inhibitSuspend);
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        QTRY_VERIFY(portal.isSuspendInhibited());
        QVERIFY(idle.isSuspendInhibited());
        QVERIFY(!idle.isInhibited());

        // Reaching stage 4 runs dim/lock/dpms, but suppresses auto-suspend.
        QSignalSpy lockSpy(&idle, &PhosphorShellApp::IdleController::lockRequested);
        idle.handleStageReached(4);
        QVERIFY(idle.isDimmed());
        QCOMPARE(lockSpy.count(), 1);
        QVERIFY(idle.isDpmsOff());
        QCOMPARE(sys.suspendCalls, 0);

        // Release InhibitSuspend while still idle -> deferred suspend fires immediately.
        QDBusMessage closeSuspend = QDBusMessage::createMethodCall(
            portalService, suspendHandle, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kRequestInterface),
            QStringLiteral("Close"));
        QCOMPARE(callAsync(clientBus, closeSuspend).type(), QDBusMessage::ReplyMessage);
        QTRY_VERIFY(!portal.isSuspendInhibited());
        QVERIFY(!idle.isSuspendInhibited());
        QCOMPARE(sys.suspendCalls, 1);

        // User activity clears any deferred suspend so releasing InhibitSuspend later does NOT suspend.
        idle.handleResumed();
        QVERIFY(!idle.isDimmed());
        QVERIFY(!idle.isDpmsOff());
        QCOMPARE(sys.dimCalls, (QList<bool>{true, false}));
        QCOMPARE(dpmsCalls, (QList<bool>{false, true}));

        const QString suspendHandle2 = QStringLiteral("/org/phosphor/test/req/suspend2");
        QDBusMessage inhibitSuspend2 = QDBusMessage::createMethodCall(
            portalService, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface), QStringLiteral("Inhibit"));
        inhibitSuspend2 << QVariant::fromValue(QDBusObjectPath(suspendHandle2)) << QStringLiteral("org.example.Backup")
                        << QString() << static_cast<uint>(PhosphorShellApp::InhibitPortal::InhibitSuspend)
                        << QVariantMap{{QStringLiteral("reason"), QStringLiteral("Backup running")}};
        QCOMPARE(callAsync(clientBus, inhibitSuspend2).type(), QDBusMessage::ReplyMessage);
        QTRY_VERIFY(portal.isSuspendInhibited());
        idle.handleStageReached(4);
        QCOMPARE(sys.suspendCalls, 1);

        idle.handleResumed();
        QDBusMessage closeSuspend2 = QDBusMessage::createMethodCall(
            portalService, suspendHandle2, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kRequestInterface),
            QStringLiteral("Close"));
        QCOMPARE(callAsync(clientBus, closeSuspend2).type(), QDBusMessage::ReplyMessage);
        QTRY_VERIFY(!portal.isSuspendInhibited());
        QCOMPARE(sys.suspendCalls, 1);

        // Acquire InhibitIdle -> IdleController is fully inhibited, so no stages fire.
        const QString idleHandle = QStringLiteral("/org/phosphor/test/req/idle1");
        QDBusMessage inhibitIdle = QDBusMessage::createMethodCall(
            portalService, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface), QStringLiteral("Inhibit"));
        inhibitIdle << QVariant::fromValue(QDBusObjectPath(idleHandle)) << QStringLiteral("org.example.Player")
                    << QString() << static_cast<uint>(PhosphorShellApp::InhibitPortal::InhibitIdle)
                    << QVariantMap{{QStringLiteral("reason"), QStringLiteral("Video playback")}};
        QCOMPARE(callAsync(clientBus, inhibitIdle).type(), QDBusMessage::ReplyMessage);
        QTRY_VERIFY(portal.isIdleInhibited());
        QVERIFY(idle.isInhibited());
        QVERIFY(idle.isSuspendInhibited());

        idle.handleStageReached(4);
        QCOMPARE(sys.suspendCalls, 1);
        QVERIFY(!idle.isDimmed());
        QVERIFY(!idle.isDpmsOff());

        portal.unregisterPortal();
    }

    void criticalBatteryDischargeCycleWarningsGraceAndHysteresis()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        RecordedSystemBackend sys;
        PhosphorShellApp::PowerPolicyController policy(dir.filePath(QStringLiteral("power-policy.json")), sys.make());
        policy.setCriticalGraceDelayMsForTesting(60);

        QSignalSpy lowSpy(&policy, &PhosphorShellApp::PowerPolicyController::lowBatteryWarned);
        QSignalSpy critSpy(&policy, &PhosphorShellApp::PowerPolicyController::criticalBatteryWarned);
        QSignalSpy cancelSpy(&policy, &PhosphorShellApp::PowerPolicyController::criticalCountdownCancelled);
        QSignalSpy actionSpy(&policy, &PhosphorShellApp::PowerPolicyController::criticalActionTriggered);

        // Normal discharge above low threshold -> no warnings.
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 50.0});
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 16.0});
        QCOMPARE(lowSpy.count(), 0);
        QVERIFY(sys.notifications.isEmpty());

        // Cross low threshold (<= 15%) -> single low warning.
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 15.0});
        QCOMPARE(lowSpy.count(), 1);
        QCOMPARE(sys.notifications.size(), 1);
        QCOMPARE(sys.notifications.last().urgency, 1);
        QCOMPARE(sys.notifications.last().icon, QStringLiteral("battery-low"));

        // Fluctuations below threshold + hysteresis (15 -> 14 -> 17 -> 13) do not spam.
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 14.0});
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 17.0});
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 13.0});
        QCOMPARE(lowSpy.count(), 1);
        QCOMPARE(sys.notifications.size(), 1);

        // Recovery above low + hysteresis (15 + 3 = 18%) resets the low latch.
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 18.0});
        QVERIFY(!policy.isLowWarningSent());
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 15.0});
        QCOMPARE(lowSpy.count(), 2);

        // Cross critical threshold (<= 5%) -> critical warning + grace countdown started.
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 5.0});
        QCOMPARE(critSpy.count(), 1);
        QVERIFY(policy.isCriticalGraceActive());
        QCOMPARE(sys.notifications.last().urgency, 2);
        QCOMPARE(sys.notifications.last().icon, QStringLiteral("battery-caution"));
        QCOMPARE(sys.suspendCalls, 0);

        // Fluctuating critical readings do not duplicate warning or restart timer.
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 4.0});
        QCOMPARE(critSpy.count(), 1);
        QVERIFY(policy.isCriticalGraceActive());

        // Plugging in AC during the grace countdown cancels it immediately and prevents suspend.
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = false, .discharging = false, .percentage = 4.0});
        QVERIFY(!policy.isCriticalGraceActive());
        QCOMPARE(cancelSpy.count(), 1);
        QVERIFY(!policy.isLowWarningSent());
        QVERIFY(!policy.isCriticalWarningSent());
        QVERIFY(!sys.dismissedNotifications.isEmpty());
        QTest::qWait(100);
        QCOMPARE(sys.suspendCalls, 0);
        QCOMPARE(actionSpy.count(), 0);

        // Next discharge cycle straight to 4% sends critical warning (no separate low warning)
        // and suspends once grace expires.
        const int lowBefore = lowSpy.count();
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 4.0});
        QCOMPARE(lowSpy.count(), lowBefore);
        QCOMPARE(critSpy.count(), 2);
        QVERIFY(policy.isCriticalGraceActive());

        QTRY_COMPARE_WITH_TIMEOUT(sys.suspendCalls, 1, 1000);
        QVERIFY(!policy.isCriticalGraceActive());
        QCOMPARE(actionSpy.count(), 1);
        QCOMPARE(actionSpy.at(0).at(0).value<PhosphorShellApp::PowerPolicyController::CriticalAction>(),
                 PhosphorShellApp::PowerPolicyController::CriticalAction::Suspend);

        // Further discharging readings in the same cycle do not re-trigger suspend.
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 3.0});
        QVERIFY(!policy.isCriticalGraceActive());
        QTest::qWait(100);
        QCOMPARE(sys.suspendCalls, 1);
    }

    // The popup of the warning stays until the user acts, so it goes with its countdown.
    void aCanceledCountdownTakesItsWarning_data()
    {
        QTest::addColumn<bool>("discharging");
        QTest::addColumn<double>("percentage");
        QTest::addColumn<int>("lowWarnings");
        QTest::newRow("charges") << false << 4.0 << 0;
        QTest::newRow("above critical") << true << 6.0 << 1;
        QTest::newRow("above critical and hysteresis") << true << 9.0 << 1;
    }
    void aCanceledCountdownTakesItsWarning()
    {
        QFETCH(bool, discharging);
        QFETCH(double, percentage);
        QFETCH(int, lowWarnings);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        RecordedSystemBackend sys;
        PhosphorShellApp::PowerPolicyController policy(dir.filePath(QStringLiteral("power-policy.json")), sys.make());
        policy.setCriticalGraceDelayMsForTesting(60000);
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 4.0});
        QVERIFY(policy.isCriticalGraceActive());
        QCOMPARE(sys.notifications.size(), 1);
        QVERIFY(sys.dismissedNotifications.isEmpty());

        policy.applyBatterySnapshot(
            {.hasBattery = true, .onBattery = true, .discharging = discharging, .percentage = percentage});
        QVERIFY(!policy.isCriticalGraceActive());
        QCOMPARE(sys.notifications.size(), 1 + lowWarnings);
        QCOMPARE(sys.notifications.last().urgency, lowWarnings > 0 ? 1 : 2);
        // The low warning takes the place of the critical one.
        QCOMPARE(sys.dismissedNotifications.size(), 1 - lowWarnings);
        QCOMPARE(sys.notifications.last().replacesId, lowWarnings > 0 ? sys.notifications.first().id : 0u);

        // The next countdown has a warning of its own.
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 4.0});
        QVERIFY(policy.isCriticalGraceActive());
        QCOMPARE(sys.notifications.size(), 2 + lowWarnings);
        QCOMPARE(sys.notifications.last().urgency, 2);
        // It is a new notification, because an update can come with no popup.
        QCOMPARE(sys.notifications.last().replacesId, 0u);
        QCOMPARE(sys.dismissedNotifications.size(), 1);
    }
    void theWarningNamesTheActionThatComes()
    {
        using Policy = PhosphorShellApp::PowerPolicyController;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        RecordedSystemBackend sys;
        sys.hibernateSupported = true;
        Policy policy(dir.filePath(QStringLiteral("power-policy.json")), sys.make());
        policy.setCriticalAction(Policy::CriticalAction::Hibernate);
        policy.setCriticalGraceDelayMsForTesting(400);
        QSignalSpy cancelSpy(&policy, &Policy::criticalCountdownCancelled);
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 4.0});
        QVERIFY(sys.notifications.last().body.contains(QStringLiteral("hibernates in")));
        // The countdown goes on, and the new warning names the time that is left.
        policy.setCriticalAction(Policy::CriticalAction::Suspend);
        QCOMPARE(sys.notifications.size(), 2);
        QVERIFY(sys.notifications.last().body.contains(QStringLiteral("suspends in 1 second.")));
        QCOMPARE(cancelSpy.count(), 0);
        QVERIFY(policy.isCriticalGraceActive());
        QTRY_COMPARE_WITH_TIMEOUT(sys.suspendCalls, 1, 2000);
        QCOMPARE(sys.hibernateCalls, 0);
        QCOMPARE(sys.notifications.size(), 2);
    }
    void theWarningFollowsTheCriticalAction()
    {
        using Policy = PhosphorShellApp::PowerPolicyController;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        RecordedSystemBackend sys;
        Policy policy(dir.filePath(QStringLiteral("power-policy.json")), sys.make());
        policy.setCriticalGraceDelayMsForTesting(60000);
        const Policy::BatterySnapshot critical{.hasBattery = true,
                                               .onBattery = true,
                                               .discharging = true,
                                               .percentage = 4.0};
        policy.applyBatterySnapshot(critical);
        QVERIFY(sys.notifications.last().body.contains(QStringLiteral("suspends")));
        policy.setCriticalAction(Policy::CriticalAction::Ignore);
        policy.applyBatterySnapshot(critical);
        QVERIFY(!policy.isCriticalGraceActive());
        QCOMPARE(sys.notifications.size(), 2);
        QVERIFY(sys.notifications.last().body.contains(QStringLiteral("Connect power now")));
        policy.setCriticalAction(Policy::CriticalAction::Suspend);
        policy.applyBatterySnapshot(critical);
        QVERIFY(policy.isCriticalGraceActive());
        QCOMPARE(sys.notifications.size(), 3);
        QVERIFY(sys.notifications.last().body.contains(QStringLiteral("suspends")));
        policy.applyBatterySnapshot(critical);
        QCOMPARE(sys.notifications.size(), 3);
    }

    void aFailedSuspendReplacesTheWarningOnce()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        RecordedSystemBackend sys;
        sys.suspendResult = false;
        PhosphorShellApp::PowerPolicyController policy(dir.filePath(QStringLiteral("power-policy.json")), sys.make());
        policy.setCriticalGraceDelayMsForTesting(0);
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 4.0});
        QCOMPARE(sys.suspendCalls, 1);
        QCOMPARE(sys.notifications.size(), 2);
        QVERIFY(sys.notifications.last().body.contains(QStringLiteral("Connect power now")));
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 3.0});
        QCOMPARE(sys.suspendCalls, 1);
        QCOMPARE(sys.notifications.size(), 2);
    }

    // The sleep can fail after the battery rose above critical. The next critical battery tries again.
    void aLateFailureDoesNotStopTheNextCountdown()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        RecordedSystemBackend sys;
        PhosphorShellApp::PowerPolicyController policy(dir.filePath(QStringLiteral("power-policy.json")), sys.make());
        policy.setCriticalGraceDelayMsForTesting(60000);
        const auto discharge = [&policy](double percentage) {
            policy.applyBatterySnapshot(
                {.hasBattery = true, .onBattery = true, .discharging = true, .percentage = percentage});
        };
        discharge(4.0);
        discharge(6.0);
        QVERIFY(!policy.isCriticalWarningSent());
        sys.suspendResult = false;
        QVERIFY(!policy.triggerCriticalPowerActionNow());
        const auto warned = sys.notifications.size();
        discharge(9.0);
        QCOMPARE(sys.notifications.size(), warned);
        discharge(4.0);
        QVERIFY(policy.isCriticalGraceActive());
        QCOMPARE(sys.notifications.last().urgency, 2);
    }

    void criticalBatteryHibernateAndFallbackToSuspend()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        RecordedSystemBackend sys;
        sys.hibernateSupported = true;
        PhosphorShellApp::PowerPolicyController policy(dir.filePath(QStringLiteral("power-policy.json")), sys.make());
        policy.setCriticalAction(PhosphorShellApp::PowerPolicyController::CriticalAction::Hibernate);
        policy.setCriticalGraceDelayMsForTesting(30);

        QSignalSpy actionSpy(&policy, &PhosphorShellApp::PowerPolicyController::criticalActionTriggered);

        // When hibernate is supported, critical battery triggers hibernate.
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 4.0});
        QTRY_COMPARE_WITH_TIMEOUT(sys.hibernateCalls, 1, 1000);
        QCOMPARE(sys.suspendCalls, 0);
        QCOMPARE(actionSpy.count(), 1);
        QCOMPARE(actionSpy.at(0).at(0).value<PhosphorShellApp::PowerPolicyController::CriticalAction>(),
                 PhosphorShellApp::PowerPolicyController::CriticalAction::Hibernate);

        // Reset via AC, then make hibernate unsupported -> falls back to suspend.
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = false, .discharging = false, .percentage = 20.0});
        sys.hibernateSupported = false;
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 4.0});
        QTRY_COMPARE_WITH_TIMEOUT(sys.suspendCalls, 1, 1000);
        QCOMPARE(sys.hibernateCalls, 1);
        QCOMPARE(actionSpy.count(), 2);
        QCOMPARE(actionSpy.at(1).at(0).value<PhosphorShellApp::PowerPolicyController::CriticalAction>(),
                 PhosphorShellApp::PowerPolicyController::CriticalAction::Suspend);

        // CriticalAction::Ignore warns but never starts grace timer or triggers sleep.
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = false, .discharging = false, .percentage = 20.0});
        policy.setCriticalAction(PhosphorShellApp::PowerPolicyController::CriticalAction::Ignore);
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 3.0});
        QVERIFY(!policy.isCriticalGraceActive());
        QTest::qWait(80);
        QCOMPARE(sys.suspendCalls, 1);
        QCOMPARE(sys.hibernateCalls, 1);
    }

    void criticalBatterySuspendInhibitPolicy()
    {
        PrivateBusFixture busFixture;
        QVERIFY(busFixture.start());

        const QString serverConnName = QStringLiteral("power-policy-crit-server");
        const QString clientConnName = QStringLiteral("power-policy-crit-client");
        QDBusConnection serverBus = QDBusConnection::connectToBus(busFixture.address(), serverConnName);
        QDBusConnection clientBus = QDBusConnection::connectToBus(busFixture.address(), clientConnName);
        auto cleanupConns = qScopeGuard([&]() {
            QDBusConnection::disconnectFromBus(clientConnName);
            QDBusConnection::disconnectFromBus(serverConnName);
        });
        QVERIFY(serverBus.isConnected());
        QVERIFY(clientBus.isConnected());

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString portalService = QStringLiteral("org.phosphor.test.InhibitCrit");
        PhosphorShellApp::InhibitPortal portal(serverBus, portalService);
        QVERIFY(portal.registerPortal());

        RecordedSystemBackend sys;
        PhosphorShellApp::PowerPolicyController policy(dir.filePath(QStringLiteral("power-policy.json")), sys.make(),
                                                       nullptr, &portal);
        policy.setCriticalGraceDelayMsForTesting(30);

        // Hold InhibitSuspend on portal.
        QDBusMessage msg = QDBusMessage::createMethodCall(
            portalService, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface), QStringLiteral("Inhibit"));
        msg << QVariant::fromValue(QDBusObjectPath(QStringLiteral("/org/phosphor/test/req/crit1")))
            << QStringLiteral("org.example.Task") << QString()
            << static_cast<uint>(PhosphorShellApp::InhibitPortal::InhibitSuspend) << QVariantMap{};
        QCOMPARE(callAsync(clientBus, msg).type(), QDBusMessage::ReplyMessage);
        QTRY_VERIFY(portal.isSuspendInhibited());

        // Idle suspend is suppressed while InhibitSuspend is held.
        QVERIFY(!policy.requestIdleSuspend());
        QCOMPARE(sys.suspendCalls, 0);

        // Default overrideSuspendInhibitOnCritical == true: critical battery STILL suspends.
        QVERIFY(policy.overrideSuspendInhibitOnCritical());
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 4.0});
        QTRY_COMPARE_WITH_TIMEOUT(sys.suspendCalls, 1, 1000);

        // When overrideSuspendInhibitOnCritical == false, critical battery respects the inhibitor.
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = false, .discharging = false, .percentage = 30.0});
        policy.setOverrideSuspendInhibitOnCritical(false);
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 4.0});
        QTest::qWait(80);
        QCOMPARE(sys.suspendCalls, 1);
        // No countdown runs, so the warning names none, and it comes once.
        QVERIFY(!policy.isCriticalGraceActive());
        const auto warned = sys.notifications.size();
        QVERIFY(sys.notifications.last().body.contains(QStringLiteral("Connect power now")));
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 3.0});
        QCOMPARE(sys.notifications.size(), warned);

        // The app that holds off the sleep comes after the start of the countdown.
        policy.setCriticalGraceDelayMsForTesting(200);
        policy.setOverrideSuspendInhibitOnCritical(true);
        QVERIFY(policy.isCriticalGraceActive());
        QCOMPARE(sys.notifications.size(), warned + 1);
        QVERIFY(sys.notifications.last().body.contains(QStringLiteral("suspends")));
        policy.setOverrideSuspendInhibitOnCritical(false);
        QTRY_COMPARE_WITH_TIMEOUT(sys.notifications.size(), warned + 2, 2000);
        QVERIFY(sys.notifications.last().body.contains(QStringLiteral("Connect power now")));
        QCOMPARE(sys.suspendCalls, 1);

        // The app ends. The countdown starts with no new reading of the battery.
        portal.unregisterPortal();
        QVERIFY(!portal.isSuspendInhibited());
        QVERIFY(policy.isCriticalGraceActive());
        QCOMPARE(sys.notifications.size(), warned + 3);
        QVERIFY(sys.notifications.last().body.contains(QStringLiteral("suspends")));
        QTRY_COMPARE_WITH_TIMEOUT(sys.suspendCalls, 2, 2000);
    }

    void desktopNoBatteryAndUPowerWarningLevels()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        PhosphorShellApp::IdleController idle(dir.filePath(QStringLiteral("idle.json")), makeDpmsBackend());
        RecordedSystemBackend sys;
        PhosphorShellApp::PowerPolicyController policy(dir.filePath(QStringLiteral("power-policy.json")), sys.make(),
                                                       &idle);
        policy.setCriticalGraceDelayMsForTesting(20);

        // Desktop with no battery is a complete no-op even with bogus flags/percentage.
        policy.applyBatterySnapshot({
            .hasBattery = false,
            .onBattery = true,
            .discharging = true,
            .percentage = 1.0,
            .warningLevel = PhosphorShellApp::PowerPolicyController::BatteryWarningLevel::Action,
        });
        QVERIFY(!policy.hasBattery());
        QVERIFY(!policy.isOnBattery());
        QVERIFY(!idle.isOnBattery());
        QVERIFY(!policy.isCriticalGraceActive());
        QVERIFY(sys.notifications.isEmpty());
        QTest::qWait(60);
        QCOMPARE(sys.suspendCalls, 0);

        // UPower WarningLevel::Low triggers low warning even if percentage is above numeric threshold.
        policy.applyBatterySnapshot({
            .hasBattery = true,
            .onBattery = true,
            .discharging = true,
            .percentage = 22.0,
            .warningLevel = PhosphorShellApp::PowerPolicyController::BatteryWarningLevel::Low,
        });
        QCOMPARE(sys.notifications.size(), 1);
        QCOMPARE(sys.notifications.last().urgency, 1);

        // UPower WarningLevel::Critical triggers critical warning and suspend even above 5%.
        policy.applyBatterySnapshot({
            .hasBattery = true,
            .onBattery = true,
            .discharging = true,
            .percentage = 9.0,
            .warningLevel = PhosphorShellApp::PowerPolicyController::BatteryWarningLevel::Critical,
        });
        QCOMPARE(sys.notifications.size(), 2);
        QCOMPARE(sys.notifications.last().urgency, 2);
        QTRY_COMPARE_WITH_TIMEOUT(sys.suspendCalls, 1, 1000);
    }

    void configPersistenceAndThresholdInvariants()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString cfgPath = dir.filePath(QStringLiteral("power-policy.json"));
        RecordedSystemBackend sys;

        {
            PhosphorShellApp::PowerPolicyController policy(cfgPath, sys.make());
            // The span of the shared table itself, not a copy of it.
            QCOMPARE(policy.config().rules().data(), PhosphorShellApp::PowerPolicySettings::Rules.data());
            QCOMPARE(policy.config().rules().size(), PhosphorShellApp::PowerPolicySettings::Rules.size());
            QCOMPARE(policy.lowBatteryThresholdPct(), 15);
            QCOMPARE(policy.criticalBatteryThresholdPct(), 5);
            QCOMPARE(policy.criticalGraceSec(), 30);
            QCOMPARE(policy.criticalAction(), PhosphorShellApp::PowerPolicyController::CriticalAction::Suspend);
            QCOMPARE(policy.overrideSuspendInhibitOnCritical(), true);

            policy.setLowBatteryThresholdPct(20);
            policy.setCriticalBatteryThresholdPct(8);
            policy.setCriticalGraceSec(45);
            policy.setCriticalAction(PhosphorShellApp::PowerPolicyController::CriticalAction::Hibernate);
            policy.setOverrideSuspendInhibitOnCritical(false);

            // Lowering low threshold below critical clamps critical to low - 1.
            policy.setLowBatteryThresholdPct(6);
            QCOMPARE(policy.lowBatteryThresholdPct(), 6);
            QCOMPARE(policy.criticalBatteryThresholdPct(), 5);
        }

        PhosphorShellApp::PowerPolicyController reloaded(cfgPath, sys.make());
        QCOMPARE(reloaded.lowBatteryThresholdPct(), 6);
        QCOMPARE(reloaded.criticalBatteryThresholdPct(), 5);
        QCOMPARE(reloaded.criticalGraceSec(), 45);
        QCOMPARE(reloaded.criticalAction(), PhosphorShellApp::PowerPolicyController::CriticalAction::Hibernate);
        QCOMPARE(reloaded.overrideSuspendInhibitOnCritical(), false);

        // Policy updates sync active warning/grace state and emit batteryStateChanged().
        reloaded.setCriticalAction(PhosphorShellApp::PowerPolicyController::CriticalAction::Suspend);
        reloaded.setCriticalGraceSec(1);
        reloaded.setCriticalGraceDelayMsForTesting(500);
        reloaded.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 4.0});
        QVERIFY(reloaded.isCriticalGraceActive());
        QVERIFY(sys.notifications.last().body.contains(QStringLiteral("1 second.")));

        // Reloading config with criticalAction="ignore" cancels active grace and dismisses the notification.
        {
            QFile f(cfgPath);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(R"({"lowBatteryThresholdPct": 15, "criticalBatteryThresholdPct": 5, "criticalAction": "ignore"})");
        }
        QSignalSpy cancelSpy(&reloaded, &PhosphorShellApp::PowerPolicyController::criticalCountdownCancelled);
        const int dismissedBefore = sys.dismissedNotifications.size();
        reloaded.config().load();
        QVERIFY(!reloaded.isCriticalGraceActive());
        QCOMPARE(cancelSpy.count(), 1);
        QVERIFY(sys.dismissedNotifications.size() > dismissedBefore);

        // Raising lowBatteryThresholdPct while discharging triggers warning and emits batteryStateChanged().
        reloaded.applyBatterySnapshot(
            {.hasBattery = true, .onBattery = false, .discharging = false, .percentage = 25.0});
        reloaded.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 25.0});
        QVERIFY(!reloaded.isLowWarningSent());
        QSignalSpy stateSpy(&reloaded, &PhosphorShellApp::PowerPolicyController::batteryStateChanged);
        reloaded.setLowBatteryThresholdPct(30);
        QVERIFY(reloaded.isLowWarningSent());
        QCOMPARE(stateSpy.count(), 1);
    }

    void prepareForSleepCancelsGraceAndResetsPostWakeCriticalAction()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        RecordedSystemBackend sys;
        PhosphorShellApp::PowerPolicyController policy(dir.filePath(QStringLiteral("power-policy.json")), sys.make());
        policy.setCriticalGraceDelayMsForTesting(60);

        QSignalSpy cancelSpy(&policy, &PhosphorShellApp::PowerPolicyController::criticalCountdownCancelled);
        QSignalSpy stateSpy(&policy, &PhosphorShellApp::PowerPolicyController::batteryStateChanged);

        // Enter critical battery countdown, then PrepareForSleep(true) arrives (e.g., lid close).
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 4.0});
        QVERIFY(policy.isCriticalGraceActive());
        policy.handlePrepareForSleep(true);
        QVERIFY(!policy.isCriticalGraceActive());
        QCOMPARE(cancelSpy.count(), 1);
        QTest::qWait(100);
        QCOMPARE(sys.suspendCalls, 0);

        // Wake up (PrepareForSleep(false)) clears critical latches without acting on stale pre-sleep data.
        const int stateBeforeWake = stateSpy.count();
        policy.handlePrepareForSleep(false);
        QVERIFY(!policy.isCriticalWarningSent());
        QVERIFY(!policy.isCriticalGraceActive());
        QCOMPARE(stateSpy.count(), stateBeforeWake + 1);
        QCOMPARE(sys.dismissedNotifications.size(), 1);
        QCOMPARE(sys.suspendCalls, 0);

        // PrepareForSleep(false) arriving when PrepareForSleep(true) was missed still cancels stale grace timer.
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 3.0});
        QVERIFY(policy.isCriticalGraceActive());
        policy.handlePrepareForSleep(false);
        QVERIFY(!policy.isCriticalGraceActive());
        QTest::qWait(100);
        QCOMPARE(sys.suspendCalls, 0);

        // A fresh post-wake critical reading re-arms a full grace countdown and suspends when it expires.
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 3.0});
        QVERIFY(policy.isCriticalGraceActive());
        QTRY_COMPARE_WITH_TIMEOUT(sys.suspendCalls, 1, 1000);

        // Another sleep/wake cycle resets m_criticalActionTaken so post-wake critical battery suspends again,
        // while waking onto AC does NOT sleep-loop.
        policy.handlePrepareForSleep(false);
        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = false, .discharging = false, .percentage = 3.0});
        QVERIFY(!policy.isCriticalGraceActive());
        QTest::qWait(100);
        QCOMPARE(sys.suspendCalls, 1);

        policy.applyBatterySnapshot({.hasBattery = true, .onBattery = true, .discharging = true, .percentage = 3.0});
        QTRY_COMPARE_WITH_TIMEOUT(sys.suspendCalls, 2, 1000);
    }

    void privateDbusUPowerAndLogindIntegration()
    {
        PrivateBusFixture busFixture;
        QVERIFY(busFixture.start());

        const QString mockConnName = QStringLiteral("power-policy-dbus-mock");
        const QString clientConnName = QStringLiteral("power-policy-dbus-client");
        QDBusConnection mockBus = QDBusConnection::connectToBus(busFixture.address(), mockConnName);
        QDBusConnection clientBus = QDBusConnection::connectToBus(busFixture.address(), clientConnName);
        auto cleanupConns = qScopeGuard([&]() {
            QDBusConnection::disconnectFromBus(clientConnName);
            QDBusConnection::disconnectFromBus(mockConnName);
        });
        QVERIFY(mockBus.isConnected());
        QVERIFY(clientBus.isConnected());

        const QString upowerService = QStringLiteral("org.phosphor.test.UPower");
        const QString logindService = QStringLiteral("org.phosphor.test.Logind");
        const QString displayPath = QStringLiteral("/org/freedesktop/UPower/devices/DisplayDevice");

        QVERIFY(mockBus.registerService(upowerService));
        QVERIFY(mockBus.registerService(logindService));

        FakeUPowerRoot fakeUPower(mockBus, displayPath);
        FakeUPowerDisplayDevice fakeDisplay(mockBus, displayPath);
        FakeLogindManager fakeLogind(mockBus);

        QVERIFY(mockBus.registerVirtualObject(QStringLiteral("/org/freedesktop/UPower"), &fakeUPower,
                                              QDBusConnection::SingleNode));
        QVERIFY(mockBus.registerVirtualObject(displayPath, &fakeDisplay, QDBusConnection::SingleNode));
        QVERIFY(mockBus.registerVirtualObject(QStringLiteral("/org/freedesktop/login1"), &fakeLogind,
                                              QDBusConnection::SingleNode));

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        PhosphorShellApp::IdleController idle(dir.filePath(QStringLiteral("idle.json")), makeDpmsBackend());
        PhosphorServiceNotifications::NotificationServer notifServer(clientBus,
                                                                     QStringLiteral("org.phosphor.test.Notify"));
        PhosphorShellApp::NotificationController notifications(&notifServer);

        // Empty sysfsRoot keeps BrightnessHost isolated from host /sys in tests.
        PhosphorShellApp::PowerPolicyController policy(dir.filePath(QStringLiteral("power-policy.json")), clientBus,
                                                       upowerService, logindService, &idle, nullptr, &notifications);
        policy.setCriticalGraceDelayMsForTesting(30);

        // Wait for UPower initial enumeration (battery present, on AC).
        QTRY_VERIFY_WITH_TIMEOUT(policy.hasBattery(), 2000);
        QVERIFY(!policy.isOnBattery());
        QVERIFY(!idle.isOnBattery());
        QVERIFY(policy.batterySnapshot().charging);
        QTRY_COMPARE(policy.batterySnapshot().secondsToFull, 1800);
        QCOMPARE(policy.batterySnapshot().secondsToEmpty, 0);

        // Live UPower OnBattery + Discharging switches IdleController to battery profile immediately.
        fakeUPower.setOnBattery(true);
        fakeDisplay.update(45.0, PhosphorServiceUPower::UPowerDevice::Discharging);
        QTRY_VERIFY_WITH_TIMEOUT(idle.isOnBattery(), 2000);
        QCOMPARE(idle.stages()[3].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 600000);

        // Live UPower WarningLevel::Low triggers low battery notification even above numeric threshold.
        QSignalSpy lowSpy(&policy, &PhosphorShellApp::PowerPolicyController::lowBatteryWarned);
        fakeDisplay.update(30.0, PhosphorServiceUPower::UPowerDevice::Discharging, 3u);
        QTRY_COMPARE_WITH_TIMEOUT(lowSpy.count(), 1, 2000);

        // Idle auto-suspend invokes real org.freedesktop.login1.Manager.Suspend(false).
        idle.handleStageReached(4);
        QTRY_COMPARE_WITH_TIMEOUT(fakeLogind.suspendInteractiveArgs.size(), 1, 2000);
        QCOMPARE(fakeLogind.suspendInteractiveArgs.first(), false);

        // Critical battery with Hibernate configured tries Hibernate(false) and falls back to
        // Suspend(false) asynchronously when logind returns an error.
        policy.setCriticalAction(PhosphorShellApp::PowerPolicyController::CriticalAction::Hibernate);
        fakeLogind.failNextHibernate = true;
        fakeDisplay.update(4.0, PhosphorServiceUPower::UPowerDevice::Discharging, 4u);
        QTRY_COMPARE_WITH_TIMEOUT(fakeLogind.hibernateInteractiveArgs.size(), 1, 2000);
        QCOMPARE(fakeLogind.hibernateInteractiveArgs.first(), false);
        QTRY_COMPARE_WITH_TIMEOUT(fakeLogind.suspendInteractiveArgs.size(), 2, 2000);
        QCOMPARE(fakeLogind.suspendInteractiveArgs.last(), false);
        QVERIFY(notifications.rowCount() >= 1);

        // D-Bus PrepareForSleep(false) refreshes UPower and re-arms post-wake critical action.
        policy.setCriticalAction(PhosphorShellApp::PowerPolicyController::CriticalAction::Suspend);
        fakeLogind.emitPrepareForSleep(false);
        QTRY_COMPARE_WITH_TIMEOUT(fakeLogind.suspendInteractiveArgs.size(), 3, 2000);

        // logind refuses the suspend: the warning names no countdown any more.
        const auto newestBody = [&notifications] {
            return notifications.data(notifications.index(0), notifications.roleNames().key("body")).toString();
        };
        QVERIFY(newestBody().contains(QStringLiteral("suspends")));
        fakeLogind.failNextSuspend = true;
        fakeLogind.emitPrepareForSleep(false);
        QTRY_COMPARE_WITH_TIMEOUT(fakeLogind.suspendInteractiveArgs.size(), 4, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(newestBody().contains(QStringLiteral("Connect power now")), 2000);

        // logind refuses an idle suspend while a countdown runs: its warning stays.
        policy.setCriticalGraceDelayMsForTesting(60000);
        fakeLogind.emitPrepareForSleep(false);
        QTRY_VERIFY_WITH_TIMEOUT(policy.isCriticalGraceActive(), 2000);
        QVERIFY(newestBody().contains(QStringLiteral("suspends")));
        const int warnings = notifications.rowCount();
        fakeLogind.failNextSuspend = true;
        QVERIFY(policy.requestIdleSuspend());
        QTRY_COMPARE_WITH_TIMEOUT(fakeLogind.suspendInteractiveArgs.size(), 5, 2000);
        QTest::qWait(100);
        QCOMPARE(notifications.rowCount(), warnings);
        QVERIFY(policy.isCriticalGraceActive());

        // logind says after the start of the countdown that the computer cannot hibernate.
        policy.setCriticalAction(PhosphorShellApp::PowerPolicyController::CriticalAction::Hibernate);
        fakeLogind.canHibernateReply = QStringLiteral("no");
        fakeLogind.holdCanHibernate = true;
        fakeLogind.emitPrepareForSleep(true);
        QTRY_VERIFY_WITH_TIMEOUT(!policy.isCriticalGraceActive(), 2000);
        fakeLogind.emitPrepareForSleep(false);
        QTRY_VERIFY_WITH_TIMEOUT(policy.isCriticalGraceActive() && fakeLogind.holdsCanHibernate(), 2000);
        QVERIFY(newestBody().contains(QStringLiteral("hibernates")));
        fakeLogind.answerCanHibernate();
        QTRY_VERIFY_WITH_TIMEOUT(newestBody().contains(QStringLiteral("suspends")), 2000);
        QVERIFY(policy.isCriticalGraceActive());
    }

    // A session that is a window of another one: the battery is not its business. The logind here is a fake one on a
    // bus of the test.
    void aWindowOfAnotherSessionLeavesTheComputerAlone()
    {
        using Policy = PhosphorShellApp::PowerPolicyController;
        PrivateBusFixture busFixture;
        QVERIFY(busFixture.start());
        const QString mockConnName = QStringLiteral("power-policy-nested-mock");
        const QString clientConnName = QStringLiteral("power-policy-nested-client");
        QDBusConnection mockBus = QDBusConnection::connectToBus(busFixture.address(), mockConnName);
        QDBusConnection clientBus = QDBusConnection::connectToBus(busFixture.address(), clientConnName);
        const auto cleanupConns = qScopeGuard([&]() {
            QDBusConnection::disconnectFromBus(clientConnName);
            QDBusConnection::disconnectFromBus(mockConnName);
        });
        const QString logindService = QStringLiteral("org.phosphor.test.Logind");
        QVERIFY(mockBus.registerService(logindService));
        FakeLogindManager fakeLogind(mockBus);
        QVERIFY(mockBus.registerVirtualObject(QStringLiteral("/org/freedesktop/login1"), &fakeLogind,
                                              QDBusConnection::SingleNode));
        const auto sleeps = [&clientBus, &logindService, &suspends = fakeLogind.suspendInteractiveArgs,
                             &hibernates = fakeLogind.hibernateInteractiveArgs] {
            // The bus keeps the order, so each earlier call arrived before this answer.
            const QDBusMessage call = QDBusMessage::createMethodCall(
                logindService, QStringLiteral("/org/freedesktop/login1"),
                QStringLiteral("org.freedesktop.login1.Manager"), QStringLiteral("CanSuspend"));
            return callAsync(clientBus, call).type() == QDBusMessage::ReplyMessage ? suspends.size() + hibernates.size()
                                                                                   : -1;
        };

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        PhosphorShellApp::IdleController idle(dir.filePath(QStringLiteral("idle.json")), makeDpmsBackend());
        PhosphorServiceNotifications::NotificationServer notifServer(clientBus,
                                                                     QStringLiteral("org.phosphor.test.Notify"));
        PhosphorShellApp::NotificationController notifications(&notifServer);
        Policy policy(dir.filePath(QStringLiteral("power-policy.json")), clientBus, QString(), logindService, &idle,
                      nullptr, &notifications);
        policy.setCriticalGraceDelayMsForTesting(20);
        const auto body = [&notifications] {
            return notifications.data(notifications.index(0), notifications.roleNames().key("body")).toString();
        };
        const Policy::BatterySnapshot critical{.hasBattery = true,
                                               .onBattery = true,
                                               .discharging = true,
                                               .percentage = 4.0};
        const Policy::BatterySnapshot full{.hasBattery = true, .percentage = 100.0};

        for (const auto action : {Policy::CriticalAction::Suspend, Policy::CriticalAction::Hibernate}) {
            policy.setCriticalAction(action);
            idle.setControlsComputer(false);
            policy.applyBatterySnapshot(critical);
            // The user still gets a warning, and it names no sleep.
            QVERIFY(policy.isCriticalWarningSent());
            QVERIFY2(body().contains(QStringLiteral("Connect power now")), qPrintable(body()));
            QVERIFY(!policy.isCriticalGraceActive());
            QVERIFY(!policy.triggerCriticalPowerActionNow());
            QVERIFY(!policy.requestIdleSuspend());
            QTest::qWait(60);
            QCOMPARE(sleeps(), 0);
            policy.applyBatterySnapshot(full);
        }

        // A countdown of a session that turns out to be a window ends, and its warning goes with it.
        policy.setCriticalGraceDelayMsForTesting(60000);
        idle.setControlsComputer(true);
        policy.applyBatterySnapshot(critical);
        QVERIFY(policy.isCriticalGraceActive());
        QVERIFY(body().contains(QStringLiteral("hibernates")));
        idle.setControlsComputer(false);
        QVERIFY(!policy.isCriticalGraceActive());
        QVERIFY2(body().contains(QStringLiteral("Connect power now")), qPrintable(body()));

        // Hibernate fails when the session is a window already. Suspend is not the next try.
        idle.setControlsComputer(true);
        fakeLogind.failNextHibernate = true;
        QVERIFY(policy.triggerCriticalPowerActionNow());
        idle.setControlsComputer(false);
        QTRY_COMPARE(fakeLogind.hibernateInteractiveArgs.size(), 1);
        QCOMPARE(sleeps(), 1);
        QTest::qWait(50);
        QCOMPARE(sleeps(), 1);
        // The session was only away for a moment, so the countdown starts again.
        idle.setControlsComputer(true);
        QVERIFY(policy.isCriticalGraceActive());
        policy.applyBatterySnapshot(full);

        // In a full session, the countdown lets the computer sleep.
        policy.setCriticalAction(Policy::CriticalAction::Suspend);
        policy.setCriticalGraceDelayMsForTesting(20);
        idle.setControlsComputer(true);
        policy.applyBatterySnapshot(critical);
        QTRY_COMPARE(fakeLogind.suspendInteractiveArgs.size(), 1);
    }

    // The computer sleeps over the end of do not disturb. The timer of the end
    // did not count that time, so the signal of logind must turn it off.
    void aResumeEndsDoNotDisturb()
    {
        PrivateBusFixture busFixture;
        QVERIFY(busFixture.start());
        const QString mockConnName = QStringLiteral("power-policy-resume-mock");
        const QString clientConnName = QStringLiteral("power-policy-resume-client");
        QDBusConnection mockBus = QDBusConnection::connectToBus(busFixture.address(), mockConnName);
        QDBusConnection clientBus = QDBusConnection::connectToBus(busFixture.address(), clientConnName);
        auto cleanupConns = qScopeGuard([&]() {
            QDBusConnection::disconnectFromBus(clientConnName);
            QDBusConnection::disconnectFromBus(mockConnName);
        });
        const QString logindService = QStringLiteral("org.phosphor.test.Logind");
        QVERIFY(mockBus.registerService(logindService));
        FakeLogindManager fakeLogind(mockBus);
        QVERIFY(mockBus.registerVirtualObject(QStringLiteral("/org/freedesktop/login1"), &fakeLogind,
                                              QDBusConnection::SingleNode));

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        PhosphorServiceNotifications::NotificationServer notifServer(clientBus,
                                                                     QStringLiteral("org.phosphor.test.Notify"));
        PhosphorShellApp::NotificationController notifications(&notifServer);
        QDateTime now(QDate(2026, 12, 23), QTime(22, 0), QTimeZone::UTC);
        notifications.setClock([&now] {
            return now;
        });
        PhosphorShellApp::PowerPolicyController policy(dir.filePath(QStringLiteral("power-policy.json")), clientBus,
                                                       QString(), logindService, nullptr, nullptr, &notifications);

        QVERIFY(notifications.setDoNotDisturbFor(60));
        QSignalSpy changed(&notifications, &PhosphorShellApp::NotificationController::doNotDisturbChanged);
        // Keep awake follows this one.
        QSignalSpy resumed(&policy, &PhosphorShellApp::PowerPolicyController::resumed);

        // The bus keeps the order of the messages of the fake, so each signal arrives before this answer.
        const auto signalsArrived = [&] {
            const QDBusMessage call = QDBusMessage::createMethodCall(
                logindService, QStringLiteral("/org/freedesktop/login1"),
                QStringLiteral("org.freedesktop.login1.Manager"), QStringLiteral("CanSuspend"));
            return callAsync(clientBus, call).type() == QDBusMessage::ReplyMessage;
        };
        // The subscription of the policy is on the bus now.
        QVERIFY(signalsArrived());

        // A resume before the end keeps it on.
        fakeLogind.emitPrepareForSleep(true);
        now = now.addSecs(30 * 60);
        fakeLogind.emitPrepareForSleep(false);
        QVERIFY(signalsArrived());
        QVERIFY(notifications.doNotDisturb());
        QCOMPARE(changed.count(), 0);

        QCOMPARE(resumed.count(), 1);

        fakeLogind.emitPrepareForSleep(true);
        now = now.addSecs(30 * 60);
        QVERIFY(signalsArrived());
        QCOMPARE(resumed.count(), 1);
        QVERIFY(notifications.doNotDisturb());
        fakeLogind.emitPrepareForSleep(false);
        QTRY_VERIFY_WITH_TIMEOUT(!notifications.doNotDisturb(), 2000);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(resumed.count(), 2);
    }
};

QTEST_MAIN(TestPowerPolicy)
#include "test_power_policy.moc"
