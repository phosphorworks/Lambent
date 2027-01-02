// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopWallpaper.h"

#include "DesktopItems.h"
#include "DesktopTasks.h"

#include <PhosphorShellPicker/AppearanceLibrary.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QLoggingCategory>

#include <expected>

namespace {
Q_LOGGING_CATEGORY(lcDesktopWallpaper, "phosphorshell.desktop.wallpaper")
} // namespace

namespace PhosphorShellApp {

using PhosphorServiceFiles::DesktopFolderModel;
using PhosphorShellPicker::AppearanceLibrary;
using PhosphorShellPicker::WallpaperError;
using PhosphorShellPicker::WallpaperProblem;
using PhosphorTheme::AppearanceStore;

DesktopWallpaper::DesktopWallpaper(const DesktopItems& items, DesktopTasks& tasks, QObject* parent)
    : QObject(parent)
    , m_items(items)
    , m_tasks(tasks)
{
}

void DesktopWallpaper::connectTo(AppearanceLibrary& library, const AppearanceStore& store)
{
    m_library = &library;
    m_store = &store;
}

void DesktopWallpaper::set(const QByteArray& fileName, const QString& monitor)
{
    const DesktopFolderModel& files = m_items.files();
    const QModelIndex index = files.index(files.rowOf(fileName));
    if (!m_library || !m_store || !index.isValid()) {
        return;
    }
    const QString label = index.data(DesktopFolderModel::LabelRole).toString();
    const QString path = index.data(DesktopFolderModel::PathRole).toString();
    if (path.isEmpty()) {
        // The settings hold text, and this name is none. The picture is there.
        m_tasks.showWallpaper(label, {.problem = WallpaperProblem::NotAnImage, .message = {}});
        return;
    }
    // The wallpaper of all the monitors has no name.
    const QVariantMap assigned = m_store->values().value(QStringLiteral("wallpapers")).toMap();
    const bool isForAll = assigned.isEmpty() || (assigned.size() == 1 && assigned.contains(QString()));
    const QVariantMap before = assigned.value(monitor, assigned.value(QString())).toMap();
    const QString fit = before.value(QStringLiteral("fit"), QStringLiteral("fill")).toString();
    m_library->chooseWallpaper(path, isForAll ? QString() : monitor, fit,
                               [guard = QPointer(this), label](const std::expected<void, WallpaperError>& done) {
                                   if (guard && !done) {
                                       guard->showProblem(label, done.error());
                                   }
                               });
}

void DesktopWallpaper::showProblem(const QString& label, const WallpaperError& error)
{
    // Another wallpaper came first, so the user sees that one.
    if (error.problem == WallpaperProblem::Replaced) {
        return;
    }
    qCWarning(lcDesktopWallpaper) << "cannot set the wallpaper:" << error.message;
    m_tasks.showWallpaper(label, error);
}

} // namespace PhosphorShellApp
