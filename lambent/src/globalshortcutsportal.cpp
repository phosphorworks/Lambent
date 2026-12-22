// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "GlobalShortcutsPortal.h"

#include <QDBusError>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QDir>
#include <QJsonObject>
#include <QLoggingCategory>

#include <algorithm>
#include <mutex>
#include <utility>

Q_LOGGING_CATEGORY(lcGlobalShortcutsPortal, "phosphorshell.globalshortcuts")

namespace PhosphorShellApp {

QDBusArgument& operator<<(QDBusArgument& argument, const PortalShortcut& shortcut)
{
    argument.beginStructure();
    argument << shortcut.id << shortcut.data;
    argument.endStructure();
    return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, PortalShortcut& shortcut)
{
    argument.beginStructure();
    argument >> shortcut.id >> shortcut.data;
    argument.endStructure();
    return argument;
}

namespace {

constexpr qsizetype kMaxSessionIdLen = 256;

bool isValidPortalObjectPath(const QString& path)
{
    if (path.size() < 2 || path.size() > kMaxSessionIdLen || !path.startsWith(QLatin1Char('/'))
        || path.endsWith(QLatin1Char('/'))) {
        return false;
    }
    if (path == QLatin1String(GlobalShortcutsPortal::kDesktopObjectPath)) {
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

bool demarshalOptionsMap(const QVariant& raw, QVariantMap* out)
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

bool demarshalShortcutsList(const QVariant& raw, PortalShortcutList* out)
{
    if (!out) {
        return false;
    }
    out->clear();
    if (raw.metaType() == QMetaType::fromType<PortalShortcutList>()) {
        const auto list = raw.value<PortalShortcutList>();
        if (static_cast<std::size_t>(list.size()) > GlobalShortcutsPortal::kMaxShortcutsPerSession) {
            return false;
        }
        *out = list;
        return true;
    }
    if (!raw.canConvert<QDBusArgument>()) {
        return false;
    }
    const auto arg = raw.value<QDBusArgument>();
    if (arg.currentSignature() != QLatin1String("a(sa{sv})")) {
        return false;
    }
    arg.beginArray();
    while (!arg.atEnd()) {
        if (static_cast<std::size_t>(out->size()) >= GlobalShortcutsPortal::kMaxShortcutsPerSession) {
            arg.endArray();
            out->clear();
            return false;
        }
        if (arg.currentSignature() != QLatin1String("(sa{sv})")) {
            arg.endArray();
            out->clear();
            return false;
        }
        PortalShortcut entry;
        arg >> entry;
        out->append(std::move(entry));
    }
    arg.endArray();
    return true;
}

PortalShortcutList convertIpcShortcuts(const QJsonArray& array)
{
    PortalShortcutList out;
    const qsizetype count =
        std::min<qsizetype>(array.size(), static_cast<qsizetype>(GlobalShortcutsPortal::kMaxShortcutsPerSession));
    out.reserve(count);
    for (qsizetype i = 0; i < count; ++i) {
        if (!array.at(i).isObject()) {
            continue;
        }
        const QJsonObject obj = array.at(i).toObject();
        const QString id = obj.value(QLatin1String("id")).toString();
        if (id.isEmpty()) {
            continue;
        }
        const QString description = obj.value(QLatin1String("description")).toString();
        const QString triggerDescription = obj.contains(QLatin1String("triggerDescription"))
            ? obj.value(QLatin1String("triggerDescription")).toString()
            : obj.value(QLatin1String("trigger_description")).toString();
        QVariantMap data;
        data.insert(QStringLiteral("description"), description);
        data.insert(QStringLiteral("trigger_description"), triggerDescription);
        out.append(PortalShortcut{id, std::move(data)});
    }
    return out;
}

QString globalShortcutsInterfaceXml()
{
    return QStringLiteral(
        "<interface name=\"org.freedesktop.impl.portal.GlobalShortcuts\">"
        "  <method name=\"CreateSession\">"
        "    <arg type=\"o\" name=\"handle\" direction=\"in\"/>"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"app_id\" direction=\"in\"/>"
        "    <arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
        "    <arg type=\"u\" name=\"response\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"results\" direction=\"out\"/>"
        "  </method>"
        "  <method name=\"BindShortcuts\">"
        "    <arg type=\"o\" name=\"handle\" direction=\"in\"/>"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"in\"/>"
        "    <arg type=\"a(sa{sv})\" name=\"shortcuts\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"parent_window\" direction=\"in\"/>"
        "    <arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
        "    <arg type=\"u\" name=\"response\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"results\" direction=\"out\"/>"
        "  </method>"
        "  <method name=\"ListShortcuts\">"
        "    <arg type=\"o\" name=\"handle\" direction=\"in\"/>"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"in\"/>"
        "    <arg type=\"u\" name=\"response\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"results\" direction=\"out\"/>"
        "  </method>"
        "  <signal name=\"Activated\">"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"out\"/>"
        "    <arg type=\"s\" name=\"shortcut_id\" direction=\"out\"/>"
        "    <arg type=\"t\" name=\"timestamp\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"options\" direction=\"out\"/>"
        "  </signal>"
        "  <signal name=\"Deactivated\">"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"out\"/>"
        "    <arg type=\"s\" name=\"shortcut_id\" direction=\"out\"/>"
        "    <arg type=\"t\" name=\"timestamp\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"options\" direction=\"out\"/>"
        "  </signal>"
        "  <signal name=\"ShortcutsChanged\">"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"out\"/>"
        "    <arg type=\"a(sa{sv})\" name=\"shortcuts\" direction=\"out\"/>"
        "  </signal>"
        "  <property name=\"version\" type=\"u\" access=\"read\"/>"
        "</interface>");
}

QString requestInterfaceXml()
{
    return QStringLiteral(
        "<interface name=\"org.freedesktop.impl.portal.Request\">"
        "  <method name=\"Close\"/>"
        "</interface>");
}

QString sessionInterfaceXml()
{
    return QStringLiteral(
        "<interface name=\"org.freedesktop.impl.portal.Session\">"
        "  <method name=\"Close\"/>"
        "  <signal name=\"Closed\"/>"
        "  <property name=\"version\" type=\"u\" access=\"read\"/>"
        "</interface>");
}

} // namespace

class GlobalShortcutsPortal::DesktopVirtualObject final : public QDBusVirtualObject
{
public:
    explicit DesktopVirtualObject(GlobalShortcutsPortal* owner)
        : QDBusVirtualObject(nullptr)
        , m_owner(owner)
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return globalShortcutsInterfaceXml();
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& /*connection*/) override
    {
        return m_owner && m_owner->handleDesktopMessage(message);
    }

private:
    QPointer<GlobalShortcutsPortal> m_owner;
};

class GlobalShortcutsPortal::RequestVirtualObject final : public QDBusVirtualObject
{
public:
    RequestVirtualObject(GlobalShortcutsPortal* owner, QString handlePath)
        : QDBusVirtualObject(nullptr)
        , m_owner(owner)
        , m_handlePath(std::move(handlePath))
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return requestInterfaceXml();
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& /*connection*/) override
    {
        const QString iface = message.interface();
        if ((iface.isEmpty() || iface == QLatin1String(kRequestInterface))
            && message.member() == QLatin1String("Close")) {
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
    QPointer<GlobalShortcutsPortal> m_owner;
    QString m_handlePath;
};

class GlobalShortcutsPortal::SessionVirtualObject final : public QDBusVirtualObject
{
public:
    SessionVirtualObject(GlobalShortcutsPortal* owner, QString sessionHandle)
        : QDBusVirtualObject(nullptr)
        , m_owner(owner)
        , m_sessionHandle(std::move(sessionHandle))
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return sessionInterfaceXml();
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& connection) override
    {
        if (!m_owner) {
            return false;
        }
        const QString iface = message.interface();
        const QString member = message.member();

        if ((iface.isEmpty() || iface == QLatin1String(kSessionInterface)) && member == QLatin1String("Close")) {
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
    QPointer<GlobalShortcutsPortal> m_owner;
    QString m_sessionHandle;
};

void GlobalShortcutsPortal::registerDBusTypes()
{
    static std::once_flag once;
    std::call_once(once, [] {
        qDBusRegisterMetaType<PortalShortcut>();
        qDBusRegisterMetaType<PortalShortcutList>();
    });
}

GlobalShortcutsPortal::GlobalShortcutsPortal(QObject* parent)
    : GlobalShortcutsPortal(QDBusConnection::sessionBus(), QString::fromLatin1(kDefaultServiceName), parent)
{
}

GlobalShortcutsPortal::GlobalShortcutsPortal(QDBusConnection connection, QString serviceName, QObject* parent)
    : QObject(parent)
    , m_connection(std::move(connection))
    , m_serviceName(std::move(serviceName))
{
    registerDBusTypes();

    m_serviceWatcher.setWatchMode(QDBusServiceWatcher::WatchForUnregistration);
    if (m_connection.isConnected()) {
        m_serviceWatcher.setConnection(m_connection);
    }
    QObject::connect(&m_serviceWatcher, &QDBusServiceWatcher::serviceUnregistered, this,
                     &GlobalShortcutsPortal::handlePeerDisconnected);

    m_client.setConnectTimeout(1000);

    m_reconnectTimer.setSingleShot(true);
    QObject::connect(&m_reconnectTimer, &QTimer::timeout, this, &GlobalShortcutsPortal::attemptConnect);

    m_stopCloseTimer.setSingleShot(true);
    QObject::connect(&m_stopCloseTimer, &QTimer::timeout, this, [this]() {
        if (m_started || m_connectionGeneration != m_stopCloseGeneration) {
            return;
        }
        m_pendingStopCloseReplies = 0;
        m_client.close();
    });

    QObject::connect(&m_client, &PhosphorIpc::IpcClient::connected, this, &GlobalShortcutsPortal::handleIpcConnected);
    QObject::connect(&m_client, &PhosphorIpc::IpcClient::closed, this, &GlobalShortcutsPortal::handleIpcClosed);
    QObject::connect(&m_client, &PhosphorIpc::IpcClient::eventReceived, this, &GlobalShortcutsPortal::handleIpcEvent);

    updateIpcAvailability();
}

GlobalShortcutsPortal::~GlobalShortcutsPortal()
{
    m_started = false;
    ++m_connectionGeneration;
    m_reconnectTimer.stop();
    m_stopCloseTimer.stop();
    m_pendingStopCloseReplies = 0;
    m_client.disconnect(this);
    clearAll(true, false, true, false);
    m_ipcConnected = false;
    m_client.close();
    unregisterPortalInternal(false);
}

QString GlobalShortcutsPortal::desktopIntrospectionXml()
{
    return globalShortcutsInterfaceXml();
}

QVariantMap GlobalShortcutsPortal::desktopProperties()
{
    return QVariantMap{{QStringLiteral("version"), kGlobalShortcutsVersion}};
}

void GlobalShortcutsPortal::setSocketPathOverride(std::optional<QString> path)
{
    if (m_socketOverride == path) {
        return;
    }
    const bool wasStarted = m_started;
    if (wasStarted) {
        stop();
    }
    m_socketOverride = std::move(path);
    updateIpcAvailability();
    if (wasStarted) {
        start();
    }
}

QString GlobalShortcutsPortal::effectiveSocketPath() const
{
    const QString raw = m_socketOverride.has_value() ? *m_socketOverride : qEnvironmentVariable("PHOSPHOR_SOCKET");
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty() || !QDir::isAbsolutePath(trimmed)) {
        return {};
    }
    return trimmed;
}

void GlobalShortcutsPortal::setRequestTimeoutMs(int timeoutMs)
{
    m_requestTimeoutMs = std::clamp(timeoutMs, 10, 60000);
}

void GlobalShortcutsPortal::updateIpcAvailability()
{
    const bool next = !effectiveSocketPath().isEmpty();
    if (m_ipcAvailable == next) {
        return;
    }
    m_ipcAvailable = next;
    Q_EMIT ipcAvailableChanged();
}

void GlobalShortcutsPortal::start()
{
    m_started = true;
    m_reconnectTimer.stop();
    if (m_stopCloseTimer.isActive() || m_pendingStopCloseReplies > 0) {
        m_stopCloseTimer.stop();
        m_pendingStopCloseReplies = 0;
        ++m_connectionGeneration;
        m_client.close();
    }
    updateIpcAvailability();
    if (!m_ipcAvailable) {
        return;
    }
    m_reconnectDelayMs = kInitialReconnectDelayMs;
    attemptConnect();
}

void GlobalShortcutsPortal::stop()
{
    const QPointer<GlobalShortcutsPortal> guard(this);
    m_started = false;
    m_reconnectTimer.stop();
    m_stopCloseTimer.stop();
    m_pendingStopCloseReplies = 0;
    const quint64 closeGen = ++m_connectionGeneration;

    const bool hadIpcConnected = std::exchange(m_ipcConnected, false);
    const bool hadSessions = !m_sessions.empty();

    QStringList remoteHandles;
    if (m_client.state() == PhosphorIpc::IpcClient::State::Connected && !m_sessions.empty()) {
        remoteHandles.reserve(static_cast<qsizetype>(m_sessions.size()));
        for (const ActiveSession& session : m_sessions) {
            if (!session.sessionHandle.isEmpty()) {
                remoteHandles.append(session.sessionHandle);
            }
        }
    }

    clearAll(true, false, false, false);

    if (!remoteHandles.isEmpty() && m_client.state() == PhosphorIpc::IpcClient::State::Connected) {
        m_stopCloseGeneration = closeGen;
        int queued = 0;
        for (const QString& sessionHandle : remoteHandles) {
            const qint64 callId =
                m_client.call(QStringLiteral("shortcuts"), QStringLiteral("closeSession"), QJsonArray{sessionHandle},
                              [guard, closeGen, sessionHandle](const PhosphorIpc::IpcReply& reply) {
                                  if (reply.isError()) {
                                      qCDebug(lcGlobalShortcutsPortal) << "shortcuts.closeSession failed on stop for"
                                                                       << sessionHandle << ":" << reply.errorCode;
                                  }
                                  if (!guard || guard->m_started || guard->m_connectionGeneration != closeGen) {
                                      return;
                                  }
                                  if (guard->m_pendingStopCloseReplies > 0) {
                                      --guard->m_pendingStopCloseReplies;
                                  }
                                  if (guard->m_pendingStopCloseReplies == 0) {
                                      guard->m_stopCloseTimer.stop();
                                      guard->m_client.close();
                                  }
                              });
            if (callId != 0) {
                ++queued;
            }
        }
        m_pendingStopCloseReplies = queued;
        if (queued > 0) {
            m_stopCloseTimer.start(kStopFlushTimeoutMs);
        } else {
            m_client.close();
        }
    } else {
        m_client.close();
    }

    if (hadSessions && guard) {
        Q_EMIT sessionCountChanged();
    }
    if (hadIpcConnected && guard) {
        Q_EMIT ipcConnectedChanged();
    }
}

void GlobalShortcutsPortal::attemptConnect()
{
    if (!m_started) {
        return;
    }
    const QString path = effectiveSocketPath();
    if (path.isEmpty()) {
        return;
    }
    if (m_client.state() != PhosphorIpc::IpcClient::State::Unconnected) {
        return;
    }
    if (!m_client.connectToServer(path)) {
        scheduleReconnect();
    }
}

void GlobalShortcutsPortal::scheduleReconnect()
{
    if (!m_started || !m_ipcAvailable || m_reconnectTimer.isActive()) {
        return;
    }
    m_reconnectTimer.start(m_reconnectDelayMs);
    m_reconnectDelayMs = std::min(m_reconnectDelayMs * 2, kMaxReconnectDelayMs);
}

void GlobalShortcutsPortal::subscribeShortcutsEvents()
{
    auto sub = [this](const QString& signalName) {
        m_client.subscribe(QStringLiteral("shortcuts"), signalName, [signalName](const PhosphorIpc::IpcReply& reply) {
            if (reply.isError()) {
                qCDebug(lcGlobalShortcutsPortal)
                    << "Subscribe failed for shortcuts." << signalName << ":" << reply.errorCode;
            }
        });
    };
    sub(QStringLiteral("activated"));
    sub(QStringLiteral("deactivated"));
    sub(QStringLiteral("shortcutsChanged"));
}

void GlobalShortcutsPortal::handleIpcConnected()
{
    if (!m_started || m_client.state() != PhosphorIpc::IpcClient::State::Connected) {
        return;
    }
    m_reconnectDelayMs = kInitialReconnectDelayMs;
    m_reconnectTimer.stop();
    if (m_ipcConnected) {
        return;
    }
    m_ipcConnected = true;
    subscribeShortcutsEvents();
    Q_EMIT ipcConnectedChanged();
}

void GlobalShortcutsPortal::handleIpcClosed(const QString& reason)
{
    // Ignore superseded queued closed() signals after a new connection has started.
    if (m_client.state() != PhosphorIpc::IpcClient::State::Unconnected) {
        return;
    }
    qCDebug(lcGlobalShortcutsPortal) << "Phosphor IPC closed:" << reason;
    const QPointer<GlobalShortcutsPortal> guard(this);
    m_stopCloseTimer.stop();
    m_pendingStopCloseReplies = 0;
    ++m_connectionGeneration;
    const bool hadIpcConnected = std::exchange(m_ipcConnected, false);
    const bool hadSessions = !m_sessions.empty();
    clearAll(true, false, false, false);
    if (hadIpcConnected && guard) {
        Q_EMIT ipcConnectedChanged();
    }
    if (hadSessions && guard) {
        Q_EMIT sessionCountChanged();
    }
    if (guard && m_started && m_ipcAvailable) {
        scheduleReconnect();
    }
}

void GlobalShortcutsPortal::handleIpcEvent(qint64 /*subscriptionId*/, const QString& target, const QString& signalName,
                                           const QJsonArray& args)
{
    if (!m_ipcConnected || !m_connection.isConnected()) {
        return;
    }
    if (target != QLatin1String("shortcuts") || args.isEmpty() || !args.first().isObject()) {
        return;
    }
    const QJsonObject payload = args.first().toObject();
    const QString sessionId = payload.value(QLatin1String("sessionId")).toString();
    if (!hasActiveSession(sessionId)) {
        return;
    }

    if (signalName == QLatin1String("activated") || signalName == QLatin1String("deactivated")) {
        const QString shortcutId = payload.value(QLatin1String("shortcutId")).toString();
        if (shortcutId.isEmpty()) {
            return;
        }
        const qint64 rawTs = payload.value(QLatin1String("timestamp")).toInteger(0);
        const quint64 timestamp = rawTs > 0 ? static_cast<quint64>(rawTs) : 0u;
        QDBusMessage sig = QDBusMessage::createSignal(
            QString::fromLatin1(kDesktopObjectPath), QString::fromLatin1(kGlobalShortcutsInterface),
            signalName == QLatin1String("activated") ? QStringLiteral("Activated") : QStringLiteral("Deactivated"));
        sig << QVariant::fromValue(QDBusObjectPath(sessionId)) << shortcutId << timestamp << QVariantMap{};
        m_connection.send(sig);
        return;
    }

    if (signalName == QLatin1String("shortcutsChanged")) {
        const QJsonValue shortcutsVal = payload.value(QLatin1String("shortcuts"));
        if (!shortcutsVal.isArray()) {
            return;
        }
        const PortalShortcutList shortcuts = convertIpcShortcuts(shortcutsVal.toArray());
        QDBusMessage sig = QDBusMessage::createSignal(QString::fromLatin1(kDesktopObjectPath),
                                                      QString::fromLatin1(kGlobalShortcutsInterface),
                                                      QStringLiteral("ShortcutsChanged"));
        sig << QVariant::fromValue(QDBusObjectPath(sessionId)) << QVariant::fromValue(shortcuts);
        m_connection.send(sig);
    }
}

void GlobalShortcutsPortal::setExternallyRegistered(bool registered)
{
    if (m_ownsDesktopRegistration || m_registered == registered) {
        return;
    }
    const QPointer<GlobalShortcutsPortal> guard(this);
    m_registered = registered;
    if (registered) {
        if (m_connection.isConnected()) {
            m_serviceWatcher.setConnection(m_connection);
        }
    } else {
        clearAll(true, true, false, true);
    }
    if (guard) {
        Q_EMIT registeredChanged();
    }
}

bool GlobalShortcutsPortal::registerPortal()
{
    if (m_registered) {
        return true;
    }
    if (!m_connection.isConnected()) {
        qCWarning(lcGlobalShortcutsPortal) << "D-Bus connection is not open. GlobalShortcuts portal stays inert.";
        return false;
    }
    m_serviceWatcher.setConnection(m_connection);
    if (!m_serviceName.isEmpty() && !m_connection.registerService(m_serviceName)) {
        qCWarning(lcGlobalShortcutsPortal)
            << "Could not register D-Bus service" << m_serviceName << m_connection.lastError().message();
        return false;
    }
    m_desktopObject = std::make_unique<DesktopVirtualObject>(this);
    if (!m_connection.registerVirtualObject(QString::fromLatin1(kDesktopObjectPath), m_desktopObject.get(),
                                            QDBusConnection::SingleNode)) {
        qCWarning(lcGlobalShortcutsPortal)
            << "Could not register D-Bus object" << kDesktopObjectPath << m_connection.lastError().message();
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

void GlobalShortcutsPortal::unregisterPortal()
{
    const QPointer<GlobalShortcutsPortal> guard(this);
    clearAll(true, true, false, true);
    if (guard) {
        unregisterPortalInternal(true);
    }
}

void GlobalShortcutsPortal::unregisterPortalInternal(bool emitSignals)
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

QVariantMap GlobalShortcutsPortal::status() const
{
    return QVariantMap{
        {QStringLiteral("registered"), m_registered},
        {QStringLiteral("ipcAvailable"), m_ipcAvailable},
        {QStringLiteral("ipcConnected"), m_ipcConnected},
        {QStringLiteral("sessionCount"), sessionCount()},
        {QStringLiteral("pendingRequestCount"), static_cast<int>(m_pendingRequests.size())},
    };
}

bool GlobalShortcutsPortal::handleDesktopMessage(const QDBusMessage& message)
{
    const QString iface = message.interface();
    if (iface == QLatin1String(kPropertiesInterface)) {
        return handlePropertiesCall(message);
    }
    if (iface != QLatin1String(kGlobalShortcutsInterface) && !iface.isEmpty()) {
        return false;
    }

    const QString member = message.member();
    if (member == QLatin1String("CreateSession")) {
        return handleCreateSessionCall(message);
    }
    if (member == QLatin1String("BindShortcuts")) {
        return handleBindShortcutsCall(message);
    }
    if (member == QLatin1String("ListShortcuts")) {
        return handleListShortcutsCall(message);
    }
    return false;
}

bool GlobalShortcutsPortal::handlePropertiesCall(const QDBusMessage& message)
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
        if (targetIface == QLatin1String(kGlobalShortcutsInterface)) {
            if (propName != QLatin1String("version")) {
                m_connection.send(message.createErrorReply(QDBusError::UnknownProperty,
                                                           QStringLiteral("Unknown GlobalShortcuts property")));
                return true;
            }
            QDBusMessage reply = message.createReply();
            reply << QVariant::fromValue(QDBusVariant(kGlobalShortcutsVersion));
            m_connection.send(reply);
            return true;
        }
        if (targetIface.isEmpty()) {
            if (propName == QLatin1String("version")) {
                QDBusMessage reply = message.createReply();
                reply << QVariant::fromValue(QDBusVariant(kGlobalShortcutsVersion));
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
        if (targetIface == QLatin1String(kGlobalShortcutsInterface)
            || (targetIface.isEmpty() && m_ownsDesktopRegistration)) {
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
        if (targetIface == QLatin1String(kGlobalShortcutsInterface)) {
            if (propName != QLatin1String("version")) {
                m_connection.send(message.createErrorReply(QDBusError::UnknownProperty,
                                                           QStringLiteral("Unknown GlobalShortcuts property")));
                return true;
            }
            m_connection.send(message.createErrorReply(QDBusError::PropertyReadOnly,
                                                       QStringLiteral("GlobalShortcuts properties are read-only")));
            return true;
        }
        if (targetIface.isEmpty()) {
            if (propName == QLatin1String("version")) {
                m_connection.send(message.createErrorReply(QDBusError::PropertyReadOnly,
                                                           QStringLiteral("GlobalShortcuts properties are read-only")));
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

bool GlobalShortcutsPortal::handleCreateSessionCall(const QDBusMessage& message)
{
    const QVariantList args = message.arguments();
    if (args.size() != 4) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Expected 4 arguments for CreateSession")));
        return true;
    }
    if (args.at(0).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(1).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(2).metaType().id() != QMetaType::QString) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Invalid argument types for CreateSession")));
        return true;
    }

    QVariantMap options;
    if (!demarshalOptionsMap(args.at(3), &options)) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid options map")));
        return true;
    }

    const QString handlePath = args.at(0).value<QDBusObjectPath>().path();
    const QString sessionHandle = args.at(1).value<QDBusObjectPath>().path();
    const QString appId = args.at(2).toString();
    if (!isValidPortalObjectPath(handlePath) || !isValidPortalObjectPath(sessionHandle) || handlePath == sessionHandle
        || hasObjectPathInUse(handlePath) || hasObjectPathInUse(sessionHandle)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid or duplicate session handle")));
        return true;
    }

    if (m_sessions.size() + pendingCreateSessionCount() >= kMaxActiveSessions) {
        m_connection.send(message.createErrorReply(QDBusError::LimitsExceeded,
                                                   QStringLiteral("Too many active global shortcuts sessions")));
        return true;
    }
    if (m_pendingRequests.size() >= kMaxPendingRequests) {
        m_connection.send(message.createErrorReply(QDBusError::LimitsExceeded,
                                                   QStringLiteral("Too many pending global shortcuts requests")));
        return true;
    }

    if (!m_started) {
        sendPortalReply(message, 2u);
        return true;
    }
    if (!m_ipcConnected && m_ipcAvailable && m_client.state() == PhosphorIpc::IpcClient::State::Unconnected) {
        attemptConnect();
    }
    if (m_client.state() == PhosphorIpc::IpcClient::State::Unconnected) {
        sendPortalReply(message, 2u);
        return true;
    }

    auto reqObj = std::make_unique<RequestVirtualObject>(this, handlePath);
    if (!m_connection.registerVirtualObject(handlePath, reqObj.get(), QDBusConnection::SingleNode)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Could not register request handle")));
        return true;
    }
    reqObj->setParent(this);

    const quint64 reqId = ++m_nextRequestId;
    const quint64 gen = m_connectionGeneration;
    const QString ownerService = message.service();

    auto* timer = new QTimer(this);
    timer->setSingleShot(true);
    QObject::connect(timer, &QTimer::timeout, this, [this, reqId]() {
        handleRequestTimeout(reqId);
    });

    QDBusMessage delayed = message;
    delayed.setDelayedReply(true);

    m_pendingRequests.push_back(PendingRequest{
        .id = reqId,
        .connectionGeneration = gen,
        .kind = PendingKind::CreateSession,
        .handlePath = handlePath,
        .sessionHandle = sessionHandle,
        .appId = appId,
        .ownerService = ownerService,
        .message = delayed,
        .requestObject = reqObj.release(),
        .timeoutTimer = timer,
    });
    watchPeer(ownerService);
    timer->start(m_requestTimeoutMs);

    const QPointer<GlobalShortcutsPortal> guard(this);
    const qint64 callId = m_client.call(
        QStringLiteral("shortcuts"), QStringLiteral("createSession"), QJsonArray{sessionHandle, appId},
        [guard, reqId, gen, sessionHandle](const PhosphorIpc::IpcReply& reply) {
            if (!guard) {
                return;
            }
            const bool ipcReady = guard->m_started && (guard->m_connectionGeneration == gen)
                && (guard->m_client.state() == PhosphorIpc::IpcClient::State::Connected);
            std::optional<PendingRequest> pending = guard->takePendingRequest(reqId);
            if (!pending.has_value()) {
                if (!reply.isError() && reply.result.toBool() && ipcReady && !guard->hasActiveSession(sessionHandle)) {
                    guard->closeRemoteSession(sessionHandle);
                }
                return;
            }
            guard->cleanupPendingRequest(*pending, false);
            if (!ipcReady || reply.isError() || !reply.result.toBool()) {
                guard->sendPortalReply(pending->message, 2u);
                guard->unwatchPeerIfUnused(pending->ownerService);
                return;
            }

            if (!guard->m_ipcConnected) {
                guard->handleIpcConnected();
                if (!guard) {
                    return;
                }
                if (!guard->m_started || guard->m_connectionGeneration != gen
                    || guard->m_client.state() != PhosphorIpc::IpcClient::State::Connected) {
                    guard->sendPortalReply(pending->message, 2u);
                    guard->unwatchPeerIfUnused(pending->ownerService);
                    return;
                }
            }

            auto sessionObj = std::make_unique<SessionVirtualObject>(guard.data(), sessionHandle);
            if (!guard->m_connection.registerVirtualObject(sessionHandle, sessionObj.get(),
                                                           QDBusConnection::SingleNode)) {
                guard->closeRemoteSession(sessionHandle);
                guard->sendPortalReply(pending->message, 2u);
                guard->unwatchPeerIfUnused(pending->ownerService);
                return;
            }
            sessionObj->setParent(guard.data());

            guard->m_sessions.push_back(ActiveSession{
                .sessionHandle = sessionHandle,
                .ownerService = pending->ownerService,
                .appId = pending->appId,
                .sessionObject = sessionObj.release(),
            });
            guard->sendPortalReply(pending->message, 0u);
            Q_EMIT guard->sessionCountChanged();
        });
    if (callId == 0) {
        if (std::optional<PendingRequest> pending = takePendingRequest(reqId)) {
            cleanupPendingRequest(*pending, false);
            sendPortalReply(pending->message, 2u);
            unwatchPeerIfUnused(pending->ownerService);
        }
    }
    return true;
}

bool GlobalShortcutsPortal::handleBindShortcutsCall(const QDBusMessage& message)
{
    const QVariantList args = message.arguments();
    if (args.size() != 5) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Expected 5 arguments for BindShortcuts")));
        return true;
    }
    if (args.at(0).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(1).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(3).metaType().id() != QMetaType::QString) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Invalid argument types for BindShortcuts")));
        return true;
    }

    PortalShortcutList shortcuts;
    if (!demarshalShortcutsList(args.at(2), &shortcuts)) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Invalid shortcuts list for BindShortcuts")));
        return true;
    }

    QVariantMap options;
    if (!demarshalOptionsMap(args.at(4), &options)) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid options map")));
        return true;
    }

    const QString handlePath = args.at(0).value<QDBusObjectPath>().path();
    const QString sessionHandle = args.at(1).value<QDBusObjectPath>().path();
    if (!isValidPortalObjectPath(handlePath) || !isValidPortalObjectPath(sessionHandle) || handlePath == sessionHandle
        || hasObjectPathInUse(handlePath)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid or duplicate request handle")));
        return true;
    }

    const auto sessionIt = std::find_if(m_sessions.begin(), m_sessions.end(), [&sessionHandle](const ActiveSession& s) {
        return s.sessionHandle == sessionHandle;
    });
    if (sessionIt == m_sessions.end()) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Unknown global shortcuts session handle")));
        return true;
    }
    if (message.service() != sessionIt->ownerService) {
        m_connection.send(
            message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Caller does not own this session")));
        return true;
    }

    QJsonArray ipcShortcuts;
    QSet<QString> seenIds;
    seenIds.reserve(shortcuts.size());
    for (const PortalShortcut& shortcut : shortcuts) {
        if (shortcut.id.trimmed().isEmpty() || seenIds.contains(shortcut.id)) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid or duplicate shortcut id")));
            return true;
        }
        seenIds.insert(shortcut.id);

        QString description;
        if (shortcut.data.contains(QStringLiteral("description"))) {
            const QVariant rawDesc = shortcut.data.value(QStringLiteral("description"));
            if (rawDesc.metaType().id() != QMetaType::QString) {
                m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                           QStringLiteral("Shortcut description must be a string")));
                return true;
            }
            description = rawDesc.toString();
        }

