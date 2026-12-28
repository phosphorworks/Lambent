// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/ShellIpcTarget.h"

#include <QStringList>
#include <QVariant>

#include <QJsonArray>
#include <QJsonObject>

namespace PhosphorShellPicker {
struct PresetError;
}

namespace PhosphorShellApp {

/// `appearance` of the shell socket: the commands that change the appearance.
///
/// `get` and the event `changed` give the appearance that other programs
/// follow, which AppearanceIpcTarget publishes. The appearance socket has
/// those two and nothing else. `settings` and the event `settingsChanged` give
/// each saved setting, without an open preview.
///
/// While Appearance is open (`panels.show appearance`), each function that sets
/// something fails. apply() saves the preview of the user and closes
/// Appearance, and discard() closes it with what was saved.
class AppearanceControlTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit AppearanceControlTarget(const ShellIpcContext& context);
    Q_INVOKABLE QJsonObject get() const;
    Q_INVOKABLE QJsonObject settings() const;
    Q_INVOKABLE QVariant setting(const QString& key);
    /// Writes one plain setting of the appearance store. A setting that has
    /// more steps has a function of its own.
    Q_INVOKABLE void set(const QString& key, const QVariant& value);
    Q_INVOKABLE void setPalette(const QString& name);
    Q_INVOKABLE void setColorMode(const QString& mode);
    Q_INVOKABLE QJsonObject toggleColorMode();
    /// Answers when the library has read the image.
    Q_INVOKABLE void setWallpaper(const QString& path, const QString& output = {},
                                  const QString& fit = QStringLiteral("fill"));
    Q_INVOKABLE void clearWallpaper(const QString& output = {});
    Q_INVOKABLE QJsonArray wallpapers();
    Q_INVOKABLE QJsonArray presets();
    Q_INVOKABLE void applyPreset(const QString& id);
    Q_INVOKABLE QJsonObject savePreset(const QString& name, bool replace = false);
    Q_INVOKABLE void removePreset(const QString& id);
    Q_INVOKABLE void exportPreset(const QString& id, const QString& path, bool replace = false);
    Q_INVOKABLE QJsonObject importPreset(const QString& path, bool replace = false);
    Q_INVOKABLE void moveWidget(const QString& id, const QString& region, int index);
    Q_INVOKABLE void resetBarLayout();
    Q_INVOKABLE void apply();
    Q_INVOKABLE void discard();

    /// The keys that set() writes, sorted.
    [[nodiscard]] static QStringList plainKeys();
    /// The keys that settings() gives, sorted: each setting that the user chooses.
    [[nodiscard]] static QStringList readableKeys();

Q_SIGNALS:
    /// On the wire, the event of the same name carries `appearance`.
    void changed(const QJsonObject& appearance);
    /// On the wire, the event of the same name carries `keys`.
    void settingsChanged(const QStringList& keys);
    void presetsChanged(const QJsonObject& state);
    void wallpapersChanged(const QJsonObject& state);

private:
    /// The presets and the images that the library has in memory.
    [[nodiscard]] QJsonArray knownPresets() const;
    [[nodiscard]] QJsonArray knownWallpapers() const;
    /// Tells the settings that differ from those of the last event. The changes that come together are one event.
    void scheduleSettingsEvent();
    /// True for an absolute path. The shell does not know the working directory of the caller. False: the error is
    /// sent.
    bool acceptPath(const QString& path);
    /// Sends the error of the library. @p argument names the one that is wrong when the library refuses a value.
    void failPreset(const PhosphorShellPicker::PresetError& error, const QString& argument);

    /// The settings of the last event.
    QJsonObject m_sentSettings;
    bool m_isEventScheduled = false;
};

} // namespace PhosphorShellApp
