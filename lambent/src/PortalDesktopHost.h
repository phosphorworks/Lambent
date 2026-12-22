// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDBusConnection>
#include <QDBusMessage>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <memory>
#include <vector>

namespace PhosphorShellApp {

/// Shared D-Bus service and `/org/freedesktop/portal/desktop` virtual object
/// host for Lambent's `org.freedesktop.impl.portal.*` backends.
///
/// QtDBus permits only one virtual object per object path on a given
/// `QDBusConnection`. Hosting the desktop portal path here allows multiple
/// portal interfaces (such as `FileChooser` and `Inhibit`) to share
/// `org.freedesktop.impl.portal.desktop.lambent`, combine their introspection
/// XML, and dispatch messages by interface name. It answers
/// `org.freedesktop.DBus.Properties` from the properties of each interface,
/// because the frontend reads them when it makes its proxy.
///
/// Add every interface, then registerPortal(): the object is complete when
/// the name appears on the bus.
class PortalDesktopHost final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool registered READ isRegistered NOTIFY registeredChanged)

public:
    static constexpr const char* kDefaultServiceName = "org.freedesktop.impl.portal.desktop.lambent";
    static constexpr const char* kDesktopObjectPath = "/org/freedesktop/portal/desktop";
    static constexpr const char* kPropertiesInterface = "org.freedesktop.DBus.Properties";

    using MessageHandler = std::function<bool(const QDBusMessage&)>;
    using PropertiesProvider = std::function<QVariantMap()>;

    explicit PortalDesktopHost(QObject* parent = nullptr);
    PortalDesktopHost(QDBusConnection connection, QString serviceName, QObject* parent = nullptr);
    ~PortalDesktopHost() override;

    [[nodiscard]] QDBusConnection connection() const;
    [[nodiscard]] QString serviceName() const;
    [[nodiscard]] bool isRegistered() const noexcept
    {
        return m_registered;
    }

    /// Register an interface handler on `/org/freedesktop/portal/desktop`.
    /// If @p owner is destroyed, the entry is automatically removed.
    void addInterface(const QString& interfaceName, QString introspectionXml, QObject* owner, MessageHandler handler,
                      PropertiesProvider propertiesProvider = {});
    /// Takes the interface off the object: its calls, properties and
    /// introspection go. The other interfaces stay.
    void removeInterface(const QString& interfaceName);

    /// Registers the `/org/freedesktop/portal/desktop` virtual object, then
    /// the bus name, so that a caller that sees the name finds the object.
    /// False, with a warning, when the bus is not open or one of the two is
    /// taken.
    bool registerPortal();
    void unregisterPortal();

    /// Sends a signal of `interfaceName` from the object. False while the
    /// host is not registered.
    bool emitSignal(const QString& interfaceName, const QString& member, const QVariantList& arguments);

Q_SIGNALS:
    void registeredChanged();

private:
    class DesktopVirtualObject;

    struct InterfaceEntry
    {
        QString interfaceName;
        QString introspectionXml;
        QPointer<QObject> owner;
        bool hasOwner = false;
        QMetaObject::Connection destroyConnection;
        MessageHandler handler;
        PropertiesProvider propertiesProvider;
    };

    [[nodiscard]] QString combinedIntrospectionXml() const;
    bool handleDesktopMessage(const QDBusMessage& message);
    bool handlePropertiesMessage(const QDBusMessage& message);
    void unregisterPortalInternal(bool emitSignals);

    QDBusConnection m_connection;
    QString m_serviceName;
    bool m_registered = false;
    std::unique_ptr<DesktopVirtualObject> m_desktopObject;
    std::vector<InterfaceEntry> m_interfaces;
};

} // namespace PhosphorShellApp
