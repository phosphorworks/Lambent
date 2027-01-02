// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopTasks.h"

#include "DesktopItems.h"

#include <QFile>
#include <QTimer>

#include <algorithm>
#include <ranges>
#include <utility>

namespace {

/// The name with no ending, as a file manager shows it. The library finds the place for a number in the same way.
QString stemOf(const QString& name)
{
    constexpr qsizetype kMaxEnding = 32;
    qsizetype dot = name.lastIndexOf(u'.');
    // "Mr. Smith" has no ending, and a hidden file is all name.
    if (dot <= 0 || dot == name.size() - 1 || name.size() - dot > kMaxEnding || name.indexOf(u' ', dot) >= 0) {
        return name;
    }
    const QLatin1StringView archive(".tar");
    if (QStringView(name).first(dot).endsWith(archive) && dot > archive.size()) {
        dot -= archive.size();
    }
    return name.first(dot);
}

/// The originals of the new entries, in the same order. When their number is not the one of the new entries, it is the
/// first one of all.
QByteArrayList originalsOf(const PhosphorShellApp::FileTaskValues::Transfer& transfer,
                           const PhosphorServiceFiles::FileActionResult& result)
{
    QByteArrayList originals = transfer.entries;
    originals.removeIf([&](const QByteArray& name) {
        return std::ranges::contains(result.failures, name, &PhosphorServiceFiles::FileActionFailure::fileName);
    });
    return originals.size() == result.fileNames.size() ? originals : transfer.entries.first(1);
}

} // namespace

