// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "InhibitPortal.h"

#include "IdleController.h"

#include <QDBusArgument>
#include <QDBusError>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QLoggingCategory>

#include <algorithm>
#include <utility>

Q_LOGGING_CATEGORY(lcInhibitPortal, "phosphorshell.inhibit")

namespace {

bool isValidInhibitObjectPath(const QString& path)
{
    if (path.size() < 2 || !path.startsWith(QLatin1Char('/')) || path.endsWith(QLatin1Char('/'))) {
        return false;
    }
    if (path == QLatin1String(PhosphorShellApp::InhibitPortal::kDesktopObjectPath)) {
        return false;
    }
    bool prevSlash = false;
    for (const QChar ch : path) {
        if (ch == QLatin1Char('/')) {
            if (prevSlash) {
                return false;
            }
            prevSlash = true;
            continue;
        }
        prevSlash = false;
        const ushort code = ch.unicode();
        const bool isAsciiAlnum =
            (code >= 'A' && code <= 'Z') || (code >= 'a' && code <= 'z') || (code >= '0' && code <= '9') || code == '_';
        if (!isAsciiAlnum) {
            return false;
        }
    }
    return true;
}

bool demarshalInhibitOptions(const QVariant& raw, QVariantMap* out)
{
    if (!out) {
        return false;
    }
    if (raw.metaType().id() == QMetaType::QVariantMap) {
        *out = raw.toMap();
        return true;
    }
    if (raw.canConvert<QDBusArgument>()) {
        const auto arg = raw.value<QDBusArgument>();
        if (arg.currentSignature() != QLatin1String("a{sv}")) {
            return false;
        }
        *out = qdbus_cast<QVariantMap>(arg);
        return true;
    }
    return false;
}

QString inhibitInterfaceXml()
{
    return QStringLiteral(
        "<interface name=\"org.freedesktop.impl.portal.Inhibit\">"
        "  <method name=\"Inhibit\">"
        "    <arg type=\"o\" name=\"handle\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"app_id\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"window\" direction=\"in\"/>"
        "    <arg type=\"u\" name=\"flags\" direction=\"in\"/>"
        "    <arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
        "  </method>"
        "  <method name=\"CreateMonitor\">"
        "    <arg type=\"o\" name=\"handle\" direction=\"in\"/>"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"app_id\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"window\" direction=\"in\"/>"
        "    <arg type=\"u\" name=\"response\" direction=\"out\"/>"
        "  </method>"
        "  <signal name=\"StateChanged\">"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"state\" direction=\"out\"/>"
        "  </signal>"
        "  <method name=\"QueryEndResponse\">"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"in\"/>"
        "  </method>"
        "  <property name=\"version\" type=\"u\" access=\"read\"/>"
        "</interface>");
}

QString inhibitRequestInterfaceXml()
{
    return QStringLiteral(
        "<interface name=\"org.freedesktop.impl.portal.Request\">"
        "  <method name=\"Close\"/>"
        "</interface>");
}

QString inhibitSessionInterfaceXml()
{
    return QStringLiteral(
        "<interface name=\"org.freedesktop.impl.portal.Session\">"
        "  <method name=\"Close\"/>"
        "  <signal name=\"Closed\"/>"
        "  <property name=\"version\" type=\"u\" access=\"read\"/>"
        "</interface>");
}

} // namespace

namespace PhosphorShellApp {

class InhibitPortal::DesktopVirtualObject final : public QDBusVirtualObject
{
public:
    explicit DesktopVirtualObject(InhibitPortal* owner)
        : QDBusVirtualObject(nullptr)
        , m_owner(owner)
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return inhibitInterfaceXml();
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& /*connection*/) override
    {
        return m_owner && m_owner->handleDesktopMessage(message);
    }

private:
    QPointer<InhibitPortal> m_owner;
};

class InhibitPortal::RequestVirtualObject final : public QDBusVirtualObject
{
public:
    RequestVirtualObject(InhibitPortal* owner, QString handlePath)
        : QDBusVirtualObject(nullptr)
        , m_owner(owner)
        , m_handlePath(std::move(handlePath))
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return inhibitRequestInterfaceXml();
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& /*connection*/) override
    {
        if (message.interface() == QLatin1String(kRequestInterface) && message.member() == QLatin1String("Close")) {
            if (!m_owner) {
                return false;
            }
            const QString handlePath = m_handlePath;
            m_owner->handleRequestClose(handlePath, message);
            return true;
        }
        return false;
    }

private:
    QPointer<InhibitPortal> m_owner;
    QString m_handlePath;
};

