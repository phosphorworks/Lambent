// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "NotificationController.h"
#include "ipc/ShellScene.h"

#include <PhosphorFsLoader/SettingsFile.h>
#include <PhosphorShell/ShellEngine.h>

#include <QObject>

namespace PhosphorShellApp {

/// Makes @p settings follow the edits of the user in its file, and sends a notification for each save with a mistake.
///
/// @p settings is an AppearanceStore, a NotificationRulesModel, an AppearanceTemplateFanout or a ConfigFile: each has
/// followFile(), setFileHeld() and the signal fileMistake(). While the session is locked, or while @p scene still uses
/// its lock, it does not take the file. The change and the message come after that. A save can also make @p engine load
/// the scene again, and the message then comes after the reload. Call this one time, when the scene can show a
/// notification and tells whether the session is locked. The other objects must live until the event loop ends.
template<typename Settings>
void followSettingsFile(Settings& settings, const ShellScene& scene, PhosphorShell::ShellEngine& engine,
                        NotificationController& notifications)
{
    const auto syncHold = [&settings, &scene] {
        settings.setFileHeld(scene.isLocked() || scene.lockInUse());
    };
    QObject::connect(&scene, &ShellScene::lockedChanged, &settings, syncHold);
    QObject::connect(&scene, &ShellScene::lockInUseChanged, &settings, syncHold);
    syncHold();
    // Queued: at the end of a hold, a mistake can come before the change that needs a reload.
    QObject::connect(
        &settings, &Settings::fileMistake, &engine,
        [&engine, &notifications](const QString& message) {
            runAfterReload(engine, [&notifications, message] {
                notifications.send(PhosphorFsLoader::settingsFileMessageTitle(), message);
            });
        },
        Qt::QueuedConnection);
    // The last step: it also tells a mistake that is in the file now.
    settings.followFile();
}

} // namespace PhosphorShellApp
