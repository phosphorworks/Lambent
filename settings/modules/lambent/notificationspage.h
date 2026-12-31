// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "BellSound.h"
#include "lambentpages.h"
#include "notificationrules.h"

#include <QUrl>
#include <QVariantList>

namespace Lambent::ControlModule {

/// The page "Notifications".
class NotificationsPageController final : public LambentPageController
{
    Q_OBJECT
    /// The rules of the apps. They are a staging domain of their own, which the page has beside its settings.
    Q_PROPERTY(Lambent::ControlModule::NotificationRules* rules READ rules CONSTANT)
    /// The apps that can get a rule, in the order of their names, each { id, text, icon }. It is empty until loadApps()
    /// gave the apps, and when the file can have no more rules.
    Q_PROPERTY(QVariantList otherApps READ otherApps NOTIFY otherAppsChanged)

public:
    NotificationsPageController(const QString& id, LambentSettings& settings,
                                const QList<PhosphorControl::ConfigEntry>& entries, NotificationRules* rules,
                                QObject* parent = nullptr);

    [[nodiscard]] NotificationRules* rules() const;
    [[nodiscard]] QVariantList otherApps() const;
    /// Reads the installed apps and follows them. The page calls it, so that a closed page reads no files.
    Q_INVOKABLE void loadApps();
    /// Adds a rule for an app of the list. It changes nothing until the user selects something else in its row.
    Q_INVOKABLE void addRule(const QString& id);
    /// Takes the file that the user selected. The bell plays only a file of the computer.
    Q_INVOKABLE void setSoundFile(const QUrl& file);
    /// The bell can play @p path. It also takes the empty one, which stands for the sound of the theme.
    Q_INVOKABLE [[nodiscard]] bool isSoundFile(const QString& path) const;
    /// Plays the sound that the bell has with the settings of the page.
    Q_INVOKABLE void playSound();

Q_SIGNALS:
    void otherAppsChanged();

private:
    void refreshApps();

    LambentSettings& m_settings;
    NotificationRules* m_rules;
    InstalledApps* m_apps;
    QVariantList m_otherApps;
    PhosphorShellApp::BellSound m_sound;
};

} // namespace Lambent::ControlModule
