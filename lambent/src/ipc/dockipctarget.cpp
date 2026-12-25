// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/DockIpcTarget.h"

#include "LauncherController.h"

#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorShellLauncher/AppStripModel.h>

#include <QJsonArray>

namespace PhosphorShellApp {

using PhosphorIpc::IpcArgumentInfo;
using PhosphorIpc::IpcEffect;
using PhosphorIpc::IpcErrorInfo;
using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;

namespace {

IpcErrorInfo writeError()
{
    return {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::WriteFailed),
            .description = QStringLiteral("The settings were not saved.")};
}

IpcErrorInfo unknownAppError()
{
    return {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NoApp),
            .description = QStringLiteral("The shell does not know the app.")};
}

IpcFunctionInfo setter(const QString& name, const QString& description, const IpcArgumentInfo& argument)
{
    return {.name = name,
            .lockClass = IpcLockClass::Refused,
            .description = description,
            .arguments = {argument},
            .errors = {writeError()},
            .effect = IpcEffect::Saved};
}

IpcFunctionInfo pinSetter(const QString& name, const QString& description)
{
    return {.name = name,
            .lockClass = IpcLockClass::Refused,
            .description = description,
            .arguments = {{.name = QStringLiteral("appId"),
                           .description = QStringLiteral("The ID of the desktop file of the app.")}},
            .errors = {unknownAppError(), writeError()},
            .effect = IpcEffect::Saved};
}

} // namespace

DockIpcTarget::DockIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(
          context, QStringLiteral("dock"),
          {setter(QStringLiteral("enable"), QStringLiteral("Turns the dock on or off."),
                  {.name = QStringLiteral("enabled"), .description = QStringLiteral("The dock is on.")}),
           setter(QStringLiteral("edge"), QStringLiteral("Moves the dock to an edge of the screen."),
                  {.name = QStringLiteral("name"),
                   .description = QStringLiteral("The edge."),
                   .allowedValues = {QStringLiteral("bottom"), QStringLiteral("top"), QStringLiteral("left"),
                                     QStringLiteral("right")}}),
           setter(QStringLiteral("autoHide"), QStringLiteral("Sets when the dock hides."),
                  {.name = QStringLiteral("mode"),
                   .description = QStringLiteral("When the dock hides. With dodge, it hides behind a window."),
                   .allowedValues = {QStringLiteral("never"), QStringLiteral("dodge"), QStringLiteral("always")}}),
           setter(QStringLiteral("iconSize"), QStringLiteral("Sets the size of the icons of the dock."),
                  {.name = QStringLiteral("size"),
                   .description = QStringLiteral("The size of an icon."),
                   .minimum = 32,
                   .maximum = 64,
                   .unit = QStringLiteral("px")}),
           setter(QStringLiteral("magnify"), QStringLiteral("Sets how much an icon grows below the pointer."),
                  {.name = QStringLiteral("percent"),
                   .description = QStringLiteral("The size of the icon below the pointer. 100 is no change."),
                   .minimum = 100,
                   .maximum = 200,
                   .unit = QStringLiteral("%")}),
           setter(QStringLiteral("scope"), QStringLiteral("Sets which windows the app strip and the dock show."),
                  {.name = QStringLiteral("mode"),
                   .description = QStringLiteral("All windows, or those of the workspace."),
                   .allowedValues = {QStringLiteral("all"), QStringLiteral("workspace")}}),
           setter(QStringLiteral("grouping"), QStringLiteral("Sets if the windows of an app share an icon."),
                  {.name = QStringLiteral("mode"),
                   .description = QStringLiteral("One icon for each app, or for each window."),
                   .allowedValues = {QStringLiteral("app"), QStringLiteral("window")}}),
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
                        .description = QStringLiteral("The shell shows no surfaces now.")}}}})
{
}

void DockIpcTarget::enable(bool enabled)
{
    saveSetting(QLatin1StringView("enable"), QLatin1StringView("enabled"), QStringLiteral("dockEnabled"), enabled);
}

void DockIpcTarget::edge(const QString& name)
{
    saveSetting(QLatin1StringView("edge"), QLatin1StringView("name"), QStringLiteral("dockEdge"), name);
}

void DockIpcTarget::autoHide(const QString& mode)
{
    saveSetting(QLatin1StringView("autoHide"), QLatin1StringView("mode"), QStringLiteral("dockAutoHide"), mode);
}

void DockIpcTarget::iconSize(int size)
{
    saveSetting(QLatin1StringView("iconSize"), QLatin1StringView("size"), QStringLiteral("dockIconSize"), size);
}

void DockIpcTarget::magnify(int percent)
{
    saveSetting(QLatin1StringView("magnify"), QLatin1StringView("percent"), QStringLiteral("dockMagnify"), percent);
}

void DockIpcTarget::scope(const QString& mode)
{
    saveSetting(QLatin1StringView("scope"), QLatin1StringView("mode"), QStringLiteral("appsScope"), mode);
}

void DockIpcTarget::grouping(const QString& mode)
{
    saveSetting(QLatin1StringView("grouping"), QLatin1StringView("mode"), QStringLiteral("appsGrouping"), mode);
}

void DockIpcTarget::pin(const QString& appId)
{
    auto* strip = context().launcher->appStrip();
    if (!context().launcher->knowsApp(appId)) {
        failUnknownApp(appId);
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
