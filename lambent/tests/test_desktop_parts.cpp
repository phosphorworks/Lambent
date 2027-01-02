// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// The parts behind the desktop icons, in a home folder of their own.

#include "AppStarter.h"
#include "DesktopParts.h"
#include "DesktopSettings.h"
#include "FileTypesOnly.h"

#include <PhosphorShellPicker/AppearanceLibrary.h>
#include <PhosphorTheme/AppearanceStore.h>
#include <QPromise>
#include <QDBusConnection>
#include <QImage>
#include <PhosphorShellDesktop/IconKind.h>
#include <PhosphorShellDesktop/MonitorIconsModel.h>
#include <PhosphorShellLauncher/AppsProvider.h>

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QGuiApplication>
#include <QHash>
#include <QPersistentModelIndex>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <chrono>
#include <memory>
#include <optional>
#include <algorithm>
#include <cstdio>

#include <unistd.h>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;
using PhosphorServiceFiles::DesktopFolderModel;
using PhosphorServiceFiles::FileAction;
using PhosphorServiceFiles::FileActionError;
using PhosphorServiceFiles::FileActionResult;
using PhosphorServiceFiles::FileActions;
using PhosphorServiceFiles::FileOpenFailure;
using PhosphorServiceFiles::FolderState;
using PhosphorShellApp::AppStarter;
using PhosphorShellApp::DesktopItems;
using PhosphorShellApp::DesktopMonitors;
using PhosphorShellApp::DesktopNewFiles;
using PhosphorShellApp::DesktopOpener;
using PhosphorShellApp::DesktopParts;
using PhosphorShellApp::DesktopSettings;
using PhosphorShellDesktop::DesktopMonitor;
using PhosphorShellDesktop::MonitorIconsModel;
using PhosphorShellLauncher::AppsProvider;

