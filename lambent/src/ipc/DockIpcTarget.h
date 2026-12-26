// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/StatusIpcTarget.h"

namespace PhosphorShellApp {

/// `dock`: the apps of the dock and of the app strip. `appearance.set` has their
/// settings.
class DockIpcTarget final : public StatusIpcTarget
{
    Q_OBJECT
public:
    explicit DockIpcTarget(const ShellIpcContext& context);
    [[nodiscard]] QJsonObject status() const override;
    Q_INVOKABLE void pin(const QString& appId);
    Q_INVOKABLE void unpin(const QString& appId);
    Q_INVOKABLE void openApp(const QString& appId);

private:
    void failUnknownApp(const QString& appId);
};

} // namespace PhosphorShellApp
