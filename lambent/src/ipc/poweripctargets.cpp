// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/PowerIpcTargets.h"

#include "PowerPolicyController.h"
#include "QuickSettingsController.h"

#include <PhosphorIpc/IpcPendingReply.h>
#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorIpc/IpcRouter.h>

#include <QJsonArray>
#include <QTime>
#include <QTimer>

#include <utility>

namespace PhosphorShellApp {

using PhosphorIpc::IpcArgumentInfo;
using PhosphorIpc::IpcEffect;
using PhosphorIpc::IpcErrorInfo;
using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;
using PhosphorIpc::IpcResultField;
using PhosphorServiceNightLight::NightLight;

namespace {

const QString kTimeFormat = QStringLiteral("HH:mm");

QList<IpcResultField> nightLightFields()
{
    return {
        {.name = QStringLiteral("available"),
         .description = QStringLiteral("The compositor lets the shell change the colors."),
         .type = QStringLiteral("boolean")},
        {.name = QStringLiteral("enabled"), .type = QStringLiteral("boolean")},
        {.name = QStringLiteral("running"),
         .description = QStringLiteral("The screen has warm colors now."),
         .type = QStringLiteral("boolean")},
        {.name = QStringLiteral("paused"), .type = QStringLiteral("boolean")},
        {.name = QStringLiteral("temperature"), .type = QStringLiteral("integer"), .unit = QStringLiteral("K")},
        {.name = QStringLiteral("schedule"),
         .description = QStringLiteral("manual, custom or automatic."),
         .type = QStringLiteral("string")},
        {.name = QStringLiteral("morning"),
         .description = QStringLiteral("The end of the night in the schedule custom, such as 06:00."),
         .type = QStringLiteral("string")},
        {.name = QStringLiteral("evening"),
         .description = QStringLiteral("The start of the night in the schedule custom, such as 18:00."),
         .type = QStringLiteral("string")},
        {.name = QStringLiteral("needsLocation"),
         .description = QStringLiteral("The schedule is automatic, but no location is set."),
         .type = QStringLiteral("boolean")},
    };
}

IpcFunctionInfo nightLightSetter(const QString& name, const QString& description,
                                 const QList<IpcArgumentInfo>& arguments, const QList<IpcErrorInfo>& errors = {})
{
    return {.name = name,
            .lockClass = IpcLockClass::Allowed,
            .description = description,
            .arguments = arguments,
            .result = {.description = QStringLiteral("The new state."), .fields = nightLightFields()},
            .errors =
                QList<IpcErrorInfo>{{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::WriteFailed),
                                     .description = QStringLiteral("The settings were not saved, so nothing changed.")}}
                + errors,
            .effect = IpcEffect::Saved};
}

IpcErrorInfo noColorControl()
{
    return {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
            .description = QStringLiteral("The compositor does not let the shell change the colors.")};
}

QList<IpcFunctionInfo> nightLightFunctions()
{
    const auto time = [](const QString& name, const QString& description) {
        return IpcArgumentInfo{.name = name, .description = description};
    };
    IpcFunctionInfo pause = nightLightSetter(
        QStringLiteral("setPaused"),
        QStringLiteral("Pauses the night light, or continues it. With a schedule, the pause ends at the next change."),
        {{.name = QStringLiteral("paused"), .description = QStringLiteral("true pauses the night light.")}});
    pause.errors = {noColorControl(),
                    {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NotSupported),
                     .description = QStringLiteral("The night light is off, so there is nothing to pause.")}};
    pause.effect = IpcEffect::Temporary;
    return {
        {.name = QStringLiteral("status"),
         .lockClass = IpcLockClass::Allowed,
         .description = QStringLiteral("The state of the night light. It does not tell the location."),
         .result = {.fields = nightLightFields()}},
        nightLightSetter(
            QStringLiteral("setEnabled"), QStringLiteral("Turns the night light on or off."),
            {{.name = QStringLiteral("enabled"), .description = QStringLiteral("true turns the night light on.")}},
            {noColorControl()}),
        nightLightSetter(QStringLiteral("toggle"), QStringLiteral("Turns the night light on, or off."), {},
                         {noColorControl()}),
        pause,
        nightLightSetter(QStringLiteral("setTemperature"), QStringLiteral("Sets how warm the colors of the night are."),
                         {{.name = QStringLiteral("kelvin"),
                           .description = QStringLiteral("The color temperature. A lower one is warmer."),
                           .minimum = QuickSettingsController::kMinTemperature,
                           .maximum = QuickSettingsController::kMaxTemperature,
                           .unit = QStringLiteral("K")}}),
        nightLightSetter(
            QStringLiteral("setSchedule"), QStringLiteral("Sets when the night light runs."),
            {{.name = QStringLiteral("name"),
              .description = QStringLiteral("manual: while it is on. custom: between two times. automatic: from sunset "
                                            "to sunrise."),
              .allowedValues = {QStringLiteral("manual"), QStringLiteral("custom"), QStringLiteral("automatic")}}},
            {{.code = QString::fromLatin1(ShellErrorCode::LocationRequired),
              .description = QStringLiteral("The schedule automatic needs a location. Set it with setLocation.")}}),
        nightLightSetter(QStringLiteral("setTimes"),
                         QStringLiteral("Sets the times of the schedule custom, and chooses it."),
                         {time(QStringLiteral("morning"), QStringLiteral("The end of the night, such as 06:30.")),
                          time(QStringLiteral("evening"), QStringLiteral("The start of the night, such as 21:00."))}),
        nightLightSetter(QStringLiteral("setLocation"),
                         QStringLiteral("Sets the place for the times of sunset and sunrise."),
                         {{.name = QStringLiteral("latitude"),
                           .description = QStringLiteral("The degrees north of the equator."),
                           .minimum = -90,
                           .maximum = 90,
                           .unit = QStringLiteral("deg")},
                          {.name = QStringLiteral("longitude"),
                           .description = QStringLiteral("The degrees east of Greenwich."),
                           .minimum = -180,
                           .maximum = 180,
                           .unit = QStringLiteral("deg")}}),
    };
}