class TestDesktopParts : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_home;
    std::unique_ptr<DesktopSettings> m_settings;
    std::unique_ptr<AppStarter> m_starter;
    std::unique_ptr<AppsProvider> m_apps;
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
        m_apps = std::make_unique<AppsProvider>(QStringList{m_home->filePath(u"apps"_s)}, QString(), QStringList());
        m_parts = std::make_unique<DesktopParts>(*m_settings, *m_starter, *m_apps, m_home->filePath(u"state"_s));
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
    /// Nothing of the computer can start: only the home folder of the test has programs. The result gives the old
    /// environment back.
    [[nodiscard]] auto hideTheComputer() const
    {
        QHash<QByteArray, std::optional<QByteArray>> before;
        for (const char* const name : {"XDG_DATA_DIRS", "XDG_CONFIG_DIRS", "PATH", "TERMINAL", "SHELL"}) {
            before[name] = qEnvironmentVariableIsSet(name) ? std::optional(qgetenv(name)) : std::nullopt;
        }
        qputenv("XDG_DATA_DIRS", fileTypesOnly(m_home->filePath(u"none"_s)));
        qputenv("XDG_CONFIG_DIRS", QFile::encodeName(m_home->filePath(u"none"_s)));
        qputenv("PATH", QFile::encodeName(m_home->filePath(u"bin"_s)));
        qunsetenv("TERMINAL");
        qputenv("SHELL", "/bin/sh");
        return qScopeGuard([before] {
            for (const auto& [name, value] : before.asKeyValueRange()) {
                value ? qputenv(name.constData(), *value) : qunsetenv(name.constData());
            }
        });
    }
    /// A program that writes its name, its folder and its arguments to `out`.
    void installProgram(const QString& path)
    {
        write(path,
              "#!/bin/sh\nprintf '%s|%s|%s.' \"${0##*/}\" \"$PWD\" \"$*\" >> '"
                  + QFile::encodeName(m_home->filePath(u"out"_s)) + "'\n");
        QVERIFY(QFile::setPermissions(path, QFile::ReadOwner | QFile::ExeOwner));
    }
    /// What the programs wrote. The text of a program starts at the front again after it.
    [[nodiscard]] QByteArray takeOut() const
    {
        QFile file(m_home->filePath(u"out"_s));
        const QByteArray text = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        // The shell makes the file a moment before the program writes.
        if (!text.isEmpty()) {
            file.remove();
        }
        return text;
    }
    /// Waits for the next text. QTRY_VERIFY would take it twice.
    [[nodiscard]] QByteArray nextOut() const
    {
        QByteArray text;
        (void)QTest::qWaitFor([&] {
            text = takeOut();
            return !text.isEmpty();
        });
        return text;
    }
    [[nodiscard]] static PhosphorServiceFiles::AppLinkInfo infoOf(const PhosphorShellApp::DesktopDialogs& dialogs)
    {
        return dialogs.values().value(u"info"_s).value<PhosphorServiceFiles::AppLinkInfo>();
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
        // The library looks for no trash on the real disks, and stops the test at a path outside of this folder.
        write(m_home->filePath(u"mountinfo"_s), "");
        qputenv("PHOSPHOR_SERVICE_FILES_TEST_ROOT", QFile::encodeName(m_home->path()));
    }
    void cleanup()
    {
        m_parts.reset();
        m_apps.reset();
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
        QTRY_COMPARE(failed.size(), 2);
        QByteArrayList names;
        for (const QVariantList& arguments : std::as_const(failed)) {
            names.append(arguments.at(0).value<QList<FileOpenFailure>>().value(0).fileName);
        }
        std::ranges::sort(names);
        QCOMPARE(names, (QByteArrayList{DesktopItems::kTrashName, "gone.txt"}));
        QStringList labels;
        const QVariantList tasks = m_parts->tasks.tasks();
        for (const QVariant& task : tasks) {
            labels.append(task.toMap().value(u"label"_s).toString());
        }
        labels.sort();
        QCOMPARE(labels, (QStringList{u"Trash"_s, u"gone.txt"_s}));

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
        QCOMPARE(failed.size(), 2);
    }

    void newFiles_data()
    {
        QTest::addColumn<QByteArray>("make");
        QTest::addColumn<QByteArray>("name");
        QTest::addColumn<QByteArray>("second");
        QTest::newRow("folder") << QByteArray("folder") << QByteArray("New folder") << QByteArray("New folder 2");
        QTest::newRow("text file") << QByteArray("textFile") << QByteArray("New text file.txt")
                                   << QByteArray("New text file 2.txt");
        QTest::newRow("template") << QByteArray("template") << QByteArray("Letter.odt") << QByteArray("Letter 2.odt");
    }
    void newFiles()
    {
        QFETCH(const QByteArray, make);
        QFETCH(const QByteArray, name);
        QFETCH(const QByteArray, second);
        write(m_home->filePath(u"config/user-dirs.dirs"_s),
              "XDG_DESKTOP_DIR=\"$HOME/Desktop\"\nXDG_TEMPLATES_DIR=\"$HOME/Templates\"\n");
        QVERIFY(QDir(m_home->path()).mkdir(u"Templates"_s));
        write(m_home->filePath(u"Templates/Blank.txt"_s), "");
        write(m_home->filePath(u"Templates/Letter.odt"_s), "Dear");
        makeParts();
        QObject layer;
        m_parts->monitors.setGrid(&layer, {}, u"DP-1"_s, 10, 5, true);
        QTRY_VERIFY(m_parts->items.isComplete());
        QTRY_COMPARE(m_parts->newFiles.templates(), (QStringList{u"Blank"_s, u"Letter"_s}));
        QSignalSpy made(&m_parts->newFiles, &DesktopNewFiles::made);
        const auto run = [&](QPoint cell) {
            if (make == "folder") {
                m_parts->newFiles.makeFolder(u"DP-1"_s, cell);
            } else if (make == "textFile") {
                m_parts->newFiles.makeTextFile(u"DP-1"_s, cell);
            } else {
                m_parts->newFiles.makeFromTemplate(1, u"DP-1"_s, cell);
            }
        };
        run({4, 3});
        QTRY_COMPARE(made.size(), 1);
        QCOMPARE(made[0], (QVariantList{name, u"DP-1"_s}));
        QTRY_COMPARE(cellOf(name), QPointF(4, 3));
        run({7, 1});
        QTRY_COMPARE(made.size(), 2);
        QCOMPARE(made[1], (QVariantList{second, u"DP-1"_s}));
        QTRY_COMPARE(cellOf(second), QPointF(7, 1));
        QVERIFY(m_parts->tasks.tasks().isEmpty());

        // A folder that did not come from the menu gets no field for its name.
        QSignalSpy finished(&m_parts->actions, &FileActions::finished);
        m_parts->actions.makeFolder(u"Other"_s);
        QTRY_COMPARE(finished.size(), 1);
        QTRY_VERIFY(cellOf("Other") != QPointF(-1, -1));
        QCOMPARE(made.size(), 2);

        // The user types a name now, so this one must not open another field.
        run({0, 0});
        Q_EMIT m_parts->selection.renameStarted(nullptr);
        QTRY_COMPARE(finished.size(), 2);
        QCOMPARE(made.size(), 2);

        m_parts->newFiles.makeFromTemplate(2, u"DP-1"_s, {});
        m_parts->newFiles.makeFromTemplate(-1, u"DP-1"_s, {});
        QVERIFY(QDir(desktop()).removeRecursively());
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u" failed: "_s));
        run({0, 0});
        QTRY_COMPARE(m_parts->tasks.tasks().size(), 1);
        const QVariantMap task = m_parts->tasks.tasks().constFirst().toMap();
        QCOMPARE(task.value(u"make"_s).toByteArray(), make);
        QCOMPARE(task.value(u"cause"_s).toString(), u"folderUnusable"_s);
        QCOMPARE(task.value(u"label"_s).toString(), make == "template" ? u"Letter.odt"_s : QString());
        QCOMPARE(made.size(), 2);
    }

    void theFolderInTheFileManager()
    {
        const auto restore = hideTheComputer();
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"cannot open the folder: "_s));
        m_parts->opener.openFolder();
        QTRY_COMPARE(m_parts->tasks.tasks().size(), 1);
        const QVariantMap task = m_parts->tasks.tasks().constFirst().toMap();
        QCOMPARE(task.value(u"cause"_s).toString(), u"other"_s);
        QCOMPARE(task.value(u"label"_s).toString(), u"Desktop"_s);

        QVERIFY(QDir(m_home->path()).mkdir(u"data/applications"_s));
        installProgram(m_home->filePath(u"files"_s));
        write(m_home->filePath(u"data/applications/files.desktop"_s),
              "[Desktop Entry]\nType=Application\nName=Files\nMimeType=inode/directory;\nExec="
                  + QFile::encodeName(m_home->filePath(u"files"_s)) + " %u\n");
        m_parts->opener.openFolder();
        const QByteArray out = nextOut();
        QVERIFY(!out.isEmpty());
        QVERIFY2(out.startsWith("files|"), out.constData());
        QVERIFY2(out.endsWith(QByteArray("|file://" + QFile::encodeName(QDir::cleanPath(desktop())) + ".")),
                 out.constData());
        QCOMPARE(m_parts->tasks.tasks().size(), 1);
    }

    void aTerminalInTheFolder_data()
    {
        QTest::addColumn<bool>("isSetUp");
        QTest::addColumn<QStringList>("installed");
        // The name and the arguments of the program that starts, or the cause on the card.
        QTest::addColumn<QByteArray>("program");
        QTest::addColumn<QByteArray>("arguments");
        QTest::addColumn<QString>("cause");
        const QByteArray nothing;
        QTest::newRow("set up") << true << QStringList{} << QByteArray("xdg-terminal-exec") << QByteArray("/bin/sh")
                                << QString();
        QTest::newRow("set up, and one is installed")
            << true << QStringList{u"org.a"_s} << QByteArray("xdg-terminal-exec") << QByteArray("/bin/sh") << QString();
        QTest::newRow("one is installed")
            << false << QStringList{u"org.b"_s} << QByteArray("org.b") << nothing << QString();
        QTest::newRow("two are installed")
            << false << QStringList{u"org.b"_s, u"org.a"_s} << QByteArray("org.a") << nothing << QString();
        QTest::newRow("the first one needs a terminal itself")
            << false << QStringList{u"org.a needs a terminal"_s, u"org.b"_s} << QByteArray("org.b") << nothing
            << QString();
        QTest::newRow("the program is missing")
            << false << QStringList{u"org.a is missing"_s} << nothing << nothing << u"noProgram"_s;
        QTest::newRow("none") << false << QStringList{} << nothing << nothing << u"noTerminal"_s;
    }
    void aTerminalInTheFolder()
    {
        QFETCH(const bool, isSetUp);
        QFETCH(const QStringList, installed);
        QFETCH(const QByteArray, program);
        QFETCH(const QByteArray, arguments);
        QFETCH(const QString, cause);
        const auto restore = hideTheComputer();
        QVERIFY(QDir(m_home->path()).mkdir(u"bin"_s));
        QVERIFY(QDir(m_home->path()).mkdir(u"apps"_s));
        if (isSetUp) {
            installProgram(m_home->filePath(u"bin/xdg-terminal-exec"_s));
        }
        for (const QString& name : installed) {
            const QString id = name.section(u' ', 0, 0);
            if (!name.endsWith(u"is missing"_s)) {
                installProgram(m_home->filePath(id));
            }
            write(m_home->filePath(u"apps/"_s + id + u".desktop"_s),
                  "[Desktop Entry]\nType=Application\nName=My " + id.toUtf8()
                      + "\nCategories=System;TerminalEmulator;\nExec=" + QFile::encodeName(m_home->filePath(id))
                      + (name.endsWith(u"needs a terminal"_s) ? "\nTerminal=true\n" : "\n"));
        }
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        if (!isSetUp) {
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"cannot start .* wants a terminal"_s));
        }
        if (cause == u"noProgram") {
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"cannot start \"org.a\" .*is missing"_s));
        }
        m_parts->opener.openTerminal();
        if (cause.isEmpty()) {
            const QByteArray out = nextOut();
            QVERIFY(!out.isEmpty());
            QCOMPARE(out, program + '|' + QFile::encodeName(QDir::cleanPath(desktop())) + '|' + arguments + '.');
            QTest::qWait(100);
            QCOMPARE(takeOut(), QByteArray());
            QVERIFY(m_parts->tasks.tasks().isEmpty());
            return;
        }
        QTRY_COMPARE(m_parts->tasks.tasks().size(), 1);
        const QVariantMap task = m_parts->tasks.tasks().constFirst().toMap();
        QCOMPARE(task.value(u"open"_s).toString(), u"terminal"_s);
        QCOMPARE(task.value(u"cause"_s).toString(), cause);
        QCOMPARE(task.value(u"appName"_s).toString(), installed.isEmpty() ? u"sh"_s : u"My org.a"_s);
        QCOMPARE(takeOut(), QByteArray());
    }

    void aTerminalInAFolderIcon()
    {
        const auto restore = hideTheComputer();
        QVERIFY(QDir(m_home->path()).mkdir(u"bin"_s));
        QVERIFY(QDir(m_home->path()).mkdir(u"apps"_s));
        QVERIFY(QDir(desktop()).mkdir(u"My work"_s));
        installProgram(m_home->filePath(u"org.a"_s));
        write(m_home->filePath(u"apps/org.a.desktop"_s),
              "[Desktop Entry]\nType=Application\nName=A\nCategories=TerminalEmulator;\nExec="
                  + QFile::encodeName(m_home->filePath(u"org.a"_s)) + "\n");
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        // No terminal is set up, so the installed one starts in the same folder.
        m_parts->opener.openTerminal("My work");
        const QByteArray out = nextOut();
        QCOMPARE(out, "org.a|" + QFile::encodeName(QDir::cleanPath(desktop(u"My work"_s))) + "|.");

        installProgram(m_home->filePath(u"bin/xdg-terminal-exec"_s));
        m_parts->opener.openTerminal("gone");
        QTRY_COMPARE(m_parts->tasks.tasks().size(), 1);
        const QVariantMap task = m_parts->tasks.tasks().constFirst().toMap();
        QCOMPARE(task.value(u"cause"_s).toString(), u"folderUnusable"_s);
        QCOMPARE(task.value(u"label"_s).toString(), u"gone"_s);

        // The launcher cannot take this name, and a folder with a similar one must not open.
        m_parts->opener.openTerminal("caf\xE9");
        QCOMPARE(m_parts->tasks.tasks().size(), 2);
        const QVariantMap other = m_parts->tasks.tasks().constLast().toMap();
        QCOMPARE(other.value(u"cause"_s).toString(), u"other"_s);
        QCOMPARE(other.value(u"label"_s).toString(), u"caf\uFFFD"_s);
    }

    /// The token can come after the user changed the folder, and the same name there is another file.
    void anotherFolderBeforeTheToken()
    {
        const auto restore = hideTheComputer();
        QVERIFY(QDir(m_home->path()).mkdir(u"Second"_s));
        write(desktop(u"a.txt"_s), "1");
        write(m_home->filePath(u"Second/a.txt"_s), "2");
        QPromise<QString> token;
        token.start();
        m_settings = std::make_unique<DesktopSettings>(m_home->filePath(u"desktop.json"_s));
        m_starter = std::make_unique<AppStarter>([&token](const QString&) {
            return token.future();
        });
        m_apps = std::make_unique<AppsProvider>(QStringList{m_home->filePath(u"apps"_s)}, QString(), QStringList());
        m_parts = std::make_unique<DesktopParts>(*m_settings, *m_starter, *m_apps, m_home->filePath(u"state"_s));
        QTRY_VERIFY(m_parts->items.isComplete());
        QSignalSpy failed(&m_parts->opener, &DesktopOpener::failed);
        m_parts->opener.open({"a.txt"});
        write(m_home->filePath(u"config/user-dirs.dirs"_s), "XDG_DESKTOP_DIR=\"$HOME/Second\"\n");
        QTRY_VERIFY(m_parts->items.files().folder().endsWith(u"/Second"_s));
        QCOMPARE(failed.size(), 0);
        token.addResult(u"token"_s);
        token.finish();
        QTRY_COMPARE(failed.size(), 1);
        const auto failures = failed.at(0).at(0).value<QList<FileOpenFailure>>();
        QCOMPARE(failures.value(0).fileName, "a.txt");
        QCOMPARE(failures.value(0).error, PhosphorServiceFiles::FileOpener::Error::FileMissing);
    }

    /// The bus is not there, so the folder itself opens.
    void anEntryInItsFolder()
    {
        const auto restore = hideTheComputer();
        QVERIFY(QDir(m_home->path()).mkdir(u"other"_s));
        write(desktop(u"a.txt"_s), "x");
        write(m_home->filePath(u"other/b.txt"_s), "x");
        QVERIFY(QFile::link(m_home->filePath(u"other/b.txt"_s), desktop(u"link"_s)));
        QVERIFY(QDir(m_home->path()).mkpath(u"data/applications"_s));
        installProgram(m_home->filePath(u"files"_s));
        write(m_home->filePath(u"data/applications/files.desktop"_s),
              "[Desktop Entry]\nType=Application\nName=Files\nMimeType=inode/directory;\nExec="
                  + QFile::encodeName(m_home->filePath(u"files"_s)) + " %u\n");
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        QVERIFY(!QDBusConnection::sessionBus().isConnected());
        m_parts->opener.showInFolder("a.txt");
        QByteArray out = nextOut();
        QVERIFY2(out.endsWith("/Desktop."), out.constData());
        m_parts->opener.showOriginal("link");
        out = nextOut();
        QVERIFY2(out.endsWith("/other."), out.constData());

        m_parts->opener.showInFolder("gone.txt");
        QTRY_COMPARE(m_parts->tasks.tasks().size(), 1);
        QVariantMap task = m_parts->tasks.tasks().constFirst().toMap();
        QCOMPARE(task.value(u"label"_s).toString(), u"gone.txt"_s);
        QCOMPARE(task.value(u"cause"_s).toString(), u"missing"_s);
        QVERIFY(QFile::remove(m_home->filePath(u"files"_s)));
        m_parts->opener.showInFolder("a.txt");
        QTRY_COMPARE(m_parts->tasks.tasks().size(), 2);
        task = m_parts->tasks.tasks().constLast().toMap();
        QCOMPARE(task.value(u"label"_s).toString(), u"Desktop"_s);
        QCOMPARE(task.value(u"cause"_s).toString(), u"noProgram"_s);
    }

    /// The apps for a file, and the actions of an app link with its app in the launcher.
    void theAppsOfAnIcon()
    {
        const auto restore = hideTheComputer();
        for (const QString& folder : {u"apps"_s, u"data/applications"_s, u"Desktop/folder"_s}) {
            QVERIFY(QDir(m_home->path()).mkpath(folder));
        }
        installProgram(m_home->filePath(u"edit"_s));
        const QByteArray program = QFile::encodeName(m_home->filePath(u"edit"_s));
        // With no MIME database, each file has the second type.
        const QByteArray app =
            "[Desktop Entry]\nType=Application\nName=Edit\nMimeType=text/plain;application/"
            "octet-stream;\nActions=new;bad;\nExec="
            + program + " %F\n[Desktop Action new]\nName=New window\nExec=" + program
            + " --new\n[Desktop Action bad]\nName=Bad\nExec=A=b " + program + "\n";
        for (const QString& path : {u"apps/org.edit.desktop"_s, u"data/applications/org.edit.desktop"_s}) {
            write(m_home->filePath(path), app);
        }
        write(desktop(u"Edit.desktop"_s), app);
        write(desktop(u"Other.desktop"_s), "[Desktop Entry]\nType=Application\nName=Other\nExec=" + program + "\n");
        write(desktop(u"a.txt"_s), "text");
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        PhosphorShellApp::DesktopEntryApps& apps = m_parts->entryApps;
        QSignalSpy ready(&apps, &PhosphorShellApp::DesktopEntryApps::ready);

        QVERIFY(apps.look("a.txt"));
        QTRY_COMPARE(ready.size(), 1);
        QCOMPARE(apps.apps().size(), 1);
        const auto first = apps.apps().constFirst().value<PhosphorServiceFiles::FileOpenApp>();
        QCOMPARE(first.name, u"Edit"_s);
        QCOMPARE(apps.appId(), QString());
        m_parts->opener.open({"a.txt"}, first.id);
        QByteArray out = nextOut();
        QVERIFY2(out.endsWith("/Desktop/a.txt."), out.constData());

        // The old answer does not come for the new icon.
        QVERIFY(apps.look("a.txt"));
        QVERIFY(apps.look("Edit.desktop"));
        QVERIFY(apps.apps().isEmpty());
        QTRY_COMPARE(ready.size(), 2);
        QVERIFY(apps.apps().isEmpty());
        QCOMPARE(apps.appId(), u"org.edit"_s);
        QCOMPARE(apps.actions().size(), 1);
        QCOMPARE(apps.actions().constFirst().value<PhosphorServiceFiles::AppLinkAction>().id, u"new"_s);
        QVERIFY(apps.look("Other.desktop"));
        QTRY_COMPARE(ready.size(), 3);
        QCOMPARE(apps.appId(), QString());
        QVERIFY(!apps.look("folder"));
        QVERIFY(!apps.look(DesktopItems::kTrashName));
        QVERIFY(!apps.look());

        // An action asks as the app itself does, and the look at an app asks nothing.
        QSignalSpy asked(&m_parts->opener, &DesktopOpener::approvalNeeded);
        PhosphorShellApp::DesktopDialogs& dialogs = m_parts->dialogs;
        m_parts->opener.startAction("Edit.desktop", u"new"_s, u"DP-2"_s);
        QTRY_COMPARE(dialogs.kind(), u"AllowLaunch"_s);
        QCOMPARE(dialogs.monitor(), u"DP-2"_s);
        QCOMPARE(asked.size(), 1);
        QCOMPARE(takeOut(), QByteArray());
        // The start is that of the action.
        m_parts->approvals.allow(dialogs.number(), infoOf(dialogs).token);
        QCOMPARE(dialogs.number(), 0);
        out = nextOut();
        QVERIFY2(out.endsWith("|--new."), out.constData());
        QVERIFY(QFile::remove(m_home->filePath(u"edit"_s)));
        m_parts->opener.startAction("Edit.desktop", u"new"_s);
        QTRY_COMPARE(m_parts->tasks.tasks().size(), 1);
        const QVariantMap task = m_parts->tasks.tasks().constFirst().toMap();
        QCOMPARE(task.value(u"open"_s).toString(), u"app"_s);
        QCOMPARE(task.value(u"cause"_s).toString(), u"noProgram"_s);
        QCOMPARE(asked.size(), 1);
    }

    void copiedPaths()
    {
        makeParts();
        QSignalSpy offered(&m_parts->clipboard, &PhosphorShellApp::DesktopClipboard::textOffered);
        m_parts->clipboard.copyPaths({});
        QCOMPARE(offered.size(), 0);
        m_parts->clipboard.copyPaths({"a b.txt", "caf\xE9"});
        QCOMPARE(offered.size(), 1);
        const QByteArray folder = QFile::encodeName(m_parts->items.files().folder());
        const QVariantMap contents = offered.constFirst().constFirst().toMap();
        QCOMPARE(contents.value(u"text/plain"_s).toByteArray(), folder + "/a b.txt\n" + folder + "/caf\xE9");
    }

    void aPictureAsWallpaper()
    {
        QImage image(64, 64, QImage::Format_RGB32);
        image.fill(Qt::darkGreen);
        QVERIFY(image.save(desktop(u"a.png"_s)));
        write(desktop(u"broken.png"_s), "no picture");
        write(desktop(u"gone.png"_s), "x");
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        PhosphorTheme::AppearanceStore store{QString()};
        PhosphorShellPicker::AppearanceLibrary library(&store, QString());
        m_parts->wallpaper.connectTo(library, store);
        const auto wallpapers = [&store] {
            return store.values().value(u"wallpapers"_s).toMap();
        };
        const QString path = m_parts->items.files().folder() + u"/a.png"_s;
        const auto with = [&path](const QString& fit) {
            return QVariantMap{{u"path"_s, path}, {u"fit"_s, fit}};
        };
        // All the monitors have the same one, and then each one has its own.
        m_parts->wallpaper.set("a.png", u"DP-1"_s);
        QTRY_COMPARE(wallpapers(), (QVariantMap{{QString(), with(u"fill"_s)}}));
        const QVariantMap other{{u"path"_s, u"/b.png"_s}, {u"fit"_s, u"fit"_s}};
        QVERIFY(store.setValue(u"wallpapers"_s, QVariantMap{{u"DP-1"_s, other}, {u"DP-2"_s, other}}));
        m_parts->wallpaper.set("a.png", u"DP-1"_s);
        QTRY_COMPARE(wallpapers(), (QVariantMap{{u"DP-1"_s, with(u"fit"_s)}, {u"DP-2"_s, other}}));

        QVERIFY(QFile::remove(desktop(u"gone.png"_s)));
        m_parts->wallpaper.set("gone.png", u"DP-1"_s); // its icon is still there
        QTRY_COMPARE(m_parts->tasks.tasks().size(), 1);
        m_parts->wallpaper.set("broken.png", u"DP-1"_s);
        QTRY_COMPARE(m_parts->tasks.tasks().size(), 2);
        QVariantMap task = m_parts->tasks.tasks().constFirst().toMap();
        QCOMPARE(task.value(u"isWallpaper"_s).toBool(), true);
        QCOMPARE(task.value(u"label"_s).toString(), u"gone.png"_s);
        QCOMPARE(task.value(u"cause"_s).toString(), u"missing"_s);
        task = m_parts->tasks.tasks().constLast().toMap();
        QCOMPARE(task.value(u"cause"_s).toString(), u"notShown"_s);
        QCOMPARE(wallpapers().value(u"DP-1"_s).toMap(), with(u"fit"_s));

        // It is there, and no settings file can hold its name.
        write(desktop(u"x.png"_s), "x");
        QCOMPARE(::rename(QFile::encodeName(desktop(u"x.png"_s)).constData(),
                          QByteArray(QFile::encodeName(desktop()) + "caf\xE9.png").constData()),
                 0);
        QTRY_VERIFY(m_parts->items.files().rowOf("caf\xE9.png") >= 0);
        m_parts->wallpaper.set("caf\xE9.png", u"DP-1"_s);
        QCOMPARE(m_parts->tasks.tasks().size(), 3);
        QCOMPARE(m_parts->tasks.tasks().constLast().toMap().value(u"cause"_s).toString(), u"notShown"_s);
    }

    /// A shell program with special characters in its path, and one that is no path.
    void otherShellPrograms()
    {
        const auto restore = hideTheComputer();
        QVERIFY(QDir(m_home->path()).mkdir(u"bin"_s));
        installProgram(m_home->filePath(u"bin/xdg-terminal-exec"_s));
        const QString odd = m_home->filePath(u"a $b \"c\" 100%"_s);
        installProgram(odd);
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        for (const auto& [shell, argument] : {std::pair(QFile::encodeName(odd), QFile::encodeName(odd)),
                                              std::pair(QByteArray("zsh"), QByteArray("/bin/sh"))}) {
            qputenv("SHELL", shell);
            m_parts->opener.openTerminal();
            const QByteArray out = nextOut();
            QVERIFY(!out.isEmpty());
            QVERIFY2(out.endsWith(QByteArray('|' + argument + '.')), out.constData());
        }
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
        PhosphorShellApp::DesktopDialogs& dialogs = m_parts->dialogs;
        QTRY_COMPARE(dialogs.kind(), u"AllowLaunch"_s);
        QCOMPARE(infoOf(dialogs).displayName, u"App"_s);
        // An answer to another question does nothing.
        m_parts->approvals.allow(dialogs.number() + 1, infoOf(dialogs).token);
        QVERIFY(dialogs.number() != 0);
        m_parts->approvals.allow(dialogs.number(), infoOf(dialogs).token);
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
        QCOMPARE(dialogs.number(), 0);
    }

    /// The user must see what starts, so a file that changes under the question gives a new one.
    void anAppLinkThatChanges()
    {
        const auto restore = hideTheComputer();
        installProgram(m_home->filePath(u"app"_s));
        const QByteArray start =
            "[Desktop Entry]\nType=Application\nName=App\nExec=" + QFile::encodeName(m_home->filePath(u"app"_s));
        write(desktop(u"App.desktop"_s), start + " one\n");
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        PhosphorShellApp::DesktopDialogs& dialogs = m_parts->dialogs;
        m_parts->approvals.ask("App.desktop", {}, u"DP-1"_s);
        QTRY_VERIFY(dialogs.number() != 0);
        const quint64 first = dialogs.number();
        const QByteArray token = infoOf(dialogs).token;
        write(desktop(u"App.desktop"_s), start + " two\n");
        m_parts->approvals.allow(first, token);
        QTRY_VERIFY(dialogs.number() > first);
        QCOMPARE(infoOf(dialogs).command.constLast(), u"two"_s);
        QCOMPARE(dialogs.monitor(), u"DP-1"_s);
        QCOMPARE(takeOut(), QByteArray());
        m_parts->approvals.allow(dialogs.number(), infoOf(dialogs).token);
        const QByteArray out = nextOut();
        QVERIFY2(out.endsWith("|two."), out.constData());

        // Without the approval, it asks again. The same link has only one question.
        const auto mayLaunch = [this] {
            const DesktopFolderModel& files = m_parts->items.files();
            return files.index(files.rowOf("App.desktop")).data(DesktopFolderModel::MayLaunchRole).toBool();
        };
        QTRY_VERIFY(mayLaunch());
        m_parts->approvals.disallow("App.desktop");
        QTRY_VERIFY(!mayLaunch());
        m_parts->opener.open({"App.desktop"});
        QTRY_COMPARE(dialogs.kind(), u"AllowLaunch"_s);
        const quint64 before = dialogs.number();
        m_parts->opener.open({"App.desktop"});
        QTRY_VERIFY(dialogs.number() > before);
        dialogs.close(dialogs.number());
        QCOMPARE(dialogs.number(), 0);
    }

    void aListOfAllowedAppsThatCannotBeUsed()
    {
        const auto restore = hideTheComputer();
        installProgram(m_home->filePath(u"app"_s));
        write(desktop(u"App.desktop"_s),
              "[Desktop Entry]\nType=Application\nName=App\nExec=" + QFile::encodeName(m_home->filePath(u"app"_s))
                  + "\n");
        makeParts();
        // A folder in the place of the file.
        QVERIFY(QDir().mkpath(m_parts->items.files().approvalStore()));
        QTRY_VERIFY(m_parts->items.isComplete());
        PhosphorShellApp::DesktopDialogs& dialogs = m_parts->dialogs;
        m_parts->approvals.ask("App.desktop", {}, {});
        QTRY_COMPARE(dialogs.kind(), u"AllowLaunch"_s);
        const quint64 first = dialogs.number();
        m_parts->approvals.allow(first, infoOf(dialogs).token);
        QTRY_VERIFY(dialogs.number() > first);
        QCOMPARE(dialogs.values().value(u"storeUsable"_s).toBool(), false);
        QCOMPARE(infoOf(dialogs).displayName, u"App"_s);
        QCOMPARE(takeOut(), QByteArray());
        QVERIFY(m_parts->tasks.tasks().isEmpty());

        // Nothing can start with such a list, so the card does not say that the app can.
        QSignalSpy ended(&m_parts->opener.links(), &PhosphorServiceFiles::AppLinks::finished);
        m_parts->approvals.disallow("App.desktop");
        QTRY_COMPARE(ended.size(), 1);
        QVERIFY(m_parts->tasks.tasks().isEmpty());
    }

    void anApprovalThatStays()
    {
        write(desktop(u"App.desktop"_s), "[Desktop Entry]\nType=Application\nName=App\nExec=/bin/sh\n");
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        QSignalSpy ended(&m_parts->opener.links(), &PhosphorServiceFiles::AppLinks::finished);
        m_parts->opener.links().inspect("App.desktop");
        QTRY_COMPARE(ended.size(), 1);
        m_parts->opener.links().allow("App.desktop",
                                      ended.at(0).at(0).value<PhosphorServiceFiles::AppLinkResult>().info.token);
        QTRY_COMPARE(m_parts->items.labelOf("App.desktop"), u"App"_s);
        // A folder in the place of the lock, so the list can be read and not changed.
        const QString lock = m_parts->items.files().approvalStore() + u".lock"_s;
        QVERIFY(QFile::remove(lock));
        QVERIFY(QDir().mkpath(lock));
        m_parts->approvals.disallow("App.desktop");
        QTRY_COMPARE(m_parts->tasks.tasks().size(), 1);
        const QVariantMap task = m_parts->tasks.tasks().constFirst().toMap();
        QCOMPARE(task.value(u"setting"_s).toString(), u"launching"_s);
        QCOMPARE(task.value(u"label"_s).toString(), u"App"_s);
        QCOMPARE(task.value(u"cause"_s).toString(), u"other"_s);
    }

    /// The same name in another folder is another file, so no question of the old folder stays or comes late.
    void anotherFolderUnderAQuestion()
    {
        const auto restore = hideTheComputer();
        write(desktop(u"App.desktop"_s), "[Desktop Entry]\nType=Application\nName=App\nExec=/bin/sh\n");
        write(desktop(u"a.unknown"_s), "1");
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        PhosphorShellApp::DesktopDialogs& dialogs = m_parts->dialogs;
        QSignalSpy listed(&m_parts->opener, &DesktopOpener::appsListed);
        QSignalSpy read(&m_parts->opener.links(), &PhosphorServiceFiles::AppLinks::finished);
        const auto ask = [this] {
            m_parts->approvals.ask("App.desktop", {}, {});
            m_parts->appChoice.ask("a.unknown", {});
        };
        // Only the signal counts here. A real change comes at a time that no test knows.
        const auto changeFolder = [this] {
            Q_EMIT const_cast<DesktopFolderModel&>(m_parts->items.files()).folderChanged();
        };
        ask();
        QTRY_VERIFY(listed.size() == 1 && read.size() == 1);
        QVERIFY(dialogs.number() != 0);
        changeFolder();
        QCOMPARE(dialogs.number(), 0);
        const qsizetype tasks = m_parts->tasks.tasks().size();
        // The results wait in the event loop while the folder changes.
        ask();
        changeFolder();
        QTRY_VERIFY(listed.size() == 2 && read.size() == 2);
        QCOMPARE(dialogs.number(), 0);
        QCOMPARE(m_parts->tasks.tasks().size(), tasks);
        // A new question comes as before.
        ask();
        QTRY_VERIFY(dialogs.number() != 0);
    }

    /// No installed app opens the type, so the user selects one.
    void theAppForAFile()
    {
        const auto restore = hideTheComputer();
        installProgram(m_home->filePath(u"view"_s));
        QVERIFY(QDir(m_home->path()).mkpath(u"data/applications"_s));
        write(m_home->filePath(u"data/applications/view.desktop"_s),
              "[Desktop Entry]\nType=Application\nName=View\nMimeType=image/png;\nExec="
                  + QFile::encodeName(m_home->filePath(u"view"_s)) + " %F\n");
        for (const QString& name : {u"a.txt"_s, u"b.txt"_s, u"c.txt"_s, u"p.pdf"_s}) {
            write(desktop(name), "text");
        }
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        PhosphorShellApp::DesktopDialogs& dialogs = m_parts->dialogs;
        m_parts->opener.open({"a.txt", "b.txt", "gone.txt"}, {}, u"DP-1"_s);
        QTRY_COMPARE(dialogs.kind(), u"OpenWith"_s);
        QCOMPARE(dialogs.monitor(), u"DP-1"_s);
        QCOMPARE(dialogs.values().value(u"label"_s).toString(), u"a.txt"_s);
        QCOMPARE(dialogs.values().value(u"count"_s).toInt(), 2);
        const QVariantList apps = dialogs.values().value(u"apps"_s).toList();
        QCOMPARE(apps.size(), 1);
        const auto app = apps.constFirst().value<PhosphorServiceFiles::FileOpenApp>();
        QCOMPARE(app.name, u"View"_s);
        // The card tells only the file that is gone.
        QCOMPARE(m_parts->tasks.tasks().size(), 1);
        QCOMPARE(m_parts->tasks.tasks().constFirst().toMap().value(u"failed"_s).toInt(), 1);

        m_parts->appChoice.pick(dialogs.number(), app.id, false);
        QByteArray out = nextOut();
        QVERIFY2(out.contains("/Desktop/a.txt") && out.contains("/Desktop/b.txt"), out.constData());
        QCOMPARE(dialogs.number(), 0);

        // "Always" counts for the files of this type that wait too, and for the next one.
        QSignalSpy listed(&m_parts->opener, &DesktopOpener::appsListed);
        m_parts->appChoice.ask("b.txt", u"DP-2"_s);
        const auto withNoApp = [](const QByteArray& name) {
            PhosphorServiceFiles::FileOpenFailure entry;
            entry.fileName = name;
            entry.mimeType = u"text/plain"_s;
            return entry;
        };
        m_parts->appChoice.askForEach({withNoApp("a.txt"), withNoApp("b.txt")}, u"DP-2"_s);
        QTRY_COMPARE(listed.size(), 2);
        QCOMPARE(dialogs.values().value(u"label"_s).toString(), u"b.txt"_s);
        QCOMPARE(dialogs.values().value(u"count"_s).toInt(), 1);
        if (dialogs.values().value(u"mimeType"_s).toString() == u"application/octet-stream"_s) {
            QSKIP("this computer has no MIME database");
        }
        m_parts->appChoice.pick(dialogs.number(), app.id, true);
        QCOMPARE(dialogs.number(), 0);
        out = nextOut();
        QCOMPARE(out.count("/Desktop/b.txt"), 1);
        QCOMPARE(out.count("/Desktop/a.txt"), 1);
        m_parts->opener.open({"c.txt"});
        out = nextOut();
        QVERIFY2(out.endsWith("/Desktop/c.txt."), out.constData());
        QCOMPARE(dialogs.number(), 0);
        QVERIFY(QFile::remove(m_home->filePath(u"config/mimeapps.list"_s)));

        // Each type has its own question, in the order of the files. "Cancel" is only for that type.
        m_parts->opener.open({"a.txt", "p.pdf", "b.txt"});
        QTRY_COMPARE(dialogs.values().value(u"count"_s).toInt(), 2);
        QCOMPARE(dialogs.values().value(u"label"_s).toString(), u"a.txt"_s);
        QTRY_COMPARE(listed.size(), 4);
        dialogs.close(dialogs.number());
        QCOMPARE(dialogs.values().value(u"count"_s).toInt(), 1);
        QCOMPARE(dialogs.values().value(u"label"_s).toString(), u"p.pdf"_s);

        // The one that is gone by now has a card, and the other one still has its question.
        dialogs.close(dialogs.number());
        m_parts->appChoice.askForEach({withNoApp("gone.txt"), withNoApp("c.txt")}, {});
        QTRY_COMPARE(dialogs.values().value(u"label"_s).toString(), u"c.txt"_s);
        QCOMPARE(dialogs.values().value(u"count"_s).toInt(), 1);
        QCOMPARE(m_parts->tasks.tasks().constLast().toMap().value(u"label"_s).toString(), u"gone.txt"_s);
        QCOMPARE(m_parts->tasks.tasks().constLast().toMap().value(u"failed"_s).toInt(), 1);
        dialogs.close(dialogs.number());

        // The type is the one at the end of a link, so two links can have two questions.
        write(desktop(u"m.desktop"_s), "[Desktop Entry]\nType=Link\nName=M\nURL=mailto:a@example.org\n");
        write(desktop(u"n.desktop"_s), "[Desktop Entry]\nType=Link\nName=N\nURL=magnet:?xt=1\n");
        QTRY_COMPARE(m_parts->items.labelOf("n.desktop"), u"N"_s);
        QTRY_COMPARE(m_parts->items.labelOf("m.desktop"), u"M"_s);
        const qsizetype lists = listed.size();
        m_parts->opener.open({"m.desktop", "n.desktop"});
        QTRY_COMPARE(listed.size(), lists + 2);
        QCOMPARE(dialogs.values().value(u"label"_s).toString(), u"M"_s);
        QCOMPARE(dialogs.values().value(u"mimeType"_s).toString(), u"x-scheme-handler/mailto"_s);
        dialogs.close(dialogs.number());
        QCOMPARE(dialogs.values().value(u"label"_s).toString(), u"N"_s);
        dialogs.close(dialogs.number());
        QCOMPARE(dialogs.number(), 0);
        m_parts->opener.open({"p.pdf"});
        QTRY_COMPARE(dialogs.values().value(u"label"_s).toString(), u"p.pdf"_s);

        // A folder in the place of the list, so the choice is not saved. The file opens all the same.
        QVERIFY(QDir(m_home->path()).mkpath(u"config/mimeapps.list"_s));
        const qsizetype before = m_parts->tasks.tasks().size();
        m_parts->appChoice.pick(dialogs.number(), app.id, true);
        out = nextOut();
        QVERIFY2(out.endsWith("/Desktop/p.pdf."), out.constData());
        QTRY_COMPARE(m_parts->tasks.tasks().size(), before + 1);
        const QVariantMap task = m_parts->tasks.tasks().constLast().toMap();
        QCOMPARE(task.value(u"setting"_s).toString(), u"defaultApp"_s);
        QCOMPARE(task.value(u"label"_s).toString(), u"View"_s);
        QCOMPARE(task.value(u"cause"_s).toString(), u"other"_s);
    }

    void theTrashGetsEmpty()
    {
        QVERIFY(QDir(m_home->path()).mkpath(u"data/Trash/files"_s));
        QVERIFY(QDir(m_home->path()).mkpath(u"data/Trash/info"_s));
        const auto put = [this](const QString& name) {
            write(m_home->filePath(u"data/Trash/info/"_s + name + u".trashinfo"_s),
                  "[Trash Info]\nPath=/none/a\nDeletionDate=2026-01-01T00:00:00\n");
            write(m_home->filePath(u"data/Trash/files/"_s + name), "12345");
        };
        const auto left = [this] {
            return QDir(m_home->filePath(u"data/Trash/files"_s)).entryList(QDir::Files | QDir::Hidden, QDir::Name);
        };
        put(u"a"_s);
        put(u"b"_s);
        makeParts();
        auto& trash = m_parts->trash;
        auto& dialogs = m_parts->dialogs;
        const auto list = [&dialogs] {
            return dialogs.values().value(u"list"_s).toMap();
        };
        QTRY_VERIFY(!trash.isEmpty());
        trash.askToEmpty(u"DP-1"_s);
        QTRY_COMPARE(dialogs.kind(), u"EmptyTrash"_s);
        QCOMPARE(dialogs.monitor(), u"DP-1"_s);
        QCOMPARE(list().value(u"count"_s).toInt(), 2);
        QCOMPARE(list().value(u"size"_s).toInt(), 10);
        QCOMPARE(list().value(u"isSizeKnown"_s).toBool(), true);

        // "Cancel" deletes nothing, and the old question has no answer any more.
        const quint64 canceled = dialogs.number();
        const quint64 oldList = list().value(u"id"_s).toULongLong();
        dialogs.close(canceled);
        trash.empty(canceled, oldList);

        // A question that is asked again has the new count. An answer to the one before does nothing.
        trash.askToEmpty(u"DP-1"_s);
        QTRY_COMPARE(dialogs.kind(), u"EmptyTrash"_s);
        const quint64 before = dialogs.number();
        put(u"c"_s);
        trash.askToEmpty(u"DP-2"_s);
        QTRY_COMPARE(list().value(u"count"_s).toInt(), 3);
        QCOMPARE(dialogs.monitor(), u"DP-2"_s);
        QVERIFY(dialogs.number() != before);
        trash.empty(before, list().value(u"id"_s).toULongLong());
        QVERIFY(dialogs.number() != 0);

        // Another list came, so the yes does not count, and the question comes again.
        put(u"d"_s);
        QSignalSpy finished(&m_parts->actions, &FileActions::finished);
        m_parts->actions.listTrash();
        QTRY_COMPARE(finished.size(), 1);
        trash.empty(dialogs.number(), list().value(u"id"_s).toULongLong());
        QCOMPARE(dialogs.number(), 0);
        QTRY_COMPARE(list().value(u"count"_s).toInt(), 4);
        QCOMPARE(dialogs.monitor(), u"DP-2"_s);
        QCOMPARE(left().size(), 4);

        // What came after the question stays.
        put(u"e"_s);
        finished.clear();
        trash.empty(dialogs.number(), list().value(u"id"_s).toULongLong());
        QTRY_COMPARE(finished.size(), 1);
        const auto result = finished.at(0).at(0).value<FileActionResult>();
        QCOMPARE(result.action, FileAction::EmptyTrash);
        QCOMPARE(result.error, FileActionError::NoError);
        QCOMPARE(left(), QStringList{u"e"_s});
        QCOMPARE(dialogs.number(), 0);
        QCOMPARE(m_parts->tasks.tasks().size(), 0);
        QTRY_COMPARE(trash.count(), 1);
    }
    void theProperties()
    {
        QVERIFY(QDir().mkpath(desktop(u"Work"_s)));
        write(desktop(u"Work/b"_s), "12345");
        write(desktop(u"a.txt"_s), "123");
        write(desktop(u"Web.desktop"_s), "[Desktop Entry]\nType=Link\nName=Web\nURL=https://example.org/\n");
        write(desktop(u"App.desktop"_s), "[Desktop Entry]\nType=Application\nName=App\nExec=/bin/sh one\n");
        QVERIFY(QFile::link(desktop(u"a.txt"_s), desktop(u"link"_s)));
        QImage image(7, 5, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(desktop(u"p.png"_s)));
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        auto& dialogs = m_parts->dialogs;
        const auto fact = [&dialogs](const QString& name) {
            return dialogs.values().value(u"facts"_s).toMap().value(name);
        };
        const auto show = [this](const QByteArrayList& names) {
            m_parts->properties.show(names, u"DP-1"_s);
        };
        m_parts->properties.setPauses(50ms, 100ms);
        show({"gone.txt"});
        QCOMPARE(dialogs.number(), 0);

        show({"a.txt"});
        QCOMPARE(dialogs.kind(), u"Properties"_s);
        QCOMPARE(dialogs.monitor(), u"DP-1"_s);
        QCOMPARE(fact(u"label"_s).toString(), u"a.txt"_s);
        QVERIFY(fact(u"modified"_s).toLongLong() > 0);
        QVERIFY(fact(u"folder"_s).toString().endsWith(u"/Desktop"_s));
        QTRY_COMPARE(fact(u"size"_s).toInt(), 3);
        QCOMPARE(fact(u"canRead"_s).toBool(), true);
        QCOMPARE(fact(u"canChange"_s).toBool(), true);
        QCOMPARE(dialogs.values().value(u"previewPath"_s).toString(), QString());
        // The file changes while the dialog is open.
        const quint64 first = dialogs.number();
        write(desktop(u"a.txt"_s), "123456");
        QTRY_COMPARE(fact(u"size"_s).toInt(), 6);
        QCOMPARE(dialogs.number(), first);

        // Another icon takes the dialog, and the link has no facts of its original.
        show({"link"});
        QVERIFY(dialogs.number() != first);
        QVERIFY(fact(u"linkTarget"_s).toString().endsWith(u"/Desktop/a.txt"_s));
        QVERIFY(!fact(u"modified"_s).isValid());
        show({"Web.desktop"});
        QCOMPARE(fact(u"url"_s).toString(), u"https://example.org/"_s);
        QVERIFY(fact(u"path"_s).toString().endsWith(u"/Web.desktop"_s));
        QVERIFY(!fact(u"folder"_s).isValid());
        show({"p.png"});
        QVERIFY(dialogs.values().value(u"previewPath"_s).toString().endsWith(u"/Desktop/p.png"_s));
        QTRY_COMPARE(fact(u"pictureWidth"_s).toInt(), 7);
        QCOMPARE(fact(u"pictureHeight"_s).toInt(), 5);
        // Another file with the same name and the same time takes its place, and it is no picture that shows.
        const quint64 picture = dialogs.number();
        const QDateTime time = QFileInfo(desktop(u"p.png"_s)).lastModified();
        write(m_home->filePath(u"new.png"_s), "broken");
        {
            QFile file(m_home->filePath(u"new.png"_s));
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(file.setFileTime(time, QFileDevice::FileModificationTime));
        }
        QCOMPARE(::rename(QFile::encodeName(m_home->filePath(u"new.png"_s)).constData(),
                          QFile::encodeName(desktop(u"p.png"_s)).constData()),
                 0);
        QTRY_COMPARE(fact(u"size"_s).toInt(), 6);
        QVERIFY(!fact(u"pictureWidth"_s).isValid());
        QCOMPARE(dialogs.number(), picture);
        show({"App.desktop"});
        QCOMPARE(fact(u"mayLaunch"_s), QVariant(false));
        QTRY_VERIFY(fact(u"commandText"_s).toString().endsWith(u" one"_s));
        // A question comes before the properties, and they follow its answer.
        const quint64 app = dialogs.number();
        m_parts->approvals.ask("App.desktop", {}, u"DP-1"_s);
        QTRY_COMPARE(dialogs.kind(), u"AllowLaunch"_s);
        const QByteArray token = infoOf(dialogs).token;
        dialogs.close(dialogs.number());
        QCOMPARE(dialogs.number(), app);
        m_parts->opener.links().allow("App.desktop", token);
        QTRY_COMPARE(fact(u"mayLaunch"_s), QVariant(true));

        show({"a.txt", "Work", "p.png"});
        QCOMPARE(fact(u"count"_s).toInt(), 3);
        QCOMPARE(fact(u"folders"_s).toInt(), 1);
        QCOMPARE(fact(u"files"_s).toInt(), 2);
        const qint64 size = 6 + 5 + QFileInfo(desktop(u"p.png"_s)).size();
        QTRY_COMPARE(fact(u"size"_s).toLongLong(), size);
        // The content of a folder gives no change on the desktop, so the dialog counts again.
        write(desktop(u"Work/c"_s), "12345");
        QTRY_COMPARE_WITH_TIMEOUT(fact(u"size"_s).toLongLong(), size + 5, 60000);
        // The dialog follows the files that are left, and goes with the last one.
        QVERIFY(QFile::remove(desktop(u"p.png"_s)));
        QTRY_COMPARE(fact(u"count"_s).toInt(), 2);
        QTRY_COMPARE(fact(u"size"_s).toLongLong(), 16);
        show({"a.txt"});
        QVERIFY(QFile::remove(desktop(u"a.txt"_s)));
        QTRY_COMPARE(dialogs.number(), 0);

        // A write into the same file makes another kind of link of it.
        show({"App.desktop"});
        QTRY_VERIFY(fact(u"commandText"_s).isValid());
        write(desktop(u"App.desktop"_s), "[Desktop Entry]\nType=Link\nName=App\nURL=https://example.org/\n");
        QTRY_COMPARE(fact(u"url"_s).toString(), u"https://example.org/"_s);
        QVERIFY(!fact(u"commandText"_s).isValid() && !fact(u"mayLaunch"_s).isValid());

        show({PhosphorShellApp::DesktopItems::kTrashName});
        QCOMPARE(fact(u"kind"_s).toInt(), int(PhosphorShellDesktop::IconKind::Trash));
        QCOMPARE(fact(u"items"_s).toInt(), 0);
        QVERIFY(QDir(m_home->path()).mkpath(u"data/Trash/files"_s));
        write(m_home->filePath(u"data/Trash/files/x"_s), "1");
        QTRY_COMPARE(fact(u"items"_s).toInt(), 1);
    }
    /// A part that nobody can read takes the size away, and the dialog counts again.
    void aFolderThatLosesItsSize()
    {
        if (::geteuid() == 0) {
            QSKIP("root reads each folder");
        }
        const QString closed = desktop(u"Work/closed"_s);
        QVERIFY(QDir(m_home->path()).mkpath(closed));
        write(desktop(u"Work/a"_s), "12345");
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        const auto size = [this] {
            return m_parts->dialogs.values().value(u"facts"_s).toMap().value(u"size"_s);
        };
        m_parts->properties.setPauses(50ms, 100ms);
        m_parts->properties.show({"Work"}, {});
        QTRY_COMPARE(size().toInt(), 5);
        const QFileDevice::Permissions all = QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner;
        const auto open = qScopeGuard([&] {
            QFile::setPermissions(closed, all);
        });
        QVERIFY(QFile::setPermissions(closed, {}));
        QTRY_VERIFY_WITH_TIMEOUT(!size().isValid(), 60000);
        QVERIFY(QFile::setPermissions(closed, all));
        QTRY_COMPARE_WITH_TIMEOUT(size().toInt(), 5, 60000);
    }

    void theDropsOnTheDesktop()
    {
        QVERIFY(QDir(m_home->path()).mkpath(u"far"_s));
        write(m_home->filePath(u"far/new.txt"_s), "new");
        for (const QString& name : {u"a.txt"_s, u"b.txt"_s}) {
            write(m_home->filePath(u"far/"_s + name), "far");
            write(desktop(name), "here");
        }
        makeParts();
        QObject layer;
        m_parts->monitors.setGrid(&layer, {}, u"DP-1"_s, 10, 5, true);
        QTRY_VERIFY(m_parts->items.isComplete());
        QTRY_VERIFY(cellOf("a.txt") != QPointF(-1, -1));
        auto& drops = m_parts->drops;
        const QByteArray far = QFile::encodeName(m_home->filePath(u"far/"_s));

        drops.takeFiles({far + "new.txt"}, false, u"DP-1"_s, 6, 3);
        QTRY_COMPARE(cellOf("new.txt"), QPointF(6, 3));
        QVERIFY(QFile::exists(m_home->filePath(u"far/new.txt"_s)));

        // A copy of an icon gets a number, and the icon stays at its place.
        const QPointF place = cellOf("a.txt");
        drops.copyHere({"a.txt"}, u"DP-1"_s, 7, 2);
        QTRY_COMPARE(cellOf("a 2.txt"), QPointF(7, 2));
        QCOMPARE(cellOf("a.txt"), place);

        // The name is taken, so the answer decides where the file goes. The question is on the monitor of the drop.
        drops.takeFiles({far + "a.txt"}, true, u"DP-1"_s, 8, 1);
        QTRY_VERIFY(!m_parts->tasks.conflict().value<PhosphorServiceFiles::FileConflict>().fileName.isEmpty());
        QCOMPARE(m_parts->tasks.conflictMonitor(), u"DP-1"_s);
        QVERIFY(m_parts->tasks.conflictIsOnDesktop());
        const auto conflict = m_parts->tasks.conflict().value<PhosphorServiceFiles::FileConflict>();
        m_parts->tasks.answer(conflict.question, PhosphorServiceFiles::FileConflictAnswer::KeepBoth, false);
        QTRY_COMPARE(cellOf("a 3.txt"), QPointF(8, 1));
        QCOMPARE(cellOf("a.txt"), place);
        QTRY_VERIFY(!QFile::exists(m_home->filePath(u"far/a.txt"_s)));

        // The first file gets its place while the second one still waits.
        const auto asked = [this] {
            return m_parts->tasks.conflict().value<PhosphorServiceFiles::FileConflict>();
        };
        write(m_home->filePath(u"far/a.txt"_s), "far");
        drops.takeFiles({far + "a.txt", far + "b.txt"}, false, u"DP-1"_s, 9, 4);
        QTRY_COMPARE(asked().fileName, QByteArray("a.txt"));
        m_parts->tasks.answer(asked().question, PhosphorServiceFiles::FileConflictAnswer::KeepBoth, false);
        QTRY_COMPARE(asked().fileName, QByteArray("b.txt"));
        QTRY_COMPARE(cellOf("a 4.txt"), QPointF(9, 4));
        QSignalSpy finished(&m_parts->actions, &FileActions::finished);
        m_parts->tasks.answer(asked().question, PhosphorServiceFiles::FileConflictAnswer::Skip, false);
        QTRY_COMPARE(finished.size(), 1);

        // "Replace" takes the name away for a moment, and a scan can fall into it. The icon then comes back as a new
        // one, and it still keeps its place.
        drops.takeFiles({far + "b.txt"}, false, u"DP-1"_s, 4, 4);
        QTRY_COMPARE(asked().fileName, QByteArray("b.txt"));
        const QPointF before = cellOf("b.txt");
        QVERIFY(before != QPointF(4, 4));
        const QString away = m_home->filePath(u"b.txt"_s);
        QVERIFY(QFile::rename(desktop(u"b.txt"_s), away));
        QTRY_VERIFY(m_parts->items.files().rowOf("b.txt") < 0);
        QVERIFY(QFile::rename(away, desktop(u"b.txt"_s)));
        QTRY_COMPARE(cellOf("b.txt"), before);
        m_parts->tasks.answer(asked().question, PhosphorServiceFiles::FileConflictAnswer::Replace, false);
        QTRY_COMPARE(finished.size(), 2);
        QFile replaced(desktop(u"b.txt"_s));
        QVERIFY(replaced.open(QIODevice::ReadOnly));
        QCOMPARE(replaced.readAll(), QByteArray("far"));
        QTest::qWait(300);
        QTRY_COMPARE(cellOf("b.txt"), before);

        // A second try goes to the same place.
        drops.takeFiles({far + "late.txt"}, false, u"DP-1"_s, 5, 4);
        QTRY_COMPARE(finished.size(), 3);
        QCOMPARE(m_parts->tasks.tasks().size(), 1);
        QVERIFY(m_parts->tasks.tasks().constFirst().toMap().value(u"isEnded"_s).toBool());
        write(m_home->filePath(u"far/late.txt"_s), "far");
        m_parts->tasks.retry(m_parts->tasks.tasks().constFirst().toMap().value(u"id"_s).toULongLong(),
                             {QByteArray(far + "late.txt")});
        QTRY_COMPARE(cellOf("late.txt"), QPointF(5, 4));
    }
    void theDropsOnAFolder()
    {
        QVERIFY(QDir(m_home->path()).mkpath(u"far"_s) && QDir().mkpath(desktop(u"Work"_s)));
        write(m_home->filePath(u"far/b.txt"_s), "far");
        for (const QString& name : {u"a.txt"_s, u"b.txt"_s, u"c.txt"_s, u"d.txt"_s, u"e.txt"_s}) {
            write(desktop(name), "here");
        }
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        auto& drops = m_parts->drops;
        QSignalSpy finished(&m_parts->actions, &PhosphorServiceFiles::FileActions::finished);
        // The view moves the icons into the folders on the same disk.
        QTRY_COMPARE(drops.sameDisk()->names(), QByteArrayList{"Work"});
        const auto idOf = [this](const QByteArray& name) {
            const auto& files = m_parts->items.files();
            return PhosphorServiceFiles::toText(files.entries()[size_t(files.rowOf(name))].id);
        };
        const QString work = idOf("Work");

        drops.copyInto({"a.txt"}, "Work", work, u"DP-1"_s);
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(QFile::exists(desktop(u"Work/a.txt"_s)) && QFile::exists(desktop(u"a.txt"_s)));
        drops.moveInto({"b.txt", "c.txt"}, {idOf("b.txt"), idOf("c.txt")}, "Work", work, u"DP-1"_s);
        QTRY_COMPARE(finished.size(), 2);
        QVERIFY(QFile::exists(desktop(u"Work/c.txt"_s)) && !QFile::exists(desktop(u"c.txt"_s)));

        // The name is taken in the folder, and not on the desktop.
        drops.takeFilesInto({QFile::encodeName(m_home->filePath(u"far/b.txt"_s))}, true, "Work", work, u"DP-2"_s);
        QTRY_VERIFY(!m_parts->tasks.conflict().value<PhosphorServiceFiles::FileConflict>().fileName.isEmpty());
        QVERIFY(!m_parts->tasks.conflictIsOnDesktop());
        QCOMPARE(m_parts->tasks.conflictMonitor(), u"DP-2"_s);
        const auto conflict = m_parts->tasks.conflict().value<PhosphorServiceFiles::FileConflict>();
        QCOMPARE(conflict.existing.place, u"Work"_s);
        m_parts->tasks.answer(conflict.question, PhosphorServiceFiles::FileConflictAnswer::KeepBoth, false);
        QTRY_COMPARE(finished.size(), 3);
        QVERIFY(QFile::exists(desktop(u"Work/b 2.txt"_s)));
        QVERIFY(!QFile::exists(m_home->filePath(u"far/b.txt"_s)));

        // Another folder has the name now, so nothing is copied, and the card names the folder.
        drops.copyInto({"d.txt"}, "Work", idOf("a.txt"), u"DP-1"_s);
        QTRY_COMPARE(finished.size(), 4);
        QCOMPARE(finished.at(3).at(0).value<FileActionResult>().error, FileActionError::ChangedSince);
        const auto card = [this] {
            return m_parts->tasks.tasks().value(0).toMap();
        };
        QVERIFY(card().value(u"isEnded"_s).toBool());
        QCOMPARE(card().value(u"place"_s).toString(), u"Work"_s);
        QVERIFY(!QFile::exists(desktop(u"Work/d.txt"_s)));
        m_parts->tasks.dismiss(card().value(u"id"_s).toULongLong());

        // A second try knows the folder and the file that it is about.
        const QStringList ids{idOf("e.txt"), idOf("d.txt")};
        const QString away = m_home->filePath(u"d.txt"_s);
        QVERIFY(QFile::rename(desktop(u"d.txt"_s), away));
        drops.moveInto({"e.txt", "d.txt"}, ids, "Work", work, u"DP-1"_s);
        QTRY_COMPARE(finished.size(), 5);
        QVERIFY(QFile::exists(desktop(u"Work/e.txt"_s)));
        QVERIFY(QFile::rename(away, desktop(u"d.txt"_s)));
        m_parts->tasks.retry(card().value(u"id"_s).toULongLong(), {QByteArray("d.txt")});
        QTRY_COMPARE(finished.size(), 6);
        QCOMPARE(finished.at(5).at(0).value<FileActionResult>().error, FileActionError::NoError);
        QVERIFY(QFile::exists(desktop(u"Work/d.txt"_s)));
    }
    void theListOfADrag()
    {
        QVERIFY(QDir().mkpath(desktop(u"Work"_s)) && QDir().mkpath(desktop(u"Worker"_s)));
        write(desktop(u"a b.txt"_s), "1");
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        auto& drops = m_parts->drops;
        const QByteArray list = drops.fileListOf({"a b.txt", "Work"});
        QVERIFY2(list.contains("a%20b.txt\r\n"), list.constData());
        QVariantMap read = drops.readList(list);
        QVERIFY(!read.contains(u"reason"_s));
        QCOMPARE(read.value(u"paths"_s).toList().size(), 2);
        QCOMPARE(read.value(u"label"_s).toString(), QString());
        // The folder itself takes nothing, and one whose name only starts in the same way does.
        QCOMPARE(read.value(u"refusedFolders"_s).toList(), QVariantList{QByteArray("Work")});
        read = drops.readList(drops.fileListOf({"a b.txt"}));
        QCOMPARE(read.value(u"label"_s).toString(), u"a b.txt"_s);
        QVERIFY(read.value(u"refusedFolders"_s).toList().isEmpty());
        // A folder above the desktop has all of them.
        read = drops.readList("file://" + QFile::encodeName(m_home->path()) + "\r\n");
        QCOMPARE(read.value(u"refusedFolders"_s).toList().size(), 2);
        QVERIFY(!drops.readList("file://another.computer/a\r\n").value(u"reason"_s).toString().isEmpty());
        QVERIFY(!drops.readList({}).value(u"reason"_s).toString().isEmpty());
    }
    void intoANewFolder()
    {
        for (const QString& name : {u"a.txt"_s, u"b.txt"_s, u"c.txt"_s}) {
            write(desktop(name), "1");
        }
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        QSignalSpy made(&m_parts->newFiles, &PhosphorShellApp::DesktopNewFiles::made);
        QSignalSpy finished(&m_parts->actions, &PhosphorServiceFiles::FileActions::finished);
        const auto& files = m_parts->items.files();
        const auto idOf = [&files](const QByteArray& name) {
            return PhosphorServiceFiles::toText(files.entries()[size_t(files.rowOf(name))].id);
        };
        m_parts->drops.moveToNewFolder({}, {}, u"DP-1"_s);
        m_parts->drops.moveToNewFolder({"a.txt", "b.txt"}, {idOf("a.txt"), idOf("b.txt")}, u"DP-1"_s);
        // The name field comes when the icons are in the folder.
        QTRY_COMPARE(made.size(), 1);
        QCOMPARE(made.at(0).at(0).toByteArray(), QByteArray("New folder"));
        QCOMPARE(made.at(0).at(1).toString(), u"DP-1"_s);
        QCOMPARE(finished.size(), 2);
        QCOMPARE(QDir(desktop(u"New folder"_s)).entryList(QDir::Files), (QStringList{u"a.txt"_s, u"b.txt"_s}));
        QTRY_VERIFY(files.rowOf("a.txt") < 0);

        // The desktop has another folder before the new one is there, so the icon stays.
        m_parts->drops.moveToNewFolder({"c.txt"}, {idOf("c.txt")}, u"DP-1"_s);
        Q_EMIT const_cast<DesktopFolderModel&>(files).folderChanged();
        QTRY_COMPARE(finished.size(), 3);
        QTRY_VERIFY(files.rowOf("New folder 2") >= 0);
        QTest::qWait(50);
        QCOMPARE(finished.size(), 3);
        QVERIFY(QFile::exists(desktop(u"c.txt"_s)));

        // The user types another name now, so no field opens.
        m_parts->drops.moveToNewFolder({"c.txt"}, {idOf("c.txt")}, u"DP-1"_s);
        m_parts->newFiles.dropNameWishes();
        QTRY_COMPARE(finished.size(), 5);
        QVERIFY(QFile::exists(desktop(u"New folder 3/c.txt"_s)));
        QCOMPARE(made.size(), 1);
    }
    void aNewFolderForTwoMonitors()
    {
        write(desktop(u"a.txt"_s), "1");
        write(desktop(u"b.txt"_s), "1");
        makeParts();
        QObject first;
        QObject second;
        m_parts->monitors.setGrid(&first, {}, u"DP-1"_s, 10, 5, true);
        m_parts->monitors.setGrid(&second, {}, u"DP-2"_s, 10, 5, false);
        QTRY_VERIFY(cellOf("a.txt") != QPointF(-1, -1) && cellOf("b.txt") != QPointF(-1, -1));
        m_parts->places.move({QByteArray("b.txt")}, u"DP-2"_s, 4, 2);
        const auto isOn = [this](const QByteArray& name, const QString& monitor) {
            return m_parts->places.iconsOn(monitor)->rowOf(name) >= 0;
        };
        QTRY_VERIFY(isOn("b.txt", u"DP-2"_s));
        // The menu was on DP-2, and the name field opens there.
        m_parts->drops.moveToNewFolder({"a.txt", "b.txt"}, {idOf("a.txt"), idOf("b.txt")}, u"DP-2"_s);
        QTRY_VERIFY(isOn("New folder", u"DP-2"_s));
        QVERIFY(!isOn("New folder", u"DP-1"_s));
    }
    void newLinks()
    {
        QVERIFY(QDir(m_home->path()).mkpath(u"apps"_s));
        const QByteArray app = "[Desktop Entry]\nType=Application\nName=One/Two\nExec=/bin/sh one\n";
        write(m_home->filePath(u"apps/org.one.desktop"_s), app);
        makeParts();
        QObject layer;
        m_parts->monitors.setGrid(&layer, {}, u"DP-1"_s, 10, 5, true);
        QTRY_VERIFY(m_parts->items.isComplete());
        auto& dialogs = m_parts->dialogs;
        auto& links = m_parts->newLinks;
        QSignalSpy refused(&links, &PhosphorShellApp::DesktopNewLinks::refused);
        QSignalSpy made(&m_parts->opener.links(), &PhosphorServiceFiles::AppLinks::finished);

        links.askForApp(u"DP-1"_s, {4, 3});
        QCOMPARE(dialogs.kind(), u"LinkToApp"_s);
        QCOMPARE(dialogs.monitor(), u"DP-1"_s);
        const QVariantList apps = dialogs.values().value(u"apps"_s).toList();
        QCOMPARE(apps.size(), 1);
        QCOMPARE(apps.at(0).toMap().value(u"name"_s).toString(), u"One/Two"_s);
        links.addApp(dialogs.number(), u"gone"_s);
        QCOMPARE(refused.size(), 1);
        links.addLocation(dialogs.number(), u"x"_s, u"/tmp"_s);
        links.addApp(dialogs.number() + 1, u"org.one"_s);
        const quint64 first = dialogs.number();
        links.addApp(first, u"org.one"_s);
        // A second press makes no second link.
        links.addApp(first, u"org.one"_s);
        QCOMPARE(dialogs.number(), first);
        QTRY_COMPARE(dialogs.number(), 0);
        QTRY_COMPARE(cellOf("One-Two.desktop"), QPointF(4, 3));
        QCOMPARE(made.size(), 1);

        links.askForLocation(u"DP-1"_s, {6, 2});
        const quint64 second = dialogs.number();
        links.keepTexts(second, u"Web"_s, u"ftp"_s);
        QCOMPARE(dialogs.values().value(u"name"_s).toString(), u"Web"_s);
        QCOMPARE(dialogs.values().value(u"address"_s).toString(), u"ftp"_s);
        links.addLocation(second, u"Web"_s, u"javascript:alert(1)"_s);
        QTRY_COMPARE(refused.size(), 2);
        QCOMPARE(refused.at(1).at(0).toULongLong(), second);
        QCOMPARE(refused.at(1).at(1).toString(), u"address"_s);
        QCOMPARE(dialogs.number(), second);
        QVERIFY(m_parts->tasks.tasks().isEmpty());
        links.addLocation(second, u"Web"_s, u"https://example.org/"_s);
        QTRY_COMPARE(dialogs.number(), 0);
        QTRY_COMPARE(cellOf("Web.desktop"), QPointF(6, 2));

        // The dialog is gone, so the card tells the failure.
        links.askForLocation(u"DP-1"_s, {6, 2});
        const quint64 third = dialogs.number();
        links.addLocation(third, u"Bad"_s, u"javascript:alert(1)"_s);
        dialogs.close(third);
        QTRY_COMPARE(m_parts->tasks.tasks().size(), 1);
        const QVariantMap card = m_parts->tasks.tasks().constFirst().toMap();
        QCOMPARE(card.value(u"link"_s).toString(), u"location"_s);
        QCOMPARE(card.value(u"label"_s).toString(), u"Bad"_s);
        QCOMPARE(refused.size(), 2);
        QCOMPARE(made.size(), 4);

        // The folder does not show a file whose name starts with a dot.
        links.askForLocation(u"DP-1"_s, {8, 1});
        links.addLocation(dialogs.number(), u".config"_s, u"/tmp"_s);
        QTRY_COMPARE(cellOf("config.desktop"), QPointF(8, 1));

        // The results wait while the desktop gets another folder, so they get no place on it. Only the signal counts.
        QSignalSpy finished(&m_parts->actions, &PhosphorServiceFiles::FileActions::finished);
        QSignalSpy newFile(&m_parts->newFiles, &PhosphorShellApp::DesktopNewFiles::made);
        links.askForLocation(u"DP-1"_s, {7, 4});
        links.addLocation(dialogs.number(), u"Late"_s, u"/tmp"_s);
        m_parts->newFiles.makeFolder(u"DP-1"_s, {5, 4});
        Q_EMIT const_cast<DesktopFolderModel&>(m_parts->items.files()).folderChanged();
        QCOMPARE(dialogs.number(), 0);
        QTRY_VERIFY(cellOf("Late.desktop") != QPointF(-1, -1) && cellOf("New folder") != QPointF(-1, -1));
        QTRY_COMPARE(made.size(), 6);
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(cellOf("Late.desktop") != QPointF(7, 4));
        QVERIFY(cellOf("New folder") != QPointF(5, 4));
        QVERIFY(newFile.isEmpty());
    }
    void theAppsOfTheLauncher()
    {
        // The launcher reads the first folder, and the links count for the apps in the second one.
        const QByteArray one = "[Desktop Entry]\nType=Application\nName=One\nExec=/bin/sh one\n";
        const QByteArray two = "[Desktop Entry]\nType=Application\nName=Two\nExec=/bin/sh two\n";
        for (const QString& folder : {u"apps/"_s, u"data/applications/"_s}) {
            QVERIFY(QDir(m_home->path()).mkpath(folder));
            write(m_home->filePath(folder + u"org.one.desktop"_s), one);
        }
        makeParts();
        auto& apps = m_parts->launcherApps;
        QVERIFY(!apps.hasDesktop());
        QTRY_VERIFY(apps.hasDesktop());
        QCOMPARE(apps.apps(), QStringList());
        m_settings->setIconsShown(false);
        QVERIFY(!apps.hasDesktop());
        m_settings->setIconsShown(true);
        QVERIFY(apps.hasDesktop());

        QSignalSpy made(&m_parts->opener.links(), &PhosphorServiceFiles::AppLinks::finished);
        apps.add(u"gone"_s);
        apps.add(u"org.one"_s);
        // A second press makes no second link.
        apps.add(u"org.one"_s);
        QTRY_COMPARE(apps.apps(), QStringList{u"org.one"_s});
        QTRY_COMPARE(made.size(), 1);
        QCOMPARE(m_parts->dialogs.number(), 0);
        QVERIFY(QFile::exists(desktop(u"One.desktop"_s)));

        // The user can have more than one link to an app, with any name.
        QVERIFY(QFile::copy(desktop(u"One.desktop"_s), desktop(u"Other.desktop"_s)));
        QTRY_COMPARE(m_parts->items.files().fileNamesOfApp(u"org.one.desktop"_s).size(), 2);
        QSignalSpy finished(&m_parts->actions, &FileActions::finished);
        apps.remove(u"gone"_s, u"DP-1"_s);
        apps.remove(u"org.one"_s, u"DP-1"_s);
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(finished.at(0).at(0).value<FileActionResult>().error, FileActionError::NoError);
        QTRY_COMPARE(apps.apps(), QStringList());
        QVERIFY(!QFile::exists(desktop(u"One.desktop"_s)) && !QFile::exists(desktop(u"Other.desktop"_s)));
        m_parts->actions.undo();
        QTRY_COMPARE(finished.size(), 2);
        QTRY_COMPARE(apps.apps(), QStringList{u"org.one"_s});
        QVERIFY(QFile::exists(desktop(u"Other.desktop"_s)));

        // The folder does not change when an app comes, so the list of the apps tells it.
        write(desktop(u"Two.desktop"_s), two);
        QTRY_VERIFY(m_parts->items.files().rowOf("Two.desktop") >= 0);
        QCOMPARE(apps.apps(), QStringList{u"org.one"_s});
        write(m_home->filePath(u"data/applications/org.two.desktop"_s), two);
        write(m_home->filePath(u"apps/org.two.desktop"_s), two);
        m_apps->rescan();
        QTRY_COMPARE(apps.apps(), QStringList({u"org.one"_s, u"org.two"_s}));
        QVERIFY(m_parts->tasks.tasks().isEmpty());
    }
    void theOrderOfTheDialogs()
    {
        using Dialogs = PhosphorShellApp::DesktopDialogs;
        Dialogs dialogs;
        QSignalSpy changed(&dialogs, &Dialogs::numberChanged);
        QSignalSpy closed(&dialogs, &Dialogs::closed);
        const QString name = u"fileName"_s;
        const quint64 a = dialogs.show(Dialogs::Kind::AllowLaunch, u"DP-1"_s, {{name, u"a"_s}});
        const quint64 b = dialogs.show(Dialogs::Kind::AllowLaunch, u"DP-2"_s, {{name, u"b"_s}});
        const quint64 other = dialogs.show(Dialogs::Kind::OpenWith, u"DP-1"_s, {{name, u"b"_s}});
        QCOMPARE(dialogs.number(), a);
        QCOMPARE(dialogs.kind(), u"AllowLaunch"_s);
        QCOMPARE(changed.size(), 1);
        // The question about b comes again at its place, and the one that shows stays.
        const quint64 again = dialogs.show(Dialogs::Kind::AllowLaunch, u"DP-2"_s, {{name, u"b"_s}});
        QCOMPARE(changed.size(), 1);
        QCOMPARE(closed.size(), 1);
        QCOMPARE(closed.at(0).at(0).toULongLong(), b);
        // With no file, each one counts.
        dialogs.show(Dialogs::Kind::NoTrash, {}, {});
        dialogs.show(Dialogs::Kind::NoTrash, {}, {});
        dialogs.close(a);
        QCOMPARE(dialogs.number(), again);
        QCOMPARE(dialogs.monitor(), u"DP-2"_s);
        // Also when it shows.
        const quint64 third = dialogs.show(Dialogs::Kind::AllowLaunch, u"DP-1"_s, {{name, u"b"_s}});
        QCOMPARE(dialogs.number(), third);
        QCOMPARE(dialogs.monitor(), u"DP-1"_s);
        QCOMPARE(closed.size(), 3);
        dialogs.close(third);
        QCOMPARE(dialogs.number(), other);
        QCOMPARE(dialogs.kind(), u"OpenWith"_s);
        dialogs.close(other);
        dialogs.close(a);
        QCOMPARE(closed.size(), 5);
        dialogs.closeAll();
        QCOMPARE(dialogs.number(), 0);
        QCOMPARE(dialogs.kind(), QString());
        QCOMPARE(closed.size(), 7);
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

        // Cut icons into a folder. A second try knows which file it is about.
        QVERIFY(QDir().mkpath(desktop(u"Work"_s)));
        QTRY_VERIFY(shown().contains("Work") && shown().contains("a 2.txt"));
        QVERIFY(files.cut({"a.txt", "a 2.txt"}, {idOf("a.txt"), idOf("a 2.txt")}));
        const QString away = m_home->filePath(u"a 2.txt"_s);
        QVERIFY(QFile::rename(desktop(u"a 2.txt"_s), away));
        m_parts->clipboard.pasteInto("Work", idOf("Work"), u"DP-1"_s);
        QTRY_COMPARE(finished.size(), 3);
        QVERIFY(QFile::exists(desktop(u"Work/a.txt"_s)) && !QFile::exists(desktop(u"a.txt"_s)));
        QVERIFY(QFile::rename(away, desktop(u"a 2.txt"_s)));
        m_parts->tasks.retry(m_parts->tasks.tasks().value(0).toMap().value(u"id"_s).toULongLong(),
                             {QByteArray("a 2.txt")});
        QTRY_COMPARE(finished.size(), 4);
        QCOMPARE(finished.at(3).at(0).value<FileActionResult>().error, FileActionError::NoError);
        QVERIFY(QFile::exists(desktop(u"Work/a 2.txt"_s)));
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

int main(int argc, char** argv)
{
    // No test may reach the session of the user. Qt keeps the first connection, and a platform theme can make it.
    qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent");
    qputenv("QT_QPA_PLATFORMTHEME", "");
    QGuiApplication application(argc, argv);
    QTEST_SET_MAIN_SOURCE_PATH
    TestDesktopParts test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_desktop_parts.moc"
