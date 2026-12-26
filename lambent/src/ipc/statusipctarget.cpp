// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/StatusIpcTarget.h"

#include <PhosphorIpc/IpcRouter.h>

#include <QTimer>

#include <utility>

namespace PhosphorShellApp {

StatusIpcTarget::StatusIpcTarget(const ShellIpcContext& context, const QString& name,
                                 QList<PhosphorIpc::IpcFunctionInfo> functions, const QString& eventDescription,
                                 const QString& stateDescription)
    : ShellIpcTarget(context, name, std::move(functions),
                     {{.name = QStringLiteral("changed"),
                       .description = eventDescription,
                       .arguments = {{.name = QStringLiteral("state"), .description = stateDescription}},
                       .query = QStringLiteral("status")}})
{
}

QJsonObject StatusIpcTarget::eventState() const
{
    return status();
}

void StatusIpcTarget::rememberStatus()
{
    m_sent = eventState();
}

void StatusIpcTarget::scheduleEvent()
{
    if (m_eventScheduled) {
        return;
    }
    m_eventScheduled = true;
    QTimer::singleShot(0, this, [this] {
        m_eventScheduled = false;
        const QJsonObject state = eventState();
        if (m_sent != state) {
            m_sent = state;
            Q_EMIT changed(state);
            if (router()) {
                router()->broadcastEvent(name(), QStringLiteral("changed"), {state});
            }
        }
    });
}

} // namespace PhosphorShellApp
