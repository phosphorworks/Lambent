// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/SessionIpcTargets.h"

#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorServiceLock/LockService.h>

#include <QMetaEnum>

#include <expected>
#include <utility>

namespace PhosphorShellApp {

using PhosphorIpc::IpcErrorInfo;
using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;
using PhosphorIpc::IpcPendingReply;

namespace {

QList<IpcFunctionInfo> lockFunctions()
{
    const QString boolean = QStringLiteral("boolean");
    return {
        {.name = QStringLiteral("status"),
         .lockClass = IpcLockClass::Allowed,
         .description = QStringLiteral("The state of the lock."),
         .result = {.fields = {{.name = QStringLiteral("locked"),
                                .description = QStringLiteral("The session is locked, or the lock starts."),
                                .type = boolean},
                               {.name = QStringLiteral("state"),
                                .description = QStringLiteral("The step of the lock screen: unlocked, locking, locked, "
                                                              "authenticating or releasing."),
                                .type = QStringLiteral("string")},
                               {.name = QStringLiteral("supported"),
                                .description = QStringLiteral("The compositor can lock the session."),
                                .type = boolean}}}},
        {.name = QStringLiteral("lock"),
         .lockClass = IpcLockClass::Allowed,
         .description = QStringLiteral("Locks the session."),
         .errors = {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NotSupported),
                     .description = QStringLiteral("The compositor cannot lock the session.")},
                    {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
                     .description = QStringLiteral("The shell shows no surfaces now.")}}},
    };
}

QString stateName(int state)
{
    using State = PhosphorServiceLock::LockService::State;
    return QString::fromLatin1(QMetaEnum::fromType<State>().valueToKey(state)).toLower();
}

IpcErrorInfo noLogind()
{
    return {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
            .description = QStringLiteral("The service of the system for the session, logind, does not answer.")};
}

IpcFunctionInfo powerFunction(const QString& name, const QString& description)
{
    return {
        .name = name,
        .lockClass = IpcLockClass::Allowed,
        // A restart also gives the apps their time, and can ask logind two times more.
        .timeoutMs = SessionPower::kQuestionMs + (4 * SessionPower::kAnswerMs) + SessionIpcTarget::kAppsMs + 2000,
        .description = description
            + QStringLiteral(
                           " The policy of the system can ask for a password first, such as for a session that is not "
                           "active. The call then waits for the user, for 10 minutes at most. While the session is "
                           "locked, nothing asks."),
        .errors = {
            {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NotSupported),
             .description = QStringLiteral("The computer cannot do it.")},
            {.code = QString::fromLatin1(ShellErrorCode::Blocked),
             .description = QStringLiteral(
                 "An app or a program does not let it happen. The detail has the ID of the app or the name of the "
                 "program as app, which can be empty. It has the reason too, when there is one and the session is not "
                 "locked.")},
            {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::CallFailed),
             .description = QStringLiteral("The system refused it.")},
            noLogind()}};
}

/// Closes the apps, so it needs confirm=true and is not there while the session is locked.
IpcFunctionInfo endFunction(IpcFunctionInfo function, const QString& effect)
{
    function.lockClass = IpcLockClass::Refused;
    function.arguments = {{.name = QStringLiteral("confirm"), .description = effect, .defaultValue = false}};
    function.errors.prepend({.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NotConfirmed),
                             .description = QStringLiteral("confirm is not true.")});
    return function;
}

