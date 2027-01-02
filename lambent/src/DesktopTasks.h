// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "FileTaskValues.h"

#include <PhosphorServiceFiles/FileTransfer.h>

#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QVariantList>

#include <chrono>
#include <functional>
#include <vector>

namespace PhosphorShellApp {

class DesktopItems;

/// The copies and moves of the desktop that run, what failed of each action, and the questions about a name that is
/// taken. It is the one owner of the values for the card `FileTasks` and of the questions for `NameConflictDialog`.
class DesktopTasks : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopTasks)
    Q_PROPERTY(QVariantList tasks READ tasks NOTIFY tasksChanged)
    /// The oldest question with no answer, or null.
    Q_PROPERTY(QVariant conflict READ conflict NOTIFY conflictChanged)
    /// The monitor on which the user started the action of `conflict`. Empty when nobody knows it.
    Q_PROPERTY(QString conflictMonitor READ conflictMonitor NOTIFY conflictChanged)
    /// The name is taken on the desktop, and not in a folder icon.
    Q_PROPERTY(bool conflictIsOnDesktop READ conflictIsOnDesktop NOTIFY conflictChanged)
    /// The kind of the last action that the user can undo, for the menu. Empty when there is none.
    Q_PROPERTY(QString undoKind READ undoKind NOTIFY undoKindChanged)

public:
    /// Both must live longer.
    DesktopTasks(PhosphorServiceFiles::FileActions& actions, const DesktopItems& items, QObject* parent = nullptr);

    /// A shorter copy or move shows no card while it runs.
    void setShowDelay(std::chrono::milliseconds delay);

    [[nodiscard]] QVariantList tasks() const;
    [[nodiscard]] QVariant conflict() const;
    [[nodiscard]] QString conflictMonitor() const;
    [[nodiscard]] bool conflictIsOnDesktop() const;
    [[nodiscard]] QString undoKind() const;

    /// Starts a copy, a move or a new archive. The result is the id of the action.
    quint64 start(const FileTaskValues::Transfer& transfer);
    /// Copies entries of the desktop in their place. placedBeside() tells the new names.
    Q_INVOKABLE void duplicate(const QByteArrayList& names, const QString& monitor);
    /// Packs entries of the desktop into one archive beside the first one. The name is that of archiveNameOf().
    Q_INVOKABLE void pack(const QByteArrayList& names, const QStringList& fileIds, const QString& monitor);
    /// Makes a symbolic link to an entry of the desktop beside it. The name is that of linkNameOf().
    Q_INVOKABLE void makeLink(const QByteArray& name);
    /// Shows one that `actions` runs already, such as a paste. 0 is none.
    void follow(quint64 id, const FileTaskValues::Transfer& transfer);

    /// The `layer` shows the error of this rename in its field, or gives it to showRename(). When the layer goes away
    /// before the end, the card shows it.
    Q_INVOKABLE void waitForRename(quint64 id, const QByteArrayList& names, QObject* layer);
    Q_INVOKABLE void showRename(const QByteArrayList& names, const PhosphorServiceFiles::FileActionResult& result);
    /// `count` is how many entries the user opened.
    void showOpen(const QList<PhosphorServiceFiles::FileOpenFailure>& failures, qsizetype count);

    /// A folder did not open in the file manager.
    void showFolder(const PhosphorServiceFiles::FileOpenFailure& failure);
    /// An address that the dock, a panel or the release notes open did not open.
    void showAddress(const QUrl& address, const PhosphorServiceFiles::FileOpenFailure& failure);
    /// No terminal opened in this folder icon, or in the desktop folder when the name is empty.
    void showTerminal(const PhosphorServiceFiles::FileOpenFailure& failure, const QString& folder);
    /// An app that the desktop starts itself, such as the settings program, did not start.
    void showApp(const QString& appName, PhosphorServiceFiles::FileOpener::Error error);
    /// The picture with this label did not become the wallpaper.
    void showWallpaper(const QString& label, const PhosphorShellPicker::WallpaperError& error);
    /// The app with this name did not become the default one.
    void showDefaultApp(const QString& appName, PhosphorServiceFiles::FileOpener::Error error);
    /// The app with this name can still start after the user turned that off.
    void showLaunching(const QString& appName, PhosphorServiceFiles::AppLinks::Error error);

    /// The card tells which entries are not in the trash. trashMissing() tells those whose disk has no trash.
    Q_INVOKABLE void moveToTrash(const QByteArrayList& names, const QStringList& fileIds, const QString& monitor);
    /// As moveToTrash(), for each link to this app. `appId` is as in FileEntry::appIds.
    void moveAppLinksToTrash(const QString& appId, const QString& monitor);
    /// A new link is not made, as in FileTaskValues::ofLink().
    void showLink(const QString& link, const QString& label, PhosphorServiceFiles::AppLinks::Error error);
    /// The user wanted to delete `count` items of the trash. The card tells which ones stay.
    void showEmptyTrash(quint64 count, const PhosphorServiceFiles::FileActionResult& result);
    /// A new folder or file is not made, as in FileTaskValues::ofNew().
    void showNew(const QString& make, const QByteArray& fileName, const PhosphorServiceFiles::FileActionResult& result);

    /// The signals of the card.
    Q_INVOKABLE void stop(quint64 id);
    Q_INVOKABLE void retry(quint64 id, const QVariantList& fileNames);
    Q_INVOKABLE void dismiss(quint64 id);
    /// An answer to another question than the one that waits does nothing.
    Q_INVOKABLE void answer(quint64 question, PhosphorServiceFiles::FileConflictAnswer answer, bool forAll);

