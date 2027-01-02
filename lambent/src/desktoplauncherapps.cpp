// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopLauncherApps.h"

#include "DesktopItems.h"
#include "DesktopNewLinks.h"
#include "DesktopSettings.h"
#include "DesktopTasks.h"

#include <utility>

namespace {
constexpr QLatin1StringView kSuffix(".desktop");
} // namespace

namespace PhosphorShellApp {

using PhosphorServiceFiles::DesktopFolderModel;

DesktopLauncherApps::DesktopLauncherApps(const DesktopItems& items, const DesktopSettings& settings,
                                         DesktopNewLinks& newLinks, DesktopTasks& tasks, QObject* parent)
    : QObject(parent)
    , m_items(items)
    , m_settings(settings)
    , m_newLinks(newLinks)
    , m_tasks(tasks)
{
    connect(&items, &DesktopItems::stateChanged, this, &DesktopLauncherApps::update);
    connect(&items.files(), &DesktopFolderModel::appIdsChanged, this, &DesktopLauncherApps::update);
    connect(&settings, &DesktopSettings::changed, this, &DesktopLauncherApps::update);
    update();
}

bool DesktopLauncherApps::hasDesktop() const
{
    return m_hasDesktop;
}

QStringList DesktopLauncherApps::apps() const
{
    return m_apps;
}

void DesktopLauncherApps::update()
{
    QStringList apps = m_items.files().appIds();
    for (QString& id : apps) {
        // Only one: an app can have the file "a.desktop.desktop".
        if (id.endsWith(kSuffix)) {
            id.chop(kSuffix.size());
        }
    }
    if (m_apps != apps) {
        m_apps = std::move(apps);
        Q_EMIT appsChanged();
    }
    const bool hasDesktop = m_items.isComplete() && m_settings.iconsShown();
    if (m_hasDesktop != hasDesktop) {
        m_hasDesktop = hasDesktop;
        Q_EMIT hasDesktopChanged();
    }
}

void DesktopLauncherApps::add(const QString& appId)
{
    m_newLinks.addAppNow(appId);
}

void DesktopLauncherApps::remove(const QString& appId, const QString& monitor)
{
    m_tasks.moveAppLinksToTrash(appId + kSuffix, monitor);
}

} // namespace PhosphorShellApp
