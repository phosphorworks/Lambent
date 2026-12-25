// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/DockIpcTarget.h"

#include "LauncherController.h"

#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorShellLauncher/AppStripModel.h>

namespace PhosphorShellApp {

using PhosphorIpc::IpcEffect;
using PhosphorIpc::IpcErrorInfo;
using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;

namespace {

IpcErrorInfo unknownAppError()
{
    return {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NoApp),
            .description = QStringLiteral("The shell does not know the app.")};
}

IpcFunctionInfo pinSetter(const QString& name, const QString& description)
{
    return {.name = name,
            .lockClass = IpcLockClass::Refused,
            .description = description,
            .arguments = {{.name = QStringLiteral("appId"),
                           .description = QStringLiteral("The ID of the desktop file of the app.")}},
            .errors = {unknownAppError(),
                       {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Busy),
                        .description = QStringLiteral("Appearance is open.")},
                       {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::WriteFailed),
                        .description = QStringLiteral("The settings were not saved.")}},
            .effect = IpcEffect::Saved};
}

} // namespace

DockIpcTarget::DockIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(context, QStringLiteral("dock"),
                     {pinSetter(QStringLiteral("pin"), QStringLiteral("Pins an app.")),
                      pinSetter(QStringLiteral("unpin"), QStringLiteral("Removes the pin of an app.")),
                      {.name = QStringLiteral("openApp"),
                       .lockClass = IpcLockClass::Refused,
                       .description = QStringLiteral("Opens the panel with the windows of an app."),
                       .arguments = {{.name = QStringLiteral("appId"),
                                      .description = QStringLiteral("The ID of the desktop file of the app.")}},
                       .errors = {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NoApp),
                                   .description = QStringLiteral("The app is not pinned and has no window.")},
                                  {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::DialogOpen),
                                   .description = QStringLiteral("A dialog is open.")},
                                  {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
                                   .description = QStringLiteral("The shell shows no surfaces now.")}}}})
{
}

void DockIpcTarget::pin(const QString& appId)
{
    auto* strip = context().launcher->appStrip();
    if (!context().launcher->knowsApp(appId)) {
        failUnknownApp(appId);
        return;
    }
    if (appearanceBlocks()) {
        return;
    }
    strip->pinApp(appId);
    // LauncherController saves the list at once, and takes the saved one back
    // when the store refuses.
    expectSaved(strip->isPinned(appId));
}

void DockIpcTarget::unpin(const QString& appId)
{
    auto* strip = context().launcher->appStrip();
    // The pin of an app that is gone can still be removed.
    if (!strip->isPinned(appId) && !context().launcher->knowsApp(appId)) {
        failUnknownApp(appId);
        return;
    }
    if (appearanceBlocks()) {
        return;
    }
    strip->unpinApp(appId);
    expectSaved(!strip->isPinned(appId));
}

void DockIpcTarget::openApp(const QString& appId)
{
    const QString id = context().launcher->appStrip()->appById(appId).value(QStringLiteral("id")).toString();
    if (appId.isEmpty() || id.isEmpty()) {
        failUnknownApp(appId);
        return;
    }
    expectDone(context().scene->ask("openAppWindows", id));
}

void DockIpcTarget::failUnknownApp(const QString& appId)
{
    fail(PhosphorIpc::ErrorCode::NoApp, QStringLiteral("The shell does not know the app \"%1\".").arg(appId));
}

} // namespace PhosphorShellApp
