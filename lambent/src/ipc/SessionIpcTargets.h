// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "SessionEnd.h"
#include "SessionPower.h"
#include "ipc/ShellIpcTarget.h"

#include <QJsonObject>

namespace PhosphorShellApp {

/// `lock`: the lock screen. There is no function to unlock, and there must be
/// none.
class LockIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit LockIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void lock();
    [[nodiscard]] Q_INVOKABLE QJsonObject status() const;

Q_SIGNALS:
    void lockedChanged(const QJsonObject& state);
    void stateChanged(const QJsonObject& state);
};

/// `session`: the sleep of the computer and the end of the session.
class SessionIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    /// How long a command waits for the answer of the apps. The Inhibit portal gives them less.
    static constexpr int kAppsMs = 10000;

    explicit SessionIpcTarget(const ShellIpcContext& context);

    // Each of them answers later.
    Q_INVOKABLE void status();
    Q_INVOKABLE void suspend();
    Q_INVOKABLE void hibernate();
    Q_INVOKABLE void logout(bool confirm = false);
    Q_INVOKABLE void reboot(bool confirm = false);
    Q_INVOKABLE void powerOff(bool confirm = false);

private:
    /// False: the error is sent.
    bool confirmed(bool confirm, const QString& what);
    [[nodiscard]] bool canAskPassword() const;
    /// Sends the reply of the call that runs now.
    [[nodiscard]] SessionPower::Answer powerAnswer();
};

} // namespace PhosphorShellApp
