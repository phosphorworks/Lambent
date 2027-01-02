// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopClipboard.h"

#include "DesktopTasks.h"

#include <PhosphorServiceClipboard/ClipboardFormats.h>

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
    session.setFormats(FileClipboard::formats());
}

FileClipboard* DesktopClipboard::files()
{
    return &m_files;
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

} // namespace PhosphorShellApp