IpcFunctionInfo powerProfileSetter(const QString& name, const QString& description,
                                   const QList<IpcArgumentInfo>& arguments, const QList<IpcErrorInfo>& errors = {})
{
    return {.name = name,
            .lockClass = IpcLockClass::Allowed,
            // The service answers with its own error after kPowerAnswerMs.
            .timeoutMs = QuickSettingsController::kPowerAnswerMs + 2000,
            .description = description,
            .arguments = arguments,
            .result = {.description = QStringLiteral("The new profile."),
                       .type = QStringLiteral("object"),
                       .fields = {{.name = QStringLiteral("profile"), .type = QStringLiteral("string")}}},
            .errors =
                QList<IpcErrorInfo>{{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
                                     .description = QStringLiteral("There is no power profile service, or it refused "
                                                                   "the change or gave no answer.")},
                                    {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Busy),
                                     .description = QStringLiteral("Another change waits for its answer.")}}
                + errors};
}

QList<IpcFunctionInfo> powerProfileFunctions()
{
    return {
        {.name = QStringLiteral("status"),
         .lockClass = IpcLockClass::Allowed,
         .description = QStringLiteral("The power profile of the machine."),
         .result = {.fields = {{.name = QStringLiteral("available"),
                                .description = QStringLiteral("The power profile service is there."),
                                .type = QStringLiteral("boolean")},
                               {.name = QStringLiteral("profile"),
                                .description = QStringLiteral("null: not known."),
                                .type = QStringLiteral("string")},
                               {.name = QStringLiteral("profiles"),
                                .description = QStringLiteral("The profiles that the machine has."),
                                .type = QStringLiteral("array")},
                               {.name = QStringLiteral("degraded"),
                                .description = QStringLiteral("Why the profile performance is slower now, as the "
                                                              "service tells it. null: it is not."),
                                .type = QStringLiteral("string")}}}},
        powerProfileSetter(QStringLiteral("set"), QStringLiteral("Chooses a power profile."),
                           {{.name = QStringLiteral("profile"),
                             .description = QStringLiteral("The profile. A machine can have only some of them."),
                             .allowedValues = {QStringLiteral("power-saver"), QStringLiteral("balanced"),
                                               QStringLiteral("performance")}}},
                           {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NotSupported),
                             .description = QStringLiteral("The machine does not have the profile.")}}),
        powerProfileSetter(QStringLiteral("cycle"),
                           QStringLiteral("Chooses the next power profile, and the first one after the last."), {}),
    };
}

