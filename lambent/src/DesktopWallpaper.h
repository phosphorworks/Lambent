// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QString>

namespace PhosphorShellPicker {
class AppearanceLibrary;
struct WallpaperError;
}

namespace PhosphorTheme {
class AppearanceStore;
}

namespace PhosphorShellApp {

class DesktopItems;
class DesktopTasks;

/// Makes a picture of the desktop the wallpaper, as the wallpaper page does. A card tells why it did not work.
class DesktopWallpaper : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopWallpaper)

public:
    /// Both must live longer.
    DesktopWallpaper(const DesktopItems& items, DesktopTasks& tasks, QObject* parent = nullptr);

    /// Without this call, set() does nothing.
    void connectTo(PhosphorShellPicker::AppearanceLibrary& library, const PhosphorTheme::AppearanceStore& store);

    /// Sets it for this monitor, or for all when they have one wallpaper now. The fit stays.
    Q_INVOKABLE void set(const QByteArray& fileName, const QString& monitor);

private:
    void showProblem(const QString& label, const PhosphorShellPicker::WallpaperError& error);

    const DesktopItems& m_items;
    DesktopTasks& m_tasks;
    QPointer<PhosphorShellPicker::AppearanceLibrary> m_library;
    QPointer<const PhosphorTheme::AppearanceStore> m_store;
};

} // namespace PhosphorShellApp
