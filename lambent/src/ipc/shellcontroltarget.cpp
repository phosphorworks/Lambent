// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/ShellControlTarget.h"

#include "PhosphorLiveController.h"
#include "PortalDesktopHost.h"

#include <PhosphorLayer/IScreenProvider.h>

#include <QCoreApplication>
#include <QJsonArray>
#include <QScreen>

namespace PhosphorShellApp {

using PhosphorIpc::IpcLockClass;

ShellControlTarget::ShellControlTarget(const ShellIpcContext& context)
    : StatusIpcTarget(
          context, QStringLiteral("shell"),
          {{.name = QStringLiteral("status"),
            .lockClass = IpcLockClass::Allowed,
            .description = QStringLiteral("The version of the shell, and what it is connected to."),
            .result = {.fields = {{.name = QStringLiteral("version"),
                                   .description = QStringLiteral("The version of Lambent."),
                                   .type = QStringLiteral("string")},
                                  {.name = QStringLiteral("compositor"),
                                   .description = QStringLiteral("The compositor."),
                                   .type = QStringLiteral("object")},
                                  {.name = QStringLiteral("compositor.name"),
                                   .description =
                                       QStringLiteral("phosphor, or the name of the desktop in XDG_CURRENT_DESKTOP."),
                                   .type = QStringLiteral("string")},
                                  {.name = QStringLiteral("compositor.connected"),
                                   .description = QStringLiteral("The shell uses the socket of Phosphor."),
                                   .type = QStringLiteral("boolean")},
                                  {.name = QStringLiteral("outputs"),
                                   .description = QStringLiteral("The names of the monitors."),
                                   .type = QStringLiteral("array")},
                                  {.name = QStringLiteral("portals"),
                                   .description = QStringLiteral("The portals of the shell are on the session bus."),
                                   .type = QStringLiteral("boolean")}}}},
           {.name = QStringLiteral("reload"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Loads the scene of the shell again. Each open panel and dialog closes.")}},
          QStringLiteral("The shell has another compositor connection or another list of monitors, or its portals came "
                         "or went."))
{
    connect(context.compositor, &PhosphorLiveController::availableChanged, this, &ShellControlTarget::scheduleEvent);
    connect(context.compositor, &PhosphorLiveController::connectedChanged, this, &ShellControlTarget::scheduleEvent);
    connect(context.portals, &PortalDesktopHost::registeredChanged, this, &ShellControlTarget::scheduleEvent);
    if (const auto* screens = context.screens->notifier()) {
        connect(screens, &PhosphorLayer::ScreenProviderNotifier::screensChanged, this,
                &ShellControlTarget::scheduleEvent);
    }
    rememberStatus();
}

QJsonObject ShellControlTarget::status() const
{
    const PhosphorLiveController* compositor = context().compositor;
    QStringList outputs;
    const QList<QScreen*> screens = context().screens->screens();
    for (const QScreen* screen : screens) {
        outputs.append(screen->name());
    }
    return {{QStringLiteral("version"), QCoreApplication::applicationVersion()},
            {QStringLiteral("compositor"),
             QJsonObject{
                 {QStringLiteral("name"),
                  compositor->available() ? QStringLiteral("phosphor") : qEnvironmentVariable("XDG_CURRENT_DESKTOP")},
                 {QStringLiteral("connected"), compositor->connected()}}},
            {QStringLiteral("outputs"), QJsonArray::fromStringList(outputs)},
            {QStringLiteral("portals"), context().portals->isRegistered()}};
}

void ShellControlTarget::reload()
{
    context().scene->requestReload();
}

} // namespace PhosphorShellApp
