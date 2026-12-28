// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// NetworkManager and BlueZ on the private bus of a test. No test changes a real
// radio.
#pragma once

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QList>
#include <QMap>
#include <QStringList>
#include <QVariantMap>

#include <algorithm>
#include <utility>

// Named, not anonymous: a test class holds a RadioFixture, and a member of
// internal-linkage type warns (-Wsubobject-linkage) once the unity build includes this file.
namespace RadioTestSupport {
using Interfaces = QMap<QString, QVariantMap>;
using Objects = QMap<QDBusObjectPath, Interfaces>;

/// The property StateReason of a device of NetworkManager.
struct StateReason
{
    uint state = 0;
    uint reason = 0;
};
inline QDBusArgument& operator<<(QDBusArgument& argument, const StateReason& value)
{
    argument.beginStructure();
    argument << value.state << value.reason;
    argument.endStructure();
    return argument;
}
inline const QDBusArgument& operator>>(const QDBusArgument& argument, StateReason& value)
{
    argument.beginStructure();
    argument >> value.state >> value.reason;
    argument.endStructure();
    return argument;
}

inline const QString manager = QStringLiteral("org.freedesktop.NetworkManager");
inline const QString networkPath = QStringLiteral("/org/freedesktop/NetworkManager");
inline const QString wifiPath = networkPath + QStringLiteral("/Devices/1");
inline const QString modemPath = networkPath + QStringLiteral("/Devices/2");
inline const QString secondWifiPath = networkPath + QStringLiteral("/Devices/3");
inline const QString activePath = networkPath + QStringLiteral("/ActiveConnection/");
inline const QString deviceInterface = manager + QStringLiteral(".Device");
inline const QString wirelessInterface = deviceInterface + QStringLiteral(".Wireless");
inline const QString bluez = QStringLiteral("org.bluez");
inline const QString adapterInterface = QStringLiteral("org.bluez.Adapter1");
inline const QString bluetoothInterface = QStringLiteral("org.bluez.Device1");
inline const QString batteryInterface = QStringLiteral("org.bluez.Battery1");
inline const QString properties = QStringLiteral("org.freedesktop.DBus.Properties");
inline const QString objectManager = QStringLiteral("org.freedesktop.DBus.ObjectManager");
inline const QString firstAdapter = QStringLiteral("/org/bluez/hci0");
inline const QString secondAdapter = QStringLiteral("/org/bluez/hci1");

/// The states of a device of NetworkManager.
enum DeviceState : uint {
    Disconnected = 30,
    Prepare = 40,
    Activated = 100,
    Failed = 120,
};

struct AccessPointFixture
{
    QString ssid;
    int strength = 0;
    bool isSecured = false;
};
struct ProfileFixture
{
    QString uuid;
    QString name;
    QString type;
    QString ssid;
    bool isSecured = false;
};

class RadioFixture : public QDBusVirtualObject
{
public:
    explicit RadioFixture(QDBusConnection connection)
        : bus(std::move(connection))
    {
        qDBusRegisterMetaType<Interfaces>();
        qDBusRegisterMetaType<Objects>();
        qDBusRegisterMetaType<StateReason>();
    }
    QDBusConnection bus;
    QVariantMap network{{QStringLiteral("NetworkingEnabled"), true},
                        {QStringLiteral("WirelessEnabled"), true},
                        {QStringLiteral("WirelessHardwareEnabled"), true},
                        {QStringLiteral("WwanEnabled"), true},
                        {QStringLiteral("WwanHardwareEnabled"), true}};
    QMap<QString, QVariantMap> adapters{
        {firstAdapter,
         {{QStringLiteral("Address"), QStringLiteral("00:11:22:33:44:55")}, {QStringLiteral("Powered"), true}}},
        {secondAdapter,
         {{QStringLiteral("Address"), QStringLiteral("00:11:22:33:44:66")}, {QStringLiteral("Powered"), false}}}};
    QStringList writes;
    /// How many of them turn a radio off.
    int writesOff = 0;
    QString denied;
    QString deniedError = QStringLiteral("org.freedesktop.DBus.Error.AccessDenied");
    bool delayed = false;
    QList<QDBusMessage> held;

