// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "SettingsPages.h"

#include "AppStarter.h"

#include <PhosphorShellLauncher/AppsProvider.h>

#include <algorithm>

namespace PhosphorShellApp {

using PhosphorShellLauncher::AppsProvider;
using PhosphorShellLauncher::DesktopEntry;
using PhosphorShellLauncher::StartError;

SettingsPages::SettingsPages(AppStarter& starter, const AppsProvider& apps, QObject* parent)
    : QObject(parent)
    , m_starter(starter)
    , m_apps(apps)
{
    connect(&apps, &AppsProvider::entriesChanged, this, &SettingsPages::updateAvailable);
    connect(&starter, &AppStarter::ended, this, &SettingsPages::takeEnd);
    updateAvailable();
}

bool SettingsPages::isAvailable() const
{
    return m_isAvailable;
}

void SettingsPages::openDisplays()
{
    open(QStringLiteral("outputs"));
}

void SettingsPages::openAppearance()
{
    open(QStringLiteral("appearance"));
}

std::optional<DesktopEntry> SettingsPages::facet() const
{
    const QList<DesktopEntry> entries = m_apps.entries();
    const auto facet = std::ranges::find(entries, QStringLiteral("org.phosphor_works.Facet"), &DesktopEntry::id);
    // An app that starts only over D-Bus gets no arguments.
    return facet != entries.cend() && !facet->exec.isEmpty() ? std::optional(*facet) : std::nullopt;
}

void SettingsPages::updateAvailable()
{
    const bool isAvailable = facet().has_value();
    if (isAvailable != m_isAvailable) {
        m_isAvailable = isAvailable;
        Q_EMIT availableChanged();
    }
}

void SettingsPages::open(const QString& page)
{
    // No signal tells a new command, so look at each start.
    std::optional<DesktopEntry> entry = facet();
    if (!entry) {
        return;
    }
    entry->exec += QLatin1String(" --module phosphor --page ") + page;
    m_starts.insert(m_starter.start(*entry), entry->name);
}

void SettingsPages::takeEnd(quint64 number, std::optional<StartError> error)
{
    const QString name = m_starts.take(number);
    if (error && !name.isEmpty()) {
        Q_EMIT startFailed(name, *error);
    }
}

} // namespace PhosphorShellApp
