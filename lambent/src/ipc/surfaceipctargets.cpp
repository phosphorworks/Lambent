// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/SurfaceIpcTargets.h"

#include "BarController.h"
#include "OsdController.h"
#include "PickerController.h"

#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorPopout/PopoutController.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QJsonArray>

namespace PhosphorShellApp {

using PhosphorIpc::IpcErrorInfo;
using PhosphorIpc::IpcLockClass;

namespace {

IpcErrorInfo dialogOpenError()
{
    return {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::DialogOpen),
            .description = QStringLiteral("Another dialog is open.")};
}

IpcErrorInfo unavailableError()
{
    return {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
            .description = QStringLiteral("The shell shows no surfaces now.")};
}

} // namespace

BarIpcTarget::BarIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(
          context, QStringLiteral("bar"),
          {{.name = QStringLiteral("activate"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Activates a widget of the bar, as a click on it does."),
            .arguments = {{.name = QStringLiteral("id"),
                           .description = QStringLiteral("The ID of the widget, such as clock.")}},
            .errors = {dialogOpenError(),
                       unavailableError(),
                       {.code = QString::fromLatin1(ShellErrorCode::NoWidget),
                        .description = QStringLiteral("The bar has no such widget that a click activates.")}}}})
{
}

void BarIpcTarget::activate(const QString& id)
{
    if (sceneMissing()) {
        return;
    }
    if (!context().bar->hasTrigger(id)) {
        fail(ShellErrorCode::NoWidget, QStringLiteral("The bar has no widget \"%1\" to activate.").arg(id));
        return;
    }
    // A click on the bar closes the overview of the shell first, except on the
    // window map.
    if (id != QLatin1StringView("placementmap")) {
        auto* popouts = context().popouts;
        popouts->close(popouts->handleFor(QStringLiteral("dashboard")));
    }
    if (!dialogBlocks()) {
        context().bar->activateWidget(id);
    }
}

CheatsheetIpcTarget::CheatsheetIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(
          context, QStringLiteral("cheatsheet"),
          {{.name = QStringLiteral("show"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Opens the sheet of the shortcuts."),
            .errors = {dialogOpenError(), unavailableError()}},
           {.name = QStringLiteral("toggle"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Opens the sheet of the shortcuts, or closes it when it is open."),
            .errors = {dialogOpenError(), unavailableError()}},
           {.name = QStringLiteral("hide"),
            .lockClass = IpcLockClass::Allowed,
            .description = QStringLiteral("Closes the sheet of the shortcuts.")},
           {.name = QStringLiteral("toggleForScreen"),
            .lockClass = IpcLockClass::Reduced,
            .description =
                QStringLiteral("Opens the sheet of the shortcuts on a monitor, or closes it when it is open."),
            .arguments = {{.name = QStringLiteral("screenName"),
                           .description =
                               QStringLiteral("The name of the monitor, or an empty text for the primary one.")}},
            .result = {.description = QStringLiteral("True when the shell took the request, also when the session is "
                                                     "locked or a dialog is open and no sheet shows.")}}})
{
}

void CheatsheetIpcTarget::show()
{
    if (!dialogBlocks(QStringLiteral("cheatsheet"))) {
        expectDone(context().scene->ask("showCheatsheet"));
    }
}

void CheatsheetIpcTarget::toggle()
{
    if (!dialogBlocks(QStringLiteral("cheatsheet"))) {
        expectDone(context().scene->ask("toggleCheatsheet", QString()));
    }
}

void CheatsheetIpcTarget::hide()
{
    context().scene->ask("hideCheatsheet");
}

bool CheatsheetIpcTarget::toggleForScreen(const QString& screenName)
{
    if (isReduced()) {
        return true;
    }
    return context().scene->ask("toggleCheatsheet", screenName).value_or(false);
}

DashboardIpcTarget::DashboardIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(context, QStringLiteral("dashboard"),
                     {{.name = QStringLiteral("show"),
                       .lockClass = IpcLockClass::Refused,
                       .description = QStringLiteral("Opens the overview."),
                       .errors = {dialogOpenError(), unavailableError()}},
                      {.name = QStringLiteral("toggle"),
                       .lockClass = IpcLockClass::Refused,
                       .description = QStringLiteral("Opens the overview, or closes it when it is open."),
                       .errors = {dialogOpenError(), unavailableError()}},
                      {.name = QStringLiteral("hide"),
                       .lockClass = IpcLockClass::Allowed,
                       .description = QStringLiteral("Closes the overview.")}})
{
}

void DashboardIpcTarget::show()
{
    expectDone(context().scene->ask("showOverview"));
}

void DashboardIpcTarget::toggle()
{
    expectDone(context().scene->ask("toggleOverview"));
}

void DashboardIpcTarget::hide()
{
    context().scene->ask("hideOverview");
}

OsdIpcTarget::OsdIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(
          context, QStringLiteral("osd"),
          {{.name = QStringLiteral("show"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Shows a value for a short time."),
            .arguments = {{.name = QStringLiteral("kind"),
                           .description = QStringLiteral("What the value belongs to."),
                           .allowedValues = QJsonArray::fromStringList(OsdController::kinds())},
                          {.name = QStringLiteral("value"),
                           .description = QStringLiteral(
                               "The value in percent. For mic and caps, 0 is off and another number is on.")}},
            .errors = {dialogOpenError(),
                       {.code = QString::fromLatin1(ShellErrorCode::PanelOpen),
                        .description = QStringLiteral("A panel of the bar is open in the place of the display.")},
                       unavailableError()}}})
{
}

void OsdIpcTarget::show(const QString& kind, int value)
{
    if (!acceptArgument(QLatin1StringView("show"), QLatin1StringView("kind"), kind)) {
        return;
    }
    if (context().osd->hostCount() == 0) {
        expectDone(std::nullopt);
        return;
    }
    if (!context().osd->show(kind, value) && !dialogBlocks()) {
        fail(ShellErrorCode::PanelOpen, QStringLiteral("A panel of the bar is open, so the display does not show."));
    }
}

PickerIpcTarget::PickerIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(
          context, QStringLiteral("picker"),
          {{.name = QStringLiteral("show"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Closes the open panel and opens Appearance."),
            .errors = {unavailableError()}},
           {.name = QStringLiteral("toggle"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Closes the open panel, and opens Appearance or closes it when it is open."),
            .errors = {unavailableError()}},
           {.name = QStringLiteral("hide"),
            .lockClass = IpcLockClass::Allowed,
            .description =
                QStringLiteral("Closes Appearance. With changes that are not saved, it asks the user first.")}})
{
}

void PickerIpcTarget::show()
{
    if (sceneMissing()) {
        return;
    }
    context().scene->ask("closeDrawer");
    if (!context().picker->show()) {
        fail(PhosphorIpc::ErrorCode::Unavailable, pickerError(context()));
    }
}

void PickerIpcTarget::toggle()
{
    if (sceneMissing()) {
        return;
    }
    context().scene->ask("closeDrawer");
    if (!context().picker->toggle()) {
        fail(PhosphorIpc::ErrorCode::Unavailable, pickerError(context()));
    }
}

void PickerIpcTarget::hide()
{
    context().picker->hide();
}

QString pickerError(const ShellIpcContext& context)
{
    const QString error = context.appearance->error();
    return context.picker->screens().isEmpty() || error.isEmpty()
        ? QStringLiteral("No display is available for Appearance.")
        : error;
}

} // namespace PhosphorShellApp
