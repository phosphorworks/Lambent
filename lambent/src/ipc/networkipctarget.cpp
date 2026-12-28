// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/NetworkIpcTarget.h"

#include "AirplaneController.h"

#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorServiceNetwork/AccessPoint.h>
#include <PhosphorServiceNetwork/NetworkConnection.h>
#include <PhosphorServiceNetwork/NetworkDevice.h>
#include <PhosphorServiceNetwork/NetworkHost.h>

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QSet>

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>

namespace PhosphorShellApp {

using PhosphorIpc::IpcErrorInfo;
using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;
using PhosphorIpc::IpcPendingReply;
using PhosphorIpc::IpcResultField;
using PhosphorServiceNetwork::AccessPoint;
using PhosphorServiceNetwork::NetworkConnection;
using PhosphorServiceNetwork::NetworkDevice;
using PhosphorServiceNetwork::NetworkHost;

namespace {

// The time that the panel gives a network too.
constexpr int kConnectMs = 60000;
constexpr int kDisconnectMs = 10000;
constexpr int kScanMs = 10000;
/// The time without a new network after which the list is complete.
constexpr int kScanSettleMs = 300;
/// The time that the next network has to start after the old one ended.
constexpr int kTakeoverMs = 1000;
constexpr int kReadMs = 5000;
/// The longest wait for the name of the active access point. A hidden network has none.
constexpr int kPointMs = 1000;
/// NM_DEVICE_STATE_REASON_NO_SECRETS.
constexpr uint kNoSecrets = 7;
/// NM_DEVICE_STATE_REASON_NEW_ACTIVATION.
constexpr uint kNewActivation = 60;
const QString kWifiProfile = QStringLiteral("802-11-wireless");
const QString kNetworkManager = QStringLiteral("org.freedesktop.NetworkManager");
const QString kNetworkPanel = QStringLiteral("lambentctl call panels.show quick-settings network");

IpcErrorInfo noWifi()
{
    return {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
            .description = QStringLiteral("NetworkManager does not run, or Wi-Fi is off or not there.")};
}

IpcErrorInfo busy(const QString& description)
{
    return {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Busy), .description = description};
}

QList<IpcResultField> stateFields()
{
    const QString boolean = QStringLiteral("boolean");
    return {
        {.name = QStringLiteral("connectivity"),
         .description = QStringLiteral("full, limited, portal (a page asks for a login), none or unknown."),
         .type = QStringLiteral("string")},
        {.name = QStringLiteral("wifi"),
         .description = QStringLiteral("The connected Wi-Fi network. null: none."),
         .type = QStringLiteral("object")},
        {.name = QStringLiteral("wifi.ssid"),
         .description = QStringLiteral("The name of the network."),
         .type = QStringLiteral("string"),
         .isPrivate = true},
        {.name = QStringLiteral("wifi.strength"), .type = QStringLiteral("integer"), .unit = QStringLiteral("%")},
        {.name = QStringLiteral("wired"),
         .description = QStringLiteral("A network cable is connected."),
         .type = boolean},
        {.name = QStringLiteral("wwan"), .description = QStringLiteral("Mobile data is connected."), .type = boolean}};
}

QList<IpcResultField> networkFields()
{
    const QString boolean = QStringLiteral("boolean");
    return {{.name = QStringLiteral("ssid"),
             .description = QStringLiteral("The name of the network."),
             .type = QStringLiteral("string"),
             .isPrivate = true},
            {.name = QStringLiteral("strength"), .type = QStringLiteral("integer"), .unit = QStringLiteral("%")},
            {.name = QStringLiteral("secured"),
             .description = QStringLiteral("The network needs a password or a login."),
             .type = boolean},
            {.name = QStringLiteral("saved"),
             .description = QStringLiteral("NetworkManager has a connection for it, so connect needs no password."),
             .type = boolean},
            {.name = QStringLiteral("connected"), .type = boolean}};
}

QList<IpcFunctionInfo> networkFunctions()
{
    const QString text = QStringLiteral("string");
    return {
        {.name = QStringLiteral("status"),
         .lockClass = IpcLockClass::Reduced,
         .description =
             QStringLiteral("The connections of the computer. No event tells a change of the signal strength "
                            "alone, because it changes all the time."),
         .result = {.fields = stateFields()}},
        {.name = QStringLiteral("accessPoints"),
         .lockClass = IpcLockClass::Reduced,
         .description = QStringLiteral("The Wi-Fi networks that the computer found, the strongest one first. A network "
                                       "with several access points is one entry. scan searches again."),
         .result = {.fields = networkFields()}},
        {.name = QStringLiteral("connections"),
         .lockClass = IpcLockClass::Reduced,
         .timeoutMs = 2 * kReadMs + 2000,
         .description = QStringLiteral("The saved connections of NetworkManager."),
         .result = {.type = QStringLiteral("array"),
                    .fields = {{.name = QStringLiteral("id"),
                                .description = QStringLiteral("The UUID of the connection."),
                                .type = text,
                                .isPrivate = true},
                               {.name = QStringLiteral("name"), .type = text, .isPrivate = true},
                               {.name = QStringLiteral("type"),
                                .description = QStringLiteral("The type of NetworkManager, such as 802-11-wireless."),
                                .type = text},
                               {.name = QStringLiteral("active"),
                                .description = QStringLiteral("The connection is in use."),
                                .type = QStringLiteral("boolean")}}},
         .errors = {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
                     .description = QStringLiteral("NetworkManager does not run or gave no answer.")}}},
        {.name = QStringLiteral("scan"),
         .lockClass = IpcLockClass::Refused,
         .timeoutMs = kScanMs + 2000,
         .description = QStringLiteral("Searches for Wi-Fi networks, and answers when the search ends."),
         .result = {.description = QStringLiteral("The networks, as accessPoints gives them."),
                    .type = QStringLiteral("array"),
                    .fields = networkFields()},
         .errors = {noWifi(),
                    busy(QStringLiteral("Another search runs.")),
                    {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::CallFailed),
                     .description = QStringLiteral("NetworkManager refused the search, for example a short time after "
                                                   "the last one, or it did not end in 10 seconds.")}}},
        {.name = QStringLiteral("connect"),
         .lockClass = IpcLockClass::Refused,
         .timeoutMs = kConnectMs + 2000,
         .description = QStringLiteral("Connects to a Wi-Fi network that is saved or open, and answers when it is "
                                       "connected. It takes no password. This can end a remote session."),
         .arguments = {{.name = QStringLiteral("ssid"),
                        .description = QStringLiteral("The name of the network, as accessPoints gives it.")}},
         .result = {.description = QStringLiteral("The new state."),
                    .type = QStringLiteral("object"),
                    .fields = stateFields()},
         .errors = {noWifi(),
                    busy(QStringLiteral("Another change of the connection waits for its answer.")),
                    {.code = QString::fromLatin1(ShellErrorCode::NoNetwork),
                     .description = QStringLiteral("The computer found no network with this name, or the saved network "
                                                   "has a password and the one that it found has none.")},
                    {.code = QString::fromLatin1(ShellErrorCode::PasswordRequired),
                     .description = QStringLiteral("The network needs a password or a login that is not saved, or the "
                                                   "saved one is not correct. Connect in the network panel.")},
                    {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Canceled),
                     .description = QStringLiteral("disconnect came before the network was connected.")},
                    {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::CallFailed),
                     .description = QStringLiteral("The network did not connect in 60 seconds, or NetworkManager "
                                                   "refused.")}}},
        {.name = QStringLiteral("disconnect"),
         .lockClass = IpcLockClass::Refused,
         .timeoutMs = kDisconnectMs + 2000,
         .description = QStringLiteral("Disconnects Wi-Fi, also while it connects. Wi-Fi stays on, but the computer "
                                       "joins no network by itself until you connect one. This can end a remote "
                                       "session."),
         .result = {.description = QStringLiteral("The new state."),
                    .type = QStringLiteral("object"),
                    .fields = stateFields()},
         .errors = {noWifi(),
                    busy(QStringLiteral("Another disconnect waits for its answer.")),
                    {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::CallFailed),
                     .description = QStringLiteral("NetworkManager refused, or Wi-Fi was still connected after 10 "
                                                   "seconds.")}}},
    };
}

