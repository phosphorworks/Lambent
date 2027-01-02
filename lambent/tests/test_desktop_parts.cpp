// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// The parts behind the desktop icons, in a home folder of their own.

#include "AppStarter.h"
#include "DesktopParts.h"
#include "DesktopSettings.h"
#include "FileTypesOnly.h"

#include <PhosphorShellDesktop/IconKind.h>
#include <PhosphorShellDesktop/MonitorIconsModel.h>

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QPersistentModelIndex>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <chrono>
#include <memory>

using namespace Qt::StringLiterals;
using PhosphorServiceFiles::AppLinkResult;
using PhosphorServiceFiles::DesktopFolderModel;
using PhosphorServiceFiles::FileActions;
using PhosphorServiceFiles::FileOpenFailure;
using PhosphorServiceFiles::FolderState;
using PhosphorShellApp::AppStarter;
using PhosphorShellApp::DesktopItems;
using PhosphorShellApp::DesktopMonitors;
using PhosphorShellApp::DesktopOpener;
using PhosphorShellApp::DesktopParts;
using PhosphorShellApp::DesktopSettings;
using PhosphorShellDesktop::DesktopMonitor;
using PhosphorShellDesktop::MonitorIconsModel;

class TestDesktopParts : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_home;
    std::unique_ptr<DesktopSettings> m_settings;
    std::unique_ptr<AppStarter> m_starter;
    std::unique_ptr<DesktopParts> m_parts;
    int m_tokens = 0;

    [[nodiscard]] QString desktop(const QString& name = {}) const
    {
        return m_home->filePath(u"Desktop/"_s + name);
    }
    void write(const QString& path, const QByteArray& content)
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(content), content.size());
    }
    /// The parts never see the folders of the user.
    void makeParts()
    {
        m_settings = std::make_unique<DesktopSettings>(m_home->filePath(u"desktop.json"_s));
        m_starter = std::make_unique<AppStarter>([this](const QString&) {
            // Each request has its own token, so a test can tell which one started the app.
            return QtFuture::makeReadyValueFuture(u"token%1."_s.arg(++m_tokens));
        });
        m_parts = std::make_unique<DesktopParts>(*m_settings, *m_starter, m_home->filePath(u"state"_s));
        QVERIFY(m_parts->items.files().folder().startsWith(m_home->path() + u'/'));
    }
    [[nodiscard]] QByteArrayList shown() const
    {
        QByteArrayList names;
        for (int row = 0; row < m_parts->items.rowCount(); ++row) {
            names.append(m_parts->items.index(row, 0).data(DesktopFolderModel::FileNameRole).toByteArray());
        }
        return names;
    }
    [[nodiscard]] QString idOf(const QByteArray& name) const
    {
        const DesktopFolderModel& files = m_parts->items.files();
        return files.index(files.rowOf(name)).data(DesktopFolderModel::FileIdRole).toString();
    }
    /// The cell of an icon, or (-1, -1).
    [[nodiscard]] QPointF cellOf(const QByteArray& name)
    {
        const MonitorIconsModel* const icons = m_parts->places.iconsOn(u"DP-1"_s);
        const QModelIndex index = icons->index(icons->rowOf(name));
        return index.isValid() ? QPointF(index.data(MonitorIconsModel::ColumnRole).toReal(),
                                         index.data(MonitorIconsModel::RowRole).toReal())
                               : QPointF(-1, -1);
    }

