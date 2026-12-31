// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "SessionEnd.h"

#include "InhibitPortal.h"
#include "PhosphorShellI18n.h"

#include <QLoggingCategory>

#include <algorithm>
#include <array>
#include <iterator>
#include <optional>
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

std::optional<SessionPower::Action> sleepOf(const QString& action)
{
    if (action == QLatin1StringView("suspend")) {
        return SessionPower::Action::Suspend;
    }
    if (action == QLatin1StringView("hibernate")) {
        return SessionPower::Action::Hibernate;
    }
    return std::nullopt;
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
                    emitFailed(request.origin, idOf(request.action), PhosphorI18n::tr("The apps did not answer."));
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
    return m_isAsking && !m_isOnLockScreen;
}

bool SessionEnd::isRunning() const
{
    return m_step == Step::Runs;
}

bool SessionEnd::isAskingOnLockScreen() const
{
    return m_isAsking && m_isOnLockScreen;
}

bool SessionEnd::isHeldByAppsOnly() const
{
    return std::ranges::none_of(m_holders, &Holder::isProgram);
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
    add({.action = action, .interactive = interactive, .origin = Origin::Command, .answer = std::move(answer)});
}

void SessionEnd::ask(const QString& action)
{
    askFrom(Origin::Menu, action);
}

void SessionEnd::sleep(const QString& action)
{
    const auto power = sleepOf(action);
    if (!power || !m_power) {
        qCWarning(lcSessionEnd) << "there is no sleep" << action;
        return;
    }
    m_power->runForMenu(*power, true, [guard = QPointer(this), action](const std::expected<void, Failure>& done) {
        if (guard && !done) {
            guard->tellFailure(Origin::Menu, action, done.error());
        }
    });
}

void SessionEnd::askOnLockScreen(const QString& action)
{
    ++m_press;
    askFrom(Origin::LockScreen, action);
}

void SessionEnd::sleepOnLockScreen(const QString& action, std::function<void(const QString&)> failed)
{
    const auto power = sleepOf(action);
    if (!power || !m_power) {
        qCWarning(lcSessionEnd) << "there is no sleep" << action;
        return;
    }
    const auto tell = [guard = QPointer(this), action, failed = std::move(failed)](const Failure& failure) {
        if (!guard) {
            return;
        }
        const QString reason = reasonOf(Origin::LockScreen, action, failure);
        if (guard->m_isLocked) {
            failed(reason);
        } else {
            Q_EMIT guard->failed(action, reason);
        }
    };
    // logind goes past a block without a question when polkit still knows a password from before. So the list comes
    // first here.
    m_power->askHolders(*power, [guard = QPointer(this), action = *power, tell](const Holders& holders) {
        if (!guard || !guard->m_power || !guard->m_isLocked) {
            return;
        }
        if (!holders) {
            tell(holders.error());
        } else if (!std::ranges::all_of(*holders, &Holder::isWeak)) {
            tell({.kind = Failure::Kind::Blocked});
        } else {
            guard->m_power->runForMenu(action, false, [tell](const std::expected<void, Failure>& done) {
                if (!done) {
                    tell(done.error());
                }
            });
        }
    });
}

void SessionEnd::cancelOnLockScreen()
{
    ++m_press;
    std::erase_if(m_requests, [](const Request& request) {
        return request.origin == Origin::LockScreen;
    });
    if (isAskingOnLockScreen()) {
        cancel();
    }
}

void SessionEnd::askFrom(Origin origin, const QString& action)
{
    const auto known = std::ranges::find(kIds, action, &decltype(kIds)::value_type::second);
    if (known == kIds.end()) {
        qCWarning(lcSessionEnd) << "there is no action" << action;
        return;
    }
    dropMenuRequest();
    add({.action = known->first, .interactive = origin != Origin::LockScreen, .origin = origin, .press = m_press});
}

void SessionEnd::emitFailed(Origin origin, const QString& action, const QString& reason)
{
    // After an unlock, the menu of the lock screen is gone.
    if (origin == Origin::LockScreen && m_isLocked) {
        Q_EMIT failedOnLockScreen(action, reason);
    } else {
        Q_EMIT failed(action, reason);
    }
}

void SessionEnd::tellFailure(Origin origin, const QString& action, const Failure& failure)
{
    if (const QString reason = reasonOf(origin, action, failure); !reason.isEmpty()) {
        emitFailed(origin, action, reason);
    }
}