QString connectivityName(NetworkHost::Connectivity connectivity)
{
    switch (connectivity) {
    case NetworkHost::NoConnectivity:
        return QStringLiteral("none");
    case NetworkHost::Portal:
        return QStringLiteral("portal");
    case NetworkHost::Limited:
        return QStringLiteral("limited");
    case NetworkHost::Full:
        return QStringLiteral("full");
    case NetworkHost::UnknownConnectivity:
        break;
    }
    return QStringLiteral("unknown");
}

/// Reads the properties of an object of NetworkManager. @p done gets nothing
/// after an error.
void readProperties(const QString& path, const QString& interface, QObject* owner,
                    std::function<void(const std::optional<QVariantMap>&)> done)
{
    QDBusMessage message = QDBusMessage::createMethodCall(
        kNetworkManager, path, QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("GetAll"));
    message << interface;
    auto* watcher = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(message, kReadMs), owner);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, owner,
                     [done = std::move(done)](QDBusPendingCallWatcher* call) {
                         call->deleteLater();
                         const QDBusPendingReply<QVariantMap> reply = *call;
                         done(reply.isError() ? std::nullopt : std::optional<QVariantMap>(reply.value()));
                     });
}

} // namespace

NetworkIpcTarget::NetworkIpcTarget(const ShellIpcContext& context)
    : StatusIpcTarget(
          context, QStringLiteral("network"), networkFunctions(),
          QStringLiteral(
              "The computer has another connectivity, Wi-Fi network, cable or mobile connection. A change of the "
              "signal strength alone brings no event. It also comes after an unlock, when status, accessPoints or "
              "connections left out the names."),
          QStringLiteral(
              "The new state, as status gives it, but without the name of the network, and connected, which is true "
              "while a connection carries the traffic."),
          {{.name = QStringLiteral("accessPointsChanged"),
            .description =
                QStringLiteral("A network comes, goes or changes. A change of the signal strength alone brings no "
                               "event. It also comes after an unlock, when accessPoints left out the names."),
            .arguments = {{.name = QStringLiteral("state"),
                           .description =
                               QStringLiteral("The networks, as accessPoints gives them, but without the names.")}},
            .query = QStringLiteral("accessPoints")},
           {.name = QStringLiteral("connectionsChanged"),
            .description =
                QStringLiteral("A saved connection comes, goes or changes, or a device starts or ends a connection. "
                               "The shell does not follow the VPN connections, so the start or the end of one can "
                               "bring no event. It also comes after an unlock, when connections left out the names."),
            .arguments = {{.name = QStringLiteral("state"),
                           .description = QStringLiteral("count, the number of the saved connections.")}},
            .query = QStringLiteral("connections")}})
    , m_host(context.airplane->network())
{
    m_accessPointsEvent = makeEvent(
        &NetworkIpcTarget::accessPointsChanged,
        [this] {
            return comparedNetworks();
        },
        std::function([this] {
            return networks(false);
        }));
    m_connectionsEvent = makeEvent(
        &NetworkIpcTarget::connectionsChanged,
        [this] {
            return comparedConnections();
        },
        std::function([this] {
            return QJsonObject{{QStringLiteral("count"), savedConnections().size()}};
        }));
    for (auto* event : {m_accessPointsEvent, m_connectionsEvent}) {
        // A network is saved when a connection has its name.
        QObject::connect(&m_profiles, &QAbstractItemModel::rowsInserted, event, &QueryEvent::schedule);
        QObject::connect(&m_profiles, &QAbstractItemModel::rowsRemoved, event, &QueryEvent::schedule);
        QObject::connect(&m_profiles, &QAbstractItemModel::modelReset, event, &QueryEvent::schedule);
        QObject::connect(&m_profiles, &QAbstractItemModel::dataChanged, event, &QueryEvent::schedule);
    }
    // The model does not tell another network name or security of a profile.
    const auto followSettings = [this] {
        for (int row = 0; row < m_profiles.rowCount(); ++row) {
            if (const NetworkConnection* profile = m_profiles.connectionAt(row)) {
                QObject::connect(profile, &NetworkConnection::settingsChanged, m_accessPointsEvent,
                                 &QueryEvent::schedule, Qt::UniqueConnection);
            }
        }
    };
    QObject::connect(&m_profiles, &QAbstractItemModel::rowsInserted, m_accessPointsEvent, followSettings);
    QObject::connect(&m_profiles, &QAbstractItemModel::modelReset, m_accessPointsEvent, followSettings);
    followSettings();
    QObject::connect(m_host, &NetworkHost::availableChanged, m_connectionsEvent, &QueryEvent::schedule);
    m_taskDeadline.setSingleShot(true);
    m_scanDeadline.setSingleShot(true);
    m_scanDeadline.setInterval(kScanMs);
    QObject::connect(&m_taskDeadline, &QTimer::timeout, this, [this] {
        if (m_task && m_task->isTakenOver && m_wifi && m_wifi->state() <= NetworkDevice::Disconnected) {
            finishTask();
            return;
        }
        // A disconnect here would also stop the network from before.
        failTask(PhosphorIpc::ErrorCode::CallFailed,
                 !m_task || m_task->ssid.isEmpty() ? QStringLiteral("Wi-Fi is still connected.")
                                                   : QStringLiteral("The network \"%1\" did not connect in %2 seconds.")
                                                         .arg(m_task->ssid)
                                                         .arg(kConnectMs / 1000));
    });
    m_scanSettle.setSingleShot(true);
    m_scanSettle.setInterval(kScanSettleMs);
    QObject::connect(&m_scanSettle, &QTimer::timeout, this, &NetworkIpcTarget::finishScan);
    QObject::connect(&m_points, &QAbstractItemModel::rowsInserted, this, [this] {
        // The name of a new network comes a moment after it.
        if (m_scan && m_scan->isOver) {
            m_scanSettle.start();
        }
    });
    QObject::connect(&m_scanDeadline, &QTimer::timeout, this, [this] {
        if (m_scan && m_scan->isOver) {
            finishScan();
            return;
        }
        failScan(PhosphorIpc::ErrorCode::CallFailed,
                 QStringLiteral("The search did not end in %1 seconds.").arg(kScanMs / 1000));
    });
    for (auto signal : {&NetworkHost::connectivityChanged, &NetworkHost::primaryConnectionTypeChanged}) {
        QObject::connect(m_host, signal, this, &NetworkIpcTarget::compareLater);
    }
    QObject::connect(m_host, &NetworkHost::deviceAdded, this, [this](NetworkDevice* device) {
        watch(device);
        chooseDevice();
    });
    // The removed device can still be in the list.
    QObject::connect(m_host, &NetworkHost::deviceRemoved, this, &NetworkIpcTarget::chooseDevice, Qt::QueuedConnection);
    QObject::connect(m_host, &NetworkHost::deviceRemoved, this, &NetworkIpcTarget::compareLater);
    m_comparison.setSingleShot(true);
    // The event after an unlock does not wait for the name of an access point, so a correction can follow it.
    QObject::connect(this, &StatusIpcTarget::changed, this, [this] {
        m_compared = comparedState();
    });
    QObject::connect(&m_comparison, &QTimer::timeout, this, [this] {
        // The name comes a moment after a new access point. An event before it would tell another network.
        if (isActivePointLoading()) {
            if (!m_isWaitingForPoint) {
                m_isWaitingForPoint = true;
                m_pointDeadline.setRemainingTime(kPointMs);
            }
            if (!m_pointDeadline.hasExpired()) {
                m_comparison.start(std::chrono::milliseconds(m_pointDeadline.remainingTime()));
                return;
            }
        }
        m_isWaitingForPoint = false;
        const QJsonObject now = comparedState();
        if (m_compared != now) {
            m_compared = now;
            repeatEvent();
        }
    });
    QObject::connect(m_host, &NetworkHost::operationFinished, this,
                     [this](const QString& operation, const QString& path, const QString& errorName) {
                         const bool isWifi = m_wifi && path == m_wifi->dbusPath();
                         if (operation == QLatin1String("RequestScan")) {
                             if (isWifi && !errorName.isEmpty()) {
                                 failScan(PhosphorIpc::ErrorCode::CallFailed,
                                          QStringLiteral("NetworkManager refused the search (%1).").arg(errorName));
                             }
                             return;
                         }
                         const QString reason =
                             QStringLiteral("NetworkManager refused the change (%1).").arg(errorName);
                         if (operation == QLatin1String("disconnect")) {
                             // The library also ends an old connection with this name, but on another path.
                             // A device without a connection refuses it, and settle() ends the call.
                             if (isWifi && !errorName.isEmpty() && m_task && m_task->ssid.isEmpty()
                                 && m_wifi->state() > NetworkDevice::Disconnected) {
                                 failTask(PhosphorIpc::ErrorCode::CallFailed, reason);
                             }
                             return;
                         }
                         if (operation != QLatin1String("connectToAccessPoint")
                             && operation != QLatin1String("activateConnection")) {
                             return;
                         }
                         // The answer does not name its request. Those of one kind come in their order.
                         if (int& late = m_lateAnswers[operation]; late > 0) {
                             --late;
                             return;
                         }
                         if (!m_task || m_task->request != operation) {
                             return;
                         }
                         m_task->request.clear();
                         if (!errorName.isEmpty()) {
                             failTask(PhosphorIpc::ErrorCode::CallFailed, reason);
                         }
                     });
    // The name of the active access point can come after the state.
    QObject::connect(&m_points, &QAbstractItemModel::rowsInserted, this, &NetworkIpcTarget::settle);
    QObject::connect(&m_points, &QAbstractItemModel::dataChanged, this, &NetworkIpcTarget::settle);
    QObject::connect(&m_points, &QAbstractItemModel::rowsInserted, this, &NetworkIpcTarget::compareLater);
    QObject::connect(&m_points, &QAbstractItemModel::rowsRemoved, this, &NetworkIpcTarget::compareLater);
    QObject::connect(&m_points, &QAbstractItemModel::modelReset, this, &NetworkIpcTarget::compareLater);
    QObject::connect(&m_points, &QAbstractItemModel::dataChanged, this, &NetworkIpcTarget::compareLater);
    for (NetworkDevice* device : m_host->devices()) {
        watch(device);
    }
    chooseDevice();
    m_compared = comparedState();
    rememberStatus();
}

