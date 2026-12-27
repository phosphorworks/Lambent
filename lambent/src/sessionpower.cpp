// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "SessionPower.h"

#include <QDBusArgument>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QTimer>

#include <array>
#include <memory>
#include <optional>
#include <utility>

namespace PhosphorShellApp {

namespace {

struct ActionNames
{
    QLatin1StringView method;
    QLatin1StringView query;
    /// What a program blocks, in the words of logind.
    QLatin1StringView blocked;
};

ActionNames namesOf(SessionPower::Action action)
{
    switch (action) {
    case SessionPower::Action::Suspend:
        return {QLatin1StringView("Suspend"), QLatin1StringView("CanSuspend"), QLatin1StringView("sleep")};
    case SessionPower::Action::Hibernate:
        return {QLatin1StringView("Hibernate"), QLatin1StringView("CanHibernate"), QLatin1StringView("sleep")};
    case SessionPower::Action::Reboot:
        return {QLatin1StringView("Reboot"), QLatin1StringView("CanReboot"), QLatin1StringView("shutdown")};
    case SessionPower::Action::PowerOff:
        break;
    }
    return {QLatin1StringView("PowerOff"), QLatin1StringView("CanPowerOff"), QLatin1StringView("shutdown")};
}

bool isPossible(const QDBusMessage& reply)
{
    // logind has more answers for "yes, but": challenge, inhibited, and others.
    const QString answer = reply.arguments().value(0).toString();
    return !answer.isEmpty() && answer != QLatin1StringView("no") && answer != QLatin1StringView("na");
}

/// The first program that blocks @p what.
std::optional<SessionPower::Failure> blockerOf(const QDBusMessage& reply, QLatin1StringView what)
{
    const auto list = reply.arguments().value(0).value<QDBusArgument>();
    if (list.currentSignature() != QLatin1StringView("a(ssssuu)")) {
        return std::nullopt;
    }
    std::optional<SessionPower::Failure> found;
    list.beginArray();
    while (!list.atEnd()) {
        QString blocked;
        QString who;
        QString why;
        QString mode;
        uint user = 0;
        uint process = 0;
        list.beginStructure();
        list >> blocked >> who >> why >> mode >> user >> process;
        list.endStructure();
        if (!found && mode == QLatin1StringView("block") && blocked.split(u':').contains(what)) {
            found = SessionPower::Failure{.kind = SessionPower::Failure::Kind::Blocked, .text = why, .app = who};
        }
    }
    list.endArray();
    return found;
}

std::unexpected<SessionPower::Failure> failure(const QDBusMessage& error)
{
    using Kind = SessionPower::Failure::Kind;
    const QDBusError::ErrorType type = QDBusError(error).type();
    const bool isSilent = type == QDBusError::NoReply || type == QDBusError::Timeout || type == QDBusError::TimedOut
        || type == QDBusError::ServiceUnknown || type == QDBusError::Disconnected || type == QDBusError::NoServer;
    return std::unexpected(
        SessionPower::Failure{.kind = isSilent ? Kind::NoAnswer : Kind::Refused, .text = error.errorMessage()});
}

} // namespace

SessionPower::SessionPower(QDBusConnection bus, QString service)
    : m_bus(std::move(bus))
    , m_service(std::move(service))
{
}

void SessionPower::setSleepBlocker(std::function<std::optional<Failure>()> blocker)
{
    m_sleepBlocker = std::move(blocker);
}

void SessionPower::call(const QString& method, const QVariantList& arguments, int timeoutMs, Done done)
{
    QDBusMessage message = QDBusMessage::createMethodCall(m_service, QStringLiteral("/org/freedesktop/login1"),
                                                          QStringLiteral("org.freedesktop.login1.Manager"), method);
    message.setArguments(arguments);
    if (!m_bus.isConnected()) {
        // The watcher below never finishes without a bus.
        QTimer::singleShot(0, this, [done = std::make_shared<Done>(std::move(done))] {
            (*done)(QDBusMessage::createError(QDBusError::Disconnected, QStringLiteral("There is no system bus.")));
        });
        return;
    }
    auto* const watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(message, timeoutMs), this);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, this,
                     [done = std::make_shared<Done>(std::move(done))](QDBusPendingCallWatcher* finished) {
                         finished->deleteLater();
                         (*done)(finished->reply());
                     });
}

void SessionPower::askAbilities(std::move_only_function<void(std::expected<Abilities, Failure>)> done)
{
    struct Query
    {
        Abilities abilities;
        int open = 0;
        decltype(done) answer;
    };
    static constexpr std::array fields{
        std::pair{Action::Suspend, &Abilities::canSuspend},
        std::pair{Action::Hibernate, &Abilities::canHibernate},
        std::pair{Action::Reboot, &Abilities::canReboot},
        std::pair{Action::PowerOff, &Abilities::canPowerOff},
    };
    const auto query = std::make_shared<Query>();
    query->open = int(fields.size());
    query->answer = std::move(done);
    for (const auto& [action, field] : fields) {
        call(namesOf(action).query, {}, kAnswerMs, [query, field](const QDBusMessage& reply) {
            --query->open;
            if (!query->answer) {
                return;
            }
            if (reply.type() == QDBusMessage::ErrorMessage) {
                std::exchange(query->answer, {})(failure(reply));
                return;
            }
            query->abilities.*field = isPossible(reply);
            if (query->open == 0) {
                std::exchange(query->answer, {})(query->abilities);
            }
        });
    }
}

void SessionPower::run(Action action, bool interactive,
                       std::move_only_function<void(std::expected<void, Failure>)> done)
{
    const ActionNames names = namesOf(action);
    const bool isSleep = action == Action::Suspend || action == Action::Hibernate;
    if (std::optional<Failure> blocker = isSleep && m_sleepBlocker ? m_sleepBlocker() : std::nullopt) {
        done(std::unexpected(std::move(*blocker)));
        return;
    }
    const auto start = [this, names, interactive](decltype(done) answer) {
        call(names.method, {interactive}, kActionMs, [answer = std::move(answer)](const QDBusMessage& reply) mutable {
            if (reply.type() == QDBusMessage::ErrorMessage) {
                answer(failure(reply));
            } else {
                answer({});
            }
        });
    };
    const auto askPossible = [this, names, start](decltype(done) answer) {
        call(names.query, {}, kAnswerMs, [start, answer = std::move(answer)](const QDBusMessage& reply) mutable {
            if (reply.type() == QDBusMessage::ErrorMessage) {
                answer(failure(reply));
            } else if (!isPossible(reply)) {
                answer(std::unexpected(Failure{.kind = Failure::Kind::NotSupported}));
            } else {
                start(std::move(answer));
            }
        });
    };
    call(QStringLiteral("ListInhibitors"), {}, kAnswerMs,
         [names, askPossible, answer = std::move(done)](const QDBusMessage& reply) mutable {
             if (reply.type() == QDBusMessage::ErrorMessage) {
                 answer(failure(reply));
             } else if (auto blocker = blockerOf(reply, names.blocked)) {
                 answer(std::unexpected(std::move(*blocker)));
             } else {
                 askPossible(std::move(answer));
             }
         });
}

} // namespace PhosphorShellApp