    // Wi-Fi: the access points by their path, and the connections in their order.
    QMap<QString, AccessPointFixture> points;
    QList<ProfileFixture> profiles;
    QStringList activeProfiles;
    uint wifiState = Disconnected;
    QString activePoint = QStringLiteral("/");
    qint64 lastScan = 1;
    /// The state of a second Wi-Fi device, or 0 without one.
    uint secondWifiState = 0;
    QString secondActivePoint = QStringLiteral("/");
    /// A connect gets its answer, but the state of the device does not follow.
    bool isWifiSlow = false;

    // Bluetooth: the devices by their path.
    QMap<QString, QVariantMap> devices;
    QMap<QString, int> batteries;
    /// The reads below heldPath wait for releaseReads(): those of the active connections.
    bool holdsReads = false;
    QString heldPath = activePath;
    QList<QDBusMessage> heldReads;
    /// The search finds this network. Its signal comes after the end of the search.
    AccessPointFixture newPoint;
    /// The names on the bus that search with StartDiscovery.
    QStringList searches;

    /// The methods that change something, in their order.
    QStringList calls;
    /// These methods give an error.
    QStringList refused;
    /// These methods give no answer.
    QStringList silent;
    /// The test answers these methods itself, from heldCalls.
    QStringList late;
    QList<QDBusMessage> heldCalls;

