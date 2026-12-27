// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// SessionEnd with the real Inhibit portal and a fake logind on the bus of the test. No test asks the logind of the
// machine.

#include "FakeSession.h"
#include "InhibitPortal.h"
#include "LockScreenEnd.h"
#include "SessionEnd.h"
#include "SessionPower.h"

#include <QRegularExpression>
#include <QSignalSpy>
#include <QTest>

#include <chrono>
#include <memory>
#include <optional>

#include <unistd.h>

using namespace PhosphorShellApp;
using SessionTestSupport::FakeLogind;
using SessionTestSupport::PortalApp;

namespace {

const QString kPortal = QStringLiteral("org.example.InhibitPortal");
const QString kEditor = QStringLiteral("org.example.Editor");
const QString kLogout = QStringLiteral("logout");
const QString kReboot = QStringLiteral("reboot");
const QString kPowerOff = QStringLiteral("poweroff");

SessionTestSupport::Inhibitor updater(const QString& mode = QStringLiteral("block"))
{
    return {.what = QStringLiteral("shutdown:sleep"),
            .who = QStringLiteral("Updater"),
            .why = QStringLiteral("Installs updates"),
            .mode = mode,
            .user = getuid() + 1};
}

SessionTestSupport::Inhibitor ownProgram()
{
    auto program = updater();
    program.user = getuid();
    return program;
}

struct Fixture
{
    Fixture()
        : portal(QDBusConnection::connectToBus(QDBusConnection::SessionBus, QStringLiteral("portal")), kPortal)
        , end(&portal, &power,
              [](const QString& id) {
                  return id == kEditor ? QStringLiteral("Text Editor") : QString();
              })
        , granted(&end, &SessionEnd::logoutGranted)
        , failed(&end, &SessionEnd::failed)
        , lockFailed(&lockScreen, &LockScreenEnd::failed)
        , lockEnded(&lockScreen, &LockScreenEnd::ended)
    {
        // No app of a test is slow, except in the test that needs it.
        portal.setQueryEndTimeoutMs(60000);
        registered = portal.registerPortal();
    }
    ~Fixture()
    {
        portal.unregisterPortal();
        QDBusConnection::disconnectFromBus(QStringLiteral("portal"));
    }
    Q_DISABLE_COPY_MOVE(Fixture)

    /// The names in the message, or nothing when it does not show.
    [[nodiscard]] QStringList shown() const
    {
        QStringList names;
        const QVariantList holders = end.isAsking() ? end.holders() : QVariantList{};
        for (const QVariant& holder : holders) {
            names.append(holder.toMap().value(QStringLiteral("name")).toString());
        }
        return names;
    }
    std::shared_ptr<std::optional<std::expected<void, SessionPower::Failure>>> request(SessionEnd::Action action)
    {
        auto result = std::make_shared<std::optional<std::expected<void, SessionPower::Failure>>>();
        end.request(action, true, [result](std::expected<void, SessionPower::Failure> done) {
            *result = std::move(done);
        });
        return result;
    }

    bool registered = false;
    FakeLogind logind;
    SessionPower power{QDBusConnection::sessionBus(), FakeLogind::Service};
    InhibitPortal portal;
    SessionEnd end;
    LockScreenEnd lockScreen{&end};
    /// The power menus of two monitors of the lock screen.
    QObject menu;
    QObject otherMenu;
    QSignalSpy granted;
    QSignalSpy failed;
    QSignalSpy lockFailed;
    QSignalSpy lockEnded;
};

} // namespace

