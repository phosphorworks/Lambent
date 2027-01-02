// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorServiceFiles/AppLinks.h>
#include <PhosphorServiceFiles/FileOpener.h>
#include <PhosphorShellLauncher/PreparedStart.h>

#include <QByteArrayList>
#include <QHash>
#include <QObject>
#include <QString>

#include <optional>

namespace PhosphorShellLauncher {
class AppsProvider;
}

namespace PhosphorShellApp {

class AppStarter;
class DesktopItems;

/// Opens the icons of the desktop. Each start gets the values and the activation token of AppStarter. An app link that
/// the user did not allow starts nothing.
class DesktopOpener : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopOpener)

public:
    /// The entries are those of `items`, and the terminals those of `apps`. All three must live longer.
    DesktopOpener(AppStarter& starter, const DesktopItems& items, const PhosphorShellLauncher::AppsProvider& apps,
                  QObject* parent = nullptr);

    /// Opens each entry with the default app of its type. The names are the exact bytes. The trash opens in the file
    /// manager, and only the log tells when it does not.
    Q_INVOKABLE void open(const QByteArrayList& fileNames);
    /// Opens the desktop folder itself in the file manager, also when it is the home folder.
    Q_INVOKABLE void openFolder();
    /// Starts the shell program of the user in a terminal, in the desktop folder. When no terminal is set up, it starts
    /// the first installed one there, with no command.
    Q_INVOKABLE void openTerminal();

Q_SIGNALS:
    /// The user has not allowed this app. `result.info` has what the question shows.
    void approvalNeeded(const PhosphorServiceFiles::AppLinkResult& result);
    /// Some of the entries did not open. The apps that need a question are not in it.
    /// `count` is how many entries the user opened.
    void failed(const QList<PhosphorServiceFiles::FileOpenFailure>& failures, qsizetype count);
    /// The desktop folder did not open in the file manager. `failure.fileName` is its path.
    void folderFailed(const PhosphorServiceFiles::FileOpenFailure& failure);
    /// No terminal opened in the desktop folder. `failure.appName` is the program that did not start.
    void terminalFailed(const PhosphorServiceFiles::FileOpenFailure& failure);

private:
    void takeOpened(const PhosphorServiceFiles::FileOpenResult& result);
    void takeFolder(const PhosphorServiceFiles::FileOpenResult& result);
    void takeTerminal(quint64 number, std::optional<PhosphorShellLauncher::StartError> error);
    /// False when there is none.
    bool startInstalledTerminal();
    void takeInspected(const PhosphorServiceFiles::AppLinkResult& result);

    AppStarter& m_starter;
    const PhosphorShellLauncher::AppsProvider& m_apps;
    PhosphorServiceFiles::AppLinks m_links;
    PhosphorServiceFiles::FileOpener m_opener;
    /// The entries of each open that did not end.
    QHash<quint64, QByteArrayList> m_opens;
    /// A start of openTerminal() that is not over.
    struct TerminalStart
    {
        QString program;
        /// It is an installed terminal, and no command in the one that is set up.
        bool isInstalledOne = false;
    };
    QHash<quint64, TerminalStart> m_terminals;
};

} // namespace PhosphorShellApp