class InhibitPortal::SessionVirtualObject final : public QDBusVirtualObject
{
public:
    SessionVirtualObject(InhibitPortal* owner, QString sessionHandle)
        : QDBusVirtualObject(nullptr)
        , m_owner(owner)
        , m_sessionHandle(std::move(sessionHandle))
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return inhibitSessionInterfaceXml();
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& connection) override
    {
        if (!m_owner) {
            return false;
        }
        const QString iface = message.interface();
        const QString member = message.member();

        if (iface == QLatin1String(kSessionInterface) && member == QLatin1String("Close")) {
            const QString sessionHandle = m_sessionHandle;
            m_owner->handleSessionClose(sessionHandle, message);
            return true;
        }

        if (iface == QLatin1String(kPropertiesInterface)) {
            const QVariantList args = message.arguments();
            if (member == QLatin1String("Get")) {
                if (args.size() != 2 || args.at(0).metaType().id() != QMetaType::QString
                    || args.at(1).metaType().id() != QMetaType::QString) {
                    connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                             QStringLiteral("Invalid Properties.Get arguments")));
                    return true;
                }
                const QString targetIface = args.at(0).toString();
                const QString propName = args.at(1).toString();
                if (!targetIface.isEmpty() && targetIface != QLatin1String(kSessionInterface)) {
                    connection.send(
                        message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
                    return true;
                }
                if (propName != QLatin1String("version")) {
                    connection.send(
                        message.createErrorReply(QDBusError::UnknownProperty, QStringLiteral("Unknown property")));
                    return true;
                }
                QDBusMessage reply = message.createReply();
                reply << QVariant::fromValue(QDBusVariant(kSessionVersion));
                connection.send(reply);
                return true;
            }
            if (member == QLatin1String("GetAll")) {
                if (args.size() != 1 || args.at(0).metaType().id() != QMetaType::QString) {
                    connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                             QStringLiteral("Invalid Properties.GetAll arguments")));
                    return true;
                }
                const QString targetIface = args.at(0).toString();
                if (!targetIface.isEmpty() && targetIface != QLatin1String(kSessionInterface)) {
                    connection.send(
                        message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
                    return true;
                }
                QDBusMessage reply = message.createReply();
                reply << QVariantMap{{QStringLiteral("version"), kSessionVersion}};
                connection.send(reply);
                return true;
            }
            if (member == QLatin1String("Set")) {
                if (args.size() != 3 || args.at(0).metaType().id() != QMetaType::QString
                    || args.at(1).metaType().id() != QMetaType::QString) {
                    connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                             QStringLiteral("Invalid Properties.Set arguments")));
                    return true;
                }
                const QString targetIface = args.at(0).toString();
                const QString propName = args.at(1).toString();
                if (!targetIface.isEmpty() && targetIface != QLatin1String(kSessionInterface)) {
                    connection.send(
                        message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
                    return true;
                }
                if (propName != QLatin1String("version")) {
                    connection.send(
                        message.createErrorReply(QDBusError::UnknownProperty, QStringLiteral("Unknown property")));
                    return true;
                }
                connection.send(message.createErrorReply(QDBusError::PropertyReadOnly,
                                                         QStringLiteral("Session properties are read-only")));
                return true;
            }
        }
        return false;
    }

private:
    QPointer<InhibitPortal> m_owner;
    QString m_sessionHandle;
};

InhibitPortal::InhibitPortal(IdleController* idleController, QObject* parent)
    : InhibitPortal(QDBusConnection::sessionBus(), QString::fromLatin1(kDefaultServiceName), idleController, parent)
{
}

InhibitPortal::InhibitPortal(QDBusConnection connection, QString serviceName, IdleController* idleController,
                             QObject* parent)
    : QObject(parent)
    , m_connection(std::move(connection))
    , m_serviceName(std::move(serviceName))
    , m_idleController(idleController)
{
    m_serviceWatcher.setWatchMode(QDBusServiceWatcher::WatchForUnregistration);
    if (m_connection.isConnected()) {
        m_serviceWatcher.setConnection(m_connection);
    }
    QObject::connect(&m_serviceWatcher, &QDBusServiceWatcher::serviceUnregistered, this,
                     &InhibitPortal::handlePeerDisconnected);

    m_queryEndTimer.setSingleShot(true);
    QObject::connect(&m_queryEndTimer, &QTimer::timeout, this, &InhibitPortal::handleQueryEndTimeout);
}

InhibitPortal::~InhibitPortal()
{
    m_queryEndTimer.stop();
    clearAll(true, false);
    unregisterPortalInternal(false);
}

QString InhibitPortal::desktopIntrospectionXml()
{
    return inhibitInterfaceXml();
}

QVariantMap InhibitPortal::desktopProperties()
{
    return QVariantMap{{QStringLiteral("version"), kInhibitVersion}};
}

void InhibitPortal::setExternallyRegistered(bool registered)
{
    if (m_ownsDesktopRegistration || m_registered == registered) {
        return;
    }
    const QPointer<InhibitPortal> guard(this);
    m_registered = registered;
    if (registered) {
        if (m_connection.isConnected()) {
            m_serviceWatcher.setConnection(m_connection);
        }
    } else {
        clearAll(false, true);
    }
    if (guard) {
        Q_EMIT registeredChanged();
    }
}

