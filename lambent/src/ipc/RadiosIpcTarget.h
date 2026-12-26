// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "AirplaneController.h"
#include "ipc/StatusIpcTarget.h"

namespace PhosphorShellApp {

/// The target `radios`: airplane mode, Wi-Fi, Bluetooth and mobile data.
class RadiosIpcTarget final : public StatusIpcTarget
{
    Q_OBJECT
public:
    explicit RadiosIpcTarget(const ShellIpcContext& context);

    [[nodiscard]] QJsonObject status() const override;
    // Each one answers when the radios have the new state.
    Q_INVOKABLE void setAirplaneMode(bool enabled);
    Q_INVOKABLE void setWifi(bool enabled);
    Q_INVOKABLE void setBluetooth(bool enabled);
    Q_INVOKABLE void setWwan(bool enabled);
    Q_INVOKABLE void restore();

private:
    /// Sends the answer of the call. @p radio is the name for an error.
    RadioDone answer(const QString& radio);
};

} // namespace PhosphorShellApp
