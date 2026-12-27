// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/RadiosIpcTarget.h"

#include <PhosphorIpc/IpcPendingReply.h>
#include <PhosphorIpc/IpcProtocol.h>

#include <utility>

namespace PhosphorShellApp {

using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;
using PhosphorIpc::IpcResultField;

namespace {

QList<IpcResultField> radioFields()
{
    const QString boolean = QStringLiteral("boolean");
    QList<IpcResultField> fields{{.name = QStringLiteral("airplaneMode"), .type = boolean}};
    const auto add = [&fields, &boolean](const QString& radio, const QString& available) {
        fields.append({.name = radio, .type = QStringLiteral("object")});
        fields.append({.name = radio + QStringLiteral(".available"), .description = available, .type = boolean});
        fields.append({.name = radio + QStringLiteral(".enabled"), .type = boolean});
    };
    add(QStringLiteral("wifi"), QStringLiteral("The computer has Wi-Fi."));
    add(QStringLiteral("bluetooth"), QStringLiteral("The computer has Bluetooth."));
    add(QStringLiteral("wwan"), QStringLiteral("The computer has a modem for mobile data."));
    fields.append({.name = QStringLiteral("restoreAvailable"),
                   .description = QStringLiteral("restore can set the radios as they were before airplane mode."),
                   .type = boolean});
    return fields;
}

IpcFunctionInfo radioSetter(const QString& name, const QString& description, const QString& enabled)
{
    IpcFunctionInfo info{
        .name = name,
        .lockClass = IpcLockClass::Refused,
        // The controller answers with its own error after kAnswerMs.
        .timeoutMs = AirplaneController::kAnswerMs + 2000,
        .description = description
            + QStringLiteral(" This can end a remote session, or disconnect a Bluetooth keyboard or mouse."),
        .result = {.description = QStringLiteral("The state before and after the change, as status gives it."),
                   .type = QStringLiteral("object"),
                   .fields = {{.name = QStringLiteral("previous"), .type = QStringLiteral("object")},
                              {.name = QStringLiteral("state"), .type = QStringLiteral("object")}}},
        .errors = {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
                    .description = QStringLiteral("The computer has no such radio, its service does not run, or a "
                                                  "switch of the computer turns the radio off.")},
                   {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Busy),
                    .description = QStringLiteral("Another change of the radios waits for its answer.")},
                   {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::CallFailed),
                    .description =
                        QStringLiteral("A service refused the change or did not confirm it in 10 seconds, or another "
                                       "radio came on during airplane mode. Some radios can have changed.")}}};
    if (!enabled.isEmpty()) {
        info.arguments = {{.name = QStringLiteral("enabled"), .description = enabled}};
    }
    return info;
}

QList<IpcFunctionInfo> radioFunctions()
{
    IpcFunctionInfo restore = radioSetter(
        QStringLiteral("restore"),
        QStringLiteral("Sets each radio as it was before airplane mode, also after a change that failed."), QString());
    restore.errors.append({.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NotSupported),
                           .description = QStringLiteral("There is no earlier state to go back to.")});
    return {
        {.name = QStringLiteral("status"),
         .lockClass = IpcLockClass::Allowed,
         .description = QStringLiteral("The state of the radios."),
         .result = {.fields = radioFields()}},
        radioSetter(QStringLiteral("setAirplaneMode"),
                    QStringLiteral("Turns every radio off, or sets each one as it was before."),
                    QStringLiteral("true turns the radios off.")),
        radioSetter(
            QStringLiteral("setWifi"),
            QStringLiteral("Turns Wi-Fi on or off. Wi-Fi on ends airplane mode, and the other radios stay off."),
            QStringLiteral("true turns Wi-Fi on.")),
        radioSetter(QStringLiteral("setBluetooth"),
                    QStringLiteral("Turns Bluetooth on or off. Airplane mode stays on when Bluetooth goes on."),
                    QStringLiteral("true turns Bluetooth on.")),
        radioSetter(
            QStringLiteral("setWwan"),
            QStringLiteral(
                "Turns mobile data on or off. Mobile data on ends airplane mode, and the other radios stay off."),
            QStringLiteral("true turns mobile data on.")),
        restore,
    };
}

} // namespace

RadiosIpcTarget::RadiosIpcTarget(const ShellIpcContext& context)
    : StatusIpcTarget(context, QStringLiteral("radios"), radioFunctions(),
                      QStringLiteral("A radio or airplane mode has another state."))
{
    rememberStatus();
    connect(context.airplane, &AirplaneController::changed, this, [this] {
        scheduleEvent();
    });
}

QJsonObject RadiosIpcTarget::status() const
{
    const AirplaneController& radios = *context().airplane;
    const auto radio = [](bool available, bool enabled) {
        return QJsonObject{{QStringLiteral("available"), available}, {QStringLiteral("enabled"), available && enabled}};
    };
    return {{QStringLiteral("airplaneMode"), radios.enabled()},
            {QStringLiteral("wifi"), radio(radios.wifiAvailable(), radios.wifiEnabled())},
            {QStringLiteral("bluetooth"), radio(radios.bluetoothAvailable(), radios.bluetoothEnabled())},
            {QStringLiteral("wwan"), radio(radios.wwanAvailable(), radios.wwanEnabled())},
            {QStringLiteral("restoreAvailable"), radios.canRestore()}};
}

RadioDone RadiosIpcTarget::answer(const QString& radio)
{
    return [this, radio, reply = deferReply(), previous = status()](std::expected<void, RadioError> done) mutable {
        if (done) {
            reply.finish(QJsonObject{{QStringLiteral("previous"), previous}, {QStringLiteral("state"), status()}});
            return;
        }
        switch (done.error()) {
        case RadioError::Unavailable:
            reply.fail(QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
                       QStringLiteral("There is no %1, or its service does not run.").arg(radio));
            return;
        case RadioError::HardwareBlocked:
            reply.fail(QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
                       QStringLiteral("A switch of the computer turns %1 off.").arg(radio));
            return;
        case RadioError::Busy:
            reply.fail(QString::fromLatin1(PhosphorIpc::ErrorCode::Busy),
                       QStringLiteral("Another change of the radios waits for its answer."));
            return;
        case RadioError::NothingToRestore:
            reply.fail(QString::fromLatin1(PhosphorIpc::ErrorCode::NotSupported),
                       QStringLiteral("There is no earlier state of the radios to go back to."));
            return;
        case RadioError::Failed:
            reply.fail(
                QString::fromLatin1(PhosphorIpc::ErrorCode::CallFailed),
                QStringLiteral("A service refused the change or did not confirm it, or another radio came on. Some "
                               "radios can have changed. radios.status prints their state."));
            return;
        }
    };
}

void RadiosIpcTarget::setAirplaneMode(bool enabled)
{
    context().airplane->requestAirplaneMode(enabled, answer(QStringLiteral("radio")));
}

void RadiosIpcTarget::setWifi(bool enabled)
{
    context().airplane->requestWifi(enabled, answer(QStringLiteral("Wi-Fi")));
}

void RadiosIpcTarget::setBluetooth(bool enabled)
{
    context().airplane->requestBluetooth(enabled, answer(QStringLiteral("Bluetooth")));
}

void RadiosIpcTarget::setWwan(bool enabled)
{
    context().airplane->requestWwan(enabled, answer(QStringLiteral("mobile data")));
}

void RadiosIpcTarget::restore()
{
    context().airplane->requestRestore(answer(QStringLiteral("radio")));
}

} // namespace PhosphorShellApp
