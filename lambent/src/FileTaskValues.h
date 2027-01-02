// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorServiceFiles/AppLinks.h>
#include <PhosphorServiceFiles/FileActions.h>
#include <PhosphorServiceFiles/FileOpener.h>

#include <QByteArrayList>
#include <QPointF>
#include <QString>
#include <QVariantMap>

#include <functional>
#include <optional>

namespace PhosphorShellPicker {
struct WallpaperError;
}

/// What a result of the library means for the card `FileTasks`. Each function gives the values that the card documents,
/// without `id`, and nothing when the card has nothing to tell. They touch no disk and no state.
namespace PhosphorShellApp::FileTaskValues {

/// A copy, a move or a new archive, as the desktop started it. It has all that a second try needs.
struct Transfer
{
    enum class Kind : quint8 {
        /// `entries` are paths of any place.
        CopyHere,
        MoveHere,
        /// `entries` are names of the desktop folder.
        Duplicate,
        /// As `Duplicate`, with `fileIds` and `archive`.
        Pack,
        /// `entries` are names of the desktop folder, and they go into the folder icon `folder`. `MoveInto` has
        /// `fileIds`.
        CopyInto,
        MoveInto,
        /// The same for paths of any place.
        CopyPathsInto,
        MovePathsInto,
    };
    Kind kind = Kind::CopyHere;
    QByteArrayList entries;
    QStringList fileIds = {};
    /// The name that the archive should get.
    QString archive = {};
    /// The monitor on which the user started it, for the questions.
    QString monitor = {};
    /// The name of the folder icon and its role `fileId`. Empty for the desktop.
    QByteArray folder = {};
    QString folderId = {};
    /// The cell of the drop on `monitor`, for the first new file.
    std::optional<QPointF> cell = {};

    [[nodiscard]] bool operator==(const Transfer&) const = default;
};

/// The values that do not change: what it is, and how many entries it has.
[[nodiscard]] QVariantMap ofTransfer(const Transfer& transfer);
/// The values that change while it runs. The rate is that of the last `bytes`, which needed `milliseconds`.
[[nodiscard]] QVariantMap ofProgress(const PhosphorServiceFiles::FileTransferProgress& progress, quint64 bytes,
                                     qint64 milliseconds);
/// The values at the end, which the ones above stay beside. A stop by the user that left nothing behind has none.
[[nodiscard]] std::optional<QVariantMap> ofEnd(const Transfer& transfer,
                                               const PhosphorServiceFiles::FileActionResult& result);

/// `desktop` is the path of the desktop folder, which the card does not name.
[[nodiscard]] std::optional<QVariantMap> ofUndo(const PhosphorServiceFiles::FileActionResult& result,
                                                const QByteArray& desktop);
/// A rename that has an entry with no new name. `names` are the ones of the request.
[[nodiscard]] std::optional<QVariantMap> ofRename(const QByteArrayList& names,
                                                  const PhosphorServiceFiles::FileActionResult& result);

/// A move to the trash with an entry that is not there. `names` and `labels` are the ones of the request, in the same
/// order. An entry on a disk with no trash is not in it, because NoTrashDialog tells that.
[[nodiscard]] std::optional<QVariantMap> ofTrash(const QByteArrayList& names, const QStringList& labels,
                                                 const PhosphorServiceFiles::FileActionResult& result);
/// Those of `names` that stay because their disk has no trash.
[[nodiscard]] QByteArrayList withNoTrash(const QByteArrayList& names,
                                         const PhosphorServiceFiles::FileActionResult& result);
/// A trash that still has items after the user emptied it. `count` is how many items the question had. A stop has none,
/// because nobody knows how many items stay.
[[nodiscard]] std::optional<QVariantMap> ofEmptyTrash(quint64 count,
                                                      const PhosphorServiceFiles::FileActionResult& result);
/// A new link that is not made. `link` is the value of the card, and `label` is what the card names, safe to show. A
/// stop has none.
[[nodiscard]] std::optional<QVariantMap> ofLink(const QString& link, const QString& label,
                                                const PhosphorServiceFiles::FileActionResult& result);
[[nodiscard]] QVariantMap ofLink(const QString& link, const QString& label,
                                 PhosphorServiceFiles::AppLinks::Error error);
/// A new folder or file that is not made. `make` is the value of the card, and `fileName` is the name for a file from
/// a template. A stop that left nothing behind has none.
[[nodiscard]] std::optional<QVariantMap> ofNew(const QString& make, const QByteArray& fileName,
                                               const PhosphorServiceFiles::FileActionResult& result);

/// The value `undo` of a task, for an action that the user can undo.
QString undoOf(PhosphorServiceFiles::FileAction action);

/// An app that the desktop starts itself did not start.
QVariantMap ofApp(const QString& appName, PhosphorServiceFiles::FileOpener::Error error);

/// What the card must know about an entry that did not open.
struct OpenedEntry
{
    QString label;
    bool isInFolder = false;
    bool isAppLink = false;
};
/// The entries whose type no app opens are not in it, because the user gets a question for them. `count` is how many
/// entries the user opened.
[[nodiscard]] std::optional<QVariantMap> ofOpen(const QList<PhosphorServiceFiles::FileOpenFailure>& failures,
                                                qsizetype count,
                                                const std::function<OpenedEntry(const QByteArray& name)>& entryOf);
/// The desktop folder did not open in the file manager. `failure.fileName` is its path.
[[nodiscard]] QVariantMap ofFolder(const PhosphorServiceFiles::FileOpenFailure& failure);
/// An address of the dock, a panel or the release notes did not open: a web page, a folder or the trash. `trashLabel`
/// names the trash.
[[nodiscard]] QVariantMap ofAddress(const QUrl& address, const PhosphorServiceFiles::FileOpenFailure& failure,
                                    const QString& trashLabel);
/// No terminal opened in this folder icon, or in the desktop folder when the name is empty.
[[nodiscard]] QVariantMap ofTerminal(const PhosphorServiceFiles::FileOpenFailure& failure, const QString& folder);
/// A picture did not become the wallpaper.
[[nodiscard]] QVariantMap ofWallpaper(const QString& label, const PhosphorShellPicker::WallpaperError& error);

/// The app with this name did not become the default one, or it can still start. `appName` is safe to show.
[[nodiscard]] QVariantMap ofDefaultApp(const QString& appName, PhosphorServiceFiles::FileOpener::Error error);
[[nodiscard]] QVariantMap ofLaunching(const QString& appName, PhosphorServiceFiles::AppLinks::Error error);

} // namespace PhosphorShellApp::FileTaskValues
