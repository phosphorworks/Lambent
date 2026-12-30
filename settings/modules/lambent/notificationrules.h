// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <PhosphorControl/StagingDomain.h>
#include <PhosphorShellNotifications/NotificationRulesModel.h>

#include <QList>
#include <QString>

namespace PhosphorControl {
class Notice;
}

namespace Lambent::ControlModule {

class FileNotice;

/// notification-rules.json: what the shell does with the notifications of one app. A page shows and changes `model`,
/// and Apply writes the difference to the file.
class NotificationRules final : public PhosphorControl::StagingDomain
{
    Q_OBJECT
    /// The rules with the changes of the user: addRule(), updateRule() and removeRule() change them.
    Q_PROPERTY(PhosphorShellNotifications::NotificationRulesModel* model READ model CONSTANT)

public:
    explicit NotificationRules(const QString& path, QObject* parent = nullptr);
    ~NotificationRules() override;

    [[nodiscard]] PhosphorShellNotifications::NotificationRulesModel* model();
    [[nodiscard]] PhosphorControl::Notice* notice() const;

    [[nodiscard]] bool isDirty() const override;
    [[nodiscard]] bool supportsReset() const override;

public Q_SLOTS:
    void apply() override;
    void discard() override;
    /// No rule is the default.
    void resetToDefaults() override;

private:
    struct Change
    {
        QString appId;
        QString appName = {};
        QString icon = {};
        bool removes = false;
        bool suppress = false;
        int timeout = -1;
    };

    /// What the user changed since the last look at the file.
    [[nodiscard]] QList<Change> changes() const;
    /// True when @p rules has each change.
    [[nodiscard]] static bool holds(const PhosphorShellNotifications::NotificationRulesModel& rules,
                                    const QList<Change>& changes);
    static void applyTo(PhosphorShellNotifications::NotificationRulesModel& rules, const QList<Change>& changes);
    /// Makes the draft from the rules of the file and @p changes.
    void rebuildDraft(const QList<Change>& changes);
    void onSavedChanged();
    void refreshDirty();

    PhosphorShellNotifications::NotificationRulesModel m_saved;
    PhosphorShellNotifications::NotificationRulesModel m_draft;
    /// The rules of the file at the last look.
    QVariantList m_base;
    FileNotice* m_notice;
    bool m_isBusy = false;
    bool m_wasDirty = false;
};

} // namespace Lambent::ControlModule