QList<IpcFunctionInfo> sessionFunctions()
{
    const auto ability = [](const QString& name, const QString& description) {
        return PhosphorIpc::IpcResultField{.name = name, .description = description, .type = QStringLiteral("boolean")};
    };
    IpcFunctionInfo logout{
        .name = QStringLiteral("logout"),
        .timeoutMs = SessionIpcTarget::kAppsMs + 5000,
        .description = QStringLiteral("Ends the session. The apps get the time to save first. The answer comes when "
                                      "they agree, before the session ends. An app can stop the logout. One that has "
                                      "an ID and does not answer in time cannot."),
        .errors = {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Canceled),
                    .description = QStringLiteral("An app stopped the logout. The detail has its ID as app.")},
                   {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::CallFailed),
                    .description = QStringLiteral("The session already ends in another way.")},
                   {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
                    .description = QStringLiteral("The shell shows no surfaces now.")}},
    };
    return {
        {.name = QStringLiteral("status"),
         .lockClass = IpcLockClass::Allowed,
         .timeoutMs = SessionPower::kAnswerMs + 2000,
         .description =
             QStringLiteral("What the computer can do. The system can ask for a password first. There is no event, "
                            "because the system does not tell when an answer changes. Ask before each use."),
         .result = {.type = QStringLiteral("object"),
                    .fields = {ability(QStringLiteral("canSuspend"), QStringLiteral("The computer can sleep.")),
                               ability(QStringLiteral("canHibernate"),
                                       QStringLiteral("The computer can save its memory to the disk and turn off.")),
                               ability(QStringLiteral("canReboot"), QStringLiteral("The computer can start again.")),
                               ability(QStringLiteral("canPowerOff"), QStringLiteral("The computer can turn off."))}},
         .errors = {noLogind()}},
        powerFunction(QStringLiteral("suspend"),
                      QStringLiteral("Lets the computer sleep. The session locks first, unless the settings turn that "
                                     "off.")),
        powerFunction(QStringLiteral("hibernate"),
                      QStringLiteral("Saves the memory to the disk and turns the computer off. The session locks "
                                     "first, unless the settings turn that off.")),
        endFunction(std::move(logout),
                    QStringLiteral("true ends the session and closes its apps. Without it, nothing changes.")),
        endFunction(powerFunction(QStringLiteral("reboot"),
                                  QStringLiteral("Starts the computer again. The apps get the time to save first.")),
                    QStringLiteral("true closes all apps and starts the computer again. Without it, nothing changes.")),
        endFunction(powerFunction(QStringLiteral("powerOff"),
                                  QStringLiteral("Turns the computer off. The apps get the time to save first.")),
                    QStringLiteral("true closes all apps and turns the computer off. Without it, nothing changes.")),
    };
}

void failPower(IpcPendingReply& reply, const SessionPower::Failure& failure, bool isLocked)
{
    using Kind = SessionPower::Failure::Kind;
    const auto fail = [&reply](const char* code, const QString& message, const QJsonObject& detail = {}) {
        reply.fail(QString::fromLatin1(code), message, detail);
    };
    switch (failure.kind) {
    case Kind::NoAnswer:
        fail(PhosphorIpc::ErrorCode::Unavailable, QStringLiteral("logind does not answer."));
        return;
    case Kind::NotSupported:
        fail(PhosphorIpc::ErrorCode::NotSupported, QStringLiteral("The computer cannot do this."));
        return;
    case Kind::Denied:
    case Kind::Refused:
        fail(PhosphorIpc::ErrorCode::CallFailed, failure.text);
        return;
    case Kind::Blocked:
        break;
    }
    QJsonObject detail{{QStringLiteral("app"), failure.app}};
    QString message = failure.app.isEmpty() ? QStringLiteral("An app does not let this happen.")
                                            : QStringLiteral("\"%1\" does not let this happen.").arg(failure.app);
    // The reason can have the name of a file.
    if (!isLocked && !failure.text.isEmpty()) {
        detail.insert(QStringLiteral("reason"), failure.text);
        message += QStringLiteral(" Its reason: %1").arg(failure.text);
    }
    fail(ShellErrorCode::Blocked, message, detail);
}

} // namespace

LockIpcTarget::LockIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(context, QStringLiteral("lock"), lockFunctions(),
                     {{.name = QStringLiteral("lockedChanged"),
                       .description = QStringLiteral("The session locked or unlocked."),
                       .arguments = {{.name = QStringLiteral("state"),
                                      .description = QStringLiteral("locked, as status gives it.")}},
                       .query = QStringLiteral("status")},
                      {.name = QStringLiteral("stateChanged"),
                       .description = QStringLiteral("The lock screen is at another step, or the compositor can lock "
                                                     "the session now, or cannot."),
                       .arguments = {{.name = QStringLiteral("state"),
                                      .description = QStringLiteral("state and supported, as status gives them.")}},
                       .query = QStringLiteral("status")}})
{
    QObject::connect(context.scene, &ShellScene::lockedChanged, this, [this] {
        const QJsonObject state{{QStringLiteral("locked"), this->context().scene->isLocked()}};
        Q_EMIT lockedChanged(state);
        if (router()) {
            router()->broadcastEvent(name(), QStringLiteral("lockedChanged"), {state});
        }
    });
    const auto step = [this] {
        QJsonObject state = status();
        state.remove(QStringLiteral("locked"));
        return state;
    };
    const auto* event = makeEvent(&LockIpcTarget::stateChanged, step, std::function<QJsonObject()>(step));
    QObject::connect(context.scene, &ShellScene::lockStateChanged, event, &QueryEvent::schedule);
}

