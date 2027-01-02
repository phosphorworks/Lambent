// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorShellLauncher/PreparedStart.h>
#include <PhosphorShellLauncher/DesktopEntry.h>

#include <QHash>
#include <QObject>
#include <QString>

#include <optional>

namespace PhosphorShellLauncher {
class AppsProvider;
}

namespace PhosphorShellApp {

class AppStarter;

/// The pages of Facet that the desktop opens. This is the one place with their addresses. Each call starts Facet with
/// the address, also when its window is open, because the second start gives the address to that window.
class SettingsPages : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(SettingsPages)
    /// Facet is installed. Without it, a call does nothing.
    Q_PROPERTY(bool available READ isAvailable NOTIFY availableChanged)

public:
    /// Both must live longer.
    SettingsPages(AppStarter& starter, const PhosphorShellLauncher::AppsProvider& apps, QObject* parent = nullptr);

    [[nodiscard]] bool isAvailable() const;

    Q_INVOKABLE void openDisplays();
    Q_INVOKABLE void openAppearance();

Q_SIGNALS:
    void availableChanged();
    void startFailed(const QString& appName, PhosphorShellLauncher::StartError error);

private:
    [[nodiscard]] std::optional<PhosphorShellLauncher::DesktopEntry> facet() const;
    void updateAvailable();
    void open(const QString& page);
    void takeEnd(quint64 number, std::optional<PhosphorShellLauncher::StartError> error);

    AppStarter& m_starter;
    const PhosphorShellLauncher::AppsProvider& m_apps;
    bool m_isAvailable = false;
    /// The starts that are not over, with the name of the app.
    QHash<quint64, QString> m_starts;
};

} // namespace PhosphorShellApp
