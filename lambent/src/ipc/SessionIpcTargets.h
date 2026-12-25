// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/ShellIpcTarget.h"

namespace PhosphorShellApp {

/// `lock`: the lock screen. There is no function to unlock, and there must be
/// none.
class LockIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit LockIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void lock();
};

} // namespace PhosphorShellApp
