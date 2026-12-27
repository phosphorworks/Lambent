// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TimedSwitch.h"

#include <QTimeZone>

#include <algorithm>
#include <utility>

namespace PhosphorShellApp {

TimedSwitch::TimedSwitch(QObject* parent)
    : QObject(parent)
{
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &TimedSwitch::check);
}

TimedSwitch::~TimedSwitch() = default;

void TimedSwitch::setClock(Clock clock)
{
    m_clock = std::move(clock);
}

QDateTime TimedSwitch::now() const
{
    return m_clock ? m_clock() : QDateTime::currentDateTime();
}

void TimedSwitch::turnOn(const QDateTime& until, int minutes)
{
    if (!until.isValid()) {
        set(true, {}, 0);
        return;
    }
    const QDateTime current = now();
    if (until <= current) {
        set(false, {}, 0);
        return;
    }
    m_timer.start(waitFor(current, until));
    set(true, until.toUTC(), minutes);
}

void TimedSwitch::turnOff()
{
    set(false, {}, 0);
}

void TimedSwitch::check()
{
    if (m_on && m_until.isValid()) {
        turnOn(m_until, m_minutes);
    }
}

void TimedSwitch::set(bool on, const QDateTime& until, int minutes)
{
    if (!until.isValid()) {
        m_timer.stop();
    }
    if (m_on == on && m_until == until && m_minutes == minutes) {
        return;
    }
    m_on = on;
    m_until = until;
    m_minutes = minutes;
    Q_EMIT changed();
}

QDateTime TimedSwitch::tomorrow(const QDateTime& now)
{
    QDateTime morning(now.date(), QTime(kMorningHour, 0), now.timeRepresentation());
    while (morning.isValid() && now.msecsTo(morning) < kShortestNight.count()) {
        morning = morning.addDays(1);
    }
    return morning;
}

std::chrono::milliseconds TimedSwitch::waitFor(const QDateTime& now, const QDateTime& until)
{
    return std::clamp(std::chrono::milliseconds(now.msecsTo(until)), std::chrono::milliseconds(1), kMaximumWait);
}

} // namespace PhosphorShellApp