namespace PhosphorShellApp {

using FileTaskValues::Transfer;
using PhosphorServiceFiles::DesktopFolderModel;
using PhosphorServiceFiles::EntryKind;
using PhosphorServiceFiles::FileActionError;
using PhosphorServiceFiles::FileActionResult;
using PhosphorServiceFiles::FileActions;
using PhosphorServiceFiles::FileConflict;
using PhosphorServiceFiles::FileConflictAnswer;
using PhosphorServiceFiles::FileOpenFailure;
using PhosphorServiceFiles::FileTransferProgress;

DesktopTasks::DesktopTasks(FileActions& actions, const DesktopItems& items, QObject* parent)
    : QObject(parent)
    , m_actions(actions)
    , m_items(items)
{
    connect(&actions, &FileActions::transferProgress, this, &DesktopTasks::takeProgress);
    connect(&actions, &FileActions::conflict, this, &DesktopTasks::takeConflict);
    connect(&actions, &FileActions::finished, this, &DesktopTasks::takeResult);
    connect(&actions, &FileActions::undoActionChanged, this, &DesktopTasks::undoKindChanged);
}

QString DesktopTasks::undoKind() const
{
    return FileTaskValues::undoOf(m_actions.undoAction());
}

void DesktopTasks::setShowDelay(std::chrono::milliseconds delay)
{
    m_showDelay = delay;
}

QVariantList DesktopTasks::tasks() const
{
    QVariantList list;
    for (const Task& task : m_tasks) {
        if (task.isShown) {
            list.append(task.values);
        }
    }
    return list;
}

QVariant DesktopTasks::conflict() const
{
    return m_conflicts.isEmpty() ? QVariant::fromValue(nullptr) : QVariant::fromValue(m_conflicts.constFirst());
}

std::optional<Transfer> DesktopTasks::conflictTransfer() const
{
    if (m_conflicts.isEmpty()) {
        return {};
    }
    const auto task = std::ranges::find(m_tasks, m_conflicts.constFirst().id, &Task::id);
    return task != m_tasks.cend() ? task->transfer : std::nullopt;
}

QString DesktopTasks::conflictMonitor() const
{
    return conflictTransfer().value_or(Transfer()).monitor;
}

bool DesktopTasks::conflictIsOnDesktop() const
{
    return conflictTransfer().value_or(Transfer()).folder.isEmpty();
}

quint64 DesktopTasks::start(const Transfer& transfer)
{
    quint64 id = 0;
    switch (transfer.kind) {
    case Transfer::Kind::CopyHere:
        id = m_actions.copyHere(transfer.entries);
        break;
    case Transfer::Kind::MoveHere:
        id = m_actions.moveHere(transfer.entries);
        break;
    case Transfer::Kind::Duplicate:
        id = m_actions.duplicate(transfer.entries);
        break;
    case Transfer::Kind::Pack:
        id = m_actions.pack(transfer.entries, transfer.fileIds, transfer.archive);
        break;
    case Transfer::Kind::CopyInto:
        id = m_actions.copyInto(transfer.entries, transfer.folder, transfer.folderId);
        break;
    case Transfer::Kind::MoveInto:
        id = m_actions.moveInto(transfer.entries, transfer.fileIds, transfer.folder, transfer.folderId);
        break;
    case Transfer::Kind::CopyPathsInto:
        id = m_actions.copyPathsInto(transfer.entries, transfer.folder, transfer.folderId);
        break;
    case Transfer::Kind::MovePathsInto:
        id = m_actions.movePathsInto(transfer.entries, transfer.folder, transfer.folderId);
        break;
    }
    follow(id, transfer);
    Q_EMIT started(id, transfer);
    return id;
}

void DesktopTasks::duplicate(const QByteArrayList& names, const QString& monitor)
{
    if (!names.isEmpty()) {
        start({.kind = Transfer::Kind::Duplicate, .entries = names, .monitor = monitor});
    }
}

void DesktopTasks::pack(const QByteArrayList& names, const QStringList& fileIds, const QString& monitor)
{
    if (!names.isEmpty()) {
        start({.kind = Transfer::Kind::Pack,
               .entries = names,
               .fileIds = fileIds,
               .archive = archiveNameOf(names),
               .monitor = monitor});
    }
}

QString DesktopTasks::archiveNameOf(const QByteArrayList& names) const
{
    if (names.size() != 1) {
        return tr("Archive.zip");
    }
    const QString name = QString::fromUtf8(names.constFirst());
    return (isFolder(names.constFirst()) ? name : stemOf(name)) + QStringLiteral(".zip");
}

QString DesktopTasks::linkNameOf(const QByteArray& name)
{
    return tr("Link to %1").arg(QString::fromUtf8(name));
}

bool DesktopTasks::isFolder(const QByteArray& name) const
{
    const DesktopFolderModel& files = m_items.files();
    const QModelIndex index = files.index(files.rowOf(name));
    return index.isValid() && index.data(DesktopFolderModel::KindRole).value<EntryKind>() == EntryKind::Folder;
}

void DesktopTasks::makeLink(const QByteArray& name)
{
    m_links.insert(m_actions.makeLink(name, linkNameOf(name)), {name, m_items.labelOf(name)});
}

void DesktopTasks::follow(quint64 id, const Transfer& transfer)
{
    if (id == 0) {
        return;
    }
    Task task{.id = id, .values = FileTaskValues::ofTransfer(transfer), .transfer = transfer};
    task.values.insert(QStringLiteral("id"), id);
    task.isRunning = true;
    task.isShown = false;
    m_tasks.push_back(std::move(task));
    QTimer::singleShot(m_showDelay, this, [this, id] {
        show(id);
    });
}

void DesktopTasks::show(quint64 id)
{
    const auto task = find(id);
    if (task != m_tasks.end() && !task->isShown) {
        task->isShown = true;
        Q_EMIT tasksChanged();
    }
}

std::vector<DesktopTasks::Task>::iterator DesktopTasks::find(quint64 id)
{
    return std::ranges::find(m_tasks, id, &Task::id);
}

void DesktopTasks::add(std::optional<QVariantMap> values)
{
    if (!values) {
        return;
    }
    const quint64 id = m_nextId++;
    values->insert(QStringLiteral("id"), id);
    m_tasks.push_back({.id = id, .values = *std::move(values)});
    Q_EMIT tasksChanged();
}

void DesktopTasks::takeProgress(const FileTransferProgress& progress)
{
    const auto task = find(progress.id);
    if (task == m_tasks.end() || !task->isRunning) {
        return;
    }
    // Not `bytesDone`, which also counts the files that the user skipped.
    if (!task->time.isValid() && progress.bytesCopied > 0) {
        task->time.start();
        task->firstBytes = progress.bytesCopied;
    }
    task->values.insert(FileTaskValues::ofProgress(progress, progress.bytesCopied - task->firstBytes,
                                                   task->time.isValid() ? task->time.elapsed() : 0));
    if (task->isShown) {
        Q_EMIT tasksChanged();
    }
}

void DesktopTasks::changeConflicts(const std::function<void()>& change)
{
    const FileConflict before = m_conflicts.value(0);
    change();
    if (m_conflicts.value(0) != before) {
        Q_EMIT conflictChanged();
    }
}

void DesktopTasks::takeConflict(const FileConflict& conflict)
{
    if (const auto task = find(conflict.id); task != m_tasks.end()) {
        task->time.invalidate();
        // No progress comes until the answer, and nothing is copied in that time.
        if (!task->values.value(QStringLiteral("rate")).toString().isEmpty()) {
            task->values.insert(QStringLiteral("rate"), QString());
            if (task->isShown) {
                Q_EMIT tasksChanged();
            }
        }
    }
    changeConflicts([&] {
        // A question comes again with a new number when one of the files changed.
        const auto old = std::ranges::find(m_conflicts, conflict.id, &FileConflict::id);
        if (old != m_conflicts.end()) {
            *old = conflict;
        } else {
            m_conflicts.append(conflict);
        }
    });
}

void DesktopTasks::answer(quint64 question, FileConflictAnswer answer, bool forAll)
{
    // QML gives 0 for a value that it does not know. FileActions ignores that, so the question stays.
    const bool isAnswer = answer == FileConflictAnswer::Skip || answer == FileConflictAnswer::KeepBoth
        || answer == FileConflictAnswer::Replace;
    if (!isAnswer || m_conflicts.isEmpty() || m_conflicts.constFirst().question != question) {
        return;
    }
    m_actions.answer(question, answer, forAll);
    changeConflicts([this] {
        m_conflicts.removeFirst();
    });
}

void DesktopTasks::takeResult(const FileActionResult& result)
{
    changeConflicts([&] {
        m_conflicts.removeIf([&](const FileConflict& conflict) {
            return conflict.id == result.id;
        });
    });
    const auto task = find(result.id);
    if (task != m_tasks.end()) {
        endTransfer(task, result);
        return;
    }
    if (const auto rename = m_renames.constFind(result.id); rename != m_renames.cend()) {
        const Rename ended = *rename;
        m_renames.erase(rename);
        if (!ended.layer) {
            showRename(ended.names, result);
        }
        return;
    }
    if (const auto move = m_trashMoves.constFind(result.id); move != m_trashMoves.cend()) {
        const TrashMove ended = *move;
        m_trashMoves.erase(move);
        endTrashMove(ended, result);
        return;
    }
    if (m_links.contains(result.id)) {
        endLink(m_links.take(result.id), result);
        return;
    }
    add(FileTaskValues::ofUndo(result, QFile::encodeName(m_actions.folder())));
}

void DesktopTasks::endTrashMove(const TrashMove& move, const FileActionResult& result)
{
    add(FileTaskValues::ofTrash(move.names, move.labels, result));
    const QByteArrayList missed = FileTaskValues::withNoTrash(move.names, result);
    if (missed.isEmpty()) {
        return;
    }
    QStringList labels;
    for (const QByteArray& name : missed) {
        labels.append(move.labels.value(move.names.indexOf(name)));
    }
    Q_EMIT trashMissing(labels, move.isFolder.value(move.names.indexOf(missed.constFirst())), move.monitor);
}

void DesktopTasks::endLink(const Link& link, const FileActionResult& result)
{
    if (!result.fileName.isEmpty() && result.error == FileActionError::NoError) {
        Q_EMIT placedBeside({result.fileName}, {link.original});
    }
    add(FileTaskValues::ofLink(QStringLiteral("file"), link.label, result));
}

void DesktopTasks::endTransfer(std::vector<Task>::iterator task, const FileActionResult& result)
{
    const bool isBeside =
        task->transfer->kind == Transfer::Kind::Duplicate || task->transfer->kind == Transfer::Kind::Pack;
    if (isBeside && !result.fileNames.isEmpty()) {
        Q_EMIT placedBeside(result.fileNames, originalsOf(*task->transfer, result));
    }
    const std::optional<QVariantMap> end = FileTaskValues::ofEnd(*task->transfer, result);
    if (!end) {
        const bool wasShown = task->isShown;
        m_tasks.erase(task);
        if (wasShown) {
            Q_EMIT tasksChanged();
        }
        return;
    }
    task->values.insert(*end);
    task->isRunning = false;
    task->isShown = true;
    Q_EMIT tasksChanged();
}

void DesktopTasks::waitForRename(quint64 id, const QByteArrayList& names, QObject* layer)
{
    m_renames.insert(id, {names, layer});
}

void DesktopTasks::showRename(const QByteArrayList& names, const FileActionResult& result)
{
    add(FileTaskValues::ofRename(names, result));
}

void DesktopTasks::showOpen(const QList<FileOpenFailure>& failures, qsizetype count)
{
    const DesktopFolderModel& files = m_items.files();
    add(FileTaskValues::ofOpen(failures, count, [this, &files](const QByteArray& name) {
        const QModelIndex index = files.index(files.rowOf(name));
        return FileTaskValues::OpenedEntry{.label = m_items.labelOf(name),
                                           .isInFolder = index.isValid() || name == DesktopItems::kTrashName,
                                           .isAppLink = index.isValid()
                                               && index.data(DesktopFolderModel::KindRole).value<EntryKind>()
                                                   == EntryKind::AppLink};
    }));
}

DesktopTasks::TrashMove DesktopTasks::trashMoveOf(const QByteArrayList& names, const QString& monitor) const
{
    TrashMove move{.names = names, .labels = {}, .isFolder = {}, .monitor = monitor};
    for (const QByteArray& name : names) {
        move.labels.append(m_items.labelOf(name));
        move.isFolder.append(isFolder(name));
    }
    return move;
}

void DesktopTasks::moveToTrash(const QByteArrayList& names, const QStringList& fileIds, const QString& monitor)
{
    const TrashMove move = trashMoveOf(names, monitor);
    m_trashMoves.insert(m_actions.moveToTrash(names, fileIds), move);
}

void DesktopTasks::moveAppLinksToTrash(const QString& appId, const QString& monitor)
{
    const QByteArrayList names = m_items.files().fileNamesOfApp(appId);
    if (names.isEmpty()) {
        return;
    }
    const TrashMove move = trashMoveOf(names, monitor);
    m_trashMoves.insert(m_actions.moveAppLinksToTrash(names, appId), move);
}

void DesktopTasks::showLink(const QString& link, const QString& label, PhosphorServiceFiles::AppLinks::Error error)
{
    add(FileTaskValues::ofLink(link, label, error));
}

void DesktopTasks::showEmptyTrash(quint64 count, const FileActionResult& result)
{
    add(FileTaskValues::ofEmptyTrash(count, result));
}

void DesktopTasks::showNew(const QString& make, const QByteArray& fileName, const FileActionResult& result)
{
    add(FileTaskValues::ofNew(make, fileName, result));
}

void DesktopTasks::showFolder(const FileOpenFailure& failure)
{
    add(FileTaskValues::ofFolder(failure));
}

void DesktopTasks::showAddress(const QUrl& address, const FileOpenFailure& failure)
{
    add(FileTaskValues::ofAddress(address, failure, m_items.labelOf(DesktopItems::kTrashName)));
}

void DesktopTasks::showTerminal(const FileOpenFailure& failure, const QString& folder)
{
    add(FileTaskValues::ofTerminal(failure, folder));
}

void DesktopTasks::showApp(const QString& appName, PhosphorServiceFiles::FileOpener::Error error)
{
    add(FileTaskValues::ofApp(appName, error));
}

void DesktopTasks::showWallpaper(const QString& label, const PhosphorShellPicker::WallpaperError& error)
{
    add(FileTaskValues::ofWallpaper(label, error));
}

void DesktopTasks::showDefaultApp(const QString& appName, PhosphorServiceFiles::FileOpener::Error error)
{
    add(FileTaskValues::ofDefaultApp(appName, error));
}

void DesktopTasks::showLaunching(const QString& appName, PhosphorServiceFiles::AppLinks::Error error)
{
    add(FileTaskValues::ofLaunching(appName, error));
}

void DesktopTasks::stop(quint64 id)
{
    if (const auto task = find(id); task != m_tasks.end() && task->isRunning) {
        m_actions.cancel(id);
    }
}

void DesktopTasks::retry(quint64 id, const QVariantList& fileNames)
{
    const auto task = find(id);
    if (task == m_tasks.end() || task->isRunning || !task->transfer) {
        return;
    }
    const Transfer old = *task->transfer;
    Transfer again = old;
    again.entries.clear();
    again.fileIds.clear();
    for (const QVariant& value : fileNames) {
        const qsizetype index = old.entries.indexOf(value.toByteArray());
        if (index < 0) {
            continue;
        }
        again.entries.append(old.entries[index]);
        if (index < old.fileIds.size()) {
            again.fileIds.append(old.fileIds[index]);
        }
    }
    if (again.entries.isEmpty()) {
        return;
    }
    dismiss(id);
    start(again);
}

void DesktopTasks::dismiss(quint64 id)
{
    const auto task = find(id);
    if (task != m_tasks.end() && !task->isRunning) {
        m_tasks.erase(task);
        Q_EMIT tasksChanged();
    }
}

} // namespace PhosphorShellApp
