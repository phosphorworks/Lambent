// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/AppearanceControlTarget.h"

#include "AppearanceIpcTarget.h"
#include "BarController.h"
#include "ColorModeController.h"
#include "PickerController.h"

#include <PhosphorIpc/IpcPendingReply.h>
#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorLayer/IScreenProvider.h>
#include <PhosphorShellPicker/AppearanceLibrary.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QDir>
#include <QJsonArray>
#include <QScreen>

#include <algorithm>
#include <array>
#include <expected>
#include <utility>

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

const QString kFollowSystem = QStringLiteral("followSystemColorScheme");
const QString kColorMode = QStringLiteral("colorMode");
const QString kIncluded = QStringLiteral("builtIn");
// A large image needs a moment.
constexpr int kWallpaperTimeoutMs = 30000;

IpcArgumentInfo presetId(const QString& description)
{
    return {.name = QStringLiteral("id"), .description = description};
}

IpcArgumentInfo replaceArgument(const QString& description)
{
    return {.name = QStringLiteral("replace"), .description = description, .defaultValue = false};
}

IpcErrorInfo noPreset()
{
    return {.code = QString::fromLatin1(ShellErrorCode::NoPreset),
            .description = QStringLiteral("No preset has the ID.")};
}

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
    IpcFunctionInfo setWallpaper =
        setter(QStringLiteral("setWallpaper"),
               QStringLiteral("Sets the wallpaper, with the colors of the image for the wallpaper palette. It answers "
                              "when the image is read. When Appearance opens before that, the wallpaper is a part of "
                              "its preview."),
               {{.name = QStringLiteral("path"), .description = QStringLiteral("The absolute path of an image file.")},
                {.name = QStringLiteral("output"),
                 .description = QStringLiteral("The monitor. An empty text means every monitor."),
                 .defaultValue = QString()},
                {.name = QStringLiteral("fit"),
                 .description = QStringLiteral("How the image fills the monitor."),
                 .defaultValue = QStringLiteral("fill"),
                 .allowedValues = {QStringLiteral("fill"), QStringLiteral("fit"), QStringLiteral("stretch"),
                                   QStringLiteral("center")}}},
               {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NoOutput),
                 .description = QStringLiteral("No monitor has the name.")},
                {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Canceled),
                 .description = QStringLiteral(
                     "Another change of the wallpaper, or the end of a preview, came before the image was read.")}});
    setWallpaper.timeoutMs = kWallpaperTimeoutMs;
    const PhosphorIpc::IpcResultInfo idOfPreset{.fields = {{.name = QStringLiteral("id"),
                                                            .description = QStringLiteral("The ID of the preset."),
                                                            .type = QStringLiteral("string")}}};
    const IpcArgumentInfo replacePreset =
        replaceArgument(QStringLiteral("Replaces the saved preset that has the name, and keeps its ID."));
    const IpcErrorInfo nameExists{.code = QString::fromLatin1(ShellErrorCode::AlreadyExists),
                                  .description = QStringLiteral("A saved preset has the name.")};
    IpcFunctionInfo applyPreset =
        setter(QStringLiteral("applyPreset"),
               QStringLiteral("Sets the appearance to a preset. A saved preset also sets its wallpapers and its bar."),
               {presetId(QStringLiteral("The preset, such as paper. appearance.presets lists the IDs."))},
               {noPreset(),
                {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
                 .description =
                     QStringLiteral("A wallpaper of the preset, or the file of the saved presets, cannot be read.")}});
    // It reads the wallpapers of the preset first.
    applyPreset.timeoutMs = kWallpaperTimeoutMs;
    IpcFunctionInfo savePreset =
        setter(QStringLiteral("savePreset"),
               QStringLiteral("Saves the appearance as a preset, with the wallpapers and the bar."),
               {{.name = QStringLiteral("name"), .description = QStringLiteral("The name, up to 60 characters.")},
                replacePreset},
               {nameExists});
    savePreset.result = idOfPreset;
    IpcFunctionInfo importPreset =
        setter(QStringLiteral("importPreset"),
               QStringLiteral("Adds the preset in a file to the saved presets. The appearance does not change."),
               {{.name = QStringLiteral("path"), .description = QStringLiteral("The absolute path of the file.")},
                replacePreset},
               {nameExists});
    importPreset.result = idOfPreset;
    return {
        AppearanceIpcTarget::functionInfo(),
        {.name = QStringLiteral("settings"),
         .lockClass = IpcLockClass::Refused,
         .description = QStringLiteral("Gives each saved setting, without the values that the shell computes."),
         .result = {.description = QStringLiteral("The settings by their names. colorMode is dark, light or system.")}},
        {.name = QStringLiteral("setting"),
         .lockClass = IpcLockClass::Refused,
         .description =
             QStringLiteral("Gives one saved setting. The event settingsChanged names the settings that changed."),
         .arguments = {{.name = QStringLiteral("key"),
                        .description = QStringLiteral("The setting."),
                        .allowedValues = QJsonArray::fromStringList(AppearanceControlTarget::readableKeys())}},
         .result = {.description = QStringLiteral("The value of the setting.")}},
        setter(QStringLiteral("set"), QStringLiteral("Changes one setting."),
               {{.name = QStringLiteral("key"),
                 .description = QStringLiteral("The setting."),
                 .allowedValues = QJsonArray::fromStringList(AppearanceControlTarget::plainKeys())},
                {.name = QStringLiteral("value"),
                 .description = QStringLiteral("The value. The error of a wrong one names those that are possible.")}}),
        {.name = QStringLiteral("presets"),
         .lockClass = IpcLockClass::Refused,
         .description = QStringLiteral("Lists the presets."),
         .result = {.fields = {{.name = QStringLiteral("id"),
                                .description = QStringLiteral("The ID of the preset."),
                                .type = QStringLiteral("string")},
                               {.name = QStringLiteral("name"),
                                .description = QStringLiteral("The name that Appearance shows."),
                                .type = QStringLiteral("string")},
                               {.name = QStringLiteral("included"),
                                .description = QStringLiteral("True for a preset of the shell, false for a saved one."),
                                .type = QStringLiteral("boolean")}}},
         .errors = {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
                     .description = QStringLiteral("The file of the saved presets cannot be read.")}}},
        applyPreset,
        savePreset,
        setter(QStringLiteral("removePreset"),
               QStringLiteral("Removes a saved preset. The appearance does not change."),
               {presetId(QStringLiteral("The saved preset."))},
               {noPreset(),
                {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NotSupported),
                 .description = QStringLiteral("The preset is a part of the shell.")}}),
        {.name = QStringLiteral("exportPreset"),
         .lockClass = IpcLockClass::Refused,
         .description = QStringLiteral("Writes a preset into a file."),
         .arguments = {presetId(QStringLiteral("The preset.")),
                       {.name = QStringLiteral("path"),
                        .description = QStringLiteral("The absolute path of the file.")},
                       replaceArgument(QStringLiteral("Writes over a file that exists."))},
         .errors = {noPreset(),
                    {.code = QString::fromLatin1(ShellErrorCode::AlreadyExists),
                     .description = QStringLiteral("The file exists.")},
                    {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::WriteFailed),
                     .description = QStringLiteral("The file was not written.")}}},
        importPreset,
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
        setWallpaper,
        setter(QStringLiteral("clearWallpaper"),
               QStringLiteral("Goes back to the wallpaper that the shell has while the user chose none."),
               {{.name = QStringLiteral("output"),
                 .description = QStringLiteral("The monitor. An empty text means every monitor."),
                 .defaultValue = QString()}},
               {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NoOutput),
                 .description = QStringLiteral("No monitor has the name.")}}),
        {.name = QStringLiteral("wallpapers"),
         .lockClass = IpcLockClass::Refused,
         .description = QStringLiteral("Lists the images that Appearance offers, and the monitors that show them."),
         .result = {.fields = {{.name = QStringLiteral("path"),
                                .description = QStringLiteral("The path of the image."),
                                .type = QStringLiteral("string")},
                               {.name = QStringLiteral("outputs"),
                                .description = QStringLiteral("The connected monitors with this wallpaper."),
                                .type = QStringLiteral("array")}}}},
        setter(QStringLiteral("resetBarLayout"),
               QStringLiteral("Puts the widgets of the bar back to their first places."), {}),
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
    : ShellIpcTarget(
          context, QString::fromLatin1(AppearanceIpcTarget::kTargetName), functionTable(),
          {AppearanceIpcTarget::eventInfo(),
           {.name = QStringLiteral("settingsChanged"),
            .description = QStringLiteral("Saved settings changed."),
            .arguments = {{.name = QStringLiteral("keys"),
                           .description = QStringLiteral("The names of the settings that changed.")}},
            .query = QStringLiteral("settings")},
           {.name = QStringLiteral("presetsChanged"),
            .description =
                QStringLiteral("A preset comes, goes or has another name. A change of the file by another program "
                               "counts when the shell reads the file, for example for presets."),
            .arguments = {{.name = QStringLiteral("state"),
                           .description = QStringLiteral("count, the number of the presets.")}},
            .query = QStringLiteral("presets")},
           {.name = QStringLiteral("wallpapersChanged"),
            .description =
                QStringLiteral("An image comes or goes, or a monitor shows another one. A change of the folder by "
                               "another program counts when the shell reads the folder, for example for wallpapers."),
            .arguments = {{.name = QStringLiteral("state"),
                           .description = QStringLiteral(
                               "count, the number of the images that the shell knows. Before its first look into the "
                               "folder, these are only the ones in use.")}},
            .query = QStringLiteral("wallpapers")}})
    , m_sentSettings(settings())
{
    connect(context.appearance, &PhosphorTheme::AppearanceStore::changed, this,
            &AppearanceControlTarget::scheduleSettingsEvent);
    connect(context.publishedAppearance, &AppearanceIpcTarget::changed, this, [this](const QJsonObject& appearance) {
        Q_EMIT changed(appearance);
        if (router()) {
            router()->broadcastEvent(name(), QString::fromLatin1(AppearanceIpcTarget::kChangedEvent), {appearance});
        }
    });
    using PhosphorShellPicker::AppearanceLibrary;
    const auto follow = [this](void (AppearanceControlTarget::*signal)(const QJsonObject&),
                               QJsonArray (AppearanceControlTarget::*known)() const) {
        return makeEvent(
            signal,
            [this, known] {
                return QJsonValue((this->*known)());
            },
            std::function([this, known] {
                return QJsonObject{{QStringLiteral("count"), (this->*known)().size()}};
            }));
    };
    const auto* presetsEvent = follow(&AppearanceControlTarget::presetsChanged, &AppearanceControlTarget::knownPresets);
    connect(context.library, &AppearanceLibrary::presetsChanged, presetsEvent, &QueryEvent::schedule);
    const auto* wallpapersEvent =
        follow(&AppearanceControlTarget::wallpapersChanged, &AppearanceControlTarget::knownWallpapers);
    connect(context.library, &AppearanceLibrary::wallpapersChanged, wallpapersEvent, &QueryEvent::schedule);
    connect(context.appearance, &PhosphorTheme::AppearanceStore::changed, wallpapersEvent, &QueryEvent::schedule);
    if (const auto* notifier = context.screens->notifier()) {
        connect(notifier, &PhosphorLayer::ScreenProviderNotifier::screensChanged, wallpapersEvent,
                &QueryEvent::schedule);
    }
}

