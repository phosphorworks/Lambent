// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// The values for the card of the copies and moves. The first part maps results as plain data. The second part runs
// real actions in a temporary folder, which is also the home folder.

#include "DesktopItems.h"
#include "DesktopSettings.h"
#include "DesktopTasks.h"

#include <PhosphorShellPicker/AppearanceLibrary.h>
#include <PhosphorTheme/AppearanceStore.h>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLocale>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;
using namespace PhosphorServiceFiles;
namespace Values = PhosphorShellApp::FileTaskValues;
using PhosphorShellApp::DesktopItems;
using PhosphorShellApp::DesktopSettings;
using PhosphorShellApp::DesktopTasks;
using Values::Transfer;

namespace {

const Transfer kMove{.kind = Transfer::Kind::MoveHere, .entries = {"/other/a.txt"}};

FileActionFailure failureOf(const QByteArray& name, FileActionError error)
{
    FileActionFailure failure;
    failure.fileName = name;
    failure.error = error;
    return failure;
}

FileActionResult failed(const FileActionFailure& failure)
{
    FileActionResult result;
    result.action = FileAction::Move;
    result.error = failure.error;
    result.failures = {failure};
    return result;
}

/// The values of the one failure at the end of `kMove`.
QVariantMap endOf(const FileActionFailure& failure)
{
    const std::optional<QVariantMap> end = Values::ofEnd(kMove, failed(failure));
    return end ? end->value(u"failures"_s).toList().value(0).toMap() : QVariantMap();
}

} // namespace

class TestDesktopTasks : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_home;
    std::unique_ptr<DesktopSettings> m_settings;
    std::unique_ptr<DesktopItems> m_items;
    std::unique_ptr<FileActions> m_actions;
    std::unique_ptr<DesktopTasks> m_tasks;

    void write(const QString& path, const QByteArray& content = "x")
    {
        QFile file(m_home->filePath(path));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(content), content.size());
    }
    [[nodiscard]] QByteArray pathOf(const QString& name) const
    {
        return QFile::encodeName(m_home->filePath(name));
    }
    [[nodiscard]] QVariantMap first() const
    {
        return m_tasks->tasks().value(0).toMap();
    }
    [[nodiscard]] FileConflict conflict() const
    {
        return m_tasks->conflict().value<FileConflict>();
    }

