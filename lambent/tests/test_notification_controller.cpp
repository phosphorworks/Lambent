// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Unit tests for the shell's notification center. The class ships in the
// GPL shell binary (lambent/src), so its tests live in the GPL shell
// tree rather than in the LGPL service library's own suite, which covers
// the server and its LIVE model.
//
// What matters here is the one thing the center adds and the live model
// deliberately does not: RETENTION. A notification that expires must stay
// in this list, because the whole reason to open a notification center is
// to read what went away while you were looking elsewhere. Every case
// below is a variation on that, plus the guards around acting on an entry
// the server no longer holds.
//
// The server runs on a private peer-to-peer bus, injected through the
// controller's DI constructor: no session daemon, and no fight over the
// well-known name a real one would own.

#include "NotificationController.h"

#include <PhosphorServiceNotifications/Notification.h>
#include <PhosphorServiceNotifications/NotificationServer.h>

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QTimeZone>
#include <PhosphorServiceIconTheme/IconImageProvider.h>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusServer>
#include <QDeadlineTimer>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTest>
#include <QVariantMap>
#include <QWindow>

#include <QPromise>

#include <memory>
#include <optional>
#include <vector>

using namespace PhosphorShellApp;
using namespace PhosphorServiceNotifications;

/// The token source of the tests: each request is a promise that the test
/// answers, or leaves open. The controller shares it, so it lives as long as
/// the controller does.
class FakeTokens
{
public:
    int requests = 0;
    /// The future of each request, in order.
    std::vector<QFuture<QString>> futures;
    QString lastAppId;
    /// Answer every request at once with this token, when set.
    std::optional<QString> answerAtOnce;

    static NotificationController::TokenSource sourceOf(const std::shared_ptr<FakeTokens>& tokens)
    {
        return [tokens](QWindow*, const QString& appId) {
            return tokens->request(appId);
        };
    }

    QFuture<QString> request(const QString& appId)
    {
        ++requests;
        lastAppId = appId;
        auto promise = std::make_unique<QPromise<QString>>();
        promise->start();
        QFuture<QString> future = promise->future();
        if (answerAtOnce) {
            promise->addResult(*answerAtOnce);
            promise->finish();
        }
        m_open.push_back(std::move(promise));
        futures.push_back(future);
        return future;
    }

    /// Answer the oldest open request: false when no request is open.
    [[nodiscard]] bool answer(const QString& token)
    {
        if (m_open.empty())
            return false;
        m_open.front()->addResult(token);
        m_open.front()->finish();
        m_open.erase(m_open.begin());
        return true;
    }

private:
    std::vector<std::unique_ptr<QPromise<QString>>> m_open;
};

class TestNotificationController : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();

    void anArrivalIsRetainedAndCountsAsUnread();
    void aClosedNotificationStaysInTheListAsNotLive();
    void aReplacementUpdatesInPlaceRatherThanStacking();
    void aRefusalTakesThePlaceOfTheLastOne();
    void aRefusalShowsInDoNotDisturb();
    void aMessageOfTheCompositorIsFromTheSystem();
    void onlyAMessageOfTheShellIsFromTheShell();
    void dismissRemovesTheEntry();
    void clearEmptiesTheListAndTheBadge();
    void markAllReadClearsOnlyTheBadge();
    void actingOnAClosedEntryIsRefused();
    void anEmptyTokenRunsTheActionWithoutOne();
    void theActionWaitsForItsTokenWithTheExpiryPaused();
    void aCloseWhileTheTokenIsPendingRunsNoAction();
    void aSecondClickWhileTheTokenIsPendingAsksOnce();
    void destroyingTheControllerRunsNoActionAndReleasesThePause();
    void aTokenThatNeverComesTimesOut();
    void theActivationPauseLeavesTheToastPause();
    void aLateAnswerOfAnEarlierRequestIsDropped();
    void withoutWaylandTheActionRunsAtOnce();
    void theAppIdIsTheDesktopFileId_data();
    void theAppIdIsTheDesktopFileId();
    void newestIsFirst();
    void focusRetainsNotificationsWithoutToasting();
    void onlyACriticalArrivalShowsInDoNotDisturb();
    void unreadCountFollowsRetentionAndUndo();
    void undoTellsTheServerWhatTheListDrops();
    void richContentSurvivesExpiry();
    void groupedPresentationAndSuppression();
    void aCriticalNotificationKeepsItsPlaceInTime();
    void aSeenNotificationThatBecomesCriticalIsNew();
    void aStackLeavesOutTheCriticalNotificationsOfItsApp();
    void unreadCountsByAppUsesAppKeyAndAppName();
    void payloadIncludesDesktopEntry();
    void quietWithNoEndStaysOnAfterARestart();
    void quietKeepsItsEndOverARestart();
    void anEndThatPassedWhileTheShellWasOffTurnsQuietOff();
    void quietThatWasTurnedOffStaysOffAfterARestart();
    void aStateFileThatIsNotValidMeansOff_data();
    void aStateFileThatIsNotValidMeansOff();
    void aStateThatCannotBeSavedStillWorks();
    void noArrivalShowsWhenTheRestoredStateIsOn();
    void quietEndsAfterAResume();
    void aNewSelectionReplacesTheEnd();
    void onlyMinutesInTheRangeAreAccepted();

private:
    /// Send a Notify over the wire and return the id the server assigned.
    uint notify(const QString& summary, const QString& body = {}, uint replacesId = 0, int expireTimeout = -1,
                const QStringList& actions = {}, const QVariantMap& hints = {});
    /// Send a resident notification with a "default" action, so that the
    /// action leaves it open and its pause holders can be read after it.
    uint notifyResident(const QString& summary);
    /// Replace the controller with one that takes its tokens from a new
    /// fake, and return the fake.
    std::shared_ptr<FakeTokens> useTokens();

    /// A shell that starts now: a new controller that reads the state of the last one.
    void restart(const QString& statePath);

    QDateTime m_now{QDate(2026, 12, 23), QTime(10, 24), QTimeZone::UTC};
    std::unique_ptr<QDBusServer> m_dbusServer;
    QDBusConnection m_serverSide{QStringLiteral("invalid")};
    QDBusConnection m_clientSide{QStringLiteral("invalid")};
    std::unique_ptr<NotificationServer> m_server;
    std::unique_ptr<NotificationController> m_controller;
};

void TestNotificationController::initTestCase()
{
    m_dbusServer = std::make_unique<QDBusServer>(QStringLiteral("unix:tmpdir=/tmp"));
    m_dbusServer->setAnonymousAuthenticationAllowed(true);
    connect(m_dbusServer.get(), &QDBusServer::newConnection, this, [this](const QDBusConnection& connection) {
        m_serverSide = connection;
    });

    m_clientSide = QDBusConnection::connectToPeer(m_dbusServer->address(), QStringLiteral("pz-notif-centre"));
    QDeadlineTimer deadline(3000);
    while ((!m_clientSide.isConnected() || !m_serverSide.isConnected()) && !deadline.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
    }
    QVERIFY2(m_clientSide.isConnected() && m_serverSide.isConnected(), "peer-to-peer connection did not establish");

    m_server = std::make_unique<NotificationServer>(m_serverSide, NotificationServer::serviceName());
}

