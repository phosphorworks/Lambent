// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorServiceFiles/FileClipboard.h>

#include <QByteArrayList>
#include <QObject>
#include <QVariantMap>

namespace PhosphorServiceClipboard {
class ClipboardFormats;
}

namespace PhosphorShellApp {

class DesktopTasks;

/// Cut, copy and paste of the desktop. The rules are those of FileClipboard. This class gives each paste to the card
/// of the copies and moves, and connects the clipboard of the session.
class DesktopClipboard : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopClipboard)
    /// For `canPaste`, the cut files, `cut()` and `copy()`.
    Q_PROPERTY(PhosphorServiceFiles::FileClipboard* files READ files CONSTANT)

public:
    /// Both must live longer.
    DesktopClipboard(PhosphorServiceFiles::FileActions& actions, DesktopTasks& tasks, QObject* parent = nullptr);

    /// Without this call, nothing comes from the session, and nothing goes to it.
    void connectTo(PhosphorServiceClipboard::ClipboardFormats& session);

    [[nodiscard]] PhosphorServiceFiles::FileClipboard* files();

    /// Pastes onto the desktop. A question shows on this monitor.
    Q_INVOKABLE void paste(const QString& monitor);
    /// Pastes into a folder icon. The id is its role `fileId`.
    Q_INVOKABLE void pasteInto(const QByteArray& folder, const QString& folderId, const QString& monitor);
    /// Copies the full paths as text, one on each line.
    Q_INVOKABLE void copyPaths(const QByteArrayList& names);

Q_SIGNALS:
    /// The clipboard of the session must get this text.
    void textOffered(const QVariantMap& contents);

private:
    const PhosphorServiceFiles::FileActions& m_actions;
    DesktopTasks& m_tasks;
    PhosphorServiceFiles::FileClipboard m_files;
};

} // namespace PhosphorShellApp
