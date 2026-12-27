// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDBusConnection>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <expected>
#include <functional>
#include <optional>

class QDBusMessage;
class QDBusPendingCallWatcher;

namespace PhosphorShellApp {

/// The sleep and the end of the computer, for the commands. It asks logind each
/// time, because the answers change with the swap space and with the programs
/// that block an action.
///
/// logind tells the lock screen before the computer sleeps (SessionHost), so a
/// sleep from here locks the session as any other sleep does.
class SessionPower final : public QObject
{
    Q_OBJECT
public:
    enum class Action {
        Suspend,
        Hibernate,
        Reboot,
        PowerOff,
    };
    struct Abilities
    {
        bool canSuspend = false;
        bool canHibernate = false;
        bool canReboot = false;
        bool canPowerOff = false;
    };
    struct Failure
    {
        enum class Kind {
            NoAnswer,
            /// The computer cannot do it.
            NotSupported,
            /// Another program does not let it happen.
            Blocked,
            /// The user cannot do it, or did not give the password.
            Denied,
            Refused,
        };
        Kind kind;
        /// The text of logind, or the reason of the program that blocks it. Empty when logind tells only that a program
        /// blocks it.
        QString text = {};
        /// The program that blocks it.
        QString app = {};
    };

    /// An app or a program that holds an action.
    struct Holder
    {
        /// The ID of an app of the Inhibit portal, or the name that a program gave to logind.
        QString id;
        QString name;
        QString reason;
        /// It runs as another user, such as an update of the system.
        bool isSystem = false;
        /// A weak block of an own program. logind lets the user go past it, so it is never why logind refuses.
        bool isWeak = false;
        /// It blocks the action in logind, so only a password goes past it.
        bool isProgram = false;
    };
    /// The programs of the system come first, and in each group those with a reason.
    static void sortHolders(QList<Holder>& holders);

    /// How long logind can take for an answer.
    static constexpr int kAnswerMs = 3000;
    /// The same for an action.
    static constexpr int kActionMs = 60000;
    /// The same for an action where the user can get a question for a password. logind waits for the user with no
    /// limit, and does the action also when nobody waits for its answer.
    static constexpr int kQuestionMs = 600000;

    using Answer = std::move_only_function<void(std::expected<void, Failure>)>;

    explicit SessionPower(QDBusConnection bus, QString service = QStringLiteral("org.freedesktop.login1"));

    /// @p blocker gives an app that does not let the computer sleep and that
    /// logind does not know, such as one of the Inhibit portal.
    void setSleepBlocker(std::function<std::optional<Failure>()> blocker);
    void askAbilities(std::move_only_function<void(std::expected<Abilities, Failure>)> done);
    /// Does the action when no program blocks it. With @p interactive, the user
    /// can get a question for a password. The questions to logind before the action take time, so @p isWanted tells
    /// right before the action if the user still wants it.
    void run(Action action, bool interactive, Answer done, std::function<bool()> isWanted = {});
    /// A sleep that the user chose in a power menu. Only logind can refuse it, so an app of the Inhibit portal does
    /// not stop it. The failure names the program that blocks it. With @p interactive, the user can get a question for
    /// a password.
    void runForMenu(Action action, bool interactive, Answer done);
    /// Restarts or turns off the computer, also when a program blocks it in
    /// logind. The system then asks for a password. Only for an answer of the
    /// user in the message that names the program.
    void runAnyway(Action action, Answer done);
    /// The programs that block @p action in logind.
    void askHolders(Action action, std::move_only_function<void(std::expected<QList<Holder>, Failure>)> done);
    /// Tells holdersChanged() or stops to tell it.
    void followHolders(bool follow);

Q_SIGNALS:
    /// A program started or stopped to block an action in logind.
    void holdersChanged();

private Q_SLOTS:
    void onPropertiesChanged(const QString& interface, const QVariantMap& changed, const QStringList& invalidated);

private:
    /// Asks logind for the action. When it refuses, the failure names a program that blocks the action.
    void send(Action action, bool interactive, Answer done);
    using Done = std::move_only_function<void(const QDBusMessage& reply)>;
    void call(const QString& method, const QVariantList& arguments, int timeoutMs, Done done,
              bool allowsQuestion = false);

    QDBusConnection m_bus;
    QString m_service;
    std::function<std::optional<Failure>()> m_sleepBlocker;
    bool m_isFollowing = false;
};

} // namespace PhosphorShellApp