class TestSessionEnd : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void nothingHoldsTheAction_data()
    {
        QTest::addColumn<QStringList>("actions");
        QTest::newRow("logout") << QStringList{};
        QTest::newRow("reboot") << QStringList{QStringLiteral("Reboot true")};
        QTest::newRow("poweroff") << QStringList{QStringLiteral("PowerOff true")};
    }
    void nothingHoldsTheAction()
    {
        QFETCH(const QStringList, actions);
        const QString action = QString::fromLatin1(QTest::currentDataTag());
        Fixture f;
        QVERIFY(f.registered);
        f.end.ask(action);
        QTRY_COMPARE(f.logind.actions, actions);
        QCOMPARE(f.granted.size(), action == kLogout ? 1 : 0);
        QTRY_VERIFY(!f.end.isBusy());
        QCOMPARE(f.portal.sessionState(), InhibitPortal::SessionState::Ending);
        QVERIFY(!f.end.isAsking());
        QCOMPARE(f.failed.size(), 0);
    }

    // The message stays until the user answers. Cancel tells the app that the session goes on.
    void theUserCancels()
    {
        Fixture f;
        PortalApp editor(kPortal, kEditor);
        editor.watch();
        editor.hold(QStringLiteral("Not saved: letter.txt"));
        QTRY_VERIFY(f.portal.monitorCount() == 1 && f.portal.isLogoutInhibited());
        f.end.ask(kLogout);
        QVERIFY(f.end.isBusy());
        QVERIFY(!f.end.isAsking());
        QTRY_VERIFY(f.portal.isQueryEndActive());
        editor.answer();
        QTRY_VERIFY(f.end.isAsking());
        QCOMPARE(f.end.action(), kLogout);
        QCOMPARE(f.end.holders(),
                 (QVariantList{QVariantMap{{QStringLiteral("name"), QStringLiteral("Text Editor")},
                                           {QStringLiteral("reason"), QStringLiteral("Not saved: letter.txt")},
                                           {QStringLiteral("system"), false}}}));
        // The app keeps its inhibitor only while the session can end.
        QCOMPARE(f.portal.sessionState(), InhibitPortal::SessionState::QueryEnd);
        f.end.cancel();
        QVERIFY(!f.end.isAsking());
        QVERIFY(!f.end.isBusy());
        QCOMPARE(f.portal.sessionState(), InhibitPortal::SessionState::Running);
        QCOMPARE(f.granted.size(), 0);
        // The text stays while the message fades.
        QCOMPARE(f.end.holders().size(), 1);
        f.end.goOn();
        QCOMPARE(f.granted.size(), 0);
    }

    void theUserGoesOn_data()
    {
        QTest::addColumn<QStringList>("actions");
        QTest::newRow("logout") << QStringList{};
        QTest::newRow("reboot") << QStringList{QStringLiteral("RebootWithFlags 16 asks")};
        QTest::newRow("poweroff") << QStringList{QStringLiteral("PowerOffWithFlags 16 asks")};
    }
    void theUserGoesOn()
    {
        QFETCH(const QStringList, actions);
        const QString action = QString::fromLatin1(QTest::currentDataTag());
        Fixture f;
        PortalApp editor(kPortal, kEditor);
        editor.hold();
        QTRY_VERIFY(f.portal.isLogoutInhibited());
        f.end.ask(action);
        QTRY_COMPARE(f.shown(), QStringList{QStringLiteral("Text Editor")});
        QVERIFY(f.logind.actions.isEmpty());
        f.end.goOn();
        QVERIFY(!f.end.isAsking());
        QTRY_COMPARE(f.logind.actions, actions);
        QCOMPARE(f.granted.size(), action == kLogout ? 1 : 0);
        QTRY_VERIFY(!f.end.isBusy());
        QCOMPARE(f.portal.sessionState(), InhibitPortal::SessionState::Ending);
    }

    // systemd before 257 does not know the flag. Its old request asks for the password itself.
    void anOldSystemdGetsTheOldRequest_data()
    {
        QTest::addColumn<QString>("error");
        QTest::newRow("unknown flag") << QStringLiteral("org.freedesktop.DBus.Error.InvalidArgs");
        QTest::newRow("unknown method") << QStringLiteral("org.freedesktop.DBus.Error.UnknownMethod");
    }
    void anOldSystemdGetsTheOldRequest()
    {
        QFETCH(const QString, error);
        Fixture f;
        f.logind.flagsError = error;
        f.logind.inhibitors = {updater()};
        f.end.ask(kReboot);
        QTRY_VERIFY(f.end.isAsking());
        f.end.goOn();
        QTRY_COMPARE(f.logind.actions,
                     (QStringList{QStringLiteral("RebootWithFlags 16 asks"), QStringLiteral("Reboot true")}));
        QTRY_VERIFY(!f.end.isBusy());
        QVERIFY(!f.end.isAsking());
    }

    // A program of the system comes first, then the apps, and in each group those with a reason. Only a block counts.
    void theOrderOfTheHolders()
    {
        Fixture f;
        PortalApp silent(kPortal, QStringLiteral("org.example.Notes"));
        PortalApp editor(kPortal, kEditor);
        silent.hold();
        QTRY_COMPARE(f.portal.inhibitorCount(), 1);
        editor.hold(QStringLiteral("Not saved"));
        // A second file of the same app is not another app.
        editor.hold(QStringLiteral("Not saved"), QStringLiteral("second"));
        QTRY_COMPARE(f.portal.inhibitorCount(), 3);
        auto backup = updater(QStringLiteral("block-weak"));
        backup.who = QStringLiteral("Backup");
        backup.why.clear();
        auto burner = updater();
        burner.who = QStringLiteral("Burner");
        burner.user = getuid();
        auto waits = updater(QStringLiteral("delay"));
        waits.who = QStringLiteral("Waits");
        auto lid = updater();
        lid.what = QStringLiteral("handle-lid-switch:sleep");
        lid.who = QStringLiteral("Lid");
        f.logind.inhibitors = {waits, lid, burner, backup, updater()};
        f.end.ask(kPowerOff);
        QTRY_COMPARE(f.shown(),
                     (QStringList{QStringLiteral("Updater"), QStringLiteral("Backup"), QStringLiteral("Text Editor"),
                                  QStringLiteral("Burner"), QStringLiteral("org.example.Notes")}));
        QCOMPARE(f.end.holders().at(1).toMap().value(QStringLiteral("system")), QVariant(true));
        QCOMPARE(f.end.holders().at(3).toMap().value(QStringLiteral("system")), QVariant(false));

        // A block of the shutdown does not hold a logout.
        f.end.ask(kLogout);
        QTRY_COMPARE(f.shown(), (QStringList{QStringLiteral("Text Editor"), QStringLiteral("org.example.Notes")}));
    }

    // The message follows the holders. When the last one lets go, it closes, and nothing starts by itself.
    void theHoldersLetGo()
    {
        Fixture f;
        PortalApp editor(kPortal, kEditor);
        editor.hold();
        QTRY_VERIFY(f.portal.isLogoutInhibited());
        f.logind.inhibitors = {updater()};
        f.end.ask(kReboot);
        QTRY_COMPARE(f.shown(), (QStringList{QStringLiteral("Updater"), QStringLiteral("Text Editor")}));
        editor.letGo();
        QTRY_COMPARE(f.shown(), QStringList{QStringLiteral("Updater")});
        f.logind.inhibitors.clear();
        f.logind.tellInhibitors();
        QTRY_VERIFY(!f.end.isAsking());
        QVERIFY(!f.end.isBusy());
        QCOMPARE(f.portal.sessionState(), InhibitPortal::SessionState::Running);
        QTest::qWait(100);
        QVERIFY(f.logind.actions.isEmpty());
        QCOMPARE(f.failed.size(), 0);
    }

    // An app that does not answer in time holds nothing, also with an inhibitor from before.
    void anAppThatHangsHoldsNothing_data()
    {
        QTest::addColumn<QString>("action");
        for (const QString& action : {kLogout, kReboot, kPowerOff}) {
            QTest::newRow(qPrintable(action)) << action;
        }
    }
    void anAppThatHangsHoldsNothing()
    {
        QFETCH(const QString, action);
        Fixture f;
        f.portal.setQueryEndTimeoutMs(300);
        PortalApp stuck(kPortal, kEditor);
        stuck.watch();
        stuck.hold();
        QTRY_VERIFY(f.portal.monitorCount() == 1 && f.portal.isLogoutInhibited());
        f.end.ask(action);
        QTRY_COMPARE(f.granted.size() + f.logind.actions.size(), 1);
        QVERIFY(!f.end.isAsking());
    }

    // logind refuses when a program starts to block after the check. The message then names it.
    void aProgramBlocksAfterTheCheck_data()
    {
        QTest::addColumn<QString>("error");
        QTest::newRow("systemd 257") << QStringLiteral("org.freedesktop.DBus.Error.AccessDenied");
        QTest::newRow("systemd 258") << QStringLiteral("org.freedesktop.login1.BlockedByInhibitorLock");
        QTest::newRow("a password needed")
            << QStringLiteral("org.freedesktop.DBus.Error.InteractiveAuthorizationRequired");
    }
    void aProgramBlocksAfterTheCheck()
    {
        QFETCH(const QString, error);
        Fixture f;
        f.logind.refuses = true;
        f.logind.refusal = error;
        f.logind.onAction = [&logind = f.logind] {
            logind.inhibitors = {updater()};
        };
        f.end.ask(kReboot);
        QTRY_COMPARE(f.shown(), QStringList{QStringLiteral("Updater")});
        QCOMPARE(f.logind.actions, QStringList{QStringLiteral("Reboot true")});
        QCOMPARE(f.failed.size(), 0);

        // The same for a command.
        f.end.cancel();
        f.logind.inhibitors.clear();
        const auto result = f.request(SessionEnd::Action::Reboot);
        QTRY_VERIFY(result->has_value());
        QVERIFY(!(*result)->has_value());
        QCOMPARE((*result)->error().kind, SessionPower::Failure::Kind::Blocked);
        QCOMPARE((*result)->error().app, QStringLiteral("Updater"));
        QVERIFY(!f.end.isAsking());
    }

    // The program is gone when logind lists the blocks. The text of logind is no reason of a program.
    void aBlockEndsRightAfterTheRefusal()
    {
        Fixture f;
        f.logind.refuses = true;
        f.logind.refusal = QStringLiteral("org.freedesktop.login1.BlockedByInhibitorLock");
        f.end.ask(kReboot);
        QTRY_COMPARE(f.failed.size(), 1);
        QCOMPARE(f.failed.first(), (QVariantList{kReboot, QStringLiteral("A program is blocking it.")}));
        const auto result = f.request(SessionEnd::Action::Reboot);
        QTRY_VERIFY(result->has_value());
        QVERIFY(!(*result)->has_value());
        QCOMPARE((*result)->error().kind, SessionPower::Failure::Kind::Blocked);
        QCOMPARE((*result)->error().text, QString());
    }

    // After a canceled password, the message is there again.
    void theUserCancelsThePassword()
    {
        Fixture f;
        f.logind.inhibitors = {updater()};
        f.logind.refuses = true;
        f.end.ask(kPowerOff);
        QTRY_VERIFY(f.end.isAsking());
        f.end.goOn();
        QVERIFY(!f.end.isAsking());
        QVERIFY(f.end.isBusy());
        QTRY_COMPARE(f.shown(), QStringList{QStringLiteral("Updater")});
        QCOMPARE(f.logind.actions, QStringList{QStringLiteral("PowerOffWithFlags 16 asks")});
        QCOMPARE(f.failed.size(), 0);
    }

    // Another error of logind after "anyway" is no canceled password. The user gets its text and not the same question.
    void theSystemCannotDoIt()
    {
        Fixture f;
        f.logind.inhibitors = {updater()};
        f.logind.refuses = true;
        f.logind.refusal = QStringLiteral("org.freedesktop.login1.OperationInProgress");
        f.end.ask(kPowerOff);
        QTRY_VERIFY(f.end.isAsking());
        f.end.goOn();
        QTRY_COMPARE(f.failed.size(), 1);
        QCOMPARE(f.failed.first(), (QVariantList{kPowerOff, QStringLiteral("The system refused it.")}));
        QVERIFY(!f.end.isAsking());
        QVERIFY(!f.end.isBusy());
    }

    // The shell ends with the session. When it still runs, the apps learn that the session goes on.
    void theSessionDoesNotEnd()
    {
        Fixture f;
        f.end.setLogoutTimeout(std::chrono::milliseconds(50));
        f.end.ask(kLogout);
        QCOMPARE(f.granted.size(), 1);
        QCOMPARE(f.portal.sessionState(), InhibitPortal::SessionState::Ending);
        QTRY_COMPARE(f.failed.size(), 1);
        QCOMPARE(f.failed.first(), (QVariantList{kLogout, QStringLiteral("Something went wrong. Try again.")}));
        QCOMPARE(f.portal.sessionState(), InhibitPortal::SessionState::Running);
    }

    // A command never goes past a holder, and it leaves the message of the user as it is.
    void aCommandNeverGoesPastAHolder()
    {
        Fixture f;
        PortalApp editor(kPortal, kEditor);
        editor.hold(QStringLiteral("Not saved"));
        QTRY_VERIFY(f.portal.isLogoutInhibited());
        auto result = f.request(SessionEnd::Action::PowerOff);
        QTRY_VERIFY(result->has_value());
        QCOMPARE((*result)->error().app, kEditor);
        QCOMPARE((*result)->error().text, QStringLiteral("Not saved"));
        QVERIFY(!f.end.isAsking());

        // The program of the system has its name first.
        f.logind.inhibitors = {updater()};
        f.end.ask(kReboot);
        QTRY_VERIFY(f.end.isAsking());
        result = f.request(SessionEnd::Action::Reboot);
        QTRY_VERIFY(result->has_value());
        QCOMPARE((*result)->error().app, QStringLiteral("Updater"));
        QCOMPARE(f.shown(), (QStringList{QStringLiteral("Updater"), QStringLiteral("Text Editor")}));
        QVERIFY(f.logind.actions.isEmpty());

        // The user goes on while the command waits for logind.
        result = f.request(SessionEnd::Action::PowerOff);
        f.end.goOn();
        // The choice is final, so the message goes at once. A second press does nothing.
        QVERIFY(!f.end.isAsking());
        QVERIFY(f.end.isBusy());
        f.end.goOn();
        QTRY_VERIFY(result->has_value());
        QVERIFY(!(*result)->has_value());
        QTRY_COMPARE(f.logind.actions, QStringList{QStringLiteral("RebootWithFlags 16 asks")});
        QTRY_VERIFY(!f.end.isBusy());
        QCOMPARE(f.logind.actions.size(), 1);
        QCOMPARE(f.failed.size(), 0);
    }

    // The session locks after "anyway", but before the action starts.
    void aLockStopsAnAnywayThatWaits()
    {
        Fixture f;
        f.logind.inhibitors = {updater()};
        f.end.ask(kReboot);
        QTRY_VERIFY(f.end.isAsking());
        const auto result = f.request(SessionEnd::Action::PowerOff);
        f.end.goOn();
        f.end.setLocked(true);
        QTRY_VERIFY(result->has_value());
        QTRY_VERIFY(!f.end.isBusy());
        QTest::qWait(50);
        QVERIFY(f.logind.actions.isEmpty());
        QVERIFY(!f.end.isAsking());
    }

    // The menu and two commands ask the apps one time.
    void theRequestsShareTheAnswerOfTheApps()
    {
        Fixture f;
        PortalApp editor(kPortal, kEditor);
        editor.watch();
        QTRY_COMPARE(f.portal.monitorCount(), 1);
        const QSignalSpy asked(&f.portal, &InhibitPortal::queryEndActiveChanged);
        const auto first = f.request(SessionEnd::Action::Logout);
        const auto second = f.request(SessionEnd::Action::Logout);
        const auto other = f.request(SessionEnd::Action::Reboot);
        f.end.ask(kLogout);
        f.end.ask(kLogout);
        QTRY_VERIFY(f.portal.isQueryEndActive());
        editor.answer();
        QTRY_VERIFY(first->has_value() && second->has_value() && other->has_value());
        QVERIFY((*first)->has_value() && (*second)->has_value());
        QCOMPARE((*other)->error().kind, SessionPower::Failure::Kind::Refused);
        QCOMPARE(f.granted.size(), 1);
        QCOMPARE(asked.size(), 2);
        QVERIFY(f.logind.actions.isEmpty());
    }

    // The message names apps, so it does not show over the lock screen.
    void aLockedSessionShowsNoMessage()
    {
        Fixture f;
        f.logind.inhibitors = {updater()};
        f.end.ask(kReboot);
        QTRY_VERIFY(f.end.isAsking());
        f.end.setLocked(true);
        QVERIFY(!f.end.isAsking());
        QVERIFY(!f.end.isBusy());
        f.end.ask(kReboot);
        QTRY_VERIFY(!f.end.isBusy());
        QVERIFY(!f.end.isAsking());
        QVERIFY(f.logind.actions.isEmpty());
    }

    // The lock screen asks the apps first. "Anyway" goes past them with a normal request, which asks for no password.
    void theLockScreenGoesPastApps_data()
    {
        QTest::addColumn<QString>("sent");
        QTest::newRow("reboot") << QStringLiteral("Reboot false");
        QTest::newRow("poweroff") << QStringLiteral("PowerOff false");
    }
    void theLockScreenGoesPastApps()
    {
        QFETCH(const QString, sent);
        const QString action = QString::fromLatin1(QTest::currentDataTag());
        Fixture f;
        PortalApp editor(kPortal, kEditor);
        editor.hold(QStringLiteral("Not saved: letter.txt"));
        QTRY_VERIFY(f.portal.isLogoutInhibited());
        f.end.setLocked(true);
        f.lockScreen.request(action, &f.menu);
        QTRY_COMPARE(f.lockScreen.asker(), &f.menu);
        QVERIFY(f.lockScreen.isOnlyApps());
        QCOMPARE(f.lockScreen.count(), 1);
        // The message of the unlocked session names the app, so it stays closed.
        QVERIFY(!f.end.isAsking());
        QVERIFY(f.logind.actions.isEmpty());
        f.lockScreen.goOn(&f.menu);
        QCOMPARE(f.lockScreen.asker(), nullptr);
        QTRY_COMPARE(f.logind.actions, QStringList{sent});
        QTRY_VERIFY(!f.end.isBusy());
        QCOMPARE(f.failed.size() + f.lockFailed.size(), 0);
    }

    // Also a program of the user, because only a password goes past its block.
    void theLockScreenNeverGoesPastAProgram_data()
    {
        QTest::addColumn<bool>("isOwn");
        QTest::newRow("a program of the system") << false;
        QTest::newRow("a program of the user") << true;
    }
    void theLockScreenNeverGoesPastAProgram()
    {
        QFETCH(const bool, isOwn);
        Fixture f;
        f.end.setLocked(true);
        f.logind.inhibitors = {isOwn ? ownProgram() : updater()};
        f.lockScreen.request(kReboot, &f.menu);
        QTRY_COMPARE(f.lockScreen.asker(), &f.menu);
        QVERIFY(!f.lockScreen.isOnlyApps());
        f.lockScreen.goOn(&f.menu);
        QCOMPARE(f.lockScreen.asker(), &f.menu);
        f.lockScreen.cancel(&f.menu);
        QCOMPARE(f.lockScreen.asker(), nullptr);
        QVERIFY(!f.end.isBusy());
        QTest::qWait(50);
        QVERIFY(f.logind.actions.isEmpty());
    }

    // logind refuses without a password in both cases.
    void aProgramBlocksAfterAnywayOnTheLockScreen_data()
    {
        QTest::addColumn<QString>("error");
        QTest::newRow("systemd 257") << QStringLiteral("org.freedesktop.DBus.Error.InteractiveAuthorizationRequired");
        QTest::newRow("systemd 258") << QStringLiteral("org.freedesktop.login1.BlockedByInhibitorLock");
    }
    void aProgramBlocksAfterAnywayOnTheLockScreen()
    {
        QFETCH(const QString, error);
        Fixture f;
        PortalApp editor(kPortal, kEditor);
        editor.hold();
        QTRY_VERIFY(f.portal.isLogoutInhibited());
        f.end.setLocked(true);
        f.logind.refuses = true;
        f.logind.refusal = error;
        f.logind.onAction = [&logind = f.logind] {
            logind.inhibitors = {updater()};
        };
        f.lockScreen.request(kReboot, &f.menu);
        QTRY_COMPARE(f.lockScreen.asker(), &f.menu);
        QVERIFY(f.lockScreen.isOnlyApps());
        f.lockScreen.goOn(&f.menu);
        QTRY_COMPARE(f.lockScreen.asker(), &f.menu);
        QVERIFY(!f.lockScreen.isOnlyApps());
        QCOMPARE(f.failed.size() + f.lockFailed.size(), 0);
    }

    // A policy forbids it. The message about the apps does not come back, because the user went past them.
    void thePolicyRefusesOnTheLockScreen()
    {
        Fixture f;
        PortalApp editor(kPortal, kEditor);
        editor.hold();
        QTRY_VERIFY(f.portal.isLogoutInhibited());
        f.end.setLocked(true);
        f.logind.refuses = true;
        f.lockScreen.request(kPowerOff, &f.menu);
        QTRY_COMPARE(f.lockScreen.asker(), &f.menu);
        f.lockScreen.goOn(&f.menu);
        QTRY_COMPARE(f.lockFailed.size(), 1);
        QCOMPARE(f.lockFailed.first().mid(1), (QVariantList{kPowerOff, QStringLiteral("The system refused it.")}));
        QCOMPARE(f.lockScreen.asker(), nullptr);
        QVERIFY(!f.end.isBusy());
        QCOMPARE(f.failed.size(), 0);
    }

    // The user cancels while the apps save, and while logind works.
    void theLockScreenCancelsInTime()
    {
        Fixture f;
        PortalApp editor(kPortal, kEditor);
        editor.watch();
        QTRY_COMPARE(f.portal.monitorCount(), 1);
        f.end.setLocked(true);
        f.lockScreen.request(kReboot, &f.menu);
        QTRY_VERIFY(f.portal.isQueryEndActive());
        f.lockScreen.cancel(&f.menu);
        editor.answer();
        QTRY_VERIFY(!f.end.isBusy());
        QTest::qWait(50);
        QVERIFY(f.logind.actions.isEmpty());

        f.logind.refuses = true;
        f.logind.refusal = QStringLiteral("org.freedesktop.login1.BlockedByInhibitorLock");
        f.logind.onAction = [&logind = f.logind, &lockScreen = f.lockScreen, &menu = f.menu] {
            logind.inhibitors = {updater()};
            lockScreen.cancel(&menu);
        };
        f.lockScreen.request(kReboot, &f.menu);
        QTRY_VERIFY(f.portal.isQueryEndActive());
        editor.answer();
        QTRY_COMPARE(f.logind.actions.size(), 1);
        QTRY_VERIFY(!f.end.isBusy());
        QCOMPARE(f.lockScreen.asker(), nullptr);
        QCOMPARE(f.failed.size() + f.lockFailed.size(), 0);
    }

    // The questions to logind before the action take time. A cancel or an unlock in this time stops the action.
    void theLockScreenCancelsBeforeTheAction_data()
    {
        QTest::addColumn<QString>("question");
        QTest::addColumn<bool>("unlocks");
        QTest::newRow("cancel, holders") << QStringLiteral("ListInhibitors") << false;
        QTest::newRow("cancel, ability") << QStringLiteral("CanReboot") << false;
        QTest::newRow("unlock, ability") << QStringLiteral("CanReboot") << true;
    }
    void theLockScreenCancelsBeforeTheAction()
    {
        QFETCH(const QString, question);
        QFETCH(const bool, unlocks);
        Fixture f;
        f.end.setLocked(true);
        bool isAsked = false;
        f.logind.onQuestion = [&, &end = f.end, &lockScreen = f.lockScreen, &menu = f.menu](const QString& member) {
            // The first list comes before the action runs.
            if (member != question || !end.isRunning()) {
                return;
            }
            isAsked = true;
            if (unlocks) {
                end.setLocked(false);
            } else {
                lockScreen.cancel(&menu);
            }
        };
        f.lockScreen.request(kReboot, &f.menu);
        QTRY_VERIFY(isAsked);
        QTRY_VERIFY(!f.end.isBusy());
        QTest::qWait(50);
        QVERIFY(f.logind.actions.isEmpty());
        QCOMPARE(f.failed.size() + f.lockFailed.size(), 0);
    }

    // A command that shares the action does not bring a question for a password to the lock screen.
    void aCommandSharesTheActionOfTheLockScreen()
    {
        Fixture f;
        PortalApp editor(kPortal, kEditor);
        editor.watch();
        QTRY_COMPARE(f.portal.monitorCount(), 1);
        f.end.setLocked(true);
        const auto result = f.request(SessionEnd::Action::Reboot);
        f.lockScreen.request(kReboot, &f.menu);
        QTRY_VERIFY(f.portal.isQueryEndActive());
        editor.answer();
        QTRY_VERIFY(result->has_value());
        QCOMPARE(f.logind.actions, QStringList{QStringLiteral("Reboot false")});
    }

    // The menu that asks last owns the request. The other one closes, and it cannot cancel.
    void twoMonitorsOfTheLockScreen_data()
    {
        QTest::addColumn<QString>("action");
        QTest::addColumn<bool>("waits");
        QTest::newRow("the same action") << kReboot << false;
        QTest::newRow("another action") << kPowerOff << false;
        QTest::newRow("while the apps save") << kPowerOff << true;
    }
    void twoMonitorsOfTheLockScreen()
    {
        QFETCH(const QString, action);
        QFETCH(const bool, waits);
        Fixture f;
        PortalApp editor(kPortal, kEditor);
        editor.hold();
        QTRY_VERIFY(f.portal.isLogoutInhibited());
        if (waits) {
            editor.watch();
            QTRY_COMPARE(f.portal.monitorCount(), 1);
        }
        f.end.setLocked(true);
        f.lockScreen.request(kReboot, &f.menu);
        if (waits) {
            QTRY_VERIFY(f.portal.isQueryEndActive());
        } else {
            QTRY_COMPARE(f.lockScreen.asker(), &f.menu);
        }
        f.lockScreen.request(action, &f.otherMenu);
        QCOMPARE(f.lockEnded.size(), 1);
        QCOMPARE(f.lockEnded.first().first().value<QObject*>(), &f.menu);
        if (waits) {
            editor.answer();
        }
        QTRY_COMPARE(f.lockScreen.asker(), &f.otherMenu);
        f.lockScreen.cancel(&f.menu);
        f.lockScreen.goOn(&f.menu);
        QCOMPARE(f.lockScreen.asker(), &f.otherMenu);
        QVERIFY(f.logind.actions.isEmpty());
        f.lockScreen.goOn(&f.otherMenu);
        QTRY_COMPARE(f.logind.actions.size(), 1);
        QVERIFY(f.logind.actions.first().startsWith(action == kReboot ? u"Reboot" : u"PowerOff"));
        QCOMPARE(f.lockEnded.size(), 1);
        QCOMPARE(f.lockFailed.size(), 0);
    }

    // The action of the first monitor is with logind already. It keeps its answer.
    void theOtherMonitorAsksDuringTheAction()
    {
        Fixture f;
        f.end.setLocked(true);
        f.logind.refuses = true;
        f.logind.onAction = [&lockScreen = f.lockScreen, &menu = f.otherMenu] {
            lockScreen.request(kPowerOff, &menu);
        };
        f.lockScreen.request(kReboot, &f.menu);
        QTRY_COMPARE(f.lockFailed.size(), 2);
        QCOMPARE(f.lockFailed.at(0).at(0).value<QObject*>(), &f.otherMenu);
        QCOMPARE(f.lockFailed.at(0).mid(1),
                 (QVariantList{kPowerOff, QStringLiteral("Something went wrong. Try again.")}));
        QCOMPARE(f.lockFailed.at(1).at(0).value<QObject*>(), &f.menu);
        QCOMPARE(f.lockFailed.at(1).mid(1), (QVariantList{kReboot, QStringLiteral("The system refused it.")}));
    }

    // The last holder lets go, or the monitor goes away.
    void theMessageOfTheLockScreenEnds()
    {
        Fixture f;
        f.end.setLocked(true);
        f.logind.inhibitors = {updater()};
        f.lockScreen.request(kReboot, &f.menu);
        QTRY_COMPARE(f.lockScreen.asker(), &f.menu);
        f.logind.inhibitors.clear();
        f.logind.tellInhibitors();
        QTRY_COMPARE(f.lockEnded.size(), 1);
        QCOMPARE(f.lockScreen.asker(), nullptr);

        f.logind.inhibitors = {updater()};
        auto unplugged = std::make_unique<QObject>();
        f.lockScreen.request(kReboot, unplugged.get());
        QTRY_COMPARE(f.lockScreen.asker(), unplugged.get());
        unplugged.reset();
        QCOMPARE(f.lockScreen.asker(), nullptr);
        QVERIFY(!f.end.isBusy());
        QVERIFY(f.logind.actions.isEmpty());
    }

    // The unlocked session has its own menu, so what the lock screen asked for ends with it.
    void anUnlockDropsTheMessageOfTheLockScreen()
    {
        Fixture f;
        f.end.setLocked(true);
        f.logind.inhibitors = {updater()};
        f.lockScreen.request(kReboot, &f.menu);
        QTRY_COMPARE(f.lockScreen.asker(), &f.menu);
        f.end.setLocked(false);
        QCOMPARE(f.lockScreen.asker(), nullptr);
        QCOMPARE(f.lockEnded.size(), 1);
        QVERIFY(!f.end.isAsking());
        QVERIFY(!f.end.isBusy());
    }

    void theLockScreenSleeps()
    {
        Fixture f;
        f.end.setLocked(true);
        f.lockScreen.request(QStringLiteral("suspend"), &f.menu);
        QTRY_COMPARE(f.logind.actions, QStringList{QStringLiteral("Suspend false")});
        f.logind.refuses = true;
        f.logind.refusal = QStringLiteral("org.freedesktop.login1.BlockedByInhibitorLock");
        f.logind.inhibitors = {updater()};
        f.lockScreen.request(QStringLiteral("hibernate"), &f.menu);
        QTRY_COMPARE(f.lockFailed.size(), 1);
        // The name of the program is not for the lock screen.
        QCOMPARE(f.lockFailed.first().mid(1),
                 (QVariantList{QStringLiteral("hibernate"), QStringLiteral("A program is blocking it.")}));
        QCOMPARE(f.failed.size(), 0);
        // systemd 256 goes past a block when polkit still knows a password from before. So logind does not get it.
        QCOMPARE(f.logind.actions.size(), 1);
        // A weak block of the user stops no sleep.
        auto weak = ownProgram();
        weak.mode = QStringLiteral("block-weak");
        f.logind.inhibitors = {weak};
        f.lockScreen.request(QStringLiteral("hibernate"), &f.menu);
        QTRY_COMPARE(f.logind.actions.size(), 2);
    }

    // Each sleep that fails answers the menu that asked for it.
    void twoSleepsOfTheLockScreenFail()
    {
        Fixture f;
        f.end.setLocked(true);
        f.logind.refuses = true;
        f.lockScreen.request(QStringLiteral("hibernate"), &f.menu);
        f.lockScreen.request(QStringLiteral("suspend"), &f.otherMenu);
        QTRY_COMPARE(f.lockFailed.size(), 2);
        QCOMPARE(f.lockFailed.at(0).at(0).value<QObject*>(), &f.menu);
        QCOMPARE(f.lockFailed.at(0).at(1).toString(), QStringLiteral("hibernate"));
        QCOMPARE(f.lockFailed.at(1).at(0).value<QObject*>(), &f.otherMenu);
        QCOMPARE(f.lockFailed.at(1).at(1).toString(), QStringLiteral("suspend"));
        QCOMPARE(f.lockFailed.at(1).at(2).toString(), QStringLiteral("The system refused it."));
    }

    // The power menu never fails without a word.
    void theMenuTellsAFailure()
    {
        Fixture f;
        f.logind.refuses = true;
        f.logind.refusal = QStringLiteral("org.freedesktop.login1.OperationInProgress");
        f.end.ask(kReboot);
        QTRY_COMPARE(f.failed.size(), 1);
        QCOMPARE(f.failed.takeFirst(), (QVariantList{kReboot, QStringLiteral("The system refused it.")}));
        QVERIFY(!f.end.isBusy());
        QCOMPARE(f.portal.sessionState(), InhibitPortal::SessionState::Running);
        f.logind.silent = true;
        f.end.ask(kPowerOff);
        QTRY_COMPARE_WITH_TIMEOUT(f.failed.size(), 1, SessionPower::kAnswerMs + 3000);
        QCOMPARE(f.failed.takeFirst(), (QVariantList{kPowerOff, QStringLiteral("The system did not answer.")}));
        f.logind.silent = false;
        f.logind.can = {{QStringLiteral("PowerOff"), QStringLiteral("na")}};
        f.end.ask(kPowerOff);
        QTRY_COMPARE(f.failed.size(), 1);
        QCOMPARE(f.failed.takeFirst(), (QVariantList{kPowerOff, QStringLiteral("The computer cannot do this.")}));
    }

    // Without a program that blocks, a canceled password needs no text.
    void aCanceledPasswordIsSilent()
    {
        Fixture f;
        f.logind.refuses = true;
        f.end.ask(kReboot);
        QTRY_COMPARE(f.logind.actions.size(), 1);
        QTRY_VERIFY(!f.end.isBusy());
        QVERIFY(!f.end.isAsking());
        QCOMPARE(f.failed.size(), 0);
    }

    // The second press comes while logind works on the first one, for example while it asks for a password.
    void aSecondPressIsSilent()
    {
        Fixture f;
        f.logind.onAction = [&end = f.end] {
            end.ask(kPowerOff);
        };
        f.end.ask(kReboot);
        QTRY_COMPARE(f.logind.actions.size(), 1);
        QTRY_VERIFY(!f.end.isBusy());
        QCOMPARE(f.logind.actions, QStringList{QStringLiteral("Reboot true")});
        QCOMPARE(f.failed.size(), 0);
    }

    void theMenuSleeps()
    {
        Fixture f;
        // The user chose it, so an app that keeps the computer awake does not stop it.
        f.power.setSleepBlocker([] {
            return std::optional(
                SessionPower::Failure{.kind = SessionPower::Failure::Kind::Blocked, .app = QStringLiteral("Player")});
        });
        f.end.sleep(QStringLiteral("suspend"));
        QTRY_COMPARE(f.logind.actions, QStringList{QStringLiteral("Suspend true")});
        f.end.sleep(QStringLiteral("hibernate"));
        QTRY_COMPARE(f.logind.actions.size(), 2);
        QCOMPARE(f.logind.actions.last(), QStringLiteral("Hibernate true"));
        QCOMPARE(f.failed.size(), 0);
        QVERIFY(!f.end.isAsking());
    }

    // The errors of logind for a block.
    void aProgramBlocksTheSleepOfTheMenu_data()
    {
        QTest::addColumn<QString>("refusal");
        QTest::addColumn<bool>("isGone");
        const QString old = QStringLiteral("org.freedesktop.DBus.Error.AccessDenied");
        const QString now = QStringLiteral("org.freedesktop.login1.BlockedByInhibitorLock");
        QTest::newRow("systemd 257") << old << false;
        QTest::newRow("systemd 263") << now << false;
        QTest::newRow("systemd 263, the block just ended") << now << true;
    }
    void aProgramBlocksTheSleepOfTheMenu()
    {
        QFETCH(const QString, refusal);
        QFETCH(const bool, isGone);
        Fixture f;
        f.logind.refuses = true;
        f.logind.refusal = refusal;
        if (!isGone) {
            f.logind.inhibitors = {updater()};
        }
        f.end.sleep(QStringLiteral("suspend"));
        QTRY_COMPARE(f.failed.size(), 1);
        QCOMPARE(f.failed.first(),
                 (QVariantList{QStringLiteral("suspend"),
                               isGone ? QStringLiteral("A program is blocking it.")
                                      : QStringLiteral("Updater is blocking it.")}));
        QVERIFY(!f.end.isAsking());
    }

    // logind lets the user go past a weak block of an own program.
    void aWeakBlockDoesNotStopTheSleepOfTheMenu()
    {
        Fixture f;
        f.logind.inhibitors = {updater(QStringLiteral("block-weak"))};
        f.logind.inhibitors.first().user = getuid();
        f.end.sleep(QStringLiteral("suspend"));
        QTRY_COMPARE(f.logind.actions, QStringList{QStringLiteral("Suspend true")});
        QCOMPARE(f.failed.size(), 0);
    }

    void aStrongBlockHasItsNameNextToAWeakOne()
    {
        Fixture f;
        f.logind.refuses = true;
        SessionTestSupport::Inhibitor weak = updater(QStringLiteral("block-weak"));
        weak.who = QStringLiteral("Weak");
        weak.user = getuid();
        SessionTestSupport::Inhibitor strong = updater();
        strong.why.clear();
        strong.user = getuid();
        f.logind.inhibitors = {weak, strong};
        f.end.sleep(QStringLiteral("suspend"));
        QTRY_COMPARE(f.failed.size(), 1);
        QCOMPARE(f.failed.first().last().toString(), QStringLiteral("Updater is blocking it."));
    }

    // Also when an own program has a weak block, because that one is no reason for logind.
    void aCanceledPasswordOfTheSleepIsSilent()
    {
        Fixture f;
        f.logind.refuses = true;
        f.logind.inhibitors = {updater(QStringLiteral("block-weak"))};
        f.logind.inhibitors.first().user = getuid();
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("\"suspend\" did not start")));
        f.end.sleep(QStringLiteral("suspend"));
        QTRY_COMPARE(f.logind.actions.size(), 1);
        QTest::qWait(100);
        QCOMPARE(f.failed.size(), 0);
    }

    void thePortalGoesAwayDuringTheQuestion_data()
    {
        QTest::addColumn<bool>("isGone");
        QTest::newRow("canceled") << false;
        QTest::newRow("gone") << true;
    }
    void thePortalGoesAwayDuringTheQuestion()
    {
        QFETCH(const bool, isGone);
        Fixture f;
        PortalApp editor(kPortal, kEditor);
        editor.watch();
        QTRY_COMPARE(f.portal.monitorCount(), 1);
        const auto result = f.request(SessionEnd::Action::Logout);
        QTRY_VERIFY(f.portal.isQueryEndActive());
        f.end.ask(kReboot);
        if (isGone) {
            f.portal.unregisterPortal();
        } else {
            f.portal.cancelSessionQueryEnd();
        }
        QVERIFY(result->has_value());
        QVERIFY(!(*result)->has_value());
        QCOMPARE(f.portal.sessionState(), InhibitPortal::SessionState::Running);
        QCOMPARE((*result)->error().kind, SessionPower::Failure::Kind::Blocked);
        QVERIFY(!f.end.isBusy());
        QCOMPARE(f.granted.size(), 0);
        QCOMPARE(f.failed.size(), 1);
        QCOMPARE(f.failed.first(), (QVariantList{kReboot, QStringLiteral("The apps did not answer.")}));
    }
};

QTEST_GUILESS_MAIN(TestSessionEnd)
#include "test_session_end.moc"
