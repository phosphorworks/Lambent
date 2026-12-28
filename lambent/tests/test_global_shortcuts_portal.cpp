// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// Unit tests for PhosphorShellApp::GlobalShortcutsPortal over a private
// dbus-daemon and an in-process PhosphorIpc::IpcRouter. Covers CreateSession,
// BindShortcuts (a(sa{sv}) wire round-trip), ListShortcuts, and Session.Close.
// Also covers Activated, Deactivated, and ShortcutsChanged signal forwarding.
// Tests Request.Close cancellation, compensating closeSession cleanup, and
// timeouts. Covers invalid, duplicate, and unknown sessions, peer disconnects,
// IPC disconnect teardown, graceful stop(), and PortalDesktopHost coexistence.

#include "FileChooserPortal.h"
#include "GlobalShortcutsPortal.h"
#include "IdleController.h"
#include "IdleHolds.h"
#include "InhibitPortal.h"
#include "PortalDesktopHost.h"

#include <PhosphorIpc/IpcCallContext.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorPaths/SuiteDirectories.h>

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QVariantList>
#include <QVariantMap>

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

} // namespace

class MockShortcutsTarget final : public QObject, protected PhosphorIpc::IpcCallContext
{
    Q_OBJECT

public:
    explicit MockShortcutsTarget(PhosphorIpc::IpcRouter* router, QObject* parent = nullptr)
        : QObject(parent)
        , m_router(router)
    {
    }

    Q_INVOKABLE bool createSession(const QString& sessionId, const QString& appId = {})
    {
        createdSessions.append({sessionId, appId});
        if (deferNextCreate) {
            deferNextCreate = false;
            deferredCreateSessionId = sessionId;
            deferredCreateAppId = appId;
            pendingCreate = deferReply();
            return true;
        }
        if (failNextCreate) {
            failNextCreate = false;
            sendErrorReply(QStringLiteral("Create session refused"));
            return false;
        }
        if (sessions.contains(sessionId)) {
            sendErrorReply(QStringLiteral("Shortcut session already exists"));
            return false;
        }
        sessions.insert(sessionId, QVariantList{});
        return true;
    }

    Q_INVOKABLE bool closeSession(const QString& sessionId)
    {
        closedSessions.append(sessionId);
        if (!sessions.contains(sessionId)) {
            sendErrorReply(QStringLiteral("Unknown shortcut session"));
            return false;
        }
        sessions.remove(sessionId);
        return true;
    }

    Q_INVOKABLE QVariantList bind(const QString& sessionId, const QVariantList& shortcuts)
    {
        bindCalls.append({sessionId, shortcuts});
        if (deferNextBind) {
            deferNextBind = false;
            pendingBind = deferReply();
            return {};
        }
        if (failNextBind) {
            failNextBind = false;
            sendErrorReply(QStringLiteral("Bind failed"));
            return {};
        }
        if (!sessions.contains(sessionId)) {
            sendErrorReply(QStringLiteral("Unknown shortcut session"));
            return {};
        }
        QVariantList bound;
        bound.reserve(shortcuts.size());
        for (const QVariant& item : shortcuts) {
            const QVariantMap req = item.toMap();
            const QString id = req.value(QStringLiteral("id")).toString();
            const QString desc = req.value(QStringLiteral("description")).toString();
            const QString pref = req.value(QStringLiteral("preferredTrigger")).toString();
            QString triggerDesc;
            bool isBound = false;
            if (!conflictTrigger.isEmpty() && pref == conflictTrigger) {
                triggerDesc.clear();
                isBound = false;
            } else if (pref == QLatin1String("CTRL+ALT+p")) {
                triggerDesc = QStringLiteral("Ctrl+Alt+P");
                isBound = true;
            } else if (pref == QLatin1String("LOGO+SHIFT+m")) {
                triggerDesc = QStringLiteral("Super+Shift+M");
                isBound = true;
            } else if (!pref.isEmpty()) {
                triggerDesc = pref;
                isBound = true;
            }
            bound.append(QVariantMap{
                {QStringLiteral("id"), id},
                {QStringLiteral("description"), desc},
                {QStringLiteral("triggerDescription"), triggerDesc},
                {QStringLiteral("preferredTrigger"), pref},
                {QStringLiteral("bound"), isBound},
            });
        }
        sessions.insert(sessionId, bound);
        if (broadcastChangeOnBind) {
            broadcastShortcutsChanged(sessionId, bound);
        }
        return bound;
    }

    Q_INVOKABLE QVariantList list(const QString& sessionId)
    {
        listCalls.append(sessionId);
        if (deferNextList) {
            deferNextList = false;
            pendingList = deferReply();
            return {};
        }
        if (!sessions.contains(sessionId)) {
            sendErrorReply(QStringLiteral("Unknown shortcut session"));
            return {};
        }
        return sessions.value(sessionId);
    }

    void completeDeferredCreate(bool ok)
    {
        if (!pendingCreate.isValid()) {
            return;
        }
        if (ok) {
            sessions.insert(deferredCreateSessionId, QVariantList{});
            pendingCreate.finish(true);
        } else {
            pendingCreate.fail(QStringLiteral("TARGET_ERROR"), QStringLiteral("Deferred create failed"));
        }
    }

    void broadcastActivated(const QString& sessionId, const QString& shortcutId, qint64 timestampMs)
    {
        if (!m_router) {
            return;
        }
        QJsonObject payload;
        payload.insert(QStringLiteral("sessionId"), sessionId);
        payload.insert(QStringLiteral("shortcutId"), shortcutId);
        payload.insert(QStringLiteral("timestamp"), timestampMs);
        m_router->broadcastEvent(QStringLiteral("shortcuts"), QStringLiteral("activated"), QJsonArray{payload});
    }

    void broadcastDeactivated(const QString& sessionId, const QString& shortcutId, qint64 timestampMs)
    {
        if (!m_router) {
            return;
        }
        QJsonObject payload;
        payload.insert(QStringLiteral("sessionId"), sessionId);
        payload.insert(QStringLiteral("shortcutId"), shortcutId);
        payload.insert(QStringLiteral("timestamp"), timestampMs);
        m_router->broadcastEvent(QStringLiteral("shortcuts"), QStringLiteral("deactivated"), QJsonArray{payload});
    }

    void broadcastShortcutsChanged(const QString& sessionId, const QVariantList& shortcuts)
    {
        if (!m_router) {
            return;
        }
        QJsonObject payload;
        payload.insert(QStringLiteral("sessionId"), sessionId);
        payload.insert(QStringLiteral("shortcuts"), QJsonArray::fromVariantList(shortcuts));
        m_router->broadcastEvent(QStringLiteral("shortcuts"), QStringLiteral("shortcutsChanged"), QJsonArray{payload});
    }

Q_SIGNALS:
    void activated(const QVariantMap& event);
    void deactivated(const QVariantMap& event);
    void shortcutsChanged(const QVariantMap& event);

public:
    PhosphorIpc::IpcRouter* m_router = nullptr;
    QHash<QString, QVariantList> sessions;
    QList<QPair<QString, QString>> createdSessions;
    QStringList closedSessions;
    QList<QPair<QString, QVariantList>> bindCalls;
    QStringList listCalls;
    bool failNextCreate = false;
    bool failNextBind = false;
    bool deferNextCreate = false;
    bool deferNextBind = false;
    bool deferNextList = false;
    bool broadcastChangeOnBind = false;
    QString conflictTrigger;
    QString deferredCreateSessionId;
    QString deferredCreateAppId;
    PhosphorIpc::IpcPendingReply pendingCreate;
    PhosphorIpc::IpcPendingReply pendingBind;
    PhosphorIpc::IpcPendingReply pendingList;
};

class SignalReceiver final : public QObject
{
    Q_OBJECT

public:
    explicit SignalReceiver(QObject* parent = nullptr)
        : QObject(parent)
    {
    }

    struct TriggerEvent
    {
        QString sessionHandle;
        QString shortcutId;
        quint64 timestamp = 0u;
        QVariantMap options;
    };

    struct ChangedEvent
    {
        QString sessionHandle;
        QString wireSignature;
        PhosphorShellApp::PortalShortcutList shortcuts;
    };

    QList<TriggerEvent> activatedEvents;
    QList<TriggerEvent> deactivatedEvents;
    QList<ChangedEvent> changedEvents;
    int closedCount = 0;

public Q_SLOTS:
    void onActivated(const QDBusObjectPath& sessionHandle, const QString& shortcutId, quint64 timestamp,
                     const QVariantMap& options)
    {
        activatedEvents.append(TriggerEvent{sessionHandle.path(), shortcutId, timestamp, options});
    }

    void onDeactivated(const QDBusObjectPath& sessionHandle, const QString& shortcutId, quint64 timestamp,
                       const QVariantMap& options)
    {
        deactivatedEvents.append(TriggerEvent{sessionHandle.path(), shortcutId, timestamp, options});
    }

    void onShortcutsChangedMessage(const QDBusMessage& message)
    {
        if (message.arguments().size() != 2) {
            return;
        }
        const QString sessionPath = message.arguments().at(0).value<QDBusObjectPath>().path();
        const QDBusArgument arg = message.arguments().at(1).value<QDBusArgument>();
        const QString sig = arg.currentSignature();
        const auto list = qdbus_cast<PhosphorShellApp::PortalShortcutList>(arg);
        changedEvents.append(ChangedEvent{sessionPath, sig, list});
    }

    void onSessionClosed()
    {
        ++closedCount;
    }
};

class TestGlobalShortcutsPortal final : public QObject
{
    Q_OBJECT

private:
    bool m_hadPhosphorSocket = false;
    QByteArray m_savedPhosphorSocket;
    QProcess m_daemon;
    QString m_address;
    std::unique_ptr<QTemporaryDir> m_tempDir;
    QString m_socketPath;
    std::unique_ptr<PhosphorIpc::IpcRouter> m_router;
    std::unique_ptr<MockShortcutsTarget> m_shortcutsTarget;
    std::unique_ptr<QDBusConnection> m_service;
    std::unique_ptr<QDBusConnection> m_client;
    std::unique_ptr<QDBusConnection> m_otherClient;
    std::unique_ptr<PhosphorShellApp::GlobalShortcutsPortal> m_portal;

    const QString m_serviceName = QStringLiteral("org.freedesktop.impl.portal.desktop.testglobalshortcuts");

