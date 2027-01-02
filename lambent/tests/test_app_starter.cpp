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
using PhosphorShellLauncher::StartError;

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

    /// Each start ends one time, and tells what is missing.
    void theEndOfAStart_data()
    {
        QTest::addColumn<QString>("program");
        QTest::addColumn<QString>("path");
        QTest::addColumn<bool>("terminal");
        QTest::addColumn<std::optional<StartError>>("error");
        const std::optional<StartError> none;
        QTest::newRow("starts") << u"app"_s << QString() << false << none;
        QTest::newRow("program") << u"gone"_s << QString() << false << std::optional(StartError::ProgramMissing);
        QTest::newRow("folder") << u"app"_s << u"/nowhere/at/all"_s << false
                                << std::optional(StartError::WorkingFolderMissing);
        QTest::newRow("terminal") << u"app"_s << QString() << true << std::optional(StartError::NoTerminal);
    }
    void theEndOfAStart()
    {
        QFETCH(QString, program);
        QFETCH(QString, path);
        QFETCH(bool, terminal);
        QFETCH(std::optional<StartError>, error);
        m_app.exec = m_folder->filePath(program);
        m_app.path = path;
        m_app.terminal = terminal;
        // The terminal of the host is not there, so the one of this computer does not count.
        AppStarter starter(
            {}, {.activationToken = {}, .terminalCommand = {m_folder->filePath(u"term"_s)}, .removedVariables = {}});
        QSignalSpy lookedUp(&starter, &AppStarter::lookedUp);
        QList<std::pair<quint64, std::optional<StartError>>> ends;
        connect(&starter, &AppStarter::ended, &starter, [&ends](quint64 number, std::optional<StartError> end) {
            ends.append({number, end});
        });
        if (error) {
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"cannot start \"org.example.App\""_s));
        }
        const quint64 number = starter.start(m_app);
        QCOMPARE(ends.size(), 0);
        QTRY_COMPARE(lookedUp.size(), 1);
        QTRY_COMPARE(ends.size(), 1);
        QCOMPARE(ends[0].first, number);
        QVERIFY(ends[0].second == error);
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
        QSignalSpy ended(&starter, &AppStarter::ended);
        const quint64 number = starter.start(m_app);
        QTRY_COMPARE(lookedUp.size(), 1);
        QCOMPARE(lookedUp.at(0), (QVariantList{number, false}));
        QCOMPARE(ended.size(), 1);
        QVERIFY(ended.at(0).at(1).value<std::optional<StartError>>() == StartError::OtherError);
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
        // The same app with an argument, and in another folder.
        other = m_app;
        other.exec += u" --page"_s;
        const quint64 withArgument = starter.start(other);
        QVERIFY(withArgument != number);
        other.path = m_folder->path();
        const quint64 inFolder = starter.start(other);
        QVERIFY(inFolder != number);
        QVERIFY(inFolder != withArgument);
        QTRY_COMPARE(starts(), u"...."_s);
        QTest::qWait(100);
        QCOMPARE(starts(), u"...."_s);
        QVERIFY(starter.start(m_app) != number);
        QTRY_COMPARE(starts(), u"....."_s);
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
        QSignalSpy ended(&starter, &AppStarter::ended);
        QTest::qWait(200);
        QCOMPARE(lookedUp.size(), 0);
        QCOMPARE(ended.size(), 0);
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
        QSignalSpy ended(&starter, &AppStarter::ended);
        QTest::qWait(100);
        QCOMPARE(starts(), QString());
        QCOMPARE(ended.size(), 0);
        answer(0, u"abc"_s);
        QTRY_COMPARE(starts(), u"abc."_s);
        QCOMPARE(ended.size(), 1);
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
