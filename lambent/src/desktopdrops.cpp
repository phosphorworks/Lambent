// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopDrops.h"

#include "DesktopItems.h"
#include "DesktopTasks.h"

#include <PhosphorServiceFiles/ClipboardFiles.h>
#include <PhosphorServiceFiles/DesktopFolderModel.h>
#include <PhosphorServiceFiles/FileName.h>
#include <PhosphorServiceFiles/NodeId.h>
#include <PhosphorShellDesktop/DesktopPlaces.h>

#include <QDebug>
#include <QFile>
#include <QLoggingCategory>
#include <QSet>

#include <utility>

namespace {
Q_LOGGING_CATEGORY(lcDesktopDrops, "phosphorshell.desktop.drops")
} // namespace

namespace PhosphorShellApp {

using FileTaskValues::Transfer;
using PhosphorServiceFiles::DesktopFolderModel;
using PhosphorServiceFiles::displayText;
using PhosphorServiceFiles::EntryKind;
using PhosphorServiceFiles::FileActionError;
using PhosphorServiceFiles::FileActionResult;
using PhosphorServiceFiles::FileActions;
using PhosphorServiceFiles::FileConflict;
using PhosphorServiceFiles::FileEntry;
using PhosphorServiceFiles::FileShare;
using PhosphorServiceFiles::FileTransferProgress;
using PhosphorServiceFiles::SameDiskFolders;
using PhosphorServiceFiles::toText;
using PhosphorShellDesktop::DesktopPlaces;

namespace {

QString uriList()
{
    return QStringLiteral("text/uri-list");
}

QByteArray nameOf(const QByteArray& path)
{
    return path.sliced(path.lastIndexOf('/') + 1);
}

QByteArrayList pathsOf(const FileActions& actions, const QByteArrayList& names)
{
    const QByteArray folder = QFile::encodeName(actions.folder()) + '/';
    QByteArrayList paths;
    for (const QByteArray& name : names) {
        paths.append(folder + name);
    }
    return paths;
}

/// The path, or a folder that holds it, is in the list.
bool isCovered(QByteArray path, const QSet<QByteArray>& list)
{
    while (!path.isEmpty()) {
        if (list.contains(path)) {
            return true;
        }
        path.truncate(path.lastIndexOf('/'));
    }
    return list.contains("/");
}

} // namespace

DesktopDrops::DesktopDrops(FileActions& actions, const DesktopItems& items, DesktopPlaces& places, DesktopTasks& tasks,
                           QObject* parent)
    : QObject(parent)
    , m_actions(actions)
    , m_items(items)
    , m_places(places)
    , m_tasks(tasks)
{
    const DesktopFolderModel& files = items.files();
    m_look.setSingleShot(true);
    m_look.setInterval(0);
    connect(&m_look, &QTimer::timeout, this, &DesktopDrops::lookAtFolders);
    const auto followRows = [this] {
        m_look.start();
    };
    connect(&files, &DesktopFolderModel::rowsInserted, this, followRows);
    connect(&files, &DesktopFolderModel::rowsRemoved, this, followRows);
    connect(&files, &DesktopFolderModel::dataChanged, this, followRows);
    connect(&files, &DesktopFolderModel::modelReset, this, followRows);
    const auto applyFolder = [this, &files] {
        m_sameDisk.setFolder(files.folder());
        m_share.setFolder(files.folder());
        m_folderNames.clear();
        m_folderIds.clear();
        m_look.start();
    };
    connect(&files, &DesktopFolderModel::folderChanged, this, applyFolder);
    applyFolder();

    connect(&m_share, &FileShare::failed, this, [](quint64, const QString& reason) {
        qCDebug(lcDesktopDrops) << "programs in a sandbox cannot read the drag:" << reason;
    });
    connect(&tasks, &DesktopTasks::started, this, &DesktopDrops::takeStart);
    connect(&actions, &FileActions::transferProgress, this, &DesktopDrops::takeProgress);
    connect(&actions, &FileActions::conflict, this, [this](const FileConflict& conflict) {
        // Another program took the name after the start.
        if (const auto spot = m_spots.find(conflict.id); spot != m_spots.end() && spot->name == conflict.fileName) {
            spot->name.clear();
        }
    });
    connect(&actions, &FileActions::finished, this, &DesktopDrops::takeResult);
}

SameDiskFolders* DesktopDrops::sameDisk()
{
    return &m_sameDisk;
}

FileShare* DesktopDrops::share()
{
    return &m_share;
}

QByteArray DesktopDrops::fileListOf(const QByteArrayList& names) const
{
    return PhosphorServiceFiles::writeClipboardFiles({.paths = pathsOf(m_actions, names)}).value(uriList());
}

QVariantMap DesktopDrops::readList(const QByteArray& list) const
{
    const auto files = PhosphorServiceFiles::readClipboardFiles({{uriList(), list}});
    if (!files) {
        return {{QStringLiteral("reason"), QDebug::toString(files.error())}};
    }
    const QSet<QByteArray> paths(files->paths.cbegin(), files->paths.cend());
    const QByteArray folder = QFile::encodeName(m_actions.folder()) + '/';
    QVariantList refused;
    for (const FileEntry& entry : m_items.files().entries()) {
        if (entry.kind == EntryKind::Folder && isCovered(folder + entry.fileName, paths)) {
            refused.append(entry.fileName);
        }
    }
    const QString label =
        files->paths.size() == 1 ? displayText(QString::fromUtf8(nameOf(files->paths.constFirst()))) : QString();
    return {{QStringLiteral("paths"), QVariantList(files->paths.cbegin(), files->paths.cend())},
            {QStringLiteral("label"), label},
            {QStringLiteral("refusedFolders"), refused}};
}

void DesktopDrops::copyHere(const QByteArrayList& names, const QString& monitor, double column, double row)
{
    m_tasks.start({.kind = Transfer::Kind::CopyHere,
                   .entries = pathsOf(m_actions, names),
                   .monitor = monitor,
                   .cell = QPointF(column, row)});
}

void DesktopDrops::copyInto(const QByteArrayList& names, const QByteArray& folder, const QString& folderId,
                            const QString& monitor)
{
    m_tasks.start({.kind = Transfer::Kind::CopyInto,
                   .entries = names,
                   .monitor = monitor,
                   .folder = folder,
                   .folderId = folderId});
}

void DesktopDrops::moveInto(const QByteArrayList& names, const QStringList& fileIds, const QByteArray& folder,
                            const QString& folderId, const QString& monitor)
{
    m_tasks.start({.kind = Transfer::Kind::MoveInto,
                   .entries = names,
                   .fileIds = fileIds,
                   .monitor = monitor,
                   .folder = folder,
                   .folderId = folderId});
}

void DesktopDrops::takeFiles(const QByteArrayList& paths, bool isMove, const QString& monitor, double column,
                             double row)
{
    m_tasks.start({.kind = isMove ? Transfer::Kind::MoveHere : Transfer::Kind::CopyHere,
                   .entries = paths,
                   .monitor = monitor,
                   .cell = QPointF(column, row)});
}

void DesktopDrops::takeFilesInto(const QByteArrayList& paths, bool isMove, const QByteArray& folder,
                                 const QString& folderId, const QString& monitor)
{
    m_tasks.start({.kind = isMove ? Transfer::Kind::MovePathsInto : Transfer::Kind::CopyPathsInto,
                   .entries = paths,
                   .monitor = monitor,
                   .folder = folder,
                   .folderId = folderId});
}

void DesktopDrops::takeStart(quint64 id, const Transfer& transfer)
{
    if (id == 0 || !transfer.cell) {
        return;
    }
    const QByteArray name = nameOf(transfer.entries.value(0));
    const Spot spot{m_places.hasFile(name) ? QByteArray() : name, transfer.monitor, *transfer.cell};
    m_spots.insert(id, spot);
    if (!spot.name.isEmpty()) {
        expect(spot, spot.name);
    }
}

void DesktopDrops::takeProgress(const FileTransferProgress& progress)
{
    const auto found = m_spots.constFind(progress.id);
    if (found == m_spots.cend()) {
        return;
    }
    if (!progress.firstNewName.isEmpty()) {
        // It can have a number, and the other files can still take long.
        const Spot spot = *found;
        m_spots.erase(found);
        expect(spot, progress.firstNewName);
    } else if (!found->name.isEmpty() && !m_places.hasFile(found->name)) {
        // The places wait only a few seconds for a file, and a large one takes longer.
        expect(*found, found->name);
    }
}

void DesktopDrops::expect(const Spot& spot, const QByteArray& name)
{
    m_places.expect(name, spot.monitor, spot.cell.x(), spot.cell.y());
}

void DesktopDrops::moveToNewFolder(const QByteArrayList& names, const QStringList& fileIds, const QString& monitor)
{
    if (!names.isEmpty()) {
        m_gatherings.insert(m_actions.makeFolder(tr("New folder")), {names, fileIds, monitor});
    }
}

void DesktopDrops::dropNameWishes()
{
    for (Gathering& gathering : m_gatherings) {
        gathering.wantsName = false;
    }
    for (Gathering& filling : m_fillings) {
        filling.wantsName = false;
    }
}

void DesktopDrops::takeResult(const FileActionResult& result)
{
    // The last progress told the first new name, when there is one.
    m_spots.remove(result.id);
    if (m_gatherings.contains(result.id)) {
        fillNewFolder(m_gatherings.take(result.id), result);
    } else if (m_fillings.contains(result.id)) {
        const Gathering filling = m_fillings.take(result.id);
        if (!result.fileNames.isEmpty() && filling.wantsName) {
            Q_EMIT filled(filling.folder, filling.monitor);
        }
    }
}

void DesktopDrops::fillNewFolder(Gathering gathering, const FileActionResult& made)
{
    if (made.error != FileActionError::NoError) {
        m_tasks.showNew(QStringLiteral("folder"), {}, made);
        return;
    }
    gathering.folder = made.fileName;
    // The selection can have icons of other monitors too, and the name field opens on this one.
    const QVariantList icons =
        m_places.inDesktopOrder(QVariantList(gathering.names.cbegin(), gathering.names.cend()), gathering.monitor);
    Q_EMIT placedBeside({made.fileName},
                        {icons.isEmpty() ? gathering.names.constFirst() : icons.constFirst().toByteArray()});
    const quint64 id = m_tasks.start({.kind = Transfer::Kind::MoveInto,
                                      .entries = gathering.names,
                                      .fileIds = gathering.fileIds,
                                      .monitor = gathering.monitor,
                                      .folder = made.fileName,
                                      .folderId = made.fileIds.value(0)});
    m_fillings.insert(id, gathering);
}

void DesktopDrops::lookAtFolders()
{
    QByteArrayList names;
    QStringList ids;
    for (const FileEntry& entry : m_items.files().entries()) {
        if (entry.kind == EntryKind::Folder) {
            names.append(entry.fileName);
            ids.append(toText(entry.id));
        }
    }
    if (names != m_folderNames || ids != m_folderIds) {
        m_folderNames = names;
        m_folderIds = ids;
        m_sameDisk.look(names, ids);
    }
}

void DesktopDrops::forget()
{
    m_spots.clear();
    m_gatherings.clear();
    m_fillings.clear();
}

} // namespace PhosphorShellApp
