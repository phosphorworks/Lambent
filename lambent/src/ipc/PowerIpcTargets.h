// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/ShellIpcTarget.h"

#include <QJsonObject>

namespace PhosphorShellApp {

enum class NightLightError;
struct NightLightChange;

/// A target with one state. It sends `changed` with the new state when the
/// state differs from the one that it sent before.
class StatusIpcTarget : public ShellIpcTarget
{
    Q_OBJECT
public:
    [[nodiscard]] Q_INVOKABLE virtual QJsonObject status() const = 0;

Q_SIGNALS:
    void changed(const QJsonObject& state);

protected:
    StatusIpcTarget(const ShellIpcContext& context, const QString& name, QList<PhosphorIpc::IpcFunctionInfo> functions,
                    const QString& eventDescription);
    /// The changes that come together are one event.
    void scheduleEvent();
    /// Before the first change, at the end of the constructor.
    void rememberStatus();

private:
    QJsonObject m_sent;
    bool m_eventScheduled = false;
};

/// The target `nightlight`: the warm colors of the evening.
class NightLightIpcTarget final : public StatusIpcTarget
{
    Q_OBJECT
public:
    explicit NightLightIpcTarget(const ShellIpcContext& context);

    [[nodiscard]] QJsonObject status() const override;
    Q_INVOKABLE QJsonObject setEnabled(bool enabled);
    Q_INVOKABLE QJsonObject toggle();
    Q_INVOKABLE QJsonObject setPaused(bool paused);
    Q_INVOKABLE QJsonObject setTemperature(int kelvin);
    Q_INVOKABLE QJsonObject setSchedule(const QString& name);
    Q_INVOKABLE QJsonObject setTimes(const QString& morning, const QString& evening);
    Q_INVOKABLE QJsonObject setLocation(double latitude, double longitude);

private:
    /// The new state, or an empty object after an error, which is sent.
    QJsonObject change(const NightLightChange& wanted);
    /// True when no output can change its colors. The error is sent.
    bool isMissing();
};

/// The target `powerprofile`: the profile of power-profiles-daemon.
class PowerProfileIpcTarget final : public StatusIpcTarget
{
    Q_OBJECT
public:
    explicit PowerProfileIpcTarget(const ShellIpcContext& context);

    [[nodiscard]] QJsonObject status() const override;
    // Both answer when the service has the profile.
    Q_INVOKABLE void set(const QString& profile);
    Q_INVOKABLE void cycle();
};

/// The target `battery`: the battery that UPower shows for the machine.
class BatteryIpcTarget final : public StatusIpcTarget
{
    Q_OBJECT
public:
    explicit BatteryIpcTarget(const ShellIpcContext& context);

    [[nodiscard]] QJsonObject status() const override;
};

} // namespace PhosphorShellApp
