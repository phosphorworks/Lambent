// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopOpener.h"

#include "AppStarter.h"
#include "DesktopItems.h"

#include <PhosphorServiceFiles/FileName.h>
#include <PhosphorShellLauncher/AppsProvider.h>

#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>

#include <algorithm>
#include <functional>
#include <utility>

namespace {
using PhosphorServiceFiles::AppLinks;
using PhosphorServiceFiles::FileOpener;
using PhosphorShellLauncher::StartError;

Q_LOGGING_CATEGORY(lcDesktopOpen, "phosphorshell.desktop.open")

/// The path as one word of an `Exec` line.
QString execWord(const QString& path)
{
    QString word;
    for (const QChar c : path) {
        if (c == u'"' || c == u'`' || c == u'$' || c == u'\\') {
            word += u'\\';
        } else if (c == u'%') {
            word += u'%';
        }
        word += c;
    }
    return u'"' + word + u'"';
}

FileOpener::Error linkErrorOf(AppLinks::Error error)
{
    switch (error) {
    case AppLinks::Error::FileMissing:
        return FileOpener::Error::FileMissing;
    case AppLinks::Error::ProgramMissing:
        return FileOpener::Error::ProgramMissing;
    case AppLinks::Error::NoTerminal:
        return FileOpener::Error::NoTerminal;
    case AppLinks::Error::NoPermission:
        return FileOpener::Error::NoPermission;
    case AppLinks::Error::FolderUnusable:
        return FileOpener::Error::FolderUnusable;
    default:
        return FileOpener::Error::OtherError;
    }
}
} // namespace