void NetworkIpcTarget::watch(NetworkDevice* device)
{
    for (auto signal :
         {&NetworkDevice::deviceTypeChanged, &NetworkDevice::managedChanged, &NetworkDevice::stateChanged}) {
        QObject::connect(device, signal, this, &NetworkIpcTarget::chooseDevice);
        QObject::connect(device, signal, this, &NetworkIpcTarget::compareLater);
    }
    QObject::connect(device, &NetworkDevice::activeAccessPointPathChanged, this, &NetworkIpcTarget::compareLater);
    // A device can end one connection and have the next one before the comparison.
    QObject::connect(device, &NetworkDevice::stateChanged, this, [this, device] {
        if (device->state() == NetworkDevice::Activated) {
            ++m_activations;
        }
    });
    compareLater();
}

void NetworkIpcTarget::chooseDevice()
{
    const auto devices = m_host->devices();
    const auto isUsable = [](const NetworkDevice* device) {
        return device->deviceType() == NetworkDevice::Wifi && device->managed();
    };
    // With two of them, the connected one counts. A call that waits keeps its
    // device.
    const auto connected = std::ranges::find_if(devices, [&isUsable](const NetworkDevice* device) {
        return isUsable(device) && device->state() == NetworkDevice::Activated;
    });
    const auto first = std::ranges::find_if(devices, isUsable);
    const bool canStay = m_wifi && devices.contains(m_wifi) && isUsable(m_wifi);
    NetworkDevice* wifi = first == devices.cend() ? nullptr : *first;
    if (canStay && (m_task || m_scan || m_wifi->state() == NetworkDevice::Activated || connected == devices.cend())) {
        wifi = m_wifi;
    } else if (connected != devices.cend()) {
        wifi = *connected;
    }
    if (wifi == m_wifi && m_points.device() == wifi) {
        return;
    }
    if (m_wifi) {
        // Not the connections of watch(), which stay for the life of the device.
        QObject::disconnect(m_wifi, &NetworkDevice::stateChanged, this, &NetworkIpcTarget::settle);
        QObject::disconnect(m_wifi, &NetworkDevice::activeAccessPointPathChanged, this, &NetworkIpcTarget::settle);
        QObject::disconnect(m_wifi, &NetworkDevice::detailsChanged, this, nullptr);
    }
    m_wifi = wifi;
    m_points.setDevice(wifi);
    const QString gone = QStringLiteral("The Wi-Fi device was removed.");
    failTask(PhosphorIpc::ErrorCode::Unavailable, gone);
    failScan(PhosphorIpc::ErrorCode::Unavailable, gone);
    if (!wifi) {
        return;
    }
    QObject::connect(wifi, &NetworkDevice::stateChanged, this, &NetworkIpcTarget::settle);
    QObject::connect(wifi, &NetworkDevice::activeAccessPointPathChanged, this, &NetworkIpcTarget::settle);
    QObject::connect(wifi, &NetworkDevice::detailsChanged, this, [this] {
        if (m_scan && !m_scan->isOver && m_wifi && m_wifi->lastScan() != m_scan->previous) {
            m_scan->isOver = true;
            m_scanSettle.start();
        }
    });
}

