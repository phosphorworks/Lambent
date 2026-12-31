// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "lambentpages.h"
#include "notificationrules.h"

namespace Lambent::ControlModule {

/// The page "Notifications".
class NotificationsPageController final : public LambentPageController
{
    Q_OBJECT
    /// The rules of the apps. They are a staging domain of their own, which the page has beside its settings.
    Q_PROPERTY(Lambent::ControlModule::NotificationRules* rules READ rules CONSTANT)

public:
    NotificationsPageController(const QString& id, LambentSettings& settings,
                                const QList<PhosphorControl::ConfigEntry>& entries, NotificationRules* rules,
                                QObject* parent = nullptr);

    [[nodiscard]] NotificationRules* rules() const;

private:
    NotificationRules* m_rules;
};

} // namespace Lambent::ControlModule