QString SessionEnd::reasonOf(Origin origin, const QString& action, const Failure& failure)
{
    // The text of logind is technical and in English, so it is for the log only.
    qCWarning(lcSessionEnd) << action << "did not start:" << failure.app << failure.text;
    switch (failure.kind) {
    case Failure::Kind::Blocked: {
        // A program chooses its name freely. Anybody can read the lock screen, so the name stays out there.
        const QString name = origin == Origin::LockScreen ? QString() : failure.app.simplified().left(60);
        return name.isEmpty() ? PhosphorI18n::tr("A program is blocking it.")
                              : PhosphorI18n::tr("%1 is blocking it.").arg(name);
    }
    case Failure::Kind::Denied:
        // The user canceled the password. A policy that never allows it gives the same error. The lock screen never
        // asks for a password.
        return origin == Origin::LockScreen ? PhosphorI18n::tr("The system refused it.") : QString();
    case Failure::Kind::NotSupported:
        return PhosphorI18n::tr("The computer cannot do this.");
    case Failure::Kind::NoAnswer:
        return PhosphorI18n::tr("The system did not answer.");
    case Failure::Kind::Refused:
        break;
    }
    return PhosphorI18n::tr("The system refused it.");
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
        } else if (m_isLocked && request.origin == Origin::Menu) {
            qCInfo(lcSessionEnd) << "the session locked before the message about" << idOf(request.action);
        } else {
            show(request.origin, request.action, std::move(holders));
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
    // The lock screen cannot show the question for a password, also when a command shares the action.
    const auto isOfLockScreen = [](const Request& request) {
        return request.origin == Origin::LockScreen;
    };
    const bool interactive =
        std::ranges::any_of(requests, &Request::interactive) && std::ranges::none_of(requests, isOfLockScreen);
    // The user can still cancel on the lock screen, or unlock, before logind gets the action.
    std::function<bool()> isWanted;
    if (std::ranges::all_of(requests, isOfLockScreen)) {
        isWanted = [guard = QPointer(this), press = requests.front().press] {
            return guard && guard->m_press == press;
        };
    }
    // From the lock screen, "anyway" goes past the apps only. logind still refuses for a program.
    const bool anyway = std::ranges::any_of(requests, [](const Request& request) {
        return request.anyway && request.origin != Origin::LockScreen;
    });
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
    auto done = [guard = QPointer(this),
                 requests = std::move(requests)](const std::expected<void, Failure>& result) mutable {
        if (guard) {
            guard->finishRun(std::move(requests), result);
        }
    };
    if (anyway) {
        m_power->runAnyway(powerOf(action), std::move(done));
    } else {
        m_power->run(powerOf(action), interactive, std::move(done), std::move(isWanted));
    }
}

void SessionEnd::finishRun(std::vector<Request> requests, const std::expected<void, Failure>& done)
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
    const Request* const menu = [this, &requests] {
        const auto found = std::ranges::find_if(requests, [this](const Request& request) {
            return !request.answer && !isStale(request);
        });
        return found == requests.end() ? nullptr : &*found;
    }();
    for (Request& request : requests) {
        if (request.answer) {
            request.answer(std::unexpected(done.error()));
        }
    }
    if (menu) {
        tellMenu(*menu, done.error());
    }
    if (m_step == Step::Idle) {
        release();
        tellBusy();
    }
}

bool SessionEnd::isStale(const Request& request) const
{
    return request.origin == Origin::LockScreen && request.press != m_press;
}

void SessionEnd::tellMenu(const Request& request, const Failure& failure)
{
    const Origin origin = request.origin;
    const Action action = request.action;
    const bool wasAnyway = request.anyway;
    const quint64 press = request.press;
    // A program can start to block between the check and the request. After "anyway", the user can have canceled the
    // password. In both cases the message shows with the holders of now.
    const bool isOnLockScreen = origin == Origin::LockScreen;
    const bool isCanceled = wasAnyway && !isOnLockScreen && failure.kind == Failure::Kind::Denied;
    if ((failure.kind != Failure::Kind::Blocked && !isCanceled) || m_isLocked != isOnLockScreen || !m_power) {
        tellFailure(origin, idOf(action), failure);
        return;
    }
    if (isCanceled) {
        // A policy that never allows it gives the same error as a canceled password.
        qCWarning(lcSessionEnd) << "logind denied" << idOf(action) << failure.text;
    }
    setStep(Step::WaitsForLogind);
    m_power->askHolders(
        powerOf(action),
        [guard = QPointer(this), origin, action, wasAnyway, press, isCanceled, failure](Holders programs) {
            if (!guard) {
                return;
            }
            guard->setStep(Step::Idle);
            QList<Holder> holders = guard->holdersOf(action, programs.value_or(QList<Holder>{}));
            const bool isOnLockScreen = origin == Origin::LockScreen;
            // The user of the lock screen went past the apps already.
            if (isOnLockScreen && wasAnyway && std::ranges::none_of(holders, &Holder::isProgram)) {
                holders.clear();
            }
            if (guard->isStale({.origin = origin, .press = press})) {
                qCInfo(lcSessionEnd) << idOf(action) << "was canceled on the lock screen";
            } else if (!holders.isEmpty() && guard->m_isLocked == isOnLockScreen) {
                guard->show(origin, action, std::move(holders));
            } else if (!isCanceled) {
                guard->tellFailure(origin, idOf(action), failure);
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
        tellFailure(request.origin, idOf(request.action), failure);
    }
}

void SessionEnd::refuseForAnother(Request request, const QString& reason)
{
    if (request.answer) {
        request.answer(std::unexpected(Failure{.kind = Failure::Kind::Refused, .text = reason}));
    } else {
        qCInfo(lcSessionEnd) << idOf(request.action) << "from the menu is left out:" << reason;
        // The menu of the lock screen stays open until it has an answer.
        if (request.origin == Origin::LockScreen) {
            emitFailed(request.origin, idOf(request.action), PhosphorI18n::tr("Something went wrong. Try again."));
        }
    }
}

void SessionEnd::show(Origin origin, Action action, QList<Holder> holders)
{
    m_isOnLockScreen = origin == Origin::LockScreen;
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
    Request request{.action = m_action,
                    .interactive = !m_isOnLockScreen,
                    .origin = m_isOnLockScreen ? Origin::LockScreen : Origin::Menu,
                    .press = m_press,
                    .anyway = true};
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
    } else {
        cancelOnLockScreen();
        Q_EMIT lockScreenLeft();
    }
}

} // namespace PhosphorShellApp
