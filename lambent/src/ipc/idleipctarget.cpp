// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/IdleIpcTarget.h"

#include "IdleController.h"
#include "IdleHolds.h"
#include "KeepAwakeController.h"
#include "PhosphorLiveController.h"

#include <PhosphorIpc/IpcPendingReply.h>
#include <PhosphorIpc/IpcProtocol.h>

#include <QFileInfo>
#include <QJsonArray>

#include <algorithm>
#include <chrono>
#include <utility>

namespace PhosphorShellApp {

using PhosphorIpc::IpcEffect;
using PhosphorIpc::IpcErrorInfo;
using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;

namespace {

/// How long a reason can be.
constexpr qsizetype kMaxReason = 256;

QString programOf(qint64 pid)
{
    return pid > 0 ? QFileInfo(QFileInfo(QStringLiteral("/proc/%1/exe").arg(pid)).symLinkTarget()).fileName()
                   : QString();
}

IpcErrorInfo notHeld()
{
    return {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
            .description = QStringLiteral("Phosphor refused the hold or did not answer, or there are too many holds.")};
}

QString kindOf(IdleHolds::Source source)
{
    switch (source) {
    case IdleHolds::Source::Command:
        return QStringLiteral("command");
    case IdleHolds::Source::Portal:
        return QStringLiteral("portal");
    case IdleHolds::Source::KeepAwake:
        return QStringLiteral("keepAwake");
    }
    Q_UNREACHABLE_RETURN({});
}

QList<IpcFunctionInfo> idleFunctions()
{
    const QString boolean = QStringLiteral("boolean");
    const QString text = QStringLiteral("string");
    return {
        {.name = QStringLiteral("status"),
         .lockClass = IpcLockClass::Reduced,
         .description = QStringLiteral("The state of the idle time."),
         .result =
             {.fields =
                  {{.name = QStringLiteral("idle"),
                    .description = QStringLiteral("The first idle time ended, with no input since."),
                    .type = boolean},
                   {.name = QStringLiteral("stage"),
                    .description = QStringLiteral(
                        "The last step of the shell: dim, lock, dpms or suspend. Empty: there was none, or the "
                        "compositor owns the idle times."),
                    .type = text},
                   {.name = QStringLiteral("inhibited"),
                    .description = QStringLiteral("Something stops the idle time. With the owner compositor, it can "
                                                  "be a window or an app that inhibitors does not have. phosphorctl "
                                                  "call session.inhibitors gives all of them."),
                    .type = boolean},
                   {.name = QStringLiteral("keepAwake"),
                    .description =
                        QStringLiteral("Keep awake of the user, with enabled and until. until is the end in UTC, as "
                                       "ISO 8601, or null when it is off or has no end."),
                    .type = QStringLiteral("object")},
                   {.name = QStringLiteral("inhibitors"),
                    .description = QStringLiteral("The holds of the shell, each with id, app, kind and reason. kind "
                                                  "is command for idle.inhibit, keepAwake for keep awake of the user, "
                                                  "or portal for an app."),
                    .type = QStringLiteral("array")},
                   {.name = QStringLiteral("inhibitors.reason"),
                    .description = QStringLiteral("Why the session must stay awake."),
                    .type = text,
                    .isPrivate = true},
                   {.name = QStringLiteral("timeouts"),
                    .description =
                        QStringLiteral("The idle times in seconds, as dim, lock, dpms and suspend. 0: never."),
                    .type = QStringLiteral("object")},
                   {.name = QStringLiteral("owner"),
                    .description = QStringLiteral("Who has the idle times: compositor or shell."),
                    .type = text}}}},
        {.name = QStringLiteral("inhibit"),
         .lockClass = IpcLockClass::Allowed,
         .timeoutMs = IdleHolds::kAnswerMs + 2000,
         .description =
             QStringLiteral("Keeps the session awake: it does not lock, turn the monitors off or sleep by itself. The "
                            "hold ends with idle.release, after its time, or with the shell."),
         .arguments = {{.name = QStringLiteral("reason"),
                        .description = QStringLiteral(
                            "Why the session must stay awake, for idle.status. The first 256 characters count.")},
                       {.name = QStringLiteral("minutes"),
                        .description = QStringLiteral("The hold ends after this time. 0: no limit."),
                        .defaultValue = 0,
                        .minimum = 0,
                        .maximum = IdleIpcTarget::kMaxMinutes,
                        .unit = QStringLiteral("min")}},
         .result = {.type = QStringLiteral("object"),
                    .fields = {{.name = QStringLiteral("id"),
                                .description = QStringLiteral("The ID for idle.release."),
                                .type = text}}},
         .errors = {notHeld()},
         .effect = IpcEffect::Temporary},
        {.name = QStringLiteral("release"),
         .lockClass = IpcLockClass::Allowed,
         .description = QStringLiteral("Ends one hold of a command. The other holds stay. An app ends its own holds."),
         .arguments = {{.name = QStringLiteral("id"), .description = QStringLiteral("The ID that idle.inhibit gave.")}},
         .errors = {{.code = QString::fromLatin1(ShellErrorCode::NoIdleHold),
                     .description = QStringLiteral("There is no such hold, or it ended.")}},
         .effect = IpcEffect::Temporary},
        {.name = QStringLiteral("setKeepAwake"),
         .lockClass = IpcLockClass::Allowed,
         .timeoutMs = IdleHolds::kAnswerMs + 2000,
         .description =
             QStringLiteral("Turns keep awake of the user on or off. While it is on, the session does not lock, turn "
                            "the monitors off or sleep by itself. It ends with the shell. The holds of idle.inhibit "
                            "do not change."),
         .arguments = {{.name = QStringLiteral("enabled"), .description = QStringLiteral("true turns it on.")},
                       {.name = QStringLiteral("minutes"),
                        .description = QStringLiteral("It ends by itself after this time. 0 is no end."),
                        .defaultValue = 0,
                        .minimum = 0,
                        .maximum = KeepAwakeController::kMaxMinutes,
                        .unit = QStringLiteral("min")}},
         .result = {.description = QStringLiteral("The new state."),
                    .type = QStringLiteral("object"),
                    .fields = {{.name = QStringLiteral("enabled"), .type = boolean},
                               {.name = QStringLiteral("until"),
                                .description =
                                    QStringLiteral("The end in UTC, as ISO 8601. null when it is off or has no end."),
                                .type = text}}},
         .errors = {notHeld()},
         .effect = IpcEffect::Temporary},
        {.name = QStringLiteral("toggleInhibit"),
         .lockClass = IpcLockClass::Allowed,
         .timeoutMs = IdleHolds::kAnswerMs + 2000,
         .description =
             QStringLiteral("Turns keep awake of the user off, or on with no end. It is for a key, and it changes "
                            "the same state as idle.setKeepAwake."),
         .result = {.type = QStringLiteral("object"),
                    .fields = {{.name = QStringLiteral("inhibited"),
                                .description = QStringLiteral(
                                    "Keep awake is on. A hold of idle.inhibit can be on when it is off."),
                                .type = boolean}}},
         .errors = {notHeld()},
         .effect = IpcEffect::Temporary},
    };
}

} // namespace

IdleIpcTarget::IdleIpcTarget(const ShellIpcContext& context)
    : StatusIpcTarget(
          context, QStringLiteral("idle"), idleFunctions(),
          QStringLiteral("The session became idle or active, or another hold counts. It also comes after an "
                         "unlock, when status left out the reasons."),
          QStringLiteral("idle, stage, inhibited and keepAwake, as status gives them, and inhibitorCount, "
                         "the number of the inhibitors."))
{
    QObject::connect(context.idle, &IdleController::idleChanged, this, &IdleIpcTarget::scheduleEvent);
    QObject::connect(context.idle, &IdleController::inhibitedChanged, this, &IdleIpcTarget::scheduleEvent);
    QObject::connect(context.idle, &IdleController::compositorOwnsIdleChanged, this, &IdleIpcTarget::scheduleEvent);
    QObject::connect(context.idle, &IdleController::timeoutsChanged, this, &IdleIpcTarget::scheduleEvent);
    QObject::connect(context.idleHolds, &IdleHolds::changed, this, &IdleIpcTarget::scheduleEvent);
    QObject::connect(context.keepAwake, &KeepAwakeController::changed, this, &IdleIpcTarget::scheduleEvent);
    QObject::connect(context.compositor, &PhosphorLiveController::idleStateChanged, this,
                     &IdleIpcTarget::scheduleEvent);
    rememberStatus();
}

QJsonObject IdleIpcTarget::keepAwakeState() const
{
    const KeepAwakeController& keepAwake = *context().keepAwake;
    return {{QStringLiteral("enabled"), keepAwake.isOn()}, {QStringLiteral("until"), utcOrNull(keepAwake.until())}};
}

QJsonObject IdleIpcTarget::eventState() const
{
    const IdleController& idle = *context().idle;
    const bool ofCompositor = idle.isIdleOfCompositor();
    const PhosphorLiveController::IdleState& phosphor = context().compositor->idleState();
    return {{QStringLiteral("idle"), ofCompositor ? phosphor.idle : idle.isIdle()},
            {QStringLiteral("stage"), ofCompositor ? QString() : idle.currentStageName()},
            {QStringLiteral("inhibited"), idle.isInhibited() || (ofCompositor && phosphor.inhibited)},
            {QStringLiteral("keepAwake"), keepAwakeState()},
            {QStringLiteral("inhibitorCount"), int(context().idleHolds->holds().size())}};
}

QJsonObject IdleIpcTarget::status() const
{
    const bool hasReasons = !isReduced();
    QJsonArray inhibitors;
    for (const IdleHolds::Hold& hold : context().idleHolds->holds()) {
        QJsonObject entry{{QStringLiteral("id"), hold.id},
                          {QStringLiteral("app"), hold.app},
                          {QStringLiteral("kind"), kindOf(hold.source)}};
        if (hasReasons) {
            entry.insert(QStringLiteral("reason"), hold.reason);
        } else {
            rememberLeftOut();
        }
        inhibitors.append(entry);
    }
    const IdleController& idle = *context().idle;
    const PhosphorLiveController& compositor = *context().compositor;
    const bool ofCompositor = idle.isIdleOfCompositor();
    QJsonObject state = eventState();
    state.remove(QStringLiteral("inhibitorCount"));
    state.insert(QStringLiteral("inhibitors"), inhibitors);
    state.insert(QStringLiteral("timeouts"),
                 QJsonObject{
                     {QStringLiteral("dim"), idle.effectiveDimTimeoutSec()},
                     {QStringLiteral("lock"),
                      ofCompositor ? compositor.compositorIdleLockTimeoutSec() : idle.effectiveLockTimeoutSec()},
                     {QStringLiteral("dpms"),
                      ofCompositor ? compositor.compositorIdleDpmsTimeoutSec() : idle.effectiveDpmsTimeoutSec()},
                     {QStringLiteral("suspend"), idle.effectiveSuspendTimeoutSec()},
                 });
    state.insert(QStringLiteral("owner"), ofCompositor ? QStringLiteral("compositor") : QStringLiteral("shell"));
    return state;
}

void IdleIpcTarget::inhibit(const QString& reason, int minutes)
{
    const QString text = reason.trimmed();
    if (text.isEmpty()) {
        refuseArgument(QStringLiteral("reason"), QStringLiteral("The reason is empty."));
        return;
    }
    if (!acceptArgument(QLatin1StringView("inhibit"), QLatin1StringView("minutes"), minutes)) {
        return;
    }
    const IdleHolds::Request request{.app = programOf(connectionPid()),
                                     .reason = text.left(kMaxReason),
                                     .duration = std::chrono::minutes(minutes)};
    context().idleHolds->add(request, [reply = deferReply()](std::expected<QString, QString> id) mutable {
        if (id) {
            reply.finish(QJsonObject{{QStringLiteral("id"), *id}});
        } else {
            reply.fail(QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable), id.error());
        }
    });
}

