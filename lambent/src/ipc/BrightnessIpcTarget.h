// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "PendingValue.h"
#include "ipc/ShellIpcTarget.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>

namespace PhosphorServiceBrightness {
class BrightnessDevice;
}

namespace PhosphorShellApp {

/// The target `brightness`: the light of the built-in displays and
/// the keyboard.
class BrightnessIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit BrightnessIpcTarget(const ShellIpcContext& context);

    [[nodiscard]] Q_INVOKABLE QJsonArray list() const;
    Q_INVOKABLE QJsonObject set(int percent, const QString& device = QString(), bool showOsd = true);
    Q_INVOKABLE QJsonObject change(int delta, const QString& device = QString(), bool showOsd = true);

Q_SIGNALS:
    void changed(const QJsonObject& state);

private:
    using Device = PhosphorServiceBrightness::BrightnessDevice;
    [[nodiscard]] QList<Device*> devices() const;
    /// Null: the error is sent.
    Device* find(const QString& id);
    /// Reads the light from the device. The kernel does not tell every change, for
    /// example not one by a key that the firmware handles.
    void read(Device* device) const;
    /// The value of the device, or the one that was asked for last.
    [[nodiscard]] int valueOf(const Device* device) const;
    QJsonObject write(Device* device, int value, bool showOsd);
    void watch(Device* device);
    void sendChange(const Device* device);

    QHash<QString, PendingValue<int>> m_requests;
    /// The percentage in the last event of each device.
    QHash<QString, int> m_sent;
    quint64 m_ticket = 0;
    bool m_failed = false;
};

} // namespace PhosphorShellApp