    QDBusMessage callBlocking(QDBusConnection& conn, const QDBusMessage& msg, int timeoutMs = 3000)
    {
        QDBusPendingCall pending = conn.asyncCall(msg);
        QDBusPendingCallWatcher watcher(pending);
        QSignalSpy finished(&watcher, &QDBusPendingCallWatcher::finished);
        if (!watcher.isFinished()) {
            finished.wait(timeoutMs);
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

    QDBusMessage makeCreateSessionMsg(const QString& serviceName, const QString& handlePath,
                                      const QString& sessionHandle,
                                      const QString& appId = QStringLiteral("org.example.App"),
                                      const QVariantMap& options = {})
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            serviceName, QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kGlobalShortcutsInterface),
            QStringLiteral("CreateSession"));
        msg << QVariant::fromValue(QDBusObjectPath(handlePath)) << QVariant::fromValue(QDBusObjectPath(sessionHandle))
            << appId << options;
        return msg;
    }

    QDBusMessage makeBindShortcutsMsg(const QString& serviceName, const QString& handlePath,
                                      const QString& sessionHandle,
                                      const PhosphorShellApp::PortalShortcutList& shortcuts,
                                      const QString& parentWindow = QStringLiteral("wayland:w1"),
                                      const QVariantMap& options = {})
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            serviceName, QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kGlobalShortcutsInterface),
            QStringLiteral("BindShortcuts"));
        msg << QVariant::fromValue(QDBusObjectPath(handlePath)) << QVariant::fromValue(QDBusObjectPath(sessionHandle))
            << QVariant::fromValue(shortcuts) << parentWindow << options;
        return msg;
    }

    QDBusMessage makeListShortcutsMsg(const QString& serviceName, const QString& handlePath,
                                      const QString& sessionHandle)
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            serviceName, QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kGlobalShortcutsInterface),
            QStringLiteral("ListShortcuts"));
        msg << QVariant::fromValue(QDBusObjectPath(handlePath)) << QVariant::fromValue(QDBusObjectPath(sessionHandle));
        return msg;
    }

    QDBusMessage makeConfigureShortcutsMsg(const QString& serviceName, const QString& sessionHandle,
                                           const QString& parentWindow = QStringLiteral("wayland:w1"),
                                           const QVariantMap& options = {})
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            serviceName, QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kGlobalShortcutsInterface),
            QStringLiteral("ConfigureShortcuts"));
        msg << QVariant::fromValue(QDBusObjectPath(sessionHandle)) << parentWindow << options;
        return msg;
    }

    QDBusMessage callRequestClose(QDBusConnection& conn, const QString& handlePath)
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            m_serviceName, handlePath, QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kRequestInterface),
            QStringLiteral("Close"));
        return callBlocking(conn, msg);
    }

    QDBusMessage callSessionClose(QDBusConnection& conn, const QString& sessionHandle)
    {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            m_serviceName, sessionHandle,
            QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kSessionInterface), QStringLiteral("Close"));
        return callBlocking(conn, msg);
    }