        QString preferredTrigger;
        if (shortcut.data.contains(QStringLiteral("preferred_trigger"))) {
            const QVariant rawPref = shortcut.data.value(QStringLiteral("preferred_trigger"));
            if (rawPref.metaType().id() != QMetaType::QString) {
                m_connection.send(message.createErrorReply(
                    QDBusError::InvalidArgs, QStringLiteral("Shortcut preferred_trigger must be a string")));
                return true;
            }
            preferredTrigger = rawPref.toString();
        }

        QJsonObject entry;
        entry.insert(QLatin1String("id"), shortcut.id);
        entry.insert(QLatin1String("description"), description);
        if (!preferredTrigger.isEmpty()) {
            entry.insert(QLatin1String("preferredTrigger"), preferredTrigger);
        }
        ipcShortcuts.append(entry);
    }

    if (m_pendingRequests.size() >= kMaxPendingRequests) {
        m_connection.send(message.createErrorReply(QDBusError::LimitsExceeded,
                                                   QStringLiteral("Too many pending global shortcuts requests")));
        return true;
    }

    if (!m_ipcConnected) {
        sendPortalReply(message, 2u);
        return true;
    }

    auto reqObj = std::make_unique<RequestVirtualObject>(this, handlePath);
    if (!m_connection.registerVirtualObject(handlePath, reqObj.get(), QDBusConnection::SingleNode)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Could not register request handle")));
        return true;
    }
    reqObj->setParent(this);