bool InhibitPortal::registerPortal()
{
    if (m_registered) {
        return true;
    }
    if (!m_connection.isConnected()) {
        qCWarning(lcInhibitPortal) << "D-Bus connection is not open. Inhibit portal stays inert.";
        return false;
    }
    m_serviceWatcher.setConnection(m_connection);
    if (!m_serviceName.isEmpty() && !m_connection.registerService(m_serviceName)) {
        qCWarning(lcInhibitPortal) << "Could not register D-Bus service" << m_serviceName
                                   << m_connection.lastError().message();
        return false;
    }
    m_desktopObject = std::make_unique<DesktopVirtualObject>(this);
    if (!m_connection.registerVirtualObject(QString::fromLatin1(kDesktopObjectPath), m_desktopObject.get(),
                                            QDBusConnection::SingleNode)) {
        qCWarning(lcInhibitPortal) << "Could not register D-Bus object" << kDesktopObjectPath
                                   << m_connection.lastError().message();
        m_desktopObject.reset();
        if (!m_serviceName.isEmpty()) {
            m_connection.unregisterService(m_serviceName);
        }
        return false;
    }
    m_ownsDesktopRegistration = true;
    m_registered = true;
    Q_EMIT registeredChanged();
    return true;
}

void InhibitPortal::unregisterPortal()
{
    const QPointer<InhibitPortal> guard(this);
    clearAll(false, true);
    if (guard) {
        unregisterPortalInternal(true);
    }
}

void InhibitPortal::unregisterPortalInternal(bool emitSignals)
{
    if (!m_registered) {
        return;
    }
    if (m_ownsDesktopRegistration) {
        m_connection.unregisterObject(QString::fromLatin1(kDesktopObjectPath));
        m_desktopObject.reset();
        if (!m_serviceName.isEmpty()) {
            m_connection.unregisterService(m_serviceName);
        }
        m_ownsDesktopRegistration = false;
    }
    m_registered = false;
    if (emitSignals) {
        Q_EMIT registeredChanged();
    }
}

QVariantList InhibitPortal::activeInhibitors() const
{
    QVariantList out;
    out.reserve(static_cast<qsizetype>(m_inhibitors.size()));
    for (const ActiveInhibitor& entry : m_inhibitors) {
        out.append(QVariantMap{
            {QStringLiteral("handle"), entry.handlePath},
            {QStringLiteral("appId"), entry.appId},
            {QStringLiteral("window"), entry.window},
            {QStringLiteral("reason"), entry.reason},
            {QStringLiteral("flags"), entry.flags},
            {QStringLiteral("logout"), (entry.flags & InhibitLogout) != 0u},
            {QStringLiteral("userSwitch"), (entry.flags & InhibitUserSwitch) != 0u},
            {QStringLiteral("suspend"), (entry.flags & InhibitSuspend) != 0u},
            {QStringLiteral("idle"), (entry.flags & InhibitIdle) != 0u},
        });
    }
    return out;
}

void InhibitPortal::setScreensaverActive(bool active)
{
    if (m_screensaverActive == active) {
        return;
    }
    const QPointer<InhibitPortal> guard(this);
    m_screensaverActive = active;
    Q_EMIT screensaverActiveChanged();
    if (guard) {
        broadcastStateChanged();
    }
}

void InhibitPortal::setQueryEndTimeoutMs(int timeoutMs)
{
    m_queryEndTimeoutMs = std::clamp(timeoutMs, 10, 60000);
}

bool InhibitPortal::beginSessionQueryEnd()
{
    if (m_queryEndActive) {
        return true;
    }
    const QPointer<InhibitPortal> guard(this);
    const bool stateChanged = (m_sessionState != SessionState::QueryEnd);
    m_sessionState = SessionState::QueryEnd;

    if (m_sessions.empty()) {
        if (stateChanged) {
            Q_EMIT sessionStateChanged();
        }
        if (guard && m_sessionState == SessionState::QueryEnd) {
            Q_EMIT queryEndCompleted(true);
        }
        return true;
    }

    m_pendingQueryEndSessions.clear();
    m_pendingQueryEndSessions.reserve(static_cast<qsizetype>(m_sessions.size()));
    for (const MonitorSession& session : m_sessions) {
        m_pendingQueryEndSessions.insert(session.sessionHandle);
    }
    m_queryEndActive = true;
    m_queryEndTimer.start(m_queryEndTimeoutMs);

    if (stateChanged) {
        Q_EMIT sessionStateChanged();
    }
    if (!guard || !m_queryEndActive) {
        return true;
    }
    Q_EMIT queryEndActiveChanged();
    if (guard && m_queryEndActive) {
        broadcastStateChanged();
    }
    return true;
}

void InhibitPortal::cancelSessionQueryEnd()
{
    const QPointer<InhibitPortal> guard(this);
    m_queryEndTimer.stop();
    m_pendingQueryEndSessions.clear();
    const bool hadQueryEnd = m_queryEndActive;
    m_queryEndActive = false;
    if (hadQueryEnd) {
        Q_EMIT queryEndActiveChanged();
        if (!guard) {
            return;
        }
        Q_EMIT queryEndCanceled();
        if (!guard) {
            return;
        }
    }
    if (m_sessionState != SessionState::Running) {
        m_sessionState = SessionState::Running;
        Q_EMIT sessionStateChanged();
        if (guard) {
            broadcastStateChanged();
        }
    }
}

void InhibitPortal::markSessionEnding()
{
    const QPointer<InhibitPortal> guard(this);
    m_queryEndTimer.stop();
    m_pendingQueryEndSessions.clear();
    if (m_queryEndActive) {
        m_queryEndActive = false;
        Q_EMIT queryEndActiveChanged();
        if (!guard) {
            return;
        }
    }
    if (m_sessionState != SessionState::Ending) {
        m_sessionState = SessionState::Ending;
        Q_EMIT sessionStateChanged();
        if (guard) {
            broadcastStateChanged();
        }
    }
}

