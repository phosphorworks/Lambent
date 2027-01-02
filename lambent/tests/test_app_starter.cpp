// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// An app starts one time, when its program is found, with the token of the compositor or without one after the time
// limit.

#include "AppStarter.h"

#include <PhosphorShellLauncher/DesktopEntry.h>

#include <QFile>
#include <QPromise>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>
#include <vector>

using namespace Qt::StringLiterals;
using PhosphorShellApp::AppStarter;
using PhosphorShellLauncher::DesktopEntry;

class TestAppStarter : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_folder;
    DesktopEntry m_app;
    /// The open requests, in their order.
    std::vector<std::shared_ptr<QPromise<QString>>> m_requests;
    QStringList m_asked;

    /// Each start writes its token and a point.
    [[nodiscard]] QString starts() const
    {
        QFile file(m_folder->filePath(u"out"_s));
        return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
    }
    AppStarter::TokenSource slowTokens()
    {
        return [this](const QString& appId) {
            m_asked.append(appId);
            auto promise = std::make_shared<QPromise<QString>>();
            promise->start();
            m_requests.push_back(promise);
            return promise->future();
        };
    }
    void answer(std::size_t index, const QString& token) const
    {
        m_requests[index]->addResult(token);
        m_requests[index]->finish();
    }

private Q_SLOTS:
    void init()
    {
        m_folder = std::make_unique<QTemporaryDir>();
        m_requests.clear();
        m_asked.clear();
        QFile program(m_folder->filePath(u"app"_s));
        QVERIFY(program.open(QIODevice::WriteOnly));
        program.write("#!/bin/sh\nprintf '%s.' \"$XDG_ACTIVATION_TOKEN\" >> '" + QFile::encodeName(m_folder->path())
                      + "/out'\n");
        program.close();
        QVERIFY(program.setPermissions(QFile::ReadOwner | QFile::ExeOwner));
        m_app = {};
        m_app.id = u"org.example.App"_s;
        m_app.exec = program.fileName();
    }

    void withNoWait_data()
    {
        QTest::addColumn<bool>("hasSource");
        QTest::addColumn<QString>("token");
        QTest::newRow("no source") << false << QString();
        QTest::newRow("no token") << true << QString();
        QTest::newRow("token") << true << u"abc"_s;
    }
    void withNoWait()
    {
        QFETCH(bool, hasSource);
        QFETCH(QString, token);
        AppStarter starter(hasSource ? AppStarter::TokenSource([token](const QString&) {
            return QtFuture::makeReadyValueFuture(token);
        })
                                     : AppStarter::TokenSource());
        QSignalSpy lookedUp(&starter, &AppStarter::lookedUp);
        const quint64 first = starter.start(m_app);
        QCOMPARE(lookedUp.size(), 0);
        QTRY_COMPARE(starts(), token + u'.');
        QCOMPARE(lookedUp.size(), 1);
        QCOMPARE(lookedUp.at(0), (QVariantList{first, true}));

        m_app.exec = m_folder->filePath(u"gone"_s);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"cannot start \"org.example.App\""_s));
        const quint64 second = starter.start(m_app);
        QVERIFY(second != first);
        QTRY_COMPARE(lookedUp.size(), 2);
        QCOMPARE(lookedUp.at(1), (QVariantList{second, false}));
    }

    /// The program is found, and the system still refuses it.
    void aProgramThatCannotRun()
    {
        QFile program(m_app.exec);
        QVERIFY(program.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(program.open(QIODevice::WriteOnly));
        program.write("#!/nowhere/shell\n");
        program.close();
        AppStarter starter({});
        QSignalSpy lookedUp(&starter, &AppStarter::lookedUp);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"cannot start \"org.example.App\""_s));
        const quint64 number = starter.start(m_app);
        QTRY_COMPARE(lookedUp.size(), 1);
        QCOMPARE(lookedUp.at(0), (QVariantList{number, false}));
    }

    /// The look-up of the first start runs until the event loop has its result.
    void aSecondStartInTheLookUp()
    {
        AppStarter starter({});
        const quint64 number = starter.start(m_app);
        QCOMPARE(starter.start(m_app), number);
        DesktopEntry other = m_app;
        other.id = u"org.example.Other"_s;
        QVERIFY(starter.start(other) != number);
        QTRY_COMPARE(starts(), u".."_s);
        QTest::qWait(100);
        QCOMPARE(starts(), u".."_s);
        QVERIFY(starter.start(m_app) != number);
        QTRY_COMPARE(starts(), u"..."_s);
    }

    /// A start of another class: its answer, and its end with no answer.
    void aTokenForAnotherStart()
    {
        AppStarter starter(slowTokens());
        starter.setTokenTimeout(std::chrono::milliseconds(300));
        const QFuture<QString> first = starter.requestToken({});
        const QFuture<QString> second = starter.requestToken({});
        answer(0, u"abc"_s);
        QTRY_VERIFY(first.isFinished());
        QCOMPARE(first.result(), u"abc"_s);
        QVERIFY(!second.isFinished());
        QTRY_VERIFY(second.isFinished());
        QCOMPARE(second.result(), QString());
        QVERIFY(m_requests[1]->isCanceled());

        AppStarter without({});
        const QFuture<QString> none = without.requestToken({});
        QTRY_VERIFY(none.isFinished());
        QCOMPARE(none.result(), QString());
    }

    void cancelInTheLookUp()
    {
        AppStarter starter(slowTokens());
        starter.setTokenTimeout(std::chrono::minutes(5));
        QSignalSpy lookedUp(&starter, &AppStarter::lookedUp);
        starter.cancel(starter.start(m_app));
        QVERIFY(m_requests[0]->isCanceled());
        QTest::qWait(200);
        QCOMPARE(lookedUp.size(), 0);
        QCOMPARE(starts(), QString());
        // The next start does not wait for the old look-up.
        const quint64 next = starter.start(m_app);
        QTRY_COMPARE(lookedUp.size(), 1);
        QCOMPARE(lookedUp.at(0), (QVariantList{next, true}));
        // It is too late now.
        starter.cancel(next);
        answer(1, u"abc"_s);
        QTRY_COMPARE(starts(), u"abc."_s);
    }

    void aProgramThatIsMissingNeedsNoToken()
    {
        AppStarter starter(slowTokens());
        starter.setTokenTimeout(std::chrono::minutes(5));
        QSignalSpy lookedUp(&starter, &AppStarter::lookedUp);
        m_app.exec = m_folder->filePath(u"gone"_s);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"cannot start \"org.example.App\""_s));
        const quint64 number = starter.start(m_app);
        QTRY_COMPARE(lookedUp.size(), 1);
        QCOMPARE(lookedUp.at(0), (QVariantList{number, false}));
        QVERIFY(m_requests[0]->isCanceled());
    }

    void theAppWaitsForItsToken()
    {
        AppStarter starter(slowTokens());
        starter.setTokenTimeout(std::chrono::minutes(5));
        QSignalSpy lookedUp(&starter, &AppStarter::lookedUp);
        starter.start(m_app);
        QCOMPARE(m_asked, QStringList{u"org.example.App"_s});
        QTRY_COMPARE(lookedUp.size(), 1);
        QTest::qWait(100);
        QCOMPARE(starts(), QString());
        answer(0, u"abc"_s);
        QTRY_COMPARE(starts(), u"abc."_s);
        QTest::qWait(100);
        QCOMPARE(starts(), u"abc."_s);
    }

    void eachStartHasItsOwnToken()
    {
        AppStarter starter(slowTokens());
        starter.setTokenTimeout(std::chrono::minutes(5));
        QSignalSpy lookedUp(&starter, &AppStarter::lookedUp);
        starter.start(m_app);
        QTRY_COMPARE(lookedUp.size(), 1);
        starter.start(m_app);
        answer(1, u"second"_s);
        QTRY_COMPARE(starts(), u"second."_s);
        answer(0, u"first"_s);
        QTRY_COMPARE(starts(), u"second.first."_s);
    }

    void theTimeLimitAfterAnAnswer()
    {
        AppStarter starter(slowTokens());
        starter.setTokenTimeout(std::chrono::milliseconds(200));
        starter.start(m_app);
        answer(0, u"abc"_s);
        QTRY_COMPARE(starts(), u"abc."_s);
        // The limit passes, and the app does not start again.
        QTest::qWait(400);
        QCOMPARE(starts(), u"abc."_s);
    }

    void aCompositorThatDoesNotAnswer()
    {
        AppStarter starter(slowTokens());
        starter.setTokenTimeout(std::chrono::milliseconds(50));
        starter.start(m_app);
        QTRY_COMPARE(starts(), u"."_s);
        QVERIFY(m_requests[0]->isCanceled());
        // A late answer starts nothing.
        answer(0, u"late"_s);
        QTest::qWait(100);
        QCOMPARE(starts(), u"."_s);
    }

    void theEndOfTheStarter()
    {
        {
            AppStarter starter(slowTokens());
            starter.start(m_app);
        }
        QVERIFY(m_requests[0]->isCanceled());
        answer(0, u"late"_s);
        QTest::qWait(100);
        QCOMPARE(starts(), QString());
    }

    void theValuesHaveNoToken()
    {
        const AppStarter starter(
            {}, {.activationToken = u"old"_s, .terminalCommand = {u"term"_s, u"-e"_s}, .removedVariables = {u"OWN"_s}});
        QCOMPARE(starter.options().activationToken, QString());
        QCOMPARE(starter.options().terminalCommand, (QStringList{u"term"_s, u"-e"_s}));
        QCOMPARE(starter.options().removedVariables, QStringList{u"OWN"_s});
    }
};

QTEST_GUILESS_MAIN(TestAppStarter)
#include "test_app_starter.moc"
