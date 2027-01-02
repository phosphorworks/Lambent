// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "DesktopAppChoice.h"
#include "DesktopApprovals.h"
#include "DesktopClipboard.h"
#include "DesktopDialogs.h"
#include "DesktopDrops.h"
#include "DesktopEntryApps.h"
#include "DesktopItems.h"
#include "DesktopLauncherApps.h"
#include "DesktopMonitors.h"
#include "DesktopNewFiles.h"
#include "DesktopNewLinks.h"
#include "DesktopOpener.h"
#include "DesktopProperties.h"
#include "DesktopTasks.h"
#include "DesktopTrash.h"
#include "DesktopWallpaper.h"

#include <PhosphorServiceFiles/FileActions.h>
#include <PhosphorShellDesktop/DesktopPlaces.h>
#include <PhosphorShellDesktop/IconSelection.h>

class QQmlContext;

namespace PhosphorShellApp {

/// The parts of the desktop, each with its own job. They belong to the process, so a scene that loads again loses no
/// place, no selection, no running action and no undo step. This class only connects them.
struct DesktopParts
{
    Q_DISABLE_COPY_MOVE(DesktopParts)

    /// The places and the allowed apps are in files in `stateFolder`. `settings`, `starter` and
    /// `apps` must live longer.
    DesktopParts(DesktopSettings& settings, AppStarter& starter, const PhosphorShellLauncher::AppsProvider& apps,
                 const QString& stateFolder);

    /// Gives each part to the scene, under the name that DesktopLayer.qml uses.
    void attach(QQmlContext& context);

    DesktopItems items;
    DesktopMonitors monitors;
    PhosphorShellDesktop::DesktopPlaces places;
    PhosphorShellDesktop::IconSelection selection;
    PhosphorServiceFiles::FileActions actions;
    DesktopOpener opener;
    DesktopEntryApps entryApps;
    DesktopTasks tasks;
    DesktopClipboard clipboard;
    DesktopNewFiles newFiles;
    DesktopWallpaper wallpaper;
    DesktopDialogs dialogs;
    DesktopApprovals approvals;
    DesktopAppChoice appChoice;
    DesktopTrash trash;
    DesktopProperties properties;
    DesktopNewLinks newLinks;
    DesktopDrops drops;
    DesktopLauncherApps launcherApps;

private:
    /// As DesktopTasks::placedBeside() tells it.
    void placeBeside(const QByteArrayList& names, const QByteArrayList& originals);
};

} // namespace PhosphorShellApp
