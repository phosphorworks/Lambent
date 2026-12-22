// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PortalDesktopHost.h"

#include <QDBusError>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QLoggingCategory>

#include <algorithm>
#include <utility>

Q_LOGGING_CATEGORY(lcPortalDesktopHost, "phosphorshell.portal")

namespace PhosphorShellApp {

class PortalDesktopHost::DesktopVirtualObject final : public QDBusVirtualObject
{
public:
    explicit DesktopVirtualObject(PortalDesktopHost* owner)
        : QDBusVirtualObject(nullptr)
        , m_owner(owner)
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return m_owner ? m_owner->combinedIntrospectionXml() : QString();
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& /*connection*/) override
    {
        return m_owner && m_owner->handleDesktopMessage(message);
    }

private:
    QPointer<PortalDesktopHost> m_owner;
};

PortalDesktopHost::PortalDesktopHost(QObject* parent)
    : PortalDesktopHost(QDBusConnection::sessionBus(), QString::fromLatin1(kDefaultServiceName), parent)
{
}

PortalDesktopHost::PortalDesktopHost(QDBusConnection connection, QString serviceName, QObject* parent)
    : QObject(parent)
    , m_connection(std::move(connection))
    , m_serviceName(std::move(serviceName))
{
}

PortalDesktopHost::~PortalDesktopHost()
{
    unregisterPortalInternal(false);
}

QDBusConnection PortalDesktopHost::connection() const
{
    return m_connection;
}

QString PortalDesktopHost::serviceName() const
{
    return m_serviceName;
}

void PortalDesktopHost::addInterface(const QString& interfaceName, QString introspectionXml, QObject* owner,
                                     MessageHandler handler, PropertiesProvider propertiesProvider)
{
    if (interfaceName.isEmpty() || !handler) {
        return;
    }
    removeInterface(interfaceName);
    QMetaObject::Connection destroyConn;
    if (owner) {
        destroyConn = QObject::connect(owner, &QObject::destroyed, this, [this, interfaceName]() {
            removeInterface(interfaceName);
        });
    }
    m_interfaces.push_back(InterfaceEntry{
        .interfaceName = interfaceName,
        .introspectionXml = std::move(introspectionXml),
        .owner = owner,
        .hasOwner = owner != nullptr,
        .destroyConnection = std::move(destroyConn),
        .handler = std::move(handler),
        .propertiesProvider = std::move(propertiesProvider),
    });
}

void PortalDesktopHost::removeInterface(const QString& interfaceName)
{
    for (InterfaceEntry& entry : m_interfaces) {
        if (entry.interfaceName == interfaceName && entry.destroyConnection) {
            QObject::disconnect(entry.destroyConnection);
        }
    }
    std::erase_if(m_interfaces, [&interfaceName](const InterfaceEntry& entry) {
        return entry.interfaceName == interfaceName;
    });
}

bool PortalDesktopHost::emitSignal(const QString& interfaceName, const QString& member, const QVariantList& arguments)
{
    if (!m_registered) {
        return false;
    }
    QDBusMessage signal = QDBusMessage::createSignal(QString::fromLatin1(kDesktopObjectPath), interfaceName, member);
    signal.setArguments(arguments);
    return m_connection.send(signal);
}

bool PortalDesktopHost::registerPortal()
{
    if (m_registered) {
        return true;
    }
    if (!m_connection.isConnected()) {
        qCWarning(lcPortalDesktopHost) << "D-Bus connection is not open. Desktop portal host stays inert.";
        return false;
    }
    // The object first: the frontend calls the backend as soon as the name
    // appears.
    m_desktopObject = std::make_unique<DesktopVirtualObject>(this);
    if (!m_connection.registerVirtualObject(QString::fromLatin1(kDesktopObjectPath), m_desktopObject.get(),
                                            QDBusConnection::SingleNode)) {
        qCWarning(lcPortalDesktopHost) << "Could not register D-Bus object" << kDesktopObjectPath
                                       << m_connection.lastError().message();
        m_desktopObject.reset();
        return false;
    }
    if (!m_serviceName.isEmpty() && !m_connection.registerService(m_serviceName)) {
        qCWarning(lcPortalDesktopHost) << "Could not register D-Bus service" << m_serviceName
                                       << m_connection.lastError().message();
        m_connection.unregisterObject(QString::fromLatin1(kDesktopObjectPath));
        m_desktopObject.reset();
        return false;
    }
    m_registered = true;
    Q_EMIT registeredChanged();
    return true;
}

void PortalDesktopHost::unregisterPortal()
{
    unregisterPortalInternal(true);
}

