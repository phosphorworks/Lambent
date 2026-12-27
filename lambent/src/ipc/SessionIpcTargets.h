// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "SessionPower.h"
#include "ipc/ShellIpcTarget.h"

#include <PhosphorIpc/IpcPendingReply.h>

#include <QJsonObject>
#include <QTimer>

#include <chrono>
#include <vector>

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
};

/// `session`: the sleep of the computer and the end of the session.
class SessionIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    /// How long the apps can take for their answer to a logout.
    static constexpr int kLogoutMs = 10000;

    explicit SessionIpcTarget(const ShellIpcContext& context);

    /// For tests: how long the apps can take. Call it while no logout waits.
    void setLogoutTimeout(std::chrono::milliseconds timeout)
    {
        m_end.setInterval(timeout);
    }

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
    void run(SessionPower::Action action);
    void answerLogout(bool goesOn, const QString& app);

    /// The calls of logout() that wait for the apps.
    std::vector<PhosphorIpc::IpcPendingReply> m_logouts;
    QTimer m_end;
};

} // namespace PhosphorShellApp
