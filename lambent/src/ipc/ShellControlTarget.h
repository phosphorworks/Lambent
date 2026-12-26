// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/ShellIpcTarget.h"

#include <QJsonObject>

namespace PhosphorShellApp {

/// `shell`: the state of the shell itself.
class ShellControlTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit ShellControlTarget(const ShellIpcContext& context);
    [[nodiscard]] Q_INVOKABLE QJsonObject status() const;
    /// Answers before the scene goes away.
    Q_INVOKABLE void reload();
};

} // namespace PhosphorShellApp