void TestNotificationController::init()
{
    // A FRESH controller per case, over the one shared server. The server's
    // ids keep climbing across cases, which is why nothing below asserts on
    // a literal id; the list, however, has to start empty or every case
    // would have to be written count-agnostically for no benefit.
    m_now = QDateTime(QDate(2026, 12, 23), QTime(10, 24), QTimeZone::UTC);
    m_controller.reset();
    for (auto* n : m_server->notifications())
        m_server->CloseNotification(n->id());
    m_controller = std::make_unique<NotificationController>(m_server.get());
}

uint TestNotificationController::notify(const QString& summary, const QString& body, uint replacesId, int expireTimeout,
                                        const QStringList& actions, const QVariantMap& hints)
{
    // Empty service name: on a peer connection there are no bus names, so
    // the call routes to the peer and dispatches by object path.
    QDBusMessage message = QDBusMessage::createMethodCall(QString(), NotificationServer::objectPath(),
                                                          NotificationServer::serviceName(), QStringLiteral("Notify"));
    message << QStringLiteral("test-app") << replacesId << QStringLiteral("dialog-information") << summary << body
            << actions << hints << expireTimeout;

    // Async plus a pump: a blocking call would deadlock, since the server
    // dispatches on this same thread.
    QDBusPendingCall pending = m_clientSide.asyncCall(message);
    QDeadlineTimer deadline(5000);
    while (!pending.isFinished() && !deadline.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    const QDBusMessage reply = pending.reply();
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) {
        return 0;
    }
    return reply.arguments().constFirst().toUInt();
}

void TestNotificationController::anArrivalIsRetainedAndCountsAsUnread()
{
    QSignalSpy unreadSpy(m_controller.get(), &NotificationController::unreadCountChanged);

    const uint id = notify(QStringLiteral("Build finished"), QStringLiteral("42 targets"));
    QVERIFY(id != 0);

    QCOMPARE(m_controller->rowCount(), 1);
    QCOMPARE(m_controller->unreadCount(), 1);
    QCOMPARE(unreadSpy.count(), 1);

    const QModelIndex row = m_controller->index(0, 0);
    QCOMPARE(row.data(NotificationController::SummaryRole).toString(), QStringLiteral("Build finished"));
    QCOMPARE(row.data(NotificationController::BodyRole).toString(), QStringLiteral("42 targets"));
    QCOMPARE(row.data(NotificationController::AppNameRole).toString(), QStringLiteral("test-app"));
    QVERIFY(row.data(NotificationController::LiveRole).toBool());
}

void TestNotificationController::aClosedNotificationStaysInTheListAsNotLive()
{
    // THE case this class exists for. The live model drops a closed row;
    // this one keeps it and only marks it no longer live, because a
    // notification that expired is exactly what someone opens the center
    // to read.
    const uint id = notify(QStringLiteral("Transient"));
    QCOMPARE(m_controller->rowCount(), 1);

    m_server->dismissNotification(id);

    QCOMPARE(m_controller->rowCount(), 1);
    QVERIFY(!m_controller->index(0, 0).data(NotificationController::LiveRole).toBool());
    // The text survives the Notification object's destruction, which is why
    // the entry is a snapshot rather than a pointer.
    QCOMPARE(m_controller->index(0, 0).data(NotificationController::SummaryRole).toString(),
             QStringLiteral("Transient"));
}

void TestNotificationController::aReplacementUpdatesInPlaceRatherThanStacking()
{
    // A progress notification is one id updated many times. Appending each
    // update would bury everything else in the center under one download.
    const uint id = notify(QStringLiteral("Copying 10%"));
    QCOMPARE(m_controller->rowCount(), 1);

    const uint again = notify(QStringLiteral("Copying 90%"), {}, id);
    QCOMPARE(again, id);

    QCOMPARE(m_controller->rowCount(), 1);
    QCOMPARE(m_controller->index(0, 0).data(NotificationController::SummaryRole).toString(),
             QStringLiteral("Copying 90%"));
}

void TestNotificationController::aRefusalTakesThePlaceOfTheLastOne()
{
    QSignalSpy arrived(m_controller.get(), &NotificationController::notificationArrived);
    QSignalSpy removed(m_controller.get(), &NotificationController::notificationRemoved);
    const auto summaries = [this] {
        QStringList all;
        for (int row = 0; row < m_controller->rowCount(); ++row)
            all.append(m_controller->index(row, 0).data(NotificationController::SummaryRole).toString());
        return all;
    };
    const QString first = QStringLiteral("Could not sleep");
    const QString second = QStringLiteral("Could not turn on the night light");
    m_controller->tellRefusal(first, QStringLiteral("Package Updater is blocking it."));
    QCOMPARE(arrived.count(), 1);
    QCOMPARE(arrived.last().first().toMap().value(QStringLiteral("fromShell")), QVariant(true));

    // Its popup still shows. It goes, and the next one has a popup of its own.
    m_controller->tellRefusal(second, QStringLiteral("nightlight.json has a mistake."));
    QCOMPARE(summaries(), QStringList{second});
    QCOMPARE(removed.count(), 1);
    QCOMPARE(arrived.count(), 2);

    // The popup is gone. The list still has one message.
    m_controller->dismissPopup(m_controller->index(0, 0).data(NotificationController::IdRole).toUInt());
    QCOMPARE(summaries(), QStringList{second});
    m_controller->tellRefusal(second, QStringLiteral("nightlight.json has a mistake."));
    QCOMPARE(summaries(), QStringList{second});
    QCOMPARE(arrived.count(), 3);

    // The user removed it, and "Undo" does not bring it back next to the new one.
    m_controller->clear();
    m_controller->tellRefusal(first, {});
    m_controller->undoClear();
    QCOMPARE(summaries(), QStringList{first});
    QCOMPARE(arrived.count(), 4);
}

void TestNotificationController::aRefusalShowsInDoNotDisturb()
{
    QSignalSpy arrived(m_controller.get(), &NotificationController::notificationArrived);
    m_controller->setDoNotDisturb(true);
    m_controller->send(QStringLiteral("News"), {});
    QCOMPARE(arrived.count(), 0);
    m_controller->tellRefusal(QStringLiteral("Could not sleep"), {});
    QCOMPARE(arrived.count(), 1);
    QCOMPARE(arrived.last().first().toMap().value(QStringLiteral("answersUser")), QVariant(true));
    // The lock screen and an open notification center still stop it.
    m_controller->setPopupsSuppressed(true);
    m_controller->tellRefusal(QStringLiteral("Could not sleep"), {});
    QCOMPARE(arrived.count(), 1);
    // No program can claim it.
    m_controller->setPopupsSuppressed(false);
    QVERIFY(notify(QStringLiteral("Look"), {}, 0, -1, {}, {{QStringLiteral("answersUser"), true}}) != 0);
    QCOMPARE(arrived.count(), 1);
    // Also not with the ID of the message, over the socket of the shell or over the bus.
    m_controller->clear();
    m_controller->tellRefusal(QStringLiteral("Could not sleep"), {});
    QCOMPARE(arrived.count(), 2);
    const uint answer = m_controller->index(0, 0).data(NotificationController::IdRole).toUInt();
    const uint replaced = m_controller->sendWithOptions(QStringLiteral("Look"), {}, {}, 1, answer, -1,
                                                        NotificationController::Author::Client);
    notify(QStringLiteral("Look here"), {}, replaced, -1, {});
    QCOMPARE(arrived.count(), 2);
    for (int row = 0; row < m_controller->rowCount(); ++row)
        QVERIFY(m_controller->index(row, 0).data(NotificationController::SummaryRole)
                != QStringLiteral("Could not sleep"));
    // The next answer does not remove the message of the program.
    const int rows = m_controller->rowCount();
    m_controller->tellRefusal(QStringLiteral("Could not sleep"), {});
    QCOMPARE(arrived.count(), 3);
    QCOMPARE(m_controller->rowCount(), rows + 1);
}