void NetworkIpcTarget::chooseDeviceLater()
{
    // Queued: chooseDevice() itself ends calls.
    QMetaObject::invokeMethod(this, &NetworkIpcTarget::chooseDevice, Qt::QueuedConnection);
}

void NetworkIpcTarget::rememberLateAnswer(const QString& request)
{
    if (!request.isEmpty()) {
        ++m_lateAnswers[request];
    }
}

AccessPoint* NetworkIpcTarget::activeAccessPoint() const
{
    if (!m_wifi || m_wifi->state() != NetworkDevice::Activated) {
        return nullptr;
    }
    for (int row = 0; row < m_points.rowCount(); ++row) {
        AccessPoint* point = m_points.accessPointAt(row);
        if (point && point->dbusPath() == m_wifi->activeAccessPointPath()) {
            return point;
        }
    }
    return nullptr;
}

NetworkConnection* NetworkIpcTarget::savedProfile(const AccessPoint& point) const
{
    for (int row = 0; row < m_profiles.rowCount(); ++row) {
        NetworkConnection* profile = m_profiles.connectionAt(row);
        if (profile && profile->connectionType() == kWifiProfile && profile->ssid() == point.ssid()
            && profile->security().isEmpty() != point.secured()) {
            return profile;
        }
    }
    return nullptr;
}

