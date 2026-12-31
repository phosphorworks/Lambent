// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "SessionPower.h"

#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QVariantList>

#include <chrono>
#include <expected>
#include <functional>
#include <vector>

namespace PhosphorShellApp {

class InhibitPortal;

/// The end of the session: a logout, a restart or a shutdown. QML has it as `SessionEndRegistry`.
///
/// Each of them asks the apps of the Inhibit portal first, so that they can save. A restart and a shutdown also look at
/// the programs that block them in logind. When something holds the action, a command gets an error with the first
/// holder. The power menu gets the message: `asking` is true, with the holders, until the user answers or the last
/// holder lets go. The action never starts by itself after that.
///
/// The lock screen has a power menu of its own, and LockScreenEnd is its side of this class. No question for a password
/// can show there, so nothing from there goes past a program that blocks the action.
class SessionEnd final : public QObject
{
    Q_OBJECT
    /// The message of the unlocked session shows.
    Q_PROPERTY(bool asking READ isAsking NOTIFY messageChanged)
    /// "logout", "reboot" or "poweroff", as in PowerMenu. It stays after the message, which can take time to fade.
    Q_PROPERTY(QString action READ action NOTIFY messageChanged)
    /// Each with `name`, `reason` and `system`. They stay too.
    Q_PROPERTY(QVariantList holders READ holders NOTIFY messageChanged)
    /// A request waits, the message shows or the action runs. A reload of the shell would lose it.
    Q_PROPERTY(bool busy READ isBusy NOTIFY busyChanged)

public:
    enum class Action {
        Logout,
        Reboot,
        PowerOff,
    };
    using Failure = SessionPower::Failure;
    using Answer = SessionPower::Answer;

    /// @p nameOf gives the name of an app by its ID, or no text.
    SessionEnd(InhibitPortal* portal, SessionPower* power, std::function<QString(const QString&)> nameOf);

    /// For a command. The answer comes before the session ends. With @p interactive, the system can ask for a password.
    void request(Action action, bool interactive, Answer answer);
    /// For the power menu, with the ID of its row.
    Q_INVOKABLE void ask(const QString& action);
    /// For Sleep ("suspend") and Hibernate ("hibernate") of the power menu. They end nothing, so no app is asked. When
    /// a program blocks it, failed() names the program.
    Q_INVOKABLE void sleep(const QString& action);
    /// The user chose "anyway" in the message.
    Q_INVOKABLE void goOn();
    /// The user chose Cancel in the message.
    Q_INVOKABLE void cancel();
    /// The same as ask() and sleep() for the menu of the lock screen.
    /// Not while isRunning().
    void askOnLockScreen(const QString& action);
    /// @p failed gets the reason when the computer does not sleep.
    void sleepOnLockScreen(const QString& action, std::function<void(const QString& reason)> failed);
    /// The user of the lock screen chose Cancel, or closed its menu while the apps save.
    void cancelOnLockScreen();
    /// The message names apps, so a locked session does not show it. An unlock drops what the lock screen asked for.
    void setLocked(bool locked);
    /// Another time than kLogoutTime, for a test.
    void setLogoutTimeout(std::chrono::milliseconds timeout);

    /// The shell ends with the session. When it still runs after this time, the logout failed.
    static constexpr std::chrono::seconds kLogoutTime{60};

    [[nodiscard]] bool isAsking() const;
    /// The restart or the shutdown is with logind, so no other request can start.
    [[nodiscard]] bool isRunning() const;
    /// The message of the lock screen shows.
    [[nodiscard]] bool isAskingOnLockScreen() const;
    /// Only apps hold the action, and no program blocks it.
    [[nodiscard]] bool isHeldByAppsOnly() const;
    [[nodiscard]] QString action() const;
    [[nodiscard]] QVariantList holders() const;
    [[nodiscard]] bool isBusy() const;

Q_SIGNALS:
    void messageChanged();
    void busyChanged();
    /// The apps are ready. The shell ends the session now.
    void logoutGranted();
    /// An action of the power menu did not start. The message does not show for it.
    void failed(const QString& action, const QString& reason);
    /// The same for a restart or a shutdown of the menu of the lock screen. The reason names no app and no program.
    void failedOnLockScreen(const QString& action, const QString& reason);
    /// The unlock dropped what the lock screen asked for.
    void lockScreenLeft();

private:
    enum class Origin {
        Command,
        Menu,
        LockScreen,
    };
    using Holder = SessionPower::Holder;
    using Holders = std::expected<QList<Holder>, Failure>;
    struct Request
    {
        Action action = Action::Logout;
        bool interactive = true;
        Origin origin = Origin::Menu;
        /// The press on the lock screen that made it.
        quint64 press = 0;
        /// Only for a command.
        Answer answer = {};
        /// The user saw the holders and chose "anyway".
        bool anyway = false;
    };
    enum class Step {
        Idle,
        /// The apps have their time to save.
        WaitsForApps,
        /// logind lists the programs that block.
        WaitsForLogind,
        /// The system restarts or turns off, or asks for a password first.
        Runs,
    };

    void askFrom(Origin origin, const QString& action);
    void add(Request request);
    void collect();
    void settle(const Holders& programs);
    void perform(std::vector<Request> requests);
    void finishRun(std::vector<Request> requests, const std::expected<void, Failure>& done);
    /// After a restart or a shutdown of the menu that logind did not do.
    void tellMenu(const Request& request, const Failure& failure);
    /// The user canceled on the lock screen after @p request started.
    [[nodiscard]] bool isStale(const Request& request) const;
    void refuse(Request request, const Failure& failure);
    /// Another request goes first. The menu shows nothing, because that one ends the session.
    void refuseForAnother(Request request, const QString& reason);
    /// Tells the user of the menu in simple words why @p action did not start, and nothing after a canceled password.
    void tellFailure(Origin origin, const QString& action, const Failure& failure);
    /// The words for it, or no text when the user needs none.
    [[nodiscard]] static QString reasonOf(Origin origin, const QString& action, const Failure& failure);
    void emitFailed(Origin origin, const QString& action, const QString& reason);
    /// Drops the choice of the menu that waits. There is one at most, because the last one counts.
    void dropMenuRequest();
    /// The apps that hold each action, and @p programs, which hold a restart and a shutdown.
    [[nodiscard]] QList<Holder> holdersOf(Action action, const QList<Holder>& programs) const;
    void show(Origin origin, Action action, QList<Holder> holders);
    void hide();
    /// Asks again who holds the action of the message.
    void refresh();
    /// Tells the apps that the session goes on, when nothing here waits for them.
    void release();
    void setStep(Step step);
    void tellBusy();

    QPointer<InhibitPortal> m_portal;
    QPointer<SessionPower> m_power;
    std::function<QString(const QString&)> m_nameOf;
    std::vector<Request> m_requests;
    /// Runs after logoutGranted().
    QTimer m_logout;
    QList<Holder> m_holders;
    Action m_action = Action::Logout;
    Step m_step = Step::Idle;
    /// The last press or cancel on the lock screen.
    quint64 m_press = 0;
    /// The last question to logind for the message. An older answer does not count.
    quint64 m_refresh = 0;
    /// The message shows, here or on the lock screen.
    bool m_isAsking = false;
    bool m_isOnLockScreen = false;
    bool m_isLocked = false;
    bool m_toldBusy = false;
};

} // namespace PhosphorShellApp
