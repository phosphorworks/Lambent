// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/AppearanceControlTarget.h"

#include "AppearanceIpcTarget.h"
#include "BarController.h"
#include "ColorModeController.h"
#include "PickerController.h"
#include "ipc/SurfaceIpcTargets.h"

#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorShellPicker/AppearanceLibrary.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QDir>
#include <QJsonArray>

namespace PhosphorShellApp {

using PhosphorIpc::IpcArgumentInfo;
using PhosphorIpc::IpcEffect;
using PhosphorIpc::IpcErrorInfo;
using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;

namespace {

IpcFunctionInfo setter(const QString& name, const QString& description, const QList<IpcArgumentInfo>& arguments,
                       const QList<IpcErrorInfo>& errors = {})
{
    return {.name = name,
            .lockClass = IpcLockClass::Refused,
            .description = description,
            .arguments = arguments,
            .errors = QList<IpcErrorInfo>{{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::WriteFailed),
                                           .description = QStringLiteral("The settings were not saved.")}}
                + errors,
            .effect = IpcEffect::Saved};
}

QList<IpcFunctionInfo> functionTable()
{
    IpcFunctionInfo colorMode =
        setter(QStringLiteral("colorMode"), QStringLiteral("Sets the color mode."),
               {{.name = QStringLiteral("mode"),
                 .description = QStringLiteral("The mode. With system, it follows the color preference of the system."),
                 .allowedValues = {QStringLiteral("dark"), QStringLiteral("light"), QStringLiteral("system")}}},
               {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
                 .description = QStringLiteral("The system gives no color preference.")}});
    // A schedule can change the mode in the evening while the session is
    // locked.
    colorMode.lockClass = IpcLockClass::Allowed;
    return {
        AppearanceIpcTarget::functionInfo(),
        {.name = QStringLiteral("show"),
         .lockClass = IpcLockClass::Refused,
         .description = QStringLiteral("Opens Appearance and starts its preview."),
         .errors = {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
                     .description = QStringLiteral("Appearance cannot open.")}}},
        setter(QStringLiteral("edge"), QStringLiteral("Moves the bar to an edge of the screen."),
               {{.name = QStringLiteral("name"),
                 .description = QStringLiteral("The edge."),
                 .allowedValues = {QStringLiteral("top"), QStringLiteral("bottom")}}}),
        setter(QStringLiteral("drawerFused"), QStringLiteral("Sets if the panels join the bar."),
               {{.name = QStringLiteral("enabled"), .description = QStringLiteral("The panels join the bar.")}}),
        setter(QStringLiteral("preset"), QStringLiteral("Sets the appearance to a preset."),
               {{.name = QStringLiteral("name"),
                 .description = QStringLiteral("The preset."),
                 .allowedValues = {QStringLiteral("phosphor"), QStringLiteral("paper"), QStringLiteral("ember")}}}),
        colorMode,
        setter(QStringLiteral("palette"),
               QStringLiteral("Sets the palette. An included palette also sets its color mode."),
               {{.name = QStringLiteral("name"),
                 .description = QStringLiteral("The palette. With wallpaper, the colors come from the wallpaper, and "
                                               "library is the saved palette."),
                 .allowedValues = {QStringLiteral("spectrum"), QStringLiteral("midnight"),
                                   QStringLiteral("ember-bright"), QStringLiteral("paper"), QStringLiteral("fjord"),
                                   QStringLiteral("ember"), QStringLiteral("wallpaper"), QStringLiteral("library")}}},
               {{.code = QString::fromLatin1(ShellErrorCode::NoPalette),
                 .description = QStringLiteral("There is no saved palette.")}}),
        setter(
            QStringLiteral("wallpaper"),
            QStringLiteral("Sets the wallpaper of every screen, shortly after the answer."),
            {{.name = QStringLiteral("path"), .description = QStringLiteral("The absolute path of an image file.")}}),
        {.name = QStringLiteral("apply"),
         .lockClass = IpcLockClass::Refused,
         .description = QStringLiteral("Saves the preview and closes Appearance."),
         .errors = {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Busy),
                     .description = QStringLiteral("The library still reads an image.")},
                    {.code = QString::fromLatin1(ShellErrorCode::NoPreview),
                     .description = QStringLiteral("Appearance is not open.")},
                    {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::WriteFailed),
                     .description = QStringLiteral("The settings were not saved.")}},
         .effect = IpcEffect::Saved},
        {.name = QStringLiteral("discard"),
         .lockClass = IpcLockClass::Refused,
         .description = QStringLiteral("Closes Appearance and drops the preview.")},
        setter(QStringLiteral("font"), QStringLiteral("Sets a font."),
               {{.name = QStringLiteral("kind"),
                 .description = QStringLiteral("The font of the interface, or the one with a fixed width."),
                 .allowedValues = {QStringLiteral("uiFont"), QStringLiteral("monoFont")}},
                {.name = QStringLiteral("family"), .description = QStringLiteral("The name of the font family.")}}),
        setter(
            QStringLiteral("widget"), QStringLiteral("Moves a widget of the bar, or removes it."),
            {{.name = QStringLiteral("id"), .description = QStringLiteral("The ID of the widget, such as clock.")},
             {.name = QStringLiteral("region"),
              .description = QStringLiteral("The part of the bar. An empty text removes the widget."),
              .allowedValues = {QStringLiteral("left"), QStringLiteral("center"), QStringLiteral("right"), QString()}},
             {.name = QStringLiteral("index"),
              .description = QStringLiteral("The place in the region from 0. With -1, the widget goes to the "
                                            "end.")}},
            {{.code = QString::fromLatin1(ShellErrorCode::NoWidget),
              .description = QStringLiteral("No widget has the ID.")}}),
        setter(QStringLiteral("visualizer"), QStringLiteral("Sets how the bar shows music."),
               {{.name = QStringLiteral("name"),
                 .description = QStringLiteral("The look."),
                 .allowedValues = {QStringLiteral("ribbon"), QStringLiteral("bars"), QStringLiteral("halo"),
                                   QStringLiteral("off")}}}),
        setter(QStringLiteral("motion"), QStringLiteral("Turns the animations of the shell on or off."),
               {{.name = QStringLiteral("enabled"), .description = QStringLiteral("The animations are on.")}}),
    };
}

} // namespace