// The compositor is another process. Its messages come over the bus, and only the check of the sender tells them.
void TestNotificationController::aMessageOfTheCompositorIsFromTheSystem()
{
    struct Question
    {
        QString sender;
        std::function<void()> isSystem;
    };
    std::vector<Question> questions;
    m_controller->setSystemCheck([&questions](const QString& sender, std::function<void()> isSystem) {
        questions.push_back({sender, std::move(isSystem)});
    });
    QSignalSpy arrived(m_controller.get(), &NotificationController::notificationArrived);
    QSignalSpy updated(m_controller.get(), &NotificationController::notificationUpdated);
    const auto last = [](const QSignalSpy& spy) {
        return spy.isEmpty() ? QVariant() : spy.last().first().toMap().value(QStringLiteral("fromShell"));
    };
    const auto call = [this](const QString& sender) {
        // The bus writes the sender into a message. The connection of this test has no bus, so the test gives it.
        return m_server->Notify(QStringLiteral("Phosphor"), 0, {}, QStringLiteral("Mistake in a settings file"),
                                QStringLiteral("config.json: a comma is missing."), {}, {}, -1, sender);
    };
    const uint id = call(QStringLiteral(":1.7"));
    QVERIFY(id > 0);
    QCOMPARE(last(arrived), QVariant(false));
    QCOMPARE(questions.size(), std::size_t(1));
    QCOMPARE(questions.front().sender, QStringLiteral(":1.7"));
    QVERIFY(call(QStringLiteral(":1.8")) > 0);
    QCOMPARE(questions.size(), std::size_t(2));

    // The answer comes later. Only the messages of that sender change.
    questions.front().isSystem();
    QCOMPARE(updated.count(), 1);
    QCOMPARE(updated.last().first().toMap().value(QStringLiteral("id")).toUInt(), id);
    QCOMPARE(last(updated), QVariant(true));

    // The next message counts at once, with no new question. That of the app never does.
    QVERIFY(call(QStringLiteral(":1.7")) > 0);
    QCOMPARE(last(arrived), QVariant(true));
    QCOMPARE(questions.size(), std::size_t(2));
    QVERIFY(call(QStringLiteral(":1.8")) > 0);
    QCOMPARE(last(arrived), QVariant(false));

    // A replacement by the compositor stays one of the system, and needs no question.
    questions.clear();
    const auto replace = [this](uint replaced, const QString& sender) {
        return m_server->Notify(QStringLiteral("Phosphor"), replaced, {}, QStringLiteral("Mistake in a settings file"),
                                QStringLiteral("config.json: a quote is missing."), {}, {}, -1, sender);
    };
    QCOMPARE(replace(id, QStringLiteral(":1.7")), id);
    QCOMPARE(last(updated), QVariant(true));
    // The same program replaces its message, so its question is not asked again.
    const uint other = call(QStringLiteral(":1.9"));
    QCOMPARE(questions.size(), std::size_t(1));
    QCOMPARE(replace(other, QStringLiteral(":1.9")), other);
    QCOMPARE(questions.size(), std::size_t(1));
    // Another program takes the message over before the answer comes.
    QCOMPARE(m_controller->sendWithOptions(QStringLiteral("Mistake in a settings file"), QStringLiteral("text"), {}, 1,
                                           other, -1, NotificationController::Author::Client),
             other);
    updated.clear();
    questions.front().isSystem();
    QCOMPARE(updated.count(), 0);

    // Several messages before the answer: the oldest one is the first to change.
    questions.clear();
    const uint first = call(QStringLiteral(":1.11"));
    const uint second = call(QStringLiteral(":1.11"));
    questions.front().isSystem();
    QCOMPARE(updated.count(), 2);
    QCOMPARE(updated.at(0).first().toMap().value(QStringLiteral("id")).toUInt(), first);
    QCOMPARE(updated.at(1).first().toMap().value(QStringLiteral("id")).toUInt(), second);
}

// The popup of a message of the shell shows more text, so no app can claim to be the shell.
void TestNotificationController::onlyAMessageOfTheShellIsFromTheShell()
{
    QSignalSpy arrived(m_controller.get(), &NotificationController::notificationArrived);
    QSignalSpy updated(m_controller.get(), &NotificationController::notificationUpdated);
    const auto last = [](QSignalSpy& spy) {
        return spy.isEmpty() ? QVariant() : spy.last().first().toMap().value(QStringLiteral("fromShell"));
    };
    const QString summary = QStringLiteral("Mistake in a settings file");
    const QString body = QStringLiteral("appearance.json, line 4: a comma is missing.");

    const uint id = m_controller->sendWithOptions(summary, body, {});
    QCOMPARE(last(arrived), QVariant(true));
    m_controller->send(summary, body);
    QCOMPARE(last(arrived), QVariant(true));
    m_controller->sendWithOptions(summary, body, {}, 1, 0, -1, NotificationController::Author::Client);
    QCOMPARE(last(arrived), QVariant(false));

    // An app with the name of the shell and with the hint.
    auto message =
        QDBusMessage::createMethodCall({}, QStringLiteral("/org/freedesktop/Notifications"),
                                       QStringLiteral("org.freedesktop.Notifications"), QStringLiteral("Notify"));
    const auto call = [&](uint replaces, const QString& text) {
        message.setArguments({QStringLiteral("Phosphor"), replaces, QStringLiteral("notifications"), summary, text,
                              QStringList{},
                              QVariantMap{{QStringLiteral("fromShell"), true}, {QStringLiteral("urgency"), 1}}, -1});
        auto pending = m_clientSide.asyncCall(message);
        // The server is on this thread, so a blocking call would wait for itself.
        const bool isAnswered = QTest::qWaitFor([&pending] {
            return pending.isFinished();
        });
        return isAnswered ? pending.reply().arguments().value(0).toUInt() : 0u;
    };
    QVERIFY(call(0, body) > 0);
    QCOMPARE(arrived.size(), 4);
    QCOMPARE(last(arrived), QVariant(false));

    // A program that replaces the message of the shell, also with the same text.
    updated.clear();
    QCOMPARE(m_controller->sendWithOptions(summary, body, {}, 2, id, -1, NotificationController::Author::Client), id);
    QCOMPARE(last(updated), QVariant(false));
    updated.clear();
    QCOMPARE(m_controller->sendWithOptions(summary, body, {}, 1, id), id);
    QCOMPARE(last(updated), QVariant(true));
    // The bus of this test names no sender, so the server also lets this app replace it.
    updated.clear();
    QCOMPARE(call(id, QStringLiteral("Open this address")), id);
    QTRY_VERIFY(!updated.isEmpty());
    QCOMPARE(last(updated), QVariant(false));
    // The next text of the shell is its own again.
    updated.clear();
    QCOMPARE(m_controller->sendWithOptions(summary, body, {}, 1, id), id);
    QTRY_VERIFY(!updated.isEmpty());
    QCOMPARE(last(updated), QVariant(true));
}

void TestNotificationController::dismissRemovesTheEntry()
{
    const uint id = notify(QStringLiteral("Gone soon"));
    QCOMPARE(m_controller->rowCount(), 1);

    m_controller->dismiss(id);
    QCOMPARE(m_controller->rowCount(), 0);

    // Dismissing an id the list never held is a no-op, not a crash: the
    // panel can race a clear against a click on a row.
    m_controller->dismiss(id);
    QCOMPARE(m_controller->rowCount(), 0);
}

