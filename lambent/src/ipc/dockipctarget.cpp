// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/DockIpcTarget.h"

#include "LauncherController.h"

#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorShellLauncher/AppStripModel.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QJsonArray>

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
    : StatusIpcTarget(context, QStringLiteral("dock"),
                      {{.name = QStringLiteral("status"),
                        .lockClass = IpcLockClass::Refused,
                        .description = QStringLiteral("The dock and the apps that are pinned."),
                        .result = {.fields = {{.name = QStringLiteral("enabled"),
                                               .description = QStringLiteral("The shell shows the dock."),
                                               .type = QStringLiteral("boolean")},
                                              {.name = QStringLiteral("edge"),
                                               .description = QStringLiteral("bottom, top, left or right."),
                                               .type = QStringLiteral("string")},
                                              {.name = QStringLiteral("pinned"),
                                               .description = QStringLiteral("The IDs of the apps, in their order. The "
                                                                             "app strip of the bar has them too."),
                                               .type = QStringLiteral("array")}}}},
                       pinSetter(QStringLiteral("pin"), QStringLiteral("Pins an app.")),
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
                                    .description = QStringLiteral("The shell shows no surfaces now.")}}}},
                      QStringLiteral("The dock goes on or off or to another edge, or the pinned apps change."))
{
    rememberStatus();
    connect(context.appearance, &PhosphorTheme::AppearanceStore::changed, this, [this] {
        scheduleEvent();
    });
}

QJsonObject DockIpcTarget::status() const
{
    const QVariantMap settings = context().appearance->values();
    return {{QStringLiteral("enabled"), settings.value(QStringLiteral("dockEnabled")).toBool()},
            {QStringLiteral("edge"), settings.value(QStringLiteral("dockEdge")).toString()},
            {QStringLiteral("pinned"),
             QJsonArray::fromStringList(settings.value(QStringLiteral("pinnedApps")).toStringList())}};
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
