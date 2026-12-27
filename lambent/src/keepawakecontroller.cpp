// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "KeepAwakeController.h"

#include "IdleHolds.h"

#include <QPointer>

#include <algorithm>
#include <utility>

namespace PhosphorShellApp {

KeepAwakeController::KeepAwakeController(IdleHolds& holds, QObject* parent)
    : QObject(parent)
    , m_holds(holds)
{
    connect(&m_switch, &TimedSwitch::changed, this, &KeepAwakeController::onSwitchChanged);
    connect(&m_holds, &IdleHolds::changed, this, &KeepAwakeController::onHoldsChanged);
}

KeepAwakeController::~KeepAwakeController()
{
    m_isStarting = false;
    m_answers.clear();
    disconnect(&m_holds, nullptr, this, nullptr);
    releaseHold();
}

void KeepAwakeController::turnOnFor(int minutes, Answer answer)
{
    const int time = std::clamp(minutes, 0, kMaxMinutes);
    const QDateTime until = time > 0 ? m_switch.now().addSecs(qint64(time) * 60) : QDateTime();
    if (isOn()) {
        m_switch.turnOn(until, time);
        if (answer) {
            answer({});
        }
        return;
    }
    m_nextUntil = until;
    m_nextMinutes = time;
    if (answer) {
        m_answers.push_back(std::move(answer));
    }
    if (m_isStarting) {
        return;
    }
    m_isStarting = true;
    const QPointer<KeepAwakeController> self(this);
    const QString id = m_holds.add({.app = QStringLiteral("Lambent"),
                                    .reason = QStringLiteral("Keep awake"),
                                    .source = IdleHolds::Source::KeepAwake},
                                   [self](std::expected<QString, QString> answered) {
                                       if (self) {
                                           self->onAnswer(std::move(answered));
                                       }
                                   });
    // The answer can come before the ID.
    if (self && m_isStarting) {
        m_hold = id;
    }
}

void KeepAwakeController::onAnswer(std::expected<QString, QString> id)
{
    m_isStarting = false;
    const bool isCanceled = std::exchange(m_isCanceled, false);
    auto answers = std::exchange(m_answers, {});
    m_hold = id.value_or(QString());
    const QPointer<KeepAwakeController> self(this);
    if (id) {
        m_switch.turnOn(m_nextUntil, m_nextMinutes);
        // The computer can sleep over the end while Phosphor answers.
        if (self && !isOn()) {
            releaseHold();
        }
    }
    for (Answer& answer : answers) {
        if (id) {
            answer({});
        } else {
            answer(std::unexpected(Error{.text = id.error(), .isCanceled = isCanceled}));
        }
    }
}

void KeepAwakeController::turnOff()
{
    if (m_isStarting) {
        // onAnswer() gets the error of this.
        m_isCanceled = true;
        (void)m_holds.release(m_hold);
        return;
    }
    m_switch.turnOff();
}

void KeepAwakeController::check()
{
    m_switch.check();
}

void KeepAwakeController::setClock(TimedSwitch::Clock clock)
{
    m_switch.setClock(std::move(clock));
}

void KeepAwakeController::onHoldsChanged()
{
    if (!isOn() || m_hold.isEmpty() || m_holds.contains(m_hold)) {
        return;
    }
    m_hold.clear();
    const QPointer<KeepAwakeController> self(this);
    m_switch.turnOff();
    if (self) {
        Q_EMIT lost();
    }
}

void KeepAwakeController::onSwitchChanged()
{
    const QPointer<KeepAwakeController> self(this);
    if (!isOn()) {
        releaseHold();
    }
    if (self) {
        Q_EMIT changed();
    }
}

void KeepAwakeController::releaseHold()
{
    if (const QString hold = std::exchange(m_hold, {}); !hold.isEmpty()) {
        (void)m_holds.release(hold);
    }
}

} // namespace PhosphorShellApp