void TestNotificationController::clearEmptiesTheListAndTheBadge()
{
    notify(QStringLiteral("One"));
    notify(QStringLiteral("Two"));
    QCOMPARE(m_controller->rowCount(), 2);
    QCOMPARE(m_controller->unreadCount(), 2);

    m_controller->clear();

    QCOMPARE(m_controller->rowCount(), 0);
    QCOMPARE(m_controller->unreadCount(), 0);
}

void TestNotificationController::markAllReadClearsOnlyTheBadge()
{
    // The badge answers "is there anything new" and the list answers "what
    // arrived". Opening the panel answers the first question, never the
    // second, so the rows must survive.
    notify(QStringLiteral("Still here"));
    QCOMPARE(m_controller->unreadCount(), 1);

    m_controller->markAllRead();

    QCOMPARE(m_controller->unreadCount(), 0);
    QCOMPARE(m_controller->rowCount(), 1);
}

void TestNotificationController::actingOnAClosedEntryIsRefused()
{
    const uint id = notify(QStringLiteral("Expired"));
    m_server->dismissNotification(id);
    QVERIFY(!m_controller->index(0, 0).data(NotificationController::LiveRole).toBool());

    // The sending application has already been told this closed, so the
    // action goes nowhere. The guard is what keeps that a logged no-op
    // rather than a call into a notification the server has freed.
    m_controller->invokeAction(id, QStringLiteral("default"));
    QCOMPARE(m_controller->rowCount(), 1);
}

uint TestNotificationController::notifyResident(const QString& summary)
{
    return notify(
        summary, {}, 0, -1, {QStringLiteral("default"), QStringLiteral("Open")},
        {{QStringLiteral("resident"), true}, {QStringLiteral("desktop-entry"), QStringLiteral("org.example.App")}});
}

std::shared_ptr<FakeTokens> TestNotificationController::useTokens()
{
    auto tokens = std::make_shared<FakeTokens>();
    m_controller = std::make_unique<NotificationController>(m_server.get(), FakeTokens::sourceOf(tokens));
    return tokens;
}

void TestNotificationController::anEmptyTokenRunsTheActionWithoutOne()
{
    // A compositor without xdg-activation gives no token. The action still
    // runs, with no token.
    const auto tokens = useTokens();
    tokens->answerAtOnce = QString();
    const uint id = notify(QStringLiteral("Open me"), {}, 0, -1, {QStringLiteral("default"), QStringLiteral("Open")});
    QVERIFY(id != 0);
    QSignalSpy invoked(m_server.get(), &NotificationServer::ActionInvoked);
    QSignalSpy sent(m_server.get(), &NotificationServer::ActivationToken);
    QWindow window;

    m_controller->activate(id, QStringLiteral("default"), &window);
    // The answer came at once, and the action still waits for the event loop.
    QCOMPARE(invoked.count(), 0);

    QTRY_COMPARE(invoked.count(), 1);
    QCOMPARE(invoked.at(0).at(0).toUInt(), id);
    QCOMPARE(invoked.at(0).at(1).toString(), QStringLiteral("default"));
    QCOMPARE(sent.count(), 0);
    QCOMPARE(m_controller->unreadCount(), 0);

    // The action closed the notification, so its entry is no longer live and
    // a second click does nothing.
    QVERIFY(!m_controller->index(0, 0).data(NotificationController::LiveRole).toBool());
    m_controller->activate(id, QStringLiteral("default"), &window);
    QTest::qWait(50);
    QCOMPARE(invoked.count(), 1);
    QCOMPARE(tokens->requests, 1);
}

void TestNotificationController::theActionWaitsForItsTokenWithTheExpiryPaused()
{
    const auto tokens = useTokens();
    const uint id = notifyResident(QStringLiteral("Open me"));
    QStringList order;
    // The server outlives the case: the connections end with the case.
    QObject scope;
    connect(m_server.get(), &NotificationServer::ActivationToken, &scope, [&](uint, const QString& token) {
        order << QStringLiteral("token ") + token;
    });
    connect(m_server.get(), &NotificationServer::ActionInvoked, &scope, [&](uint, const QString& key) {
        order << QStringLiteral("action ") + key;
    });
    QWindow window;

    m_controller->activate(id, QStringLiteral("default"), &window);
    QCOMPARE(tokens->requests, 1);
    QCOMPARE(tokens->lastAppId, QStringLiteral("org.example.App"));
    QCOMPARE(m_server->pauseHolderCount(id), 1);
    QTest::qWait(50);
    QVERIFY(order.isEmpty());

    QVERIFY(tokens->answer(QStringLiteral("abc")));
    QTRY_COMPARE(order.size(), 2);
    QCOMPARE(order, (QStringList{QStringLiteral("token abc"), QStringLiteral("action default")}));
    QCOMPARE(m_server->pauseHolderCount(id), 0);
}

void TestNotificationController::aCloseWhileTheTokenIsPendingRunsNoAction()
{
    const auto tokens = useTokens();
    const uint id = notifyResident(QStringLiteral("Going away"));
    QSignalSpy invoked(m_server.get(), &NotificationServer::ActionInvoked);
    QWindow window;
    m_controller->activate(id, QStringLiteral("default"), &window);

    m_server->CloseNotification(id);
    QVERIFY(tokens->answer(QStringLiteral("abc")));
    QTest::qWait(50);
    QCOMPARE(invoked.count(), 0);
    // The action never ran, so the entry stays unread.
    QVERIFY(m_controller->index(0, 0).data(NotificationController::UnreadRole).toBool());
}

void TestNotificationController::aSecondClickWhileTheTokenIsPendingAsksOnce()
{
    const auto tokens = useTokens();
    const uint id = notifyResident(QStringLiteral("Twice"));
    QSignalSpy invoked(m_server.get(), &NotificationServer::ActionInvoked);
    QWindow window;
    QVERIFY(m_controller->activate(id, QStringLiteral("default"), &window));
    QVERIFY(!m_controller->activate(id, QStringLiteral("default"), &window));
    QCOMPARE(tokens->requests, 1);

    QVERIFY(tokens->answer(QStringLiteral("abc")));
    QTRY_COMPARE(invoked.count(), 1);
    QTest::qWait(50);
    QCOMPARE(invoked.count(), 1);
    QCOMPARE(m_server->pauseHolderCount(id), 0);
}

void TestNotificationController::destroyingTheControllerRunsNoActionAndReleasesThePause()
{
    const auto tokens = useTokens();
    const uint id = notifyResident(QStringLiteral("Shutting down"));
    QSignalSpy invoked(m_server.get(), &NotificationServer::ActionInvoked);
    QWindow window;
    m_controller->activate(id, QStringLiteral("default"), &window);
    QCOMPARE(m_server->pauseHolderCount(id), 1);

    m_controller.reset();
    QCOMPARE(m_server->pauseHolderCount(id), 0);
    // The request ends with the controller.
    QVERIFY(tokens->futures.front().isCanceled());
    QVERIFY(tokens->answer(QStringLiteral("abc")));
    QTest::qWait(50);
    QCOMPARE(invoked.count(), 0);
}