void PortalDesktopHost::unregisterPortalInternal(bool emitSignals)
{
    if (!m_registered) {
        return;
    }
    const QPointer<PortalDesktopHost> guard(this);
    QDBusConnection conn = m_connection;
    const QString serviceName = m_serviceName;

    m_connection.unregisterObject(QString::fromLatin1(kDesktopObjectPath));
    m_desktopObject.reset();
    m_registered = false;
    // Notify attached portals before releasing the well-known bus name so
    // teardown signals such as `Session.Closed` match `sender=<serviceName>`.
    if (emitSignals) {
        Q_EMIT registeredChanged();
    }
    if (!serviceName.isEmpty() && (!guard || !guard->m_registered)) {
        conn.unregisterService(serviceName);
    }
}

QString PortalDesktopHost::combinedIntrospectionXml() const
{
    QString xml;
    for (const InterfaceEntry& entry : m_interfaces) {
        if ((entry.hasOwner && entry.owner.isNull()) || !entry.handler) {
            continue;
        }
        xml += entry.introspectionXml;
    }
    return xml;
}

bool PortalDesktopHost::handlePropertiesMessage(const QDBusMessage& message)
{
    const QString member = message.member();
    const QVariantList args = message.arguments();

    auto findEntry = [this](const QString& targetInterface) -> const InterfaceEntry* {
        for (const InterfaceEntry& entry : m_interfaces) {
            if (entry.interfaceName == targetInterface && (!entry.hasOwner || !entry.owner.isNull()) && entry.handler) {
                return &entry;
            }
        }
        return nullptr;
    };

    if (member == QLatin1String("Get")) {
        if (args.size() != 2 || args.at(0).metaType().id() != QMetaType::QString
            || args.at(1).metaType().id() != QMetaType::QString) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid Properties.Get arguments")));
            return true;
        }
        const QString targetInterface = args.at(0).toString();
        const QString propertyName = args.at(1).toString();
        if (!targetInterface.isEmpty()) {
            const InterfaceEntry* entry = findEntry(targetInterface);
            if (!entry) {
                m_connection.send(
                    message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
                return true;
            }
            const MessageHandler handler = entry->handler;
            const PropertiesProvider provider = entry->propertiesProvider;
            if (handler(message)) {
                return true;
            }
            if (provider) {
                const QVariantMap props = provider();
                if (props.contains(propertyName)) {
                    QDBusMessage reply = message.createReply();
                    reply << QVariant::fromValue(QDBusVariant(props.value(propertyName)));
                    m_connection.send(reply);
                    return true;
                }
            }
            m_connection.send(
                message.createErrorReply(QDBusError::UnknownProperty, QStringLiteral("Unknown property")));
            return true;
        }

        // Empty interface: search all live registered interfaces.
        struct LiveCandidate
        {
            QPointer<QObject> owner;
            bool hasOwner = false;
            MessageHandler handler;
            PropertiesProvider provider;
        };
        std::vector<LiveCandidate> candidates;
        candidates.reserve(m_interfaces.size());
        for (const InterfaceEntry& entry : m_interfaces) {
            if ((!entry.hasOwner || !entry.owner.isNull()) && entry.handler) {
                candidates.push_back(
                    LiveCandidate{entry.owner, entry.hasOwner, entry.handler, entry.propertiesProvider});
            }
        }
        for (const LiveCandidate& candidate : candidates) {
            if (candidate.hasOwner && candidate.owner.isNull()) {
                continue;
            }
            if (candidate.handler(message)) {
                return true;
            }
            if (candidate.provider) {
                const QVariantMap props = candidate.provider();
                if (props.contains(propertyName)) {
                    QDBusMessage reply = message.createReply();
                    reply << QVariant::fromValue(QDBusVariant(props.value(propertyName)));
                    m_connection.send(reply);
                    return true;
                }
            }
        }
        m_connection.send(message.createErrorReply(QDBusError::UnknownProperty, QStringLiteral("Unknown property")));
        return true;
    }

    if (member == QLatin1String("GetAll")) {
        if (args.size() != 1 || args.at(0).metaType().id() != QMetaType::QString) {
            m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                       QStringLiteral("Invalid Properties.GetAll arguments")));
            return true;
        }
        const QString targetInterface = args.at(0).toString();
        if (!targetInterface.isEmpty()) {
            const InterfaceEntry* entry = findEntry(targetInterface);
            if (!entry) {
                m_connection.send(
                    message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
                return true;
            }
            const MessageHandler handler = entry->handler;
            const PropertiesProvider provider = entry->propertiesProvider;
            if (handler(message)) {
                return true;
            }
            QDBusMessage reply = message.createReply();
            reply << (provider ? provider() : QVariantMap{});
            m_connection.send(reply);
            return true;
        }

        // Empty interface: aggregate properties across all live registered interfaces.
        QVariantMap merged;
        struct LiveProvider
        {
            QPointer<QObject> owner;
            bool hasOwner = false;
            PropertiesProvider provider;
        };
        std::vector<LiveProvider> providers;
        providers.reserve(m_interfaces.size());
        for (const InterfaceEntry& entry : m_interfaces) {
            if ((!entry.hasOwner || !entry.owner.isNull()) && entry.propertiesProvider) {
                providers.push_back(LiveProvider{entry.owner, entry.hasOwner, entry.propertiesProvider});
            }
        }
        for (const LiveProvider& item : providers) {
            if (item.hasOwner && item.owner.isNull()) {
                continue;
            }
            const QVariantMap props = item.provider();
            for (auto it = props.cbegin(); it != props.cend(); ++it) {
                merged.insert(it.key(), it.value());
            }
        }
        QDBusMessage reply = message.createReply();
        reply << merged;
        m_connection.send(reply);
        return true;
    }

    if (member == QLatin1String("Set")) {
        if (args.size() != 3 || args.at(0).metaType().id() != QMetaType::QString
            || args.at(1).metaType().id() != QMetaType::QString) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid Properties.Set arguments")));
            return true;
        }
        const QString targetInterface = args.at(0).toString();
        const QString propertyName = args.at(1).toString();
        if (!targetInterface.isEmpty()) {
            const InterfaceEntry* entry = findEntry(targetInterface);
            if (!entry) {
                m_connection.send(
                    message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
                return true;
            }
            const MessageHandler handler = entry->handler;
            const PropertiesProvider provider = entry->propertiesProvider;
            if (handler(message)) {
                return true;
            }
            if (provider && provider().contains(propertyName)) {
                m_connection.send(
                    message.createErrorReply(QDBusError::PropertyReadOnly, QStringLiteral("Property is read-only")));
                return true;
            }
            m_connection.send(
                message.createErrorReply(QDBusError::UnknownProperty, QStringLiteral("Unknown property")));
            return true;
        }

        struct LiveCandidate
        {
            QPointer<QObject> owner;
            bool hasOwner = false;
            MessageHandler handler;
            PropertiesProvider provider;
        };
        std::vector<LiveCandidate> candidates;
        candidates.reserve(m_interfaces.size());
        for (const InterfaceEntry& entry : m_interfaces) {
            if ((!entry.hasOwner || !entry.owner.isNull()) && entry.handler) {
                candidates.push_back(
                    LiveCandidate{entry.owner, entry.hasOwner, entry.handler, entry.propertiesProvider});
            }
        }
        for (const LiveCandidate& candidate : candidates) {
            if (candidate.hasOwner && candidate.owner.isNull()) {
                continue;
            }
            if (candidate.handler(message)) {
                return true;
            }
            if (candidate.provider && candidate.provider().contains(propertyName)) {
                m_connection.send(
                    message.createErrorReply(QDBusError::PropertyReadOnly, QStringLiteral("Property is read-only")));
                return true;
            }
        }
        m_connection.send(message.createErrorReply(QDBusError::UnknownProperty, QStringLiteral("Unknown property")));
        return true;
    }

    return false;
}

