// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "SessionEnd.h"

#include "InhibitPortal.h"
#include "PhosphorShellI18n.h"

#include <QLoggingCategory>

#include <algorithm>
#include <array>
#include <iterator>
#include <utility>

namespace PhosphorShellApp {

namespace {

Q_LOGGING_CATEGORY(lcSessionEnd, "lambent.sessionend")

constexpr std::array kIds{
    std::pair{SessionEnd::Action::Logout, QLatin1StringView("logout")},
    std::pair{SessionEnd::Action::Reboot, QLatin1StringView("reboot")},
    std::pair{SessionEnd::Action::PowerOff, QLatin1StringView("poweroff")},
};

QString idOf(SessionEnd::Action action)
{
    return std::ranges::find(kIds, action, &decltype(kIds)::value_type::first)->second;
}

SessionPower::Action powerOf(SessionEnd::Action action)
{
    return action == SessionEnd::Action::Reboot ? SessionPower::Action::Reboot : SessionPower::Action::PowerOff;
}

SessionPower::Failure blockedBy(const SessionPower::Holder& holder)
{
    return {.kind = SessionPower::Failure::Kind::Blocked, .text = holder.reason, .app = holder.id};
}

} // namespace

SessionEnd::SessionEnd(InhibitPortal* portal, SessionPower* power, std::function<QString(const QString&)> nameOf)
    : m_portal(portal)
    , m_power(power)
    , m_nameOf(std::move(nameOf))
{
    if (portal) {
        // When the portal goes away, nothing tells who has work to save.
        const auto refuseAll = [this] {
            setStep(Step::Idle);
            for (Request& request : std::exchange(m_requests, {})) {
                if (request.answer) {
                    request.answer(std::unexpected(Failure{.kind = Failure::Kind::Blocked}));
                } else {
                    Q_EMIT failed(idOf(request.action), PhosphorI18n::tr("The apps did not answer."));
                }
            }
            release();
            tellBusy();
        };
        connect(portal, &InhibitPortal::queryEndCompleted, this, [this, refuseAll](bool allResponded) {
            if (m_step != Step::WaitsForApps) {
                return;
            }
            // After its time, the portal still has the apps that watch the session. Without them it went away.
            if (!allResponded && m_portal->monitorCount() == 0) {
                refuseAll();
            } else {
                collect();
            }
        });
        connect(portal, &InhibitPortal::queryEndCanceled, this, [this, refuseAll] {
            if (m_step == Step::WaitsForApps) {
                refuseAll();
            }
        });
        connect(portal, &InhibitPortal::inhibitorsChanged, this, &SessionEnd::refresh);
    }
    if (power) {
        connect(power, &SessionPower::holdersChanged, this, &SessionEnd::refresh);
    }
    m_logout.setSingleShot(true);
    m_logout.setInterval(kLogoutTime);
    connect(&m_logout, &QTimer::timeout, this, [this] {
        qCWarning(lcSessionEnd) << "the session did not end";
        release();
        Q_EMIT failed(idOf(Action::Logout), PhosphorI18n::tr("Something went wrong. Try again."));
    });
}

void SessionEnd::setLogoutTimeout(std::chrono::milliseconds timeout)
{
    m_logout.setInterval(timeout);
}

bool SessionEnd::isAsking() const
{
    return m_isAsking;
}

QString SessionEnd::action() const
{
    return idOf(m_action);
}

QVariantList SessionEnd::holders() const
{
    QVariantList list;
    list.reserve(m_holders.size());
    for (const Holder& holder : m_holders) {
        list.append(QVariantMap{{QStringLiteral("name"), holder.name},
                                {QStringLiteral("reason"), holder.reason},
                                {QStringLiteral("system"), holder.isSystem}});
    }
    return list;
}

bool SessionEnd::isBusy() const
{
    return m_step != Step::Idle || m_isAsking;
}

void SessionEnd::setStep(Step step)
{
    m_step = step;
}

void SessionEnd::tellBusy()
{
    if (std::exchange(m_toldBusy, isBusy()) != isBusy()) {
        Q_EMIT busyChanged();
    }
}

void SessionEnd::request(Action action, bool interactive, Answer answer)
{
    add({.action = action, .interactive = interactive, .answer = std::move(answer)});
}

void SessionEnd::ask(const QString& action)
{
    const auto known = std::ranges::find(kIds, action, &decltype(kIds)::value_type::second);
    if (known == kIds.end()) {
        qCWarning(lcSessionEnd) << "there is no action" << action;
        return;
    }
    dropMenuRequest();
    add({.action = known->first});
}

void SessionEnd::sleep(const QString& action)
{
    const bool isSuspend = action == QLatin1StringView("suspend");
    if (!m_power || (!isSuspend && action != QLatin1StringView("hibernate"))) {
        qCWarning(lcSessionEnd) << "there is no sleep" << action;
        return;
    }
    m_power->runForMenu(isSuspend ? SessionPower::Action::Suspend : SessionPower::Action::Hibernate,
                        [guard = QPointer(this), action](const std::expected<void, Failure>& done) {
                            if (guard && !done) {
                                guard->tellFailure(action, done.error());
                            }
                        });
}

void SessionEnd::tellFailure(const QString& action, const Failure& failure)
{
    // The text of logind is technical and in English, so it is for the log only.
    qCWarning(lcSessionEnd) << action << "did not start:" << failure.app << failure.text;
    switch (failure.kind) {
    case Failure::Kind::Blocked: {
        // A program chooses its name freely.
        const QString name = failure.app.simplified().left(60);
        Q_EMIT failed(action,
                      name.isEmpty() ? PhosphorI18n::tr("A program is blocking it.")
                                     : PhosphorI18n::tr("%1 is blocking it.").arg(name));
        return;
    }
    case Failure::Kind::Denied:
        // The user canceled the password. A policy that never allows it gives the same error.
        return;
    case Failure::Kind::NotSupported:
        Q_EMIT failed(action, PhosphorI18n::tr("The computer cannot do this."));
        return;
    case Failure::Kind::NoAnswer:
        Q_EMIT failed(action, PhosphorI18n::tr("The system did not answer."));
        return;
    case Failure::Kind::Refused:
        Q_EMIT failed(action, PhosphorI18n::tr("The system refused it."));
        return;
    }
}

void SessionEnd::dropMenuRequest()
{
    std::erase_if(m_requests, [](const Request& request) {
        return !request.answer;
    });
}

void SessionEnd::add(Request request)
{
    if (m_step == Step::Runs) {
        refuseForAnother(std::move(request), QStringLiteral("The end of the session already runs."));
        return;
    }
    m_logout.stop();
    m_requests.push_back(std::move(request));
    if (m_step != Step::Idle) {
        // It gets the same answer of the apps.
        return;
    }
    // While the message shows, the apps have their answer given.
    if (!m_isAsking && m_portal && m_portal->monitorCount() > 0) {
        setStep(Step::WaitsForApps);
        tellBusy();
        m_portal->beginSessionQueryEnd();
        return;
    }
    collect();
}

void SessionEnd::collect()
{
    setStep(Step::WaitsForLogind);
    tellBusy();
    const auto needed = std::ranges::find_if(m_requests, [](const Request& request) {
        return request.action != Action::Logout;
    });
    if (needed == m_requests.end() || !m_power) {
        settle(QList<Holder>{});
        return;
    }
    // Restart and shutdown have the same holders.
    m_power->askHolders(powerOf(needed->action), [guard = QPointer(this)](Holders programs) {
        if (guard) {
            guard->settle(programs);
        }
    });
}

QList<SessionEnd::Holder> SessionEnd::holdersOf(Action action, const QList<Holder>& programs) const
{
    QList<Holder> holders;
    const auto apps = m_portal ? m_portal->logoutBlockers() : QList<InhibitPortal::Blocker>{};
    for (const InhibitPortal::Blocker& app : apps) {
        const QString name = app.appId.isEmpty() || !m_nameOf ? QString() : m_nameOf(app.appId);
        const Holder holder{.id = app.appId, .name = name.isEmpty() ? app.appId : name, .reason = app.reason};
        // One app can have an inhibitor for each of its files. Apps with no ID look the same, so each of them counts.
        const auto same = std::ranges::find_if(holders, [&holder](const Holder& other) {
            return !holder.id.isEmpty() && other.id == holder.id;
        });
        if (same == holders.end()) {
            holders.append(holder);
        } else if (same->reason.trimmed().isEmpty()) {
            same->reason = holder.reason;
        }
    }
    if (action != Action::Logout) {
        holders.append(programs);
    }
    SessionPower::sortHolders(holders);
    return holders;
}

void SessionEnd::settle(const Holders& programs)
{
    // A logout can come while logind answers for another request. It needs no answer of logind.
    std::vector<Request> free;
    std::vector<Request> requests = std::exchange(m_requests, {});
    setStep(Step::Idle);
    for (Request& request : requests) {
        const bool needsPower = request.action != Action::Logout;
        if (needsPower && (!programs || !m_power)) {
            refuse(std::move(request), programs ? Failure{.kind = Failure::Kind::NoAnswer} : programs.error());
            continue;
        }
        QList<Holder> holders = holdersOf(request.action, programs.value_or(QList<Holder>{}));
        if (request.anyway || holders.isEmpty()) {
            if (free.empty() || free.front().action == request.action) {
                free.push_back(std::move(request));
            } else {
                refuseForAnother(std::move(request), QStringLiteral("The session ends in another way now."));
            }
        } else if (request.answer) {
            refuse(std::move(request), blockedBy(holders.first()));
        } else if (m_isLocked) {
            qCInfo(lcSessionEnd) << "the session locked before the message about" << idOf(request.action);
        } else {
            show(request.action, std::move(holders));
        }
    }
    if (!free.empty()) {
        perform(std::move(free));
        return;
    }
    release();
    tellBusy();
}

void SessionEnd::perform(std::vector<Request> requests)
{
    const Action action = requests.front().action;
    const bool interactive = std::ranges::any_of(requests, &Request::interactive);
    const bool anyway = std::ranges::any_of(requests, &Request::anyway);
    hide();
    if (action == Action::Logout) {
        // The shell can end with the session, so the answers go first.
        for (Request& request : requests) {
            if (request.answer) {
                request.answer({});
            }
        }
        if (m_portal) {
            m_portal->markSessionEnding();
        }
        m_logout.start();
        Q_EMIT logoutGranted();
        tellBusy();
        return;
    }
    setStep(Step::Runs);
    tellBusy();
    auto done = [guard = QPointer(this), requests = std::move(requests)](std::expected<void, Failure> result) mutable {
        if (guard) {
            guard->finishRun(std::move(requests), std::move(result));
        }
    };
    if (anyway) {
        m_power->runAnyway(powerOf(action), std::move(done));
    } else {
        m_power->run(powerOf(action), interactive, std::move(done));
    }
}

void SessionEnd::finishRun(std::vector<Request> requests, std::expected<void, Failure> done)
{
    setStep(Step::Idle);
    if (done) {
        for (Request& request : requests) {
            if (request.answer) {
                request.answer({});
            }
        }
        if (m_portal) {
            m_portal->markSessionEnding();
        }
        tellBusy();
        return;
    }
    const Request* const menu = [&requests] {
        const auto found = std::ranges::find_if(requests, [](const Request& request) {
            return !request.answer;
        });
        return found == requests.end() ? nullptr : &*found;
    }();
    for (Request& request : requests) {
        if (request.answer) {
            request.answer(std::unexpected(done.error()));
        }
    }
    if (menu) {
        tellMenu(menu->action, menu->anyway, done.error());
    }
    if (m_step == Step::Idle) {
        release();
        tellBusy();
    }
}

void SessionEnd::tellMenu(Action action, bool wasAnyway, const Failure& failure)
{
    // A program can start to block between the check and the request. After "anyway", the user can have canceled the
    // password. In both cases the message shows with the holders of now.
    const bool isCanceled = wasAnyway && failure.kind == Failure::Kind::Denied;
    if ((failure.kind != Failure::Kind::Blocked && !isCanceled) || m_isLocked || !m_power) {
        tellFailure(idOf(action), failure);
        return;
    }
    if (isCanceled) {
        // A policy that never allows it gives the same error as a canceled password.
        qCWarning(lcSessionEnd) << "logind denied" << idOf(action) << failure.text;
    }
    setStep(Step::WaitsForLogind);
    m_power->askHolders(powerOf(action), [guard = QPointer(this), action, isCanceled, failure](Holders programs) {
        if (!guard) {
            return;
        }
        guard->setStep(Step::Idle);
        QList<Holder> holders = guard->holdersOf(action, programs.value_or(QList<Holder>{}));
        if (!holders.isEmpty() && !guard->m_isLocked) {
            guard->show(action, std::move(holders));
        } else if (!isCanceled) {
            guard->tellFailure(idOf(action), failure);
        }
        // The requests that came in the meantime.
        if (!guard->m_requests.empty()) {
            guard->collect();
            return;
        }
        guard->release();
        guard->tellBusy();
    });
}

void SessionEnd::refuse(Request request, const Failure& failure)
{
    if (request.answer) {
        request.answer(std::unexpected(failure));
    } else {
        tellFailure(idOf(request.action), failure);
    }
}

void SessionEnd::refuseForAnother(Request request, const QString& reason)
{
    if (request.answer) {
        request.answer(std::unexpected(Failure{.kind = Failure::Kind::Refused, .text = reason}));
    } else {
        qCInfo(lcSessionEnd) << idOf(request.action) << "from the menu is left out:" << reason;
    }
}

void SessionEnd::show(Action action, QList<Holder> holders)
{
    m_action = action;
    m_holders = std::move(holders);
    m_isAsking = true;
    // An answer of logind for the message before this one does not count.
    ++m_refresh;
    if (m_power) {
        m_power->followHolders(action != Action::Logout);
    }
    Q_EMIT messageChanged();
}

void SessionEnd::hide()
{
    if (!m_isAsking) {
        return;
    }
    m_isAsking = false;
    if (m_power) {
        m_power->followHolders(false);
    }
    Q_EMIT messageChanged();
}

void SessionEnd::refresh()
{
    if (!m_isAsking) {
        return;
    }
    const auto update = [this](const QList<Holder>& programs) {
        QList<Holder> holders = holdersOf(m_action, programs);
        if (holders.isEmpty()) {
            cancel();
            return;
        }
        m_holders = std::move(holders);
        Q_EMIT messageChanged();
    };
    const quint64 current = ++m_refresh;
    if (m_action == Action::Logout || !m_power) {
        update({});
        return;
    }
    m_power->askHolders(powerOf(m_action), [guard = QPointer(this), current, update](const Holders& programs) {
        // Without an answer, the message keeps the holders that it has.
        if (guard && guard->m_isAsking && guard->m_refresh == current && programs) {
            update(*programs);
        }
    });
}

void SessionEnd::release()
{
    if (m_portal && !m_isAsking && m_step == Step::Idle) {
        m_portal->cancelSessionQueryEnd();
    }
}

void SessionEnd::goOn()
{
    if (!m_isAsking) {
        return;
    }
    Request request{.action = m_action, .anyway = true};
    if (m_step != Step::Idle) {
        // A command waits for logind. The choice of the user goes on with it, and it is final, so the message goes.
        dropMenuRequest();
        m_requests.push_back(std::move(request));
        hide();
        return;
    }
    std::vector<Request> requests;
    requests.push_back(std::move(request));
    perform(std::move(requests));
}

void SessionEnd::cancel()
{
    if (!m_isAsking) {
        return;
    }
    hide();
    release();
    tellBusy();
}

void SessionEnd::setLocked(bool locked)
{
    m_isLocked = locked;
    if (locked) {
        // Nobody can give a password on the lock screen, so an "anyway" that waits goes too.
        std::erase_if(m_requests, [](const Request& request) {
            return request.anyway;
        });
        cancel();
    }
}

} // namespace PhosphorShellApp
