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

#include <functional>
#include <optional>

namespace PhosphorShellLauncher {
class AppsProvider;
}

namespace PhosphorShellApp {

class AppStarter;
class DesktopItems;

/// Opens the icons of the desktop. Each start gets the values and the activation token of AppStarter. An app link that
/// the user did not allow starts nothing. `monitor` is the one on which the user asked, for a question.
class DesktopOpener : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopOpener)

public:
    /// The entries are those of `items`, and the terminals those of `apps`. All three must live longer.
    DesktopOpener(AppStarter& starter, const DesktopItems& items, const PhosphorShellLauncher::AppsProvider& apps,
                  QObject* parent = nullptr);

    /// Opens each entry with the default app of its type, or all with the app `appId` (`FileOpenApp::id`). The names
    /// are the exact bytes. The trash opens in the file manager.
    Q_INVOKABLE void open(const QByteArrayList& fileNames, const QString& appId = {}, const QString& monitor = {});
    /// Starts an action of an app link (`AppLinkAction::id`), with the same question as open().
    Q_INVOKABLE void startAction(const QByteArray& fileName, const QString& action, const QString& monitor = {});
    /// Shows an entry in the file manager, or the file at the end of a link.
    Q_INVOKABLE void showInFolder(const QByteArray& fileName);
    Q_INVOKABLE void showOriginal(const QByteArray& fileName);
    /// Opens the desktop folder itself in the file manager, also when it is the home folder.
    Q_INVOKABLE void openFolder();
    /// Starts the shell program of the user in a terminal, in this folder icon or in the desktop folder. When no
    /// terminal is set up, it starts the first installed one there, with no command.
    Q_INVOKABLE void openTerminal(const QByteArray& folderName = {});

    [[nodiscard]] static PhosphorServiceFiles::FileOpener::Error errorOf(PhosphorShellLauncher::StartError error);

    /// Lists the apps that open all of these entries. appsListed() comes later with the id.
    quint64 listApps(const QByteArrayList& fileNames);
    /// Reads an app link for its menu. linkRead() comes later with the id.
    quint64 readLink(const QByteArray& fileName);
    /// The default app of this type. defaultAppEnded() comes later with the id.
    quint64 setDefaultApp(const QString& mimeType, const QString& appId);

    /// The app links of the desktop folder, for the approvals.
    [[nodiscard]] PhosphorServiceFiles::AppLinks& links();
    /// Gives failed() for the entries of `fileNames` that listApps() could not read.
    void tellFailure(const QByteArrayList& fileNames, const PhosphorServiceFiles::FileOpenResult& result);
    void tellLinkFailure(const PhosphorServiceFiles::AppLinkResult& result);

Q_SIGNALS:
    /// The user has not allowed this app. `action` is empty for the app itself. `isStoreUsable` is false when the list
    /// of the allowed apps cannot be used.
    void approvalNeeded(const QByteArray& fileName, const QString& action, const QString& monitor, bool isStoreUsable);
    /// No installed app opens the types of these entries of one open(). Each one has its `mimeType`.
    void appNeeded(const QList<PhosphorServiceFiles::FileOpenFailure>& entries, const QString& monitor);
    /// Some of the entries did not open. Those that need a question are not in it.
    /// `count` is how many entries the user opened.
    void failed(const QList<PhosphorServiceFiles::FileOpenFailure>& failures, qsizetype count);
    /// A folder did not open in the file manager. `failure.fileName` is its path.
    void folderFailed(const PhosphorServiceFiles::FileOpenFailure& failure);
    /// No terminal opened. `failure.appName` is the program that did not start. `folder` is the folder icon, safe to
    /// show, and empty for the desktop folder.
    void terminalFailed(const PhosphorServiceFiles::FileOpenFailure& failure, const QString& folder);
    void appsListed(const PhosphorServiceFiles::FileOpenResult& result);
    void defaultAppEnded(const PhosphorServiceFiles::FileOpenResult& result);
    void linkRead(const PhosphorServiceFiles::AppLinkResult& result);

private:
    /// Calls `start` with a token, or tells that these files are gone when the desktop has another folder by then.
    void withToken(const QByteArrayList& fileNames, std::function<void(const QString& token)> start);
    void takeOpened(const PhosphorServiceFiles::FileOpenResult& result);
    void takeFolder(const PhosphorServiceFiles::FileOpenResult& result);
    void takeTerminal(quint64 number, std::optional<PhosphorShellLauncher::StartError> error);
    void takeShown(const PhosphorServiceFiles::FileOpenResult& result);
    void takeLinkResult(const PhosphorServiceFiles::AppLinkResult& result);

    AppStarter& m_starter;
    const PhosphorShellLauncher::AppsProvider& m_apps;
    PhosphorServiceFiles::AppLinks m_links;
    PhosphorServiceFiles::FileOpener m_opener;
    /// The opens and the starts of an action that did not end.
    struct Open
    {
        QByteArrayList fileNames;
        QString monitor;
        QString action = {};
        /// The desktop folder of that time. The same name in another one is another file.
        QString folder = {};
    };
    QHash<quint64, Open> m_opens;
    QHash<quint64, Open> m_launches;
    /// A start of openTerminal() that is not over.
    struct TerminalStart
    {
        QString program;
        /// The path, and the name of the folder icon.
        QString path;
        QString folder;
        /// It is an installed terminal, and no command in the one that is set up.
        bool isInstalledOne = false;
    };
    QHash<quint64, TerminalStart> m_terminals;

    /// False when there is none.
    bool startInstalledTerminal(const TerminalStart& last);
};

} // namespace PhosphorShellApp
