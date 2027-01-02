// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopParts.h"

#include "DesktopSettings.h"

#include <PhosphorShellDesktop/MonitorIconsModel.h>
#include <PhosphorShellLauncher/AppsProvider.h>

#include <QLoggingCategory>
#include <QQmlContext>

#include <algorithm>

namespace {
Q_LOGGING_CATEGORY(lcDesktopParts, "phosphorshell.desktop")
} // namespace

namespace PhosphorShellApp {

using PhosphorServiceFiles::DesktopFolderModel;
using PhosphorServiceFiles::FileActionError;
using PhosphorServiceFiles::FileActionResult;
using PhosphorServiceFiles::FileActions;
using PhosphorShellDesktop::DesktopMonitor;
using PhosphorShellDesktop::DesktopPlaces;
using PhosphorShellDesktop::IconSelection;
using PhosphorShellDesktop::MonitorIconsModel;

DesktopParts::DesktopParts(DesktopSettings& settings, AppStarter& starter,
                           const PhosphorShellLauncher::AppsProvider& apps, const QString& stateFolder)
    : items(settings, stateFolder + QStringLiteral("/allowed-apps.json"))
    , opener(starter, items, apps)
    , entryApps(opener, items, apps)
    , tasks(actions, items)
    , clipboard(actions, tasks)
    , newFiles(actions, places, tasks)
    , wallpaper(items, tasks)
    , approvals(opener, items, dialogs)
    , appChoice(opener, items, dialogs)
    , trash(actions, dialogs, tasks)
    , properties(items, opener, dialogs, trash)
    , newLinks(opener, apps, dialogs, places, tasks)
    , drops(actions, items, places, tasks)
    , launcherApps(items, settings, newLinks, tasks)
{
    const DesktopFolderModel& files = items.files();
    actions.setFolder(files.folder());
    QObject::connect(&files, &DesktopFolderModel::folderChanged, &actions, [this, &files] {
        actions.setFolder(files.folder());
        // The same names in another folder are other files.
        approvals.forget();
        appChoice.forget();
        newFiles.forget();
        newLinks.forget();
        drops.forget();
        dialogs.closeAll();
    });

    // A link counts for an app only while the app is installed.
    QObject::connect(&apps, &PhosphorShellLauncher::AppsProvider::entriesChanged, &items, &DesktopItems::refresh);

    const auto applySettings = [this, &settings] {
        places.setArrangeAutomatically(settings.arrangeAutomatically());
        places.setAlignToGrid(settings.alignToGrid());
        places.setLocked(settings.lockPlaces());
    };
    applySettings();
    QObject::connect(&settings, &DesktopSettings::changed, &places, applySettings);
    QObject::connect(&monitors, &DesktopMonitors::changed, &places, [this] {
        places.setMonitors(monitors.list());
    });
    QObject::connect(&items, &DesktopItems::stateChanged, &places, [this] {
        places.setEntriesComplete(items.isComplete());
    });
    places.setEntriesComplete(items.isComplete());
    places.setStateFile(stateFolder + QStringLiteral("/desktop-places.json"));
    places.setSource(&items);
    selection.setPlaces(&places);

    QObject::connect(&opener, &DesktopOpener::failed, &tasks, &DesktopTasks::showOpen);
    QObject::connect(&opener, &DesktopOpener::folderFailed, &tasks, &DesktopTasks::showFolder);
    QObject::connect(&opener, &DesktopOpener::terminalFailed, &tasks, &DesktopTasks::showTerminal);
    QObject::connect(&appChoice, &DesktopAppChoice::defaultAppNotSaved, &tasks, &DesktopTasks::showDefaultApp);
    QObject::connect(&approvals, &DesktopApprovals::approvalStays, &tasks, &DesktopTasks::showLaunching);

    QObject::connect(&tasks, &DesktopTasks::trashMissing, &dialogs,
                     [this](const QStringList& labels, bool isFolder, const QString& monitor) {
                         dialogs.show(DesktopDialogs::Kind::NoTrash, monitor,
                                      {{QStringLiteral("label"), labels.constFirst()},
                                       {QStringLiteral("isFolder"), isFolder},
                                       {QStringLiteral("count"), labels.size()}});
                     });
    QObject::connect(&tasks, &DesktopTasks::placedBeside, &places,
                     [this](const QByteArrayList& names, const QByteArrayList& originals) {
                         placeBeside(names, originals);
                     });
    QObject::connect(&drops, &DesktopDrops::placedBeside, &places,
                     [this](const QByteArrayList& names, const QByteArrayList& originals) {
                         placeBeside(names, originals);
                     });
    // As each new folder, it gets the field for its name.
    QObject::connect(&drops, &DesktopDrops::filled, &newFiles, &DesktopNewFiles::made);
    QObject::connect(&newFiles, &DesktopNewFiles::nameWishesDropped, &drops, &DesktopDrops::dropNameWishes);
    QObject::connect(&selection, &IconSelection::renameStarted, &newFiles, &DesktopNewFiles::dropNameWishes);

    // Each renamed file keeps its place, also after an undo, and also when its scene is gone.
    QObject::connect(&actions, &FileActions::finished, &places, [this](const FileActionResult& result) {
        if (result.error != FileActionError::NoError && result.error != FileActionError::Canceled) {
            qCWarning(lcDesktopParts) << result.action << "failed:" << result.reason;
        }
        const QByteArrayList names = result.fileNames.isEmpty() ? QByteArrayList{result.fileName} : result.fileNames;
        const qsizetype count = std::min({names.size(), result.oldNames.size(), result.fileIds.size()});
        for (qsizetype i = 0; i < count; ++i) {
            if (!names[i].isEmpty() && names[i] != result.oldNames[i]) {
                places.rename(result.oldNames[i], names[i], result.fileIds[i]);
            }
        }
    });
}

void DesktopParts::placeBeside(const QByteArrayList& names, const QByteArrayList& originals)
{
    const QList<DesktopMonitor> shown = monitors.list();
    for (qsizetype i = 0; i < names.size(); ++i) {
        const QByteArray& original = originals[std::min(i, originals.size() - 1)];
        for (const DesktopMonitor& monitor : shown) {
            const MonitorIconsModel* const icons = places.iconsOn(monitor.name);
            const QModelIndex index = icons->index(icons->rowOf(original));
            if (index.isValid()) {
                places.expect(names[i], monitor.name, index.data(MonitorIconsModel::ColumnRole).toDouble(),
                              index.data(MonitorIconsModel::RowRole).toDouble());
                break;
            }
        }
    }
}

void DesktopParts::attach(QQmlContext& context)
{
    context.setContextProperty(QStringLiteral("DesktopFiles"), &items);
    context.setContextProperty(QStringLiteral("DesktopGrids"), &monitors);
    context.setContextProperty(QStringLiteral("DesktopIconPlaces"), &places);
    context.setContextProperty(QStringLiteral("DesktopSelection"), &selection);
    context.setContextProperty(QStringLiteral("DesktopFileActions"), &actions);
    context.setContextProperty(QStringLiteral("DesktopFileOpener"), &opener);
    context.setContextProperty(QStringLiteral("DesktopFileTasks"), &tasks);
    context.setContextProperty(QStringLiteral("DesktopClipboard"), &clipboard);
    context.setContextProperty(QStringLiteral("DesktopNewFiles"), &newFiles);
    context.setContextProperty(QStringLiteral("DesktopEntryApps"), &entryApps);
    context.setContextProperty(QStringLiteral("DesktopWallpaper"), &wallpaper);
    context.setContextProperty(QStringLiteral("DesktopDialogs"), &dialogs);
    context.setContextProperty(QStringLiteral("DesktopApprovals"), &approvals);
    context.setContextProperty(QStringLiteral("DesktopAppChoice"), &appChoice);
    context.setContextProperty(QStringLiteral("DesktopTrash"), &trash);
    context.setContextProperty(QStringLiteral("DesktopProperties"), &properties);
    context.setContextProperty(QStringLiteral("DesktopNewLinks"), &newLinks);
    context.setContextProperty(QStringLiteral("DesktopDrops"), &drops);
    context.setContextProperty(QStringLiteral("DesktopLauncherApps"), &launcherApps);
}

} // namespace PhosphorShellApp
