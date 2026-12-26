// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/AppearanceControlTarget.h"

#include "AppearanceIpcTarget.h"
#include "BarController.h"
#include "ColorModeController.h"
#include "PickerController.h"

#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorShellPicker/AppearanceLibrary.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QDir>
#include <QJsonArray>

#include <algorithm>
#include <array>

namespace PhosphorShellApp {

using PhosphorIpc::IpcArgumentInfo;
using PhosphorIpc::IpcEffect;
using PhosphorIpc::IpcErrorInfo;
using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;

namespace {

/// A key that set() refuses, and the function that has its steps. Without a
/// function, the shell computes the value.
struct ManagedKey
{
    QLatin1StringView key;
    QLatin1StringView function;
};

constexpr std::array kManagedKeys{
    ManagedKey{QLatin1StringView("palette"), QLatin1StringView("setPalette")},
    ManagedKey{QLatin1StringView("includedPalette"), QLatin1StringView("setPalette")},
    ManagedKey{QLatin1StringView("colorMode"), QLatin1StringView("setColorMode")},
    ManagedKey{QLatin1StringView("followSystemColorScheme"), QLatin1StringView("setColorMode")},
    ManagedKey{QLatin1StringView("wallpapers"), QLatin1StringView("setWallpaper")},
    ManagedKey{QLatin1StringView("paletteScreen"), {}},
    ManagedKey{QLatin1StringView("paletteBeforeWallpaper"), {}},
    ManagedKey{QLatin1StringView("libraryPaletteFormat"), {}},
    ManagedKey{QLatin1StringView("wallpaperColors"), {}},
    ManagedKey{QLatin1StringView("wallpaperPalette"), {}},
    ManagedKey{QLatin1StringView("wallpaperTraits"), {}},
};

IpcFunctionInfo setter(const QString& name, const QString& description, const QList<IpcArgumentInfo>& arguments,
                       const QList<IpcErrorInfo>& errors = {})
{
    return {.name = name,
            .lockClass = IpcLockClass::Refused,
            .description = description,
            .arguments = arguments,
            .errors = QList<IpcErrorInfo>{{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::WriteFailed),
                                           .description = QStringLiteral("The settings were not saved.")},
                                          {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Busy),
                                           .description = QStringLiteral("Appearance is open.")}}
                + errors,
            .effect = IpcEffect::Saved};
}