void IdleIpcTarget::setKeepAwake(bool enabled, int minutes)
{
    const QLatin1StringView argument("minutes");
    if (!acceptArgument(QLatin1StringView("setKeepAwake"), argument, minutes)) {
        return;
    }
    if (!enabled && minutes > 0) {
        refuseArgument(argument, QStringLiteral("minutes is only for enabled=true."));
        return;
    }
    KeepAwakeController& keepAwake = *context().keepAwake;
    auto reply = deferReply();
    if (!enabled) {
        keepAwake.turnOff();
        reply.finish(keepAwakeState());
        return;
    }
    keepAwake.turnOnFor(
        minutes, [this, reply = std::move(reply)](const std::expected<void, KeepAwakeController::Error>& done) mutable {
            if (done) {
                reply.finish(keepAwakeState());
            } else {
                reply.fail(QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable), done.error().text);
            }
        });
}

void IdleIpcTarget::toggleInhibit()
{
    const auto state = [](bool on) {
        return QJsonObject{{QStringLiteral("inhibited"), on}};
    };
    KeepAwakeController& keepAwake = *context().keepAwake;
    auto reply = deferReply();
    if (keepAwake.isOn() || keepAwake.isStarting()) {
        keepAwake.turnOff();
        reply.finish(state(false));
        return;
    }
    keepAwake.turnOnFor(
        0, [reply = std::move(reply), state](const std::expected<void, KeepAwakeController::Error>& done) mutable {
            if (done) {
                reply.finish(state(true));
            } else {
                reply.fail(QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable), done.error().text);
            }
        });
}

void IdleIpcTarget::release(const QString& id)
{
    const QList<IdleHolds::Hold> holds = context().idleHolds->holds();
    const auto hold = std::ranges::find(holds, id, &IdleHolds::Hold::id);
    if (hold == holds.cend() || hold->source != IdleHolds::Source::Command) {
        fail(ShellErrorCode::NoIdleHold, QStringLiteral("There is no hold \"%1\" of a command.").arg(id));
        return;
    }
    (void)context().idleHolds->release(id);
}

} // namespace PhosphorShellApp
