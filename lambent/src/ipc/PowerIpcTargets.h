// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/StatusIpcTarget.h"

#include <QJsonObject>

namespace PhosphorShellApp {

enum class NightLightError;
struct NightLightChange;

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
