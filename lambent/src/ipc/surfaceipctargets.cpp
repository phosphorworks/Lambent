// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/SurfaceIpcTargets.h"

#include "BarController.h"
#include "OsdController.h"
#include "PhosphorLiveController.h"

#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorLayer/IScreenProvider.h>
#include <PhosphorPopout/PopoutController.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QJsonArray>
#include <QJsonObject>
#include <QScreen>

#include <array>

namespace PhosphorShellApp {

using PhosphorIpc::IpcArgumentInfo;
using PhosphorIpc::IpcErrorInfo;
using PhosphorIpc::IpcFunctionInfo;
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

/// A function that opens a surface over a whole monitor.
IpcFunctionInfo opens(const QString& name, const QString& description, const QString& outputDescription)
{
    return {
        .name = name,
        .lockClass = IpcLockClass::Refused,
        .description = description,
        .arguments = {{.name = QStringLiteral("output"), .description = outputDescription, .defaultValue = QString()}},
        .errors = {dialogOpenError(),
                   {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NoOutput),
                    .description = QStringLiteral("No monitor has the name.")},
                   unavailableError()}};
}

QString overviewOutput()
{
    return QStringLiteral("The name of a monitor. The overview is on every monitor, so the name changes nothing.");
}

/// The error of each function of the overview.
IpcErrorInfo noOverviewError()
{
    return {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NotSupported),
            .description =
                QStringLiteral("The shell is not connected to Phosphor. No other compositor has the overview.")};
}

/// A function that opens the overview.
IpcFunctionInfo opensOverview(const QString& name, const QString& description)
{
    IpcFunctionInfo info = opens(name, description, overviewOutput());
    info.errors.append(noOverviewError());
    return info;
}

/// The monitor of a display.
IpcArgumentInfo osdOutput()
{
    return {.name = QStringLiteral("output"),
            .description = QStringLiteral("The name of the monitor. An empty text is every monitor."),
            .defaultValue = QString()};
}

QList<IpcErrorInfo> osdErrors()
{
    return {dialogOpenError(),
            {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NoOutput),
             .description = QStringLiteral("No monitor has the name.")},
            {.code = QString::fromLatin1(ShellErrorCode::PanelOpen),
             .description = QStringLiteral("A panel of the bar is open in the place of the display.")},
            unavailableError()};
}

} // namespace

BarIpcTarget::BarIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(
          context, QStringLiteral("bar"),
          {{.name = QStringLiteral("list"),
            .lockClass = IpcLockClass::Allowed,
            .description = QStringLiteral("The widgets of each bar."),
            .result = {.type = QStringLiteral("array"),
                       .fields = {{.name = QStringLiteral("id"), .type = QStringLiteral("string")},
                                  {.name = QStringLiteral("region"),
                                   .description = QStringLiteral("left, center or right."),
                                   .type = QStringLiteral("string")},
                                  {.name = QStringLiteral("index"),
                                   .description = QStringLiteral("The place in the region from 0, as "
                                                                 "appearance.moveWidget takes it."),
                                   .type = QStringLiteral("integer")},
                                  {.name = QStringLiteral("output"),
                                   .description = QStringLiteral("The name of the monitor of the bar."),
                                   .type = QStringLiteral("string")}}}},
           {.name = QStringLiteral("activate"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Activates a widget of the bar, as a click on it does."),
            .arguments = {{.name = QStringLiteral("id"),
                           .description = QStringLiteral("The ID of the widget, such as clock. list gives them.")},
                          {.name = QStringLiteral("output"),
                           .description = QStringLiteral("The name of the monitor. An empty text is the focused one."),
                           .defaultValue = QString()}},
            .errors = {dialogOpenError(),
                       {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NoOutput),
                        .description = QStringLiteral("No monitor has the name.")},
                       unavailableError(),
                       {.code = QString::fromLatin1(ShellErrorCode::NoWidget),
                        .description = QStringLiteral("The bar has no such widget that a click activates.")}}}})
{
}

QJsonArray BarIpcTarget::list() const
{
    static const std::array kRegions{QStringLiteral("left"), QStringLiteral("center"), QStringLiteral("right")};
    QJsonArray widgets;
    if (!context().scene->hasScene()) {
        return widgets;
    }
    const QVariantMap layout = context().appearance->values().value(QStringLiteral("barLayout")).toMap();
    const QStringList known = context().bar->factoryIds();
    const QList<QScreen*> screens = context().screens->screens();
    for (const QScreen* screen : screens) {
        for (const QString& region : kRegions) {
            // The groups are only for the eye. The index counts the widgets.
            int index = 0;
            const QVariantList groups = layout.value(region).toList();
            for (const QVariant& group : groups) {
                const QStringList ids = group.toStringList();
                for (const QString& id : ids) {
                    // The bar leaves out a widget that it does not have.
                    if (known.contains(id)) {
                        widgets.append(QJsonObject{{QStringLiteral("id"), id},
                                                   {QStringLiteral("region"), region},
                                                   {QStringLiteral("index"), index},
                                                   {QStringLiteral("output"), screen->name()}});
                    }
                    ++index;
                }
            }
        }
    }
    return widgets;
}