    QString introspect(const QString&) const override
    {
        return {};
    }
    void changed(const QString& path, const QString& interface, const QVariantMap& values)
    {
        auto signal = QDBusMessage::createSignal(path, properties, QStringLiteral("PropertiesChanged"));
        signal << interface << values << QStringList{};
        bus.send(signal);
    }
    void property(const QString& path, const QString& key, bool value)
    {
        const bool nm = path == networkPath;
        const bool isDevice = devices.contains(path);
        (nm ? network : isDevice ? devices[path] : adapters[path]).insert(key, value);
        changed(path, nm ? manager : isDevice ? bluetoothInterface : adapterInterface, {{key, value}});
    }
    void setWifiState(uint state, uint reason = 0)
    {
        wifiState = state;
        changed(wifiPath, deviceInterface,
                {{QStringLiteral("StateReason"), QVariant::fromValue(StateReason{state, reason})},
                 {QStringLiteral("State"), state}});
    }
    void joinSecondWifi(const QString& point)
    {
        secondActivePoint = point;
        secondWifiState = Activated;
        changed(secondWifiPath, wirelessInterface,
                {{QStringLiteral("ActiveAccessPoint"), QVariant::fromValue(QDBusObjectPath(point))}});
        changed(secondWifiPath, deviceInterface, {{QStringLiteral("State"), secondWifiState}});
    }
    void finishSearch()
    {
        changed(wifiPath, wirelessInterface, {{QStringLiteral("LastScan"), ++lastScan}});
    }
    void setActivePoint(const QString& path)
    {
        activePoint = path;
        changed(wifiPath, wirelessInterface,
                {{QStringLiteral("ActiveAccessPoint"), QVariant::fromValue(QDBusObjectPath(path))}});
    }
    void addPoint(const QString& path, const AccessPointFixture& point)
    {
        points.insert(path, point);
        auto signal = QDBusMessage::createSignal(wifiPath, wirelessInterface, QStringLiteral("AccessPointAdded"));
        signal << QVariant::fromValue(QDBusObjectPath(path));
        bus.send(signal);
    }
    void addProfile(const ProfileFixture& profile)
    {
        profiles.append(profile);
        auto signal =
            QDBusMessage::createSignal(networkPath + QStringLiteral("/Settings"), manager + QStringLiteral(".Settings"),
                                       QStringLiteral("NewConnection"));
        signal << QVariant::fromValue(
            QDBusObjectPath(networkPath + QStringLiteral("/Settings/%1").arg(profiles.size() - 1)));
        bus.send(signal);
    }
    void setProfileSsid(qsizetype index, const QString& ssid)
    {
        profiles[index].ssid = ssid;
        bus.send(QDBusMessage::createSignal(networkPath + QStringLiteral("/Settings/%1").arg(index),
                                            manager + QStringLiteral(".Settings.Connection"),
                                            QStringLiteral("Updated")));
    }
    void setBattery(const QString& path, int percent)
    {
        batteries.insert(path, percent);
        changed(path, batteryInterface, {{QStringLiteral("Percentage"), QVariant::fromValue(uchar(percent))}});
    }
    void setConnectivity(uint connectivity, const QString& type)
    {
        const QVariantMap values{{QStringLiteral("Connectivity"), connectivity},
                                 {QStringLiteral("PrimaryConnectionType"), type}};
        network.insert(values);
        changed(networkPath, manager, values);
    }
    void setStrength(const QString& path, int strength)
    {
        points[path].strength = strength;
        changed(path, manager + QStringLiteral(".AccessPoint"),
                {{QStringLiteral("Strength"), QVariant::fromValue(uchar(strength))}});
    }
    void releaseReads()
    {
        holdsReads = false;
        const auto reads = std::exchange(heldReads, {});
        for (const auto& read : reads)
            bus.send(read.createReply(answer(read)));
    }
    void joinWifi(const QString& ssid)
    {
        if (isWifiSlow)
            return;
        setWifiState(Prepare);
        QString strongest;
        for (auto it = points.cbegin(); it != points.cend(); ++it) {
            if (it->ssid == ssid && (strongest.isEmpty() || it->strength > points.value(strongest).strength))
                strongest = it.key();
        }
        setActivePoint(strongest);
        setWifiState(Activated);
    }
    void addObject(const QString& path, const QString& interface, const QVariantMap& values)
    {
        auto signal = QDBusMessage::createSignal(QStringLiteral("/"), objectManager, QStringLiteral("InterfacesAdded"));
        signal << QVariant::fromValue(QDBusObjectPath(path)) << QVariant::fromValue(Interfaces{{interface, values}});
        bus.send(signal);
    }
    void addAdapter(const QString& path, bool isOn = true)
    {
        adapters.insert(
            path,
            {{QStringLiteral("Address"), QStringLiteral("00:11:22:33:44:77")}, {QStringLiteral("Powered"), isOn}});
        addObject(path, adapterInterface, adapters.value(path));
    }
    void removeAdapter(const QString& path)
    {
        adapters.remove(path);
        removeObject(path, adapterInterface);
    }
    void removeDevice(const QString& path)
    {
        devices.remove(path);
        removeObject(path, bluetoothInterface);
    }
    void removeObject(const QString& path, const QString& interface)
    {
        auto signal =
            QDBusMessage::createSignal(QStringLiteral("/"), objectManager, QStringLiteral("InterfacesRemoved"));
        signal << QVariant::fromValue(QDBusObjectPath(path)) << QStringList{interface};
        bus.send(signal);
    }
    void finishWrite(const QDBusMessage& message)
    {
        const auto key = message.arguments().at(1).toString();
        if (denied == key) {
            bus.send(message.createErrorReply(deniedError, QStringLiteral("Fixture refusal")));
            return;
        }
        property(message.path(), key, qvariant_cast<QDBusVariant>(message.arguments().at(2)).variant().toBool());
        bus.send(message.createReply());
    }
    void releaseWrites()
    {
        const auto requests = std::exchange(held, {});
        for (const auto& request : requests)
            finishWrite(request);
    }
    bool handleMessage(const QDBusMessage& message, const QDBusConnection&) override
    {
        const QString method = message.member();
        if (silent.contains(method)) {
            calls.append(method);
            message.setDelayedReply(true);
            return true;
        }
        if (late.contains(method)) {
            calls.append(method);
            message.setDelayedReply(true);
            heldCalls.append(message);
            return true;
        }
        if (refused.contains(method)) {
            calls.append(method);
            bus.send(message.createErrorReply(QStringLiteral("org.freedesktop.DBus.Error.AccessDenied"),
                                              QStringLiteral("Fixture refusal")));
            return true;
        }
        if (method == QLatin1String("Set")) {
            writes.append(message.arguments().at(1).toString());
            writesOff += qvariant_cast<QDBusVariant>(message.arguments().at(2)).variant().toBool() ? 0 : 1;
            if (delayed) {
                message.setDelayedReply(true);
                held.append(message);
            } else {
                finishWrite(message);
            }
            return true;
        }
        if (holdsReads && message.path().startsWith(heldPath)) {
            message.setDelayedReply(true);
            heldReads.append(message);
            return true;
        }
        bus.send(message.createReply(answer(message)));
        act(message);
        return true;
    }

private:
    static QList<QDBusObjectPath> pathsOf(const QStringList& paths)
    {
        QList<QDBusObjectPath> result;
        for (const QString& path : paths)
            result.append(QDBusObjectPath(path));
        return result;
    }
    QString profilePath(qsizetype index) const
    {
        return networkPath + QStringLiteral("/Settings/%1").arg(index);
    }
    QStringList numbered(const QString& prefix, qsizetype count) const
    {
        QStringList paths;
        for (qsizetype i = 0; i < count; ++i)
            paths.append(prefix + QString::number(i));
        return paths;
    }
    QVariantMap valuesOf(const QString& path, const QString& interface) const
    {
        if (path == networkPath) {
            QVariantMap values = network;
            values.insert(QStringLiteral("ActiveConnections"),
                          QVariant::fromValue(pathsOf(numbered(activePath, activeProfiles.size()))));
            return values;
        }
        if (path.startsWith(activePath))
            return {{QStringLiteral("Uuid"), activeProfiles.value(path.sliced(activePath.size()).toInt())}};
        if (adapters.contains(path))
            return adapters.value(path);
        if (devices.contains(path))
            return devices.value(path);
        if (points.contains(path)) {
            const AccessPointFixture point = points.value(path);
            return {{QStringLiteral("Ssid"), point.ssid.toUtf8()},
                    {QStringLiteral("Strength"), QVariant::fromValue(uchar(point.strength))},
                    {QStringLiteral("RsnFlags"), point.isSecured ? 256u : 0u}};
        }
        if (interface == wirelessInterface)
            return {{QStringLiteral("ActiveAccessPoint"),
                     QVariant::fromValue(QDBusObjectPath(path == secondWifiPath ? secondActivePoint : activePoint))},
                    {QStringLiteral("LastScan"), lastScan}};
        if (path == secondWifiPath)
            return {{QStringLiteral("DeviceType"), 2u},
                    {QStringLiteral("State"), secondWifiState},
                    {QStringLiteral("Managed"), true}};
        const bool wifi = path == wifiPath;
        return {{QStringLiteral("DeviceType"), wifi ? 2u : 8u},
                {QStringLiteral("State"), wifi ? wifiState : uint(Disconnected)},
                {QStringLiteral("Managed"), true}};
    }
    QVariantList answer(const QDBusMessage& message) const
    {
        const QString method = message.member();
        const QVariantList arguments = message.arguments();
        if (method == QLatin1String("GetAll"))
            return {valuesOf(message.path(), arguments.value(0).toString())};
        if (method == QLatin1String("GetDevices"))
            return {QVariant::fromValue(pathsOf(secondWifiState > 0 ? QStringList{wifiPath, modemPath, secondWifiPath}
                                                                    : QStringList{wifiPath, modemPath}))};
        if (method == QLatin1String("GetAllAccessPoints"))
            return {QVariant::fromValue(pathsOf(points.keys()))};
        if (method == QLatin1String("ListConnections"))
            return {
                QVariant::fromValue(pathsOf(numbered(networkPath + QStringLiteral("/Settings/"), profiles.size())))};
        if (method == QLatin1String("GetSettings")) {
            const ProfileFixture profile = profiles.value(message.path().section(u'/', -1).toInt());
            Interfaces settings{{QStringLiteral("connection"),
                                 {{QStringLiteral("id"), profile.name},
                                  {QStringLiteral("uuid"), profile.uuid},
                                  {QStringLiteral("type"), profile.type}}}};
            if (!profile.ssid.isEmpty())
                settings.insert(profile.type, {{QStringLiteral("ssid"), profile.ssid.toUtf8()}});
            if (profile.isSecured)
                settings.insert(QStringLiteral("802-11-wireless-security"),
                                {{QStringLiteral("key-mgmt"), QStringLiteral("wpa-psk")}});
            return {QVariant::fromValue(settings)};
        }
        if (method == QLatin1String("GetManagedObjects")) {
            Objects objects;
            for (auto it = adapters.cbegin(); it != adapters.cend(); ++it)
                objects.insert(QDBusObjectPath(it.key()), {{adapterInterface, it.value()}});
            for (auto it = devices.cbegin(); it != devices.cend(); ++it) {
                Interfaces interfaces{{bluetoothInterface, it.value()}};
                if (batteries.contains(it.key()))
                    interfaces.insert(
                        batteryInterface,
                        {{QStringLiteral("Percentage"), QVariant::fromValue(uchar(batteries.value(it.key())))}});
                objects.insert(QDBusObjectPath(it.key()), interfaces);
            }
            return {QVariant::fromValue(objects)};
        }
        const QVariant active = QVariant::fromValue(QDBusObjectPath(activePath + QStringLiteral("0")));
        if (method == QLatin1String("ActivateConnection"))
            return {active};
        if (method == QLatin1String("AddAndActivateConnection"))
            return {QVariant::fromValue(QDBusObjectPath(profilePath(0))), active};
        return {};
    }
    /// What the services do after their answer.
    void act(const QDBusMessage& message)
    {
        const QString method = message.member();
        const QVariantList arguments = message.arguments();
        const auto pathAt = [&arguments](int index) {
            return qvariant_cast<QDBusObjectPath>(arguments.value(index)).path();
        };
        if (method == QLatin1String("Enable")) {
            writes.append(QStringLiteral("FORBIDDEN_GLOBAL_ENABLE"));
            return;
        }
        static const QStringList changes{QStringLiteral("ActivateConnection"),
                                         QStringLiteral("AddAndActivateConnection"),
                                         QStringLiteral("Connect"),
                                         QStringLiteral("Disconnect"),
                                         QStringLiteral("RemoveDevice"),
                                         QStringLiteral("RequestScan"),
                                         QStringLiteral("StartDiscovery")};
        if (!changes.contains(method))
            return;
        calls.append(method);
        if (method == QLatin1String("ActivateConnection")) {
            joinWifi(profiles.value(pathAt(0).section(u'/', -1).toInt()).ssid);
        } else if (method == QLatin1String("AddAndActivateConnection")) {
            const auto settings = qdbus_cast<Interfaces>(arguments.value(0));
            joinWifi(QString::fromUtf8(
                settings.value(QStringLiteral("802-11-wireless")).value(QStringLiteral("ssid")).toByteArray()));
        } else if (method == QLatin1String("RequestScan")) {
            finishSearch();
            if (!newPoint.ssid.isEmpty()) {
                addPoint(networkPath + QStringLiteral("/AccessPoint/new"), std::exchange(newPoint, {}));
            }
        } else if (method == QLatin1String("RemoveDevice")) {
            removeDevice(pathAt(0));
        } else if (method == QLatin1String("StartDiscovery")) {
            searches.append(message.service());
        } else if (devices.contains(message.path())) {
            property(message.path(), QStringLiteral("Connected"), method == QLatin1String("Connect"));
        } else if (method == QLatin1String("Disconnect")) {
            setWifiState(Disconnected);
            setActivePoint(QStringLiteral("/"));
        }
    }
};
} // namespace RadioTestSupport

Q_DECLARE_METATYPE(RadioTestSupport::StateReason)
