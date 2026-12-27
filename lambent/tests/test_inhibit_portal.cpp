// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// Unit tests for PhosphorShellApp::InhibitPortal and PortalDesktopHost over a
// private dbus-daemon. Covers Inhibit flags, IdleController cookies,
// ScreenSaver forwarding, and Request.Close ownership. Also covers
// CreateMonitor, Session lifecycle, StateChanged, QueryEndResponse, input
// validation, and coexistence with FileChooserPortal.

#include "FileChooserPortal.h"
#include "IdleController.h"
#include "IdleHolds.h"
#include "InhibitPortal.h"
#include "PortalDesktopHost.h"

#include <PhosphorPaths/SuiteDirectories.h>

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <memory>

namespace {

QVariantMap demarshalMap(const QVariant& raw)
{
    if (raw.metaType().id() == QMetaType::QVariantMap) {
        return raw.toMap();
    }
    if (raw.canConvert<QDBusArgument>()) {
        return qdbus_cast<QVariantMap>(raw.value<QDBusArgument>());
    }
    return {};
}

PhosphorShellApp::IdleController::PowerBackend noopPowerBackend()
{
    return PhosphorShellApp::IdleController::PowerBackend{
        .isAvailable =
            []() {
                return false;
            },
        .setAllPower =
            [](bool) {
                return false;
            },
        .setOutputPower =
            [](const QString&, bool) {
                return false;
            },
    };
}

class FakeScreenSaverObject final : public QDBusVirtualObject
{
public:
    explicit FakeScreenSaverObject(QDBusConnection connection)
        : QDBusVirtualObject(nullptr)
        , m_connection(std::move(connection))
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return QStringLiteral(
            "<interface name=\"org.freedesktop.ScreenSaver\">"
            "  <method name=\"Inhibit\">"
            "    <arg type=\"s\" name=\"application_name\" direction=\"in\"/>"
            "    <arg type=\"s\" name=\"reason_for_inhibit\" direction=\"in\"/>"
            "    <arg type=\"u\" name=\"cookie\" direction=\"out\"/>"
            "  </method>"
            "  <method name=\"UnInhibit\">"
            "    <arg type=\"u\" name=\"cookie\" direction=\"in\"/>"
            "  </method>"
            "</interface>");
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& connection) override
    {
        if (message.interface() != QLatin1String("org.freedesktop.ScreenSaver")) {
            return false;
        }
        if (message.member() == QLatin1String("Inhibit")) {
            const QVariantList args = message.arguments();
            inhibitCalls.append({args.value(0).toString(), args.value(1).toString()});
            const quint32 cookie = ++nextCookie;
            if (deferNextInhibitReply) {
                deferNextInhibitReply = false;
                QDBusMessage delayed = message;
                delayed.setDelayedReply(true);
                deferredInhibitMessage = delayed;
                deferredInhibitCookie = cookie;
                return true;
            }
            QDBusMessage reply = message.createReply();
            reply << cookie;
            connection.send(reply);
            return true;
        }
        if (message.member() == QLatin1String("UnInhibit")) {
            uninhibitCookies.append(message.arguments().value(0).toUInt());
            connection.send(message.createReply());
            return true;
        }
        return false;
    }

    void flushDeferredInhibitReply()
    {
        if (deferredInhibitCookie == 0u) {
            return;
        }
        QDBusMessage reply = deferredInhibitMessage.createReply();
        reply << deferredInhibitCookie;
        deferredInhibitCookie = 0u;
        m_connection.send(reply);
    }

    QList<QPair<QString, QString>> inhibitCalls;
    QList<quint32> uninhibitCookies;
    quint32 nextCookie = 100u;
    bool deferNextInhibitReply = false;
    QDBusMessage deferredInhibitMessage;
    quint32 deferredInhibitCookie = 0u;

private:
    QDBusConnection m_connection;
};

class SignalReceiver final : public QObject
{
    Q_OBJECT

public:
    explicit SignalReceiver(QObject* parent = nullptr)
        : QObject(parent)
    {
    }

    struct StateEvent
    {
        QString sessionHandle;
        QVariantMap state;
    };

    QList<StateEvent> stateEvents;
    int closedCount = 0;

public Q_SLOTS:
    void onStateChanged(const QDBusObjectPath& sessionHandle, const QVariantMap& state)
    {
        stateEvents.append(StateEvent{sessionHandle.path(), state});
    }

    void onSessionClosed()
    {
        ++closedCount;
    }
};

} // namespace

class TestInhibitPortal final : public QObject
{
    Q_OBJECT

private:
    QProcess m_daemon;
    QString m_address;
    std::unique_ptr<QTemporaryDir> m_tempDir;
    std::unique_ptr<QDBusConnection> m_service;
    std::unique_ptr<QDBusConnection> m_client;
    std::unique_ptr<QDBusConnection> m_otherClient;
    std::unique_ptr<PhosphorShellApp::IdleController> m_idle;
    std::unique_ptr<PhosphorShellApp::IdleHolds> m_holds;
    std::unique_ptr<PhosphorShellApp::InhibitPortal> m_portal;

    const QString m_serviceName = QStringLiteral("org.freedesktop.impl.portal.desktop.testinhibit");

    QDBusMessage callBlocking(QDBusConnection& conn, const QDBusMessage& msg)
    {
        QDBusPendingCall pending = conn.asyncCall(msg);
        QDBusPendingCallWatcher watcher(pending);
        QSignalSpy finished(&watcher, &QDBusPendingCallWatcher::finished);
        if (!watcher.isFinished()) {
            finished.wait(3000);
        }
        return pending.reply();
    }