private Q_SLOTS:
    void initTestCase()
    {
        m_hadPhosphorSocket = qEnvironmentVariableIsSet("PHOSPHOR_SOCKET");
        if (m_hadPhosphorSocket) {
            m_savedPhosphorSocket = qgetenv("PHOSPHOR_SOCKET");
        }
        qunsetenv("PHOSPHOR_SOCKET");

        PhosphorPaths::setAppDirectoryName(QStringLiteral("lambent"));
        PhosphorShellApp::GlobalShortcutsPortal::registerDBusTypes();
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
        m_socketPath = m_tempDir->filePath(QStringLiteral("phosphor-shortcuts.sock"));

        m_router = std::make_unique<PhosphorIpc::IpcRouter>();
        m_shortcutsTarget = std::make_unique<MockShortcutsTarget>(m_router.get());
        QVERIFY(m_router->registerTarget(QStringLiteral("shortcuts"), m_shortcutsTarget.get()));
        QVERIFY(m_router->start(m_socketPath));

        m_service =
            std::make_unique<QDBusConnection>(QDBusConnection::connectToBus(m_address, QStringLiteral("gs-service")));
        m_client =
            std::make_unique<QDBusConnection>(QDBusConnection::connectToBus(m_address, QStringLiteral("gs-client")));
        m_otherClient = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("gs-other-client")));
        QVERIFY(m_service->isConnected());
        QVERIFY(m_client->isConnected());
        QVERIFY(m_otherClient->isConnected());

        m_portal = std::make_unique<PhosphorShellApp::GlobalShortcutsPortal>(*m_service, m_serviceName);
        m_portal->setSocketPathOverride(m_socketPath);
        m_portal->start();
        QTRY_VERIFY_WITH_TIMEOUT(m_portal->isIpcConnected(), 2000);
        QVERIFY(m_portal->registerPortal());
        QVERIFY(m_portal->isRegistered());
    }

    void cleanup()
    {
        m_portal.reset();
        m_otherClient.reset();
        m_client.reset();
        m_service.reset();
        QDBusConnection::disconnectFromBus(QStringLiteral("gs-other-client"));
        QDBusConnection::disconnectFromBus(QStringLiteral("gs-client"));
        QDBusConnection::disconnectFromBus(QStringLiteral("gs-service"));
        if (m_router) {
            m_router->stop();
        }
        m_shortcutsTarget.reset();
        m_router.reset();
        m_tempDir.reset();
    }

    void cleanupTestCase()
    {
        if (m_daemon.state() != QProcess::NotRunning) {
            m_daemon.terminate();
            if (!m_daemon.waitForFinished(5000)) {
                m_daemon.kill();
                QVERIFY(m_daemon.waitForFinished(2000));
            }
        }
        if (m_hadPhosphorSocket) {
            qputenv("PHOSPHOR_SOCKET", m_savedPhosphorSocket);
        } else {
            qunsetenv("PHOSPHOR_SOCKET");
        }
    }

    void dbusTypeSignatureAndLifecycleRoundTrip()
    {
        // Verify exact D-Bus wire signatures for custom metatypes.
        QCOMPARE(QByteArray(QDBusMetaType::typeToSignature(QMetaType::fromType<PhosphorShellApp::PortalShortcut>())),
                 QByteArrayLiteral("(sa{sv})"));
        QCOMPARE(
            QByteArray(QDBusMetaType::typeToSignature(QMetaType::fromType<PhosphorShellApp::PortalShortcutList>())),
            QByteArrayLiteral("a(sa{sv})"));

        // Verify GlobalShortcuts.version == 2 via org.freedesktop.DBus.Properties.
        QDBusMessage getVer = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kPropertiesInterface), QStringLiteral("Get"));
        getVer << QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kGlobalShortcutsInterface)
               << QStringLiteral("version");
        const QDBusMessage getVerReply = callBlocking(*m_client, getVer);
        QCOMPARE(getVerReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(getVerReply.arguments().size(), 1);
        QCOMPARE(getVerReply.arguments().at(0).value<QDBusVariant>().variant().toUInt(), 2u);

        QDBusMessage setVer = QDBusMessage::createMethodCall(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kPropertiesInterface), QStringLiteral("Set"));
        setVer << QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kGlobalShortcutsInterface)
               << QStringLiteral("version") << QVariant::fromValue(QDBusVariant(2u));
        const QDBusMessage setVerReply = callBlocking(*m_client, setVer);
        QCOMPARE(setVerReply.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(setVerReply.errorName(), QDBusError::errorString(QDBusError::PropertyReadOnly));

        // CreateSession forwards to shortcuts.createSession and exports Session object.
        const QString createReq = QStringLiteral("/org/freedesktop/portal/desktop/request/c1/create1");
        const QString sessionPath = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/s1");
        const QDBusMessage createReply = callBlocking(
            *m_client, makeCreateSessionMsg(m_serviceName, createReq, sessionPath, QStringLiteral("com.example.Chat")));
        QCOMPARE(createReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(createReply.arguments().size(), 2);
        QCOMPARE(createReply.arguments().at(0).toUInt(), 0u);
        QVERIFY(demarshalMap(createReply.arguments().at(1)).isEmpty());
        QCOMPARE(m_portal->sessionCount(), 1);
        QCOMPARE(m_shortcutsTarget->createdSessions.size(), 1);
        QCOMPARE(m_shortcutsTarget->createdSessions.first().first, sessionPath);
        QCOMPARE(m_shortcutsTarget->createdSessions.first().second, QStringLiteral("com.example.Chat"));

        // Verify Session.version == 1 via Properties.Get and GetAll.
        QDBusMessage getSessVer = QDBusMessage::createMethodCall(
            m_serviceName, sessionPath,
            QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kPropertiesInterface), QStringLiteral("Get"));
        getSessVer << QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kSessionInterface)
                   << QStringLiteral("version");
        const QDBusMessage getSessVerReply = callBlocking(*m_client, getSessVer);
        QCOMPARE(getSessVerReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!getSessVerReply.arguments().isEmpty());
        QCOMPARE(getSessVerReply.arguments().at(0).value<QDBusVariant>().variant().toUInt(), 1u);

        // BindShortcuts round-trips a(sa{sv}) cleanly on the D-Bus wire.
        PhosphorShellApp::PortalShortcutList inputShortcuts;
        inputShortcuts.append(PhosphorShellApp::PortalShortcut{
            .id = QStringLiteral("push_to_talk"),
            .data =
                QVariantMap{
                    {QStringLiteral("description"), QStringLiteral("Push to talk")},
                    {QStringLiteral("preferred_trigger"), QStringLiteral("CTRL+ALT+p")},
                },
        });
        inputShortcuts.append(PhosphorShellApp::PortalShortcut{
            .id = QStringLiteral("toggle_mute"),
            .data =
                QVariantMap{
                    {QStringLiteral("description"), QStringLiteral("Toggle microphone")},
                },
        });

        const QString bindReq = QStringLiteral("/org/freedesktop/portal/desktop/request/c1/bind1");
        const QDBusMessage bindReply =
            callBlocking(*m_client, makeBindShortcutsMsg(m_serviceName, bindReq, sessionPath, inputShortcuts));
        QCOMPARE(bindReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(bindReply.arguments().size(), 2);
        QCOMPARE(bindReply.arguments().at(0).toUInt(), 0u);

        const QVariantMap bindResults = demarshalMap(bindReply.arguments().at(1));
        QVERIFY(bindResults.contains(QStringLiteral("shortcuts")));
        const QVariant rawBound = bindResults.value(QStringLiteral("shortcuts"));
        QVERIFY(rawBound.canConvert<QDBusArgument>());
        const auto boundArg = rawBound.value<QDBusArgument>();
        QCOMPARE(boundArg.currentSignature(), QStringLiteral("a(sa{sv})"));
        const auto boundList = qdbus_cast<PhosphorShellApp::PortalShortcutList>(boundArg);
        QCOMPARE(boundList.size(), 2);
        QCOMPARE(boundList.at(0).id, QStringLiteral("push_to_talk"));
        QCOMPARE(boundList.at(0).data.value(QStringLiteral("description")).toString(), QStringLiteral("Push to talk"));
        QCOMPARE(boundList.at(0).data.value(QStringLiteral("trigger_description")).toString(),
                 QStringLiteral("Ctrl+Alt+P"));
        QCOMPARE(boundList.at(1).id, QStringLiteral("toggle_mute"));
        QCOMPARE(boundList.at(1).data.value(QStringLiteral("description")).toString(),
                 QStringLiteral("Toggle microphone"));
        QCOMPARE(boundList.at(1).data.value(QStringLiteral("trigger_description")).toString(), QString());

        // ListShortcuts returns the same a(sa{sv}) wire payload.
        const QString listReq = QStringLiteral("/org/freedesktop/portal/desktop/request/c1/list1");
        const QDBusMessage listReply =
            callBlocking(*m_client, makeListShortcutsMsg(m_serviceName, listReq, sessionPath));
        QCOMPARE(listReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(listReply.arguments().size(), 2);
        QCOMPARE(listReply.arguments().at(0).toUInt(), 0u);
        const QVariantMap listResults = demarshalMap(listReply.arguments().at(1));
        const auto listedArg = listResults.value(QStringLiteral("shortcuts")).value<QDBusArgument>();
        QCOMPARE(listedArg.currentSignature(), QStringLiteral("a(sa{sv})"));
        const auto listed = qdbus_cast<PhosphorShellApp::PortalShortcutList>(listedArg);
        QCOMPARE(listed, boundList);

        // Another D-Bus peer cannot bind, list, or close Client 1's session.
        const QDBusMessage deniedBind = callBlocking(
            *m_otherClient,
            makeBindShortcutsMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c2/b1"),
                                 sessionPath, inputShortcuts));
        QCOMPARE(deniedBind.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(deniedBind.errorName(), QDBusError::errorString(QDBusError::AccessDenied));

        const QDBusMessage deniedList = callBlocking(
            *m_otherClient,
            makeListShortcutsMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c2/l1"),
                                 sessionPath));
        QCOMPARE(deniedList.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(deniedList.errorName(), QDBusError::errorString(QDBusError::AccessDenied));

        const QDBusMessage deniedClose = callSessionClose(*m_otherClient, sessionPath);
        QCOMPARE(deniedClose.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(deniedClose.errorName(), QDBusError::errorString(QDBusError::AccessDenied));
        QCOMPARE(m_portal->sessionCount(), 1);

        // Client-initiated Session.Close closes remotely and does not emit Session.Closed.
        SignalReceiver rx;
        QVERIFY(m_client->connect(m_serviceName, sessionPath,
                                  QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kSessionInterface),
                                  QStringLiteral("Closed"), &rx, SLOT(onSessionClosed())));
        roundTripBus(*m_client);

        const QDBusMessage closeReply = callSessionClose(*m_client, sessionPath);
        QCOMPARE(closeReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(m_portal->sessionCount(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(m_shortcutsTarget->closedSessions.size(), 1, 2000);
        QCOMPARE(m_shortcutsTarget->closedSessions.first(), sessionPath);
        roundTripBus(*m_client);
        QCOMPARE(rx.closedCount, 0);
    }

    void ipcEventForwardingActivatedDeactivatedShortcutsChanged()
    {
        const QString sessionPath = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/ev1");
        const QDBusMessage createReply = callBlocking(
            *m_client,
            makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/evcreate"),
                                 sessionPath));
        QCOMPARE(createReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!createReply.arguments().isEmpty());
        QCOMPARE(createReply.arguments().at(0).toUInt(), 0u);

        SignalReceiver rx;
        QVERIFY(m_client->connect(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kGlobalShortcutsInterface),
            QStringLiteral("Activated"), &rx, SLOT(onActivated(QDBusObjectPath, QString, quint64, QVariantMap))));
        QVERIFY(m_client->connect(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kGlobalShortcutsInterface),
            QStringLiteral("Deactivated"), &rx, SLOT(onDeactivated(QDBusObjectPath, QString, quint64, QVariantMap))));
        QVERIFY(m_client->connect(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kGlobalShortcutsInterface),
            QStringLiteral("ShortcutsChanged"), &rx, SLOT(onShortcutsChangedMessage(QDBusMessage))));
        roundTripBus(*m_client);

        // Broadcast events for an unknown session must be ignored.
        m_shortcutsTarget->broadcastActivated(QStringLiteral("/org/freedesktop/portal/desktop/session/unknown/s99"),
                                              QStringLiteral("push_to_talk"), 100);

        // Broadcast Activated, Deactivated, and ShortcutsChanged for the active session.
        m_shortcutsTarget->broadcastActivated(sessionPath, QStringLiteral("push_to_talk"), 987654321);
        m_shortcutsTarget->broadcastDeactivated(sessionPath, QStringLiteral("push_to_talk"), 987654500);
        m_shortcutsTarget->broadcastShortcutsChanged(
            sessionPath,
            QVariantList{
                QVariantMap{
                    {QStringLiteral("id"), QStringLiteral("push_to_talk")},
                    {QStringLiteral("description"), QStringLiteral("Push to talk")},
                    {QStringLiteral("triggerDescription"), QStringLiteral("Super+Shift+P")},
                    {QStringLiteral("preferredTrigger"), QStringLiteral("LOGO+SHIFT+p")},
                    {QStringLiteral("bound"), true},
                },
            });

        QTRY_COMPARE_WITH_TIMEOUT(rx.activatedEvents.size(), 1, 2000);
        QCOMPARE(rx.activatedEvents.first().sessionHandle, sessionPath);
        QCOMPARE(rx.activatedEvents.first().shortcutId, QStringLiteral("push_to_talk"));
        QCOMPARE(rx.activatedEvents.first().timestamp, quint64{987654321u});
        QVERIFY(rx.activatedEvents.first().options.isEmpty());

        QTRY_COMPARE_WITH_TIMEOUT(rx.deactivatedEvents.size(), 1, 2000);
        QCOMPARE(rx.deactivatedEvents.first().sessionHandle, sessionPath);
        QCOMPARE(rx.deactivatedEvents.first().shortcutId, QStringLiteral("push_to_talk"));
        QCOMPARE(rx.deactivatedEvents.first().timestamp, quint64{987654500u});

        QTRY_COMPARE_WITH_TIMEOUT(rx.changedEvents.size(), 1, 2000);
        QCOMPARE(rx.changedEvents.first().sessionHandle, sessionPath);
        QCOMPARE(rx.changedEvents.first().wireSignature, QStringLiteral("a(sa{sv})"));
        QCOMPARE(rx.changedEvents.first().shortcuts.size(), 1);
        QCOMPARE(rx.changedEvents.first().shortcuts.first().id, QStringLiteral("push_to_talk"));
        QCOMPARE(rx.changedEvents.first().shortcuts.first().data.value(QStringLiteral("description")).toString(),
                 QStringLiteral("Push to talk"));
        QCOMPARE(
            rx.changedEvents.first().shortcuts.first().data.value(QStringLiteral("trigger_description")).toString(),
            QStringLiteral("Super+Shift+P"));
    }

    void requestCloseCancellationAndTimeout()
    {
        // Create a session for BindShortcuts / ListShortcuts cancellation tests.
        const QString sessionPath = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/cancel1");
        const QDBusMessage initCreate = callBlocking(
            *m_client,
            makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/c1"),
                                 sessionPath));
        QCOMPARE(initCreate.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!initCreate.arguments().isEmpty());
        QCOMPARE(initCreate.arguments().at(0).toUInt(), 0u);

        // Defer BindShortcuts on the IPC server, reject unauthorized Request.Close, then cancel via owner.
        QList<int> pendingCounts;
        QObject counter;
        connect(m_portal.get(), &PhosphorShellApp::GlobalShortcutsPortal::pendingRequestCountChanged, &counter, [&] {
            pendingCounts.append(m_portal->status().value(QStringLiteral("pendingRequestCount")).toInt());
        });
        m_shortcutsTarget->deferNextBind = true;
        const QString bindReq = QStringLiteral("/org/freedesktop/portal/desktop/request/c1/cancelbind");
        QDBusPendingCall bindPending =
            m_client->asyncCall(makeBindShortcutsMsg(m_serviceName, bindReq, sessionPath, {}));
        QTRY_VERIFY_WITH_TIMEOUT(m_shortcutsTarget->pendingBind.isValid(), 2000);

        const QDBusMessage deniedClose = callRequestClose(*m_otherClient, bindReq);
        QCOMPARE(deniedClose.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(deniedClose.errorName(), QDBusError::errorString(QDBusError::AccessDenied));

        QCOMPARE(callRequestClose(*m_client, bindReq).type(), QDBusMessage::ReplyMessage);
        QCOMPARE(pendingCounts, (QList<int>{1, 0}));

        QDBusPendingCallWatcher bindWatcher(bindPending);
        QSignalSpy bindDone(&bindWatcher, &QDBusPendingCallWatcher::finished);
        if (!bindWatcher.isFinished()) {
            QVERIFY(bindDone.wait(2000));
        }
        const QDBusMessage bindReply = bindPending.reply();
        QCOMPARE(bindReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!bindReply.arguments().isEmpty());
        QCOMPARE(bindReply.arguments().at(0).toUInt(), 1u);

        // Late IPC completion after cancellation must be ignored cleanly.
        m_shortcutsTarget->pendingBind.finish(QJsonArray{});
        roundTripBus(*m_client);

        // Canceling an in-flight CreateSession must send compensating closeSession if IPC later succeeds.
        m_shortcutsTarget->deferNextCreate = true;
        const QString canceledReq = QStringLiteral("/org/freedesktop/portal/desktop/request/c1/cancelcreate");
        const QString canceledSess = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/canceled");
        QDBusPendingCall createPending =
            m_client->asyncCall(makeCreateSessionMsg(m_serviceName, canceledReq, canceledSess));
        QTRY_VERIFY_WITH_TIMEOUT(m_shortcutsTarget->pendingCreate.isValid(), 2000);

        QCOMPARE(callRequestClose(*m_client, canceledReq).type(), QDBusMessage::ReplyMessage);
        QDBusPendingCallWatcher createWatcher(createPending);
        QSignalSpy createDone(&createWatcher, &QDBusPendingCallWatcher::finished);
        if (!createWatcher.isFinished()) {
            QVERIFY(createDone.wait(2000));
        }
        const QDBusMessage canceledCreateReply = createPending.reply();
        QCOMPARE(canceledCreateReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!canceledCreateReply.arguments().isEmpty());
        QCOMPARE(canceledCreateReply.arguments().at(0).toUInt(), 1u);
        QCOMPARE(m_portal->sessionCount(), 1);

        m_shortcutsTarget->completeDeferredCreate(true);
        QTRY_VERIFY_WITH_TIMEOUT(m_shortcutsTarget->closedSessions.contains(canceledSess), 2000);
        QVERIFY(!m_shortcutsTarget->sessions.contains(canceledSess));

        // Bounded request timeout returns portal response 2 cleanly.
        m_portal->setRequestTimeoutMs(60);
        m_shortcutsTarget->deferNextList = true;
        const QString timeoutReq = QStringLiteral("/org/freedesktop/portal/desktop/request/c1/timeoutlist");
        const QDBusMessage timeoutReply =
            callBlocking(*m_client, makeListShortcutsMsg(m_serviceName, timeoutReq, sessionPath));
        QCOMPARE(timeoutReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!timeoutReply.arguments().isEmpty());
        QCOMPARE(timeoutReply.arguments().at(0).toUInt(), 2u);
        m_shortcutsTarget->pendingList.finish(QJsonArray{});
    }

    void invalidArgumentsDuplicatesUnknownSessionsAndUnavailableIpc()
    {
        // Invalid object paths and handle == session_handle.
        QCOMPARE(callBlocking(*m_client,
                              makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop"),
                                                   QStringLiteral("/org/freedesktop/portal/desktop/session/c1/a")))
                     .errorName(),
                 QDBusError::errorString(QDBusError::InvalidArgs));
        QCOMPARE(callBlocking(*m_client,
                              makeCreateSessionMsg(m_serviceName,
                                                   QStringLiteral("/org/freedesktop/portal/desktop/session/c1/same"),
                                                   QStringLiteral("/org/freedesktop/portal/desktop/session/c1/same")))
                     .errorName(),
                 QDBusError::errorString(QDBusError::InvalidArgs));

        // Duplicate session rejection.
        const QString s1 = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/dup1");
        const QDBusMessage dupInit = callBlocking(
            *m_client,
            makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/d1"), s1));
        QCOMPARE(dupInit.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!dupInit.arguments().isEmpty());
        QCOMPARE(dupInit.arguments().at(0).toUInt(), 0u);
        QCOMPARE(callBlocking(*m_client,
                              makeCreateSessionMsg(m_serviceName,
                                                   QStringLiteral("/org/freedesktop/portal/desktop/request/c1/d2"), s1))
                     .errorName(),
                 QDBusError::errorString(QDBusError::InvalidArgs));

        // Unknown session in BindShortcuts and ListShortcuts.
        const QString unknownSess = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/doesnotexist");
        QCOMPARE(callBlocking(*m_client,
                              makeBindShortcutsMsg(m_serviceName,
                                                   QStringLiteral("/org/freedesktop/portal/desktop/request/c1/ub1"),
                                                   unknownSess, {}))
                     .errorName(),
                 QDBusError::errorString(QDBusError::InvalidArgs));
        QCOMPARE(callBlocking(*m_client,
                              makeListShortcutsMsg(m_serviceName,
                                                   QStringLiteral("/org/freedesktop/portal/desktop/request/c1/ul1"),
                                                   unknownSess))
                     .errorName(),
                 QDBusError::errorString(QDBusError::InvalidArgs));

        // Malformed shortcut entries (empty id, duplicate id, non-string description / preferred_trigger).
        PhosphorShellApp::PortalShortcutList emptyIdList{
            PhosphorShellApp::PortalShortcut{QString(), {}},
        };
        QCOMPARE(callBlocking(*m_client,
                              makeBindShortcutsMsg(m_serviceName,
                                                   QStringLiteral("/org/freedesktop/portal/desktop/request/c1/bad1"),
                                                   s1, emptyIdList))
                     .errorName(),
                 QDBusError::errorString(QDBusError::InvalidArgs));

        PhosphorShellApp::PortalShortcutList dupIdList{
            PhosphorShellApp::PortalShortcut{QStringLiteral("dup"), {}},
            PhosphorShellApp::PortalShortcut{QStringLiteral("dup"), {}},
        };
        QCOMPARE(callBlocking(*m_client,
                              makeBindShortcutsMsg(m_serviceName,
                                                   QStringLiteral("/org/freedesktop/portal/desktop/request/c1/bad2"),
                                                   s1, dupIdList))
                     .errorName(),
                 QDBusError::errorString(QDBusError::InvalidArgs));

        PhosphorShellApp::PortalShortcutList badDescList{
            PhosphorShellApp::PortalShortcut{QStringLiteral("ok"), QVariantMap{{QStringLiteral("description"), 42}}},
        };
        QCOMPARE(callBlocking(*m_client,
                              makeBindShortcutsMsg(m_serviceName,
                                                   QStringLiteral("/org/freedesktop/portal/desktop/request/c1/bad3"),
                                                   s1, badDescList))
                     .errorName(),
                 QDBusError::errorString(QDBusError::InvalidArgs));

        PhosphorShellApp::PortalShortcutList badPrefList{
            PhosphorShellApp::PortalShortcut{QStringLiteral("ok"),
                                             QVariantMap{{QStringLiteral("preferred_trigger"), 99}}},
        };
        QCOMPARE(callBlocking(*m_client,
                              makeBindShortcutsMsg(m_serviceName,
                                                   QStringLiteral("/org/freedesktop/portal/desktop/request/c1/bad4"),
                                                   s1, badPrefList))
                     .errorName(),
                 QDBusError::errorString(QDBusError::InvalidArgs));

        // Oversized a(sa{sv}) payload (>128 shortcuts) is rejected early with InvalidArgs.
        PhosphorShellApp::PortalShortcutList overCapList;
        overCapList.reserve(static_cast<qsizetype>(PhosphorShellApp::GlobalShortcutsPortal::kMaxShortcutsPerSession)
                            + 1);
        for (std::size_t i = 0; i <= PhosphorShellApp::GlobalShortcutsPortal::kMaxShortcutsPerSession; ++i) {
            overCapList.append(PhosphorShellApp::PortalShortcut{
                QStringLiteral("id_%1").arg(i),
                QVariantMap{{QStringLiteral("description"), QStringLiteral("Desc")}},
            });
        }
        const QDBusMessage overCapReply = callBlocking(
            *m_client,
            makeBindShortcutsMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/bad5"), s1,
                                 overCapList));
        QCOMPARE(overCapReply.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(overCapReply.errorName(), QDBusError::errorString(QDBusError::InvalidArgs));

        // Unavailable Phosphor IPC (empty socket path) returns portal response 2 without leaking a session.
        const QString inertService = QStringLiteral("org.freedesktop.impl.portal.desktop.testgsinert");
        auto inertConn = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("gs-inert-conn")));
        auto cleanupInert = qScopeGuard([&]() {
            inertConn.reset();
            QDBusConnection::disconnectFromBus(QStringLiteral("gs-inert-conn"));
        });
        QVERIFY(inertConn->isConnected());
        PhosphorShellApp::GlobalShortcutsPortal inertPortal(*inertConn, inertService);
        inertPortal.setSocketPathOverride(QString());
        inertPortal.start();
        QVERIFY(!inertPortal.isIpcAvailable());
        QVERIFY(!inertPortal.isIpcConnected());
        QVERIFY(inertPortal.registerPortal());

        const QDBusMessage noIpcReply = callBlocking(
            *m_client,
            makeCreateSessionMsg(inertService, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/noipc"),
                                 QStringLiteral("/org/freedesktop/portal/desktop/session/c1/noipc")));
        QCOMPARE(noIpcReply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(noIpcReply.arguments().size(), 2);
        QCOMPARE(noIpcReply.arguments().at(0).toUInt(), 2u);
        QCOMPARE(inertPortal.sessionCount(), 0);
        inertPortal.unregisterPortal();
    }

    void ipcDisconnectClosesActiveSessionsAndPeerDisconnectCleansUp()
    {
        // Session 1 owned by m_client.
        const QString s1 = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/disc1");
        const QDBusMessage create1 = callBlocking(
            *m_client,
            makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/dc1"), s1));
        QCOMPARE(create1.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!create1.arguments().isEmpty());
        QCOMPARE(create1.arguments().at(0).toUInt(), 0u);

        // Session 2 owned by an ephemeral D-Bus peer.
        auto ephemeral =
            std::make_unique<QDBusConnection>(QDBusConnection::connectToBus(m_address, QStringLiteral("gs-ephemeral")));
        auto cleanupEphemeral = qScopeGuard([&]() {
            ephemeral.reset();
            QDBusConnection::disconnectFromBus(QStringLiteral("gs-ephemeral"));
        });
        QVERIFY(ephemeral->isConnected());

        const QString s2 = QStringLiteral("/org/freedesktop/portal/desktop/session/eph/disc2");
        const QDBusMessage create2 = callBlocking(
            *ephemeral,
            makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/eph/dc2"), s2));
        QCOMPARE(create2.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!create2.arguments().isEmpty());
        QCOMPARE(create2.arguments().at(0).toUInt(), 0u);
        QCOMPARE(m_portal->sessionCount(), 2);

        // Disconnecting the ephemeral peer closes s2 in both Lambent and Phosphor.
        ephemeral.reset();
        QDBusConnection::disconnectFromBus(QStringLiteral("gs-ephemeral"));
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->sessionCount(), 1, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(m_shortcutsTarget->closedSessions.contains(s2), 2000);
        QVERIFY(!m_shortcutsTarget->sessions.contains(s2));

        // Subscribe m_client to Session.Closed on s1, then drop Phosphor IPC.
        // Verify mutate-before-emit: slots see both ipcConnected==false and sessionCount==0.
        bool sawCleanStateOnIpcChanged = false;
        bool sawCleanStateOnCountChanged = false;
        QObject::connect(m_portal.get(), &PhosphorShellApp::GlobalShortcutsPortal::ipcConnectedChanged, this, [&]() {
            if (!m_portal->isIpcConnected() && m_portal->sessionCount() == 0) {
                sawCleanStateOnIpcChanged = true;
            }
        });
        QObject::connect(m_portal.get(), &PhosphorShellApp::GlobalShortcutsPortal::sessionCountChanged, this, [&]() {
            if (!m_portal->isIpcConnected() && m_portal->sessionCount() == 0) {
                sawCleanStateOnCountChanged = true;
            }
        });

        SignalReceiver rx;
        QVERIFY(m_client->connect(m_serviceName, s1,
                                  QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kSessionInterface),
                                  QStringLiteral("Closed"), &rx, SLOT(onSessionClosed())));
        roundTripBus(*m_client);

        m_router->stop();
        QTRY_VERIFY_WITH_TIMEOUT(!m_portal->isIpcConnected(), 2000);
        QCOMPARE(m_portal->sessionCount(), 0);
        QVERIFY(sawCleanStateOnIpcChanged);
        QVERIFY(sawCleanStateOnCountChanged);
        QTRY_COMPARE_WITH_TIMEOUT(rx.closedCount, 1, 2000);

        // Restarting Phosphor IPC reconnects cleanly and accepts new sessions.
        m_shortcutsTarget->sessions.clear();
        QVERIFY(m_router->start(m_socketPath));
        QTRY_VERIFY_WITH_TIMEOUT(m_portal->isIpcConnected(), 3000);

        const QString s3 = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/after_reconnect");
        const QDBusMessage reconnectReply = callBlocking(
            *m_client,
            makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/rc1"), s3));
        QCOMPARE(reconnectReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!reconnectReply.arguments().isEmpty());
        QCOMPARE(reconnectReply.arguments().at(0).toUInt(), 0u);
        QCOMPARE(m_portal->sessionCount(), 1);
    }

    void gracefulStopClosesRemoteSessionsAndConnectingCreateSessionRace()
    {
        // Create an active session and verify stop() flushes closeSession to Phosphor IPC.
        const QString s1 = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/stop1");
        const QDBusMessage c1 = callBlocking(
            *m_client,
            makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/st1"), s1));
        QCOMPARE(c1.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!c1.arguments().isEmpty());
        QCOMPARE(c1.arguments().at(0).toUInt(), 0u);
        QVERIFY(m_shortcutsTarget->sessions.contains(s1));

        SignalReceiver rx;
        QVERIFY(m_client->connect(m_serviceName, s1,
                                  QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kSessionInterface),
                                  QStringLiteral("Closed"), &rx, SLOT(onSessionClosed())));
        roundTripBus(*m_client);

        bool sawCleanStateOnStopCount = false;
        bool sawCleanStateOnStopIpc = false;
        QObject::connect(m_portal.get(), &PhosphorShellApp::GlobalShortcutsPortal::sessionCountChanged, this, [&]() {
            if (!m_portal->isIpcConnected() && m_portal->sessionCount() == 0) {
                sawCleanStateOnStopCount = true;
            }
        });
        QObject::connect(m_portal.get(), &PhosphorShellApp::GlobalShortcutsPortal::ipcConnectedChanged, this, [&]() {
            if (!m_portal->isIpcConnected() && m_portal->sessionCount() == 0) {
                sawCleanStateOnStopIpc = true;
            }
        });

        m_portal->stop();
        QVERIFY(!m_portal->isIpcConnected());
        QCOMPARE(m_portal->sessionCount(), 0);
        QVERIFY(sawCleanStateOnStopCount);
        QVERIFY(sawCleanStateOnStopIpc);
        QTRY_COMPARE_WITH_TIMEOUT(rx.closedCount, 1, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(m_shortcutsTarget->closedSessions.contains(s1), 2000);
        QVERIFY(!m_shortcutsTarget->sessions.contains(s1));

        // CreateSession issued while IpcClient is still connecting (before queued connected() fires)
        // must succeed, transition ipcConnected to true, and still receive Activated broadcasts.
        const QString raceService = QStringLiteral("org.freedesktop.impl.portal.desktop.testgsrace");
        auto raceConn =
            std::make_unique<QDBusConnection>(QDBusConnection::connectToBus(m_address, QStringLiteral("gs-race-conn")));
        auto cleanupRace = qScopeGuard([&]() {
            raceConn.reset();
            QDBusConnection::disconnectFromBus(QStringLiteral("gs-race-conn"));
        });
        QVERIFY(raceConn->isConnected());

        PhosphorShellApp::GlobalShortcutsPortal racePortal(*raceConn, raceService);
        racePortal.setSocketPathOverride(m_socketPath);
        QVERIFY(racePortal.registerPortal());
        racePortal.start();
        QVERIFY(!racePortal.isIpcConnected());

        const QString raceSess = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/race1");
        const QDBusMessage raceReply = callBlocking(
            *m_client,
            makeCreateSessionMsg(raceService, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/race1"),
                                 raceSess));
        QCOMPARE(raceReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!raceReply.arguments().isEmpty());
        QCOMPARE(raceReply.arguments().at(0).toUInt(), 0u);
        QVERIFY(racePortal.isIpcConnected());
        QCOMPARE(racePortal.sessionCount(), 1);

        SignalReceiver raceRx;
        QVERIFY(m_client->connect(
            raceService, QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kGlobalShortcutsInterface),
            QStringLiteral("Activated"), &raceRx, SLOT(onActivated(QDBusObjectPath, QString, quint64, QVariantMap))));
        roundTripBus(*m_client);
        QTest::qWait(50);

        m_shortcutsTarget->broadcastActivated(raceSess, QStringLiteral("ptt"), 4242);
        QTRY_COMPARE_WITH_TIMEOUT(raceRx.activatedEvents.size(), 1, 2000);
        QCOMPARE(raceRx.activatedEvents.first().sessionHandle, raceSess);
        QCOMPARE(raceRx.activatedEvents.first().shortcutId, QStringLiteral("ptt"));
        QCOMPARE(raceRx.activatedEvents.first().timestamp, quint64{4242u});

        racePortal.unregisterPortal();
    }

    void sharedPortalDesktopHostCoexistence()
    {
        const QString sharedService = QStringLiteral("org.freedesktop.impl.portal.desktop.testgsshared");
        auto hostConn = std::make_unique<QDBusConnection>(
            QDBusConnection::connectToBus(m_address, QStringLiteral("gs-shared-host")));
        auto cleanupConn = qScopeGuard([&]() {
            hostConn.reset();
            QDBusConnection::disconnectFromBus(QStringLiteral("gs-shared-host"));
        });
        QVERIFY(hostConn->isConnected());

        PhosphorShellApp::IdleController idle(m_tempDir->filePath(QStringLiteral("idle.json")), noopPowerBackend());
        PhosphorShellApp::PortalDesktopHost host(*hostConn, sharedService);
        PhosphorShellApp::FileChooserPortal fileChooser(*hostConn, sharedService);
        PhosphorShellApp::IdleHolds idleHolds(&idle, *hostConn);
        PhosphorShellApp::InhibitPortal inhibit(*hostConn, sharedService, &idleHolds);
        PhosphorShellApp::GlobalShortcutsPortal globalShortcuts(*hostConn, sharedService);
        globalShortcuts.setSocketPathOverride(m_socketPath);
        globalShortcuts.start();
        QTRY_VERIFY_WITH_TIMEOUT(globalShortcuts.isIpcConnected(), 2000);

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
        host.addInterface(
            QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kGlobalShortcutsInterface),
            PhosphorShellApp::GlobalShortcutsPortal::desktopIntrospectionXml(), &globalShortcuts,
            [&globalShortcuts](const QDBusMessage& msg) {
                return globalShortcuts.handleDesktopMessage(msg);
            },
            &PhosphorShellApp::GlobalShortcutsPortal::desktopProperties);
        QObject::connect(&host, &PhosphorShellApp::PortalDesktopHost::registeredChanged, &fileChooser, [&]() {
            fileChooser.setExternallyRegistered(host.isRegistered());
        });
        QObject::connect(&host, &PhosphorShellApp::PortalDesktopHost::registeredChanged, &inhibit, [&]() {
            inhibit.setExternallyRegistered(host.isRegistered());
        });
        QObject::connect(&host, &PhosphorShellApp::PortalDesktopHost::registeredChanged, &globalShortcuts, [&]() {
            globalShortcuts.setExternallyRegistered(host.isRegistered());
        });

        QVERIFY(host.registerPortal());
        QVERIFY(globalShortcuts.isRegistered());

        // Introspect /org/freedesktop/portal/desktop: all three interfaces must appear.
        QDBusMessage introspectMsg = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QStringLiteral("org.freedesktop.DBus.Introspectable"), QStringLiteral("Introspect"));
        const QDBusMessage introspectReply = callBlocking(*m_client, introspectMsg);
        QCOMPARE(introspectReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!introspectReply.arguments().isEmpty());
        const QString xml = introspectReply.arguments().at(0).toString();
        QVERIFY(xml.contains(QLatin1String("org.freedesktop.impl.portal.FileChooser")));
        QVERIFY(xml.contains(QLatin1String("org.freedesktop.impl.portal.Inhibit")));
        QVERIFY(xml.contains(QLatin1String("org.freedesktop.impl.portal.GlobalShortcuts")));
        QVERIFY(xml.contains(QLatin1String("ConfigureShortcuts")));

        // Per-interface version properties remain distinct (Inhibit=3, GlobalShortcuts=2).
        QDBusMessage getInh = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kPropertiesInterface), QStringLiteral("Get"));
        getInh << QString::fromLatin1(PhosphorShellApp::InhibitPortal::kInhibitInterface) << QStringLiteral("version");
        const QDBusMessage getInhReply = callBlocking(*m_client, getInh);
        QCOMPARE(getInhReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!getInhReply.arguments().isEmpty());
        QCOMPARE(getInhReply.arguments().at(0).value<QDBusVariant>().variant().toUInt(), 3u);

        QDBusMessage getGs = QDBusMessage::createMethodCall(
            sharedService, QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::PortalDesktopHost::kPropertiesInterface), QStringLiteral("Get"));
        getGs << QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kGlobalShortcutsInterface)
              << QStringLiteral("version");
        const QDBusMessage getGsReply = callBlocking(*m_client, getGs);
        QCOMPARE(getGsReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!getGsReply.arguments().isEmpty());
        QCOMPARE(getGsReply.arguments().at(0).value<QDBusVariant>().variant().toUInt(), 2u);

        // Create a GlobalShortcuts session on the shared host and verify unregisterPortal tears it down.
        const QString sharedSess = QStringLiteral("/org/freedesktop/portal/desktop/session/shared/gs1");
        const QDBusMessage sharedCreate = callBlocking(
            *m_client,
            makeCreateSessionMsg(sharedService, QStringLiteral("/org/freedesktop/portal/desktop/request/shared/gs1"),
                                 sharedSess));
        QCOMPARE(sharedCreate.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!sharedCreate.arguments().isEmpty());
        QCOMPARE(sharedCreate.arguments().at(0).toUInt(), 0u);
        QCOMPARE(globalShortcuts.sessionCount(), 1);

        SignalReceiver rx;
        QVERIFY(m_client->connect(sharedService, sharedSess,
                                  QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kSessionInterface),
                                  QStringLiteral("Closed"), &rx, SLOT(onSessionClosed())));
        roundTripBus(*m_client);

        host.unregisterPortal();
        QVERIFY(!globalShortcuts.isRegistered());
        QCOMPARE(globalShortcuts.sessionCount(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(rx.closedCount, 1, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(m_shortcutsTarget->closedSessions.contains(sharedSess), 2000);
    }

    void configureShortcutsRebindClearResetAndShortcutsChanged()
    {
        const QString sessionPath = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/cfg1");
        const QDBusMessage createReply = callBlocking(
            *m_client,
            makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/cfgc1"),
                                 sessionPath, QStringLiteral("org.example.Voice")));
        QCOMPARE(createReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!createReply.arguments().isEmpty());
        QCOMPARE(createReply.arguments().at(0).toUInt(), 0u);

        PhosphorShellApp::PortalShortcutList initialShortcuts{
            PhosphorShellApp::PortalShortcut{
                .id = QStringLiteral("push_to_talk"),
                .data =
                    QVariantMap{
                        {QStringLiteral("description"), QStringLiteral("Push to talk")},
                        {QStringLiteral("preferred_trigger"), QStringLiteral("CTRL+ALT+p")},
                    },
            },
            PhosphorShellApp::PortalShortcut{
                .id = QStringLiteral("toggle_mute"),
                .data =
                    QVariantMap{
                        {QStringLiteral("description"), QStringLiteral("Toggle mute")},
                    },
            },
        };
        const QDBusMessage bindReply = callBlocking(
            *m_client,
            makeBindShortcutsMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/cfgb1"),
                                 sessionPath, initialShortcuts));
        QCOMPARE(bindReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!bindReply.arguments().isEmpty());
        QCOMPARE(bindReply.arguments().at(0).toUInt(), 0u);

        SignalReceiver rx;
        QVERIFY(m_client->connect(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kGlobalShortcutsInterface),
            QStringLiteral("ShortcutsChanged"), &rx, SLOT(onShortcutsChangedMessage(QDBusMessage))));
        roundTripBus(*m_client);

        // ConfigureShortcuts returns a void reply and opens dialog state with the session's shortcuts.
        const QDBusMessage cfgReply = callBlocking(
            *m_client,
            makeConfigureShortcutsMsg(m_serviceName, sessionPath, QStringLiteral("wayland:win42"),
                                      QVariantMap{{QStringLiteral("activation_token"), QStringLiteral("tok-1")}}));
        QCOMPARE(cfgReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(cfgReply.arguments().isEmpty());
        QVERIFY(m_portal->isConfigureOpen());
        QCOMPARE(m_portal->configureSessionHandle(), sessionPath);
        QCOMPARE(m_portal->configureAppId(), QStringLiteral("org.example.Voice"));
        QCOMPARE(m_portal->configureParentWindow(), QStringLiteral("wayland:win42"));
        QCOMPARE(m_portal->configureShortcuts().size(), 2);
        QCOMPARE(m_portal->configureShortcuts().at(0).toMap().value(QStringLiteral("trigger")).toString(),
                 QStringLiteral("CTRL+ALT+p"));
        QCOMPARE(m_portal->configureShortcuts().at(0).toMap().value(QStringLiteral("triggerDescription")).toString(),
                 QStringLiteral("Ctrl+Alt+P"));
        QCOMPARE(m_portal->configureShortcuts().at(1).toMap().value(QStringLiteral("trigger")).toString(), QString());

        // Plain letter without Ctrl/Alt/Super is rejected with a clear error message.
        QVERIFY(!m_portal->captureConfigureShortcutKey(QStringLiteral("toggle_mute"), Qt::Key_M, Qt::NoModifier));
        QVERIFY(!m_portal->configureError().isEmpty());
        // Standalone modifier key is ignored cleanly.
        QVERIFY(m_portal->isModifierKey(Qt::Key_Control));
        QVERIFY(!m_portal->captureConfigureShortcutKey(QStringLiteral("toggle_mute"), Qt::Key_Control,
                                                       Qt::ControlModifier));

        // Duplicate trigger within the session is flagged as a conflict and blocks commitConfigure().
        QVERIFY(
            m_portal->setConfigureShortcutTrigger(QStringLiteral("toggle_mute"), QStringLiteral("<Control><Alt>P")));
        QVERIFY(m_portal->configureHasConflicts());
        QVERIFY(!m_portal->commitConfigure());

        // Capture a distinct key combo via Qt key + modifiers (Super+Shift+M) and clear push_to_talk.
        QVERIFY(m_portal->captureConfigureShortcutKey(QStringLiteral("toggle_mute"), Qt::Key_M,
                                                      Qt::MetaModifier | Qt::ShiftModifier));
        QVERIFY(!m_portal->configureHasConflicts());
        QVERIFY(m_portal->configureError().isEmpty());
        QVERIFY(m_portal->setConfigureShortcutTrigger(QStringLiteral("push_to_talk"), QString()));
        QVERIFY(m_portal->configureHasChanges());

        // Reset push_to_talk back to original, then clear it again to verify reset works.
        QVERIFY(m_portal->resetConfigureShortcut(QStringLiteral("push_to_talk")));
        QCOMPARE(m_portal->configureShortcuts().at(0).toMap().value(QStringLiteral("trigger")).toString(),
                 QStringLiteral("CTRL+ALT+p"));
        QVERIFY(m_portal->setConfigureShortcutTrigger(QStringLiteral("push_to_talk"), QString()));

        // Commit to Phosphor (mock without IPC shortcutsChanged broadcast): updates IPC, closes dialog, emits once.
        const int bindsBefore = m_shortcutsTarget->bindCalls.size();
        QVERIFY(m_portal->commitConfigure());
        QTRY_VERIFY_WITH_TIMEOUT(!m_portal->isConfigureOpen(), 2000);
        QCOMPARE(m_shortcutsTarget->bindCalls.size(), bindsBefore + 1);
        QTRY_COMPARE_WITH_TIMEOUT(rx.changedEvents.size(), 1, 2000);
        QCOMPARE(rx.changedEvents.first().sessionHandle, sessionPath);
        QCOMPARE(rx.changedEvents.first().wireSignature, QStringLiteral("a(sa{sv})"));
        QCOMPARE(rx.changedEvents.first().shortcuts.size(), 2);
        QCOMPARE(rx.changedEvents.first().shortcuts.at(0).id, QStringLiteral("push_to_talk"));
        QCOMPARE(rx.changedEvents.first().shortcuts.at(0).data.value(QStringLiteral("trigger_description")).toString(),
                 QString());
        QCOMPARE(rx.changedEvents.first().shortcuts.at(1).id, QStringLiteral("toggle_mute"));
        QCOMPARE(rx.changedEvents.first().shortcuts.at(1).data.value(QStringLiteral("trigger_description")).toString(),
                 QStringLiteral("Super+Shift+M"));

        // ListShortcuts reflects the updated bindings.
        const QDBusMessage listReply = callBlocking(
            *m_client,
            makeListShortcutsMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/cfgl1"),
                                 sessionPath));
        QCOMPARE(listReply.type(), QDBusMessage::ReplyMessage);
        QVERIFY(listReply.arguments().size() >= 2);
        const QVariantMap listResults = demarshalMap(listReply.arguments().at(1));
        const auto listed = qdbus_cast<PhosphorShellApp::PortalShortcutList>(
            listResults.value(QStringLiteral("shortcuts")).value<QDBusArgument>());
        QCOMPARE(listed, rx.changedEvents.first().shortcuts);

        // Re-open and commit via applyConfiguredShortcuts with real-Phosphor-style broadcastChangeOnBind=true:
        // ShortcutsChanged must still be emitted exactly once (deduplicated).
        m_shortcutsTarget->broadcastChangeOnBind = true;
        const QDBusMessage cfgReply2 = callBlocking(*m_client, makeConfigureShortcutsMsg(m_serviceName, sessionPath));
        QCOMPARE(cfgReply2.type(), QDBusMessage::ReplyMessage);
        QVERIFY(m_portal->isConfigureOpen());
        QVERIFY(m_portal->applyConfiguredShortcuts(QVariantList{
            QVariantMap{{QStringLiteral("id"), QStringLiteral("push_to_talk")},
                        {QStringLiteral("trigger"), QStringLiteral("CTRL+ALT+p")}},
        }));
        QTRY_VERIFY_WITH_TIMEOUT(!m_portal->isConfigureOpen(), 2000);
        QTRY_COMPARE_WITH_TIMEOUT(rx.changedEvents.size(), 2, 2000);
        roundTripBus(*m_client);
        QTest::qWait(50);
        QCOMPARE(rx.changedEvents.size(), 2);
        QCOMPARE(rx.changedEvents.last().shortcuts.at(0).data.value(QStringLiteral("trigger_description")).toString(),
                 QStringLiteral("Ctrl+Alt+P"));
    }

    void configureShortcutsCancelErrorsConflictAndConcurrentCalls()
    {
        const QString s1 = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/cfgerr1");
        const QString s2 = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/cfgerr2");
        const QDBusMessage ce1 = callBlocking(
            *m_client,
            makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/ce1"), s1));
        QCOMPARE(ce1.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!ce1.arguments().isEmpty());
        QCOMPARE(ce1.arguments().at(0).toUInt(), 0u);

        const QDBusMessage ce2 = callBlocking(
            *m_client,
            makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/ce2"), s2));
        QCOMPARE(ce2.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!ce2.arguments().isEmpty());
        QCOMPARE(ce2.arguments().at(0).toUInt(), 0u);

        PhosphorShellApp::PortalShortcutList shortcuts{
            PhosphorShellApp::PortalShortcut{
                .id = QStringLiteral("action1"),
                .data = QVariantMap{{QStringLiteral("description"), QStringLiteral("Action One")},
                                    {QStringLiteral("preferred_trigger"), QStringLiteral("CTRL+ALT+p")}},
            },
        };
        const QDBusMessage ceb1 = callBlocking(
            *m_client,
            makeBindShortcutsMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/ceb1"), s1,
                                 shortcuts));
        QCOMPARE(ceb1.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!ceb1.arguments().isEmpty());
        QCOMPARE(ceb1.arguments().at(0).toUInt(), 0u);

        // Unknown session -> InvalidArgs.
        const QDBusMessage unknownReply =
            callBlocking(*m_client,
                         makeConfigureShortcutsMsg(m_serviceName,
                                                   QStringLiteral("/org/freedesktop/portal/desktop/session/c1/nope")));
        QCOMPARE(unknownReply.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(unknownReply.errorName(), QDBusError::errorString(QDBusError::InvalidArgs));

        // Unauthorized peer -> AccessDenied.
        const QDBusMessage deniedReply = callBlocking(*m_otherClient, makeConfigureShortcutsMsg(m_serviceName, s1));
        QCOMPARE(deniedReply.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(deniedReply.errorName(), QDBusError::errorString(QDBusError::AccessDenied));

        // Invalid activation_token type -> InvalidArgs.
        const QDBusMessage badTokenReply =
            callBlocking(*m_client,
                         makeConfigureShortcutsMsg(m_serviceName, s1, QStringLiteral("wayland:w1"),
                                                   QVariantMap{{QStringLiteral("activation_token"), 123}}));
        QCOMPARE(badTokenReply.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(badTokenReply.errorName(), QDBusError::errorString(QDBusError::InvalidArgs));

        SignalReceiver rx;
        QVERIFY(m_client->connect(
            m_serviceName, QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kDesktopObjectPath),
            QString::fromLatin1(PhosphorShellApp::GlobalShortcutsPortal::kGlobalShortcutsInterface),
            QStringLiteral("ShortcutsChanged"), &rx, SLOT(onShortcutsChangedMessage(QDBusMessage))));
        roundTripBus(*m_client);

        // Open ConfigureShortcuts for s1.
        QCOMPARE(callBlocking(*m_client, makeConfigureShortcutsMsg(m_serviceName, s1)).type(),
                 QDBusMessage::ReplyMessage);
        QVERIFY(m_portal->isConfigureOpen());

        // Re-entrant ConfigureShortcuts for SAME session focuses without error or state loss.
        QSignalSpy focusSpy(m_portal.get(), &PhosphorShellApp::GlobalShortcutsPortal::configureFocusRequested);
        QCOMPARE(
            callBlocking(*m_client, makeConfigureShortcutsMsg(m_serviceName, s1, QStringLiteral("wayland:w2"))).type(),
            QDBusMessage::ReplyMessage);
        QCOMPARE(focusSpy.count(), 1);
        QCOMPARE(m_portal->configureParentWindow(), QStringLiteral("wayland:w2"));

        // Concurrent ConfigureShortcuts for DIFFERENT session is rejected cleanly without disturbing s1.
        const QDBusMessage busyReply = callBlocking(*m_client, makeConfigureShortcutsMsg(m_serviceName, s2));
        QCOMPARE(busyReply.type(), QDBusMessage::ErrorMessage);
        QCOMPARE(busyReply.errorName(), QDBusError::errorString(QDBusError::Failed));
        QVERIFY(m_portal->isConfigureOpen());
        QCOMPARE(m_portal->configureSessionHandle(), s1);

        // Cancel makes NO IPC write and emits NO ShortcutsChanged.
        const int bindsBeforeCancel = m_shortcutsTarget->bindCalls.size();
        QVERIFY(m_portal->setConfigureShortcutTrigger(QStringLiteral("action1"), QStringLiteral("LOGO+SHIFT+m")));
        m_portal->cancelConfigure();
        QVERIFY(!m_portal->isConfigureOpen());
        roundTripBus(*m_client);
        QCOMPARE(m_shortcutsTarget->bindCalls.size(), bindsBeforeCancel);
        QCOMPARE(rx.changedEvents.size(), 0);

        // Re-open and simulate IPC bind failure: dialog stays open with error, stored bindings unchanged.
        QCOMPARE(callBlocking(*m_client, makeConfigureShortcutsMsg(m_serviceName, s1)).type(),
                 QDBusMessage::ReplyMessage);
        QVERIFY(m_portal->isConfigureOpen());
        m_shortcutsTarget->failNextBind = true;
        QVERIFY(m_portal->setConfigureShortcutTrigger(QStringLiteral("action1"), QStringLiteral("LOGO+SHIFT+m")));
        QVERIFY(m_portal->commitConfigure());
        QTRY_VERIFY_WITH_TIMEOUT(!m_portal->isConfigureSaving(), 2000);
        QVERIFY(m_portal->isConfigureOpen());
        QVERIFY(!m_portal->configureError().isEmpty());
        QCOMPARE(rx.changedEvents.size(), 0);

        // Simulate compositor trigger conflict (bound=false for requested trigger):
        // surfaces error, stays open, preserves pre-dialog originalTrigger, and rolls back Phosphor.
        m_shortcutsTarget->conflictTrigger = QStringLiteral("LOGO+SHIFT+m");
        QVERIFY(m_portal->commitConfigure());
        QTRY_VERIFY_WITH_TIMEOUT(!m_portal->isConfigureSaving(), 2000);
        QVERIFY(m_portal->isConfigureOpen());
        QVERIFY(m_portal->configureError().contains(QLatin1String("conflicts")));
        QCOMPARE(m_portal->configureShortcuts().at(0).toMap().value(QStringLiteral("originalTrigger")).toString(),
                 QStringLiteral("CTRL+ALT+p"));
        roundTripBus(*m_client);
        QCOMPARE(rx.changedEvents.size(), 0);
        m_shortcutsTarget->conflictTrigger.clear();
        m_portal->cancelConfigure();
        QVERIFY(!m_portal->isConfigureOpen());

        // ListShortcuts still reports the rolled-back pre-dialog binding ("Ctrl+Alt+P").
        const QDBusMessage afterRollbackList =
            callBlocking(*m_client,
                         makeListShortcutsMsg(m_serviceName,
                                              QStringLiteral("/org/freedesktop/portal/desktop/request/c1/cerb1"), s1));
        QCOMPARE(afterRollbackList.type(), QDBusMessage::ReplyMessage);
        QVERIFY(afterRollbackList.arguments().size() >= 2);
        const QVariantMap rbResults = demarshalMap(afterRollbackList.arguments().at(1));
        const auto rbListed = qdbus_cast<PhosphorShellApp::PortalShortcutList>(
            rbResults.value(QStringLiteral("shortcuts")).value<QDBusArgument>());
        QCOMPARE(rbListed.size(), 1);
        QCOMPARE(rbListed.at(0).data.value(QStringLiteral("trigger_description")).toString(),
                 QStringLiteral("Ctrl+Alt+P"));
    }

    void configureShortcutsClosesOnSessionCloseAndPeerDisconnect()
    {
        // 1. Session.Close while configure dialog is open closes the dialog cleanly.
        const QString s1 = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/cfgclose1");
        const QDBusMessage cc1 = callBlocking(
            *m_client,
            makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/cc1"), s1));
        QCOMPARE(cc1.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!cc1.arguments().isEmpty());
        QCOMPARE(cc1.arguments().at(0).toUInt(), 0u);
        QCOMPARE(callBlocking(*m_client, makeConfigureShortcutsMsg(m_serviceName, s1)).type(),
                 QDBusMessage::ReplyMessage);
        QVERIFY(m_portal->isConfigureOpen());

        QSignalSpy stateSpy(m_portal.get(), &PhosphorShellApp::GlobalShortcutsPortal::configureStateChanged);
        QCOMPARE(callSessionClose(*m_client, s1).type(), QDBusMessage::ReplyMessage);
        QVERIFY(!m_portal->isConfigureOpen());
        QVERIFY(m_portal->configureSessionHandle().isEmpty());
        QVERIFY(stateSpy.count() >= 1);

        // 2. Session.Close while ConfigureShortcuts IPC list is still in flight returns error cleanly.
        const QString s2 = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/cfgclose2");
        const QDBusMessage cc2 = callBlocking(
            *m_client,
            makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/cc2"), s2));
        QCOMPARE(cc2.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!cc2.arguments().isEmpty());
        QCOMPARE(cc2.arguments().at(0).toUInt(), 0u);
        m_shortcutsTarget->deferNextList = true;
        QDBusPendingCall cfgPending = m_client->asyncCall(makeConfigureShortcutsMsg(m_serviceName, s2));
        QTRY_VERIFY_WITH_TIMEOUT(m_shortcutsTarget->pendingList.isValid(), 2000);

        QCOMPARE(callSessionClose(*m_client, s2).type(), QDBusMessage::ReplyMessage);
        QDBusPendingCallWatcher cfgWatcher(cfgPending);
        QSignalSpy cfgDone(&cfgWatcher, &QDBusPendingCallWatcher::finished);
        if (!cfgWatcher.isFinished()) {
            QVERIFY(cfgDone.wait(2000));
        }
        QCOMPARE(cfgPending.reply().type(), QDBusMessage::ErrorMessage);
        QVERIFY(!m_portal->isConfigureOpen());
        m_shortcutsTarget->pendingList.finish(QJsonArray{});

        // 3. Peer disconnect while configure dialog is open closes the dialog cleanly.
        auto ephemeral =
            std::make_unique<QDBusConnection>(QDBusConnection::connectToBus(m_address, QStringLiteral("gs-cfg-eph")));
        auto cleanupEphemeral = qScopeGuard([&]() {
            ephemeral.reset();
            QDBusConnection::disconnectFromBus(QStringLiteral("gs-cfg-eph"));
        });
        QVERIFY(ephemeral->isConnected());
        const QString s3 = QStringLiteral("/org/freedesktop/portal/desktop/session/eph/cfgclose3");
        const QDBusMessage cc3 = callBlocking(
            *ephemeral,
            makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/eph/cc3"), s3));
        QCOMPARE(cc3.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!cc3.arguments().isEmpty());
        QCOMPARE(cc3.arguments().at(0).toUInt(), 0u);
        QCOMPARE(callBlocking(*ephemeral, makeConfigureShortcutsMsg(m_serviceName, s3)).type(),
                 QDBusMessage::ReplyMessage);
        QVERIFY(m_portal->isConfigureOpen());

        ephemeral.reset();
        QDBusConnection::disconnectFromBus(QStringLiteral("gs-cfg-eph"));
        QTRY_VERIFY_WITH_TIMEOUT(!m_portal->isConfigureOpen(), 2000);
        QCOMPARE(m_portal->sessionCount(), 0);
    }

    void configureShortcutsTimeoutsAndQueuedConcurrentLoads()
    {
        m_portal->setRequestTimeoutMs(150);

        const QString s1 = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/cfgto1");
        const QDBusMessage c1 = callBlocking(
            *m_client,
            makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/to1"), s1));
        QCOMPARE(c1.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!c1.arguments().isEmpty());
        QCOMPARE(c1.arguments().at(0).toUInt(), 0u);

        // 1. Concurrent ConfigureShortcuts during an in-flight load both succeed with the same reply.
        m_shortcutsTarget->deferNextList = true;
        QDBusPendingCall callA =
            m_client->asyncCall(makeConfigureShortcutsMsg(m_serviceName, s1, QStringLiteral("wayland:wA")));
        QTRY_VERIFY_WITH_TIMEOUT(m_shortcutsTarget->pendingList.isValid(), 2000);
        QDBusPendingCall callB =
            m_client->asyncCall(makeConfigureShortcutsMsg(m_serviceName, s1, QStringLiteral("wayland:wB")));
        roundTripBus(*m_client);
        m_shortcutsTarget->pendingList.finish(QJsonArray{});

        for (QDBusPendingCall* pending : {&callA, &callB}) {
            QDBusPendingCallWatcher watcher(*pending);
            QSignalSpy done(&watcher, &QDBusPendingCallWatcher::finished);
            if (!watcher.isFinished()) {
                QVERIFY(done.wait(2000));
            }
            QCOMPARE(pending->reply().type(), QDBusMessage::ReplyMessage);
            QVERIFY(pending->reply().arguments().isEmpty());
        }
        QVERIFY(m_portal->isConfigureOpen());
        QCOMPARE(m_portal->configureParentWindow(), QStringLiteral("wayland:wB"));

        // 2. commitConfigure() IPC timeout clears configureSaving and surfaces a timeout error.
        m_shortcutsTarget->deferNextBind = true;
        QVERIFY(m_portal->commitConfigure());
        QVERIFY(m_portal->isConfigureSaving());
        QTRY_VERIFY_WITH_TIMEOUT(!m_portal->isConfigureSaving(), 2000);
        QVERIFY(m_portal->isConfigureOpen());
        QVERIFY(m_portal->configureError().contains(QLatin1String("timed out"), Qt::CaseInsensitive));
        m_shortcutsTarget->pendingBind.finish(QJsonArray{});
        m_portal->cancelConfigure();
        QVERIFY(!m_portal->isConfigureOpen());

        // 3. ConfigureShortcuts load timeout replies TimedOut to both queued callers.
        m_shortcutsTarget->deferNextList = true;
        QDBusPendingCall toA = m_client->asyncCall(makeConfigureShortcutsMsg(m_serviceName, s1));
        QTRY_VERIFY_WITH_TIMEOUT(m_shortcutsTarget->pendingList.isValid(), 2000);
        QDBusPendingCall toB = m_client->asyncCall(makeConfigureShortcutsMsg(m_serviceName, s1));

        for (QDBusPendingCall* pending : {&toA, &toB}) {
            QDBusPendingCallWatcher watcher(*pending);
            QSignalSpy done(&watcher, &QDBusPendingCallWatcher::finished);
            if (!watcher.isFinished()) {
                QVERIFY(done.wait(2000));
            }
            QCOMPARE(pending->reply().type(), QDBusMessage::ErrorMessage);
            QCOMPARE(pending->reply().errorName(), QDBusError::errorString(QDBusError::TimedOut));
        }
        QVERIFY(!m_portal->isConfigureOpen());
        m_shortcutsTarget->pendingList.finish(QJsonArray{});
    }

    void configureShortcutsResyncsOnConcurrentBindAndIpcChanges()
    {
        const QString s1 = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/cfgsync1");
        const QDBusMessage c1 = callBlocking(
            *m_client,
            makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/sy1"), s1));
        QCOMPARE(c1.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!c1.arguments().isEmpty());
        QCOMPARE(c1.arguments().at(0).toUInt(), 0u);

        PhosphorShellApp::PortalShortcutList initList{
            PhosphorShellApp::PortalShortcut{
                .id = QStringLiteral("a1"),
                .data = QVariantMap{{QStringLiteral("description"), QStringLiteral("Action 1")},
                                    {QStringLiteral("preferred_trigger"), QStringLiteral("CTRL+ALT+p")}},
            },
            PhosphorShellApp::PortalShortcut{
                .id = QStringLiteral("a2"),
                .data = QVariantMap{{QStringLiteral("description"), QStringLiteral("Action 2")}},
            },
        };
        const QDBusMessage b1 = callBlocking(
            *m_client,
            makeBindShortcutsMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/syb1"), s1,
                                 initList));
        QCOMPARE(b1.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!b1.arguments().isEmpty());
        QCOMPARE(b1.arguments().at(0).toUInt(), 0u);

        QCOMPARE(callBlocking(*m_client, makeConfigureShortcutsMsg(m_serviceName, s1)).type(),
                 QDBusMessage::ReplyMessage);
        QVERIFY(m_portal->isConfigureOpen());

        // User edits a2 without saving yet.
        QVERIFY(m_portal->setConfigureShortcutTrigger(QStringLiteral("a2"), QStringLiteral("LOGO+SHIFT+m")));

        // Compositor broadcasts shortcutsChanged updating a1 and adding a3:
        // a1 updates to the new authoritative trigger, a2 keeps the unsaved edit, and a3 is appended.
        m_shortcutsTarget->broadcastShortcutsChanged(
            s1,
            QVariantList{
                QVariantMap{{QStringLiteral("id"), QStringLiteral("a1")},
                            {QStringLiteral("description"), QStringLiteral("Action 1 Updated")},
                            {QStringLiteral("preferredTrigger"), QStringLiteral("CTRL+SHIFT+a")},
                            {QStringLiteral("triggerDescription"), QStringLiteral("Ctrl+Shift+A")},
                            {QStringLiteral("bound"), true}},
                QVariantMap{{QStringLiteral("id"), QStringLiteral("a2")},
                            {QStringLiteral("description"), QStringLiteral("Action 2")},
                            {QStringLiteral("preferredTrigger"), QString()},
                            {QStringLiteral("triggerDescription"), QString()},
                            {QStringLiteral("bound"), false}},
                QVariantMap{{QStringLiteral("id"), QStringLiteral("a3")},
                            {QStringLiteral("description"), QStringLiteral("Action 3")},
                            {QStringLiteral("preferredTrigger"), QString()},
                            {QStringLiteral("triggerDescription"), QString()},
                            {QStringLiteral("bound"), false}},
            });
        QTRY_COMPARE_WITH_TIMEOUT(m_portal->configureShortcuts().size(), 3, 2000);
        const QVariantList afterIpc = m_portal->configureShortcuts();
        QCOMPARE(afterIpc.at(0).toMap().value(QStringLiteral("trigger")).toString(), QStringLiteral("CTRL+SHIFT+a"));
        QCOMPARE(afterIpc.at(0).toMap().value(QStringLiteral("originalTrigger")).toString(),
                 QStringLiteral("CTRL+SHIFT+a"));
        QCOMPARE(afterIpc.at(1).toMap().value(QStringLiteral("trigger")).toString(), QStringLiteral("LOGO+SHIFT+m"));
        QCOMPARE(afterIpc.at(1).toMap().value(QStringLiteral("modified")).toBool(), true);
        QCOMPARE(afterIpc.at(2).toMap().value(QStringLiteral("id")).toString(), QStringLiteral("a3"));

        // Concurrent BindShortcuts while dialog is open also resyncs drafts.
        PhosphorShellApp::PortalShortcutList rebindList{
            PhosphorShellApp::PortalShortcut{
                .id = QStringLiteral("a2"),
                .data = QVariantMap{{QStringLiteral("description"), QStringLiteral("Action 2")},
                                    {QStringLiteral("preferred_trigger"), QStringLiteral("CTRL+ALT+p")}},
            },
        };
        const QDBusMessage b2 = callBlocking(
            *m_client,
            makeBindShortcutsMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/syb2"), s1,
                                 rebindList));
        QCOMPARE(b2.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!b2.arguments().isEmpty());
        QCOMPARE(b2.arguments().at(0).toUInt(), 0u);
        QCOMPARE(m_portal->configureShortcuts().size(), 1);
        QCOMPARE(m_portal->configureShortcuts().at(0).toMap().value(QStringLiteral("id")).toString(),
                 QStringLiteral("a2"));
        // Unsaved user edit on a2 is still preserved while originalTrigger reflects the new bind.
        QCOMPARE(m_portal->configureShortcuts().at(0).toMap().value(QStringLiteral("trigger")).toString(),
                 QStringLiteral("LOGO+SHIFT+m"));
        QCOMPARE(m_portal->configureShortcuts().at(0).toMap().value(QStringLiteral("originalTrigger")).toString(),
                 QStringLiteral("CTRL+ALT+p"));
        m_portal->cancelConfigure();
    }

    void configureShortcutsTriggerNormalizationAndNumpadParity()
    {
        const QString s1 = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/cfgnorm1");
        const QDBusMessage c1 = callBlocking(
            *m_client,
            makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/nm1"), s1));
        QCOMPARE(c1.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!c1.arguments().isEmpty());
        QCOMPARE(c1.arguments().at(0).toUInt(), 0u);

        PhosphorShellApp::PortalShortcutList list{
            PhosphorShellApp::PortalShortcut{.id = QStringLiteral("k1"),
                                             .data =
                                                 QVariantMap{{QStringLiteral("description"), QStringLiteral("K1")}}},
            PhosphorShellApp::PortalShortcut{.id = QStringLiteral("k2"),
                                             .data =
                                                 QVariantMap{{QStringLiteral("description"), QStringLiteral("K2")}}},
        };
        const QDBusMessage b1 = callBlocking(
            *m_client,
            makeBindShortcutsMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/nmb1"), s1,
                                 list));
        QCOMPARE(b1.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!b1.arguments().isEmpty());
        QCOMPARE(b1.arguments().at(0).toUInt(), 0u);

        QCOMPARE(callBlocking(*m_client, makeConfigureShortcutsMsg(m_serviceName, s1)).type(),
                 QDBusMessage::ReplyMessage);
        QVERIFY(m_portal->isConfigureOpen());

        // XF86 media keys are canonicalized case-insensitively and permitted without modifiers.
        QVERIFY(m_portal->setConfigureShortcutTrigger(QStringLiteral("k1"), QStringLiteral("xf86audioplay")));
        QCOMPARE(m_portal->configureShortcuts().at(0).toMap().value(QStringLiteral("trigger")).toString(),
                 QStringLiteral("XF86AudioPlay"));

        // Re-setting the exact same trigger emits no redundant configureShortcutsChanged signal.
        QSignalSpy listSpy(m_portal.get(), &PhosphorShellApp::GlobalShortcutsPortal::configureShortcutsChanged);
        QVERIFY(m_portal->setConfigureShortcutTrigger(QStringLiteral("k1"), QStringLiteral("XF86AudioPlay")));
        QCOMPARE(listSpy.count(), 0);

        // Leading-zero function keys, unknown keysyms, and Level3/Level5 latch/lock modifiers are rejected.
        QVERIFY(!m_portal->setConfigureShortcutTrigger(QStringLiteral("k1"), QStringLiteral("F01")));
        QVERIFY(!m_portal->setConfigureShortcutTrigger(QStringLiteral("k1"), QStringLiteral("CTRL+F01")));
        QVERIFY(!m_portal->setConfigureShortcutTrigger(QStringLiteral("k1"), QStringLiteral("CTRL+notakey")));
        QVERIFY(!m_portal->setConfigureShortcutTrigger(QStringLiteral("k1"), QStringLiteral("CTRL+ISO_Level3_Latch")));
        QVERIFY(!m_portal->setConfigureShortcutTrigger(QStringLiteral("k1"), QStringLiteral("CTRL+ISO_Level5_Lock")));

        // Case-insensitive punctuation canonicalization & conflict detection.
        QVERIFY(m_portal->setConfigureShortcutTrigger(QStringLiteral("k1"), QStringLiteral("CTRL+MINUS")));
        QVERIFY(m_portal->setConfigureShortcutTrigger(QStringLiteral("k2"), QStringLiteral("CTRL+minus")));
        QVERIFY(m_portal->configureHasConflicts());

        // Numpad capture with Qt::KeypadModifier maps to XKB KP_* keysyms.
        QVERIFY(m_portal->captureConfigureShortcutKey(QStringLiteral("k1"), Qt::Key_5,
                                                      Qt::ControlModifier | Qt::KeypadModifier));
        QCOMPARE(m_portal->configureShortcuts().at(0).toMap().value(QStringLiteral("trigger")).toString(),
                 QStringLiteral("CTRL+KP_5"));
        QVERIFY(m_portal->captureConfigureShortcutKey(QStringLiteral("k2"), Qt::Key_Enter,
                                                      Qt::AltModifier | Qt::KeypadModifier));
        QCOMPARE(m_portal->configureShortcuts().at(1).toMap().value(QStringLiteral("trigger")).toString(),
                 QStringLiteral("ALT+KP_Enter"));
        QVERIFY(!m_portal->configureHasConflicts());

        // Non-keypad PageUp canonicalizes through XKB identically to "CTRL+Page_Up" ("CTRL+Prior").
        QVERIFY(m_portal->captureConfigureShortcutKey(QStringLiteral("k1"), Qt::Key_PageUp, Qt::ControlModifier));
        QCOMPARE(m_portal->configureShortcuts().at(0).toMap().value(QStringLiteral("trigger")).toString(),
                 QStringLiteral("CTRL+Prior"));
        QVERIFY(m_portal->setConfigureShortcutTrigger(QStringLiteral("k2"), QStringLiteral("CTRL+Page_Up")));
        QCOMPARE(m_portal->configureShortcuts().at(1).toMap().value(QStringLiteral("trigger")).toString(),
                 QStringLiteral("CTRL+Prior"));
        QVERIFY(m_portal->configureHasConflicts());

        // Closing emits configureStateChanged BEFORE configureShortcutsChanged so close-fade stays frozen.
        QStringList closeSignalOrder;
        QObject::connect(m_portal.get(), &PhosphorShellApp::GlobalShortcutsPortal::configureStateChanged, this,
                         [&closeSignalOrder]() {
                             closeSignalOrder.append(QStringLiteral("state"));
                         });
        QObject::connect(m_portal.get(), &PhosphorShellApp::GlobalShortcutsPortal::configureShortcutsChanged, this,
                         [&closeSignalOrder]() {
                             closeSignalOrder.append(QStringLiteral("shortcuts"));
                         });
        m_portal->cancelConfigure();
        QCOMPARE(closeSignalOrder, (QStringList{QStringLiteral("state"), QStringLiteral("shortcuts")}));
    }

    void configureShortcutsStopAndCloseDuringSaving()
    {
        // 1. Session.Close while commitConfigure() is in flight cancels saving cleanly.
        const QString s1 = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/cfgsave1");
        const QDBusMessage c1 = callBlocking(
            *m_client,
            makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/sv1"), s1));
        QCOMPARE(c1.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!c1.arguments().isEmpty());
        QCOMPARE(c1.arguments().at(0).toUInt(), 0u);
        QCOMPARE(callBlocking(*m_client, makeConfigureShortcutsMsg(m_serviceName, s1)).type(),
                 QDBusMessage::ReplyMessage);

        m_shortcutsTarget->deferNextBind = true;
        QVERIFY(m_portal->commitConfigure());
        QVERIFY(m_portal->isConfigureSaving());
        QTRY_VERIFY_WITH_TIMEOUT(m_shortcutsTarget->pendingBind.isValid(), 2000);

        QCOMPARE(callSessionClose(*m_client, s1).type(), QDBusMessage::ReplyMessage);
        QVERIFY(!m_portal->isConfigureOpen());
        QVERIFY(!m_portal->isConfigureSaving());
        m_shortcutsTarget->pendingBind.finish(QJsonArray{});
        QTest::qWait(50);
        QVERIFY(!m_portal->isConfigureOpen());

        // 2. stop() while commitConfigure() is in flight cancels saving cleanly.
        const QString s2 = QStringLiteral("/org/freedesktop/portal/desktop/session/c1/cfgsave2");
        const QDBusMessage c2 = callBlocking(
            *m_client,
            makeCreateSessionMsg(m_serviceName, QStringLiteral("/org/freedesktop/portal/desktop/request/c1/sv2"), s2));
        QCOMPARE(c2.type(), QDBusMessage::ReplyMessage);
        QVERIFY(!c2.arguments().isEmpty());
        QCOMPARE(c2.arguments().at(0).toUInt(), 0u);
        QCOMPARE(callBlocking(*m_client, makeConfigureShortcutsMsg(m_serviceName, s2)).type(),
                 QDBusMessage::ReplyMessage);

        m_shortcutsTarget->deferNextBind = true;
        QVERIFY(m_portal->commitConfigure());
        QVERIFY(m_portal->isConfigureSaving());
        QTRY_VERIFY_WITH_TIMEOUT(m_shortcutsTarget->pendingBind.isValid(), 2000);

        m_portal->stop();
        QVERIFY(!m_portal->isConfigureOpen());
        QVERIFY(!m_portal->isConfigureSaving());
        m_shortcutsTarget->pendingBind.finish(QJsonArray{});
        QTest::qWait(50);
        QVERIFY(!m_portal->isConfigureOpen());
    }
};

QTEST_MAIN(TestGlobalShortcutsPortal)
#include "test_global_shortcuts_portal.moc"