QJsonObject NetworkIpcTarget::state(bool withNames) const
{
    const auto devices = m_host->devices();
    const auto isConnected = [&devices](NetworkDevice::DeviceType type) {
        return std::ranges::any_of(devices, [type](const NetworkDevice* device) {
            return device->deviceType() == type && device->state() == NetworkDevice::Activated;
        });
    };
    QJsonValue wifi(QJsonValue::Null);
    if (const AccessPoint* point = activeAccessPoint()) {
        QJsonObject network{{QStringLiteral("strength"), point->strength()}};
        if (withNames) {
            network.insert(QStringLiteral("ssid"), point->ssid());
        }
        wifi = network;
    }
    return {{QStringLiteral("connectivity"), connectivityName(m_host->connectivity())},
            {QStringLiteral("wifi"), wifi},
            {QStringLiteral("wired"), isConnected(NetworkDevice::Ethernet)},
            {QStringLiteral("wwan"), isConnected(NetworkDevice::Modem)}};
}

QJsonObject NetworkIpcTarget::status() const
{
    const bool withNames = !isReduced();
    const QJsonObject result = state(withNames);
    if (!withNames && result.value(QStringLiteral("wifi")).isObject()) {
        rememberLeftOut();
    }
    return result;
}

QJsonObject NetworkIpcTarget::eventState() const
{
    QJsonObject result = state(false);
    result.insert(QStringLiteral("connected"), !m_host->primaryConnectionType().isEmpty());
    return result;
}

bool NetworkIpcTarget::isActivePointLoading() const
{
    if (!m_wifi || m_wifi->state() != NetworkDevice::Activated || m_wifi->activeAccessPointPath().size() <= 1) {
        return false;
    }
    const AccessPoint* point = activeAccessPoint();
    return !point || point->ssid().isEmpty();
}