void TestNotificationController::aTokenThatNeverComesTimesOut()
{
    const auto tokens = useTokens();
    m_controller->setActivationTimeout(std::chrono::milliseconds(100));
    const uint id = notifyResident(QStringLiteral("Slow compositor"));
    QSignalSpy invoked(m_server.get(), &NotificationServer::ActionInvoked);
    QSignalSpy sent(m_server.get(), &NotificationServer::ActivationToken);
    QWindow window;
    m_controller->activate(id, QStringLiteral("default"), &window);

    QTRY_COMPARE_WITH_TIMEOUT(invoked.count(), 1, 5000);
    QCOMPARE(sent.count(), 0);
    QCOMPARE(m_server->pauseHolderCount(id), 0);
    // The request ends at the timeout.
    QVERIFY(tokens->futures.front().isCanceled());

    // An answer after the timeout is dropped.
    QVERIFY(tokens->answer(QStringLiteral("late")));
    QTest::qWait(50);
    QCOMPARE(invoked.count(), 1);
    QCOMPARE(sent.count(), 0);
}

void TestNotificationController::theActivationPauseLeavesTheToastPause()
{
    const auto tokens = useTokens();
    const uint id = notifyResident(QStringLiteral("Read and click"));
    QSignalSpy invoked(m_server.get(), &NotificationServer::ActionInvoked);
    QWindow window;
    m_controller->setExpiryPaused(id, true, QStringLiteral("toast"));
    m_controller->activate(id, QStringLiteral("default"), &window);
    QCOMPARE(m_server->pauseHolderCount(id), 2);

    QVERIFY(tokens->answer(QStringLiteral("abc")));
    QTRY_COMPARE(invoked.count(), 1);
    // The toast still holds its pause.
    QCOMPARE(m_server->pauseHolderCount(id), 1);
    QVERIFY(m_server->store().isPaused(m_server->store().findById(id)));
}

void TestNotificationController::aLateAnswerOfAnEarlierRequestIsDropped()
{
    const auto tokens = useTokens();
    m_controller->setActivationTimeout(std::chrono::milliseconds(50));
    const uint id = notifyResident(QStringLiteral("Clicked twice"));
    QStringList tokensSent;
    QObject scope;
    connect(m_server.get(), &NotificationServer::ActivationToken, &scope, [&](uint, const QString& token) {
        tokensSent << token;
    });
    QSignalSpy invoked(m_server.get(), &NotificationServer::ActionInvoked);
    QWindow window;
    m_controller->activate(id, QStringLiteral("default"), &window);
    QVERIFY(tokens->answer(QStringLiteral("first")));
    QTRY_COMPARE(invoked.count(), 1);
    QCOMPARE(tokensSent, QStringList{QStringLiteral("first")});

    // The resident notification stays, so a second click asks again, and
    // its request waits long.
    m_controller->setActivationTimeout(std::chrono::hours(1));
    m_controller->activate(id, QStringLiteral("default"), &window);
    QCOMPARE(tokens->requests, 2);
    QCOMPARE(m_server->pauseHolderCount(id), 1);

    // The timeout of the first request comes while the second one waits.
    // It is not the timeout of the second one.
    QTest::qWait(200);
    QCOMPARE(invoked.count(), 1);
    QCOMPARE(m_server->pauseHolderCount(id), 1);

    QVERIFY(tokens->answer(QStringLiteral("second")));
    QTRY_COMPARE(invoked.count(), 2);
    QCOMPARE(tokensSent, (QStringList{QStringLiteral("first"), QStringLiteral("second")}));
    QCOMPARE(m_server->pauseHolderCount(id), 0);
}

void TestNotificationController::withoutWaylandTheActionRunsAtOnce()
{
    // The controller of init() has a real XdgActivation, which the offscreen
    // platform leaves inert: no token, and no pause while nothing waits.
    const uint id = notifyResident(QStringLiteral("Offscreen"));
    QSignalSpy invoked(m_server.get(), &NotificationServer::ActionInvoked);
    QSignalSpy sent(m_server.get(), &NotificationServer::ActivationToken);
    QWindow window;
    m_controller->activate(id, QStringLiteral("default"), &window);
    QCOMPARE(invoked.count(), 1);
    QCOMPARE(sent.count(), 0);
    QCOMPARE(m_server->pauseHolderCount(id), 0);
}

void TestNotificationController::theAppIdIsTheDesktopFileId_data()
{
    QTest::addColumn<QString>("hint");
    QTest::addColumn<QString>("appId");
    QTest::newRow("desktop file ID") << QStringLiteral("org.example.App") << QStringLiteral("org.example.App");
    QTest::newRow("with .desktop") << QStringLiteral("org.example.App.desktop") << QStringLiteral("org.example.App");
    QTest::newRow("longest") << QString(255, QLatin1Char('a')) << QString(255, QLatin1Char('a'));
    QTest::newRow("one too long") << QString(256, QLatin1Char('a')) << QString();
    QTest::newRow("a hint of 5000 characters") << QString(5000, QLatin1Char('a')) << QString();
    QTest::newRow("not a file ID") << QStringLiteral("../evil app") << QString();
}

// Any program on the session bus sets the desktop-entry hint, and it goes to
// the compositor as the app ID. One that is no desktop file ID goes nowhere.
void TestNotificationController::theAppIdIsTheDesktopFileId()
{
    QFETCH(QString, hint);
    QFETCH(QString, appId);
    const auto tokens = useTokens();
    const uint id = notify(QStringLiteral("Hinted"), {}, 0, -1, {QStringLiteral("default"), QStringLiteral("Open")},
                           {{QStringLiteral("desktop-entry"), hint}});
    QVERIFY(id != 0);
    QWindow window;
    m_controller->activate(id, QStringLiteral("default"), &window);
    QCOMPARE(tokens->requests, 1);
    QCOMPARE(tokens->lastAppId, appId);
    QVERIFY(tokens->answer(QString()));
}

void TestNotificationController::newestIsFirst()
{
    // Newest first in the model itself, so the panel reads top-down with no
    // proxy and no sort in QML.
    notify(QStringLiteral("Older"));
    notify(QStringLiteral("Newer"));

    QCOMPARE(m_controller->index(0, 0).data(NotificationController::SummaryRole).toString(), QStringLiteral("Newer"));
    QCOMPARE(m_controller->index(1, 0).data(NotificationController::SummaryRole).toString(), QStringLiteral("Older"));
}

void TestNotificationController::restart(const QString& statePath)
{
    m_controller = std::make_unique<NotificationController>(m_server.get());
    m_controller->setClock([this] {
        return m_now;
    });
    m_controller->setStateFilePath(statePath);
}

void TestNotificationController::quietWithNoEndStaysOnAfterARestart()
{
    const QTemporaryDir dir;
    // The shell makes the directory.
    const QString path = dir.filePath(QStringLiteral("state/notifications.json"));
    restart(path);
    QVERIFY(!m_controller->doNotDisturb());
    m_controller->setDoNotDisturb(true);

    m_now = m_now.addDays(40);
    restart(path);
    QVERIFY(m_controller->doNotDisturb());
    QVERIFY(!m_controller->doNotDisturbUntil().isValid());
}

void TestNotificationController::quietKeepsItsEndOverARestart()
{
    const QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("notifications.json"));
    restart(path);
    const QDateTime end = m_now.addSecs(2 * 3600);
    QVERIFY(m_controller->setDoNotDisturbFor(120));

    m_now = m_now.addSecs(3600);
    restart(path);
    QVERIFY(m_controller->doNotDisturb());
    QCOMPARE(m_controller->doNotDisturbUntil(), end);
}

