// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

namespace PhosphorShellApp {

class DesktopItems;
class DesktopNewLinks;
class DesktopSettings;
class DesktopTasks;

/// What the launcher must know about the desktop: if it shows icons, and which apps have a link on it. It also adds and
/// removes these links. Each id is that of the launcher, with no ".desktop" at its end.
class DesktopLauncherApps : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopLauncherApps)
    /// False while the user hides the icons, and while the folder cannot be read.
    Q_PROPERTY(bool hasDesktop READ hasDesktop NOTIFY hasDesktopChanged)
    Q_PROPERTY(QStringList apps READ apps NOTIFY appsChanged)

public:
    /// All of them must live longer.
    DesktopLauncherApps(const DesktopItems& items, const DesktopSettings& settings, DesktopNewLinks& newLinks,
                        DesktopTasks& tasks, QObject* parent = nullptr);

    [[nodiscard]] bool hasDesktop() const;
    [[nodiscard]] QStringList apps() const;

    Q_INVOKABLE void add(const QString& appId);
    /// Moves each link to the app to the trash, as one step for the undo. `monitor` is for a question.
    Q_INVOKABLE void remove(const QString& appId, const QString& monitor);

Q_SIGNALS:
    void hasDesktopChanged();
    void appsChanged();

private:
    void update();

    const DesktopItems& m_items;
    const DesktopSettings& m_settings;
    DesktopNewLinks& m_newLinks;
    DesktopTasks& m_tasks;
    bool m_hasDesktop = false;
    QStringList m_apps;
};

} // namespace PhosphorShellApp
