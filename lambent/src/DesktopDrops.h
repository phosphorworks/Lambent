// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "FileTaskValues.h"

#include <PhosphorServiceFiles/FileShare.h>
#include <PhosphorServiceFiles/SameDiskFolders.h>

#include <QByteArrayList>
#include <QHash>
#include <QObject>
#include <QPointF>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>

namespace PhosphorShellDesktop {
class DesktopPlaces;
}

namespace PhosphorShellApp {

class DesktopItems;
class DesktopTasks;

/// What a drag of files does with the files: of the icons, and of another program. It also moves icons into a new
/// folder. DesktopTasks runs each copy and move, and this class gives the first new file the cell of the drop.
class DesktopDrops : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopDrops)
    /// For `sameDiskFolders` and `fileShare` of the view.
    Q_PROPERTY(PhosphorServiceFiles::SameDiskFolders* sameDisk READ sameDisk CONSTANT)
    Q_PROPERTY(PhosphorServiceFiles::FileShare* share READ share CONSTANT)

public:
    /// All of them must live longer.
    DesktopDrops(PhosphorServiceFiles::FileActions& actions, const DesktopItems& items,
                 PhosphorShellDesktop::DesktopPlaces& places, DesktopTasks& tasks, QObject* parent = nullptr);

    [[nodiscard]] PhosphorServiceFiles::SameDiskFolders* sameDisk();
    [[nodiscard]] PhosphorServiceFiles::FileShare* share();

    /// The bytes of the "text/uri-list" of these icons, for other programs.
    Q_INVOKABLE [[nodiscard]] QByteArray fileListOf(const QByteArrayList& names) const;
    /// The list of another program: `paths`, `label` and `refusedFolders` for setDragList() of the view, or `reason`
    /// when the desktop does not take it. It reads no disk.
    Q_INVOKABLE [[nodiscard]] QVariantMap readList(const QByteArray& list) const;

    /// Icons that the user dropped with Ctrl on a free place. A question shows on this monitor.
    Q_INVOKABLE void copyHere(const QByteArrayList& names, const QString& monitor, double column, double row);
    /// Icons on a folder icon. The ids are the roles `fileId`.
    Q_INVOKABLE void copyInto(const QByteArrayList& names, const QByteArray& folder, const QString& folderId,
                              const QString& monitor);
    Q_INVOKABLE void moveInto(const QByteArrayList& names, const QStringList& fileIds, const QByteArray& folder,
                              const QString& folderId, const QString& monitor);
    /// Files of another program, on a free place or on a folder icon.
    Q_INVOKABLE void takeFiles(const QByteArrayList& paths, bool isMove, const QString& monitor, double column,
                               double row);
    Q_INVOKABLE void takeFilesInto(const QByteArrayList& paths, bool isMove, const QByteArray& folder,
                                   const QString& folderId, const QString& monitor);
    /// Makes a folder beside the first icon on this monitor and moves the icons into it. filled() comes at the end.
    Q_INVOKABLE void moveToNewFolder(const QByteArrayList& names, const QStringList& fileIds, const QString& monitor);

    /// The user types a name somewhere, so filled() does not come for a folder that is not ready yet.
    void dropNameWishes();
    /// The desktop has another folder now, so nothing that still runs gets a place on it.
    void forget();

Q_SIGNALS:
    /// The new folder belongs near this icon.
    void placedBeside(const QByteArrayList& names, const QByteArrayList& originals);
    /// At least one icon is in the new folder, and the user can give it a name.
    void filled(const QByteArray& folder, const QString& monitor);

private:
    struct Spot
    {
        /// The name that the first file should get. Empty when it is taken, because that icon stays at its place.
        QByteArray name;
        QString monitor;
        QPointF cell;
    };
    /// Icons that wait for their new folder, or that move into it.
    struct Gathering
    {
        QByteArrayList names;
        QStringList fileIds;
        QString monitor;
        QByteArray folder = {};
        bool wantsName = true;
    };

    void takeStart(quint64 id, const FileTaskValues::Transfer& transfer);
    void takeProgress(const PhosphorServiceFiles::FileTransferProgress& progress);
    void expect(const Spot& spot, const QByteArray& name);
    void takeResult(const PhosphorServiceFiles::FileActionResult& result);
    /// The new folder is made or not, and the icons move into it.
    void fillNewFolder(Gathering gathering, const PhosphorServiceFiles::FileActionResult& made);
    void lookAtFolders();

    PhosphorServiceFiles::FileActions& m_actions;
    const DesktopItems& m_items;
    PhosphorShellDesktop::DesktopPlaces& m_places;
    DesktopTasks& m_tasks;
    PhosphorServiceFiles::SameDiskFolders m_sameDisk;
    PhosphorServiceFiles::FileShare m_share;
    /// Joins the changes of one moment.
    QTimer m_look;
    QByteArrayList m_folderNames;
    QStringList m_folderIds;

    /// The drops whose first new file has no place yet, by the id of the action.
    QHash<quint64, Spot> m_spots;
    /// By the id of the new folder, and by the id of the move into it.
    QHash<quint64, Gathering> m_gatherings;
    QHash<quint64, Gathering> m_fillings;
};

} // namespace PhosphorShellApp
