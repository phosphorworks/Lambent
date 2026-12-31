// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "notificationspage.h"

#include "installedapps.h"
#include "lambentsettings.h"

#include <utility>

namespace Lambent::ControlModule {

using PhosphorControl::ConfigEntry;
using PhosphorShellApp::BellSound;
using PhosphorShellNotifications::NotificationRulesModel;

NotificationsPageController::NotificationsPageController(const QString& id, LambentSettings& settings,
                                                         const QList<ConfigEntry>& entries, NotificationRules* rules,
                                                         QObject* parent)
    : LambentPageController(id, settings, entries, parent)
    , m_settings(settings)
    , m_rules(rules)
    , m_apps(new InstalledApps(this))
{
    connect(m_apps, &InstalledApps::changed, this, &NotificationsPageController::refreshApps);
    connect(rules->model(), &NotificationRulesModel::countChanged, this, &NotificationsPageController::refreshApps);
}

NotificationRules* NotificationsPageController::rules() const
{
    return m_rules;
}

QVariantList NotificationsPageController::otherApps() const
{
    return m_otherApps;
}

void NotificationsPageController::loadApps()
{
    m_apps->load();
}

void NotificationsPageController::addRule(const QString& id)
{
    m_rules->model()->addRule(id, m_apps->row(id).value(QStringLiteral("text")).toString());
}

void NotificationsPageController::setSoundFile(const QUrl& file)
{
    if (file.isLocalFile()) {
        m_settings.setValue(SettingsGroup::Bell, QStringLiteral("soundPath"), file.toLocalFile());
    }
}

bool NotificationsPageController::isSoundFile(const QString& path) const
{
    // With no folder of a theme, the result is the file itself or nothing.
    return path.trimmed().isEmpty() || !BellSound::resolve(path, {}).isEmpty();
}

void NotificationsPageController::playSound()
{
    const QString path = values()->value(QStringLiteral("bellSoundPath")).toString();
    m_sound.play(BellSound::resolve(path, BellSound::themeFolders()));
}

void NotificationsPageController::refreshApps()
{
    const NotificationRulesModel& rules = *m_rules->model();
    QVariantList others;
    if (rules.rowCount() < NotificationRulesModel::kMaxRules) {
        for (const QString& app : m_apps->ids()) {
            // The library cuts a longer ID, and the rule would never match.
            if (app.size() <= NotificationRulesModel::kMaxNameLength && !rules.hasRule(app)) {
                others.append(m_apps->row(app));
            }
        }
    }
    if (others != m_otherApps) {
        m_otherApps = std::move(others);
        Q_EMIT otherAppsChanged();
    }
}

} // namespace Lambent::ControlModule