    void roundTripBus(QDBusConnection& conn)
    {
        callBlocking(conn,
                     QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.DBus"),
                                                    QStringLiteral("/org/freedesktop/DBus"),
                                                    QStringLiteral("org.freedesktop.DBus"), QStringLiteral("GetId")));
    }

    [[nodiscard]] QStringList blockers() const
    {
        QStringList apps;
        const auto list = m_portal->logoutBlockers();
        for (const auto& app : list) {
            apps.append(app.appId);
        }
        return apps;
    }

    QDBusMessage callInhibit(QDBusConnection& conn, const QString& handlePath, const QString& appId,
                             const QString& window, quint32 flags, const QVariantMap& options = {})
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface), QStringLiteral("Inhibit"));
        msg << QVariant::fromValue(QDBusObjectPath(handlePath)) << appId << window << flags << options;
        return callBlocking(conn, msg);
    }

    QDBusMessage callCreateMonitor(QDBusConnection& conn, const QString& handlePath, const QString& sessionHandle,
                                   const QString& appId = QStringLiteral("org.example.App"),
                                   const QString& window = QStringLiteral("wayland:w1"))
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface), QStringLiteral("CreateMonitor"));
        msg << QVariant::fromValue(QDBusObjectPath(handlePath)) << QVariant::fromValue(QDBusObjectPath(sessionHandle))
            << appId << window;
        return callBlocking(conn, msg);
    }

    QDBusMessage callQueryEndResponse(QDBusConnection& conn, const QString& sessionHandle)
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface),
            QStringLiteral("QueryEndResponse"));
        msg << QVariant::fromValue(QDBusObjectPath(sessionHandle));
        return callBlocking(conn, msg);
    }

    QDBusMessage callRequestClose(QDBusConnection& conn, const QString& handlePath)
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            m_serviceName, handlePath, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kRequestInterface),
            QStringLiteral("Close"));
        return callBlocking(conn, msg);
    }

    QDBusMessage callSessionClose(QDBusConnection& conn, const QString& sessionHandle)
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            m_serviceName, sessionHandle, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kSessionInterface),
            QStringLiteral("Close"));
        return callBlocking(conn, msg);
    }