void BarIpcTarget::activate(const QString& id, const QString& output)
{
    if (sceneMissing() || !acceptOutput(output)) {
        return;
    }
    if (!context().bar->hasTrigger(id, output)) {
        fail(ShellErrorCode::NoWidget, QStringLiteral("The bar has no widget \"%1\" to activate.").arg(id));
        return;
    }
    if (dialogBlocks()) {
        return;
    }
    if (!output.isEmpty()) {
        context().bar->activateWidgetForScreen(id, output);
    } else {
        // Every bar has the widget, so take the one on the focused monitor.
        const QScreen* focused = context().screens->focused();
        if (!focused || !context().bar->activateWidgetForScreen(id, focused->name())) {
            context().bar->activateWidget(id);
        }
    }
}

CheatsheetIpcTarget::CheatsheetIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(
          context, QStringLiteral("cheatsheet"),
          {opens(QStringLiteral("show"), QStringLiteral("Opens the sheet of the shortcuts."),
                 QStringLiteral("The name of the monitor. An empty text is the focused one.")),
           opens(QStringLiteral("toggle"),
                 QStringLiteral("Opens the sheet of the shortcuts, or closes it when it is open."),
                 QStringLiteral("The name of the monitor. An empty text is the focused one.")),
           {.name = QStringLiteral("hide"),
            .lockClass = IpcLockClass::Allowed,
            .description = QStringLiteral("Closes the sheet of the shortcuts.")},
           {.name = QStringLiteral("toggleForScreen"),
            .lockClass = IpcLockClass::Reduced,
            .description =
                QStringLiteral("Opens the sheet of the shortcuts on a monitor, or closes it when it is open."),
            .arguments = {{.name = QStringLiteral("screenName"),
                           .description =
                               QStringLiteral("The name of the monitor, or an empty text for the focused one.")}},
            .result = {.description = QStringLiteral("True when the shell took the request, also when the session is "
                                                     "locked or a dialog is open and no sheet shows.")}}})
{
}

void CheatsheetIpcTarget::show(const QString& output)
{
    if (acceptOutput(output) && !dialogBlocks(QStringLiteral("cheatsheet"))) {
        expectDone(context().scene->ask("showCheatsheet", output));
    }
}

void CheatsheetIpcTarget::toggle(const QString& output)
{
    if (acceptOutput(output) && !dialogBlocks(QStringLiteral("cheatsheet"))) {
        expectDone(context().scene->ask("toggleCheatsheet", output));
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
                     {opensOverview(QStringLiteral("show"), QStringLiteral("Opens the overview of Phosphor.")),
                      opensOverview(QStringLiteral("toggle"),
                                    QStringLiteral("Opens the overview of Phosphor, or closes it when it is open.")),
                      {.name = QStringLiteral("hide"),
                       .lockClass = IpcLockClass::Allowed,
                       .description = QStringLiteral("Closes the overview of Phosphor."),
                       .errors = {noOverviewError()}}})
{
}

bool DashboardIpcTarget::overviewMissing()
{
    if (context().compositor->connected()) {
        return false;
    }
    fail(PhosphorIpc::ErrorCode::NotSupported,
         QStringLiteral("The overview is a part of Phosphor, and the shell is not connected to Phosphor."));
    return true;
}

void DashboardIpcTarget::show(const QString& output)
{
    if (acceptOutput(output) && !overviewMissing()) {
        expectDone(context().scene->ask("showOverview"));
    }
}

void DashboardIpcTarget::toggle(const QString& output)
{
    if (acceptOutput(output) && !overviewMissing()) {
        expectDone(context().scene->ask("toggleOverview"));
    }
}

void DashboardIpcTarget::hide()
{
    if (!overviewMissing()) {
        context().compositor->setOverview(false);
    }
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
                               "The value in percent. For mic and caps, 0 is off and another number is on.")},
                          {.name = QStringLiteral("muted"),
                           .description =
                               QStringLiteral("Shows volume, mic or micLevel as off. The other kinds ignore it."),
                           .defaultValue = false},
                          osdOutput()},
            .errors = osdErrors()},
           {.name = QStringLiteral("showText"),
            .lockClass = IpcLockClass::Refused,
            .description = QStringLiteral("Shows a line of text for a short time."),
            .arguments = {{.name = QStringLiteral("icon"),
                           .description = QStringLiteral(
                               "The name of an icon, such as camera or audio-headphones. An unknown name gives a "
                               "general icon.")},
                          {.name = QStringLiteral("text"), .description = QStringLiteral("The text.")},
                          osdOutput()},
            .errors = osdErrors()}})
{
}

bool OsdIpcTarget::cannotShow(const QString& output)
{
    if (!acceptOutput(output)) {
        return true;
    }
    if (context().osd->hostCount() == 0) {
        expectDone(std::nullopt);
        return true;
    }
    return false;
}

void OsdIpcTarget::expectShown(bool shown)
{
    if (!shown && !dialogBlocks()) {
        fail(ShellErrorCode::PanelOpen, QStringLiteral("A panel of the bar is open, so the display does not show."));
    }
}

void OsdIpcTarget::show(const QString& kind, int value, bool muted, const QString& output)
{
    if (acceptArgument(QLatin1StringView("show"), QLatin1StringView("kind"), kind) && !cannotShow(output)) {
        expectShown(context().osd->show(kind, value, muted, output));
    }
}

void OsdIpcTarget::showText(const QString& icon, const QString& text, const QString& output)
{
    if (text.trimmed().isEmpty()) {
        refuseArgument(QStringLiteral("text"), QStringLiteral("The text is empty."));
        return;
    }
    if (!cannotShow(output)) {
        expectShown(context().osd->showText(icon, text, output));
    }
}

} // namespace PhosphorShellApp
