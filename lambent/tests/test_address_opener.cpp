// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// Each address goes to the default app of its kind, with the token of the click. All apps are in a temporary folder.

#include "AddressOpener.h"
#include "AppStarter.h"

#include <QDir>
#include <QFile>
#include <QFuture>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using PhosphorShellApp::AddressOpener;
using PhosphorShellApp::AppStarter;

class TestAddressOpener : public QObject
{
    Q_OBJECT

    QTemporaryDir m_home;
    int m_tokens = 0;
    AppStarter m_starter{[this](const QString&) {
        return QtFuture::makeReadyValueFuture(u"token%1"_s.arg(++m_tokens));
    }};

    void write(const QString& name, const QByteArray& content) const
    {
        QFile file(m_home.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(content), content.size());
        file.close();
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    }
    void install(const QByteArray& name, const QByteArray& type) const
    {
        write(u"data/applications/"_s + QString::fromLatin1(name) + u".desktop"_s,
              "[Desktop Entry]\nType=Application\nName=" + name + "\nMimeType=" + type + ";\nExec=\""
                  + QFile::encodeName(m_home.filePath(u"app"_s)) + "\" " + name + " %u\n");
    }
    [[nodiscard]] QByteArray starts() const
    {
        QFile file(m_home.filePath(u"out"_s));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_home.isValid());
        const QDir home(m_home.path());
        for (const QString& name : {u"data/applications"_s, u"config"_s, u"cache"_s, u"none"_s, u"my downloads"_s}) {
            QVERIFY(home.mkpath(name));
        }
        qputenv("HOME", QFile::encodeName(m_home.path()));
        qputenv("XDG_DATA_HOME", QFile::encodeName(m_home.filePath(u"data"_s)));
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(m_home.filePath(u"config"_s)));
        qputenv("XDG_CACHE_HOME", QFile::encodeName(m_home.filePath(u"cache"_s)));
        qputenv("XDG_DATA_DIRS", QFile::encodeName(m_home.filePath(u"none"_s)));
        qputenv("XDG_CONFIG_DIRS", QFile::encodeName(m_home.filePath(u"none"_s)));
        write(u"app"_s,
              "#!/bin/sh\nprintf '%s %s %s\\n' \"$1\" \"$2\" \"$XDG_ACTIVATION_TOKEN\" >> '"
                  + QFile::encodeName(m_home.filePath(u"out"_s)) + "'\n");
        install("browser", "x-scheme-handler/https");
        install("files", "inode/directory");
    }

    void eachKind()
    {
        AddressOpener opener(m_starter);
        QByteArray expected = "browser https://example.org/a%20b?c=1 token1\n";
        opener.open(QUrl(u"https://example.org/a%20b?c=1"_s));
        QTRY_COMPARE(starts(), expected);
        expected += "files trash:/// token2\n";
        opener.open(QUrl(u"trash:///"_s));
        QTRY_COMPARE(starts(), expected);
        // A "%u" gets a folder as an address.
        const QUrl folder = QUrl::fromLocalFile(m_home.filePath(u"my downloads"_s));
        expected += "files " + folder.toEncoded() + " token3\n";
        opener.open(folder);
        QTRY_COMPARE(starts(), expected);
    }

    void whatDoesNotOpen()
    {
        using Error = PhosphorServiceFiles::FileOpener::Error;
        AddressOpener opener(m_starter);
        QSignalSpy failed(&opener, &AddressOpener::failed);
        const QByteArray before = starts();
        const QUrl page(u"gopher://example.org/"_s);
        const QUrl folder = QUrl::fromLocalFile(m_home.filePath(u"missing"_s));
        opener.open(page);
        opener.open(folder);
        QTRY_COMPARE(failed.size(), 2);
        QCOMPARE(failed.at(0).at(0).toUrl(), page);
        QCOMPARE(failed.at(0).at(1).value<PhosphorServiceFiles::FileOpenFailure>().error, Error::NoApp);
        QCOMPARE(failed.at(1).at(0).toUrl(), folder);
        QCOMPARE(failed.at(1).at(1).value<PhosphorServiceFiles::FileOpenFailure>().error, Error::FolderUnusable);
        QCOMPARE(starts(), before);
    }
};

QTEST_GUILESS_MAIN(TestAddressOpener)
#include "test_address_opener.moc"
