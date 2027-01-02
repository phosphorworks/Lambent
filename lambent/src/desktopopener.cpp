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
#include <utility>

namespace {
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

FileOpener::Error errorOf(StartError error)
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
    connect(&m_links, &AppLinks::finished, this, &DesktopOpener::takeInspected);
    connect(&starter, &AppStarter::ended, this, &DesktopOpener::takeTerminal);
}

void DesktopOpener::open(const QByteArrayList& fileNames)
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
    m_starter.requestToken({}).then(this, [this, files](const QString& token) {
        m_opens.insert(m_opener.open(files, {}, token), files);
    });
}

void DesktopOpener::openFolder()
{
    m_starter.requestToken({}).then(this, [this](const QString& token) {
        m_opener.openFolder(token);
    });
}

void DesktopOpener::openTerminal()
{
    QString program = qEnvironmentVariable("SHELL");
    if (!program.startsWith(u'/')) {
        program = QStringLiteral("/bin/sh");
    }
    DesktopEntry entry;
    entry.name = QFileInfo(program).fileName();
    entry.exec = execWord(program);
    entry.path = m_opener.folder();
    entry.terminal = true;
    m_terminals[m_starter.start(entry)] = {.program = entry.name};
}

bool DesktopOpener::startInstalledTerminal()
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
    entry.path = m_opener.folder();
    m_terminals[m_starter.start(entry)] = {.program = entry.name, .isInstalledOne = true};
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
    if (!error || (*error == StartError::NoTerminal && !start.isInstalledOne && startInstalledTerminal())) {
        return;
    }
    // AppStarter wrote the reason to the log.
    Q_EMIT terminalFailed(
        FileOpenFailure{QFile::encodeName(m_opener.folder()), errorOf(*error), {}, displayText(start.program)});
}

void DesktopOpener::takeFolder(const FileOpenResult& result)
{
    if (result.error == FileOpener::Error::NoError) {
        return;
    }
    qCWarning(lcDesktopOpen) << "cannot open the desktop folder:" << result.reason;
    Q_EMIT folderFailed(result.failures.isEmpty()
                            ? FileOpenFailure{QFile::encodeName(m_opener.folder()), result.error, result.reason}
                            : result.failures.first());
}

void DesktopOpener::takeOpened(const FileOpenResult& result)
{
    if (result.operation == FileOpener::Operation::OpenFolder) {
        takeFolder(result);
        return;
    }
    if (result.operation == FileOpener::Operation::OpenAddress && result.error != FileOpener::Error::NoError) {
        qCWarning(lcDesktopOpen) << "cannot open the trash:" << result.reason;
    }
    if (result.operation != FileOpener::Operation::Open) {
        return;
    }
    const QByteArrayList files = m_opens.take(result.id);
    QList<FileOpenFailure> failures = result.failures;
    if (failures.isEmpty() && result.error != FileOpener::Error::NoError) {
        // No entry had its turn, for example because the folder is away.
        for (const QByteArray& file : files) {
            failures.append(FileOpenFailure{file, result.error, result.reason});
        }
    }
    QList<FileOpenFailure> shown;
    for (const FileOpenFailure& failure : std::as_const(failures)) {
        if (failure.error == FileOpener::Error::NotAllowed) {
            m_links.inspect(failure.fileName);
            continue;
        }
        qCWarning(lcDesktopOpen) << "cannot open" << failure.fileName << ":" << failure.reason;
        shown.append(failure);
    }
    if (!shown.isEmpty()) {
        Q_EMIT failed(shown, files.size());
    }
}

void DesktopOpener::takeInspected(const AppLinkResult& result)
{
    if (result.operation != AppLinks::Operation::Inspect) {
        return;
    }
    if (result.error != AppLinks::Error::NoError) {
        qCWarning(lcDesktopOpen) << "cannot read the app link" << result.fileName << ":" << result.reason;
        // The file changed between the two looks, or it cannot be read any more.
        Q_EMIT failed({FileOpenFailure{result.fileName, FileOpener::Error::OtherError, result.reason}}, 1);
        return;
    }
    Q_EMIT approvalNeeded(result);
}

} // namespace PhosphorShellApp
