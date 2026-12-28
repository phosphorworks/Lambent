// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/BrightnessIpcTarget.h"

#include "OsdController.h"

#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorServiceBrightness/BrightnessDevice.h>
#include <PhosphorServiceBrightness/BrightnessHost.h>

#include <QTimer>

#include <algorithm>
#include <cstdlib>

namespace PhosphorShellApp {

using PhosphorIpc::IpcArgumentInfo;
using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;
using PhosphorServiceBrightness::BrightnessDevice;
using PhosphorServiceBrightness::BrightnessHost;

namespace {

bool isKeyboard(const BrightnessDevice* device)
{
    return device->kind() == BrightnessDevice::Keyboard;
}

// The same rounding as the display that follows the keyboard (OsdTriggers.qml).
int brightnessPercent(const BrightnessDevice* device, int value)
{
    return qRound(100.0 * value / std::max(1, device->maxBrightness()));
}

// Only 0 percent is dark. A light with few steps would round 1 percent to 0.
int brightnessValue(const BrightnessDevice* device, int percent)
{
    return percent <= 0 ? 0 : std::max(1, qRound(percent * device->maxBrightness() / 100.0));
}

IpcFunctionInfo brightnessSetter(const QString& name, const QString& description, const IpcArgumentInfo& argument)
{
    return {.name = name,
            .lockClass = IpcLockClass::Allowed,
            .description = description,
            .arguments = {argument,
                          {.name = QStringLiteral("device"),
                           .description =
                               QStringLiteral("The ID of a device. An empty text is the first built-in display."),
                           .defaultValue = QString()},
                          {.name = QStringLiteral("showOsd"),
                           .description =
                               QStringLiteral("Also shows the new state for a short time, when no panel is open."),
                           .defaultValue = true}},
            .result = {.description = QStringLiteral("The new state of the device."),
                       .fields = {{.name = QStringLiteral("device"), .type = QStringLiteral("string")},
                                  {.name = QStringLiteral("percent"),
                                   .type = QStringLiteral("integer"),
                                   .unit = QStringLiteral("%")}}},
            .errors = {{.code = QString::fromLatin1(ShellErrorCode::NoDevice),
                        .description = QStringLiteral("No device has the ID, or there is no built-in display.")},
                       {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
                        .description = QStringLiteral("The system does not let the shell change the light.")}}};
}

QList<IpcFunctionInfo> brightnessFunctions()
{
    return {
        {.name = QStringLiteral("list"),
         .lockClass = IpcLockClass::Allowed,
         .description =
             QStringLiteral("Every built-in display and keyboard with a light. The shell finds them when it starts, so "
                            "no event tells another device."),
         .result = {.fields = {{.name = QStringLiteral("device"), .type = QStringLiteral("string")},
                               {.name = QStringLiteral("kind"),
                                .description = QStringLiteral("display or keyboard."),
                                .type = QStringLiteral("string")},
                               {.name = QStringLiteral("percent"),
                                .type = QStringLiteral("integer"),
                                .unit = QStringLiteral("%")}}}},
        brightnessSetter(QStringLiteral("set"), QStringLiteral("Sets the light. 0 makes a display dark."),
                         {.name = QStringLiteral("percent"),
                          .description = QStringLiteral("The brightness."),
                          .minimum = 0,
                          .maximum = 100,
                          .unit = QStringLiteral("%")}),
        brightnessSetter(
            QStringLiteral("change"), QStringLiteral("Changes the light by a step."),
            {.name = QStringLiteral("delta"),
             .description = QStringLiteral("The step. A display stops at 1 and 100, and a keyboard at 0 and 100."),
             .minimum = -100,
             .maximum = 100,
             .unit = QStringLiteral("%")}),
    };
}

} // namespace

BrightnessIpcTarget::BrightnessIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(
          context, QStringLiteral("brightness"), brightnessFunctions(),
          {{.name = QStringLiteral("changed"),
            .description = QStringLiteral("The light of a device has another brightness."),
            .arguments = {{.name = QStringLiteral("state"), .description = QStringLiteral("device and percent.")}},
            .query = QStringLiteral("list")}})
{
    if (BrightnessHost* host = context.brightness) {
        connect(host, &BrightnessHost::deviceAdded, this, &BrightnessIpcTarget::watch);
        connect(host, &BrightnessHost::deviceRemoved, this, [this](const BrightnessDevice* device) {
            m_requests.remove(device->id());
            m_sent.remove(device->id());
        });
        const auto present = devices();
        for (BrightnessDevice* device : present) {
            watch(device);
        }
    }
}

QList<BrightnessDevice*> BrightnessIpcTarget::devices() const
{
    QList<BrightnessDevice*> result = context().brightness ? context().brightness->devices() : QList<Device*>();
    result.removeIf([](const BrightnessDevice* device) {
        return !device || device->maxBrightness() <= 0;
    });
    return result;
}

BrightnessDevice* BrightnessIpcTarget::find(const QString& id)
{
    const auto all = devices();
    const auto found = std::ranges::find_if(all, [&id](const BrightnessDevice* device) {
        return id.isEmpty() ? device->kind() == BrightnessDevice::Display : device->id() == id;
    });
    if (found != all.cend()) {
        read(*found);
        return *found;
    }
    fail(ShellErrorCode::NoDevice,
         id.isEmpty() ? QStringLiteral("There is no built-in display with a light.")
                      : QStringLiteral("No device has the ID \"%1\".").arg(id),
         id.isEmpty()
             ? QJsonObject()
             : QJsonObject{{QString::fromLatin1(PhosphorIpc::ErrorDetail::Argument), QStringLiteral("device")}});
    return nullptr;
}

void BrightnessIpcTarget::read(BrightnessDevice* device) const
{
    // A read must not show a change that was made before it.
    context().osd->setReading(true);
    device->refresh();
    context().osd->setReading(false);
}

int BrightnessIpcTarget::valueOf(const BrightnessDevice* device) const
{
    return m_requests.value(device->id()).latest(device->brightness());
}

QJsonArray BrightnessIpcTarget::list() const
{
    QJsonArray result;
    const auto all = devices();
    for (BrightnessDevice* device : all) {
        read(device);
        result.append(QJsonObject{
            {QStringLiteral("device"), device->id()},
            {QStringLiteral("kind"), isKeyboard(device) ? QStringLiteral("keyboard") : QStringLiteral("display")},
            {QStringLiteral("percent"), brightnessPercent(device, valueOf(device))}});
    }
    return result;
}

QJsonObject BrightnessIpcTarget::set(int percent, const QString& device, bool showOsd)
{
    if (!acceptArgument(QLatin1StringView("set"), QLatin1StringView("percent"), percent)) {
        return {};
    }
    BrightnessDevice* target = find(device);
    return target ? write(target, brightnessValue(target, percent), showOsd) : QJsonObject();
}

QJsonObject BrightnessIpcTarget::change(int delta, const QString& device, bool showOsd)
{
    if (!acceptArgument(QLatin1StringView("change"), QLatin1StringView("delta"), delta)) {
        return {};
    }
    BrightnessDevice* target = find(device);
    if (!target) {
        return {};
    }
    const int now = valueOf(target);
    // A light with few steps moves by one step at least. A key must not make a
    // display dark, and a step down must not make a dark one light.
    const int step = delta == 0 ? 0 : brightnessValue(target, std::abs(delta));
    const int lowest = isKeyboard(target) ? 0 : std::min(now, brightnessValue(target, 1));
    return write(target, std::clamp(delta < 0 ? now - step : now + step, lowest, target->maxBrightness()), showOsd);
}

QJsonObject BrightnessIpcTarget::write(BrightnessDevice* device, int value, bool showOsd)
{
    const QString id = device->id();
    const QString kind = isKeyboard(device) ? QStringLiteral("keyboard") : QStringLiteral("brightness");
    const int percent = brightnessPercent(device, value);
    if (value != valueOf(device)) {
        const quint64 ticket = ++m_ticket;
        m_requests[id].add(value, device->brightness(), ticket);
        // The shell also shows each change that the keyboard tells.
        if (isKeyboard(device)) {
            context().osd->expect(kind, percent);
        }
        m_failed = false;
        device->setBrightness(value);
        if (m_failed) {
            fail(PhosphorIpc::ErrorCode::Unavailable,
                 QStringLiteral("The system does not let the shell change the light."));
            return {};
        }
        QTimer::singleShot(OsdController::kAnswerMs, this, [this, id, ticket, guard = QPointer(device)] {
            if (const auto found = m_requests.find(id); found != m_requests.end()) {
                found->expire(ticket);
            }
            if (guard) {
                sendChange(guard);
            }
        });
        sendChange(device);
    }
    if (showOsd) {
        // It does not show while a panel is open or the session is locked. The
        // change is made, so that is no error.
        context().osd->show(kind, percent);
    }
    return {{QStringLiteral("device"), id}, {QStringLiteral("percent"), percent}};
}

void BrightnessIpcTarget::watch(BrightnessDevice* device)
{
    m_sent.insert(device->id(), brightnessPercent(device, device->brightness()));
    connect(device, &BrightnessDevice::brightnessChanged, this, [this, device] {
        if (const auto found = m_requests.find(device->id()); found != m_requests.end()) {
            found->arrived(device->brightness());
        }
        sendChange(device);
    });
    connect(device, &BrightnessDevice::writeFailed, this, [this, device] {
        m_failed = true;
        m_requests.remove(device->id());
        if (isKeyboard(device)) {
            context().osd->forgetExpected(QStringLiteral("keyboard"));
        }
        sendChange(device);
    });
}

void BrightnessIpcTarget::sendChange(const BrightnessDevice* device)
{
    const int percent = brightnessPercent(device, valueOf(device));
    int& sent = m_sent[device->id()];
    if (sent == percent) {
        return;
    }
    sent = percent;
    const QJsonObject state{{QStringLiteral("device"), device->id()}, {QStringLiteral("percent"), percent}};
    Q_EMIT changed(state);
    if (router()) {
        router()->broadcastEvent(name(), QStringLiteral("changed"), {state});
    }
}

} // namespace PhosphorShellApp