    const quint64 reqId = ++m_nextRequestId;
    const quint64 gen = m_connectionGeneration;
    const QString ownerService = message.service();

    auto* timer = new QTimer(this);
    timer->setSingleShot(true);
    QObject::connect(timer, &QTimer::timeout, this, [this, reqId]() {
        handleRequestTimeout(reqId);
    });

    QDBusMessage delayed = message;
    delayed.setDelayedReply(true);

    m_pendingRequests.push_back(PendingRequest{
        .id = reqId,
        .connectionGeneration = gen,
        .kind = PendingKind::BindShortcuts,
        .handlePath = handlePath,
        .sessionHandle = sessionHandle,
        .appId = sessionIt->appId,
        .ownerService = ownerService,
        .message = delayed,
        .requestObject = reqObj.release(),
        .timeoutTimer = timer,
    });
    watchPeer(ownerService);
    timer->start(m_requestTimeoutMs);

    const QPointer<GlobalShortcutsPortal> guard(this);
    const qint64 callId =
        m_client.call(QStringLiteral("shortcuts"), QStringLiteral("bind"), QJsonArray{sessionHandle, ipcShortcuts},
                      [guard, reqId, gen, sessionHandle](const PhosphorIpc::IpcReply& reply) {
                          if (!guard) {
                              return;
                          }
                          std::optional<PendingRequest> pending = guard->takePendingRequest(reqId);
                          if (!pending.has_value()) {
                              return;
                          }
                          guard->cleanupPendingRequest(*pending, false);
                          if (guard->m_connectionGeneration != gen || !guard->m_ipcConnected || reply.isError()
                              || !reply.result.isArray() || !guard->hasActiveSession(sessionHandle)) {
                              guard->sendPortalReply(pending->message, 2u);
                              guard->unwatchPeerIfUnused(pending->ownerService);
                              return;
                          }

                          const PortalShortcutList bound = convertIpcShortcuts(reply.result.toArray());
                          QVariantMap results;
                          results.insert(QStringLiteral("shortcuts"), QVariant::fromValue(bound));
                          guard->sendPortalReply(pending->message, 0u, results);
                          guard->unwatchPeerIfUnused(pending->ownerService);
                      });
    if (callId == 0) {
        if (std::optional<PendingRequest> pending = takePendingRequest(reqId)) {
            cleanupPendingRequest(*pending, false);
            sendPortalReply(pending->message, 2u);
            unwatchPeerIfUnused(pending->ownerService);
        }
    }
    return true;
}