void TestNotificationController::anEndThatPassedWhileTheShellWasOffTurnsQuietOff()
{
    const QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("notifications.json"));
    restart(path);
    const QDateTime start = m_now;
    QVERIFY(m_controller->setDoNotDisturbFor(30));

    m_now = start.addSecs(31 * 60);
    restart(path);
    QVERIFY(!m_controller->doNotDisturb());
    QVERIFY(!m_controller->doNotDisturbUntil().isValid());

    // The file is written again, so a clock that goes back does not turn it on.
    m_now = start;
    restart(path);
    QVERIFY(!m_controller->doNotDisturb());
}

void TestNotificationController::quietThatWasTurnedOffStaysOffAfterARestart()
{
    const QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("notifications.json"));
    restart(path);
    QVERIFY(m_controller->setDoNotDisturbFor(120));
    m_controller->setDoNotDisturb(false);

    restart(path);
    QVERIFY(!m_controller->doNotDisturb());
}

void TestNotificationController::aStateFileThatIsNotValidMeansOff_data()
{
    QTest::addColumn<QByteArray>("bytes");
    QTest::newRow("empty") << QByteArray();
    QTest::newRow("not JSON") << QByteArray("{\"version\": 1, \"doNotDisturb\": tr");
    QTest::newRow("not an object") << QByteArray("[true]");
    QTest::newRow("no version") << QByteArray(R"({"doNotDisturb": true})");
    QTest::newRow("a later version") << QByteArray(R"({"version": 2, "doNotDisturb": true})");
    QTest::newRow("a state that is a text") << QByteArray(R"({"version": 1, "doNotDisturb": "true"})");
    QTest::newRow("an end that is no time")
        << QByteArray(R"({"version": 1, "doNotDisturb": true, "doNotDisturbUntil": "soon"})");
    QTest::newRow("an end that is a number")
        << QByteArray(R"({"version": 1, "doNotDisturb": true, "doNotDisturbUntil": 12})");
    QTest::newRow("an end with no time zone")
        << QByteArray(R"({"version": 1, "doNotDisturb": true, "doNotDisturbUntil": "2027-01-01T00:00:00"})");
}

void TestNotificationController::aStateFileThatIsNotValidMeansOff()
{
    QFETCH(QByteArray, bytes);
    const QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("notifications.json"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(bytes), bytes.size());
    file.close();

    QTest::ignoreMessage(
        QtWarningMsg, QRegularExpression(QStringLiteral("Ignoring the state of do not disturb, which is not valid")));
    restart(path);
    QVERIFY(!m_controller->doNotDisturb());

    // The next change replaces the file.
    m_controller->setDoNotDisturb(true);
    restart(path);
    QVERIFY(m_controller->doNotDisturb());
}

void TestNotificationController::aStateThatCannotBeSavedStillWorks()
{
    const QTemporaryDir dir;
    // The parent of the file is a file, so no directory can be there.
    QFile blocker(dir.filePath(QStringLiteral("state")));
    QVERIFY(blocker.open(QIODevice::WriteOnly));
    restart(dir.filePath(QStringLiteral("state/notifications.json")));

    QTest::ignoreMessage(QtWarningMsg,
                         QRegularExpression(QStringLiteral("Could not save the state of do not disturb")));
    QSignalSpy notSaved(m_controller.get(), &NotificationController::doNotDisturbNotSaved);
    m_controller->setDoNotDisturb(true);
    QVERIFY(m_controller->doNotDisturb());
    QCOMPARE(notSaved.count(), 1);
    QCOMPARE(notSaved.last().first().toString(), dir.filePath(QStringLiteral("state/notifications.json")));
    // No change, so nothing is lost.
    m_controller->setDoNotDisturb(true);
    QCOMPARE(notSaved.count(), 1);
    // Each way of the user tells it.
    for (const auto& change :
         std::initializer_list<std::function<void()>>{[this] {
                                                          m_controller->setDoNotDisturbFor(30);
                                                      },
                                                      [this] {
                                                          m_controller->setDoNotDisturbUntilTomorrow();
                                                      },
                                                      [this] {
                                                          m_controller->setDoNotDisturb(false);
                                                      }}) {
        notSaved.clear();
        QTest::ignoreMessage(QtWarningMsg,
                             QRegularExpression(QStringLiteral("Could not save the state of do not disturb")));
        change();
        QCOMPARE(notSaved.count(), 1);
    }
    // A command gets the answer itself.
    notSaved.clear();
    QTest::ignoreMessage(QtWarningMsg,
                         QRegularExpression(QStringLiteral("Could not save the state of do not disturb")));
    QVERIFY(!m_controller->saveDoNotDisturb(true, 0));
    QCOMPARE(notSaved.count(), 0);
}

void TestNotificationController::noArrivalShowsWhenTheRestoredStateIsOn()
{
    const QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("notifications.json"));
    restart(path);
    m_controller->setDoNotDisturb(true);

    restart(path);
    QSignalSpy arrived(m_controller.get(), &NotificationController::notificationArrived);
    QVERIFY(notify(QStringLiteral("Quiet")) != 0);
    QCOMPARE(m_controller->rowCount(), 1);
    QCOMPARE(arrived.count(), 0);
}

void TestNotificationController::quietEndsAfterAResume()
{
    const QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("notifications.json"));
    restart(path);
    QVERIFY(m_controller->setDoNotDisturbFor(30));
    QSignalSpy changed(m_controller.get(), &NotificationController::doNotDisturbChanged);

    // The computer sleeps over the end. No timer runs in this time.
    m_now = m_now.addSecs(8 * 3600);
    QVERIFY(m_controller->doNotDisturb());
    m_controller->checkDoNotDisturb();
    QVERIFY(!m_controller->doNotDisturb());
    QCOMPARE(changed.count(), 1);

    QSignalSpy arrived(m_controller.get(), &NotificationController::notificationArrived);
    QVERIFY(notify(QStringLiteral("Morning")) != 0);
    QCOMPARE(arrived.count(), 1);
}

void TestNotificationController::aNewSelectionReplacesTheEnd()
{
    restart({});
    QSignalSpy dismissed(m_controller.get(), &NotificationController::dismissAllArrivals);
    QSignalSpy changed(m_controller.get(), &NotificationController::doNotDisturbChanged);
    QVERIFY(m_controller->setDoNotDisturbFor(30));
    QCOMPARE(m_controller->doNotDisturbUntil(), m_now.addSecs(30 * 60));
    QVERIFY(m_controller->setDoNotDisturbFor(60));
    QCOMPARE(m_controller->doNotDisturbUntil(), m_now.addSecs(60 * 60));
    m_controller->setDoNotDisturbUntilTomorrow();
    QCOMPARE(m_controller->doNotDisturbUntil(), QDateTime(QDate(2026, 12, 24), QTime(6, 0), QTimeZone::UTC));
    m_controller->setDoNotDisturb(true);
    QVERIFY(m_controller->doNotDisturb());
    QVERIFY(!m_controller->doNotDisturbUntil().isValid());
    // Each selection is a change, and only the first one closes the popups.
    QCOMPARE(changed.count(), 4);
    QCOMPARE(dismissed.count(), 1);
}