private Q_SLOTS:
    void initTestCase()
    {
        PhosphorPaths::setAppDirectoryName(QStringLiteral("lambent"));
        m_daemon.start(QStringLiteral(LAMBENT_DBUS_DAEMON),
                       {QStringLiteral("--config-file=" LAMBENT_TEST_BUS_CONFIG), QStringLiteral("--nofork"),
                        QStringLiteral("--print-address=1")});
        QVERIFY(m_daemon.waitForReadyRead());
        m_address = QString::fromUtf8(m_daemon.readLine()).trimmed();
        QVERIFY(!m_address.isEmpty());
    }

    void init()
    {
        m_tempDir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_tempDir->isValid());

        m_service = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("inhibit-service")));
        m_client = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("inhibit-client")));
        m_otherClient = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("inhibit-other-client")));
        QVERIFY(m_service->isConnected());
        QVERIFY(m_client->isConnected());
        QVERIFY(m_otherClient->isConnected());

        m_idle = std::make_unique<PhosphorShellApp::IdleController>(m_tempDir->filePath(QStringLiteral("idle.json")),
                                                                    noopPowerBackend());
        m_holds = std::make_unique<PhosphorShellApp::IdleHolds>(m_idle.get(), *m_service);
        m_portal = std::make_unique<PhosphorShellApp::InhibitPortal>(*m_service, m_serviceName, m_holds.get());
        QVERIFY(m_portal->registerPortal());
        QVERIFY(m_portal->isRegistered());
    }

    void cleanup()
    {
        m_portal.reset();
        m_holds.reset();
        m_idle.reset();
        m_otherClient.reset();
        m_client.reset();
        m_service.reset();
        QDBusConnection::disconnectFromBus(QStringLiteral("inhibit-other-client"));
        QDBusConnection::disconnectFromBus(QStringLiteral("inhibit-client"));
        QDBusConnection::disconnectFromBus(QStringLiteral("inhibit-service"));
        m_tempDir.reset();
    }

    void cleanupTestCase()
    {
        m_daemon.terminate();
        QVERIFY(m_daemon.waitForFinished());
    }

    void inhibitFlagsOverlappingAndIdleControllerRefcounting()
    {
        // Internal shell inhibitor cookie must stay independent of portal inhibits.
        const int shellCookie = m_idle->inhibit();
        QVERIFY(shellCookie != 0);
        QVERIFY(m_idle->isInhibited());
        QVERIFY(!m_portal->isIdleInhibited());

        QSignalSpy inhibitorsSpy(m_portal.get(), &PhosphorShellApp::InhibitPortal::inhibitorsChanged);

        const QString handle1 = QStringLiteral("/org/freedesktop/portal/desktop/request/c1/req1");
        const QDBusMessage r1 =
            callInhibit(*m_client, handle1, QStringLiteral("org.example.Player"), QStringLiteral("wayland:w1"),
                        PhosphorShellApp::InhibitPortal::InhibitIdle | PhosphorShellApp::InhibitPortal::InhibitSuspend,
                        QVariantMap{{QStringLiteral("reason"), QStringLiteral("Playing media")}});
        QCOMPARE(r1.type(), QDBusMessage::ReplyMessage);
        QVERIFY(m_portal->isIdleInhibited());
        QVERIFY(m_portal->isSuspendInhibited());
        QVERIFY(!m_portal->isLogoutInhibited());
        QVERIFY(!m_portal->isUserSwitchInhibited());
        QCOMPARE(m_portal->inhibitorCount(), 1);
        QCOMPARE(inhibitorsSpy.count(), 1);

        const QVariantList list1 = m_portal->activeInhibitors();
        QCOMPARE(list1.size(), 1);
        const QVariantMap entry1 = list1.first().toMap();
        QCOMPARE(entry1.value(QStringLiteral("handle")).toString(), handle1);
        QCOMPARE(entry1.value(QStringLiteral("appId")).toString(), QStringLiteral("org.example.Player"));
        QCOMPARE(entry1.value(QStringLiteral("reason")).toString(), QStringLiteral("Playing media"));
        QCOMPARE(entry1.value(QStringLiteral("idle")).toBool(), true);
        QCOMPARE(entry1.value(QStringLiteral("suspend")).toBool(), true);

        const QString handle2 = QStringLiteral("/org/freedesktop/portal/desktop/request/c2/req2");
        const QDBusMessage r2 = callInhibit(*m_otherClient, handle2, QStringLiteral("org.example.Editor"), QString(),
                                            PhosphorShellApp::InhibitPortal::InhibitLogout
                                                | PhosphorShellApp::InhibitPortal::InhibitUserSwitch
                                                | PhosphorShellApp::InhibitPortal::InhibitIdle,
                                            QVariantMap{{QStringLiteral("reason"), QStringLiteral("Saving document")}});
        QCOMPARE(r2.type(), QDBusMessage::ReplyMessage);
        QVERIFY(m_portal->isLogoutInhibited());
        QVERIFY(m_portal->isUserSwitchInhibited());
        QVERIFY(m_portal->isSuspendInhibited());
        QVERIFY(m_portal->isIdleInhibited());
        QCOMPARE(m_portal->inhibitorCount(), 2);

        // Another D-Bus peer cannot close Client 1's request handle.
        const QDBusMessage denied = callRequestClose(*m_otherClient, handle1);
        QCOMPARE(denied.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(denied.errorName(), QDBusError::errorString(QDBusError::AccessDenied));
        QCOMPARE(m_portal->inhibitorCount(), 2);

        // Client 1 closes its own request: Suspend drops, Idle stays held by Client 2.
        const QDBusMessage c1 = callRequestClose(*m_client, handle1);
        QCOMPARE(c1.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!m_portal->isSuspendInhibited());
        QVERIFY(m_portal->isIdleInhibited());
        QVERIFY(m_portal->isLogoutInhibited());
        QVERIFY(m_portal->isUserSwitchInhibited());
        QCOMPARE(m_portal->inhibitorCount(), 1);
        QVERIFY(m_idle->isInhibited());

        // Client 2 closes its own request: all portal flags clear, but internal shell cookie remains.
        const QDBusMessage c2 = callRequestClose(*m_otherClient, handle2);
        QCOMPARE(c2.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(m_portal->activeFlags(), 0u);
        QCOMPARE(m_portal->inhibitorCount(), 0);
        QVERIFY(!m_portal->isIdleInhibited());
        QVERIFY(m_idle->isInhibited());

        // Releasing the internal shell cookie finally clears IdleController inhibition.
        QVERIFY(m_idle->release(shellCookie));
        QVERIFY(!m_idle->isInhibited());
    }

    void screenSaverForwardingAndLateReplyCleanup()
    {
        QDBusConnection ssConn = QDBusConnection::connectToBus(m_address, QStringLiteral("fake-screensaver"));
        auto cleanupSs = qScopeGuard([&]() {
            ssConn.unregisterObject(QString::fromLatin1(PhosphorShellApp::IdleHolds::kScreenSaverObjectPath));
            ssConn.unregisterService(QString::fromLatin1(PhosphorShellApp::IdleHolds::kScreenSaverService));
            QDBusConnection::disconnectFromBus(QStringLiteral("fake-screensaver"));
        });
        QVERIFY(ssConn.isConnected());
        FakeScreenSaverObject fakeSs(ssConn);
        QVERIFY(ssConn.registerService(QString::fromLatin1(PhosphorShellApp::IdleHolds::kScreenSaverService)));
        QVERIFY(ssConn.registerVirtualObject(QString::fromLatin1(PhosphorShellApp::IdleHolds::kScreenSaverObjectPath),
                                             &fakeSs, QDBusConnection::SingleNode));

        // Non-idle inhibit does not call org.freedesktop.ScreenSaver.Inhibit.
        const QString logoutHandle = QStringLiteral("/org/freedesktop/portal/desktop/request/ss/logout");
        QCOMPARE(callInhibit(*m_client, logoutHandle, QStringLiteral("org.example.App"), QString(),
                             PhosphorShellApp::InhibitPortal::InhibitLogout)
                     .type(),
                 QDBusMessage::ReplyMessage);
        roundTripBus(*m_service);
        QCOMPARE(fakeSs.inhibitCalls.size(), 0);

        // First idle inhibit forwards to ScreenSaver.Inhibit("lambent", reason).
        const QString idle1 = QStringLiteral("/org/freedesktop/portal/desktop/request/ss/idle1");
        QCOMPARE(callInhibit(*m_client, idle1, QStringLiteral("org.example.Player"), QString(),
                             PhosphorShellApp::InhibitPortal::InhibitIdle,
                             QVariantMap{{QStringLiteral("reason"), QStringLiteral("Playing video")}})
                     .type(),
                 QDBusMessage::ReplyMessage);
        QTRY_COMPARE_WITH_TIMEOUT(fakeSs.inhibitCalls.size(), 1, 2000);
        QCOMPARE(fakeSs.inhibitCalls.first().first, QStringLiteral("lambent"));
        QCOMPARE(fakeSs.inhibitCalls.first().second, QStringLiteral("Playing video"));
        roundTripBus(*m_service);

        // Each idle inhibit has a cookie of its own, so its end does not touch the others. An app needs no reason.
        const QString idle2 = QStringLiteral("/org/freedesktop/portal/desktop/request/ss/idle2");
        QCOMPARE(callInhibit(*m_otherClient, idle2, QStringLiteral("org.example.Game"), QString(),
                             PhosphorShellApp::InhibitPortal::InhibitIdle)
                     .type(),
                 QDBusMessage::ReplyMessage);
        QTRY_COMPARE_WITH_TIMEOUT(fakeSs.inhibitCalls.size(), 2, 2000);
        QVERIFY(!fakeSs.inhibitCalls.last().second.isEmpty());
        QCOMPARE(m_holds->holds().size(), 2);
        QCOMPARE(m_holds->holds().first().app, QStringLiteral("org.example.Player"));
        roundTripBus(*m_service);

        QCOMPARE(callRequestClose(*m_client, idle1).type(), QDBusMessage::ReplyMessage);
        QTRY_COMPARE_WITH_TIMEOUT(fakeSs.uninhibitCookies, QList<quint32>{101u}, 2000);
        QCOMPARE(callRequestClose(*m_otherClient, idle2).type(), QDBusMessage::ReplyMessage);
        QTRY_COMPARE_WITH_TIMEOUT(fakeSs.uninhibitCookies, (QList<quint32>{101u, 102u}), 2000);

        // Late ScreenSaver.Inhibit reply after idle inhibit already ended must immediately UnInhibit.
        fakeSs.deferNextInhibitReply = true;
        const QString idle3 = QStringLiteral("/org/freedesktop/portal/desktop/request/ss/idle3");
        QCOMPARE(callInhibit(*m_client, idle3, QStringLiteral("org.example.Late"), QString(),
                             PhosphorShellApp::InhibitPortal::InhibitIdle)
                     .type(),
                 QDBusMessage::ReplyMessage);
        QTRY_COMPARE_WITH_TIMEOUT(fakeSs.inhibitCalls.size(), 3, 2000);
        QCOMPARE(callRequestClose(*m_client, idle3).type(), QDBusMessage::ReplyMessage);
        QVERIFY(!m_portal->isIdleInhibited());

        fakeSs.flushDeferredInhibitReply();
        QTRY_COMPARE_WITH_TIMEOUT(fakeSs.uninhibitCookies, (QList<quint32>{101u, 102u, 103u}), 2000);

        QCOMPARE(callRequestClose(*m_client, logoutHandle).type(), QDBusMessage::ReplyMessage);
    }

    void peerDisconnectReleasesInhibitorsAndMonitorSessions()
    {
        auto ephemeral = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("inhibit-ephemeral")));
        auto cleanupEphemeral = qScopeGuard([&]() {
            ephemeral.reset();
            QDBusConnection::disconnectFromBus(QStringLiteral("inhibit-ephemeral"));
        });
        QVERIFY(ephemeral->isConnected());

        const QString reqHandle = QStringLiteral("/org/freedesktop/portal/desktop/request/eph/r1");
        const QDBusMessage inhReply =
            callInhibit(*ephemeral, reqHandle, QStringLiteral("org.example.Transient"), QString(),
                        PhosphorShellApp::InhibitPortal::InhibitIdle | PhosphorShellApp::InhibitPortal::InhibitLogout);
        QCOMPARE(inhReply.type(), QDBusMessage::ReplyMessage);

        const QString monHandle = QStringLiteral("/org/freedesktop/portal/desktop/request/eph/m1");
        const QString sessHandle = QStringLiteral("/org/freedesktop/portal/desktop/session/eph/s1");
        const QDBusMessage monReply = callCreateMonitor(*ephemeral, monHandle, sessHandle);
        QCOMPARE(monReply.type(), QDBusMessage::ReplyMessage);

        QVERIFY(m_portal->isIdleInhibited());
        QVERIFY(m_portal->isLogoutInhibited());
        QVERIFY(m_idle->isInhibited());
        QCOMPARE(m_portal->monitorCount(), 1);

        // Disconnecting the peer must release its inhibitors, idle cookie, and monitor session.
        ephemeral.reset();
        QDBusConnection::disconnectFromBus(QStringLiteral("inhibit-ephemeral"));

        QTRY_COMPARE_WITH_TIMEOUT(m_portal->inhibitorCount(), 0, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->monitorCount(), 0, 2000);
        QVERIFY(!m_portal->isIdleInhibited());
        QVERIFY(!m_portal->isLogoutInhibited());
        QVERIFY(!m_idle->isInhibited());
    }

    void createMonitorSessionPropertiesStateChangedAndClose()
    {
        // Pre-subscribe to StateChanged to verify initial StateChanged emitted on CreateMonitor.
        m_portal->setScreensaverActive(true);
        SignalReceiver initialRx;
        QVERIFY(m_client->connect(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface), QStringLiteral("StateChanged"),
            &initialRx, SLOT(onStateChanged(QDBusObjectPath, QVariantMap))));
        roundTripBus(*m_client);

        const QString reqHandle = QStringLiteral("/org/freedesktop/portal/desktop/request/c1/mon1");
        const QString session1 = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/sess1");

        const QDBusMessage reply = callCreateMonitor(*m_client, reqHandle, session1);
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(reply.arguments().size(), 1);
        QCOMPARE(reply.arguments().at(0).toUInt(), 0u);
        QCOMPARE(m_portal->monitorCount(), 1);

        QTRY_COMPARE_WITH_TIMEOUT(initialRx.stateEvents.size(), 1, 2000);
        QCOMPARE(initialRx.stateEvents.first().sessionHandle, session1);
        QCOMPARE(initialRx.stateEvents.first().state.value(QStringLiteral("screensaver-active")).toBool(), true);
        QCOMPARE(initialRx.stateEvents.first().state.value(QStringLiteral("session-state")).toUInt(), 1u);

        m_portal->setScreensaverActive(false);
        QTRY_COMPARE_WITH_TIMEOUT(initialRx.stateEvents.size(), 2, 2000);

        // Verify Session.version == 1 via org.freedesktop.DBus.Properties.Get & GetAll.
        QDBusMessage getVer = QDBusMessage::createMethodCall(
            m_serviceName, session1, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kPropertiesInterface),
            QStringLiteral("Get"));
        getVer << QString::fromLatin1(PhosphorShellApp::InhibitPortal::kSessionInterface) << QStringLiteral("version");
        const QDBusMessage getVerReply = callBlocking(*m_client, getVer);
        QCOMPARE(getVerReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(getVerReply.arguments().size(), 1);
        QCOMPARE(getVerReply.arguments().at(0).value<QDBusVariant>().variant().toUInt(), 1u);

        QDBusMessage getAll = QDBusMessage::createMethodCall(
            m_serviceName, session1, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kPropertiesInterface),
            QStringLiteral("GetAll"));
        getAll << QString::fromLatin1(PhosphorShellApp::InhibitPortal::kSessionInterface);
        const QDBusMessage getAllReply = callBlocking(*m_client, getAll);
        QCOMPARE(getAllReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(getAllReply.arguments().size(), 1);
        const QVariantMap sessionProps = demarshalMap(getAllReply.arguments().at(0));
        QCOMPARE(sessionProps.value(QStringLiteral("version")).toUInt(), 1u);

        // Verify Inhibit.version == 3 via org.freedesktop.DBus.Properties.Get.
        QDBusMessage getInhVer = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::InhibitPortal::kPropertiesInterface), QStringLiteral("Get"));
        getInhVer << QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface)
                  << QStringLiteral("version");
        const QDBusMessage getInhVerReply = callBlocking(*m_client, getInhVer);
        QCOMPARE(getInhVerReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(getInhVerReply.arguments().size(), 1);
        QCOMPARE(getInhVerReply.arguments().at(0).value<QDBusVariant>().variant().toUInt(), 3u);

        // Subscribe to StateChanged and Session.Closed on the client connection.
        SignalReceiver receiver;
        QVERIFY(m_client->connect(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface), QStringLiteral("StateChanged"),
            &receiver, SLOT(onStateChanged(QDBusObjectPath, QVariantMap))));
        QVERIFY(m_client->connect(m_serviceName, session1,
                                  QString::fromLatin1(PhosphorShellApp::InhibitPortal::kSessionInterface),
                                  QStringLiteral("Closed"), &receiver, SLOT(onSessionClosed())));
        roundTripBus(*m_client);

        // Toggle screensaver active -> StateChanged carries screensaver-active=true, session-state=1.
        m_portal->setScreensaverActive(true);
        QTRY_COMPARE_WITH_TIMEOUT(receiver.stateEvents.size(), 1, 2000);
        QCOMPARE(receiver.stateEvents.last().sessionHandle, session1);
        QCOMPARE(receiver.stateEvents.last().state.value(QStringLiteral("screensaver-active")).toBool(), true);
        QCOMPARE(receiver.stateEvents.last().state.value(QStringLiteral("session-state")).toUInt(), 1u);

        m_portal->setScreensaverActive(false);
        QTRY_COMPARE_WITH_TIMEOUT(receiver.stateEvents.size(), 2, 2000);
        QCOMPARE(receiver.stateEvents.last().state.value(QStringLiteral("screensaver-active")).toBool(), false);
        QCOMPARE(receiver.stateEvents.last().state.value(QStringLiteral("session-state")).toUInt(), 1u);

        // Ending and back to Running transitions emit StateChanged with session-state 3 and 1.
        m_portal->markSessionEnding();
        QTRY_COMPARE_WITH_TIMEOUT(receiver.stateEvents.size(), 3, 2000);
        QCOMPARE(receiver.stateEvents.last().state.value(QStringLiteral("session-state")).toUInt(), 3u);

        m_portal->cancelSessionQueryEnd();
        QTRY_COMPARE_WITH_TIMEOUT(receiver.stateEvents.size(), 4, 2000);
        QCOMPARE(receiver.stateEvents.last().state.value(QStringLiteral("session-state")).toUInt(), 1u);

        // Another peer cannot close Client 1's session.
        const QDBusMessage denied = callSessionClose(*m_otherClient, session1);
        QCOMPARE(denied.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(denied.errorName(), QDBusError::errorString(QDBusError::AccessDenied));
        QCOMPARE(m_portal->monitorCount(), 1);

        // Client-initiated Session.Close does not emit Closed.
        const QDBusMessage closeReply = callSessionClose(*m_client, session1);
        QCOMPARE(closeReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(m_portal->monitorCount(), 0);
        roundTripBus(*m_client);
        QCOMPARE(receiver.closedCount, 0);

        // Portal-initiated teardown emits Session.Closed on active monitors.
        const QString session2 = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/sess2");
        QCOMPARE(
            callCreateMonitor(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/mon2"), session2)
                .type(),
            QDBusMessage::ReplyMessage);
        QVERIFY(m_client->connect(m_serviceName, session2,
                                  QString::fromLatin1(PhosphorShellApp::InhibitPortal::kSessionInterface),
                                  QStringLiteral("Closed"), &receiver, SLOT(onSessionClosed())));
        roundTripBus(*m_client);

        m_portal->unregisterPortal();
        QTRY_COMPARE_WITH_TIMEOUT(receiver.closedCount, 1, 2000);
        QCOMPARE(m_portal->monitorCount(), 0);
    }

    // An app that answers can stop the logout. One that is stuck cannot, also with an inhibitor from before.
    void onlyAnAppThatAnswersStopsTheLogout()
    {
        const QString editor = QStringLiteral("org.example.Editor");
        const QString stuck = QStringLiteral("org.example.Stuck");
        const QString request = QStringLiteral("/org/freedesktop/portal/desktop/request/block/");
        const QString session = QStringLiteral("/org/freedesktop/portal/desktop/session/block/");
        // One connection for both, as the portal of the desktop has.
        for (const QString& app : {editor, stuck}) {
            const QString name = app.section(u'.', -1);
            QCOMPARE(callCreateMonitor(*m_client, request + name, session + name, app).type(),
                     QDBusMessage::ReplyMessage);
            QCOMPARE(callInhibit(*m_client, request + name + QStringLiteral("_logout"), app, QString(),
                                 PhosphorShellApp::InhibitPortal::InhibitLogout)
                         .type(),
                     QDBusMessage::ReplyMessage);
        }
        QCOMPARE(blockers(), (QStringList{editor, stuck}));

        QSignalSpy completed(m_portal.get(), &PhosphorShellApp::InhibitPortal::queryEndCompleted);
        m_portal->setQueryEndTimeoutMs(300);
        QVERIFY(m_portal->beginSessionQueryEnd());
        QCOMPARE(callQueryEndResponse(*m_client, session + QStringLiteral("Editor")).type(),
                 QDBusMessage::ReplyMessage);
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 3000);
        QCOMPARE(completed.first().first().toBool(), false);
        QCOMPARE(blockers(), QStringList{editor});
        m_portal->cancelSessionQueryEnd();
        QCOMPARE(blockers(), (QStringList{editor, stuck}));

        // It is not stuck when it answers on its other session.
        QCOMPARE(
            callCreateMonitor(*m_client, request + QStringLiteral("Second"), session + QStringLiteral("Second"), stuck)
                .type(),
            QDBusMessage::ReplyMessage);
        completed.clear();
        QVERIFY(m_portal->beginSessionQueryEnd());
        QCOMPARE(callQueryEndResponse(*m_client, session + QStringLiteral("Second")).type(),
                 QDBusMessage::ReplyMessage);
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 3000);
        QCOMPARE(blockers(), QStringList{stuck});
        m_portal->cancelSessionQueryEnd();
    }

    // Two apps with no ID look the same, so the one that does not answer does not take the say of the other.
    void anAppWithNoIdCanAlwaysStopTheLogout()
    {
        const QString request = QStringLiteral("/org/freedesktop/portal/desktop/request/noid/");
        const QString session = QStringLiteral("/org/freedesktop/portal/desktop/session/noid/");
        for (const QString& name : {QStringLiteral("editor"), QStringLiteral("stuck")}) {
            QCOMPARE(callCreateMonitor(*m_client, request + name, session + name, QString()).type(),
                     QDBusMessage::ReplyMessage);
        }
        QCOMPARE(callInhibit(*m_client, request + QStringLiteral("logout"), QString(), QString(),
                             PhosphorShellApp::InhibitPortal::InhibitLogout)
                     .type(),
                 QDBusMessage::ReplyMessage);
        QSignalSpy completed(m_portal.get(), &PhosphorShellApp::InhibitPortal::queryEndCompleted);
        m_portal->setQueryEndTimeoutMs(300);
        QVERIFY(m_portal->beginSessionQueryEnd());
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 3000);
        QCOMPARE(blockers(), QStringList{QString()});
        m_portal->cancelSessionQueryEnd();
    }

    void theFirstAppThatBlocksTheSleepHasItsName()
    {
        const QString app = QStringLiteral("org.example.Backup");
        const QString request = QStringLiteral("/org/freedesktop/portal/desktop/request/sleep/");
        QVERIFY(!m_portal->sleepBlocker());
        QCOMPARE(callInhibit(*m_client, request + QStringLiteral("idle"), QStringLiteral("org.example.Video"),
                             QString(), PhosphorShellApp::InhibitPortal::InhibitIdle)
                     .type(),
                 QDBusMessage::ReplyMessage);
        QVERIFY(!m_portal->sleepBlocker());
        QCOMPARE(callInhibit(*m_client, request + QStringLiteral("suspend"), app, QString(),
                             PhosphorShellApp::InhibitPortal::InhibitSuspend)
                     .type(),
                 QDBusMessage::ReplyMessage);
        QVERIFY(m_portal->sleepBlocker());
        QCOMPARE(m_portal->sleepBlocker()->appId, app);
    }

    void queryEndResponseEarlyCompletionCancelAndTimeout()
    {
        QSignalSpy completedSpy(m_portal.get(), &PhosphorShellApp::InhibitPortal::queryEndCompleted);
        QSignalSpy canceledSpy(m_portal.get(), &PhosphorShellApp::InhibitPortal::queryEndCanceled);

        // With no active monitors, beginSessionQueryEnd completes immediately.
        QVERIFY(m_portal->beginSessionQueryEnd());
        QCOMPARE(completedSpy.count(), 1);
        QCOMPARE(completedSpy.first().first().toBool(), true);
        QVERIFY(!m_portal->isQueryEndActive());

        m_portal->cancelSessionQueryEnd();
        completedSpy.clear();
        canceledSpy.clear();

        const QString s1 = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/qe1");
        const QString s2 = QStringLiteral("/org/freedesktop/portal/desktop/session/c2/qe2");
        QCOMPARE(
            callCreateMonitor(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/r1"), s1).type(),
            QDBusMessage::ReplyMessage);
        QCOMPARE(callCreateMonitor(*m_otherClient, QStringLiteral("/org/freedesktop/portal/desktop/request/c2/r2"), s2)
                     .type(),
                 QDBusMessage::ReplyMessage);

        SignalReceiver rx1;
        SignalReceiver rx2;
        QVERIFY(m_client->connect(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface), QStringLiteral("StateChanged"),
            &rx1, SLOT(onStateChanged(QDBusObjectPath, QVariantMap))));
        QVERIFY(m_otherClient->connect(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface), QStringLiteral("StateChanged"),
            &rx2, SLOT(onStateChanged(QDBusObjectPath, QVariantMap))));
        roundTripBus(*m_client);
        roundTripBus(*m_otherClient);

        m_portal->setQueryEndTimeoutMs(2000);
        QVERIFY(m_portal->beginSessionQueryEnd());
        QVERIFY(m_portal->isQueryEndActive());
        QCOMPARE(m_portal->sessionState(), PhosphorShellApp::InhibitPortal::SessionState::QueryEnd);

        // Both monitors receive StateChanged with session-state == 2 (Query End).
        QTRY_VERIFY_WITH_TIMEOUT(std::any_of(rx1.stateEvents.begin(), rx1.stateEvents.end(),
                                             [&](const SignalReceiver::StateEvent& ev) {
                                                 return ev.sessionHandle == s1
                                                     && ev.state.value(QStringLiteral("session-state")).toUInt() == 2u;
                                             }),
                                 2000);
        QTRY_VERIFY_WITH_TIMEOUT(std::any_of(rx2.stateEvents.begin(), rx2.stateEvents.end(),
                                             [&](const SignalReceiver::StateEvent& ev) {
                                                 return ev.sessionHandle == s2
                                                     && ev.state.value(QStringLiteral("session-state")).toUInt() == 2u;
                                             }),
                                 2000);

        // First client responds: still waiting for second client.
        QCOMPARE(callQueryEndResponse(*m_client, s1).type(), QDBusMessage::ReplyMessage);
        QVERIFY(m_portal->isQueryEndActive());
        QCOMPARE(completedSpy.count(), 0);

        // Second client responds: completes early with allResponded=true.
        QCOMPARE(callQueryEndResponse(*m_otherClient, s2).type(), QDBusMessage::ReplyMessage);
        QVERIFY(!m_portal->isQueryEndActive());
        QCOMPARE(completedSpy.count(), 1);
        QCOMPARE(completedSpy.first().first().toBool(), true);

        // Canceling an active QueryEnd emits queryEndCanceled and returns to Running.
        m_portal->cancelSessionQueryEnd();
        completedSpy.clear();
        canceledSpy.clear();
        QVERIFY(m_portal->beginSessionQueryEnd());
        QVERIFY(m_portal->isQueryEndActive());
        m_portal->cancelSessionQueryEnd();
        QVERIFY(!m_portal->isQueryEndActive());
        QCOMPARE(canceledSpy.count(), 1);
        QCOMPARE(m_portal->sessionState(), PhosphorShellApp::InhibitPortal::SessionState::Running);

        // Bounded timeout when a client never responds.
        completedSpy.clear();
        m_portal->setQueryEndTimeoutMs(80);
        QVERIFY(m_portal->beginSessionQueryEnd());
        QCOMPARE(callQueryEndResponse(*m_client, s1).type(), QDBusMessage::ReplyMessage);
        QTRY_COMPARE_WITH_TIMEOUT(completedSpy.count(), 1, 1000);
        QCOMPARE(completedSpy.first().first().toBool(), false);
        QVERIFY(!m_portal->isQueryEndActive());

        // Closing the remaining unresponsive monitor completes query-end early.
        m_portal->cancelSessionQueryEnd();
        completedSpy.clear();
        m_portal->setQueryEndTimeoutMs(2000);
        QVERIFY(m_portal->beginSessionQueryEnd());
        QCOMPARE(callQueryEndResponse(*m_client, s1).type(), QDBusMessage::ReplyMessage);
        QCOMPARE(callSessionClose(*m_otherClient, s2).type(), QDBusMessage::ReplyMessage);
        QCOMPARE(completedSpy.count(), 1);
        QCOMPARE(completedSpy.first().first().toBool(), true);
        QVERIFY(!m_portal->isQueryEndActive());
    }

    void invalidArgumentsDuplicatesAndUnknownSessions()
    {
        // Invalid object path for Inhibit.
        QDBusMessage badPath = callInhibit(*m_client, QStringLiteral("/org/freedesktop/portal/desktop"),
                                           QStringLiteral("app"), QString(), 8u);
        QCOMPARE(badPath.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(badPath.errorName(), QDBusError::errorString(QDBusError::InvalidArgs));

        // Zero and out-of-range inhibit flags.
        QCOMPARE(callInhibit(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/z"),
                             QStringLiteral("app"), QString(), 0u)
                     .type(),
                 QDBusMessage::ErrorMessage);
        QCOMPARE(callInhibit(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/o"),
                             QStringLiteral("app"), QString(), 0x10u)
                     .type(),
                 QDBusMessage::ErrorMessage);

        // Non-string reason option.
        QCOMPARE(callInhibit(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/badreason"),
                             QStringLiteral("app"), QString(), 1u, QVariantMap{{QStringLiteral("reason"), 42}})
                     .type(),
                 QDBusMessage::ErrorMessage);

        // Duplicate inhibitor handle.
        const QString h1 = QStringLiteral("/org/freedesktop/portal/desktop/request/c1/dup");
        QCOMPARE(callInhibit(*m_client, h1, QStringLiteral("app"), QString(), 1u).type(), QDBusMessage::ReplyMessage);
        QCOMPARE(callInhibit(*m_client, h1, QStringLiteral("app"), QString(), 1u).type(), QDBusMessage::ErrorMessage);

        // CreateMonitor with handle == session_handle or colliding with active inhibitor handle.
        QCOMPARE(callCreateMonitor(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/session/c1/same"),
                                   QStringLiteral("/org/freedesktop/portal/desktop/session/c1/same"))
                     .type(),
                 QDBusMessage::ErrorMessage);
        QCOMPARE(
            callCreateMonitor(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/m"), h1).type(),
            QDBusMessage::ErrorMessage);

        // Duplicate monitor session handle.
        const QString s1 = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/sdup");
        QCOMPARE(
            callCreateMonitor(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/m1"), s1).type(),
            QDBusMessage::ReplyMessage);
        QCOMPARE(
            callCreateMonitor(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/m2"), s1).type(),
            QDBusMessage::ErrorMessage);

        // Unknown session in QueryEndResponse.
        QDBusMessage unknownRes =
            callQueryEndResponse(*m_client, QStringLiteral("/org/freedesktop/portal/desktop/session/c1/nope"));
        QCOMPARE(unknownRes.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(unknownRes.errorName(), QDBusError::errorString(QDBusError::InvalidArgs));

        // Wrong peer calling QueryEndResponse on another client's session.
        QDBusMessage wrongPeerRes = callQueryEndResponse(*m_otherClient, s1);
        QCOMPARE(wrongPeerRes.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(wrongPeerRes.errorName(), QDBusError::errorString(QDBusError::AccessDenied));

        // Wrong argument counts for Inhibit and CreateMonitor.
        QDBusMessage shortInhibit = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface), QStringLiteral("Inhibit"));
        shortInhibit << QVariant::fromValue(
            QDBusObjectPath(QStringLiteral("/org/freedesktop/portal/desktop/request/a")));
        QCOMPARE(callBlocking(*m_client, shortInhibit).type(), QDBusMessage::ErrorMessage);

        QDBusMessage shortMonitor = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::InhibitPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface), QStringLiteral("CreateMonitor"));
        shortMonitor << QVariant::fromValue(
            QDBusObjectPath(QStringLiteral("/org/freedesktop/portal/desktop/request/a")));
        QCOMPARE(callBlocking(*m_client, shortMonitor).type(), QDBusMessage::ErrorMessage);
    }

    void sharedPortalDesktopHostCoexistence()
    {
        const QString sharedService = QStringLiteral("org.freedesktop.impl.portal.desktop.testshared");
        QDBusConnection hostConn = QDBusConnection::connectToBus(m_address, QStringLiteral("shared-host-conn"));
        auto cleanupConn = qScopeGuard([]() {
            QDBusConnection::disconnectFromBus(QStringLiteral("shared-host-conn"));
        });
        QVERIFY(hostConn.isConnected());

        PhosphorShellApp::PortalDesktopHost host(hostConn, sharedService);
        PhosphorShellApp::FileChooserPortal fileChooser(hostConn, sharedService);
        PhosphorShellApp::InhibitPortal inhibit(hostConn, sharedService, m_holds.get());

        host.addInterface(QString::fromLatin1(PhosphorShellApp::FileChooserPortal::kFileChooserInterface),
                          PhosphorShellApp::FileChooserPortal::desktopIntrospectionXml(), &fileChooser,
                          [&fileChooser](const QDBusMessage& msg) {
                              return fileChooser.handleDesktopMessage(msg);
                          });
        host.addInterface(
            QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface),
            PhosphorShellApp::InhibitPortal::desktopIntrospectionXml(), &inhibit,
            [&inhibit](const QDBusMessage& msg) {
                return inhibit.handleDesktopMessage(msg);
            },
            &PhosphorShellApp::InhibitPortal::desktopProperties);
        QObject::connect(&host, &PhosphorShellApp::PortalDesktopHost::registeredChanged, &fileChooser, [&]() {
            fileChooser.setExternallyRegistered(host.isRegistered());
        });
        QObject::connect(&host, &PhosphorShellApp::PortalDesktopHost::registeredChanged, &inhibit, [&]() {
            inhibit.setExternallyRegistered(host.isRegistered());
        });

        QVERIFY(host.registerPortal());
        QVERIFY(fileChooser.isRegistered());
        QVERIFY(inhibit.isRegistered());

        // Introspect /org/freedesktop/portal/desktop: both FileChooser and Inhibit must appear.
        QDBusMessage introspectMsg = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QStringLiteral("org.freedesktop.DBus.Introspectable"), QStringLiteral("Introspect"));
        const QDBusMessage introspectReply = callBlocking(*m_client, introspectMsg);
        QCOMPARE(introspectReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(introspectReply.arguments().size(), 1);
        const QString xml = introspectReply.arguments().at(0).toString();
        QVERIFY(xml.contains(QLatin1String("org.freedesktop.impl.portal.FileChooser")));
        QVERIFY(xml.contains(QLatin1String("org.freedesktop.impl.portal.Inhibit")));

        // Uniform org.freedesktop.DBus.Properties handling across registered interfaces.
        QDBusMessage fcGetAll = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kPropertiesInterface), QStringLiteral("GetAll"));
        fcGetAll << QString::fromLatin1(PhosphorShellApp::FileChooserPortal::kFileChooserInterface);
        const QDBusMessage fcGetAllReply = callBlocking(*m_client, fcGetAll);
        QCOMPARE(fcGetAllReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(fcGetAllReply.arguments().size(), 1);
        QVERIFY(demarshalMap(fcGetAllReply.arguments().at(0)).isEmpty());

        QDBusMessage emptyGetAll = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kPropertiesInterface), QStringLiteral("GetAll"));
        emptyGetAll << QString();
        const QDBusMessage emptyGetAllReply = callBlocking(*m_client, emptyGetAll);
        QCOMPARE(emptyGetAllReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(emptyGetAllReply.arguments().size(), 1);
        QCOMPARE(demarshalMap(emptyGetAllReply.arguments().at(0)).value(QStringLiteral("version")).toUInt(), 3u);

        QDBusMessage emptyGet = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kPropertiesInterface), QStringLiteral("Get"));
        emptyGet << QString() << QStringLiteral("version");
        const QDBusMessage emptyGetReply = callBlocking(*m_client, emptyGet);
        QCOMPARE(emptyGetReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(emptyGetReply.arguments().size(), 1);
        QCOMPARE(emptyGetReply.arguments().at(0).value<QDBusVariant>().variant().toUInt(), 3u);

        QDBusMessage fcMissingProp = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kPropertiesInterface), QStringLiteral("Get"));
        fcMissingProp << QString::fromLatin1(PhosphorShellApp::FileChooserPortal::kFileChooserInterface)
                      << QStringLiteral("missing");
        const QDBusMessage fcMissingReply = callBlocking(*m_client, fcMissingProp);
        QCOMPARE(fcMissingReply.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(fcMissingReply.errorName(), QDBusError::errorString(QDBusError::UnknownProperty));

        QDBusMessage unknownIfaceGetAll = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kPropertiesInterface), QStringLiteral("GetAll"));
        unknownIfaceGetAll << QStringLiteral("org.example.Unknown");
        const QDBusMessage unknownIfaceReply = callBlocking(*m_client, unknownIfaceGetAll);
        QCOMPARE(unknownIfaceReply.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(unknownIfaceReply.errorName(), QDBusError::errorString(QDBusError::UnknownInterface));

        // Dispatch Inhibit and CreateMonitor on the shared host.
        const QString inhHandle = QStringLiteral("/org/freedesktop/portal/desktop/request/shared/inh1");
        QDBusMessage inhMsg = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface), QStringLiteral("Inhibit"));
        inhMsg << QVariant::fromValue(QDBusObjectPath(inhHandle)) << QStringLiteral("org.example.App") << QString()
               << static_cast<quint32>(PhosphorShellApp::InhibitPortal::InhibitIdle) << QVariantMap{};
        QCOMPARE(callBlocking(*m_client, inhMsg).type(), QDBusMessage::ReplyMessage);
        QVERIFY(inhibit.isIdleInhibited());
        QVERIFY(m_idle->isInhibited());

        const QString monHandle = QStringLiteral("/org/freedesktop/portal/desktop/request/shared/mon1");
        const QString sessHandle = QStringLiteral("/org/freedesktop/portal/desktop/session/shared/sess1");
        QDBusMessage monMsg = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface), QStringLiteral("CreateMonitor"));
        monMsg << QVariant::fromValue(QDBusObjectPath(monHandle)) << QVariant::fromValue(QDBusObjectPath(sessHandle))
               << QStringLiteral("org.example.App") << QString();
        QCOMPARE(callBlocking(*m_client, monMsg).type(), QDBusMessage::ReplyMessage);
        QCOMPARE(inhibit.monitorCount(), 1);

        SignalReceiver sharedRx;
        QVERIFY(m_client->connect(sharedService, sessHandle,
                                  QString::fromLatin1(PhosphorShellApp::InhibitPortal::kSessionInterface),
                                  QStringLiteral("Closed"), &sharedRx, SLOT(onSessionClosed())));
        roundTripBus(*m_client);

        // Dispatch FileChooser.OpenFile on the same shared host.
        const QString fcHandle = QStringLiteral("/org/freedesktop/portal/desktop/request/shared/fc1");
        QDBusMessage fcMsg = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::FileChooserPortal::kFileChooserInterface),
            QStringLiteral("OpenFile"));
        fcMsg << QVariant::fromValue(QDBusObjectPath(fcHandle)) << QStringLiteral("org.example.App") << QString()
              << QStringLiteral("Open") << QVariantMap{};
        QDBusPendingCall fcPending = m_client->asyncCall(fcMsg);
        QTRY_VERIFY_WITH_TIMEOUT(fileChooser.isActive(), 2000);

        // Unregistering the shared host must tear down active Inhibit cookies/sessions and abort FileChooser requests.
        QSignalSpy queryEndCompletedSpy(&inhibit, &PhosphorShellApp::InhibitPortal::queryEndCompleted);
        QVERIFY(inhibit.beginSessionQueryEnd());
        QVERIFY(inhibit.isQueryEndActive());

        host.unregisterPortal();
        QVERIFY(!host.isRegistered());
        QVERIFY(!fileChooser.isRegistered());
        QVERIFY(!inhibit.isRegistered());
        QVERIFY(!inhibit.isIdleInhibited());
        QVERIFY(!m_idle->isInhibited());
        QCOMPARE(inhibit.inhibitorCount(), 0);
        QCOMPARE(inhibit.monitorCount(), 0);
        QVERIFY(!inhibit.isQueryEndActive());
        QCOMPARE(queryEndCompletedSpy.count(), 1);
        QCOMPARE(queryEndCompletedSpy.first().first().toBool(), false);
        QTRY_COMPARE_WITH_TIMEOUT(sharedRx.closedCount, 1, 2000);

        QDBusPendingCallWatcher fcWatcher(fcPending);
        QSignalSpy fcDone(&fcWatcher, &QDBusPendingCallWatcher::finished);
        if (!fcWatcher.isFinished()) {
            QVERIFY(fcDone.wait(2000));
        }
        const QDBusMessage fcReply = fcPending.reply();
        QCOMPARE(fcReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!fcReply.arguments().isEmpty());
        QCOMPARE(fcReply.arguments().at(0).toUInt(), 2u);
    }
};

QTEST_MAIN(TestInhibitPortal)
#include "test_inhibit_portal.moc"