QList<IpcFunctionInfo> functionTable()
{
    IpcFunctionInfo colorMode =
        setter(QStringLiteral("setColorMode"), QStringLiteral("Sets the color mode."),
               {{.name = QStringLiteral("mode"),
                 .description = QStringLiteral("The mode. With system, it follows the color preference of the system."),
                 .allowedValues = {QStringLiteral("dark"), QStringLiteral("light"), QStringLiteral("system")}}},
               {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
                 .description = QStringLiteral("The system gives no color preference.")}});
    // A schedule can change the mode in the evening while the session is
    // locked.
    colorMode.lockClass = IpcLockClass::Allowed;
    IpcFunctionInfo toggleColorMode =
        setter(QStringLiteral("toggleColorMode"),
               QStringLiteral("Changes between dark and light. With system, it chooses the opposite of the mode that "
                              "shows."),
               {});
    toggleColorMode.lockClass = IpcLockClass::Allowed;
    toggleColorMode.result = {.fields = {{.name = QStringLiteral("mode"),
                                          .description = QStringLiteral("The new mode, dark or light."),
                                          .type = QStringLiteral("string")}}};
    return {
        AppearanceIpcTarget::functionInfo(),
        setter(QStringLiteral("set"), QStringLiteral("Changes one setting."),
               {{.name = QStringLiteral("key"),
                 .description = QStringLiteral("The setting."),
                 .allowedValues = QJsonArray::fromStringList(AppearanceControlTarget::plainKeys())},
                {.name = QStringLiteral("value"),
                 .description = QStringLiteral("The value. The error of a wrong one names those that are possible.")}}),
        setter(QStringLiteral("applyPreset"), QStringLiteral("Sets the appearance to a preset."),
               {{.name = QStringLiteral("id"),
                 .description = QStringLiteral("The preset."),
                 .allowedValues = {QStringLiteral("phosphor"), QStringLiteral("paper"), QStringLiteral("ember")}}}),
        colorMode,
        toggleColorMode,
        setter(QStringLiteral("setPalette"),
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
            QStringLiteral("setWallpaper"),
            QStringLiteral("Sets the wallpaper of every screen, shortly after the answer. When Appearance "
                           "opens before that, the wallpaper is a part of its preview."),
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
        setter(
            QStringLiteral("moveWidget"), QStringLiteral("Moves a widget of the bar, or removes it."),
            {{.name = QStringLiteral("id"), .description = QStringLiteral("The ID of the widget, such as clock.")},
             {.name = QStringLiteral("region"),
              .description = QStringLiteral("The part of the bar. An empty text removes the widget."),
              .allowedValues = {QStringLiteral("left"), QStringLiteral("center"), QStringLiteral("right"), QString()}},
             {.name = QStringLiteral("index"),
              .description = QStringLiteral("The place in the region from 0. With -1, the widget goes to the "
                                            "end.")}},
            {{.code = QString::fromLatin1(ShellErrorCode::NoWidget),
              .description = QStringLiteral("No widget has the ID.")}}),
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

QStringList AppearanceControlTarget::plainKeys()
{
    QStringList keys = PhosphorTheme::AppearanceStore::defaults().keys();
    keys.removeIf([](const QString& key) {
        return std::ranges::contains(kManagedKeys, key, &ManagedKey::key);
    });
    return keys;
}

void AppearanceControlTarget::set(const QString& key, const QVariant& value)
{
    if (appearanceBlocks()) {
        return;
    }
    const QString keyArgument = QStringLiteral("key");
    if (const auto* managed = std::ranges::find(kManagedKeys, key, &ManagedKey::key); managed != kManagedKeys.end()) {
        refuseArgument(keyArgument,
                       managed->function.isEmpty()
                           ? QStringLiteral("The shell computes %1, so no function sets it.").arg(key)
                           : QStringLiteral("Use appearance.%1 to change %2.").arg(managed->function, key));
        return;
    }
    if (const auto valid = PhosphorTheme::AppearanceStore::checkSetting(key, value); !valid) {
        const bool known = PhosphorTheme::AppearanceStore::defaults().contains(key);
        refuseArgument(known ? QStringLiteral("value") : keyArgument, valid.error());
        return;
    }
    expectSaved(context().appearance->setValue(key, value));
}

void AppearanceControlTarget::applyPreset(const QString& id)
{
    if (!appearanceBlocks() && acceptArgument(QLatin1StringView("applyPreset"), QLatin1StringView("id"), id)) {
        expectSaved(context().appearance->applyPreset(id));
    }
}

void AppearanceControlTarget::setColorMode(const QString& mode)
{
    if (appearanceBlocks() || !acceptArgument(QLatin1StringView("setColorMode"), QLatin1StringView("mode"), mode)) {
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

QJsonObject AppearanceControlTarget::toggleColorMode()
{
    if (appearanceBlocks()) {
        return {};
    }
    auto* controller = context().colorMode;
    const QString mode = controller->effectiveDark() ? QStringLiteral("light") : QStringLiteral("dark");
    const bool saved = controller->setMode(mode);
    expectSaved(saved);
    return saved ? QJsonObject{{QStringLiteral("mode"), mode}} : QJsonObject();
}

void AppearanceControlTarget::setPalette(const QString& name)
{
    if (appearanceBlocks() || !acceptArgument(QLatin1StringView("setPalette"), QLatin1StringView("name"), name)) {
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

void AppearanceControlTarget::setWallpaper(const QString& path)
{
    if (appearanceBlocks()) {
        return;
    }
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

void AppearanceControlTarget::moveWidget(const QString& id, const QString& region, int index)
{
    if (appearanceBlocks()) {
        return;
    }
    if (!context().bar->factoryIds().contains(id)) {
        fail(ShellErrorCode::NoWidget, QStringLiteral("The bar has no widget \"%1\".").arg(id));
        return;
    }
    if (acceptArgument(QLatin1StringView("moveWidget"), QLatin1StringView("region"), region)) {
        expectSaved(context().appearance->moveWidget(id, region, index));
    }
}

} // namespace PhosphorShellApp