QJsonObject NetworkIpcTarget::comparedState() const
{
    QJsonObject result = eventState();
    if (const AccessPoint* point = activeAccessPoint()) {
        result.insert(QStringLiteral("wifi"), QJsonArray{point->ssid(), point->secured()});
    }
    return result;
}

void NetworkIpcTarget::compareLater()
{
    m_accessPointsEvent->schedule();
    m_connectionsEvent->schedule();
    m_comparison.start(0);
}

QJsonArray NetworkIpcTarget::networks(bool withNames) const
{
    std::vector<const AccessPoint*> strongest;
    for (int row = 0; row < m_points.rowCount(); ++row) {
        const AccessPoint* point = m_points.accessPointAt(row);
        // A hidden network has no name.
        if (!point || point->ssid().isEmpty()) {
            continue;
        }
        const auto same = std::ranges::find_if(strongest, [point](const AccessPoint* other) {
            return other->ssid() == point->ssid() && other->secured() == point->secured();
        });
        if (same == strongest.end()) {
            strongest.push_back(point);
        } else if (point->strength() > (*same)->strength()) {
            *same = point;
        }
    }
    std::ranges::stable_sort(strongest, std::ranges::greater{}, &AccessPoint::strength);
    const AccessPoint* active = activeAccessPoint();
    QJsonArray result;
    for (const AccessPoint* point : strongest) {
        const bool isActive = active && active->ssid() == point->ssid() && active->secured() == point->secured();
        QJsonObject network{{QStringLiteral("strength"), point->strength()},
                            {QStringLiteral("secured"), point->secured()},
                            {QStringLiteral("saved"), savedProfile(*point) != nullptr},
                            {QStringLiteral("connected"), isActive}};
        if (withNames) {
            network.insert(QStringLiteral("ssid"), point->ssid());
        }
        result.append(network);
    }
    return result;
}

QJsonValue NetworkIpcTarget::comparedNetworks() const
{
    QMap<QString, QJsonValue> byName;
    const QJsonArray all = networks(true);
    for (const QJsonValue& entry : all) {
        QJsonObject network = entry.toObject();
        network.remove(QStringLiteral("strength"));
        // Two networks can have one name, when only one of them is secured.
        const QChar kind = network.value(QStringLiteral("secured")).toBool() ? u's' : u'o';
        byName.insert(kind + network.value(QStringLiteral("ssid")).toString(), network);
    }
    QJsonArray sorted;
    for (const QJsonValue& network : std::as_const(byName)) {
        sorted.append(network);
    }
    return sorted;
}

QList<const NetworkConnection*> NetworkIpcTarget::savedConnections() const
{
    QList<const NetworkConnection*> profiles;
    for (int row = 0; row < m_profiles.rowCount(); ++row) {
        // The settings of a new connection come a moment later.
        if (const NetworkConnection* profile = m_profiles.connectionAt(row); profile && !profile->uuid().isEmpty()) {
            profiles.append(profile);
        }
    }
    return profiles;
}

QJsonValue NetworkIpcTarget::comparedConnections() const
{
    if (!m_host->available()) {
        return {};
    }
    QJsonArray profiles;
    for (const NetworkConnection* profile : savedConnections()) {
        profiles.append(QStringList{profile->uuid(), profile->id(), profile->connectionType()}.join(u'\n'));
    }
    QJsonObject devices;
    for (const NetworkDevice* device : m_host->devices()) {
        if (device->state() > NetworkDevice::Disconnected) {
            devices.insert(device->dbusPath(), device->state() == NetworkDevice::Activated);
        }
    }
    return QJsonObject{{QStringLiteral("profiles"), profiles},
                       {QStringLiteral("devices"), devices},
                       {QStringLiteral("activations"), m_activations}};
}

QJsonArray NetworkIpcTarget::accessPoints() const
{
    const bool withNames = !isReduced();
    const QJsonArray result = networks(withNames);
    if (!withNames && !result.isEmpty()) {
        rememberLeftOut();
        m_accessPointsEvent->rememberLeftOut();
    }
    return result;
}

