// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "FileTaskValues.h"

#include <PhosphorServiceFiles/FileName.h>
#include <PhosphorShellPicker/AppearanceLibrary.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QLocale>

#include <algorithm>
#include <ranges>

namespace PhosphorShellApp::FileTaskValues {

using PhosphorServiceFiles::AppLinks;
using PhosphorServiceFiles::displayText;
using PhosphorServiceFiles::FileAction;
using PhosphorServiceFiles::FileActionError;
using PhosphorServiceFiles::FileActionFailure;
using PhosphorServiceFiles::FileActionResult;
using PhosphorServiceFiles::FileOpener;
using PhosphorServiceFiles::FileOpenFailure;
using PhosphorServiceFiles::FileOutcome;
using PhosphorServiceFiles::FileTransferProgress;
using PhosphorServiceFiles::ReplacedState;
using PhosphorServiceFiles::TargetFolder;

namespace {

/// The name at the end of a path. A name alone stays as it is.
QByteArray nameOf(const QByteArray& entry)
{
    return entry.sliced(entry.lastIndexOf('/') + 1);
}

QString labelOf(const QByteArray& entry)
{
    return displayText(QString::fromUtf8(nameOf(entry)));
}

QString causeOf(FileActionError error)
{
    switch (error) {
    case FileActionError::NoError:
        return {};
    case FileActionError::InvalidName:
        return QStringLiteral("invalidName");
    case FileActionError::Exists:
    case FileActionError::ChangedSince:
        return QStringLiteral("changed");
    case FileActionError::SourceMissing:
    case FileActionError::DanglingTarget:
        return QStringLiteral("missing");
    case FileActionError::NoPermission:
        return QStringLiteral("noPermission");
    case FileActionError::ReadOnlyDisk:
        return QStringLiteral("readOnlyDisk");
    case FileActionError::DiskFull:
        return QStringLiteral("diskFull");
    case FileActionError::FolderUnusable:
        return QStringLiteral("folderUnusable");
    case FileActionError::NotSupported:
        return QStringLiteral("notSupported");
    case FileActionError::NoTrash:
        return QStringLiteral("noTrash");
    case FileActionError::Canceled:
        return QStringLiteral("canceled");
    case FileActionError::IntoItself:
        return QStringLiteral("intoItself");
    case FileActionError::SpecialFile:
        return QStringLiteral("specialFile");
    case FileActionError::OtherMount:
        return QStringLiteral("otherMount");
    case FileActionError::TooLarge:
        return QStringLiteral("tooLarge");
    case FileActionError::InsideReplaced:
        return QStringLiteral("insideReplaced");
    case FileActionError::TrashInReplaced:
        return QStringLiteral("trashInReplaced");
    case FileActionError::NeedsReplaced:
        return QStringLiteral("needsReplaced");
    case FileActionError::UsedByUndo:
        return QStringLiteral("usedByUndo");
    case FileActionError::NameNotPackable:
        return QStringLiteral("nameNotPackable");
    case FileActionError::NotInTrash:
        // The card tells of an undo that another program changed the files.
        return QStringLiteral("changed");
    case FileActionError::NothingToUndo:
    case FileActionError::UnknownList:
    case FileActionError::PartlyRemoved:
    case FileActionError::SourceKept:
    case FileActionError::OtherError:
        break;
    }
    return QStringLiteral("other");
}

QString textOf(TargetFolder folder)
{
    switch (folder) {
    case TargetFolder::AtItsPlace:
        break;
    case TargetFolder::Moved:
        return QStringLiteral("moved");
    case TargetFolder::Deleted:
        return QStringLiteral("deleted");
    case TargetFolder::NotFound:
        return QStringLiteral("notFound");
    }
    return {};
}

QString textOf(ReplacedState state)
{
    switch (state) {
    case ReplacedState::NotTold:
        break;
    case ReplacedState::InTrash:
        return QStringLiteral("seen");
    case ReplacedState::CanBeInTrash:
        return QStringLiteral("maybe");
    case ReplacedState::NotInTrash:
        return QStringLiteral("gone");
    }
    return {};
}

QString firstHidden(const QByteArrayList& names)
{
    return names.isEmpty() ? QString() : displayText(QString::fromUtf8(names.constFirst()));
}

/// The new one has a name, or only a hidden one.
bool hasNew(const FileActionFailure& failure)
{
    return !failure.newName.isEmpty() || failure.hasHiddenCopy;
}

/// What a copy, a move and the undo of a move have in common. `original` is the name that the new one should have.
QVariantMap outcomeOf(const FileActionFailure& failure, const QByteArray& original)
{
    QVariantMap values{{QStringLiteral("label"), labelOf(original)}};
    if (!failure.newName.isEmpty() && failure.newName != original) {
        values.insert(QStringLiteral("newLabel"), labelOf(failure.newName));
    }
    switch (failure.outcome) {
    case FileOutcome::BothStay:
        values.insert(QStringLiteral("original"), QStringLiteral("whole"));
        break;
    case FileOutcome::OriginalPartial:
        values.insert(QStringLiteral("original"), QStringLiteral("part"));
        values.insert(QStringLiteral("originalHasMore"), !failure.isNewComplete);
        break;
    case FileOutcome::OriginalGone:
        if (hasNew(failure)) {
            values.insert(QStringLiteral("original"), QStringLiteral("gone"));
            values.insert(QStringLiteral("isIncomplete"), !failure.isNewComplete);
            values.insert(QStringLiteral("originalCanBeThere"), failure.canOriginalBeThere);
        }
        break;
    case FileOutcome::Unchanged:
    case FileOutcome::NewPartial:
        break;
    }
    values.insert(QStringLiteral("isOriginalHidden"), failure.isOriginalHidden);
    values.insert(QStringLiteral("hasWriteError"), failure.writeError != FileActionError::NoError);
    values.insert(QStringLiteral("targetFolder"), textOf(failure.targetFolder));
    values.insert(QStringLiteral("oldInTrash"), textOf(failure.replacedState));
    return values;
}

QVariantMap ofTransferFailure(const FileActionFailure& failure)
{
    QVariantMap values = outcomeOf(failure, nameOf(failure.fileName));
    values.insert(QStringLiteral("fileName"), failure.fileName);
    QString cause = causeOf(failure.error);
    if (failure.outcome == FileOutcome::OriginalGone && !hasNew(failure)) {
        // Nobody can find the entry any more, also after a stop by the user.
        cause = failure.canOriginalBeThere ? QStringLiteral("other") : QStringLiteral("missing");
    }
    values.insert(QStringLiteral("cause"), cause);
    const QString original = values.value(QStringLiteral("original")).toString();
    const bool isHiddenNews = original == QLatin1String("gone") ? failure.hasHiddenCopy
        : original.isEmpty()                                    ? !failure.isOriginalHidden
                                                                : true;
    if (isHiddenNews) {
        values.insert(QStringLiteral("hiddenRest"), firstHidden(failure.hiddenNames));
    }
    return values;
}

/// The user stopped it, and each entry that it did not do is as before.
bool isPlainStop(const FileActionResult& result)
{
    return result.error == FileActionError::Canceled
        && std::ranges::all_of(result.failures, [](const FileActionFailure& failure) {
               return failure.error == FileActionError::Canceled && failure.outcome == FileOutcome::Unchanged
                   && failure.newName.isEmpty() && failure.hiddenNames.isEmpty()
                   && failure.writeError == FileActionError::NoError && failure.replacedState == ReplacedState::NotTold;
           });
}

/// How many entries have a name in the target folder, or can have one. The card takes off each one with
/// `originalHasMore`, so each of them is in it.
qsizetype countOfNew(const FileActionResult& result)
{
    return result.fileNames.size() + std::ranges::count_if(result.failures, [&](const FileActionFailure& failure) {
               if (failure.newName.isEmpty()) {
                   return failure.outcome == FileOutcome::OriginalPartial && !failure.isNewComplete;
               }
               return !result.fileNames.contains(failure.newName);
           });
}

QVariantMap ofPackEnd(const FileActionResult& result)
{
    QVariantMap values;
    if (result.failures.isEmpty()) {
        values.insert(QStringLiteral("cause"), causeOf(result.error));
        return values;
    }
    const FileActionFailure& failure = result.failures.constFirst();
    values.insert(QStringLiteral("cause"), causeOf(failure.error));
    values.insert(QStringLiteral("refusedLabel"), displayText(QString::fromUtf8(failure.refusedName)));
    values.insert(QStringLiteral("newLabel"), labelOf(failure.newName));
    values.insert(QStringLiteral("hiddenRest"), firstHidden(failure.hiddenNames));
    values.insert(QStringLiteral("targetFolder"), textOf(failure.targetFolder));
    return values;
}

/// The name of the folder, or nothing for the desktop.
QString placeOf(const QByteArray& folder, const QByteArray& desktop)
{
    return folder == desktop ? QString() : labelOf(folder);
}

QVariantMap ofMovedBack(const FileActionFailure& failure, const QByteArray& desktop)
{
    const bool isBack = !failure.newName.isEmpty();
    QVariantMap values = outcomeOf(failure, failure.oldName.isEmpty() ? nameOf(failure.fileName) : failure.oldName);
    values.insert(QStringLiteral("isBack"), isBack);
    if (!isBack) {
        values.remove(QStringLiteral("originalHasMore"));
    }
    if (failure.outcome == FileOutcome::OriginalGone) {
        // Also with no new one: both are gone then, and the user must know it.
        values.insert(QStringLiteral("original"), QStringLiteral("gone"));
        values.insert(QStringLiteral("originalCanBeThere"), failure.canOriginalBeThere);
    }
    values.insert(QStringLiteral("oldPlace"), placeOf(failure.oldFolder, desktop));
    values.insert(QStringLiteral("oldFolder"), failure.oldFolder);
    values.insert(QStringLiteral("hasHiddenCopy"), failure.hasHiddenCopy);
    if (!isBack && !failure.hasHiddenCopy && !failure.isOriginalHidden) {
        values.insert(QStringLiteral("hiddenRest"), firstHidden(failure.hiddenNames));
    }
    return values;
}

/// Why the first entry that is not back did not come back.
QString causeOfUndo(const FileActionFailure& failure)
{
    if (failure.error != FileActionError::NotInTrash) {
        return causeOf(failure.error);
    }
    switch (failure.replacedState) {
    case ReplacedState::CanBeInTrash:
    case ReplacedState::NotInTrash:
        return QStringLiteral("oldMissing");
    case ReplacedState::InTrash:
        return QStringLiteral("noTrash");
    case ReplacedState::NotTold:
        break;
    }
    return causeOf(failure.error);
}

} // namespace

QString undoOf(FileAction action)
{
    switch (action) {
    case FileAction::NewFolder:
        return QStringLiteral("newFolder");
    case FileAction::NewTextFile:
        return QStringLiteral("newFile");
    case FileAction::Rename:
        return QStringLiteral("rename");
    case FileAction::MakeLink:
        return QStringLiteral("newLink");
    case FileAction::MoveToTrash:
        return QStringLiteral("trash");
    case FileAction::Copy:
    case FileAction::Duplicate:
        return QStringLiteral("copy");
    case FileAction::Move:
        return QStringLiteral("move");
    case FileAction::Pack:
        return QStringLiteral("newArchive");
    case FileAction::NoAction:
    case FileAction::ListTrash:
    case FileAction::EmptyTrash:
        break;
    }
    return {};
}

QVariantMap ofTransfer(const Transfer& transfer)
{
    using Kind = Transfer::Kind;
    const bool isMove =
        transfer.kind == Kind::MoveHere || transfer.kind == Kind::MoveInto || transfer.kind == Kind::MovePathsInto;
    QVariantMap values{{QStringLiteral("isMove"), isMove},
                       {QStringLiteral("count"), transfer.entries.size()},
                       {QStringLiteral("label"), labelOf(transfer.entries.value(0))},
                       {QStringLiteral("place"), labelOf(transfer.folder)},
                       {QStringLiteral("value"), -1.0}};
    if (transfer.kind == Transfer::Kind::Pack) {
        values.insert(QStringLiteral("archive"), displayText(transfer.archive));
        values.insert(QStringLiteral("fileNames"), QVariantList(transfer.entries.cbegin(), transfer.entries.cend()));
    }
    return values;
}

QVariantMap ofProgress(const FileTransferProgress& progress, quint64 bytes, qint64 milliseconds)
{
    double value = -1;
    if (progress.isTotalKnown) {
        value = progress.bytesTotal > 0 ? double(progress.bytesDone) / double(progress.bytesTotal)
            : progress.entriesTotal > 0 ? double(progress.entriesDone) / double(progress.entriesTotal)
                                        : 0;
    }
    QString rate;
    // Before that, the number jumps.
    if (milliseconds >= 1000 && bytes > 0) {
        const auto perSecond = qint64(double(bytes) * 1000 / double(milliseconds));
        rate = QCoreApplication::translate("FileTaskValues", "%1/s")
                   .arg(QLocale().formattedDataSize(perSecond, 1, QLocale::DataSizeSIFormat));
    }
    return {{QStringLiteral("value"), std::clamp(value, -1.0, 1.0)},
            {QStringLiteral("current"), progress.label},
            {QStringLiteral("rate"), rate}};
}

std::optional<QVariantMap> ofEnd(const Transfer& transfer, const FileActionResult& result)
{
    if (result.error == FileActionError::NoError || isPlainStop(result)) {
        return {};
    }
    if (transfer.kind == Transfer::Kind::Pack) {
        QVariantMap values = ofPackEnd(result);
        values.insert(QStringLiteral("isEnded"), true);
        return values;
    }
    QVariantList failures;
    for (const FileActionFailure& failure : result.failures) {
        failures.append(ofTransferFailure(failure));
    }
    if (failures.isEmpty()) {
        // The call did not begin, so the error counts for each entry.
        for (const QByteArray& entry : transfer.entries) {
            failures.append(QVariantMap{{QStringLiteral("fileName"), entry},
                                        {QStringLiteral("label"), labelOf(entry)},
                                        {QStringLiteral("cause"), causeOf(result.error)}});
        }
    }
    return QVariantMap{{QStringLiteral("isEnded"), true},
                       {QStringLiteral("done"), countOfNew(result)},
                       {QStringLiteral("failures"), failures}};
}

std::optional<QVariantMap> ofUndo(const FileActionResult& result, const QByteArray& desktop)
{
    const QString undo = undoOf(result.action);
    if (!result.isUndo || result.error == FileActionError::NoError || undo.isEmpty() || isPlainStop(result)) {
        return {};
    }
    const bool isMove = result.action == FileAction::Move;
    // A move back can have an entry in both lists, when only the replaced file did not come back. A rename can have
    // one too, when the disk reports an error and the entry has its name. `fileName` is the one before the undo there.
    const QByteArrayList& doneNames = result.action == FileAction::Rename ? result.oldNames : result.fileNames;
    const auto isDone = [&](const FileActionFailure& failure) {
        return failure.error == FileActionError::PartlyRemoved || doneNames.contains(failure.fileName)
            || (isMove && !failure.newName.isEmpty());
    };
    QStringList partial;
    QVariantList failures;
    qsizetype done = result.fileNames.size();
    qsizetype missed = 0;
    QString cause = result.failures.isEmpty() ? causeOf(result.error) : QString();
    QString inTrash = result.canBeInTrash ? QStringLiteral("maybe") : QString();
    for (const FileActionFailure& failure : result.failures) {
        if (failure.error == FileActionError::PartlyRemoved) {
            partial.append(labelOf(failure.fileName));
        }
        if (isMove) {
            failures.append(ofMovedBack(failure, desktop));
        } else if (failure.replacedState != ReplacedState::NotTold) {
            failures.append(QVariantMap{{QStringLiteral("label"), labelOf(failure.fileName)},
                                        {QStringLiteral("oldInTrash"), textOf(failure.replacedState)}});
        }
        if (isDone(failure)) {
            done += isMove && !failure.newName.isEmpty() && !result.fileNames.contains(failure.fileName) ? 1 : 0;
            continue;
        }
        if (missed++ == 0) {
            cause = causeOfUndo(failure);
            inTrash = failure.isInTrash ? QStringLiteral("seen")
                : failure.canBeInTrash  ? QStringLiteral("maybe")
                                        : QString();
        }
    }
    const qsizetype count = result.count > 0 ? qsizetype(result.count)
        : result.failures.isEmpty()          ? result.undoNames.size()
                                             : done + missed;
    if (done >= count && failures.isEmpty() && partial.isEmpty()) {
        // The card has no text for it, and a row with no text has no button to close it.
        return {};
    }
    return QVariantMap{{QStringLiteral("undo"), undo},
                       {QStringLiteral("label"), labelOf(result.undoNames.value(0))},
                       {QStringLiteral("count"), std::max<qsizetype>(count, 1)},
                       {QStringLiteral("done"), done},
                       {QStringLiteral("cause"), cause},
                       {QStringLiteral("inTrash"), inTrash},
                       {QStringLiteral("partial"), partial},
                       {QStringLiteral("place"), isMove ? placeOf(result.undoFolder, desktop) : QString()},
                       {QStringLiteral("failures"), failures}};
}

std::optional<QVariantMap> ofRename(const QByteArrayList& names, const FileActionResult& result)
{
    if (result.isUndo || result.action != FileAction::Rename || result.error == FileActionError::NoError) {
        return {};
    }
    if (result.fileNames.size() >= names.size()) {
        // Each one has its new name, and the card has no text for that.
        return {};
    }
    const bool isOne = names.size() == 1;
    return QVariantMap{
        {QStringLiteral("isRename"), true},
        {QStringLiteral("count"), names.size()},
        {QStringLiteral("done"), result.fileNames.size()},
        {QStringLiteral("label"), isOne ? labelOf(names.constFirst()) : QString()},
        {QStringLiteral("cause"),
         isOne && result.error == FileActionError::Exists ? QStringLiteral("nameTaken") : causeOf(result.error)}};
}

/// The dialog tells it, and not the card.
static bool staysForNoTrash(const FileActionFailure& failure)
{
    return failure.error == FileActionError::NoTrash && !failure.canBeInTrash;
}

QByteArrayList withNoTrash(const QByteArrayList& names, const FileActionResult& result)
{
    if (result.isUndo || result.error == FileActionError::NoError) {
        return {};
    }
    if (result.failures.isEmpty()) {
        return result.error == FileActionError::NoTrash ? names : QByteArrayList();
    }
    QByteArrayList missed;
    for (const FileActionFailure& failure : result.failures) {
        if (staysForNoTrash(failure)) {
            missed.append(failure.fileName);
        }
    }
    return missed;
}

std::optional<QVariantMap> ofTrash(const QByteArrayList& names, const QStringList& labels,
                                   const FileActionResult& result)
{
    if (result.isUndo || result.action != FileAction::MoveToTrash || result.error == FileActionError::NoError) {
        return {};
    }
    const auto labelAt = [&](const QByteArray& name) {
        const QString label = labels.value(names.indexOf(name));
        return label.isEmpty() ? labelOf(name) : label;
    };
    QString cause;
    QStringList unsure;
    qsizetype failed = 0;
    for (const FileActionFailure& failure : result.failures) {
        if (staysForNoTrash(failure)) {
            continue;
        }
        if (failed++ == 0) {
            cause = failure.error == FileActionError::NoTrash ? QStringLiteral("other") : causeOf(failure.error);
        }
        if (failure.canBeInTrash) {
            unsure.append(labelAt(failure.fileName));
        }
    }
    if (result.failures.isEmpty() && result.error != FileActionError::NoTrash) {
        // The call did not begin, so the error counts for each entry.
        failed = names.size();
        cause = causeOf(result.error);
    }
    if (failed == 0) {
        return {};
    }
    return QVariantMap{{QStringLiteral("isTrash"), true},
                       {QStringLiteral("count"), names.size()},
                       {QStringLiteral("failed"), failed},
                       {QStringLiteral("label"), names.size() == 1 ? labelAt(names.constFirst()) : QString()},
                       {QStringLiteral("cause"), cause},
                       {QStringLiteral("unsure"), unsure}};
}

std::optional<QVariantMap> ofEmptyTrash(quint64 count, const FileActionResult& result)
{
    if (result.failures.isEmpty()
        || std::ranges::contains(result.failures, FileActionError::Canceled, &FileActionFailure::error)) {
        return {};
    }
    QVariantList failures;
    for (const FileActionFailure& failure : result.failures) {
        failures.append(QVariantMap{{QStringLiteral("label"), labelOf(failure.fileName)},
                                    {QStringLiteral("cause"), causeOf(failure.error)},
                                    {QStringLiteral("isInTrash"), failure.isInTrash},
                                    {QStringLiteral("isUnsure"), failure.isUnsure}});
    }
    return QVariantMap{{QStringLiteral("isEmptyTrash"), true},
                       {QStringLiteral("count"), count},
                       {QStringLiteral("failures"), failures}};
}

std::optional<QVariantMap> ofLink(const QString& link, const QString& label, const FileActionResult& result)
{
    if (result.error == FileActionError::NoError || result.error == FileActionError::Canceled) {
        return {};
    }
    return QVariantMap{{QStringLiteral("link"), link},
                       {QStringLiteral("label"), label},
                       {QStringLiteral("cause"), causeOf(result.error)}};
}

static QString causeOf(AppLinks::Error error)
{
    switch (error) {
    case AppLinks::Error::InvalidName:
        return QStringLiteral("invalidName");
    case AppLinks::Error::FileMissing:
        return QStringLiteral("missing");
    case AppLinks::Error::FolderUnusable:
        return QStringLiteral("folderUnusable");
    case AppLinks::Error::NoPermission:
        return QStringLiteral("noPermission");
    case AppLinks::Error::ReadOnlyDisk:
        return QStringLiteral("readOnlyDisk");
    case AppLinks::Error::DiskFull:
        return QStringLiteral("diskFull");
    default:
        return QStringLiteral("other");
    }
}

QVariantMap ofLink(const QString& link, const QString& label, AppLinks::Error error)
{
    return {{QStringLiteral("link"), link},
            {QStringLiteral("label"), label},
            {QStringLiteral("cause"), causeOf(error)}};
}

std::optional<QVariantMap> ofNew(const QString& make, const QByteArray& fileName, const FileActionResult& result)
{
    const bool isPlain = result.fileName.isEmpty() && result.hiddenNames.isEmpty();
    if (result.error == FileActionError::NoError || (result.error == FileActionError::Canceled && isPlain)) {
        return {};
    }
    QVariantMap values{{QStringLiteral("make"), make}, {QStringLiteral("cause"), causeOf(result.error)}};
    if (!fileName.isEmpty()) {
        values.insert(QStringLiteral("label"), labelOf(fileName));
        values.insert(QStringLiteral("newLabel"), labelOf(result.fileName));
        values.insert(QStringLiteral("hiddenRest"), firstHidden(result.hiddenNames));
    }
    return values;
}

/// `isInFolder` tells that the entry itself is there.
static QString openCauseOf(FileOpener::Error error, bool isInFolder)
{
    using Error = FileOpener::Error;
    switch (error) {
    case Error::ProgramMissing:
        return QStringLiteral("noProgram");
    case Error::NoTerminal:
        return QStringLiteral("noTerminal");
    case Error::FileMissing:
        return isInFolder ? QStringLiteral("targetMissing") : QStringLiteral("missing");
    case Error::NoPermission:
        return QStringLiteral("noPermission");
    case Error::FolderUnusable:
        return QStringLiteral("folderUnusable");
    default:
        return QStringLiteral("other");
    }
}

std::optional<QVariantMap> ofOpen(const QList<FileOpenFailure>& failures, qsizetype count,
                                  const std::function<OpenedEntry(const QByteArray& name)>& entryOf)
{
    using Error = FileOpener::Error;
    const auto isShown = [](const FileOpenFailure& failure) {
        return failure.error != Error::NoApp;
    };
    const auto first = std::ranges::find_if(failures, isShown);
    if (first == failures.cend()) {
        return {};
    }
    const OpenedEntry entry = entryOf(first->fileName);
    return QVariantMap{{QStringLiteral("open"), entry.isAppLink ? QStringLiteral("app") : QStringLiteral("file")},
                       {QStringLiteral("count"), count},
                       {QStringLiteral("failed"), std::ranges::count_if(failures, isShown)},
                       {QStringLiteral("label"), entry.label},
                       {QStringLiteral("appName"), first->appName},
                       {QStringLiteral("cause"), openCauseOf(first->error, entry.isInFolder)}};
}

QVariantMap ofApp(const QString& appName, FileOpener::Error error)
{
    return {{QStringLiteral("open"), QStringLiteral("app")},
            {QStringLiteral("count"), 1},
            {QStringLiteral("failed"), 1},
            {QStringLiteral("label"), displayText(appName)},
            {QStringLiteral("cause"), openCauseOf(error, true)}};
}

QVariantMap ofFolder(const FileOpenFailure& failure)
{
    return {{QStringLiteral("open"), QStringLiteral("file")},
            {QStringLiteral("count"), 1},
            {QStringLiteral("failed"), 1},
            {QStringLiteral("label"), labelOf(QDir::cleanPath(QFile::decodeName(failure.fileName)).toUtf8())},
            {QStringLiteral("appName"), failure.appName},
            {QStringLiteral("cause"), openCauseOf(failure.error, true)}};
}

QVariantMap ofAddress(const QUrl& address, const FileOpenFailure& failure, const QString& trashLabel)
{
    using Error = FileOpener::Error;
    const bool isTrash = address.scheme() == QLatin1String("trash");
    if (!isTrash && !address.isLocalFile()) {
        return {{QStringLiteral("open"), QStringLiteral("webPage")},
                {QStringLiteral("cause"),
                 failure.error == Error::NoApp ? QStringLiteral("noApp") : QStringLiteral("other")}};
    }
    // The texts of "missing" and "folderUnusable" are about the desktop folder.
    const bool isForAnyFolder = failure.error == Error::ProgramMissing || failure.error == Error::NoTerminal;
    return {{QStringLiteral("open"), QStringLiteral("file")},
            {QStringLiteral("count"), 1},
            {QStringLiteral("failed"), 1},
            {QStringLiteral("label"), isTrash ? trashLabel : labelOf(QDir::cleanPath(address.toLocalFile()).toUtf8())},
            {QStringLiteral("appName"), failure.appName},
            {QStringLiteral("cause"), openCauseOf(isForAnyFolder ? failure.error : Error::OtherError, true)}};
}

QVariantMap ofDefaultApp(const QString& appName, FileOpener::Error error)
{
    const auto cause = [error] {
        switch (error) {
        case FileOpener::Error::NoPermission:
            return QStringLiteral("noPermission");
        case FileOpener::Error::ReadOnlyDisk:
            return QStringLiteral("readOnlyDisk");
        case FileOpener::Error::DiskFull:
            return QStringLiteral("diskFull");
        default:
            return QStringLiteral("other");
        }
    };
    return {{QStringLiteral("setting"), QStringLiteral("defaultApp")},
            {QStringLiteral("label"), appName},
            {QStringLiteral("cause"), cause()}};
}

QVariantMap ofLaunching(const QString& appName, AppLinks::Error error)
{
    return {{QStringLiteral("setting"), QStringLiteral("launching")},
            {QStringLiteral("label"), appName},
            {QStringLiteral("cause"), causeOf(error)}};
}

QVariantMap ofWallpaper(const QString& label, const PhosphorShellPicker::WallpaperError& error)
{
    using PhosphorShellPicker::WallpaperProblem;
    using SaveProblem = PhosphorTheme::AppearanceStore::SaveProblem;
    const auto cause = [&] {
        if (error.problem == WallpaperProblem::NotAnImage) {
            return error.isMissing ? QStringLiteral("missing") : QStringLiteral("notShown");
        }
        switch (error.saveProblem) {
        case SaveProblem::DiskFull:
            return QStringLiteral("diskFull");
        case SaveProblem::ReadOnlyDisk:
            return QStringLiteral("readOnlyDisk");
        case SaveProblem::NoPermission:
            return QStringLiteral("noPermission");
        case SaveProblem::NoProblem:
        case SaveProblem::OtherProblem:
            break;
        }
        return QStringLiteral("other");
    };
    return {{QStringLiteral("isWallpaper"), true},
            {QStringLiteral("label"), label},
            {QStringLiteral("cause"), cause()}};
}

QVariantMap ofTerminal(const FileOpenFailure& failure, const QString& folder)
{
    return {{QStringLiteral("open"), QStringLiteral("terminal")},
            {QStringLiteral("label"), folder},
            {QStringLiteral("appName"), failure.appName},
            {QStringLiteral("cause"), openCauseOf(failure.error, true)}};
}

} // namespace PhosphorShellApp::FileTaskValues