QJsonObject AppearanceControlTarget::get() const
{
    return context().publishedAppearance->get();
}

void AppearanceControlTarget::scheduleSettingsEvent()
{
    if (std::exchange(m_isEventScheduled, true)) {
        return;
    }
    QMetaObject::invokeMethod(
        this,
        [this] {
            m_isEventScheduled = false;
            const QJsonObject before = std::exchange(m_sentSettings, settings());
            QStringList keys = readableKeys();
            keys.removeIf([this, &before](const QString& key) {
                return before.value(key) == m_sentSettings.value(key);
            });
            if (keys.isEmpty()) {
                return;
            }
            Q_EMIT settingsChanged(keys);
            // As a value: braces around an array alone copy it, and each name is then an argument.
            if (router()) {
                router()->broadcastEvent(name(), QStringLiteral("settingsChanged"),
                                         {QJsonValue(QJsonArray::fromStringList(keys))});
            }
        },
        Qt::QueuedConnection);
}

QJsonObject AppearanceControlTarget::settings() const
{
    const QVariantMap saved = context().appearance->savedValues();
    QJsonObject result;
    for (const QString& key : readableKeys()) {
        result.insert(key, QJsonValue::fromVariant(saved.value(key)));
    }
    if (saved.value(kFollowSystem).toBool()) {
        result.insert(kColorMode, QStringLiteral("system"));
    }
    return result;
}