void NetworkIpcTarget::connections()
{
    if (!m_host->available()) {
        // Without this question, the router sends SESSION_LOCKED for an error.
        (void)isReduced();
        fail(PhosphorIpc::ErrorCode::Unavailable, QStringLiteral("NetworkManager does not run."));
        return;
    }
    struct Query
    {
        IpcPendingReply reply;
        QSet<QString> active;
        qsizetype waiting = 0;
    };
    const auto query = std::make_shared<Query>();
    query->reply = deferReply();
    const auto finish = [this, query] {
        const bool withNames = !query->reply.isReduced();
        QJsonArray result;
        for (const NetworkConnection* profile : savedConnections()) {
            QJsonObject connection{{QStringLiteral("type"), profile->connectionType()},
                                   {QStringLiteral("active"), query->active.contains(profile->uuid())}};
            if (withNames) {
                connection.insert(QStringLiteral("id"), profile->uuid());
                connection.insert(QStringLiteral("name"), profile->id());
            } else {
                rememberLeftOut();
                m_connectionsEvent->rememberLeftOut();
            }
            result.append(connection);
        }
        query->reply.finish(result);
    };
    readProperties(
        QStringLiteral("/org/freedesktop/NetworkManager"), kNetworkManager, this,
        [this, query, finish](const std::optional<QVariantMap>& manager) {
            if (!manager) {
                (void)query->reply.isReduced();
                query->reply.fail(QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
                                  QStringLiteral("NetworkManager gave no answer."));
                return;
            }
            const auto paths = qdbus_cast<QList<QDBusObjectPath>>(manager->value(QStringLiteral("ActiveConnections")));
            query->waiting = paths.size();
            if (paths.isEmpty()) {
                finish();
            }
            for (const QDBusObjectPath& path : paths) {
                readProperties(path.path(), kNetworkManager + QStringLiteral(".Connection.Active"), this,
                               [query, finish](const std::optional<QVariantMap>& active) {
                                   // One that ended meanwhile gives an error.
                                   if (active) {
                                       query->active.insert(active->value(QStringLiteral("Uuid")).toString());
                                   }
                                   if (--query->waiting == 0) {
                                       finish();
                                   }
                               });
            }
        });
}

bool NetworkIpcTarget::wifiMissing()
{
    QString reason;
    if (!m_host->available()) {
        reason = QStringLiteral("NetworkManager does not run.");
    } else if (!m_wifi) {
        reason = QStringLiteral("The computer has no Wi-Fi.");
    } else if (!m_host->wirelessEnabled() || !m_host->wirelessHardwareEnabled()) {
        reason = QStringLiteral("Wi-Fi is off. radios.setWifi turns it on.");
    } else {
        return false;
    }
    fail(PhosphorIpc::ErrorCode::Unavailable, reason);
    return true;
}

void NetworkIpcTarget::scan()
{
    if (wifiMissing()) {
        return;
    }
    if (m_scan) {
        fail(PhosphorIpc::ErrorCode::Busy, QStringLiteral("Another search runs."));
        return;
    }
    m_scan = Scan{.reply = deferReply(), .previous = m_wifi->lastScan()};
    m_scanDeadline.start();
    m_host->scanWifi();
}

void NetworkIpcTarget::finishScan()
{
    m_scanDeadline.stop();
    m_scanSettle.stop();
    if (auto scan = std::exchange(m_scan, std::nullopt)) {
        chooseDeviceLater();
        scan->reply.finish(networks(true));
    }
}

void NetworkIpcTarget::failScan(const char* code, const QString& message)
{
    m_scanDeadline.stop();
    m_scanSettle.stop();
    if (auto scan = std::exchange(m_scan, std::nullopt)) {
        chooseDeviceLater();
        scan->reply.fail(QString::fromLatin1(code), message);
    }
}

void NetworkIpcTarget::start(const QString& ssid, int deadlineMs)
{
    m_task = Task{.reply = deferReply(), .ssid = ssid, .request = {}, .end = QDeadlineTimer(deadlineMs)};
    m_taskDeadline.start(deadlineMs);
}

void NetworkIpcTarget::connect(const QString& ssid)
{
    if (ssid.isEmpty()) {
        refuseArgument(QStringLiteral("ssid"), QStringLiteral("The name of the network is empty."));
        return;
    }
    if (wifiMissing()) {
        return;
    }
    if (m_task) {
        fail(PhosphorIpc::ErrorCode::Busy, QStringLiteral("Another change of the connection waits for its answer."));
        return;
    }
    if (const AccessPoint* active = activeAccessPoint(); active && active->ssid() == ssid) {
        start(ssid, kConnectMs);
        finishTask();
        return;
    }
    // A saved network goes first, then an open one, and then the strongest one.
    AccessPoint* chosen = nullptr;
    NetworkConnection* profile = nullptr;
    const auto rank = [](const NetworkConnection* saved, const AccessPoint& point) {
        return std::tuple(saved != nullptr, !point.secured(), point.strength());
    };
    for (int row = 0; row < m_points.rowCount(); ++row) {
        AccessPoint* point = m_points.accessPointAt(row);
        if (!point || point->ssid() != ssid) {
            continue;
        }
        NetworkConnection* saved = savedProfile(*point);
        if (!chosen || rank(saved, *point) > rank(profile, *chosen)) {
            chosen = point;
            profile = saved;
        }
    }
    if (!chosen) {
        fail(ShellErrorCode::NoNetwork,
             QStringLiteral("There is no network \"%1\". network.scan searches again.").arg(ssid));
        return;
    }
    if (!profile && chosen->secured()) {
        fail(ShellErrorCode::PasswordRequired,
             QStringLiteral("The network \"%1\" needs a password or a login that is not saved. Connect to it in the "
                            "network panel: %2")
                 .arg(ssid, kNetworkPanel));
        return;
    }
    const auto isSaved = [this, &ssid] {
        for (int row = 0; row < m_profiles.rowCount(); ++row) {
            const NetworkConnection* saved = m_profiles.connectionAt(row);
            if (saved && saved->connectionType() == kWifiProfile && saved->ssid() == ssid) {
                return true;
            }
        }
        return false;
    };
    // An open network can take the name of a private one.
    if (!profile && isSaved()) {
        fail(ShellErrorCode::NoNetwork,
             QStringLiteral("The saved network \"%1\" has a password, but the one that the computer found has none. "
                            "If you trust it, connect to it in the network panel: %2")
                 .arg(ssid, kNetworkPanel));
        return;
    }
    start(ssid, kConnectMs);
    m_task->request = profile ? QStringLiteral("activateConnection") : QStringLiteral("connectToAccessPoint");
    if (profile) {
        m_host->activateConnection(profile, m_wifi);
    } else {
        m_host->connectToAccessPoint(m_wifi, chosen);
    }
}

