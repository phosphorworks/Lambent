// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/StatusIpcTarget.h"

#include <PhosphorIpc/IpcPendingReply.h>

#include <QJsonArray>
#include <QStringList>
#include <QTimer>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>

namespace PhosphorServiceBluetooth {
class BluetoothAdapter;
class BluetoothDevice;
class BluetoothHost;
}

namespace PhosphorShellApp {

/// The target `bluetooth`: the devices of BlueZ. A new device needs the panel,
/// because a pairing asks the user for a code.
class BluetoothIpcTarget final : public StatusIpcTarget
{
    Q_OBJECT
public:
    explicit BluetoothIpcTarget(const ShellIpcContext& context);
    ~BluetoothIpcTarget() override;

    [[nodiscard]] QJsonObject status() const override;
    [[nodiscard]] Q_INVOKABLE QJsonArray devices() const;
    Q_INVOKABLE void scan(int seconds = 10);
    // These names hide those of QObject. Write QObject::connect in this class.
    Q_INVOKABLE void connect(const QString& address);
    Q_INVOKABLE void disconnect(const QString& address);
    Q_INVOKABLE void setTrusted(const QString& address, bool trusted);
    Q_INVOKABLE void forget(const QString& address, bool confirm = false);

Q_SIGNALS:
    void devicesChanged(const QJsonArray& state);

private:
    enum class Change : std::uint8_t {
        Connect,
        Disconnect,
        Trust,
        Distrust,
        Forget,
    };
    /// A change of one device that waits for BlueZ.
    struct Task
    {
        PhosphorIpc::IpcPendingReply reply;
        Change change = Change::Connect;
        /// The method call has its answer. The state can come after it.
        bool isAnswered = false;
        /// For Forget: BlueZ does not have the device anymore.
        bool isGone = false;
        QString address;
        std::unique_ptr<QTimer> deadline;
    };
    struct Scan
    {
        PhosphorIpc::IpcPendingReply reply;
        /// The connection to the bus that owns the search.
        QString bus;
        /// The adapters that search, or did not answer yet.
        QStringList adapters;
    };

    [[nodiscard]] QJsonArray list(bool withNames) const;
    [[nodiscard]] PhosphorServiceBluetooth::BluetoothAdapter*
    adapterOf(const PhosphorServiceBluetooth::BluetoothDevice& device) const;
    /// The device with this address, or null after an error, which is sent.
    PhosphorServiceBluetooth::BluetoothDevice* find(const QString& address);
    void watchAdapter(PhosphorServiceBluetooth::BluetoothAdapter* adapter);
    void watchDevice(PhosphorServiceBluetooth::BluetoothDevice* device);
    /// False when another change of the device runs. The error is sent.
    bool start(const PhosphorServiceBluetooth::BluetoothDevice& device, Change change);
    void settle(const PhosphorServiceBluetooth::BluetoothDevice& device);
    /// Ends a removal when BlueZ confirmed it and the device is gone. Devices
    /// also go away when BlueZ stops, and then the pairing stays.
    void settleRemoval(const QString& path);
    void finishTask(const QString& path, const QJsonObject& result);
    void failTask(const QString& path, const char* code, const QString& message);
    /// Ends the search. The caller gets the error, or the devices without one.
    void endScan(const QString& error);

    PhosphorServiceBluetooth::BluetoothHost* m_host;
    QueryEvent* m_devicesEvent = nullptr;
    /// The key is the D-Bus path of the device.
    std::map<QString, Task> m_tasks;
    std::optional<Scan> m_scan;
    QTimer m_scanEnd;
    quint64 m_scans = 0;
};

} // namespace PhosphorShellApp