QVariantMap InhibitPortal::status() const
{
    return QVariantMap{
        {QStringLiteral("registered"), m_registered},
        {QStringLiteral("logoutInhibited"), isLogoutInhibited()},
        {QStringLiteral("userSwitchInhibited"), isUserSwitchInhibited()},
        {QStringLiteral("suspendInhibited"), isSuspendInhibited()},
        {QStringLiteral("idleInhibited"), isIdleInhibited()},
        {QStringLiteral("activeFlags"), m_activeFlags},
        {QStringLiteral("inhibitorCount"), inhibitorCount()},
        {QStringLiteral("activeInhibitors"), activeInhibitors()},
        {QStringLiteral("screensaverActive"), m_screensaverActive},
        {QStringLiteral("sessionState"), static_cast<quint32>(m_sessionState)},
        {QStringLiteral("monitorCount"), monitorCount()},
        {QStringLiteral("queryEndActive"), m_queryEndActive},
    };
}

bool InhibitPortal::handleDesktopMessage(const QDBusMessage& message)
{
    const QString iface = message.interface();
    if (iface == QLatin1String(kPropertiesInterface)) {
        return handlePropertiesCall(message);
    }
    if (iface != QLatin1String(kInhibitInterface) && !iface.isEmpty()) {
        return false;
    }

    const QString member = message.member();
    if (member == QLatin1String("Inhibit")) {
        return handleInhibitCall(message);
    }
    if (member == QLatin1String("CreateMonitor")) {
        return handleCreateMonitorCall(message);
    }
    if (member == QLatin1String("QueryEndResponse")) {
        return handleQueryEndResponseCall(message);
    }
    return false;
}

bool InhibitPortal::handlePropertiesCall(const QDBusMessage& message)
{
    const QString member = message.member();
    const QVariantList args = message.arguments();

    if (member == QLatin1String("Get")) {
        if (args.size() != 2 || args.at(0).metaType().id() != QMetaType::QString
            || args.at(1).metaType().id() != QMetaType::QString) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid Properties.Get arguments")));
            return true;
        }
        const QString targetIface = args.at(0).toString();
        const QString propName = args.at(1).toString();
        if (targetIface == QLatin1String(kInhibitInterface)) {
            if (propName != QLatin1String("version")) {
                m_connection.send(
                    message.createErrorReply(QDBusError::UnknownProperty, QStringLiteral("Unknown Inhibit property")));
                return true;
            }
            QDBusMessage reply = message.createReply();
            reply << QVariant::fromValue(QDBusVariant(kInhibitVersion));
            m_connection.send(reply);
            return true;
        }
        if (targetIface.isEmpty()) {
            if (propName == QLatin1String("version")) {
                QDBusMessage reply = message.createReply();
                reply << QVariant::fromValue(QDBusVariant(kInhibitVersion));
                m_connection.send(reply);
                return true;
            }
            if (m_ownsDesktopRegistration) {
                m_connection.send(
                    message.createErrorReply(QDBusError::UnknownProperty, QStringLiteral("Unknown property")));
                return true;
            }
            return false;
        }
        if (m_ownsDesktopRegistration) {
            m_connection.send(
                message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
            return true;
        }
        return false;
    }

    if (member == QLatin1String("GetAll")) {
        if (args.size() != 1 || args.at(0).metaType().id() != QMetaType::QString) {
            m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                       QStringLiteral("Invalid Properties.GetAll arguments")));
            return true;
        }
        const QString targetIface = args.at(0).toString();
        if (targetIface == QLatin1String(kInhibitInterface) || (targetIface.isEmpty() && m_ownsDesktopRegistration)) {
            QDBusMessage reply = message.createReply();
            reply << desktopProperties();
            m_connection.send(reply);
            return true;
        }
        if (m_ownsDesktopRegistration) {
            m_connection.send(
                message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
            return true;
        }
        return false;
    }

    if (member == QLatin1String("Set")) {
        if (args.size() != 3 || args.at(0).metaType().id() != QMetaType::QString
            || args.at(1).metaType().id() != QMetaType::QString) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid Properties.Set arguments")));
            return true;
        }
        const QString targetIface = args.at(0).toString();
        const QString propName = args.at(1).toString();
        if (targetIface == QLatin1String(kInhibitInterface)) {
            if (propName != QLatin1String("version")) {
                m_connection.send(
                    message.createErrorReply(QDBusError::UnknownProperty, QStringLiteral("Unknown Inhibit property")));
                return true;
            }
            m_connection.send(message.createErrorReply(QDBusError::PropertyReadOnly,
                                                       QStringLiteral("Inhibit properties are read-only")));
            return true;
        }
        if (targetIface.isEmpty()) {
            if (propName == QLatin1String("version")) {
                m_connection.send(message.createErrorReply(QDBusError::PropertyReadOnly,
                                                           QStringLiteral("Inhibit properties are read-only")));
                return true;
            }
            if (m_ownsDesktopRegistration) {
                m_connection.send(
                    message.createErrorReply(QDBusError::UnknownProperty, QStringLiteral("Unknown property")));
                return true;
            }
            return false;
        }
        if (m_ownsDesktopRegistration) {
            m_connection.send(
                message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
            return true;
        }
        return false;
    }

    return false;
}

