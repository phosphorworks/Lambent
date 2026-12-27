// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "SessionPower.h"

#include <QDBusArgument>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QTimer>

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <utility>

#include <unistd.h>

namespace PhosphorShellApp {

namespace {

/// SD_LOGIND_SKIP_INHIBITORS of systemd 257.
constexpr quint64 kSkipInhibitors = 1U << 4;
constexpr QLatin1StringView kPath("/org/freedesktop/login1");
constexpr QLatin1StringView kManager("org.freedesktop.login1.Manager");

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

/// The programs that block @p what. logind 257 and later let the user go past a "block-weak" of an own program, but
/// that program has a reason too, so the user sees it.
QList<SessionPower::Holder> holdersOf(const QDBusMessage& reply, QLatin1StringView what)
{
    QList<SessionPower::Holder> holders;
    const auto list = reply.arguments().value(0).value<QDBusArgument>();
    if (list.currentSignature() != QLatin1StringView("a(ssssuu)")) {
        return holders;
    }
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
        const bool blocks = mode == QLatin1StringView("block") || mode == QLatin1StringView("block-weak");
        if (blocks && blocked.split(u':').contains(what)) {
            const bool isOwn = user == getuid();
            holders.append({.id = who,
                            .name = who,
                            .reason = why,
                            .isSystem = !isOwn,
                            .isWeak = isOwn && mode == QLatin1StringView("block-weak"),
                            .isProgram = true});
        }
    }
    list.endArray();
    SessionPower::sortHolders(holders);
    return holders;
}

std::unexpected<SessionPower::Failure> failure(const QDBusMessage& error)
{
    using Kind = SessionPower::Failure::Kind;
    const QDBusError::ErrorType type = QDBusError(error).type();
    const bool isSilent = type == QDBusError::NoReply || type == QDBusError::Timeout || type == QDBusError::TimedOut
        || type == QDBusError::ServiceUnknown || type == QDBusError::Disconnected || type == QDBusError::NoServer;
    // logind gives AccessDenied for a canceled password too. systemd 258 and later has a name of its own for a block.
    if (error.errorName() == QLatin1StringView("org.freedesktop.login1.BlockedByInhibitorLock")) {
        // The text is for the reason of the program, and this one is of logind.
        return std::unexpected(SessionPower::Failure{.kind = Kind::Blocked});
    }
    static constexpr std::array denials{
        QLatin1StringView("org.freedesktop.DBus.Error.AccessDenied"),
        QLatin1StringView("org.freedesktop.DBus.Error.InteractiveAuthorizationRequired")};
    const bool isDenied = std::ranges::contains(denials, error.errorName());
    return std::unexpected(SessionPower::Failure{.kind = isSilent ? Kind::NoAnswer
                                                     : isDenied   ? Kind::Denied
                                                                  : Kind::Refused,
                                                 .text = error.errorMessage()});
}

std::unexpected<SessionPower::Failure> heldBy(const SessionPower::Holder& holder)
{
    return std::unexpected(
        SessionPower::Failure{.kind = SessionPower::Failure::Kind::Blocked, .text = holder.reason, .app = holder.id});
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

void SessionPower::sortHolders(QList<Holder>& holders)
{
    std::ranges::stable_sort(holders, {}, [](const Holder& holder) {
        return std::pair(!holder.isSystem, holder.reason.trimmed().isEmpty());
    });
}

void SessionPower::followHolders(bool follow)
{
    if (m_isFollowing == follow) {
        return;
    }
    m_isFollowing = follow;
    const QString interface = QStringLiteral("org.freedesktop.DBus.Properties");
    const QString signal = QStringLiteral("PropertiesChanged");
    const char* const slot = SLOT(onPropertiesChanged(QString, QVariantMap, QStringList));
    if (follow) {
        m_bus.connect(m_service, kPath, interface, signal, this, slot);
    } else {
        m_bus.disconnect(m_service, kPath, interface, signal, this, slot);
    }
}

void SessionPower::onPropertiesChanged(const QString& interface, const QVariantMap& changed,
                                       const QStringList& invalidated)
{
    const QString property = QStringLiteral("BlockInhibited");
    if (interface == kManager && (changed.contains(property) || invalidated.contains(property))) {
        Q_EMIT holdersChanged();
    }
}

void SessionPower::call(const QString& method, const QVariantList& arguments, int timeoutMs, Done done,
                        bool allowsQuestion)
{
    QDBusMessage message = QDBusMessage::createMethodCall(m_service, kPath, kManager, method);
    message.setArguments(arguments);
    message.setInteractiveAuthorizationAllowed(allowsQuestion);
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

void SessionPower::askHolders(Action action, std::move_only_function<void(std::expected<QList<Holder>, Failure>)> done)
{
    call(QStringLiteral("ListInhibitors"), {}, kAnswerMs,
         [what = namesOf(action).blocked, answer = std::move(done)](const QDBusMessage& reply) mutable {
             if (reply.type() == QDBusMessage::ErrorMessage) {
                 answer(failure(reply));
             } else {
                 answer(holdersOf(reply, what));
             }
         });
}

void SessionPower::runAnyway(Action action, Answer done)
{
    const QLatin1StringView method = namesOf(action).method;
    const auto finish = [](const QDBusMessage& reply, Answer& answer) {
        if (reply.type() == QDBusMessage::ErrorMessage) {
            answer(failure(reply));
        } else {
            answer({});
        }
    };
    call(
        method + QStringLiteral("WithFlags"), {QVariant::fromValue(kSkipInhibitors)}, kQuestionMs,
        [this, method, finish, answer = std::move(done)](const QDBusMessage& reply) mutable {
            const QDBusError::ErrorType error = QDBusError(reply).type();
            // systemd before 257 does not know the flag. Its request asks for the password itself.
            if (error == QDBusError::InvalidArgs || error == QDBusError::UnknownMethod) {
                call(method, {true}, kQuestionMs,
                     [finish, answer = std::move(answer)](const QDBusMessage& old) mutable {
                         finish(old, answer);
                     });
                return;
            }
            finish(reply, answer);
        },
        true);
}

void SessionPower::runForMenu(Action action, bool interactive, Answer done)
{
    send(action, interactive, std::move(done));
}

void SessionPower::send(Action action, bool interactive, Answer done)
{
    call(namesOf(action).method, {interactive}, interactive ? kQuestionMs : kActionMs,
         [this, action, answer = std::move(done)](const QDBusMessage& reply) mutable {
             if (reply.type() != QDBusMessage::ErrorMessage) {
                 answer({});
                 return;
             }
             auto refused = failure(reply);
             if (refused.error().kind != Failure::Kind::Denied && refused.error().kind != Failure::Kind::Blocked) {
                 answer(std::move(refused));
                 return;
             }
             askHolders(action,
                        [refused = std::move(refused),
                         answer = std::move(answer)](const std::expected<QList<Holder>, Failure>& holders) mutable {
                            const QList<Holder> all = holders.value_or(QList<Holder>{});
                            const auto blocker = std::ranges::find(all, false, &Holder::isWeak);
                            if (blocker != all.end()) {
                                answer(heldBy(*blocker));
                            } else {
                                answer(std::move(refused));
                            }
                        });
         });
}

void SessionPower::run(Action action, bool interactive, Answer done, std::function<bool()> isWanted)
{
    const bool isSleep = action == Action::Suspend || action == Action::Hibernate;
    if (std::optional<Failure> blocker = isSleep && m_sleepBlocker ? m_sleepBlocker() : std::nullopt) {
        done(std::unexpected(std::move(*blocker)));
        return;
    }
    const ActionNames names = namesOf(action);
    const auto start = [this, action, interactive, isWanted = std::move(isWanted)](Answer answer) {
        if (isWanted && !isWanted()) {
            answer(std::unexpected(Failure{.kind = Failure::Kind::Refused, .text = QStringLiteral("Canceled")}));
            return;
        }
        send(action, interactive, std::move(answer));
    };
    const auto askPossible = [this, names, start](Answer answer) {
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
    askHolders(action,
               [askPossible, answer = std::move(done)](const std::expected<QList<Holder>, Failure>& holders) mutable {
                   if (!holders) {
                       answer(std::unexpected(holders.error()));
                   } else if (!holders->isEmpty()) {
                       answer(heldBy(holders->first()));
                   } else {
                       askPossible(std::move(answer));
                   }
               });
}

} // namespace PhosphorShellApp
