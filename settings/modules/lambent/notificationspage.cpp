// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "notificationspage.h"

namespace Lambent::ControlModule {

using PhosphorControl::ConfigEntry;

NotificationsPageController::NotificationsPageController(const QString& id, LambentSettings& settings,
                                                         const QList<ConfigEntry>& entries, NotificationRules* rules,
                                                         QObject* parent)
    : LambentPageController(id, settings, entries, parent)
    , m_rules(rules)
{
}

NotificationRules* NotificationsPageController::rules() const
{
    return m_rules;
}

} // namespace Lambent::ControlModule
