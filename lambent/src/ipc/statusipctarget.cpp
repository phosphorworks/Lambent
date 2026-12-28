// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/StatusIpcTarget.h"

#include <PhosphorIpc/IpcRouter.h>

#include <QTimer>

#include <utility>

namespace PhosphorShellApp {

StatusIpcTarget::StatusIpcTarget(const ShellIpcContext& context, const QString& name,
                                 QList<PhosphorIpc::IpcFunctionInfo> functions, const QString& eventDescription,
                                 const QString& stateDescription, const QList<PhosphorIpc::IpcEventInfo>& more)
    : ShellIpcTarget(context, name, std::move(functions),
                     QList<PhosphorIpc::IpcEventInfo>{
                         {.name = QStringLiteral("changed"),
                          .description = eventDescription,
                          .arguments = {{.name = QStringLiteral("state"), .description = stateDescription}},
                          .query = QStringLiteral("status")}}
                         + more)
{
    QObject::connect(context.scene, &ShellScene::lockedChanged, this, [this] {
        if (!this->context().scene->isLocked() && std::exchange(m_leftOut, false)) {
            repeatEvent();
        }
    });
}

void StatusIpcTarget::repeatEvent()
{
    m_repeats = true;
    scheduleEvent();
}

QJsonObject StatusIpcTarget::eventState() const
{
    return status();
}

void StatusIpcTarget::rememberStatus()
{
    m_sent = eventState();
}

void StatusIpcTarget::rememberLeftOut() const
{
    m_leftOut = true;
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
        if (std::exchange(m_repeats, false) || m_sent != state) {
            m_sent = state;
            Q_EMIT changed(state);
            if (router()) {
                router()->broadcastEvent(name(), QStringLiteral("changed"), {state});
            }
        }
    });
}

} // namespace PhosphorShellApp