QJsonObject LockIpcTarget::status() const
{
    const ShellScene& scene = *context().scene;
    return {{QStringLiteral("locked"), scene.isLocked()},
            {QStringLiteral("state"), stateName(scene.lockState())},
            {QStringLiteral("supported"), scene.lockSupported()}};
}

void LockIpcTarget::lock()
{
    const auto done = context().scene->ask("lockSession");
    if (done == false) {
        fail(PhosphorIpc::ErrorCode::NotSupported, QStringLiteral("The compositor cannot lock the session."));
        return;
    }
    expectDone(done);
}

SessionIpcTarget::SessionIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(context, QStringLiteral("session"), sessionFunctions())
{
}

void SessionIpcTarget::status()
{
    context().sessionPower->askAbilities(
        [reply = deferReply()](std::expected<SessionPower::Abilities, SessionPower::Failure> abilities) mutable {
            if (!abilities) {
                failPower(reply, abilities.error(), true);
                return;
            }
            reply.finish(QJsonObject{{QStringLiteral("canSuspend"), abilities->canSuspend},
                                     {QStringLiteral("canHibernate"), abilities->canHibernate},
                                     {QStringLiteral("canReboot"), abilities->canReboot},
                                     {QStringLiteral("canPowerOff"), abilities->canPowerOff}});
        });
}

SessionPower::Answer SessionIpcTarget::powerAnswer()
{
    return [reply = deferReply(), scene = context().scene](std::expected<void, SessionPower::Failure> done) mutable {
        if (done) {
            reply.finish();
        } else {
            failPower(reply, done.error(), scene->isLocked());
        }
    };
}

bool SessionIpcTarget::canAskPassword() const
{
    // The question cannot show over the lock screen.
    return !context().scene->isLocked();
}

bool SessionIpcTarget::confirmed(bool confirm, const QString& what)
{
    if (!confirm) {
        fail(PhosphorIpc::ErrorCode::NotConfirmed,
             QStringLiteral("This %1 and closes all apps. Set confirm to true to do it.").arg(what));
    }
    return confirm;
}

void SessionIpcTarget::suspend()
{
    context().sessionPower->run(SessionPower::Action::Suspend, canAskPassword(), powerAnswer());
}

void SessionIpcTarget::hibernate()
{
    context().sessionPower->run(SessionPower::Action::Hibernate, canAskPassword(), powerAnswer());
}

void SessionIpcTarget::reboot(bool confirm)
{
    if (confirmed(confirm, QStringLiteral("starts the computer again"))) {
        context().sessionEnd->request(SessionEnd::Action::Reboot, canAskPassword(), powerAnswer());
    }
}

void SessionIpcTarget::powerOff(bool confirm)
{
    if (confirmed(confirm, QStringLiteral("turns the computer off"))) {
        context().sessionEnd->request(SessionEnd::Action::PowerOff, canAskPassword(), powerAnswer());
    }
}

void SessionIpcTarget::logout(bool confirm)
{
    if (!confirmed(confirm, QStringLiteral("ends the session")) || sceneMissing()) {
        return;
    }
    context().sessionEnd->request(
        SessionEnd::Action::Logout, false,
        [reply = deferReply()](std::expected<void, SessionPower::Failure> done) mutable {
            if (done) {
                reply.finish();
                return;
            }
            const SessionPower::Failure& failure = done.error();
            if (failure.kind != SessionPower::Failure::Kind::Blocked) {
                reply.fail(QString::fromLatin1(PhosphorIpc::ErrorCode::CallFailed), failure.text);
                return;
            }
            reply.fail(QString::fromLatin1(PhosphorIpc::ErrorCode::Canceled),
                       failure.app.isEmpty() ? QStringLiteral("An app stopped the logout.")
                                             : QStringLiteral("\"%1\" stopped the logout.").arg(failure.app),
                       {{QStringLiteral("app"), failure.app}});
        });
}

} // namespace PhosphorShellApp