bool GlobalShortcutsPortal::handleListShortcutsCall(const QDBusMessage& message)
{
    const QVariantList args = message.arguments();
    if (args.size() != 2) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Expected 2 arguments for ListShortcuts")));
        return true;
    }
    if (args.at(0).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(1).metaType().id() != qMetaTypeId<QDBusObjectPath>()) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Invalid argument types for ListShortcuts")));
        return true;
    }

    const QString handlePath = args.at(0).value<QDBusObjectPath>().path();
    const QString sessionHandle = args.at(1).value<QDBusObjectPath>().path();
    if (!isValidPortalObjectPath(handlePath) || !isValidPortalObjectPath(sessionHandle) || handlePath == sessionHandle
        || hasObjectPathInUse(handlePath)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid or duplicate request handle")));
        return true;
    }

    const auto sessionIt = std::find_if(m_sessions.begin(), m_sessions.end(), [&sessionHandle](const ActiveSession& s) {
        return s.sessionHandle == sessionHandle;
    });
    if (sessionIt == m_sessions.end()) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Unknown global shortcuts session handle")));
        return true;
    }
    if (message.service() != sessionIt->ownerService) {
        m_connection.send(
            message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Caller does not own this session")));
        return true;
    }

    if (m_pendingRequests.size() >= kMaxPendingRequests) {
        m_connection.send(message.createErrorReply(QDBusError::LimitsExceeded,
                                                   QStringLiteral("Too many pending global shortcuts requests")));
        return true;
    }

    if (!m_ipcConnected) {
        sendPortalReply(message, 2u);
        return true;
    }

    auto reqObj = std::make_unique<RequestVirtualObject>(this, handlePath);
    if (!m_connection.registerVirtualObject(handlePath, reqObj.get(), QDBusConnection::SingleNode)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Could not register request handle")));
        return true;
    }
    reqObj->setParent(this);

    const quint64 reqId = ++m_nextRequestId;
    const quint64 gen = m_connectionGeneration;
    const QString ownerService = message.service();

    auto* timer = new QTimer(this);
    timer->setSingleShot(true);
    QObject::connect(timer, &QTimer::timeout, this, [this, reqId]() {
        handleRequestTimeout(reqId);
    });

    QDBusMessage delayed = message;
    delayed.setDelayedReply(true);

    m_pendingRequests.push_back(PendingRequest{
        .id = reqId,
        .connectionGeneration = gen,
        .kind = PendingKind::ListShortcuts,
        .handlePath = handlePath,
        .sessionHandle = sessionHandle,
        .appId = sessionIt->appId,
        .ownerService = ownerService,
        .message = delayed,
        .requestObject = reqObj.release(),
        .timeoutTimer = timer,
    });
    watchPeer(ownerService);
    timer->start(m_requestTimeoutMs);

    const QPointer<GlobalShortcutsPortal> guard(this);
    const qint64 callId =
        m_client.call(QStringLiteral("shortcuts"), QStringLiteral("list"), QJsonArray{sessionHandle},
                      [guard, reqId, gen, sessionHandle](const PhosphorIpc::IpcReply& reply) {
                          if (!guard) {
                              return;
                          }
                          std::optional<PendingRequest> pending = guard->takePendingRequest(reqId);
                          if (!pending.has_value()) {
                              return;
                          }
                          guard->cleanupPendingRequest(*pending, false);
                          if (guard->m_connectionGeneration != gen || !guard->m_ipcConnected || reply.isError()
                              || !reply.result.isArray() || !guard->hasActiveSession(sessionHandle)) {
                              guard->sendPortalReply(pending->message, 2u);
                              guard->unwatchPeerIfUnused(pending->ownerService);
                              return;
                          }

                          const PortalShortcutList listed = convertIpcShortcuts(reply.result.toArray());
                          QVariantMap results;
                          results.insert(QStringLiteral("shortcuts"), QVariant::fromValue(listed));
                          guard->sendPortalReply(pending->message, 0u, results);
                          guard->unwatchPeerIfUnused(pending->ownerService);
                      });
    if (callId == 0) {
        if (std::optional<PendingRequest> pending = takePendingRequest(reqId)) {
            cleanupPendingRequest(*pending, false);
            sendPortalReply(pending->message, 2u);
            unwatchPeerIfUnused(pending->ownerService);
        }
    }
    return true;
}

