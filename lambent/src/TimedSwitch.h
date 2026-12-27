// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QDateTime>
#include <QObject>
#include <QTimer>

#include <chrono>
#include <functional>

namespace PhosphorShellApp {

/**
 * @brief A switch that is off, on, or on until a point in time.
 *
 * The end is a date and a time, and not a time that remains. Thus the switch
 * is correct after a suspend, after a restart and after a change of the clock.
 *
 * A QTimer does not count the time of a suspend and does not know a change of
 * the clock. So the switch compares the end with the clock at least each
 * kMaximumWait while it has an end. The owner calls check() after a resume, and
 * the switch is then correct at once. With no end, no timer runs.
 */
class TimedSwitch final : public QObject
{
    Q_OBJECT

public:
    /// Gives the time now, with its time zone.
    using Clock = std::function<QDateTime()>;

    /// The longest time between two comparisons with the clock.
    static constexpr std::chrono::milliseconds kMaximumWait{60'000};
    /// "Until tomorrow" is this hour of the local time.
    static constexpr int kMorningHour = 6;
    /// Below this time to the morning, "until tomorrow" is the morning after it.
    static constexpr std::chrono::milliseconds kShortestNight{3'600'000};

    explicit TimedSwitch(QObject* parent = nullptr);
    ~TimedSwitch() override;

    /// For tests: @p clock replaces the clock of the computer.
    void setClock(Clock clock);
    [[nodiscard]] QDateTime now() const;

    [[nodiscard]] bool isOn() const noexcept
    {
        return m_on;
    }
    /// The end in UTC. Not valid while the switch is off or has no end.
    [[nodiscard]] const QDateTime& until() const noexcept
    {
        return m_until;
    }

    /// The minutes that the last turnOn() got, while the switch is on. 0 when it got none.
    [[nodiscard]] int minutes() const noexcept
    {
        return m_minutes;
    }

    /// Turns the switch on until @p until, or with no end when @p until is not
    /// valid. An end that has passed turns it off. @p minutes is the time that
    /// the user picked, when the end comes from one.
    void turnOn(const QDateTime& until = {}, int minutes = 0);
    void turnOff();
    /// Compares the end with the clock now.
    void check();

    /// The morning that "until tomorrow" means at @p now, in the time zone of @p now.
    /// Not valid when @p now is not valid.
    [[nodiscard]] static QDateTime tomorrow(const QDateTime& now);
    /// The time to wait at @p now before the next comparison with @p until.
    [[nodiscard]] static std::chrono::milliseconds waitFor(const QDateTime& now, const QDateTime& until);

Q_SIGNALS:
    /// The state or the end changed.
    void changed();

private:
    void set(bool on, const QDateTime& until, int minutes);

    Clock m_clock;
    QTimer m_timer{this};
    QDateTime m_until;
    int m_minutes = 0;
    bool m_on = false;
};

} // namespace PhosphorShellApp
