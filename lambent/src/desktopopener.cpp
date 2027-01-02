// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopOpener.h"

#include "AppStarter.h"
#include "DesktopItems.h"

#include <QLoggingCategory>

#include <utility>

namespace {
Q_LOGGING_CATEGORY(lcDesktopOpen, "phosphorshell.desktop.open")
} // namespace

namespace PhosphorShellApp {

using PhosphorServiceFiles::AppLinkResult;
using PhosphorServiceFiles::AppLinks;
using PhosphorServiceFiles::DesktopFolderModel;
using PhosphorServiceFiles::FileOpener;
using PhosphorServiceFiles::FileOpenFailure;
using PhosphorServiceFiles::FileOpenResult;

DesktopOpener::DesktopOpener(AppStarter& starter, const DesktopItems& items, QObject* parent)
    : QObject(parent)
    , m_starter(starter)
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

void DesktopOpener::takeOpened(const FileOpenResult& result)
{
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
