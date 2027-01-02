// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QHash>
#include <QObject>
#include <QPoint>
#include <QString>
#include <QVariantMap>

namespace PhosphorServiceFiles {
struct AppLinkResult;
}
namespace PhosphorShellDesktop {
class DesktopPlaces;
}
namespace PhosphorShellLauncher {
class AppsProvider;
struct DesktopEntry;
}

namespace PhosphorShellApp {

class DesktopDialogs;
class DesktopOpener;
class DesktopTasks;

/// The new links to an app and to a location. For the menu of the desktop, it asks with a dialog, and the dialog stays
/// until the link is there. Each of these links gets its place where the user opened the menu.
class DesktopNewLinks : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopNewLinks)

public:
    /// All of them must live longer.
    DesktopNewLinks(DesktopOpener& opener, const PhosphorShellLauncher::AppsProvider& apps, DesktopDialogs& dialogs,
                    PhosphorShellDesktop::DesktopPlaces& places, DesktopTasks& tasks, QObject* parent = nullptr);

    /// The cell is on this monitor. The nearest free one counts.
    Q_INVOKABLE void askForApp(const QString& monitor, QPoint cell);
    Q_INVOKABLE void askForLocation(const QString& monitor, QPoint cell);

    /// The answers of the dialog with this number. While its link is made, another answer does nothing.
    Q_INVOKABLE void addApp(quint64 number, const QString& appId);
    Q_INVOKABLE void addLocation(quint64 number, const QString& name, const QString& address);
    /// Makes a link to the app with no dialog, in the next free place. While the link is made, another call for the app
    /// does nothing.
    void addAppNow(const QString& appId);
    /// What the user typed until now. The card of the dialog can go away and come back, for example with the lock.
    Q_INVOKABLE void keepTexts(quint64 number, const QString& name, const QString& address);
    /// The desktop has another folder now, so a link that is not made yet gets no place on it.
    void forget();

Q_SIGNALS:
    /// There is no link, and the dialog still shows. `problem` is as in LinkToLocationDialog::showProblem().
    void refused(quint64 number, const QString& problem);

private:
    struct Request
    {
        bool isApp = false;
        /// Empty after forget(), and for a link with no dialog.
        QString monitor = {};
        QPoint cell = {};
        /// The dialog, or 0.
        quint64 number = 0;
        QString label = {};
        /// Only for a link with no dialog.
        QString appId = {};
    };

    [[nodiscard]] QVariantMap appValues() const;
    [[nodiscard]] bool canAdd(quint64 number, bool isApp) const;
    /// Starts to make the link. The result is the id of the call.
    quint64 makeAppLink(const PhosphorShellLauncher::DesktopEntry& entry);
    void run(quint64 id, quint64 number, const QString& label);
    void takeResult(const PhosphorServiceFiles::AppLinkResult& result);

    DesktopOpener& m_opener;
    const PhosphorShellLauncher::AppsProvider& m_apps;
    DesktopDialogs& m_dialogs;
    PhosphorShellDesktop::DesktopPlaces& m_places;
    DesktopTasks& m_tasks;
    /// By the number of the dialog.
    QHash<quint64, Request> m_asked;
    /// The links that are not made yet, by the id of their call.
    QHash<quint64, Request> m_running;
};

} // namespace PhosphorShellApp