private Q_SLOTS:
    void init()
    {
        m_home = std::make_unique<QTemporaryDir>();
        m_tokens = 0;
        for (const char* const folder : {"Desktop", "config", "data", "cache", "state"}) {
            QVERIFY(QDir(m_home->path()).mkdir(QString::fromLatin1(folder)));
        }
        write(m_home->filePath(u"config/user-dirs.dirs"_s), "XDG_DESKTOP_DIR=\"$HOME/Desktop\"\n");
        qputenv("HOME", QFile::encodeName(m_home->path()));
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(m_home->filePath(u"config"_s)));
        qputenv("XDG_DATA_HOME", QFile::encodeName(m_home->filePath(u"data"_s)));
        qputenv("XDG_CACHE_HOME", QFile::encodeName(m_home->filePath(u"cache"_s)));
        qputenv("XDG_STATE_HOME", QFile::encodeName(m_home->filePath(u"state"_s)));
    }
    void cleanup()
    {
        m_parts.reset();
        m_starter.reset();
        m_settings.reset();
    }

    void theTrashComesAfterTheFiles()
    {
        write(desktop(u"b.txt"_s), "1");
        write(desktop(u"a.txt"_s), "22");
        makeParts();
        QCOMPARE(shown(), QByteArrayList{DesktopItems::kTrashName});
        QVERIFY(!m_parts->items.isComplete());
        QTRY_VERIFY(m_parts->items.isComplete());
        QCOMPARE(shown(), (QByteArrayList{"a.txt", "b.txt", DesktopItems::kTrashName}));

        const QModelIndex trash = m_parts->items.index(2, 0);
        QCOMPARE(trash.data(DesktopFolderModel::KindRole).toInt(), int(PhosphorShellDesktop::IconKind::Trash));
        QCOMPARE(trash.data(DesktopFolderModel::LabelRole).toString(), u"Trash"_s);
        for (const char* const role : {"fileName", "name", "label", "kind", "icon", "path", "modified", "changed",
                                       "isSymlink", "mayLaunch", "fileId"}) {
            QVERIFY2(trash.data(m_parts->items.roleNames().key(role, -1)).isValid(), role);
        }

        m_settings->setTrashShown(false);
        QCOMPARE(shown(), (QByteArrayList{"a.txt", "b.txt"}));
        m_settings->setTrashShown(true);
        QCOMPARE(shown().last(), DesktopItems::kTrashName);
    }

    /// The folder model moves its rows, and an index of a view must follow.
    void theOrderFollowsTheSettings()
    {
        write(desktop(u"a.txt"_s), "333");
        write(desktop(u"b.txt"_s), "1");
        write(desktop(u"c.txt"_s), "22");
        makeParts();
        QTRY_COMPARE(shown().size(), 4);
        const QPersistentModelIndex first(m_parts->items.index(0, 0));
        m_settings->setSortKey(DesktopSettings::SortKey::Size);
        QCOMPARE(shown(), (QByteArrayList{"b.txt", "c.txt", "a.txt", DesktopItems::kTrashName}));
        QCOMPARE(first.data(DesktopFolderModel::FileNameRole).toByteArray(), "a.txt");
        m_settings->setReverseOrder(true);
        QCOMPARE(shown(), (QByteArrayList{"a.txt", "c.txt", "b.txt", DesktopItems::kTrashName}));
    }

    void aMissingFolder()
    {
        QVERIFY(QDir(desktop()).removeRecursively());
        makeParts();
        QTRY_COMPARE(m_parts->items.state(), FolderState::Missing);
        m_parts->items.makeFolder();
        QTRY_COMPARE(m_parts->items.state(), FolderState::Ready);
        QVERIFY(QDir(desktop()).exists());
    }

    void theGridOfEachLayer()
    {
        DesktopMonitors monitors;
        QSignalSpy changed(&monitors, &DesktopMonitors::changed);
        auto old = std::make_unique<QObject>();
        monitors.setGrid(old.get(), u"ACME 1"_s, u"DP-1"_s, 0, 5, true);
        QCOMPARE(changed.size(), 0);
        monitors.setGrid(old.get(), u"ACME 1"_s, u"DP-1"_s, 10, 5, true);
        QCOMPARE(monitors.list(), (QList{DesktopMonitor{u"ACME 1"_s, u"DP-1"_s, 10, 5, true}}));
        monitors.setGrid(old.get(), u"ACME 1"_s, u"DP-1"_s, 10, 5, true);
        QCOMPARE(changed.size(), 1);

        // The scene loads again: the new layer comes before the old one goes.
        QObject next;
        monitors.setGrid(&next, u"ACME 1"_s, u"DP-1"_s, 12, 6, true);
        QCOMPARE(monitors.list().size(), 1);
        QCOMPARE(monitors.list().first().columns, 12);
        old.reset();
        QCOMPARE(monitors.list().size(), 1);
        QCOMPARE(monitors.list().first().columns, 12);
    }

    void aRenamedFileKeepsItsPlace()
    {
        write(desktop(u"a.txt"_s), "1");
        write(desktop(u"b.txt"_s), "1");
        makeParts();
        QObject layer;
        m_parts->monitors.setGrid(&layer, {}, u"DP-1"_s, 10, 5, true);
        QTRY_VERIFY(cellOf("b.txt") != QPointF(-1, -1));
        QVERIFY(m_parts->places.move({QByteArray("a.txt")}, u"DP-1"_s, 7, 3));
        QTRY_COMPARE(cellOf("a.txt"), QPointF(7, 3));

        QSignalSpy finished(&m_parts->actions, &FileActions::finished);
        m_parts->actions.rename("a.txt", idOf("a.txt"), u"z.txt"_s);
        QTRY_COMPARE(finished.size(), 1);
        QTRY_COMPARE(cellOf("z.txt"), QPointF(7, 3));
        m_parts->actions.undo();
        QTRY_COMPARE(finished.size(), 2);
        QTRY_COMPARE(cellOf("a.txt"), QPointF(7, 3));

        // A name that is taken changes nothing.
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"Rename failed"_s));
        m_parts->actions.rename("a.txt", idOf("a.txt"), u"b.txt"_s);
        QTRY_COMPARE(finished.size(), 3);
        QTest::qWait(100);
        QCOMPARE(cellOf("a.txt"), QPointF(7, 3));
        QVERIFY(cellOf("b.txt") != QPointF(7, 3));
    }

    /// Several files with one undo, and a start of the program after that.
    void renamedFilesKeepTheirPlaces()
    {
        write(desktop(u"a.txt"_s), "1");
        write(desktop(u"b.txt"_s), "1");
        makeParts();
        QObject layer;
        m_parts->monitors.setGrid(&layer, {}, u"DP-1"_s, 10, 5, true);
        QTRY_VERIFY(cellOf("b.txt") != QPointF(-1, -1));
        QVERIFY(m_parts->places.move({QByteArray("a.txt")}, u"DP-1"_s, 7, 3));
        QVERIFY(m_parts->places.move({QByteArray("b.txt")}, u"DP-1"_s, 2, 4));

        QSignalSpy finished(&m_parts->actions, &FileActions::finished);
        m_parts->actions.renameAll({"a.txt", "b.txt"}, {idOf("a.txt"), idOf("b.txt")}, u"Trip"_s);
        QTRY_COMPARE(finished.size(), 1);
        QTRY_COMPARE(cellOf("Trip 1.txt"), QPointF(7, 3));
        QTRY_COMPARE(cellOf("Trip 2.txt"), QPointF(2, 4));
        m_parts->actions.undo();
        QTRY_COMPARE(finished.size(), 2);
        QTRY_COMPARE(cellOf("a.txt"), QPointF(7, 3));
        QTRY_COMPARE(cellOf("b.txt"), QPointF(2, 4));

        // With a long wait, because the disk of a busy computer can be slow.
        m_parts->places.save();
        QVERIFY(m_parts->places.waitForSaved(std::chrono::seconds(10)));
        m_parts.reset();
        makeParts();
        m_parts->monitors.setGrid(&layer, {}, u"DP-1"_s, 10, 5, true);
        QTRY_COMPARE(cellOf("a.txt"), QPointF(7, 3));
        QTRY_COMPARE(cellOf("b.txt"), QPointF(2, 4));
    }

    /// The trash is no file for the library: the file manager gets its address. Nothing of the computer can start,
    /// because only the home folder of the test has an app.
    void theTrashOpensInTheFileManager()
    {
        const auto restore = qScopeGuard([data = qgetenv("XDG_DATA_DIRS"), config = qgetenv("XDG_CONFIG_DIRS"),
                                          hasData = qEnvironmentVariableIsSet("XDG_DATA_DIRS"),
                                          hasConfig = qEnvironmentVariableIsSet("XDG_CONFIG_DIRS")] {
            hasData ? qputenv("XDG_DATA_DIRS", data) : qunsetenv("XDG_DATA_DIRS");
            hasConfig ? qputenv("XDG_CONFIG_DIRS", config) : qunsetenv("XDG_CONFIG_DIRS");
        });
        qputenv("XDG_DATA_DIRS", fileTypesOnly(m_home->filePath(u"none"_s)));
        qputenv("XDG_CONFIG_DIRS", QFile::encodeName(m_home->filePath(u"none"_s)));
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        QSignalSpy failed(&m_parts->opener, &DesktopOpener::failed);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"cannot open \"gone.txt\""_s));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"cannot open the trash: "_s));
        m_parts->opener.open({DesktopItems::kTrashName, "gone.txt"});
        QTRY_COMPARE(failed.size(), 1);
        const auto failures = failed.at(0).at(0).value<QList<FileOpenFailure>>();
        QCOMPARE(failures.size(), 1);
        QCOMPARE(failures.first().fileName, "gone.txt");

        const QString out = m_home->filePath(u"out"_s);
        const QString app = m_home->filePath(u"files"_s);
        write(app, "#!/bin/sh\nprintf '%s %s' \"$1\" \"$XDG_ACTIVATION_TOKEN\" >> '" + QFile::encodeName(out) + "'\n");
        QVERIFY(QFile::setPermissions(app, QFile::ReadOwner | QFile::ExeOwner));
        QVERIFY(QDir(m_home->path()).mkdir(u"data/applications"_s));
        write(m_home->filePath(u"data/applications/files.desktop"_s),
              "[Desktop Entry]\nType=Application\nName=Files\nMimeType=inode/directory;\nExec=" + QFile::encodeName(app)
                  + " %u\n");
        m_parts->opener.open({DesktopItems::kTrashName});
        const auto content = [&out] {
            QFile file(out);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        // The first call took two tokens, one for each start.
        QTRY_COMPARE(content(), "trash:/// token3.");
        QCOMPARE(failed.size(), 1);
    }

    /// The user must allow an app link first. Nothing starts before that, and then it gets the token.
    void anAppLink()
    {
        const QString out = m_home->filePath(u"out"_s);
        write(m_home->filePath(u"app"_s),
              "#!/bin/sh\nprintf '%s' \"$XDG_ACTIVATION_TOKEN\" >> '" + QFile::encodeName(out) + "'\n");
        QVERIFY(QFile::setPermissions(m_home->filePath(u"app"_s), QFile::ReadOwner | QFile::ExeOwner));
        write(desktop(u"App.desktop"_s),
              "[Desktop Entry]\nType=Application\nName=App\nExec=" + QFile::encodeName(m_home->filePath(u"app"_s))
                  + "\n");
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        QSignalSpy asked(&m_parts->opener, &DesktopOpener::approvalNeeded);
        QSignalSpy failed(&m_parts->opener, &DesktopOpener::failed);
        m_parts->opener.open({"App.desktop"});
        QTRY_COMPARE(asked.size(), 1);
        QCOMPARE(asked.at(0).at(0).value<AppLinkResult>().fileName, "App.desktop");

        PhosphorServiceFiles::AppLinks links;
        links.setFolder(m_parts->items.files().folder());
        links.setApprovalStore(m_parts->items.files().approvalStore());
        QSignalSpy allowed(&links, &PhosphorServiceFiles::AppLinks::finished);
        links.allow("App.desktop", asked.at(0).at(0).value<AppLinkResult>().info.token);
        QTRY_COMPARE(allowed.size(), 1);
        QVERIFY(allowed.at(0).at(0).value<AppLinkResult>().isAllowed);
        m_parts->opener.open({"App.desktop"});
        const auto content = [&out] {
            QFile file(out);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        // A start from the first call would put "token1." into the file.
        QTRY_COMPARE(content(), "token2.");
        QTest::qWait(200);
        QCOMPARE(content(), "token2.");
        QCOMPARE(asked.size(), 1);
        QCOMPARE(failed.size(), 0);
    }

    /// The clipboard of the session has no part in it: the contents come back at once, as the session gives them.
    void cutAndCopiedFiles()
    {
        write(desktop(u"a.txt"_s), "1");
        makeParts();
        QTRY_VERIFY(shown().contains("a.txt"));
        PhosphorServiceFiles::FileClipboard& files = *m_parts->clipboard.files();
        quint64 number = 0;
        connect(&files, &PhosphorServiceFiles::FileClipboard::offered, &files, [&](const QVariantMap& contents, bool) {
            files.setContents(++number, {});
            files.setContents(number, contents);
        });
        QVERIFY(!files.canPaste());
        QVERIFY(files.cut({"a.txt"}, {idOf("a.txt")}));
        QCOMPARE(files.cutNames(), QByteArrayList{"a.txt"});
        // A paste into the same folder only ends the cut.
        m_parts->clipboard.paste(u"DP-1"_s);
        QVERIFY(files.cutNames().isEmpty());
        QVERIFY(QFile::exists(desktop(u"a.txt"_s)));

        const auto conflict = [this] {
            return m_parts->tasks.conflict().value<PhosphorServiceFiles::FileConflict>();
        };
        // A copy onto itself gets a number and no question.
        QVERIFY(files.copy({"a.txt"}));
        QSignalSpy finished(&m_parts->actions, &FileActions::finished);
        m_parts->clipboard.paste(u"DP-1"_s);
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(QFile::exists(desktop(u"a 2.txt"_s)));
        QCOMPARE(conflict().id, 0);

        // A file of another folder whose name is taken. That question is the one of the tasks.
        QVERIFY(QDir(m_home->path()).mkdir(u"other"_s));
        write(m_home->filePath(u"other/a.txt"_s), "new");
        files.setContents(++number, {});
        files.setContents(number,
                          {{u"text/uri-list"_s, QUrl::fromLocalFile(m_home->filePath(u"other/a.txt"_s)).toEncoded()}});
        QVERIFY(files.canPaste());
        m_parts->clipboard.paste(u"DP-1"_s);
        QTRY_COMPARE(conflict().label, u"a.txt"_s);
        QCOMPARE(m_parts->tasks.conflictMonitor(), u"DP-1"_s);
        QTRY_COMPARE(m_parts->tasks.tasks().size(), 1);
        QCOMPARE(m_parts->tasks.tasks().constFirst().toMap().value(u"label"_s).toString(), u"a.txt"_s);
        QCOMPARE(m_parts->tasks.tasks().constFirst().toMap().value(u"isMove"_s).toBool(), false);
        m_parts->tasks.answer(conflict().question, PhosphorServiceFiles::FileConflictAnswer::KeepBoth, false);
        QTRY_COMPARE(finished.size(), 2);
        QVERIFY(QFile::exists(desktop(u"a 3.txt"_s)));
        QVERIFY(m_parts->tasks.tasks().isEmpty());
    }

    /// No entry has its turn then, and the card must name them and count them.
    void anOpenWithNoFolder()
    {
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        QVERIFY(QDir(m_home->path()).rmdir(u"Desktop"_s));
        QSignalSpy failed(&m_parts->opener, &DesktopOpener::failed);
        m_parts->opener.open({"a.txt", "b.txt", "c.txt"});
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(m_parts->tasks.tasks().size(), 1);
        const QVariantMap task = m_parts->tasks.tasks().constFirst().toMap();
        QCOMPARE(task.value(u"cause"_s).toString(), u"folderUnusable"_s);
        QCOMPARE(task.value(u"label"_s).toString(), u"a.txt"_s);
        QCOMPARE(task.value(u"count"_s).toInt(), 3);
        QCOMPARE(task.value(u"failed"_s).toInt(), 3);
    }

    void aFileThatIsGone()
    {
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        QSignalSpy failed(&m_parts->opener, &DesktopOpener::failed);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"cannot open \"gone.txt\""_s));
        m_parts->opener.open({"gone.txt"});
        QTRY_COMPARE(failed.size(), 1);
        const auto failures = failed.at(0).at(0).value<QList<FileOpenFailure>>();
        QCOMPARE(failures.size(), 1);
        QCOMPARE(failures.first().fileName, "gone.txt");
        // The card tells it.
        QCOMPARE(m_parts->tasks.tasks().size(), 1);
        const QVariantMap task = m_parts->tasks.tasks().constFirst().toMap();
        QCOMPARE(task.value(u"open"_s).toString(), u"file"_s);
        QCOMPARE(task.value(u"cause"_s).toString(), u"missing"_s);
        QCOMPARE(task.value(u"count"_s).toInt(), 1);
    }
};

QTEST_MAIN(TestDesktopParts)

#include "test_desktop_parts.moc"