AppearanceControlTarget::AppearanceControlTarget(const ShellIpcContext& context)
    : ShellIpcTarget(context, QString::fromLatin1(AppearanceIpcTarget::kTargetName), functionTable(),
                     {AppearanceIpcTarget::eventInfo()})
{
    connect(context.publishedAppearance, &AppearanceIpcTarget::changed, this, [this](const QJsonObject& appearance) {
        Q_EMIT changed(appearance);
        if (router()) {
            router()->broadcastEvent(name(), QString::fromLatin1(AppearanceIpcTarget::kChangedEvent), {appearance});
        }
    });
}

QJsonObject AppearanceControlTarget::get() const
{
    return context().publishedAppearance->get();
}

void AppearanceControlTarget::show()
{
    if (!sceneMissing() && !context().picker->show()) {
        fail(PhosphorIpc::ErrorCode::Unavailable, pickerError(context()));
    }
}

void AppearanceControlTarget::edge(const QString& name)
{
    saveSetting(QLatin1StringView("edge"), QLatin1StringView("name"), QStringLiteral("edge"), name);
}

void AppearanceControlTarget::drawerFused(bool enabled)
{
    saveSetting(QLatin1StringView("drawerFused"), QLatin1StringView("enabled"), QStringLiteral("drawerFused"), enabled);
}

void AppearanceControlTarget::preset(const QString& name)
{
    if (acceptArgument(QLatin1StringView("preset"), QLatin1StringView("name"), name)) {
        expectSaved(context().appearance->applyPreset(name));
    }
}

void AppearanceControlTarget::colorMode(const QString& mode)
{
    if (!acceptArgument(QLatin1StringView("colorMode"), QLatin1StringView("mode"), mode)) {
        return;
    }
    auto* controller = context().colorMode;
    if (mode == QLatin1StringView("system") && !controller->systemAvailable()) {
        const QString error = controller->error();
        fail(PhosphorIpc::ErrorCode::Unavailable,
             error.isEmpty() ? QStringLiteral("The system gives no color preference.") : error);
        return;
    }
    expectSaved(controller->setMode(mode));
}

void AppearanceControlTarget::palette(const QString& name)
{
    if (!acceptArgument(QLatin1StringView("palette"), QLatin1StringView("name"), name)) {
        return;
    }
    auto* store = context().appearance;
    const bool saved = name == QLatin1StringView("library");
    if (saved && store->values().value(QStringLiteral("libraryPalette")).toMap().isEmpty()) {
        fail(ShellErrorCode::NoPalette, QStringLiteral("There is no saved palette yet."));
        return;
    }
    // An included palette also sets its color mode, as in Appearance.
    expectSaved(saved || name == QLatin1StringView("wallpaper") ? store->setValue(QStringLiteral("palette"), name)
                                                                : store->choosePalette(name));
}

void AppearanceControlTarget::wallpaper(const QString& path)
{
    // The shell does not know the working directory of the caller.
    if (!QDir::isAbsolutePath(path)) {
        refuseArgument(QStringLiteral("path"), QStringLiteral("The path of the wallpaper must be absolute."));
        return;
    }
    // The library sets the wallpaper as Appearance does, with the colors of
    // the image, so a shell that follows the wallpaper takes them.
    if (!context().library->chooseWallpaper(path, QString(), QStringLiteral("fill"))) {
        refuseArgument(QStringLiteral("path"), context().library->error());
    }
}

void AppearanceControlTarget::apply()
{
    if (!context().appearance->editing()) {
        fail(ShellErrorCode::NoPreview, QStringLiteral("Appearance is not open, so there is nothing to save."));
        return;
    }
    // The end of the preview would drop a wallpaper that has not landed.
    if (context().library->busy()) {
        fail(PhosphorIpc::ErrorCode::Busy,
             QStringLiteral("The appearance library is still busy with an image. Try again when it is done."));
        return;
    }
    expectSaved(context().picker->apply(true));
}

void AppearanceControlTarget::discard()
{
    context().picker->discard();
}

void AppearanceControlTarget::font(const QString& kind, const QString& family)
{
    if (acceptArgument(QLatin1StringView("font"), QLatin1StringView("kind"), kind)) {
        saveSetting(QLatin1StringView("font"), QLatin1StringView("family"), kind, family);
    }
}

void AppearanceControlTarget::widget(const QString& id, const QString& region, int index)
{
    if (!context().bar->factoryIds().contains(id)) {
        fail(ShellErrorCode::NoWidget, QStringLiteral("The bar has no widget \"%1\".").arg(id));
        return;
    }
    if (acceptArgument(QLatin1StringView("widget"), QLatin1StringView("region"), region)) {
        expectSaved(context().appearance->moveWidget(id, region, index));
    }
}

void AppearanceControlTarget::visualizer(const QString& name)
{
    saveSetting(QLatin1StringView("visualizer"), QLatin1StringView("name"), QStringLiteral("visualizer"), name);
}

void AppearanceControlTarget::motion(bool enabled)
{
    saveSetting(QLatin1StringView("motion"), QLatin1StringView("enabled"), QStringLiteral("motion"), enabled);
}

} // namespace PhosphorShellApp
