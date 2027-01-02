// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// The desktop starts Facet with the address of a page, each time and with exactly these arguments.

#include "AppStarter.h"
#include "SettingsPages.h"

#include <PhosphorShellLauncher/AppsProvider.h>

#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace Qt::StringLiterals;
using PhosphorShellApp::AppStarter;
using PhosphorShellApp::SettingsPages;
using PhosphorShellLauncher::AppsProvider;

class TestSettingsPages : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_folder;

    void write(const QString& name, const QByteArray& content) const
    {
        QFile file(m_folder->filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(content), content.size());
        file.close();
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    }
    /// A line for each start, with each argument in brackets.
    void installFacet() const
    {
        write(u"facet"_s,
              "#!/bin/sh\nline=\nfor word in \"$@\"; do line=\"$line[$word]\"; done\nprintf '%s\\n' \"$line\" >> '"
                  + QFile::encodeName(m_folder->filePath(u"out"_s)) + "'\n");
        write(u"org.phosphor_works.Facet.desktop"_s,
              "[Desktop Entry]\nType=Application\nName=Facet\nExec=\""
                  + QFile::encodeName(m_folder->filePath(u"facet"_s)) + "\" %u\n");
    }
    [[nodiscard]] QByteArray starts() const
    {
        QFile file(m_folder->filePath(u"out"_s));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

private Q_SLOTS:
    void init()
    {
        m_folder = std::make_unique<QTemporaryDir>();
    }

    void theArgumentsOfEachPage()
    {
        installFacet();
        const AppsProvider apps({m_folder->path()}, QString(), {});
        AppStarter starter({});
        SettingsPages pages(starter, apps);
        QVERIFY(pages.isAvailable());
        pages.openDisplays();
        QTRY_COMPARE(starts(), "[--module][phosphor][--page][outputs]\n");
        pages.openAppearance();
        QTRY_COMPARE(starts(),
                     "[--module][phosphor][--page][outputs]\n"
                     "[--module][phosphor][--page][appearance]\n");
    }

    /// The second page does not get lost in the look-up of the first one.
    void twoPagesAtOnce()
    {
        installFacet();
        const AppsProvider apps({m_folder->path()}, QString(), {});
        AppStarter starter({});
        SettingsPages pages(starter, apps);
        pages.openDisplays();
        pages.openAppearance();
        QTRY_COMPARE(starts().count('\n'), 2);
        QVERIFY(starts().contains("[outputs]\n"));
        QVERIFY(starts().contains("[appearance]\n"));
    }

    /// The name stays, so AppsProvider tells no change.
    void aNewCommand()
    {
        installFacet();
        AppsProvider apps({m_folder->path()}, QString(), {});
        AppStarter starter({});
        SettingsPages pages(starter, apps);
        const QString path = m_folder->filePath(u"org.phosphor_works.Facet.desktop"_s);
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QByteArrayList lines = file.readAll().split('\n');
        file.close();
        for (QByteArray& line : lines) {
            if (line.startsWith("Exec=")) {
                line += " --new";
            }
        }
        write(u"org.phosphor_works.Facet.desktop"_s, lines.join('\n'));
        apps.rescan();
        pages.openDisplays();
        QTRY_COMPARE(starts(), "[--new][--module][phosphor][--page][outputs]\n");
    }

    void facetDoesNotStart()
    {
        installFacet();
        const AppsProvider apps({m_folder->path()}, QString(), {});
        AppStarter starter({});
        SettingsPages pages(starter, apps);
        QSignalSpy failed(&pages, &SettingsPages::startFailed);
        QVERIFY(QFile::remove(m_folder->filePath(u"facet"_s)));
        pages.openDisplays();
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(failed.at(0).at(0).toString(), u"Facet"_s);
        QCOMPARE(failed.at(0).at(1).value<PhosphorShellLauncher::StartError>(),
                 PhosphorShellLauncher::StartError::ProgramMissing);
    }

    void facetComesAndGoes()
    {
        AppsProvider apps({m_folder->path()}, QString(), {});
        AppStarter starter({});
        SettingsPages pages(starter, apps);
        QSignalSpy changed(&pages, &SettingsPages::availableChanged);
        QSignalSpy ended(&starter, &AppStarter::ended);
        QVERIFY(!pages.isAvailable());
        pages.openDisplays();
        installFacet();
        apps.rescan();
        QVERIFY(pages.isAvailable());
        QCOMPARE(changed.size(), 1);
        QVERIFY(QFile::remove(m_folder->filePath(u"org.phosphor_works.Facet.desktop"_s)));
        apps.rescan();
        QVERIFY(!pages.isAvailable());
        QCOMPARE(changed.size(), 2);
        pages.openAppearance();
        QTest::qWait(100);
        QCOMPARE(ended.size(), 0);
        QCOMPARE(starts(), QByteArray());
    }
};

QTEST_GUILESS_MAIN(TestSettingsPages)
#include "test_settings_pages.moc"