void NetworkIpcTarget::disconnect()
{
    if (wifiMissing()) {
        return;
    }
    if (m_task && m_task->ssid.isEmpty()) {
        fail(PhosphorIpc::ErrorCode::Busy, QStringLiteral("Another disconnect waits for its answer."));
        return;
    }
    const bool wasConnecting = m_task.has_value();
    failTask(PhosphorIpc::ErrorCode::Canceled, QStringLiteral("disconnect came before the network was connected."));
    start(QString(), kDisconnectMs);
    if (m_wifi->state() > NetworkDevice::Disconnected) {
        m_host->disconnectDevice(m_wifi);
        return;
    }
    // NetworkManager can still start the network that the connect asked for.
    if (wasConnecting) {
        m_host->disconnectDevice(m_wifi);
        waitForTakeover();
        return;
    }
    settle();
}

void NetworkIpcTarget::waitForTakeover()
{
    m_task->isTakenOver = true;
    m_taskDeadline.start(int(std::min<qint64>(kTakeoverMs, m_task->end.remainingTime())));
}

void NetworkIpcTarget::settle()
{
    if (!m_task || !m_wifi) {
        return;
    }
    const auto state = m_wifi->state();
    if (m_task->ssid.isEmpty()) {
        if (state == NetworkDevice::Disconnected && (m_task->isTakenOver || m_wifi->stateReason() == kNewActivation)) {
            // The device leaves the old network for another one. NetworkManager ignores a Disconnect while it
            // deactivates, and starts the next network after it (nm-device.c, _set_state_full()).
            if (!m_task->isTakenOver) {
                waitForTakeover();
            }
        } else if (state <= NetworkDevice::Disconnected) {
            finishTask();
        } else if (m_task->isTakenOver) {
            m_task->isTakenOver = false;
            m_taskDeadline.start(int(m_task->end.remainingTime()));
            m_host->disconnectDevice(m_wifi);
        }
        return;
    }
    const AccessPoint* active = activeAccessPoint();
    if (active && active->ssid() == m_task->ssid) {
        finishTask();
        return;
    }
    // The end of the network from before, or of the one that it still joined.
    const bool isOld = state == NetworkDevice::Disconnected && m_wifi->stateReason() == kNewActivation;
    if (state >= NetworkDevice::Activated && state != NetworkDevice::Failed) {
        m_task->hasStarted = false;
    } else if (isOld) {
        m_task->hasStarted = false;
        return;
    }
    // The device can go through Failed so fast that only Disconnected shows.
    const bool isEnd = state == NetworkDevice::Failed || state < NetworkDevice::Disconnected
        || (state == NetworkDevice::Disconnected && m_task->hasStarted);
    if (!isEnd) {
        m_task->hasStarted |= state > NetworkDevice::Disconnected && state < NetworkDevice::Activated;
        return;
    }
    // NetworkManager did not start this network yet, so another one failed.
    if (!m_task->request.isEmpty()) {
        m_task->hasStarted = false;
        return;
    }
    if (m_wifi->stateReason() == kNoSecrets) {
        failTask(ShellErrorCode::PasswordRequired,
                 QStringLiteral("The saved password of \"%1\" is missing or not correct. Connect to it in the network "
                                "panel: %2")
                     .arg(m_task->ssid, kNetworkPanel));
        return;
    }
    failTask(PhosphorIpc::ErrorCode::CallFailed,
             QStringLiteral("The network \"%1\" did not connect.").arg(m_task->ssid));
}

void NetworkIpcTarget::finishTask()
{
    m_taskDeadline.stop();
    if (auto task = std::exchange(m_task, std::nullopt)) {
        rememberLateAnswer(task->request);
        chooseDeviceLater();
        task->reply.finish(state(true));
    }
}

void NetworkIpcTarget::failTask(const char* code, const QString& message)
{
    m_taskDeadline.stop();
    if (auto task = std::exchange(m_task, std::nullopt)) {
        rememberLateAnswer(task->request);
        chooseDeviceLater();
        task->reply.fail(QString::fromLatin1(code), message);
    }
}

} // namespace PhosphorShellApp