QVariant AppearanceControlTarget::setting(const QString& key)
{
    if (!acceptArgument(QLatin1StringView("setting"), QLatin1StringView("key"), key)) {
        return {};
    }
    return settings().value(key).toVariant();
}

QStringList AppearanceControlTarget::readableKeys()
{
    QStringList keys = plainKeys();
    for (const ManagedKey& managed : kManagedKeys) {
        // colorMode has the value "system" for it.
        if (!managed.function.isEmpty() && managed.key != kFollowSystem) {
            keys.append(managed.key);
        }
    }
    keys.sort();
    return keys;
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
    if (appearanceBlocks()) {
        return;
    }
    // A file of presets that the user corrected counts now.
    const auto refreshed = context().library->refreshPresets();
    const QVariantList presets = context().library->presets();
    const auto preset = std::ranges::find_if(presets, [&id](const QVariant& value) {
        return value.toMap().value(QStringLiteral("id")).toString() == id;
    });
    if (preset == presets.cend()) {
        if (!refreshed) {
            fail(PhosphorIpc::ErrorCode::Unavailable, refreshed.error().message);
            return;
        }
        fail(ShellErrorCode::NoPreset, QStringLiteral("There is no preset with the ID \"%1\".").arg(id));
        return;
    }
    if (preset->toMap().value(kIncluded).toBool()) {
        expectSaved(context().appearance->applyPreset(id));
        return;
    }
    // With no open preview, the library saves the look.
    if (!context().library->previewPreset(id, true, true)) {
        const QString error = context().library->error();
        if (error == context().appearance->error()) {
            fail(PhosphorIpc::ErrorCode::WriteFailed, error);
        } else {
            fail(PhosphorIpc::ErrorCode::Unavailable,
                 QStringLiteral("A wallpaper of the preset cannot be opened, so nothing changed."));
        }
    }
}