bool InhibitPortal::handleInhibitCall(const QDBusMessage& message)
{
    const QVariantList args = message.arguments();
    if (args.size() != 5) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Expected 5 arguments for Inhibit")));
        return true;
    }

    if (args.at(0).metaType().id() != qMetaTypeId<QDBusObjectPath>() || args.at(1).metaType().id() != QMetaType::QString
        || args.at(2).metaType().id() != QMetaType::QString || args.at(3).metaType().id() != QMetaType::UInt) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid argument types for Inhibit")));
        return true;
    }

    const QString handlePath = args.at(0).value<QDBusObjectPath>().path();
    if (!isValidInhibitObjectPath(handlePath) || hasObjectPathInUse(handlePath)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid or duplicate request handle")));
        return true;
    }

    const quint32 flags = args.at(3).toUInt();
    if (flags == 0u || (flags & ~kValidFlagsMask) != 0u) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid inhibit flags")));
        return true;
    }

    QVariantMap options;
    if (!demarshalInhibitOptions(args.at(4), &options)) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid options map")));
        return true;
    }

    QString reason;
    if (options.contains(QStringLiteral("reason"))) {
        const QVariant rawReason = options.value(QStringLiteral("reason"));
        if (rawReason.metaType().id() != QMetaType::QString) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Inhibit reason must be a string")));
            return true;
        }
        reason = rawReason.toString();
    }

    if (m_inhibitors.size() >= kMaxActiveInhibitors) {
        m_connection.send(
            message.createErrorReply(QDBusError::LimitsExceeded, QStringLiteral("Too many active inhibitors")));
        return true;
    }

    auto reqObj = std::make_unique<RequestVirtualObject>(this, handlePath);
    if (!m_connection.registerVirtualObject(handlePath, reqObj.get(), QDBusConnection::SingleNode)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Could not register request handle")));
        return true;
    }

    const QPointer<InhibitPortal> guard(this);
    const QPointer<IdleController> idleCtrl = m_idleController;
    QDBusConnection conn = m_connection;

    int idleCookie = 0;
    if ((flags & InhibitIdle) != 0u && idleCtrl) {
        idleCookie = idleCtrl->inhibit();
        if (!guard) {
            conn.unregisterObject(handlePath);
            if (idleCookie != 0 && idleCtrl) {
                idleCtrl->release(idleCookie);
            }
            return true;
        }
        if (idleCookie == 0) {
            m_connection.unregisterObject(handlePath);
            m_connection.send(
                message.createErrorReply(QDBusError::LimitsExceeded, QStringLiteral("Idle inhibitor limit reached")));
            return true;
        }
    }

    reqObj->setParent(this);
    const QString ownerService = message.service();
    m_inhibitors.push_back(ActiveInhibitor{
        .handlePath = handlePath,
        .ownerService = ownerService,
        .appId = args.at(1).toString(),
        .window = args.at(2).toString(),
        .reason = reason,
        .flags = flags,
        .idleCookie = idleCookie,
        .requestObject = reqObj.release(),
    });
    watchPeer(ownerService);

    m_connection.send(message.createReply());
    recomputeActiveFlags(true);
    return true;
}

bool InhibitPortal::handleCreateMonitorCall(const QDBusMessage& message)
{
    const QVariantList args = message.arguments();
    if (args.size() != 4) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Expected 4 arguments for CreateMonitor")));
        return true;
    }

    if (args.at(0).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(1).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(2).metaType().id() != QMetaType::QString || args.at(3).metaType().id() != QMetaType::QString) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Invalid argument types for CreateMonitor")));
        return true;
    }

    const QString handlePath = args.at(0).value<QDBusObjectPath>().path();
    const QString sessionHandle = args.at(1).value<QDBusObjectPath>().path();
    if (!isValidInhibitObjectPath(handlePath) || !isValidInhibitObjectPath(sessionHandle) || handlePath == sessionHandle
        || hasObjectPathInUse(handlePath) || hasObjectPathInUse(sessionHandle)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid or duplicate monitor handle")));
        return true;
    }

    if (m_sessions.size() >= kMaxActiveSessions) {
        m_connection.send(
            message.createErrorReply(QDBusError::LimitsExceeded, QStringLiteral("Too many active monitor sessions")));
        return true;
    }

    auto sessionObj = std::make_unique<SessionVirtualObject>(this, sessionHandle);
    if (!m_connection.registerVirtualObject(sessionHandle, sessionObj.get(), QDBusConnection::SingleNode)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Could not register session handle")));
        return true;
    }

    sessionObj->setParent(this);
    const QString ownerService = message.service();
    m_sessions.push_back(MonitorSession{
        .sessionHandle = sessionHandle,
        .ownerService = ownerService,
        .appId = args.at(2).toString(),
        .window = args.at(3).toString(),
        .sessionObject = sessionObj.release(),
    });
    watchPeer(ownerService);

    QDBusMessage reply = message.createReply();
    reply << quint32{0u};
    m_connection.send(reply);

    sendStateChangedFor(sessionHandle);
    Q_EMIT monitorCountChanged();
    return true;
}

