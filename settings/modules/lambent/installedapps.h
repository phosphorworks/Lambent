// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantMap>

namespace PhosphorShellLauncher {
class AppsProvider;
class AppStripModel;
}

namespace Lambent::ControlModule {

/// The apps that the shell can start, with their names and icons.
class InstalledApps final : public QObject
{
    Q_OBJECT

public:
    explicit InstalledApps(QObject* parent = nullptr);
    ~InstalledApps() override;

    /// Reads the installed apps and follows them. A page calls it when it opens, so that a closed page reads no files.
    void load();
    /// The IDs in a settings file, which can name an app that is not installed. They get a row too.
    void setNamed(const QStringList& ids);

    /// The installed apps in the order of their names. It is empty until load() gave them.
    [[nodiscard]] const QStringList& ids() const;
    /// { id, text, icon }. The ID is @p id. When two installed apps have the same name, the text has the ID too.
    [[nodiscard]] QVariantMap row(const QString& id) const;
    /// The app that the shell finds for @p id, which can have only the last part of its ID.
    [[nodiscard]] QString appOf(const QString& id) const;
    /// True until load() gave the apps, so that no row tells a wrong thing.
    [[nodiscard]] bool isInstalled(const QString& id) const;

Q_SIGNALS:
    /// Other apps are installed now.
    void changed();

private:
    void takeApps();

    /// It is null until load().
    PhosphorShellLauncher::AppsProvider* m_provider = nullptr;
    /// The model of the dock. It has the rule for the app of an ID, the name and the icon.
    PhosphorShellLauncher::AppStripModel* m_strip;
    QStringList m_named;
    QStringList m_ids;
    /// The names that more than one installed app has.
    QSet<QString> m_sharedNames;
};

} // namespace Lambent::ControlModule