QJsonArray AppearanceControlTarget::presets()
{
    // A list without the presets of the user would look complete.
    if (const auto refreshed = context().library->refreshPresets(); !refreshed) {
        fail(PhosphorIpc::ErrorCode::Unavailable, refreshed.error().message);
        return {};
    }
    return knownPresets();
}

QJsonArray AppearanceControlTarget::knownPresets() const
{
    QJsonArray result;
    const QVariantList presets = context().library->presets();
    for (const QVariant& value : presets) {
        const QVariantMap preset = value.toMap();
        result.append(QJsonObject{{QStringLiteral("id"), preset.value(QStringLiteral("id")).toString()},
                                  {QStringLiteral("name"), preset.value(QStringLiteral("name")).toString()},
                                  {QStringLiteral("included"), preset.value(kIncluded).toBool()}});
    }
    return result;
}

void AppearanceControlTarget::failPreset(const PhosphorShellPicker::PresetError& error, const QString& argument)
{
    using PhosphorShellPicker::PresetProblem;
    switch (error.problem) {
    case PresetProblem::NotFound:
        fail(ShellErrorCode::NoPreset, QStringLiteral("There is no preset with this ID."));
        return;
    case PresetProblem::Included:
        if (argument == QLatin1StringView("id")) {
            fail(PhosphorIpc::ErrorCode::NotSupported,
                 QStringLiteral("The preset is a part of the shell, so it cannot be removed."));
        } else {
            refuseArgument(argument,
                           argument == QLatin1StringView("name")
                               ? QStringLiteral("A preset of the shell has this name. Choose another name.")
                               : QStringLiteral("The preset in the file has the name of a preset of the shell. Change "
                                                "\"name\" in the file."));
        }
        return;
    case PresetProblem::NameTaken:
        fail(ShellErrorCode::AlreadyExists,
             QStringLiteral("A saved preset has this name. Set replace to true to replace it."));
        return;
    case PresetProblem::FileExists:
        fail(ShellErrorCode::AlreadyExists, QStringLiteral("The file exists. Set replace to true to write over it."));
        return;
    case PresetProblem::NotValid:
        refuseArgument(argument, error.message);
        return;
    case PresetProblem::NotSaved:
        fail(PhosphorIpc::ErrorCode::WriteFailed, error.message);
        return;
    }
}

QJsonObject AppearanceControlTarget::savePreset(const QString& name, bool replace)
{
    if (appearanceBlocks()) {
        return {};
    }
    const auto id = context().library->storePreset(name, true, true, replace);
    if (!id) {
        failPreset(id.error(), QStringLiteral("name"));
        return {};
    }
    return {{QStringLiteral("id"), *id}};
}

void AppearanceControlTarget::removePreset(const QString& id)
{
    if (appearanceBlocks()) {
        return;
    }
    if (const auto removed = context().library->deletePreset(id); !removed) {
        failPreset(removed.error(), QStringLiteral("id"));
    }
}