bool InhibitPortal::handleQueryEndResponseCall(const QDBusMessage& message)
{
    const QVariantList args = message.arguments();
    if (args.size() != 1 || args.at(0).metaType().id() != qMetaTypeId<QDBusObjectPath>()) {
        m_connection.send(message.createErrorReply(
            QDBusError::InvalidArgs, QStringLiteral("Expected session object path for QueryEndResponse")));
        return true;
    }

    const QString sessionHandle = args.at(0).value<QDBusObjectPath>().path();
    const auto it = std::find_if(m_sessions.begin(), m_sessions.end(), [&sessionHandle](const MonitorSession& s) {
        return s.sessionHandle == sessionHandle;
    });
    if (it == m_sessions.end()) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Unknown monitor session handle")));
        return true;
    }
    if (message.service() != it->ownerService) {
        m_connection.send(
            message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Caller does not own this session")));
        return true;
    }

    m_connection.send(message.createReply());

    if (m_queryEndActive && m_pendingQueryEndSessions.remove(sessionHandle)) {
        checkQueryEndCompletion();
    }
    return true;
}

void InhibitPortal::handleRequestClose(const QString& handlePath, const QDBusMessage& message)
{
    const auto it = std::find_if(m_inhibitors.begin(), m_inhibitors.end(), [&handlePath](const ActiveInhibitor& item) {
        return item.handlePath == handlePath;
    });
    if (it == m_inhibitors.end()) {
        m_connection.send(message.createReply());
        return;
    }
    if (message.service() != it->ownerService) {
        m_connection.send(
            message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Caller does not own this request")));
        return;
    }

    m_connection.send(message.createReply());

    const QPointer<InhibitPortal> guard(this);
    ActiveInhibitor removed = std::move(*it);
    m_inhibitors.erase(it);
    const QString ownerService = removed.ownerService;
    releaseInhibitorEntry(removed, false);
    if (!guard) {
        return;
    }
    unwatchPeerIfUnused(ownerService);
    recomputeActiveFlags(true);
}

void InhibitPortal::handleSessionClose(const QString& sessionHandle, const QDBusMessage& message)
{
    const auto it = std::find_if(m_sessions.begin(), m_sessions.end(), [&sessionHandle](const MonitorSession& item) {
        return item.sessionHandle == sessionHandle;
    });
    if (it == m_sessions.end()) {
        m_connection.send(message.createReply());
        return;
    }
    if (message.service() != it->ownerService) {
        m_connection.send(
            message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Caller does not own this session")));
        return;
    }

    m_connection.send(message.createReply());

    const QPointer<InhibitPortal> guard(this);
    MonitorSession removed = std::move(*it);
    m_sessions.erase(it);
    const QString ownerService = removed.ownerService;
    closeSessionEntry(removed, false, false);
    unwatchPeerIfUnused(ownerService);

    Q_EMIT monitorCountChanged();
    if (guard && m_queryEndActive && m_pendingQueryEndSessions.remove(sessionHandle)) {
        checkQueryEndCompletion();
    }
}

void InhibitPortal::handlePeerDisconnected(const QString& serviceName)
{
    if (serviceName.isEmpty()) {
        return;
    }
    const QPointer<InhibitPortal> guard(this);

    // Detach matching entries before calling release/close so any re-entrant
    // signal observer cannot invalidate m_inhibitors or m_sessions iterators.
    std::vector<ActiveInhibitor> removedInhibitors;
    for (auto it = m_inhibitors.begin(); it != m_inhibitors.end();) {
        if (it->ownerService == serviceName) {
            removedInhibitors.push_back(std::move(*it));
            it = m_inhibitors.erase(it);
        } else {
            ++it;
        }
    }

    std::vector<MonitorSession> removedSessions;
    bool removedPendingQueryEnd = false;
    for (auto it = m_sessions.begin(); it != m_sessions.end();) {
        if (it->ownerService == serviceName) {
            if (m_pendingQueryEndSessions.remove(it->sessionHandle)) {
                removedPendingQueryEnd = true;
            }
            removedSessions.push_back(std::move(*it));
            it = m_sessions.erase(it);
        } else {
            ++it;
        }
    }

    if (m_watchedPeers.remove(serviceName)) {
        m_serviceWatcher.removeWatchedService(serviceName);
    }

    for (ActiveInhibitor& removed : removedInhibitors) {
        if (!guard) {
            return;
        }
        releaseInhibitorEntry(removed, false);
    }
    for (MonitorSession& removed : removedSessions) {
        if (!guard) {
            return;
        }
        closeSessionEntry(removed, false, false);
    }

    if (!removedInhibitors.empty() && guard) {
        recomputeActiveFlags(true);
    }
    if (!removedSessions.empty() && guard) {
        Q_EMIT monitorCountChanged();
    }
    if (removedPendingQueryEnd && guard && m_queryEndActive) {
        checkQueryEndCompletion();
    }
}

void InhibitPortal::handleQueryEndTimeout()
{
    if (!m_queryEndActive) {
        return;
    }
    const QPointer<InhibitPortal> guard(this);
    m_queryEndActive = false;
    m_pendingQueryEndSessions.clear();
    Q_EMIT queryEndActiveChanged();
    if (guard) {
        Q_EMIT queryEndCompleted(false);
    }
}

bool InhibitPortal::hasObjectPathInUse(const QString& path) const
{
    for (const ActiveInhibitor& item : m_inhibitors) {
        if (item.handlePath == path) {
            return true;
        }
    }
    for (const MonitorSession& session : m_sessions) {
        if (session.sessionHandle == path) {
            return true;
        }
    }
    return false;
}

void InhibitPortal::watchPeer(const QString& serviceName)
{
    if (serviceName.isEmpty() || m_watchedPeers.contains(serviceName)) {
        return;
    }
    if (!m_connection.isConnected()) {
        return;
    }
    m_serviceWatcher.setConnection(m_connection);
    m_serviceWatcher.addWatchedService(serviceName);
    m_watchedPeers.insert(serviceName);

    // Close the TOCTOU window if the peer disconnected before the bus
    // registered our NameOwnerChanged match rule.
    QDBusMessage check =
        QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
                                       QStringLiteral("org.freedesktop.DBus"), QStringLiteral("NameHasOwner"));
    check << serviceName;
    auto* watcher = new QDBusPendingCallWatcher(m_connection.asyncCall(check), this);
    const QPointer<InhibitPortal> guard(this);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, this,
                     [guard, serviceName](QDBusPendingCallWatcher* done) {
                         done->deleteLater();
                         if (!guard) {
                             return;
                         }
                         const QDBusPendingReply<bool> reply = *done;
                         if (!reply.isError() && !reply.value()) {
                             guard->handlePeerDisconnected(serviceName);
                         }
                     });
}