namespace PhosphorShellApp {

using PhosphorServiceFiles::AppLinkResult;
using PhosphorServiceFiles::AppLinks;
using PhosphorServiceFiles::DesktopFolderModel;
using PhosphorServiceFiles::displayText;
using PhosphorServiceFiles::FileOpener;
using PhosphorServiceFiles::FileOpenFailure;
using PhosphorServiceFiles::FileOpenResult;
using PhosphorShellLauncher::AppsProvider;
using PhosphorShellLauncher::DesktopEntry;
using PhosphorShellLauncher::StartError;

FileOpener::Error DesktopOpener::errorOf(StartError error)
{
    switch (error) {
    case StartError::ProgramMissing:
        return FileOpener::Error::ProgramMissing;
    case StartError::NoTerminal:
        return FileOpener::Error::NoTerminal;
    case StartError::WorkingFolderMissing:
        return FileOpener::Error::FolderUnusable;
    case StartError::OtherError:
        break;
    }
    return FileOpener::Error::OtherError;
}

DesktopOpener::DesktopOpener(AppStarter& starter, const DesktopItems& items, const AppsProvider& apps, QObject* parent)
    : QObject(parent)
    , m_starter(starter)
    , m_apps(apps)
{
    const DesktopFolderModel& files = items.files();
    const auto prepare = [&](auto& target) {
        target.setFolder(files.folder());
        target.setApprovalStore(files.approvalStore());
        target.setTerminalCommand(starter.options().terminalCommand);
        target.setRemovedVariables(starter.options().removedVariables);
    };
    prepare(m_links);
    prepare(m_opener);
    connect(&files, &DesktopFolderModel::folderChanged, this, [this, &files] {
        m_links.setFolder(files.folder());
        m_opener.setFolder(files.folder());
    });
    connect(&m_opener, &FileOpener::finished, this, &DesktopOpener::takeOpened);
    connect(&m_links, &AppLinks::finished, this, &DesktopOpener::takeLinkResult);
    connect(&starter, &AppStarter::ended, this, &DesktopOpener::takeTerminal);
}

void DesktopOpener::withToken(const QByteArrayList& fileNames, std::function<void(const QString& token)> start)
{
    m_starter.requestToken({}).then(
        this, [this, fileNames, folder = m_opener.folder(), start = std::move(start)](const QString& token) {
            if (m_opener.folder() == folder) {
                start(token);
                return;
            }
            // The same names in another folder are other files.
            QList<FileOpenFailure> failures;
            for (const QByteArray& name : fileNames) {
                failures.append(
                    FileOpenFailure{name, FileOpener::Error::FileMissing, QStringLiteral("another desktop folder")});
            }
            Q_EMIT failed(failures, failures.size());
        });
}

void DesktopOpener::open(const QByteArrayList& fileNames, const QString& appId, const QString& monitor)
{
    QByteArrayList files = fileNames;
    if (files.removeAll(DesktopItems::kTrashName) > 0) {
        m_starter.requestToken({}).then(this, [this](const QString& token) {
            m_opener.openAddress(QStringLiteral("trash:///"), QStringLiteral("inode/directory"), token);
        });
    }
    if (files.isEmpty()) {
        return;
    }
    withToken(files, [this, files, appId, monitor](const QString& token) {
        m_opens.insert(m_opener.open(files, appId, token), {files, monitor, {}, m_opener.folder()});
    });
}

void DesktopOpener::startAction(const QByteArray& fileName, const QString& action, const QString& monitor)
{
    withToken({fileName}, [this, fileName, action, monitor](const QString& token) {
        m_launches.insert(m_links.launch(fileName, action, token), {{fileName}, monitor, action, m_links.folder()});
    });
}

void DesktopOpener::showInFolder(const QByteArray& fileName)
{
    withToken({fileName}, [this, fileName](const QString& token) {
        m_opener.showInFolder(fileName, token);
    });
}

void DesktopOpener::showOriginal(const QByteArray& fileName)
{
    withToken({fileName}, [this, fileName](const QString& token) {
        m_opener.showOriginal(fileName, token);
    });
}

quint64 DesktopOpener::listApps(const QByteArrayList& fileNames)
{
    return m_opener.listApps(fileNames);
}

quint64 DesktopOpener::readLink(const QByteArray& fileName)
{
    return m_links.inspect(fileName);
}

quint64 DesktopOpener::setDefaultApp(const QString& mimeType, const QString& appId)
{
    return m_opener.setDefaultApp(mimeType, appId);
}

AppLinks& DesktopOpener::links()
{
    return m_links;
}

void DesktopOpener::tellFailure(const QByteArrayList& fileNames, const FileOpenResult& result)
{
    qCWarning(lcDesktopOpen) << "cannot list the apps for" << fileNames << ":" << result.reason;
    QList<FileOpenFailure> failures = result.failures;
    if (failures.isEmpty()) {
        // No entry had its turn, for example because the folder is away.
        for (const QByteArray& name : fileNames) {
            failures.append(FileOpenFailure{name, result.error, result.reason});
        }
    }
    Q_EMIT failed(failures, fileNames.size());
}

void DesktopOpener::tellLinkFailure(const AppLinkResult& result)
{
    qCWarning(lcDesktopOpen) << "cannot start the app link" << result.fileName << ":" << result.reason;
    Q_EMIT failed({FileOpenFailure{result.fileName, linkErrorOf(result.error), result.reason}}, 1);
}

void DesktopOpener::openFolder()
{
    m_starter.requestToken({}).then(this, [this](const QString& token) {
        m_opener.openFolder(token);
    });
}

void DesktopOpener::openTerminal(const QByteArray& folderName)
{
    const QString folder = QFile::decodeName(folderName);
    if (QFile::encodeName(folder) != folderName) {
        // The launcher takes only text, and this name is none.
        Q_EMIT terminalFailed(FileOpenFailure{folderName, FileOpener::Error::OtherError, {}},
                              displayText(QString::fromUtf8(folderName)));
        return;
    }
    QString program = qEnvironmentVariable("SHELL");
    if (!program.startsWith(u'/')) {
        program = QStringLiteral("/bin/sh");
    }
    DesktopEntry entry;
    entry.name = QFileInfo(program).fileName();
    entry.exec = execWord(program);
    entry.path = m_opener.folder();
    if (!folderName.isEmpty()) {
        entry.path += u'/' + folder;
    }
    entry.terminal = true;
    m_terminals[m_starter.start(entry)] = {.program = entry.name, .path = entry.path, .folder = displayText(folder)};
}

bool DesktopOpener::startInstalledTerminal(const TerminalStart& last)
{
    const QList<DesktopEntry> terminals = m_apps.entriesOf(QStringLiteral("TerminalEmulator"));
    // One that runs in a terminal itself cannot start, and one that starts over D-Bus gets no folder.
    const auto usable = std::ranges::find_if(terminals, [](const DesktopEntry& entry) {
        return !entry.terminal && !entry.exec.isEmpty();
    });
    if (usable == terminals.cend()) {
        return false;
    }
    DesktopEntry entry = *usable;
    entry.path = last.path;
    m_terminals[m_starter.start(entry)] = {.program = entry.name,
                                           .path = last.path,
                                           .folder = last.folder,
                                           .isInstalledOne = true};
    return true;
}

void DesktopOpener::takeTerminal(quint64 number, std::optional<StartError> error)
{
    const auto found = m_terminals.constFind(number);
    if (found == m_terminals.cend()) {
        return;
    }
    const TerminalStart start = *found;
    m_terminals.erase(found);
    if (!error || (*error == StartError::NoTerminal && !start.isInstalledOne && startInstalledTerminal(start))) {
        return;
    }
    // AppStarter wrote the reason to the log.
    Q_EMIT terminalFailed(
        FileOpenFailure{QFile::encodeName(start.path), errorOf(*error), {}, displayText(start.program)}, start.folder);
}

void DesktopOpener::takeFolder(const FileOpenResult& result)
{
    if (result.error == FileOpener::Error::NoError) {
        return;
    }
    qCWarning(lcDesktopOpen) << "cannot open the folder:" << result.reason;
    Q_EMIT folderFailed(result.failures.isEmpty()
                            ? FileOpenFailure{QFile::encodeName(m_opener.folder()), result.error, result.reason}
                            : result.failures.first());
}

void DesktopOpener::takeShown(const FileOpenResult& result)
{
    // The failure of a folder has a path, and the one of the entry has its name.
    if (result.failures.isEmpty() || result.failures.constFirst().fileName.startsWith('/')) {
        takeFolder(result);
        return;
    }
    qCWarning(lcDesktopOpen) << "cannot show" << result.failures.constFirst().fileName << ":" << result.reason;
    Q_EMIT failed(result.failures, 1);
}

void DesktopOpener::takeOpened(const FileOpenResult& result)
{
    if (result.operation == FileOpener::Operation::ListApps) {
        Q_EMIT appsListed(result);
        return;
    }
    if (result.operation == FileOpener::Operation::ShowInFolder) {
        takeShown(result);
        return;
    }
    if (result.operation == FileOpener::Operation::OpenFolder) {
        takeFolder(result);
        return;
    }
    if (result.operation == FileOpener::Operation::OpenAddress && result.error != FileOpener::Error::NoError) {
        qCWarning(lcDesktopOpen) << "cannot open the trash:" << result.reason;
        FileOpenFailure failure = result.failures.value(0);
        failure.fileName = DesktopItems::kTrashName;
        // With no file manager, there is no other app to ask for.
        failure.error = result.error == FileOpener::Error::NoApp ? FileOpener::Error::OtherError : result.error;
        Q_EMIT failed({failure}, 1);
    }
    if (result.operation == FileOpener::Operation::SetDefaultApp) {
        if (result.error != FileOpener::Error::NoError) {
            qCWarning(lcDesktopOpen) << "cannot change the default app of" << result.mimeType << ":" << result.reason;
        }
        Q_EMIT defaultAppEnded(result);
    }
    if (result.operation != FileOpener::Operation::Open) {
        return;
    }
    const auto [files, monitor, action, folder] = m_opens.take(result.id);
    QList<FileOpenFailure> failures = result.failures;
    if (failures.isEmpty() && result.error != FileOpener::Error::NoError) {
        // No entry had its turn, for example because the folder is away.
        for (const QByteArray& file : files) {
            failures.append(FileOpenFailure{file, result.error, result.reason});
        }
    }
    QList<FileOpenFailure> shown;
    QList<FileOpenFailure> withNoApp;
    for (FileOpenFailure failure : std::as_const(failures)) {
        const bool isQuestion = failure.error == FileOpener::Error::NotAllowed
            || failure.error == FileOpener::Error::StoreUnusable || failure.error == FileOpener::Error::NoApp;
        if (isQuestion && folder != m_opener.folder()) {
            failure.error = FileOpener::Error::FileMissing;
        }
        if (failure.error == FileOpener::Error::NotAllowed || failure.error == FileOpener::Error::StoreUnusable) {
            Q_EMIT approvalNeeded(failure.fileName, {}, monitor, failure.error == FileOpener::Error::NotAllowed);
            continue;
        }
        if (failure.error == FileOpener::Error::NoApp) {
            withNoApp.append(failure);
            continue;
        }
        qCWarning(lcDesktopOpen) << "cannot open" << failure.fileName << ":" << failure.reason;
        shown.append(failure);
    }
    if (!withNoApp.isEmpty()) {
        Q_EMIT appNeeded(withNoApp, monitor);
    }
    if (!shown.isEmpty()) {
        Q_EMIT failed(shown, files.size());
    }
}

void DesktopOpener::takeLinkResult(const AppLinkResult& result)
{
    if (result.operation == AppLinks::Operation::Inspect) {
        Q_EMIT linkRead(result);
        return;
    }
    if (result.operation != AppLinks::Operation::Launch) {
        return;
    }
    const Open start = m_launches.take(result.id);
    switch (result.error) {
    case AppLinks::Error::NoError:
        return;
    case AppLinks::Error::NotAllowed:
    case AppLinks::Error::StoreUnusable:
        if (start.folder != m_links.folder()) {
            Q_EMIT failed({FileOpenFailure{result.fileName, FileOpener::Error::FileMissing, result.reason}}, 1);
            return;
        }
        Q_EMIT approvalNeeded(result.fileName, start.action, start.monitor,
                              result.error == AppLinks::Error::NotAllowed);
        return;
    default:
        tellLinkFailure(result);
    }
}

} // namespace PhosphorShellApp