QList<IpcFunctionInfo> batteryFunctions()
{
    const QString unknown = QStringLiteral("null: not known.");
    return {
        {.name = QStringLiteral("status"),
         .lockClass = IpcLockClass::Allowed,
         .description = QStringLiteral("The state of the battery."),
         .result = {.fields = {{.name = QStringLiteral("present"),
                                .description = QStringLiteral("The machine has a battery."),
                                .type = QStringLiteral("boolean")},
                               {.name = QStringLiteral("onBattery"),
                                .description = QStringLiteral("No power supply is connected."),
                                .type = QStringLiteral("boolean")},
                               {.name = QStringLiteral("charging"), .type = QStringLiteral("boolean")},
                               {.name = QStringLiteral("percent"),
                                .description = unknown,
                                .type = QStringLiteral("integer"),
                                .unit = QStringLiteral("%")},
                               {.name = QStringLiteral("secondsToEmpty"),
                                .description = unknown,
                                .type = QStringLiteral("integer"),
                                .unit = QStringLiteral("s")},
                               {.name = QStringLiteral("secondsToFull"),
                                .description = unknown,
                                .type = QStringLiteral("integer"),
                                .unit = QStringLiteral("s")},
                               {.name = QStringLiteral("warning"),
                                .description = QStringLiteral("none, low or critical, as the shell warns the user."),
                                .type = QStringLiteral("string")}}}},
    };
}

} // namespace

StatusIpcTarget::StatusIpcTarget(const ShellIpcContext& context, const QString& name, QList<IpcFunctionInfo> functions,
                                 const QString& eventDescription)
    : ShellIpcTarget(context, name, std::move(functions),
                     {{.name = QStringLiteral("changed"),
                       .description = eventDescription,
                       .arguments = {{.name = QStringLiteral("state"),
                                      .description = QStringLiteral("The new state, as status gives it.")}},
                       .query = QStringLiteral("status")}})
{
}

void StatusIpcTarget::rememberStatus()
{
    m_sent = status();
}

void StatusIpcTarget::scheduleEvent()
{
    if (m_eventScheduled) {
        return;
    }
    m_eventScheduled = true;
    QTimer::singleShot(0, this, [this] {
        m_eventScheduled = false;
        const QJsonObject state = status();
        if (m_sent != state) {
            m_sent = state;
            Q_EMIT changed(state);
            if (router()) {
                router()->broadcastEvent(name(), QStringLiteral("changed"), {state});
            }
        }
    });
}

NightLightIpcTarget::NightLightIpcTarget(const ShellIpcContext& context)
    : StatusIpcTarget(context, QStringLiteral("nightlight"), nightLightFunctions(),
                      QStringLiteral("The night light has another state."))
{
    rememberStatus();
    connect(context.quickSettings, &QuickSettingsController::changed, this, [this] {
        scheduleEvent();
    });
}

QJsonObject NightLightIpcTarget::status() const
{
    const QuickSettingsController& settings = *context().quickSettings;
    return {{QStringLiteral("available"), settings.nightLightAvailable()},
            {QStringLiteral("enabled"), settings.nightLightEnabled()},
            {QStringLiteral("running"), settings.nightLightRunning()},
            {QStringLiteral("paused"), settings.nightLightPaused()},
            {QStringLiteral("temperature"), settings.nightLightTemperature()},
            {QStringLiteral("schedule"), settings.nightLightSchedule()},
            {QStringLiteral("morning"), settings.nightLightMorning()},
            {QStringLiteral("evening"), settings.nightLightEvening()},
            {QStringLiteral("needsLocation"), settings.nightLightNeedsLocation()}};
}