void InhibitPortal::unwatchPeerIfUnused(const QString& serviceName)
{
    if (serviceName.isEmpty() || !m_watchedPeers.contains(serviceName)) {
        return;
    }
    const bool stillInhibiting =
        std::any_of(m_inhibitors.begin(), m_inhibitors.end(), [&serviceName](const ActiveInhibitor& item) {
            return item.ownerService == serviceName;
        });
    if (stillInhibiting) {
        return;
    }
    const bool stillMonitoring =
        std::any_of(m_sessions.begin(), m_sessions.end(), [&serviceName](const MonitorSession& item) {
            return item.ownerService == serviceName;
        });
    if (stillMonitoring) {
        return;
    }
    m_watchedPeers.remove(serviceName);
    m_serviceWatcher.removeWatchedService(serviceName);
}

void InhibitPortal::releaseInhibitorEntry(ActiveInhibitor& entry, bool synchronous)
{
    // Unregister the D-Bus object first so any re-entrant slot wired to
    // IdleController::inhibitedChanged sees consistent D-Bus object state.
    if (entry.requestObject && !entry.handlePath.isEmpty()) {
        m_connection.unregisterObject(entry.handlePath);
        RequestVirtualObject* obj = entry.requestObject.data();
        entry.requestObject = nullptr;
        if (!synchronous) {
            obj->deleteLater();
        }
    }
    const int cookie = std::exchange(entry.idleCookie, 0);
    if (cookie != 0 && m_idleController) {
        m_idleController->release(cookie);
    }
}

void InhibitPortal::closeSessionEntry(MonitorSession& entry, bool emitClosedSignal, bool synchronous)
{
    if (emitClosedSignal && m_connection.isConnected() && !entry.sessionHandle.isEmpty()) {
        QDBusMessage closed = QDBusMessage::createSignal(entry.sessionHandle, QString::fromLatin1(kSessionInterface),
                                                         QStringLiteral("Closed"));
        m_connection.send(closed);
    }
    if (entry.sessionObject && !entry.sessionHandle.isEmpty()) {
        m_connection.unregisterObject(entry.sessionHandle);
        SessionVirtualObject* obj = entry.sessionObject.data();
        entry.sessionObject = nullptr;
        if (!synchronous) {
            obj->deleteLater();
        }
    }
}

void InhibitPortal::recomputeActiveFlags(bool emitSignals)
{
    quint32 nextFlags = 0u;
    QString idleReason;
    for (const ActiveInhibitor& entry : m_inhibitors) {
        nextFlags |= entry.flags;
        if ((entry.flags & InhibitIdle) != 0u && idleReason.isEmpty() && !entry.reason.isEmpty()) {
            idleReason = entry.reason;
        }
    }
    m_activeFlags = nextFlags;
    syncScreenSaverInhibit((nextFlags & InhibitIdle) != 0u, idleReason);
    if (emitSignals) {
        Q_EMIT inhibitorsChanged();
    }
}

