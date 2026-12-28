// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/StatusIpcTarget.h"

#include <PhosphorIpc/IpcPendingReply.h>
#include <PhosphorServiceNetwork/AccessPointModel.h>
#include <PhosphorServiceNetwork/NetworkConnectionModel.h>

#include <QDeadlineTimer>
#include <QHash>
#include <QJsonArray>
#include <QPointer>
#include <QTimer>

#include <optional>

namespace PhosphorServiceNetwork {
class AccessPoint;
class NetworkConnection;
class NetworkDevice;
class NetworkHost;
}

namespace PhosphorShellApp {

/// The target `network`: the connections of NetworkManager. No function takes a
/// password, because the arguments of a program are not private, and none
/// deletes a connection.
class NetworkIpcTarget final : public StatusIpcTarget
{
    Q_OBJECT
public:
    explicit NetworkIpcTarget(const ShellIpcContext& context);

    [[nodiscard]] QJsonObject status() const override;
    [[nodiscard]] Q_INVOKABLE QJsonArray accessPoints() const;
    Q_INVOKABLE void connections();
    Q_INVOKABLE void scan();
    // These names hide those of QObject. Write QObject::connect in this class.
    Q_INVOKABLE void connect(const QString& ssid);
    Q_INVOKABLE void disconnect();

Q_SIGNALS:
    void accessPointsChanged(const QJsonArray& state);
    void connectionsChanged(const QJsonObject& state);

private:
    /// A change of the Wi-Fi connection that waits for the state of the device.
    struct Task
    {
        PhosphorIpc::IpcPendingReply reply;
        /// Empty: the end of the connection.
        QString ssid;
        /// The device joins a network. It can still be the one from before.
        bool hasStarted = false;
        /// The request that NetworkManager did not answer yet, with the name
        /// that NetworkHost::operationFinished() gives it.
        QString request;
        /// A disconnect ended the old network, but another one can follow.
        bool isTakenOver = false;
        /// The last moment for the answer, also when more networks follow.
        QDeadlineTimer end = {};
    };
    struct Scan
    {
        PhosphorIpc::IpcPendingReply reply;
        qint64 previous = 0;
        /// The search is over, but the new networks can still come.
        bool isOver = false;
    };

    [[nodiscard]] QJsonObject eventState() const override;
    [[nodiscard]] QJsonObject state(bool withNames) const;
    /// eventState() with the name of the Wi-Fi network in place of its strength.
    /// Only another one brings an event. The name stays in this process.
    [[nodiscard]] QJsonObject comparedState() const;
    /// The active access point is not known yet, or has no name yet.
    [[nodiscard]] bool isActivePointLoading() const;
    /// Several signals tell one change.
    void compareLater();
    [[nodiscard]] QJsonArray networks(bool withNames) const;
    /// The networks with no strength, in an order that does not come from it.
    [[nodiscard]] QJsonValue comparedNetworks() const;
    /// Those whose settings are known.
    [[nodiscard]] QList<const PhosphorServiceNetwork::NetworkConnection*> savedConnections() const;
    /// The saved connections, and the devices that join one or have one. The shell gets no signal for the active
    /// connections.
    [[nodiscard]] QJsonValue comparedConnections() const;
    [[nodiscard]] PhosphorServiceNetwork::AccessPoint* activeAccessPoint() const;
    [[nodiscard]] PhosphorServiceNetwork::NetworkConnection*
    savedProfile(const PhosphorServiceNetwork::AccessPoint& point) const;
    /// True when no device can use Wi-Fi now. The error is sent.
    bool wifiMissing();
    void watch(PhosphorServiceNetwork::NetworkDevice* device);
    void chooseDevice();
    void start(const QString& ssid, int deadlineMs);
    /// Answers the task when the device has the state, or cannot get it.
    void settle();
    void finishTask();
    void failTask(const char* code, const QString& message);
    void finishScan();
    /// A device that connected during a call counts after it.
    void chooseDeviceLater();
    /// Gives the next network a moment to start, so that a disconnect ends it too.
    void waitForTakeover();
    void rememberLateAnswer(const QString& request);
    void failScan(const char* code, const QString& message);

    PhosphorServiceNetwork::NetworkHost* m_host;
    QPointer<PhosphorServiceNetwork::NetworkDevice> m_wifi;
    PhosphorServiceNetwork::AccessPointModel m_points;
    PhosphorServiceNetwork::NetworkConnectionModel m_profiles;
    QueryEvent* m_accessPointsEvent = nullptr;
    QueryEvent* m_connectionsEvent = nullptr;
    /// How often a device got a connection.
    int m_activations = 0;
    std::optional<Task> m_task;
    std::optional<Scan> m_scan;
    QJsonObject m_compared;
    QTimer m_comparison;
    bool m_isWaitingForPoint = false;
    QDeadlineTimer m_pointDeadline;
    QTimer m_taskDeadline;
    QTimer m_scanDeadline;
    QTimer m_scanSettle;
    /// The connects that ended here before NetworkManager answered them.
    QHash<QString, int> m_lateAnswers;
};

} // namespace PhosphorShellApp
