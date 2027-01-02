// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QVariantList>

namespace PhosphorServiceFiles {
struct AppLinkResult;
struct FileOpenResult;
}

namespace PhosphorShellLauncher {
class AppsProvider;
}

namespace PhosphorShellApp {

class DesktopItems;
class DesktopOpener;

/// What the menu of one icon must know about apps: those that open a file, or the actions of an app link and its place
/// in the launcher. The answer comes a moment later, because another thread reads the disk.
class DesktopEntryApps : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopEntryApps)
    /// The apps for the file (`FileOpenApp`), the default one first.
    Q_PROPERTY(QVariantList apps READ apps NOTIFY changed)
    /// The actions of the app link that can start (`AppLinkAction`).
    Q_PROPERTY(QVariantList actions READ actions NOTIFY changed)
    /// The installed app of the link, as the launcher names it. Empty when the launcher does not have it.
    Q_PROPERTY(QString appId READ appId NOTIFY changed)

public:
    /// All of them must live longer.
    DesktopEntryApps(DesktopOpener& opener, const DesktopItems& items, const PhosphorShellLauncher::AppsProvider& apps,
                     QObject* parent = nullptr);

    [[nodiscard]] QVariantList apps() const;
    [[nodiscard]] QVariantList actions() const;
    [[nodiscard]] QString appId() const;

    /// Forgets the last entry and looks at this one. True when ready() comes later. An entry with nothing to look up,
    /// such as a folder or the trash, gives false.
    Q_INVOKABLE bool look(const QByteArray& fileName = {});

Q_SIGNALS:
    /// A new look begins, so the answer to the one before it does not come.
    void looking();
    void changed();
    /// The look at the newest entry has ended.
    void ready();

private:
    void takeApps(const PhosphorServiceFiles::FileOpenResult& result);
    void takeLink(const PhosphorServiceFiles::AppLinkResult& result);

    DesktopOpener& m_opener;
    const DesktopItems& m_items;
    const PhosphorShellLauncher::AppsProvider& m_installed;
    /// The newest call of `m_opener`, or 0.
    quint64 m_appsCall = 0;
    quint64 m_linkCall = 0;
    QVariantList m_apps;
    QVariantList m_actions;
    QString m_appId;
};

} // namespace PhosphorShellApp