void InhibitPortal::syncScreenSaverInhibit(bool wantInhibited, const QString& reason)
{
    if (wantInhibited) {
        if (m_screenSaverCookie != 0u || m_screenSaverPending || !m_connection.isConnected()) {
            return;
        }
        const quint64 gen = ++m_screenSaverGeneration;
        m_screenSaverPending = true;

        QDBusMessage call = QDBusMessage::createMethodCall(
            QString::fromLatin1(kScreenSaverService), QString::fromLatin1(kScreenSaverObjectPath),
            QString::fromLatin1(kScreenSaverInterface), QStringLiteral("Inhibit"));
        call << QStringLiteral("lambent") << (reason.isEmpty() ? QStringLiteral("Application inhibited idle") : reason);

        auto* watcher = new QDBusPendingCallWatcher(m_connection.asyncCall(call), this);
        const QPointer<InhibitPortal> guard(this);
        QObject::connect(
            watcher, &QDBusPendingCallWatcher::finished, this, [guard, gen](QDBusPendingCallWatcher* done) {
                done->deleteLater();
                if (!guard) {
                    return;
                }
                const QDBusPendingReply<quint32> reply = *done;
                if (reply.isError()) {
                    if (gen == guard->m_screenSaverGeneration) {
                        guard->m_screenSaverPending = false;
                    }
                    return;
                }
                const quint32 cookie = reply.value();
                if (gen != guard->m_screenSaverGeneration || !guard->isIdleInhibited()) {
                    if (cookie != 0u && guard->m_connection.isConnected()) {
                        QDBusMessage uninhibit = QDBusMessage::createMethodCall(
                            QString::fromLatin1(kScreenSaverService), QString::fromLatin1(kScreenSaverObjectPath),
                            QString::fromLatin1(kScreenSaverInterface), QStringLiteral("UnInhibit"));
                        uninhibit << cookie;
                        guard->m_connection.asyncCall(uninhibit);
                    }
                    return;
                }
                guard->m_screenSaverPending = false;
                guard->m_screenSaverCookie = cookie;
            });
        return;
    }

    if (m_screenSaverCookie == 0u && !m_screenSaverPending) {
        return;
    }
    ++m_screenSaverGeneration;
    m_screenSaverPending = false;
    const quint32 cookie = std::exchange(m_screenSaverCookie, 0u);
    if (cookie != 0u && m_connection.isConnected()) {
        QDBusMessage uninhibit = QDBusMessage::createMethodCall(
            QString::fromLatin1(kScreenSaverService), QString::fromLatin1(kScreenSaverObjectPath),
            QString::fromLatin1(kScreenSaverInterface), QStringLiteral("UnInhibit"));
        uninhibit << cookie;
        m_connection.asyncCall(uninhibit);
    }
}

void InhibitPortal::sendStateChangedFor(const QString& sessionHandle) const
{
    if (!m_connection.isConnected() || sessionHandle.isEmpty()) {
        return;
    }
    const QVariantMap state{
        {QStringLiteral("screensaver-active"), m_screensaverActive},
        {QStringLiteral("session-state"), static_cast<quint32>(m_sessionState)},
    };
    QDBusMessage sig =
        QDBusMessage::createSignal(QString::fromLatin1(kDesktopObjectPath), QString::fromLatin1(kInhibitInterface),
                                   QStringLiteral("StateChanged"));
    sig << QVariant::fromValue(QDBusObjectPath(sessionHandle)) << state;
    m_connection.send(sig);
}

void InhibitPortal::broadcastStateChanged() const
{
    if (!m_connection.isConnected() || m_sessions.empty()) {
        return;
    }
    for (const MonitorSession& session : m_sessions) {
        sendStateChangedFor(session.sessionHandle);
    }
}

void InhibitPortal::checkQueryEndCompletion()
{
    if (!m_queryEndActive || !m_pendingQueryEndSessions.isEmpty()) {
        return;
    }
    const QPointer<InhibitPortal> guard(this);
    m_queryEndTimer.stop();
    m_queryEndActive = false;
    Q_EMIT queryEndActiveChanged();
    if (guard) {
        Q_EMIT queryEndCompleted(true);
    }
}

void InhibitPortal::clearAll(bool synchronous, bool emitSignals)
{
    const QPointer<InhibitPortal> guard(this);
    m_queryEndTimer.stop();
    const bool hadQueryEnd = m_queryEndActive;
    m_queryEndActive = false;
    m_pendingQueryEndSessions.clear();

    const bool hadInhibitors = !m_inhibitors.empty();
    auto inhibitors = std::move(m_inhibitors);
    m_inhibitors.clear();
    m_activeFlags = 0u;

    const bool hadSessions = !m_sessions.empty();
    auto sessions = std::move(m_sessions);
    m_sessions.clear();

    for (const QString& peer : std::as_const(m_watchedPeers)) {
        m_serviceWatcher.removeWatchedService(peer);
    }
    m_watchedPeers.clear();

    syncScreenSaverInhibit(false, {});

    for (ActiveInhibitor& entry : inhibitors) {
        if (!guard && !synchronous) {
            return;
        }
        releaseInhibitorEntry(entry, synchronous);
    }
    for (MonitorSession& entry : sessions) {
        if (!guard && !synchronous) {
            return;
        }
        closeSessionEntry(entry, true, synchronous);
    }

    if (emitSignals) {
        if (hadInhibitors && guard) {
            Q_EMIT inhibitorsChanged();
        }
        if (hadSessions && guard) {
            Q_EMIT monitorCountChanged();
        }
        if (hadQueryEnd && guard) {
            Q_EMIT queryEndActiveChanged();
            if (guard) {
                Q_EMIT queryEndCompleted(false);
            }
        }
    }
}

} // namespace PhosphorShellApp