Q_SIGNALS:
    /// Each start(), also that of a second try. finished() of the actions comes later.
    void started(quint64 id, const PhosphorShellApp::FileTaskValues::Transfer& transfer);
    void tasksChanged();
    void conflictChanged();
    void undoKindChanged();
    /// These entries of moveToTrash() stay, because their disk has no trash. `isFolder` is for the only one.
    void trashMissing(const QStringList& labels, bool isFolder, const QString& monitor);
    /// The new entries of duplicate(), pack() and makeLink() are there. Each one belongs near the original with the
    /// same index, and all of them near the only original when there is one.
    void placedBeside(const QByteArrayList& names, const QByteArrayList& originals);

private:
    struct Task
    {
        quint64 id = 0;
        QVariantMap values;
        /// Only for a copy, a move and an archive.
        std::optional<FileTaskValues::Transfer> transfer = {};
        /// For the rate: since when it works with no break, and how many bytes it had copied then. The time does not
        /// run before the first byte and during a question.
        QElapsedTimer time = {};
        quint64 firstBytes = 0;
        bool isRunning = false;
        bool isShown = true;
    };
    struct Rename
    {
        QByteArrayList names;
        QPointer<QObject> layer;
    };

    struct TrashMove
    {
        QByteArrayList names;
        /// What the desktop showed for each one. An entry that is gone has no label any more.
        QStringList labels;
        QList<bool> isFolder;
        QString monitor;
    };
    struct Link
    {
        QByteArray original;
        QString label;
    };

    [[nodiscard]] std::vector<Task>::iterator find(quint64 id);
    /// The one that the oldest question is about, or nothing.
    [[nodiscard]] std::optional<FileTaskValues::Transfer> conflictTransfer() const;
    /// "Projects.zip" for a folder, "notes.zip" for notes.txt, and one name for several entries.
    [[nodiscard]] QString archiveNameOf(const QByteArrayList& names) const;
    /// "Link to notes.txt". The link gets a number when the name is taken.
    [[nodiscard]] static QString linkNameOf(const QByteArray& name);
    [[nodiscard]] bool isFolder(const QByteArray& name) const;
    void add(std::optional<QVariantMap> values);
    void show(quint64 id);
    void takeProgress(const PhosphorServiceFiles::FileTransferProgress& progress);
    void takeConflict(const PhosphorServiceFiles::FileConflict& conflict);
    /// Changes the questions, and tells it only when the oldest one is another one after it.
    void changeConflicts(const std::function<void()>& change);
    void takeResult(const PhosphorServiceFiles::FileActionResult& result);
    /// What the desktop shows for these entries now.
    [[nodiscard]] TrashMove trashMoveOf(const QByteArrayList& names, const QString& monitor) const;
    void endTrashMove(const TrashMove& move, const PhosphorServiceFiles::FileActionResult& result);
    void endLink(const Link& link, const PhosphorServiceFiles::FileActionResult& result);
    void endTransfer(std::vector<Task>::iterator task, const PhosphorServiceFiles::FileActionResult& result);

    PhosphorServiceFiles::FileActions& m_actions;
    const DesktopItems& m_items;
    std::vector<Task> m_tasks;
    QList<PhosphorServiceFiles::FileConflict> m_conflicts;
    QHash<quint64, Rename> m_renames;
    QHash<quint64, TrashMove> m_trashMoves;
    QHash<quint64, Link> m_links;
    std::chrono::milliseconds m_showDelay{500};
    /// The failures of actions that have no row. They must not meet the ids of `actions`, which count up from 1.
    quint64 m_nextId = quint64(1) << 52;
};

} // namespace PhosphorShellApp