bool NightLightIpcTarget::isMissing()
{
    if (context().quickSettings->nightLightAvailable()) {
        return false;
    }
    fail(PhosphorIpc::ErrorCode::Unavailable,
         QStringLiteral("The compositor does not let the shell change the colors."));
    return true;
}

QJsonObject NightLightIpcTarget::change(const NightLightChange& wanted)
{
    if (const auto done = context().quickSettings->changeNightLight(wanted); !done) {
        const bool isWrite = done.error() == NightLightError::NotSaved || done.error() == NightLightError::FaultyFile;
        fail(isWrite ? PhosphorIpc::ErrorCode::WriteFailed : PhosphorIpc::ErrorCode::InvalidArg,
             QuickSettingsController::errorText(done.error()));
        return {};
    }
    return status();
}

QJsonObject NightLightIpcTarget::setEnabled(bool enabled)
{
    // Off works everywhere: the setting can come from another compositor.
    if (enabled && isMissing()) {
        return {};
    }
    return change({.enabled = enabled});
}

QJsonObject NightLightIpcTarget::toggle()
{
    return setEnabled(!context().quickSettings->nightLightEnabled());
}

QJsonObject NightLightIpcTarget::setPaused(bool paused)
{
    if (paused && isMissing()) {
        return {};
    }
    if (!context().quickSettings->setNightLightPaused(paused)) {
        fail(PhosphorIpc::ErrorCode::NotSupported,
             QStringLiteral("The night light is off, so there is nothing to pause."));
        return {};
    }
    return status();
}

QJsonObject NightLightIpcTarget::setTemperature(int kelvin)
{
    if (!acceptArgument(QLatin1StringView("setTemperature"), QLatin1StringView("kelvin"), kelvin)) {
        return {};
    }
    return change({.temperature = kelvin});
}

QJsonObject NightLightIpcTarget::setSchedule(const QString& name)
{
    if (!acceptArgument(QLatin1StringView("setSchedule"), QLatin1StringView("name"), name)) {
        return {};
    }
    const auto mode = QuickSettingsController::scheduleMode(name);
    if (mode == NightLight::Mode::Location && !context().quickSettings->nightLightHasLocation()) {
        fail(ShellErrorCode::LocationRequired,
             QStringLiteral("The schedule automatic needs a location. Set it with nightlight.setLocation."));
        return {};
    }
    return change({.mode = mode});
}

QJsonObject NightLightIpcTarget::setTimes(const QString& morning, const QString& evening)
{
    const NightLightChange::Times times{.morning = QTime::fromString(morning, kTimeFormat),
                                        .evening = QTime::fromString(evening, kTimeFormat)};
    const QString form = QStringLiteral("The time must have the form 21:30.");
    if (!times.morning.isValid()) {
        refuseArgument(QStringLiteral("morning"), form);
        return {};
    }
    if (!times.evening.isValid()) {
        refuseArgument(QStringLiteral("evening"), form);
        return {};
    }
    if (times.morning == times.evening) {
        refuseArgument(QStringLiteral("evening"), QStringLiteral("The two times must be different."));
        return {};
    }
    return change({.mode = NightLight::Mode::Hours, .times = times});
}

QJsonObject NightLightIpcTarget::setLocation(double latitude, double longitude)
{
    if (!acceptArgument(QLatin1StringView("setLocation"), QLatin1StringView("latitude"), latitude)
        || !acceptArgument(QLatin1StringView("setLocation"), QLatin1StringView("longitude"), longitude)) {
        return {};
    }
    return change({.location = NightLightChange::Location{.latitude = latitude, .longitude = longitude}});
}

PowerProfileIpcTarget::PowerProfileIpcTarget(const ShellIpcContext& context)
    : StatusIpcTarget(context, QStringLiteral("powerprofile"), powerProfileFunctions(),
                      QStringLiteral("The power profile, or the list of them, is another one."))
{
    rememberStatus();
    connect(context.quickSettings, &QuickSettingsController::changed, this, [this] {
        scheduleEvent();
    });
}