void TestNotificationController::onlyMinutesInTheRangeAreAccepted()
{
    restart({});
    for (const int minutes : {-1, 0, NotificationController::kMaxDoNotDisturbMinutes + 1}) {
        QVERIFY(!m_controller->setDoNotDisturbFor(minutes));
        QVERIFY(!m_controller->doNotDisturb());
    }
    QVERIFY(m_controller->setDoNotDisturbFor(NotificationController::kMaxDoNotDisturbMinutes));
    QCOMPARE(m_controller->doNotDisturbUntil(), m_now.addDays(1));
}

QTEST_MAIN(TestNotificationController)

#include "test_notification_controller.moc"

void TestNotificationController::focusRetainsNotificationsWithoutToasting()
{
    QSignalSpy toasts(m_controller.get(), &NotificationController::notificationArrived);
    QSignalSpy changes(m_controller.get(), &NotificationController::doNotDisturbChanged);
    m_controller->setDoNotDisturb(true);
    m_controller->setDoNotDisturb(true);
    QCOMPARE(changes.count(), 1);
    notify(QStringLiteral("Keep this for later"));
    QCOMPARE(m_controller->rowCount(), 1);
    QCOMPARE(m_controller->unreadCount(), 1);
    QCOMPARE(toasts.count(), 0);
    m_controller->setDoNotDisturb(false);
    QCOMPARE(toasts.count(), 0); // No burst of old interruptions on leaving focus.
    notify(QStringLiteral("Show this now"));
    QCOMPARE(toasts.count(), 1);
    QCOMPARE(m_controller->rowCount(), 2);
}

// The list and the badge hold each notification. Only a critical one also shows a popup.
void TestNotificationController::onlyACriticalArrivalShowsInDoNotDisturb()
{
    m_controller->setDoNotDisturb(true);
    QSignalSpy arrivals(m_controller.get(), &NotificationController::notificationArrived);
    notify(QStringLiteral("Low"), {}, 0, -1, {}, {{QStringLiteral("urgency"), 0}});
    notify(QStringLiteral("Normal"));
    QCOMPARE(arrivals.count(), 0);
    const uint critical = notify(QStringLiteral("Critical"), {}, 0, -1, {}, {{QStringLiteral("urgency"), 2}});
    QCOMPARE(arrivals.count(), 1);
    QCOMPARE(arrivals.first().first().toMap().value(QStringLiteral("id")).toUInt(), critical);
    QCOMPARE(m_controller->rowCount(), 3);
    QCOMPARE(m_controller->unreadCount(), 3);
    QVERIFY(m_controller->doNotDisturb());
}

void TestNotificationController::unreadCountFollowsRetentionAndUndo()
{
    for (int i = 0; i < 55; ++i)
        notify(QString::number(i));
    QCOMPARE(m_controller->rowCount(), 50);
    QCOMPARE(m_controller->unreadCount(), 50);
    const uint id = m_controller->index(0).data(NotificationController::IdRole).toUInt();
    m_controller->markRead(id);
    QCOMPARE(m_controller->unreadCount(), 49);
    m_controller->clear();
    QCOMPARE(m_controller->unreadCount(), 0);
    QVERIFY(m_controller->canUndo());
    const uint latest = notify(QStringLiteral("Arrived after clear"));
    m_controller->undoClear();
    QCOMPARE(m_controller->rowCount(), 50);
    QCOMPARE(m_controller->unreadCount(), 49);
    QCOMPARE(m_controller->index(0).data(NotificationController::IdRole).toUInt(), latest);
    QVERIFY(!m_controller->index(1).data(NotificationController::LiveRole).toBool());
    QVERIFY(m_controller->index(1)
                .data(NotificationController::PayloadRole)
                .toMap()
                .value(QStringLiteral("actions"))
                .toList()
                .isEmpty());
    m_controller->dismiss(latest);
    QCOMPARE(m_controller->unreadCount(), 48);
}
// "Undo" can bring back more cards than the list holds. The app of an open notification that goes away must learn it.
void TestNotificationController::undoTellsTheServerWhatTheListDrops()
{
    const uint oldest = notify(QStringLiteral("Oldest"));
    m_controller->dismiss(notify(QStringLiteral("Dismissed")));
    for (int i = 0; i < 49; ++i)
        notify(QString::number(i));
    QCOMPARE(m_controller->rowCount(), 50);
    QSignalSpy closed(m_server.get(), &NotificationServer::NotificationClosed);
    m_controller->undoClear();
    QCOMPARE(m_controller->rowCount(), 50);
    QCOMPARE(closed.count(), 1);
    QCOMPARE(closed.first().first().toUInt(), oldest);
}

