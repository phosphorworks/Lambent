// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopEntryApps.h"

#include "DesktopItems.h"
#include "DesktopOpener.h"

#include <PhosphorShellLauncher/AppsProvider.h>

#include <algorithm>

namespace PhosphorShellApp {

using PhosphorServiceFiles::AppLinkAction;
using PhosphorServiceFiles::AppLinkResult;
using PhosphorServiceFiles::AppLinks;
using PhosphorServiceFiles::DesktopFolderModel;
using PhosphorServiceFiles::EntryKind;
using PhosphorServiceFiles::FileOpenApp;
using PhosphorServiceFiles::FileOpenResult;
using PhosphorShellLauncher::AppsProvider;
using PhosphorShellLauncher::DesktopEntry;

DesktopEntryApps::DesktopEntryApps(DesktopOpener& opener, const DesktopItems& items, const AppsProvider& apps,
                                   QObject* parent)
    : QObject(parent)
    , m_opener(opener)
    , m_items(items)
    , m_installed(apps)
{
    connect(&opener, &DesktopOpener::appsListed, this, &DesktopEntryApps::takeApps);
    connect(&opener, &DesktopOpener::linkRead, this, &DesktopEntryApps::takeLink);
}

QVariantList DesktopEntryApps::apps() const
{
    return m_apps;
}

QVariantList DesktopEntryApps::actions() const
{
    return m_actions;
}

QString DesktopEntryApps::appId() const
{
    return m_appId;
}

bool DesktopEntryApps::look(const QByteArray& fileName)
{
    Q_EMIT looking();
    m_apps.clear();
    m_actions.clear();
    m_appId.clear();
    m_appsCall = 0;
    m_linkCall = 0;
    const DesktopFolderModel& files = m_items.files();
    const QModelIndex index = files.index(files.rowOf(fileName));
    const auto kind = index.data(DesktopFolderModel::KindRole).value<EntryKind>();
    if (!index.isValid() || kind == EntryKind::Folder) {
        Q_EMIT changed();
        return false;
    }
    if (kind != EntryKind::AppLink) {
        m_appsCall = m_opener.listApps({fileName});
        Q_EMIT changed();
        return true;
    }
    const QStringList ids = index.data(DesktopFolderModel::AppIdsRole).toStringList();
    const QList<DesktopEntry> entries = m_installed.entries();
    for (QString id : ids) {
        // The launcher names an app with no suffix.
        if (id.endsWith(QLatin1StringView(".desktop"))) {
            id.chop(8);
        }
        if (std::ranges::contains(entries, id, &DesktopEntry::id)) {
            m_appId = id;
            break;
        }
    }
    m_linkCall = m_opener.readLink(fileName);
    Q_EMIT changed();
    return true;
}

void DesktopEntryApps::takeApps(const FileOpenResult& result)
{
    if (result.id != m_appsCall) {
        return;
    }
    m_appsCall = 0;
    for (const FileOpenApp& app : result.apps) {
        m_apps.append(QVariant::fromValue(app));
    }
    Q_EMIT changed();
    Q_EMIT ready();
}

void DesktopEntryApps::takeLink(const AppLinkResult& result)
{
    if (result.id != m_linkCall) {
        return;
    }
    m_linkCall = 0;
    for (const AppLinkAction& action : result.info.actions) {
        // Nothing can start one with a command that breaks the rules. Another error can go away.
        if (action.error != AppLinks::Error::InvalidCommand) {
            m_actions.append(QVariant::fromValue(action));
        }
    }
    Q_EMIT changed();
    Q_EMIT ready();
}

} // namespace PhosphorShellApp