QJsonObject PowerProfileIpcTarget::status() const
{
    const auto text = [](const QString& value) {
        return value.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(value);
    };
    const QuickSettingsController& settings = *context().quickSettings;
    return {{QStringLiteral("available"), settings.powerAvailable()},
            {QStringLiteral("profile"), text(settings.powerProfile())},
            {QStringLiteral("profiles"), QJsonArray::fromStringList(settings.powerProfiles())},
            {QStringLiteral("degraded"), text(settings.performanceDegraded())}};
}

void PowerProfileIpcTarget::set(const QString& profile)
{
    if (!acceptArgument(QLatin1StringView("set"), QLatin1StringView("profile"), profile)) {
        return;
    }
    context().quickSettings->requestPowerProfile(
        profile, [reply = deferReply(), profile](std::expected<void, PowerProfileError> done) mutable {
            if (done) {
                reply.finish(QJsonObject{{QStringLiteral("profile"), profile}});
                return;
            }
            const QString unavailable = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable);
            switch (done.error()) {
            case PowerProfileError::Unavailable:
                reply.fail(unavailable, QStringLiteral("There is no power profile service."));
                return;
            case PowerProfileError::NoProfile:
                reply.fail(QString::fromLatin1(PhosphorIpc::ErrorCode::NotSupported),
                           QStringLiteral("The machine does not have the profile \"%1\".").arg(profile));
                return;
            case PowerProfileError::Busy:
                reply.fail(QString::fromLatin1(PhosphorIpc::ErrorCode::Busy),
                           QStringLiteral("Another change of the power profile waits for its answer."));
                return;
            case PowerProfileError::Refused:
                reply.fail(unavailable,
                           QStringLiteral("The power profile service refused the change, or gave no answer."));
                return;
            }
        });
}

void PowerProfileIpcTarget::cycle()
{
    const QStringList profiles = context().quickSettings->powerProfiles();
    if (profiles.isEmpty()) {
        fail(PhosphorIpc::ErrorCode::Unavailable, QStringLiteral("There is no power profile service."));
        return;
    }
    // An unknown profile has the index -1, so the first one follows it.
    set(profiles.at((profiles.indexOf(context().quickSettings->powerProfile()) + 1) % profiles.size()));
}

BatteryIpcTarget::BatteryIpcTarget(const ShellIpcContext& context)
    : StatusIpcTarget(context, QStringLiteral("battery"), batteryFunctions(),
                      QStringLiteral("The battery has another state."))
{
    rememberStatus();
    connect(context.power, &PowerPolicyController::batteryStateChanged, this, [this] {
        scheduleEvent();
    });
}

QJsonObject BatteryIpcTarget::status() const
{
    const PowerPolicyController& power = *context().power;
    const auto battery = power.batterySnapshot();
    const auto known = [](bool isKnown, int value) {
        return isKnown ? QJsonValue(value) : QJsonValue(QJsonValue::Null);
    };
    const bool hasPercent = battery.hasBattery && battery.percentage >= 0 && battery.percentage <= 100;
    return {{QStringLiteral("present"), battery.hasBattery},
            {QStringLiteral("onBattery"), battery.onBattery},
            {QStringLiteral("charging"), battery.charging},
            {QStringLiteral("percent"), known(hasPercent, hasPercent ? qRound(battery.percentage) : 0)},
            {QStringLiteral("secondsToEmpty"), known(battery.secondsToEmpty > 0, battery.secondsToEmpty)},
            {QStringLiteral("secondsToFull"), known(battery.secondsToFull > 0, battery.secondsToFull)},
            {QStringLiteral("warning"),
             power.isCriticalWarningSent()  ? QStringLiteral("critical")
                 : power.isLowWarningSent() ? QStringLiteral("low")
                                            : QStringLiteral("none")}};
}

} // namespace PhosphorShellApp
