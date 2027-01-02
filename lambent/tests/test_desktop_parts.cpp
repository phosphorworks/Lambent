// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// The parts behind the desktop icons, in a home folder of their own.

#include "AppStarter.h"
#include "DesktopParts.h"
#include "DesktopSettings.h"

#include <PhosphorShellDesktop/IconKind.h>
#include <PhosphorShellDesktop/MonitorIconsModel.h>

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QPersistentModelIndex>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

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
    QList<QUrl> m_locations;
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
        m_parts = std::make_unique<DesktopParts>(*m_settings, *m_starter, m_home->filePath(u"state"_s),
                                                 [this](const QUrl& location) {
                                                     m_locations.append(location);
                                                     return true;
                                                 });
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
        m_locations.clear();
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

    void theTrashOpensAsALocation()
    {
        makeParts();
        QTRY_VERIFY(m_parts->items.isComplete());
        QSignalSpy failed(&m_parts->opener, &DesktopOpener::failed);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"cannot open \"gone.txt\""_s));
        m_parts->opener.open({DesktopItems::kTrashName, "gone.txt"});
        QCOMPARE(m_locations, QList{QUrl(u"trash:///"_s)});
        // The trash is no file for the library.
        QTRY_COMPARE(failed.size(), 1);
        const auto failures = failed.at(0).at(0).value<QList<FileOpenFailure>>();
        QCOMPARE(failures.size(), 1);
        QCOMPARE(failures.first().fileName, "gone.txt");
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
    }
};

QTEST_MAIN(TestDesktopParts)

#include "test_desktop_parts.moc"
