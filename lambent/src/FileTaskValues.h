// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorServiceFiles/FileActions.h>
#include <PhosphorServiceFiles/FileOpener.h>

#include <QByteArrayList>
#include <QString>
#include <QVariantMap>

#include <functional>
#include <optional>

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
    };
    Kind kind = Kind::CopyHere;
    QByteArrayList entries;
    QStringList fileIds = {};
    /// The name that the archive should get.
    QString archive = {};
    /// The monitor on which the user started it, for the questions.
    QString monitor = {};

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

[[nodiscard]] std::optional<QVariantMap> ofUndo(const PhosphorServiceFiles::FileActionResult& result);
/// A rename that has an entry with no new name. `names` are the ones of the request.
[[nodiscard]] std::optional<QVariantMap> ofRename(const QByteArrayList& names,
                                                  const PhosphorServiceFiles::FileActionResult& result);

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
/// No terminal opened in the desktop folder.
[[nodiscard]] QVariantMap ofTerminal(const PhosphorServiceFiles::FileOpenFailure& failure);

} // namespace PhosphorShellApp::FileTaskValues
