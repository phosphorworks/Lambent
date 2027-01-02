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

#include <chrono>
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

/// A folder that the desktop made shows in this time. A later one with its name is another folder.
constexpr std::chrono::seconds kRowLimit{5};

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
    connect(&actions, &FileActions::transferProgress, this, [this](const FileTransferProgress& progress) {
        // The places wait only a few seconds for a file, and a large one takes longer.
        if (const auto spot = m_spots.constFind(progress.id); spot != m_spots.cend() && !m_places.hasFile(spot->name)) {
            expect(*spot, spot->name);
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
    startAt({.kind = Transfer::Kind::CopyHere, .entries = pathsOf(m_actions, names), .monitor = monitor}, column, row);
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
    startAt(
        {.kind = isMove ? Transfer::Kind::MoveHere : Transfer::Kind::CopyHere, .entries = paths, .monitor = monitor},
        column, row);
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

void DesktopDrops::startAt(const Transfer& transfer, double column, double row)
{
    const quint64 id = m_tasks.start(transfer);
    if (id == 0) {
        return;
    }
    const Spot spot{nameOf(transfer.entries.value(0)), transfer.monitor, {column, row}};
    m_spots.insert(id, spot);
    if (!m_places.hasFile(spot.name)) {
        expect(spot, spot.name);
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

void DesktopDrops::takeResult(const FileActionResult& result)
{
    if (m_spots.contains(result.id)) {
        // The name can have a number now.
        const Spot spot = m_spots.take(result.id);
        if (!result.fileNames.isEmpty()) {
            expect(spot, result.fileNames.constFirst());
        }
    } else if (m_gatherings.contains(result.id)) {
        Gathering gathering = m_gatherings.take(result.id);
        if (result.error != FileActionError::NoError) {
            m_tasks.showNew(QStringLiteral("folder"), {}, result);
            return;
        }
        gathering.limit.setRemainingTime(kRowLimit);
        m_newFolders.insert(result.fileName, gathering);
        Q_EMIT placedBeside({result.fileName}, {gathering.names.constFirst()});
        fillNewFolder();
    } else if (m_fillings.contains(result.id)) {
        const Transfer filling = m_fillings.take(result.id);
        if (!result.fileNames.isEmpty()) {
            Q_EMIT filled(filling.folder, filling.monitor);
        }
    }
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
    fillNewFolder();
}

void DesktopDrops::fillNewFolder()
{
    const DesktopFolderModel& files = m_items.files();
    m_newFolders.removeIf([](const auto& waiting) {
        return waiting.value().limit.hasExpired();
    });
    for (const QByteArray& folder : m_newFolders.keys()) {
        const int row = files.rowOf(folder);
        if (row < 0) {
            continue;
        }
        const Gathering gathering = m_newFolders.take(folder);
        const Transfer transfer{.kind = Transfer::Kind::MoveInto,
                                .entries = gathering.names,
                                .fileIds = gathering.fileIds,
                                .monitor = gathering.monitor,
                                .folder = folder,
                                .folderId = toText(files.entries()[size_t(row)].id)};
        m_fillings.insert(m_tasks.start(transfer), transfer);
    }
}

void DesktopDrops::forget()
{
    m_spots.clear();
    m_gatherings.clear();
    m_newFolders.clear();
    m_fillings.clear();
}

} // namespace PhosphorShellApp