bool AppearanceControlTarget::acceptPath(const QString& path)
{
    if (QDir::isAbsolutePath(path)) {
        return true;
    }
    refuseArgument(QStringLiteral("path"), QStringLiteral("The path must be absolute."));
    return false;
}

void AppearanceControlTarget::exportPreset(const QString& id, const QString& path, bool replace)
{
    if (!acceptPath(path)) {
        return;
    }
    if (const auto written = context().library->writePresetFile(id, path, replace); !written) {
        failPreset(written.error(), QStringLiteral("path"));
    }
}

QJsonObject AppearanceControlTarget::importPreset(const QString& path, bool replace)
{
    if (appearanceBlocks() || !acceptPath(path)) {
        return {};
    }
    const auto id = context().library->addPresetFile(path, replace);
    if (!id) {
        failPreset(id.error(), QStringLiteral("path"));
        return {};
    }
    return {{QStringLiteral("id"), *id}};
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

void AppearanceControlTarget::setWallpaper(const QString& path, const QString& output, const QString& fit)
{
    if (appearanceBlocks() || !acceptPath(path) || !acceptOutput(output)
        || !acceptArgument(QLatin1StringView("setWallpaper"), QLatin1StringView("fit"), fit)) {
        return;
    }
    // The library sets the wallpaper as Appearance does, with the colors of
    // the image, so a shell that follows the wallpaper takes them.
    using PhosphorShellPicker::WallpaperError;
    using PhosphorShellPicker::WallpaperProblem;
    context().library->chooseWallpaper(
        path, output, fit, [reply = deferReply()](std::expected<void, WallpaperError> done) mutable {
            if (done) {
                reply.finish();
                return;
            }
            switch (done.error().problem) {
            case WallpaperProblem::NotAnImage:
                reply.fail(QString::fromLatin1(PhosphorIpc::ErrorCode::InvalidArg), done.error().message,
                           {{QString::fromLatin1(PhosphorIpc::ErrorDetail::Argument), QStringLiteral("path")}});
                return;
            case WallpaperProblem::Replaced:
                reply.fail(QString::fromLatin1(PhosphorIpc::ErrorCode::Canceled), done.error().message);
                return;
            case WallpaperProblem::NotSaved:
                reply.fail(QString::fromLatin1(PhosphorIpc::ErrorCode::WriteFailed), done.error().message);
                return;
            }
        });
}

void AppearanceControlTarget::clearWallpaper(const QString& output)
{
    if (appearanceBlocks() || !acceptOutput(output)) {
        return;
    }
    QStringList outputs;
    const QList<QScreen*> screens = context().screens->screens();
    for (const QScreen* screen : screens) {
        outputs.append(screen->name());
    }
    expectSaved(context().library->clearWallpaper(output, outputs));
}

QJsonArray AppearanceControlTarget::wallpapers()
{
    // The images on the disk can be others than at the last look.
    context().library->rescan();
    return knownWallpapers();
}

QJsonArray AppearanceControlTarget::knownWallpapers() const
{
    const QVariantMap assigned = context().appearance->savedValues().value(QStringLiteral("wallpapers")).toMap();
    const auto pathOf = [](const QVariant& wallpaper) {
        return wallpaper.toMap().value(QStringLiteral("path")).toString();
    };
    QMap<QString, QStringList> shown;
    const QList<QScreen*> screens = context().screens->screens();
    for (const QScreen* screen : screens) {
        // The wallpaper of all the monitors has no name.
        const QString path = pathOf(assigned.value(screen->name(), assigned.value(QString())));
        if (!path.isEmpty()) {
            shown[path].append(screen->name());
        }
    }
    QJsonArray result;
    const auto append = [&result](const QString& path, const QStringList& outputs) {
        result.append(QJsonObject{{QStringLiteral("path"), path},
                                  {QStringLiteral("outputs"), QJsonArray::fromStringList(outputs)}});
    };
    const QVariantList offered = context().library->wallpapers();
    for (const QVariant& wallpaper : offered) {
        const QString path = pathOf(wallpaper);
        append(path, shown.take(path));
    }
    // An image that is gone, or that the list has under another path.
    for (const auto& [path, outputs] : std::as_const(shown).asKeyValueRange()) {
        append(path, outputs);
    }
    return result;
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

void AppearanceControlTarget::resetBarLayout()
{
    if (!appearanceBlocks()) {
        expectSaved(context().appearance->resetBarLayout());
    }
}

} // namespace PhosphorShellApp
