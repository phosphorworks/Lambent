// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/PanelIpcTargets.h"

#include "NotificationController.h"

#include <PhosphorIpc/IpcProtocol.h>

namespace PhosphorShellApp {

using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;

namespace {

QList<PhosphorIpc::IpcErrorInfo> surfaceErrors()
{
    return {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::DialogOpen),
             .description = QStringLiteral("A dialog is open.")},
            {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
             .description = QStringLiteral("The shell shows no surfaces now.")}};
}

IpcFunctionInfo opens(const QString& name, const QString& description)
{
    return {.name = name, .lockClass = IpcLockClass::Refused, .description = description, .errors = surfaceErrors()};
}

IpcFunctionInfo closes(const QString& name, const QString& description)
{
    return {.name = name, .lockClass = IpcLockClass::Allowed, .description = description};
}

} // namespace

LauncherIpcTarget::LauncherIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(
          context, QStringLiteral("launcher"),
          {opens(QStringLiteral("show"), QStringLiteral("Opens the launcher.")),
           opens(QStringLiteral("showEmoji"), QStringLiteral("Opens the launcher with the emoji.")),
           {.name = QStringLiteral("open"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Opens the launcher with a search."),
            .arguments = {{.name = QStringLiteral("query"),
                           .description = QStringLiteral("The text of the search, or an empty text.")},
                          {.name = QStringLiteral("filter"),
                           .description = QStringLiteral(
                               "The kind of result that the launcher shows, such as emoji, or an empty text for all.")},
                          {.name = QStringLiteral("category"),
                           .description = QStringLiteral("The group of emoji to start with, or an empty text for the "
                                                         "recent ones.")}},
            .errors = surfaceErrors()},
           opens(QStringLiteral("toggle"), QStringLiteral("Opens the launcher, or closes it when it is open.")),
           opens(QStringLiteral("toggleEmoji"),
                 QStringLiteral("Opens the launcher with the emoji, or closes the launcher when it is open.")),
           closes(QStringLiteral("hide"), QStringLiteral("Closes the launcher."))})
{
}

void LauncherIpcTarget::show()
{
    expectDone(context().scene->ask("showPanel", QStringLiteral("launcher")));
}

void LauncherIpcTarget::showEmoji()
{
    open(QString(), QStringLiteral("emoji"), QString());
}

void LauncherIpcTarget::open(const QString& query, const QString& filter, const QString& category)
{
    expectDone(context().scene->ask("openLauncher", query, filter, category));
}

void LauncherIpcTarget::toggle()
{
    expectDone(context().scene->ask("togglePanel", QStringLiteral("launcher")));
}

void LauncherIpcTarget::toggleEmoji()
{
    expectDone(context().scene->ask("toggleEmoji"));
}

void LauncherIpcTarget::hide()
{
    context().scene->ask("hidePanel", QStringLiteral("launcher"));
}

PowerIpcTarget::PowerIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(
          context, QStringLiteral("power"),
          {opens(QStringLiteral("show"), QStringLiteral("Opens the power menu.")),
           opens(QStringLiteral("toggle"), QStringLiteral("Opens the power menu, or closes it when it is open.")),
           closes(QStringLiteral("hide"), QStringLiteral("Closes the power menu."))})
{
}

void PowerIpcTarget::show()
{
    expectDone(context().scene->ask("showPanel", QStringLiteral("power")));
}

void PowerIpcTarget::toggle()
{
    expectDone(context().scene->ask("togglePanel", QStringLiteral("power")));
}

void PowerIpcTarget::hide()
{
    context().scene->ask("hidePanel", QStringLiteral("power"));
}

ControlCenterIpcTarget::ControlCenterIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(
          context, QStringLiteral("control-center"),
          {opens(QStringLiteral("show"), QStringLiteral("Opens quick settings.")),
           opens(QStringLiteral("toggle"), QStringLiteral("Opens quick settings, or closes them when they are open.")),
           closes(QStringLiteral("hide"), QStringLiteral("Closes quick settings."))})
{
}

void ControlCenterIpcTarget::show()
{
    expectDone(context().scene->ask("showPanel", QStringLiteral("controlcenter")));
}

void ControlCenterIpcTarget::toggle()
{
    expectDone(context().scene->ask("togglePanel", QStringLiteral("controlcenter")));
}

void ControlCenterIpcTarget::hide()
{
    context().scene->ask("hidePanel", QStringLiteral("controlcenter"));
}

WhatsNewIpcTarget::WhatsNewIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(context, QStringLiteral("whats-new"),
                     {opens(QStringLiteral("show"), QStringLiteral("Opens the release notes.")),
                      opens(QStringLiteral("open"), QStringLiteral("Opens the release notes, as show does.")),
                      opens(QStringLiteral("toggle"),
                            QStringLiteral("Opens the release notes, or closes them when they are open.")),
                      closes(QStringLiteral("hide"), QStringLiteral("Closes the release notes.")),
                      closes(QStringLiteral("close"), QStringLiteral("Closes the release notes, as hide does."))})
{
}

void WhatsNewIpcTarget::show()
{
    expectDone(context().scene->ask("showPanel", QStringLiteral("whats-new")));
}

void WhatsNewIpcTarget::open()
{
    show();
}

void WhatsNewIpcTarget::toggle()
{
    expectDone(context().scene->ask("togglePanel", QStringLiteral("whats-new")));
}

void WhatsNewIpcTarget::hide()
{
    context().scene->ask("hidePanel", QStringLiteral("whats-new"));
}

void WhatsNewIpcTarget::close()
{
    hide();
}

StatusIconsIpcTarget::StatusIconsIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(
          context, QStringLiteral("status-icons"),
          {{.name = QStringLiteral("show"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral(
                "Opens the panel of the status icons, or closes it when it shows the same page already."),
            .arguments = {{.name = QStringLiteral("page"),
                           .description = QStringLiteral(
                               "The ID of a status icon, settings, or overflow. An empty text opens settings.")}},
            .errors = surfaceErrors()},
           closes(QStringLiteral("hide"), QStringLiteral("Closes the panel of the status icons."))})
{
}

void StatusIconsIpcTarget::show(const QString& page)
{
    const auto done = context().scene->ask("showStatusPage", page.isEmpty() ? QStringLiteral("settings") : page);
    if (done == false && !dialogBlocks()) {
        refuseArgument(QStringLiteral("page"), QStringLiteral("No status icon has the ID \"%1\".").arg(page));
        return;
    }
    if (!done) {
        expectDone(done);
    }
}

void StatusIconsIpcTarget::hide()
{
    context().scene->ask("hideStatusPage");
}

NotifyIpcTarget::NotifyIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(context, QStringLiteral("notify"),
                     {{.name = QStringLiteral("send"),
                       .lockClass = IpcLockClass::Allowed,
                       .description = QStringLiteral("Sends a notification."),
                       .arguments = {{.name = QStringLiteral("summary"), .description = QStringLiteral("The title.")},
                                     {.name = QStringLiteral("body"),
                                      .description = QStringLiteral("The text below the title, or an empty text.")}},
                       .result = {.description = QStringLiteral("The ID of the notification.")}},
                      opens(QStringLiteral("toggle"),
                            QStringLiteral("Opens the notification center, or closes it when it is open.")),
                      closes(QStringLiteral("hide"), QStringLiteral("Closes the notification center and each popup."))})
{
}

uint NotifyIpcTarget::send(const QString& summary, const QString& body)
{
    return context().notifications->send(summary, body);
}

void NotifyIpcTarget::toggle()
{
    expectDone(context().scene->ask("togglePanel", QStringLiteral("notification")));
}

void NotifyIpcTarget::hide()
{
    context().scene->ask("hideNotifications");
}

} // namespace PhosphorShellApp