void TestNotificationController::richContentSurvivesExpiry()
{
    QTemporaryDir dir;
    QImage picture(30, 20, QImage::Format_RGB32);
    picture.fill(Qt::red);
    const QString path = dir.filePath(QStringLiteral("picture.png"));
    QVERIFY(picture.save(path));
    QSignalSpy arrivals(m_controller.get(), &NotificationController::notificationArrived);
    QSignalSpy updates(m_controller.get(), &NotificationController::notificationUpdated);
    const auto actions = QStringList{QStringLiteral("open"), QStringLiteral("Open"), QStringLiteral("inline-reply"),
                                     QStringLiteral("Reply")};
    const uint id =
        m_server->Notify(QStringLiteral("Chat"), 0, QStringLiteral("mail-message"), QStringLiteral("Picture"),
                         QString(2000, QLatin1Char('x')), actions, {{QStringLiteral("image-path"), path}}, 0);
    const auto payload = arrivals.first().first().toMap();
    QCOMPARE(payload.value(QStringLiteral("id")).toUInt(), id);
    QCOMPARE(payload.value(QStringLiteral("actions")).toList().size(), 2);
    QCOMPARE(payload.value(QStringLiteral("appIcon")).toString(), QStringLiteral("mail-message"));
    const auto url = payload.value(QStringLiteral("imageSource")).toString();
    QVERIFY(!url.isEmpty());
    m_server->CloseNotification(id);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    auto archived = m_controller->index(0).data(NotificationController::PayloadRole).toMap();
    QCOMPARE(archived.value(QStringLiteral("body")).toString().size(), 2000);
    QCOMPARE(archived.value(QStringLiteral("imageSource")).toString(), url);
    QVERIFY(archived.value(QStringLiteral("actions")).toList().isEmpty());
    PhosphorServiceIconTheme::IconImageProvider provider;
    QSize size;
    QVERIFY(!provider.requestImage(url.mid(url.indexOf(QLatin1Char('/'), 8) + 1), &size, {}).isNull());
    QCOMPARE(size, QSize(30, 20));
}
void TestNotificationController::groupedPresentationAndSuppression()
{
    QSignalSpy arrivals(m_controller.get(), &NotificationController::notificationArrived);
    m_controller->setPopupsSuppressed(true);
    const uint a = notify(QStringLiteral("One"));
    notify(QStringLiteral("Two"));
    QCOMPARE(arrivals.count(), 0);
    // The host keeps a critical one, for the end of the lock screen.
    const uint critical = notify(QStringLiteral("Critical"), {}, 0, -1, {}, {{QStringLiteral("urgency"), 2}});
    QCOMPARE(arrivals.count(), 1);
    QCOMPARE(arrivals.first().first().toMap().value(QStringLiteral("id")).toUInt(), critical);
    m_controller->setDoNotDisturb(true);
    // Do not disturb does not change that.
    m_controller->dismiss(notify(QStringLiteral("Quiet"), {}, 0, -1, {}, {{QStringLiteral("urgency"), 2}}));
    m_controller->setDoNotDisturb(false);
    QCOMPARE(arrivals.count(), 2);
    m_controller->dismiss(critical);
    auto rows = m_controller->presentation(false, true, {});
    QCOMPARE(rows.size(), 1); // The newest card is the top of the stack.
    const QVariantMap top = rows[0].toMap().value(QStringLiteral("payload")).toMap();
    const QVariantList ids = top.value(QStringLiteral("groupIds")).toList();
    QCOMPARE(ids.size(), 2);
    QCOMPARE(ids.last().toUInt(), a);
    // The app is the full key, so a stack holds the cards of each day.
    QCOMPARE(top.value(QStringLiteral("groupKey")).toString(), QStringLiteral("test-app"));
    rows = m_controller->presentation(false, true, {top.value(QStringLiteral("groupKey")).toString()});
    QCOMPARE(rows.size(), 2);
    QVERIFY(!rows[1].toMap().value(QStringLiteral("payload")).toMap().contains(QStringLiteral("groupIds")));
    QCOMPARE(m_controller->presentation(false, false, {}).size(), 2);
    m_controller->markRead(a);
    QCOMPARE(m_controller->presentation(true, false, {}).size(), 1);
    // Only the cards of the stack go away.
    m_server->Notify(QStringLiteral("Notes"), 0, QString(), QStringLiteral("Saved"), QString(), {}, {}, 0);
    m_controller->clearGroup(ids + QVariantList{9999u});
    QCOMPARE(m_controller->rowCount(), 1);
    m_controller->undoClear();
    QCOMPARE(m_controller->rowCount(), 3);
    QCOMPARE(m_controller->unreadCount(), 2);
}
// The open list marks all as seen. A battery warning that becomes critical later must still show its popup.
void TestNotificationController::aSeenNotificationThatBecomesCriticalIsNew()
{
    const uint id = notify(QStringLiteral("Battery low"));
    m_controller->markAllRead();
    QSignalSpy updates(m_controller.get(), &NotificationController::notificationUpdated);
    notify(QStringLiteral("Battery at 9%"), {}, id);
    QCOMPARE(m_controller->unreadCount(), 0);
    notify(QStringLiteral("Battery at 3%"), {}, id, -1, {}, {{QStringLiteral("urgency"), 2}});
    QCOMPARE(m_controller->unreadCount(), 1);
    QVERIFY(updates.last().first().toMap().value(QStringLiteral("unread")).toBool());
    m_controller->markAllRead();
    notify(QStringLiteral("Battery at 2%"), {}, id, -1, {}, {{QStringLiteral("urgency"), 2}});
    QCOMPARE(m_controller->unreadCount(), 0);
}
// The list is in the order of time. A critical notification has its place there, and no stack hides it.
void TestNotificationController::aCriticalNotificationKeepsItsPlaceInTime()
{
    const uint first = notify(QStringLiteral("First"));
    const uint critical = m_server->Notify(QStringLiteral("Backup"), 0, QString(), QStringLiteral("Drive"), QString(),
                                           {}, {{QStringLiteral("urgency"), QVariant::fromValue(uchar(2))}}, 0);
    const uint again = m_server->Notify(QStringLiteral("Backup"), 0, QString(), QStringLiteral("Drive again"),
                                        QString(), {}, {{QStringLiteral("urgency"), QVariant::fromValue(uchar(2))}}, 0);
    const uint last =
        m_server->Notify(QStringLiteral("Notes"), 0, QString(), QStringLiteral("Saved"), QString(), {}, {}, 0);
    for (const bool byApp : {true, false}) {
        QList<uint> ids;
        const QVariantList rows = m_controller->presentation(false, byApp, {});
        for (const QVariant& row : rows) {
            const QVariantMap payload = row.toMap().value(QStringLiteral("payload")).toMap();
            QVERIFY(!payload.contains(QStringLiteral("groupIds")));
            ids.append(payload.value(QStringLiteral("id")).toUInt());
        }
        QCOMPARE(ids, (QList<uint>{last, again, critical, first}));
    }
}
void TestNotificationController::aStackLeavesOutTheCriticalNotificationsOfItsApp()
{
    const auto send = [this](const QString& summary, uchar urgency) {
        return m_server->Notify(QStringLiteral("Backup"), 0, QString(), summary, QString(), {},
                                {{QStringLiteral("urgency"), QVariant::fromValue(urgency)}}, 0);
    };
    const uint oldest = send(QStringLiteral("Started"), 1);
    const uint critical = send(QStringLiteral("Drive"), 2);
    const uint newest = send(QStringLiteral("Finished"), 1);
    const auto ids = [](const QVariantList& rows) {
        QList<uint> result;
        for (const QVariant& row : rows)
            result.append(row.toMap().value(QStringLiteral("payload")).toMap().value(QStringLiteral("id")).toUInt());
        return result;
    };
    const QVariantList rows = m_controller->presentation(false, true, {});
    QCOMPARE(ids(rows), (QList<uint>{newest, critical}));
    const QVariantMap top = rows.first().toMap().value(QStringLiteral("payload")).toMap();
    QCOMPARE(top.value(QStringLiteral("groupIds")).toList(), (QVariantList{newest, oldest}));
    // The cards of an open stack stay together.
    QCOMPARE(ids(m_controller->presentation(false, true, {top.value(QStringLiteral("groupKey")).toString()})),
             (QList<uint>{newest, oldest, critical}));
}
void TestNotificationController::unreadCountsByAppUsesAppKeyAndAppName()
{
    const uint a = m_server->Notify(QStringLiteral("Chat App"), 0, QString(), QStringLiteral("Ping"), QString(), {},
                                    {{QStringLiteral("desktop-entry"), QStringLiteral("org.example.chat")}}, 0);
    m_server->Notify(QStringLiteral("Chat App"), 0, QString(), QStringLiteral("Pong"), QString(), {},
                     {{QStringLiteral("desktop-entry"), QStringLiteral("org.example.chat")}}, 0);
    m_server->Notify(QStringLiteral("Notes"), 0, QString(), QStringLiteral("Saved"), QString(), {}, {}, 0);

    const QHash<QString, int> before = m_controller->unreadCountsByApp();
    QCOMPARE(before.value(QStringLiteral("org.example.chat")), 2);
    QCOMPARE(before.value(QStringLiteral("chat app")), 2);
    QCOMPARE(before.value(QStringLiteral("notes")), 1);

    m_controller->markRead(a);
    const QHash<QString, int> after = m_controller->unreadCountsByApp();
    QCOMPARE(after.value(QStringLiteral("org.example.chat")), 1);
    QCOMPARE(after.value(QStringLiteral("chat app")), 1);
    QCOMPARE(after.value(QStringLiteral("notes")), 1);
}

void TestNotificationController::payloadIncludesDesktopEntry()
{
    m_server->Notify(QStringLiteral("Chat App"), 0, QStringLiteral("chat"), QStringLiteral("Ping"),
                     QStringLiteral("Hello"), {},
                     {{QStringLiteral("desktop-entry"), QStringLiteral("org.example.chat")}}, 0);
    QCOMPARE(m_controller->rowCount(), 1);
    const QVariantMap payload = m_controller->index(0, 0).data(NotificationController::PayloadRole).toMap();
    QCOMPARE(payload.value(QStringLiteral("desktopEntry")).toString(), QStringLiteral("org.example.chat"));
    QCOMPARE(payload.value(QStringLiteral("appKey")).toString(), QStringLiteral("org.example.chat"));
    QCOMPARE(payload.value(QStringLiteral("appName")).toString(), QStringLiteral("Chat App"));
}