void GlobalShortcutsPortal::handleRequestClose(const QString& handlePath, const QDBusMessage& message)
{
    const auto it =
        std::find_if(m_pendingRequests.begin(), m_pendingRequests.end(), [&handlePath](const PendingRequest& req) {
            return req.handlePath == handlePath;
        });
    if (it == m_pendingRequests.end()) {
        m_connection.send(message.createReply());
        return;
    }
    if (message.service() != it->ownerService) {
        m_connection.send(
            message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Caller does not own this request")));
        return;
    }

    m_connection.send(message.createReply());

    PendingRequest cancelled = std::move(*it);
    m_pendingRequests.erase(it);
    cleanupPendingRequest(cancelled, false);
    sendPortalReply(cancelled.message, 1u);
    unwatchPeerIfUnused(cancelled.ownerService);
}

void GlobalShortcutsPortal::handleRequestTimeout(quint64 requestId)
{
    std::optional<PendingRequest> pending = takePendingRequest(requestId);
    if (!pending.has_value()) {
        return;
    }
    cleanupPendingRequest(*pending, false);
    sendPortalReply(pending->message, 2u);
    unwatchPeerIfUnused(pending->ownerService);
}

void GlobalShortcutsPortal::handleSessionClose(const QString& sessionHandle, const QDBusMessage& message)
{
    const auto it = std::find_if(m_sessions.begin(), m_sessions.end(), [&sessionHandle](const ActiveSession& item) {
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

    ActiveSession removed = std::move(*it);
    m_sessions.erase(it);
    const QString ownerService = removed.ownerService;
    abortPendingForSession(sessionHandle);
    closeSessionEntry(removed, false, false);
    closeRemoteSession(sessionHandle);
    unwatchPeerIfUnused(ownerService);
    Q_EMIT sessionCountChanged();
}

void GlobalShortcutsPortal::handlePeerDisconnected(const QString& serviceName)
{
    if (serviceName.isEmpty()) {
        return;
    }

    std::vector<PendingRequest> removedPending;
    for (auto it = m_pendingRequests.begin(); it != m_pendingRequests.end();) {
        if (it->ownerService == serviceName) {
            removedPending.push_back(std::move(*it));
            it = m_pendingRequests.erase(it);
        } else {
            ++it;
        }
    }

    std::vector<ActiveSession> removedSessions;
    for (auto it = m_sessions.begin(); it != m_sessions.end();) {
        if (it->ownerService == serviceName) {
            removedSessions.push_back(std::move(*it));
            it = m_sessions.erase(it);
        } else {
            ++it;
        }
    }

    if (m_watchedPeers.remove(serviceName)) {
        m_serviceWatcher.removeWatchedService(serviceName);
    }

    for (PendingRequest& req : removedPending) {
        cleanupPendingRequest(req, false);
    }
    for (ActiveSession& session : removedSessions) {
        const QString sessionHandle = session.sessionHandle;
        closeSessionEntry(session, false, false);
        closeRemoteSession(sessionHandle);
    }

    if (!removedSessions.empty()) {
        Q_EMIT sessionCountChanged();
    }
}

bool GlobalShortcutsPortal::hasObjectPathInUse(const QString& path) const
{
    for (const PendingRequest& req : m_pendingRequests) {
        if (req.handlePath == path || (req.kind == PendingKind::CreateSession && req.sessionHandle == path)) {
            return true;
        }
    }
    for (const ActiveSession& session : m_sessions) {
        if (session.sessionHandle == path) {
            return true;
        }
    }
    return false;
}

bool GlobalShortcutsPortal::hasActiveSession(const QString& sessionHandle) const
{
    return std::any_of(m_sessions.begin(), m_sessions.end(), [&sessionHandle](const ActiveSession& session) {
        return session.sessionHandle == sessionHandle;
    });
}

std::size_t GlobalShortcutsPortal::pendingCreateSessionCount() const
{
    std::size_t count = 0;
    for (const PendingRequest& req : m_pendingRequests) {
        if (req.kind == PendingKind::CreateSession) {
            ++count;
        }
    }
    return count;
}

std::optional<GlobalShortcutsPortal::PendingRequest> GlobalShortcutsPortal::takePendingRequest(quint64 requestId)
{
    const auto it =
        std::find_if(m_pendingRequests.begin(), m_pendingRequests.end(), [requestId](const PendingRequest& req) {
            return req.id == requestId;
        });
    if (it == m_pendingRequests.end()) {
        return std::nullopt;
    }
    PendingRequest found = std::move(*it);
    m_pendingRequests.erase(it);
    return found;
}

void GlobalShortcutsPortal::watchPeer(const QString& serviceName)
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
    const QPointer<GlobalShortcutsPortal> guard(this);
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

void GlobalShortcutsPortal::unwatchPeerIfUnused(const QString& serviceName)
{
    if (serviceName.isEmpty() || !m_watchedPeers.contains(serviceName)) {
        return;
    }
    const bool stillPending =
        std::any_of(m_pendingRequests.begin(), m_pendingRequests.end(), [&serviceName](const PendingRequest& req) {
            return req.ownerService == serviceName;
        });
    if (stillPending) {
        return;
    }
    const bool stillHasSession =
        std::any_of(m_sessions.begin(), m_sessions.end(), [&serviceName](const ActiveSession& session) {
            return session.ownerService == serviceName;
        });
    if (stillHasSession) {
        return;
    }
    m_watchedPeers.remove(serviceName);
    m_serviceWatcher.removeWatchedService(serviceName);
}

void GlobalShortcutsPortal::sendPortalReply(const QDBusMessage& message, quint32 responseCode,
                                            const QVariantMap& results) const
{
    if (!m_connection.isConnected()) {
        return;
    }
    QDBusMessage reply = message.createReply();
    reply << responseCode << results;
    m_connection.send(reply);
}

void GlobalShortcutsPortal::cleanupPendingRequest(PendingRequest& request, bool synchronous)
{
    if (request.timeoutTimer) {
        QTimer* timer = request.timeoutTimer.data();
        request.timeoutTimer = nullptr;
        timer->stop();
        if (!synchronous) {
            timer->deleteLater();
        }
    }
    if (request.requestObject && !request.handlePath.isEmpty()) {
        m_connection.unregisterObject(request.handlePath);
        RequestVirtualObject* obj = request.requestObject.data();
        request.requestObject = nullptr;
        if (!synchronous) {
            obj->deleteLater();
        }
    }
}

void GlobalShortcutsPortal::closeSessionEntry(ActiveSession& entry, bool emitClosedSignal, bool synchronous)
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

void GlobalShortcutsPortal::closeRemoteSession(const QString& sessionHandle)
{
    if (m_client.state() != PhosphorIpc::IpcClient::State::Connected || sessionHandle.isEmpty()) {
        return;
    }
    m_client.call(QStringLiteral("shortcuts"), QStringLiteral("closeSession"), QJsonArray{sessionHandle},
                  [sessionHandle](const PhosphorIpc::IpcReply& reply) {
                      if (reply.isError()) {
                          qCDebug(lcGlobalShortcutsPortal)
                              << "shortcuts.closeSession failed for" << sessionHandle << ":" << reply.errorCode;
                      }
                  });
}

void GlobalShortcutsPortal::abortPendingForSession(const QString& sessionHandle)
{
    std::vector<PendingRequest> aborted;
    for (auto it = m_pendingRequests.begin(); it != m_pendingRequests.end();) {
        if (it->sessionHandle == sessionHandle) {
            aborted.push_back(std::move(*it));
            it = m_pendingRequests.erase(it);
        } else {
            ++it;
        }
    }
    for (PendingRequest& req : aborted) {
        cleanupPendingRequest(req, false);
        sendPortalReply(req.message, 2u);
        unwatchPeerIfUnused(req.ownerService);
    }
}

void GlobalShortcutsPortal::clearAll(bool emitClosedSignals, bool closeRemote, bool synchronous, bool emitQtSignals)
{
    const QPointer<GlobalShortcutsPortal> guard(this);

    auto pending = std::move(m_pendingRequests);
    m_pendingRequests.clear();

    const bool hadSessions = !m_sessions.empty();
    auto sessions = std::move(m_sessions);
    m_sessions.clear();

    for (const QString& peer : std::as_const(m_watchedPeers)) {
        m_serviceWatcher.removeWatchedService(peer);
    }
    m_watchedPeers.clear();

    for (PendingRequest& req : pending) {
        if (!guard && !synchronous) {
            return;
        }
        cleanupPendingRequest(req, synchronous);
        sendPortalReply(req.message, 2u);
    }
    for (ActiveSession& entry : sessions) {
        if (!guard && !synchronous) {
            return;
        }
        const QString sessionHandle = entry.sessionHandle;
        closeSessionEntry(entry, emitClosedSignals, synchronous);
        if (closeRemote) {
            closeRemoteSession(sessionHandle);
        }
    }

    if (emitQtSignals && hadSessions && guard) {
        Q_EMIT sessionCountChanged();
    }
}

} // namespace PhosphorShellApp
