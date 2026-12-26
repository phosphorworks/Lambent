// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/ShellIpcTarget.h"

#include <QJsonObject>

namespace PhosphorShellApp {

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
                    const QString& eventDescription,
                    const QString& stateDescription = QStringLiteral("The new state, as status gives it."));
    /// What `changed` tells. It is the whole state, except where a part of it
    /// changes too often or is private.
    [[nodiscard]] virtual QJsonObject eventState() const;
    /// The changes that come together are one event.
    void scheduleEvent();
    /// Before the first change, at the end of the constructor.
    void rememberStatus();

private:
    QJsonObject m_sent;
    bool m_eventScheduled = false;
};

} // namespace PhosphorShellApp
