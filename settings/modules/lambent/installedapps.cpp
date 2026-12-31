// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "installedapps.h"

#include <PhosphorShellLauncher/AppStripModel.h>
#include <PhosphorShellLauncher/AppsProvider.h>

#include <QStandardPaths>

#include <limits>
#include <utility>

namespace Lambent::ControlModule {

using PhosphorShellLauncher::AppsProvider;
using PhosphorShellLauncher::AppStripModel;

namespace {

/// The app has its desktop file, but is not in the list of the apps, for example on another desktop only.
[[nodiscard]] bool hidesItself(const QString& appId)
{
    const QString file =
        QStandardPaths::locate(QStandardPaths::ApplicationsLocation, appId + QLatin1String(".desktop"));
    if (file.isEmpty()) {
        return false;
    }
    const auto app = PhosphorShellLauncher::DesktopEntry::parse(file, QString());
    // The user removes an app with "Hidden".
    return app && !app->hidden;
}

} // namespace

InstalledApps::InstalledApps(QObject* parent)
    : QObject(parent)
    , m_strip(new AppStripModel(this))
{
    m_strip->setIncludeSeparators(false);
}

InstalledApps::~InstalledApps() = default;

void InstalledApps::load()
{
    if (m_provider) {
        return;
    }
    // The empty query gives each app, in the order of the names.
    m_provider = new AppsProvider(this);
    m_provider->setListOnEmptyQuery(true);
    m_provider->setMaximumResults(std::numeric_limits<int>::max());
    m_strip->setAppsProvider(m_provider);
    connect(m_provider, &AppsProvider::entriesChanged, this, &InstalledApps::takeApps);
}

void InstalledApps::takeApps()
{
    m_ids.clear();
    for (const auto& app : m_provider->results()) {
        m_ids.append(app.id);
    }
    m_strip->setPinnedIds(m_named + m_ids);
    QSet<QString> names;
    m_sharedNames.clear();
    for (const QString& id : std::as_const(m_ids)) {
        const QString name = m_strip->appById(id).value(QStringLiteral("name")).toString();
        if (names.contains(name)) {
            m_sharedNames.insert(name);
        }
        names.insert(name);
    }
    Q_EMIT changed();
}

void InstalledApps::setNamed(const QStringList& ids)
{
    m_named = ids;
    m_strip->setPinnedIds(m_named + m_ids);
}

const QStringList& InstalledApps::ids() const
{
    return m_ids;
}

QVariantMap InstalledApps::row(const QString& id) const
{
    const QVariantMap app = m_strip->appById(id);
    const QString name = app.value(QStringLiteral("name")).toString();
    const QString text = m_sharedNames.contains(name)
        ? QStringLiteral("%1 (%2)").arg(name, app.value(QStringLiteral("id")).toString())
        : name;
    return {{QStringLiteral("id"), id},
            {QStringLiteral("text"), text},
            {QStringLiteral("icon"), app.value(QStringLiteral("iconName"))}};
}

QString InstalledApps::appOf(const QString& id) const
{
    return m_strip->appById(id).value(QStringLiteral("id")).toString();
}

bool InstalledApps::isInstalled(const QString& id) const
{
    const QString app = appOf(id);
    return m_ids.isEmpty() || m_ids.contains(app) || hidesItself(app);
}

} // namespace Lambent::ControlModule
