// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDBusConnection>
#include <QObject>
#include <QString>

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
            Refused,
        };
        Kind kind;
        /// The text of logind, or the reason of the program that blocks it.
        QString text = {};
        /// The program that blocks it.
        QString app = {};
    };

    /// How long logind can take for an answer.
    static constexpr int kAnswerMs = 3000;
    /// The same for an action, where the user can have to give a password.
    static constexpr int kActionMs = 60000;

    explicit SessionPower(QDBusConnection bus, QString service = QStringLiteral("org.freedesktop.login1"));

    /// @p blocker gives an app that does not let the computer sleep and that
    /// logind does not know, such as one of the Inhibit portal.
    void setSleepBlocker(std::function<std::optional<Failure>()> blocker);
    void askAbilities(std::move_only_function<void(std::expected<Abilities, Failure>)> done);
    /// Does the action when no program blocks it. With @p interactive, the user
    /// can get a question for a password.
    void run(Action action, bool interactive, std::move_only_function<void(std::expected<void, Failure>)> done);

private:
    using Done = std::move_only_function<void(const QDBusMessage& reply)>;
    void call(const QString& method, const QVariantList& arguments, int timeoutMs, Done done);

    QDBusConnection m_bus;
    QString m_service;
    std::function<std::optional<Failure>()> m_sleepBlocker;
};

} // namespace PhosphorShellApp
