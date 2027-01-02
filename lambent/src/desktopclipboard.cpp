// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopClipboard.h"

#include "DesktopTasks.h"

#include <PhosphorServiceClipboard/ClipboardFormats.h>

#include <QFile>
#include <QLoggingCategory>

namespace {
Q_LOGGING_CATEGORY(lcDesktopClipboard, "phosphorshell.desktop.clipboard")
} // namespace

namespace PhosphorShellApp {

using FileTaskValues::Transfer;
using PhosphorServiceClipboard::ClipboardFormats;
using PhosphorServiceFiles::FileClipboard;
using PhosphorServiceFiles::FilePaste;
using PhosphorServiceFiles::FilePasteError;

DesktopClipboard::DesktopClipboard(PhosphorServiceFiles::FileActions& actions, DesktopTasks& tasks, QObject* parent)
    : QObject(parent)
    , m_actions(actions)
    , m_tasks(tasks)
{
    m_files.setActions(&actions);
}

void DesktopClipboard::connectTo(ClipboardFormats& session)
{
    connect(&session, &ClipboardFormats::contentsChanged, &m_files, &FileClipboard::setContents);
    connect(&m_files, &FileClipboard::offered, &session, [&session](const QVariantMap& contents, bool isUpdate) {
        // A content that another program put there in the meantime stays.
        const bool isDone = isUpdate ? session.replaceOwn(contents) : session.write(contents);
        if (!isDone && !isUpdate) {
            qCWarning(lcDesktopClipboard, "the clipboard did not take the files");
        }
    });
    connect(this, &DesktopClipboard::textOffered, &session, [&session](const QVariantMap& contents) {
        if (!session.write(contents)) {
            qCWarning(lcDesktopClipboard, "the clipboard did not take the paths");
        }
    });
    session.setFormats(FileClipboard::formats());
}

FileClipboard* DesktopClipboard::files()
{
    return &m_files;
}

void DesktopClipboard::copyPaths(const QByteArrayList& names)
{
    if (names.isEmpty()) {
        return;
    }
    const QByteArray folder = QFile::encodeName(m_actions.folder()) + '/';
    QByteArrayList paths;
    for (const QByteArray& name : names) {
        paths.append(folder + name);
    }
    const QByteArray text = paths.join('\n');
    Q_EMIT textOffered({{QStringLiteral("text/plain;charset=utf-8"), text}, {QStringLiteral("text/plain"), text}});
}

void DesktopClipboard::paste(const QString& monitor)
{
    const FilePaste paste = m_files.paste();
    if (paste.error != FilePasteError::NoError) {
        qCDebug(lcDesktopClipboard) << "nothing to paste:" << paste.error;
    }
    if (paste.id == 0) {
        return;
    }
    m_tasks.follow(paste.id,
                   {.kind = paste.isMove ? Transfer::Kind::MoveHere : Transfer::Kind::CopyHere,
                    .entries = paste.entries,
                    .monitor = monitor});
}

void DesktopClipboard::pasteInto(const QByteArray& folder, const QString& folderId, const QString& monitor)
{
    // The paste ends the cut, and a second try needs the ids.
    const QByteArrayList cutNames = m_files.cutNames();
    const QStringList cutIds = m_files.cutIds();
    const FilePaste paste = m_files.pasteInto(folder, folderId);
    if (paste.error != FilePasteError::NoError) {
        qCDebug(lcDesktopClipboard) << "nothing to paste:" << paste.error;
    }
    if (paste.id == 0) {
        return;
    }
    // A name of the desktop has no slash, and files of another place come with their paths.
    const bool isPaths = paste.entries.value(0).startsWith('/');
    Transfer transfer{.kind = isPaths ? Transfer::Kind::CopyPathsInto : Transfer::Kind::CopyInto,
                      .entries = paste.entries,
                      .monitor = monitor,
                      .folder = folder,
                      .folderId = folderId};
    if (paste.isMove) {
        transfer.kind = isPaths ? Transfer::Kind::MovePathsInto : Transfer::Kind::MoveInto;
        for (const QByteArray& name : isPaths ? QByteArrayList() : paste.entries) {
            transfer.fileIds.append(cutIds.value(cutNames.indexOf(name)));
        }
    }
    m_tasks.follow(paste.id, transfer);
}

} // namespace PhosphorShellApp
