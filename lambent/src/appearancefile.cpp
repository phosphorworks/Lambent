// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "AppearanceFile.h"

#include "NotificationController.h"
#include "ipc/ShellScene.h"

#include <PhosphorFsLoader/SettingsFile.h>
#include <PhosphorShell/ShellEngine.h>
#include <PhosphorTheme/AppearanceStore.h>

namespace PhosphorShellApp {

void followAppearanceFile(PhosphorTheme::AppearanceStore& store, const ShellScene& scene,
                          PhosphorShell::ShellEngine& engine, NotificationController& notifications)
{
    const auto syncHold = [&store, &scene] {
        store.setFileHeld(scene.isLocked() || scene.lockInUse());
    };
    QObject::connect(&scene, &ShellScene::lockedChanged, &store, syncHold);
    QObject::connect(&scene, &ShellScene::lockInUseChanged, &store, syncHold);
    syncHold();
    // Queued: at the end of a hold, the store can tell a mistake before it takes the change that needs a reload.
    QObject::connect(
        &store, &PhosphorTheme::AppearanceStore::fileMistake, &engine,
        [&engine, &notifications](const QString& message) {
            runAfterReload(engine, [&notifications, message] {
                notifications.send(PhosphorFsLoader::settingsFileMessageTitle(), message);
            });
        },
        Qt::QueuedConnection);
    // The last step: it also tells a mistake that is in the file now.
    store.followFile();
}

} // namespace PhosphorShellApp