private Q_SLOTS:
    void init()
    {
        QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
        m_home = std::make_unique<QTemporaryDir>();
        for (const char* const folder : {"Desktop", "other", "config", "data", "cache", "state"}) {
            QVERIFY(QDir(m_home->path()).mkdir(QString::fromLatin1(folder)));
        }
        write(u"config/user-dirs.dirs"_s, "XDG_DESKTOP_DIR=\"$HOME/Desktop\"\n");
        qputenv("HOME", QFile::encodeName(m_home->path()));
        qputenv("XDG_CONFIG_HOME", pathOf(u"config"_s));
        qputenv("XDG_DATA_HOME", pathOf(u"data"_s));
        qputenv("XDG_CACHE_HOME", pathOf(u"cache"_s));
        qputenv("XDG_STATE_HOME", pathOf(u"state"_s));
        // The library looks for no trash on the real disks, and stops the test at a path outside of this folder.
        write(u"mountinfo"_s, "");
        qputenv("PHOSPHOR_SERVICE_FILES_TEST_ROOT", QFile::encodeName(m_home->path()));
        m_settings = std::make_unique<DesktopSettings>(m_home->filePath(u"desktop.json"_s));
        m_items = std::make_unique<DesktopItems>(*m_settings, m_home->filePath(u"state/allowed.json"_s));
        QVERIFY(m_items->files().folder().startsWith(m_home->path() + u'/'));
        m_actions = std::make_unique<FileActions>();
        m_actions->setFolder(m_items->files().folder());
        m_tasks = std::make_unique<DesktopTasks>(*m_actions, *m_items);
    }
    void cleanup()
    {
        m_tasks.reset();
        m_actions.reset();
        m_items.reset();
        m_settings.reset();
    }

    // --- The values ---

    void causes_data()
    {
        QTest::addColumn<FileActionError>("error");
        QTest::addColumn<QString>("cause");
        QTest::newRow("full disk") << FileActionError::DiskFull << u"diskFull"_s;
        QTest::newRow("no permission") << FileActionError::NoPermission << u"noPermission"_s;
        QTest::newRow("another file") << FileActionError::ChangedSince << u"changed"_s;
        QTest::newRow("gone") << FileActionError::SourceMissing << u"missing"_s;
        QTest::newRow("into itself") << FileActionError::IntoItself << u"intoItself"_s;
        QTest::newRow("no cause of its own") << FileActionError::OtherError << u"other"_s;
    }
    void causes()
    {
        QFETCH(const FileActionError, error);
        QFETCH(const QString, cause);
        const QVariantMap values = endOf(failureOf("/other/a.txt", error));
        QCOMPARE(values.value(u"cause"_s).toString(), cause);
        QCOMPARE(values.value(u"label"_s).toString(), u"a.txt"_s);
        QCOMPARE(values.value(u"fileName"_s).toByteArray(), "/other/a.txt");
        QVERIFY(!values.contains(u"original"_s));
    }

    void whatIsLeftOfTheOriginal()
    {
        FileActionFailure failure = failureOf("/other/a.txt", FileActionError::SourceKept);
        failure.newName = "a 2.txt";
        failure.outcome = FileOutcome::BothStay;
        QVariantMap values = endOf(failure);
        QCOMPARE(values.value(u"original"_s).toString(), u"whole"_s);
        QCOMPARE(values.value(u"newLabel"_s).toString(), u"a 2.txt"_s);

        failure.outcome = FileOutcome::OriginalPartial;
        values = endOf(failure);
        QCOMPARE(values.value(u"original"_s).toString(), u"part"_s);
        QCOMPARE(values.value(u"originalHasMore"_s).toBool(), true);
        failure.isNewComplete = true;
        QCOMPARE(endOf(failure).value(u"originalHasMore"_s).toBool(), false);

        failure.outcome = FileOutcome::OriginalGone;
        values = endOf(failure);
        QCOMPARE(values.value(u"original"_s).toString(), u"gone"_s);
        QCOMPARE(values.value(u"isIncomplete"_s).toBool(), false);

        // Without a new one, the file is lost. The card must not tell where the copy is.
        failure.newName.clear();
        values = endOf(failure);
        QVERIFY(!values.contains(u"original"_s));
        QCOMPARE(values.value(u"cause"_s).toString(), u"missing"_s);
        failure.canOriginalBeThere = true;
        QCOMPARE(endOf(failure).value(u"cause"_s).toString(), u"other"_s);

        // The copy has only a hidden name, and the user needs it.
        failure.hasHiddenCopy = true;
        failure.hiddenNames = {".phosphor-1"};
        values = endOf(failure);
        QCOMPARE(values.value(u"original"_s).toString(), u"gone"_s);
        QCOMPARE(values.value(u"hiddenRest"_s).toString(), u".phosphor-1"_s);
    }

    /// The card takes each entry with `originalHasMore` off `done`.
    void theCountHasEachDoubtfulOne()
    {
        FileActionFailure failure = failureOf("/other/b", FileActionError::SourceKept);
        failure.outcome = FileOutcome::OriginalPartial;
        FileActionResult result = failed(failure);
        result.fileNames = {"a"};
        QCOMPARE(Values::ofEnd(kMove, result)->value(u"done"_s).toInt(), 2);
        result.failures[0].isNewComplete = true;
        QCOMPARE(Values::ofEnd(kMove, result)->value(u"done"_s).toInt(), 1);
    }

    void aStopByTheUser()
    {
        FileActionFailure failure = failureOf("/other/a.txt", FileActionError::Canceled);
        QVERIFY(!Values::ofEnd(kMove, failed(failure)));
        failure.hiddenNames = {".phosphor-1"};
        QCOMPARE(endOf(failure).value(u"cause"_s).toString(), u"canceled"_s);
        QCOMPARE(endOf(failure).value(u"hiddenRest"_s).toString(), u".phosphor-1"_s);
    }

    void aCallThatDidNotBegin()
    {
        FileActionResult result;
        result.error = FileActionError::FolderUnusable;
        const Transfer two{.kind = Transfer::Kind::CopyHere, .entries = {"/other/a", "/other/b"}};
        const std::optional<QVariantMap> end = Values::ofEnd(two, result);
        QVERIFY(end);
        QCOMPARE(end->value(u"done"_s).toInt(), 0);
        const QVariantList failures = end->value(u"failures"_s).toList();
        QCOMPARE(failures.size(), 2);
        QCOMPARE(failures[1].toMap().value(u"label"_s).toString(), u"b"_s);
        QCOMPARE(failures[1].toMap().value(u"cause"_s).toString(), u"folderUnusable"_s);
    }

    void progress()
    {
        FileTransferProgress progress;
        progress.label = u"a.txt"_s;
        QCOMPARE(Values::ofProgress(progress, 0, 100).value(u"value"_s).toDouble(), -1.0);
        progress.isTotalKnown = true;
        progress.bytesDone = 2'000'000;
        progress.bytesTotal = 8'000'000;
        QVariantMap values = Values::ofProgress(progress, 2'000'000, 999);
        QCOMPARE(values.value(u"value"_s).toDouble(), 0.25);
        QCOMPARE(values.value(u"rate"_s).toString(), QString());
        values = Values::ofProgress(progress, 2'000'000, 2000);
        QCOMPARE(values.value(u"rate"_s).toString(), u"1.0 MB/s"_s);
        QCOMPARE(values.value(u"current"_s).toString(), u"a.txt"_s);
    }

    void undoOfATrash()
    {
        FileActionResult result;
        result.action = FileAction::MoveToTrash;
        result.isUndo = true;
        QVERIFY(!Values::ofUndo(result, "/desk"));
        result.error = FileActionError::PartlyRemoved;
        result.undoNames = {"a", "b"};
        // The library gives an entry that came back in part in both lists.
        result.fileNames = {"a"};
        const FileActionFailure part = failureOf("a", FileActionError::PartlyRemoved);
        FileActionFailure rest = failureOf("b", FileActionError::NoPermission);
        rest.isInTrash = true;
        result.failures = {part, rest};
        const std::optional<QVariantMap> values = Values::ofUndo(result, "/desk");
        QVERIFY(values);
        QCOMPARE(values->value(u"undo"_s).toString(), u"trash"_s);
        QCOMPARE(values->value(u"partial"_s).toStringList(), QStringList{u"a"_s});
        QCOMPARE(values->value(u"count"_s).toInt(), 2);
        QCOMPARE(values->value(u"done"_s).toInt(), 1);
        QCOMPARE(values->value(u"cause"_s).toString(), u"noPermission"_s);
        QCOMPARE(values->value(u"inTrash"_s).toString(), u"seen"_s);
    }

    /// Another program took the file away during the copy back, so both are gone.
    void undoOfAMoveThatLostTheFile()
    {
        FileActionFailure failure = failureOf("a.txt", FileActionError::SourceMissing);
        failure.outcome = FileOutcome::OriginalGone;
        failure.oldName = "a.txt";
        failure.oldFolder = "/other";
        FileActionResult result = failed(failure);
        result.isUndo = true;
        result.undoNames = {"a.txt"};
        result.count = 1;
        const auto first = [&] {
            return Values::ofUndo(result, "/desk")->value(u"failures"_s).toList().value(0).toMap();
        };
        QCOMPARE(first().value(u"isBack"_s).toBool(), false);
        QCOMPARE(first().value(u"original"_s).toString(), u"gone"_s);
        QCOMPARE(first().value(u"originalCanBeThere"_s).toBool(), false);
        QVERIFY(!first().contains(u"isIncomplete"_s));
        result.failures[0].canOriginalBeThere = true;
        QCOMPARE(first().value(u"originalCanBeThere"_s).toBool(), true);
    }

    /// The card names each folder but the desktop, so the user looks at the right place for the file that stays.
    void thePlacesOfAnUndo()
    {
        FileActionFailure failure = failureOf("a.txt", FileActionError::SourceKept);
        failure.outcome = FileOutcome::BothStay;
        failure.newName = "a.txt";
        failure.oldName = "a.txt";
        failure.oldFolder = "/desk";
        FileActionResult result = failed(failure);
        result.isUndo = true;
        result.undoNames = {"a.txt"};
        result.count = 1;
        result.undoFolder = "/desk/USB";
        QVariantMap values = *Values::ofUndo(result, "/desk");
        QCOMPARE(values.value(u"place"_s).toString(), u"USB"_s);
        QCOMPARE(values.value(u"failures"_s).toList().value(0).toMap().value(u"oldPlace"_s).toString(), QString());
        result.undoFolder = "/desk";
        result.failures[0].oldFolder = "/other";
        values = *Values::ofUndo(result, "/desk");
        QCOMPARE(values.value(u"place"_s).toString(), QString());
        QCOMPARE(values.value(u"failures"_s).toList().value(0).toMap().value(u"oldPlace"_s).toString(), u"other"_s);
    }

    /// The disk reported an error for an entry that has its name again.
    void undoOfARename()
    {
        FileActionResult result;
        result.action = FileAction::Rename;
        result.isUndo = true;
        result.error = FileActionError::OtherError;
        result.undoNames = {"new 1", "new 2"};
        result.fileNames = {"old 1", "old 2"};
        result.oldNames = {"new 1", "new 2"};
        result.failures = {failureOf("new 2", FileActionError::OtherError)};
        // The card has no text for it, so there is no row that stays for ever.
        QVERIFY(!Values::ofUndo(result, "/desk"));
        result.fileNames.removeLast();
        result.oldNames.removeLast();
        const std::optional<QVariantMap> values = Values::ofUndo(result, "/desk");
        QVERIFY(values);
        QCOMPARE(values->value(u"count"_s).toInt(), 2);
        QCOMPARE(values->value(u"done"_s).toInt(), 1);
        QCOMPARE(values->value(u"cause"_s).toString(), u"other"_s);
    }

    void severalNewNames()
    {
        FileActionResult result;
        result.action = FileAction::Rename;
        result.error = FileActionError::OtherError;
        result.fileNames = {"x 1"};
        QCOMPARE(Values::ofRename({"a", "b"}, result)->value(u"done"_s).toInt(), 1);
        result.fileNames = {"x 1", "x 2"};
        QVERIFY(!Values::ofRename({"a", "b"}, result));
    }

    void openedFiles()
    {
        const auto entryOf = [](const QByteArray& name) {
            return Values::OpenedEntry{.label = QString::fromUtf8(name),
                                       .isInFolder = name == "link",
                                       .isAppLink = name == "app"};
        };
        using Error = FileOpener::Error;
        // Each of these gets a question of its own.
        QVERIFY(!Values::ofOpen({{"a", Error::NoApp, {}}}, 1, entryOf));
        std::optional<QVariantMap> values =
            Values::ofOpen({{"a", Error::NoApp, {}}, {"link", Error::FileMissing, {}}}, 3, entryOf);
        QVERIFY(values);
        QCOMPARE(values->value(u"failed"_s).toInt(), 1);
        QCOMPARE(values->value(u"count"_s).toInt(), 3);
        QCOMPARE(values->value(u"cause"_s).toString(), u"targetMissing"_s);
        values = Values::ofOpen({{"gone", Error::FileMissing, {}}}, 1, entryOf);
        QCOMPARE(values->value(u"cause"_s).toString(), u"missing"_s);
        QCOMPARE(values->value(u"open"_s).toString(), u"file"_s);
        values = Values::ofOpen({{"app", Error::ProgramMissing, {}, u"Editor"_s}}, 1, entryOf);
        QCOMPARE(values->value(u"cause"_s).toString(), u"noProgram"_s);
        QCOMPARE(values->value(u"open"_s).toString(), u"app"_s);
        QCOMPARE(values->value(u"appName"_s).toString(), u"Editor"_s);
    }

    void aFolderThatDoesNotOpen()
    {
        using Error = FileOpener::Error;
        QCOMPARE(Values::ofTerminal({"/home/maya/Desktop", Error::NoTerminal, {}, u"zsh"_s}, u"Projects"_s),
                 (QVariantMap{{u"open"_s, u"terminal"_s},
                              {u"label"_s, u"Projects"_s},
                              {u"appName"_s, u"zsh"_s},
                              {u"cause"_s, u"noTerminal"_s}}));
        QVariantMap values = Values::ofFolder({"/home/maya/Desktop/", Error::ProgramMissing, {}, u"Files"_s});
        QCOMPARE(values,
                 (QVariantMap{{u"open"_s, u"file"_s},
                              {u"count"_s, 1},
                              {u"failed"_s, 1},
                              {u"label"_s, u"Desktop"_s},
                              {u"appName"_s, u"Files"_s},
                              {u"cause"_s, u"noProgram"_s}}));
        // No question comes for a folder that no app opens, so the card tells it.
        for (const auto& [error, cause] :
             {std::pair(Error::NoApp, u"other"_s), std::pair(Error::FolderUnusable, u"folderUnusable"_s),
              std::pair(Error::ProgramMissing, u"noProgram"_s)}) {
            values = Values::ofFolder({"/home/maya/Desktop", error, {}});
            QCOMPARE(values.value(u"cause"_s).toString(), cause);
        }
    }

    // --- The tasks ---

    void whatIsNotInTheTrash()
    {
        FileActionResult result;
        result.action = FileAction::MoveToTrash;
        const QByteArrayList names{"a", "b.desktop", "c", "d"};
        const QStringList labels{u"a"_s, u"My b"_s, u"c"_s, u"d"_s};
        QVERIFY(!Values::ofTrash(names, labels, result));
        // The dialog tells these, and no card.
        result.error = FileActionError::NoTrash;
        result.failures = {failureOf("a", FileActionError::NoTrash)};
        QVERIFY(!Values::ofTrash(names, labels, result));
        FileActionFailure unsure = failureOf("b.desktop", FileActionError::NoTrash);
        unsure.canBeInTrash = true;
        result.failures += {unsure, failureOf("c", FileActionError::NoPermission)};
        QCOMPARE(Values::ofTrash(names, labels, result),
                 (QVariantMap{{u"isTrash"_s, true},
                              {u"count"_s, 4},
                              {u"failed"_s, 2},
                              {u"label"_s, QString()},
                              {u"cause"_s, u"other"_s},
                              {u"unsure"_s, QStringList{u"My b"_s}}}));
        // The call did not begin.
        result.failures.clear();
        result.error = FileActionError::FolderUnusable;
        const std::optional<QVariantMap> none = Values::ofTrash({"b.desktop"}, {u"My b"_s}, result);
        QVERIFY(none);
        QCOMPARE(none->value(u"failed"_s).toInt(), 1);
        QCOMPARE(none->value(u"label"_s).toString(), u"My b"_s);
        QCOMPARE(none->value(u"cause"_s).toString(), u"folderUnusable"_s);
        // The undo has a card of its own.
        result.isUndo = true;
        QVERIFY(!Values::ofTrash({"b.desktop"}, {u"My b"_s}, result));
    }

    void whatHasNoTrash()
    {
        const QByteArrayList names{"a", "b", "c"};
        FileActionResult result;
        result.action = FileAction::MoveToTrash;
        QCOMPARE(Values::withNoTrash(names, result), QByteArrayList());
        result.error = FileActionError::NoTrash;
        QCOMPARE(Values::withNoTrash(names, result), names);
        // Nobody knows where that one is, so the card tells it.
        FileActionFailure unsure = failureOf("b", FileActionError::NoTrash);
        unsure.canBeInTrash = true;
        result.failures = {failureOf("a", FileActionError::NoPermission), unsure,
                           failureOf("c", FileActionError::NoTrash)};
        QCOMPARE(Values::withNoTrash(names, result), QByteArrayList{"c"});
        result.isUndo = true;
        QCOMPARE(Values::withNoTrash(names, result), QByteArrayList());
    }

    void theFolderOfATransfer()
    {
        using Kind = Values::Transfer::Kind;
        const auto values = [](Kind kind) {
            return Values::ofTransfer({.kind = kind, .entries = {"/a/b.txt"}, .folder = "Work"});
        };
        for (const Kind kind : {Kind::CopyInto, Kind::CopyPathsInto}) {
            QCOMPARE(values(kind).value(u"isMove"_s), QVariant(false));
            QCOMPARE(values(kind).value(u"place"_s).toString(), u"Work"_s);
        }
        for (const Kind kind : {Kind::MoveInto, Kind::MovePathsInto}) {
            QCOMPARE(values(kind).value(u"isMove"_s), QVariant(true));
            QCOMPARE(values(kind).value(u"label"_s).toString(), u"b.txt"_s);
        }
    }
    void aNewLinkOfTheMenu_data()
    {
        QTest::addColumn<AppLinks::Error>("error");
        QTest::addColumn<QString>("cause");
        QTest::newRow("full disk") << AppLinks::Error::DiskFull << u"diskFull"_s;
        QTest::newRow("read-only disk") << AppLinks::Error::ReadOnlyDisk << u"readOnlyDisk"_s;
        QTest::newRow("no permission") << AppLinks::Error::NoPermission << u"noPermission"_s;
        QTest::newRow("no folder") << AppLinks::Error::FolderUnusable << u"folderUnusable"_s;
        QTest::newRow("gone") << AppLinks::Error::FileMissing << u"missing"_s;
        QTest::newRow("name") << AppLinks::Error::InvalidName << u"invalidName"_s;
        QTest::newRow("no cause of its own") << AppLinks::Error::RefusedAddress << u"other"_s;
    }
    void aNewLinkOfTheMenu()
    {
        QFETCH(const AppLinks::Error, error);
        QFETCH(const QString, cause);
        const QVariantMap expected{{u"link"_s, u"app"_s}, {u"label"_s, u"Kate"_s}, {u"cause"_s, cause}};
        QCOMPARE(Values::ofLink(u"app"_s, u"Kate"_s, error), expected);
    }
    void whatStaysInTheTrash()
    {
        FileActionResult result;
        result.action = FileAction::EmptyTrash;
        QVERIFY(!Values::ofEmptyTrash(3, result));
        FileActionFailure seen = failureOf("a\nb.txt", FileActionError::NoPermission);
        seen.isInTrash = true;
        FileActionFailure unsure = failureOf("c.txt", FileActionError::UsedByUndo);
        unsure.isUnsure = true;
        result.error = seen.error;
        result.failures = {seen, unsure};
        const std::optional<QVariantMap> values = Values::ofEmptyTrash(3, result);
        QVERIFY(values);
        QCOMPARE(values->value(u"isEmptyTrash"_s).toBool(), true);
        QCOMPARE(values->value(u"count"_s).toInt(), 3);
        const QVariantList failures = values->value(u"failures"_s).toList();
        QCOMPARE(failures.size(), 2);
        const QVariantMap first = failures.at(0).toMap();
        QVERIFY(!first.value(u"label"_s).toString().contains(u'\n'));
        QCOMPARE(first.value(u"cause"_s).toString(), u"noPermission"_s);
        QCOMPARE(first.value(u"isInTrash"_s).toBool(), true);
        QCOMPARE(first.value(u"isUnsure"_s).toBool(), false);
        const QVariantMap second = failures.at(1).toMap();
        QCOMPARE(second.value(u"cause"_s).toString(), u"usedByUndo"_s);
        QCOMPARE(second.value(u"isInTrash"_s).toBool(), false);
        QCOMPARE(second.value(u"isUnsure"_s).toBool(), true);
        // After a stop, nobody knows how many items stay.
        result.failures.append(failureOf("d.txt", FileActionError::Canceled));
        QVERIFY(!Values::ofEmptyTrash(3, result));
    }
    void aLinkToAnIcon()
    {
        write(u"Desktop/notes.txt"_s);
        QTRY_VERIFY(m_items->files().rowOf("notes.txt") >= 0);
        QSignalSpy placed(m_tasks.get(), &DesktopTasks::placedBeside);
        m_tasks->makeLink("notes.txt");
        QTRY_COMPARE(placed.size(), 1);
        QCOMPARE(placed.at(0).at(0).value<QByteArrayList>(), QByteArrayList{"Link to notes.txt"});
        QCOMPARE(placed.at(0).at(1).value<QByteArrayList>(), QByteArrayList{"notes.txt"});
        QCOMPARE(QFile::symLinkTarget(m_home->filePath(u"Desktop/Link to notes.txt"_s)),
                 m_items->files().folder() + u"/notes.txt"_s);
        // The name is taken now.
        m_tasks->makeLink("notes.txt");
        QTRY_COMPARE(placed.size(), 2);
        QVERIFY(m_tasks->tasks().isEmpty());
        m_tasks->makeLink("gone.txt");
        QTRY_COMPARE(m_tasks->tasks().size(), 1);
        QCOMPARE(first().value(u"link"_s).toString(), u"file"_s);
        QCOMPARE(first().value(u"label"_s).toString(), u"gone.txt"_s);
        QCOMPARE(first().value(u"cause"_s).toString(), u"missing"_s);
    }

    void whatIsNotMade()
    {
        FileActionResult result;
        QVERIFY(!Values::ofNew(u"folder"_s, {}, result));
        result.error = FileActionError::DiskFull;
        QCOMPARE(Values::ofNew(u"folder"_s, {}, result),
                 (QVariantMap{{u"make"_s, u"folder"_s}, {u"cause"_s, u"diskFull"_s}}));
        result.hiddenNames = {".phosphor-1"};
        QVariantMap values{{u"make"_s, u"template"_s},
                           {u"cause"_s, u"diskFull"_s},
                           {u"label"_s, u"Letter.odt"_s},
                           {u"newLabel"_s, QString()},
                           {u"hiddenRest"_s, u".phosphor-1"_s}};
        QCOMPARE(Values::ofNew(u"template"_s, "Letter.odt", result), values);
        result.fileName = "Letter 2.odt";
        values[u"newLabel"_s] = u"Letter 2.odt"_s;
        QCOMPARE(Values::ofNew(u"template"_s, "Letter.odt", result), values);
        // A stop that left nothing behind is no news.
        result.error = FileActionError::Canceled;
        QVERIFY(Values::ofNew(u"template"_s, "Letter.odt", result));
        result.fileName.clear();
        result.hiddenNames.clear();
        QVERIFY(!Values::ofNew(u"template"_s, "Letter.odt", result));
    }

    void aMoveToTheTrashThatFails()
    {
        write(u"Desktop/a.txt"_s);
        QTRY_VERIFY(m_items->files().rowOf("a.txt") >= 0);
        const auto& files = m_items->files();
        const QString id =
            files.index(files.rowOf("a.txt")).data(PhosphorServiceFiles::DesktopFolderModel::FileIdRole).toString();
        m_tasks->moveToTrash({"a.txt", "gone.txt"}, {id, u"1:1"_s}, {});
        QTRY_COMPARE(m_tasks->tasks().size(), 1);
        QCOMPARE(first().value(u"isTrash"_s).toBool(), true);
        QCOMPARE(first().value(u"count"_s).toInt(), 2);
        QCOMPARE(first().value(u"failed"_s).toInt(), 1);
        QVERIFY(!QFile::exists(m_home->filePath(u"Desktop/a.txt"_s)));
        QVERIFY(QFile::exists(m_home->filePath(u"data/Trash/files/a.txt"_s)));
    }

    void aShortCopyShowsNoCard()
    {
        write(u"other/a.txt"_s);
        m_tasks->setShowDelay(1h);
        QSignalSpy changed(m_tasks.get(), &DesktopTasks::tasksChanged);
        QSignalSpy finished(m_actions.get(), &FileActions::finished);
        QVERIFY(m_tasks->start({.kind = Transfer::Kind::CopyHere, .entries = {pathOf(u"other/a.txt"_s)}}) > 0);
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(QFileInfo::exists(m_home->filePath(u"Desktop/a.txt"_s)));
        QCOMPARE(changed.size(), 0);
        QVERIFY(m_tasks->tasks().isEmpty());
    }

    void onlyWhatFailedIsTriedAgain()
    {
        write(u"other/a.txt"_s);
        m_tasks->setShowDelay(1h);
        const QByteArray missing = pathOf(u"other/b.txt"_s);
        const quint64 id =
            m_tasks->start({.kind = Transfer::Kind::CopyHere, .entries = {pathOf(u"other/a.txt"_s), missing}});
        // It shows at once, because it has something to tell.
        QTRY_COMPARE(m_tasks->tasks().size(), 1);
        QCOMPARE(first().value(u"id"_s).toULongLong(), id);
        QCOMPARE(first().value(u"isEnded"_s).toBool(), true);
        QCOMPARE(first().value(u"count"_s).toInt(), 2);
        QCOMPARE(first().value(u"done"_s).toInt(), 1);
        const QVariantList failures = first().value(u"failures"_s).toList();
        QCOMPARE(failures.size(), 1);
        QCOMPARE(failures[0].toMap().value(u"fileName"_s).toByteArray(), missing);

        // A name that the task does not have starts nothing.
        m_tasks->retry(id, {QByteArray("/etc/passwd")});
        QCOMPARE(m_tasks->tasks().size(), 1);
        write(u"other/b.txt"_s);
        QSignalSpy finished(m_actions.get(), &FileActions::finished);
        m_tasks->retry(id, {missing});
        QVERIFY(m_tasks->tasks().isEmpty());
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(QFileInfo::exists(m_home->filePath(u"Desktop/b.txt"_s)));
        QVERIFY(!QFileInfo::exists(m_home->filePath(u"Desktop/a 2.txt"_s)));
        QVERIFY(m_tasks->tasks().isEmpty());
    }

    void aNameThatIsTaken()
    {
        write(u"other/a.txt"_s, "new");
        write(u"Desktop/a.txt"_s, "old");
        m_tasks->setShowDelay(0ms);
        QVERIFY(m_tasks->conflict().value<FileConflict>() == FileConflict());
        const quint64 id = m_tasks->start({.kind = Transfer::Kind::CopyHere, .entries = {pathOf(u"other/a.txt"_s)}});
        QTRY_COMPARE(conflict().id, id);
        QCOMPARE(conflict().label, u"a.txt"_s);
        // The task runs, so it shows and cannot be dismissed.
        QTRY_COMPARE(m_tasks->tasks().size(), 1);
        m_tasks->dismiss(id);
        QCOMPARE(m_tasks->tasks().size(), 1);

        QSignalSpy finished(m_actions.get(), &FileActions::finished);
        m_tasks->answer(conflict().question + 1, FileConflictAnswer::Skip, false);
        QCOMPARE(conflict().id, id);
        // QML gives this for a value that it does not know.
        m_tasks->answer(conflict().question, FileConflictAnswer(0), false);
        QCOMPARE(conflict().id, id);
        m_tasks->answer(conflict().question, FileConflictAnswer::KeepBoth, false);
        QCOMPARE(conflict().id, 0);
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(QFileInfo::exists(m_home->filePath(u"Desktop/a 2.txt"_s)));
        QVERIFY(m_tasks->tasks().isEmpty());
    }

    /// The dialog starts again with each signal, so the switch in it would go off.
    void aQuestionThatWaitsDoesNotTouchTheFirst()
    {
        for (const QString& name : {u"a.txt"_s, u"b.txt"_s}) {
            write(u"other/"_s + name, "new");
            write(u"Desktop/"_s + name, "old");
        }
        QSignalSpy asked(m_actions.get(), &FileActions::conflict);
        QSignalSpy changed(m_tasks.get(), &DesktopTasks::conflictChanged);
        const quint64 first = m_tasks->start(
            {.kind = Transfer::Kind::CopyHere, .entries = {pathOf(u"other/a.txt"_s)}, .monitor = u"DP-1"_s});
        QTRY_COMPARE(asked.size(), 1);
        FileConflict second = conflict();
        second.id = first + 1000;
        second.question += 1000;
        Q_EMIT m_actions->conflict(second);
        QCOMPARE(changed.size(), 1);
        QCOMPARE(conflict().id, first);
        QCOMPARE(m_tasks->conflictMonitor(), u"DP-1"_s);
        m_tasks->answer(conflict().question, FileConflictAnswer::Skip, false);
        QCOMPARE(changed.size(), 2);
        QCOMPARE(conflict().id, second.id);
        QCOMPARE(m_tasks->conflictMonitor(), QString());
    }

    /// The wait for an answer is no work, and nobody copied the bytes of a skipped file.
    void theRateHasOnlyTheWork()
    {
        write(u"other/a.txt"_s, "new");
        write(u"Desktop/a.txt"_s, "old");
        m_tasks->setShowDelay(0ms);
        FileTransferProgress progress;
        progress.id = m_tasks->start({.kind = Transfer::Kind::CopyHere, .entries = {pathOf(u"other/a.txt"_s)}});
        QTRY_COMPARE(conflict().id, progress.id);
        QTRY_COMPARE(m_tasks->tasks().size(), 1);
        const auto rateAt = [&](quint64 copied, quint64 skipped) {
            progress.bytesCopied = copied;
            progress.bytesDone = copied + skipped;
            Q_EMIT m_actions->transferProgress(progress);
            return first().value(u"rate"_s).toString();
        };
        QCOMPARE(rateAt(1'000'000, 0), QString());
        QTest::qWait(1100);
        // 2 MB in at least 1.1 s, and not the 900 MB that the user skipped.
        const QString rate = rateAt(3'000'000, 900'000'000);
        const QString unit = rate.section(u' ', 1, 1);
        const double number = rate.section(u' ', 0, 0).toDouble();
        QVERIFY2(number > 0 && (unit == u"kB/s"_s || (unit == u"MB/s"_s && number < 2)), qPrintable(rate));
        Q_EMIT m_actions->conflict(conflict());
        QCOMPARE(first().value(u"rate"_s).toString(), QString());
        QCOMPARE(rateAt(4'000'000, 900'000'000), QString());
    }

    void aStopEndsTheQuestion()
    {
        write(u"other/a.txt"_s, "new");
        write(u"Desktop/a.txt"_s, "old");
        m_tasks->setShowDelay(0ms);
        const quint64 id = m_tasks->start({.kind = Transfer::Kind::CopyHere, .entries = {pathOf(u"other/a.txt"_s)}});
        QTRY_COMPARE(conflict().id, id);
        QTRY_COMPARE(m_tasks->tasks().size(), 1);
        m_tasks->stop(id);
        QTRY_COMPARE(conflict().id, 0);
        // Nothing is left to tell.
        QTRY_VERIFY(m_tasks->tasks().isEmpty());
        QCOMPARE(QDir(m_home->filePath(u"Desktop"_s)).entryList(QDir::Files | QDir::Hidden), QStringList{u"a.txt"_s});
    }

    void aRenameWhoseFieldIsGone()
    {
        QSignalSpy finished(m_actions.get(), &FileActions::finished);
        auto layer = std::make_unique<QObject>();
        m_tasks->waitForRename(m_actions->rename("gone.txt", u"1:1"_s, u"b.txt"_s), {"gone.txt"}, layer.get());
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(m_tasks->tasks().isEmpty()); // the layer shows it

        m_tasks->waitForRename(m_actions->rename("gone.txt", u"1:1"_s, u"b.txt"_s), {"gone.txt"}, layer.get());
        layer.reset();
        QTRY_COMPARE(m_tasks->tasks().size(), 1);
        QCOMPARE(first().value(u"isRename"_s).toBool(), true);
        QCOMPARE(first().value(u"label"_s).toString(), u"gone.txt"_s);
        m_tasks->dismiss(first().value(u"id"_s).toULongLong());
        QVERIFY(m_tasks->tasks().isEmpty());
    }

    void anUndoThatFails()
    {
        write(u"Desktop/a.txt"_s);
        QSignalSpy finished(m_actions.get(), &FileActions::finished);
        QTRY_COMPARE(m_items->files().rowCount(), 1);
        const QString id = m_items->files().index(0).data(DesktopFolderModel::FileIdRole).toString();
        m_actions->rename("a.txt", id, u"b.txt"_s);
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(m_tasks->tasks().isEmpty());
        QVERIFY(QFile::remove(m_home->filePath(u"Desktop/b.txt"_s)));
        m_actions->undo();
        QTRY_COMPARE(m_tasks->tasks().size(), 1);
        QCOMPARE(first().value(u"undo"_s).toString(), u"rename"_s);
        QCOMPARE(first().value(u"label"_s).toString(), u"b.txt"_s);
        // Its id meets no action.
        QVERIFY(first().value(u"id"_s).toULongLong() >= quint64(1) << 52);
    }

    void namesOfArchives_data()
    {
        QTest::addColumn<QByteArrayList>("files");
        QTest::addColumn<bool>("isFolder");
        QTest::addColumn<QByteArray>("archive");
        QTest::newRow("file") << QByteArrayList{"notes.txt"} << false << QByteArray("notes.zip");
        QTest::newRow("two endings") << QByteArrayList{"b.tar.gz"} << false << QByteArray("b.zip");
        QTest::newRow("no ending") << QByteArrayList{"Mr. Smith"} << false << QByteArray("Mr. Smith.zip");
        QTest::newRow("folder") << QByteArrayList{"Plan 1.2"} << true << QByteArray("Plan 1.2.zip");
        QTest::newRow("several") << QByteArrayList{"a.txt", "b.txt"} << false << QByteArray("Archive.zip");
    }
    void namesOfArchives()
    {
        QFETCH(const QByteArrayList, files);
        QFETCH(const bool, isFolder);
        QFETCH(const QByteArray, archive);
        for (const QByteArray& name : files) {
            const QString path = u"Desktop/"_s + QString::fromUtf8(name);
            if (isFolder) {
                QVERIFY(QDir(m_home->path()).mkdir(path));
            } else {
                write(path);
            }
        }
        const DesktopFolderModel& model = m_items->files();
        QTRY_COMPARE(model.rowCount(), int(files.size()));
        QStringList ids;
        for (const QByteArray& name : files) {
            ids.append(model.index(model.rowOf(name)).data(DesktopFolderModel::FileIdRole).toString());
        }
        QSignalSpy finished(m_actions.get(), &FileActions::finished);
        QSignalSpy placed(m_tasks.get(), &DesktopTasks::placedBeside);
        m_tasks->pack(files, ids, {});
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(finished.constFirst().constFirst().value<FileActionResult>().fileNames, QByteArrayList{archive});
        QCOMPARE(placed.size(), 1);
        QCOMPARE(placed.constFirst().at(0).value<QByteArrayList>(), QByteArrayList{archive});
        QCOMPARE(placed.constFirst().at(1).value<QByteArrayList>().constFirst(), files.constFirst());
    }

    /// The first original is gone, and the second one keeps its own copy beside it.
    void aCopyBesideItsOriginal()
    {
        write(u"Desktop/b.txt"_s);
        QSignalSpy placed(m_tasks.get(), &DesktopTasks::placedBeside);
        m_tasks->duplicate({"gone.txt", "b.txt"}, {});
        QTRY_COMPARE(placed.size(), 1);
        QCOMPARE(placed.constFirst().at(0).value<QByteArrayList>(), QByteArrayList{"b 2.txt"});
        QCOMPARE(placed.constFirst().at(1).value<QByteArrayList>(), QByteArrayList{"b.txt"});
    }

    void aChoiceThatIsNotSaved()
    {
        using OpenError = FileOpener::Error;
        QCOMPARE(
            Values::ofDefaultApp(u"Kate"_s, OpenError::NoPermission),
            (QVariantMap{{u"setting"_s, u"defaultApp"_s}, {u"label"_s, u"Kate"_s}, {u"cause"_s, u"noPermission"_s}}));
        QCOMPARE(Values::ofDefaultApp({}, OpenError::DiskFull).value(u"cause"_s).toString(), u"diskFull"_s);
        QCOMPARE(Values::ofDefaultApp({}, OpenError::ReadOnlyDisk).value(u"cause"_s).toString(), u"readOnlyDisk"_s);
        QCOMPARE(Values::ofDefaultApp({}, OpenError::FileDamaged).value(u"cause"_s).toString(), u"other"_s);
        QCOMPARE(Values::ofLaunching(u"Kate"_s, AppLinks::Error::DiskFull),
                 (QVariantMap{{u"setting"_s, u"launching"_s}, {u"label"_s, u"Kate"_s}, {u"cause"_s, u"diskFull"_s}}));
    }

    void anAddressThatDoesNotOpen()
    {
        using OpenError = FileOpener::Error;
        const auto values = [](const QString& address, OpenError error) {
            FileOpenFailure failure;
            failure.error = error;
            return Values::ofAddress(QUrl(address), failure, u"Trash"_s);
        };
        const auto page = [](const QString& cause) {
            return QVariantMap{{u"open"_s, u"webPage"_s}, {u"cause"_s, cause}};
        };
        QCOMPARE(values(u"https://example.org/"_s, OpenError::NoApp), page(u"noApp"_s));
        QCOMPARE(values(u"http://example.org/"_s, OpenError::ProgramMissing), page(u"other"_s));
        const auto check = [&values](const QString& address, OpenError error, const QString& label,
                                     const QString& cause) {
            const QVariantMap card = values(address, error);
            QCOMPARE(card.value(u"open"_s).toString(), u"file"_s);
            QCOMPARE(card.value(u"label"_s).toString(), label);
            QCOMPARE(card.value(u"cause"_s).toString(), cause);
        };
        check(u"trash:///"_s, OpenError::NoApp, u"Trash"_s, u"other"_s);
        check(u"file:///nowhere/Downloads/"_s, OpenError::FolderUnusable, u"Downloads"_s, u"other"_s);
        check(u"file:///nowhere/Downloads"_s, OpenError::ProgramMissing, u"Downloads"_s, u"noProgram"_s);
    }

    void aWallpaperThatIsNotSet()
    {
        using PhosphorShellPicker::WallpaperError;
        using PhosphorShellPicker::WallpaperProblem;
        using SaveProblem = PhosphorTheme::AppearanceStore::SaveProblem;
        const auto cause = [](const WallpaperError& error) {
            return Values::ofWallpaper(u"a.png"_s, error).value(u"cause"_s).toString();
        };
        const auto notSaved = [&cause](SaveProblem problem) {
            return cause({.problem = WallpaperProblem::NotSaved, .message = {}, .saveProblem = problem});
        };
        QCOMPARE(notSaved(SaveProblem::DiskFull), u"diskFull"_s);
        QCOMPARE(notSaved(SaveProblem::ReadOnlyDisk), u"readOnlyDisk"_s);
        QCOMPARE(notSaved(SaveProblem::NoPermission), u"noPermission"_s);
        QCOMPARE(notSaved(SaveProblem::NoProblem), u"other"_s);
        QCOMPARE(cause({.problem = WallpaperProblem::NotAnImage, .message = {}}), u"notShown"_s);
        QCOMPARE(cause({.problem = WallpaperProblem::NotAnImage, .message = {}, .isMissing = true}), u"missing"_s);
    }
};

QTEST_MAIN(TestDesktopTasks)
#include "test_desktop_tasks.moc"
