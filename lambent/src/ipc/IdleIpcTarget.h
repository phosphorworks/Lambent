// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/StatusIpcTarget.h"

#include <QJsonObject>
#include <QString>

namespace PhosphorShellApp {

/// The target `idle`: the time without input, and what keeps the session awake.
class IdleIpcTarget final : public StatusIpcTarget
{
    Q_OBJECT
public:
    /// The same limit as `session.inhibitIdle` of Phosphor.
    static constexpr int kMaxMinutes = 7 * 24 * 60;

    explicit IdleIpcTarget(const ShellIpcContext& context);

    [[nodiscard]] QJsonObject status() const override;
    // The three answer when the hold works.
    Q_INVOKABLE void inhibit(const QString& reason, int minutes = 0);
    Q_INVOKABLE void setKeepAwake(bool enabled, int minutes = 0);
    Q_INVOKABLE void toggleInhibit();
    Q_INVOKABLE void release(const QString& id);

protected:
    [[nodiscard]] QJsonObject eventState() const override;

private:
    [[nodiscard]] QJsonObject keepAwakeState() const;
};

} // namespace PhosphorShellApp