bool PortalDesktopHost::handleDesktopMessage(const QDBusMessage& message)
{
    const QString iface = message.interface();

    if (iface == QLatin1String(kPropertiesInterface)) {
        return handlePropertiesMessage(message);
    }

    if (!iface.isEmpty()) {
        MessageHandler targetHandler;
        for (const InterfaceEntry& entry : m_interfaces) {
            if (entry.interfaceName == iface && (!entry.hasOwner || !entry.owner.isNull()) && entry.handler) {
                targetHandler = entry.handler;
                break;
            }
        }
        return targetHandler ? targetHandler(message) : false;
    }

    struct DispatchedHandler
    {
        QPointer<QObject> owner;
        bool hasOwner = false;
        MessageHandler handler;
    };
    std::vector<DispatchedHandler> handlers;
    handlers.reserve(m_interfaces.size());
    for (const InterfaceEntry& entry : m_interfaces) {
        if ((!entry.hasOwner || !entry.owner.isNull()) && entry.handler) {
            handlers.push_back(DispatchedHandler{entry.owner, entry.hasOwner, entry.handler});
        }
    }
    for (const DispatchedHandler& item : handlers) {
        if (item.hasOwner && item.owner.isNull()) {
            continue;
        }
        if (item.handler(message)) {
            return true;
        }
    }
    return false;
}

} // namespace PhosphorShellApp
