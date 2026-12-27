// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "TimedSwitch.h"

#include <QDateTime>
#include <QObject>
#include <QString>

#include <expected>
#include <functional>
#include <vector>

namespace PhosphorShellApp {

class IdleHolds;

/// The switch of the user that keeps the session awake: it does not lock, turn the monitors off or sleep by itself.
///
/// The switch is one hold of IdleHolds. In a Phosphor session, Phosphor decides if the hold exists, so the switch is on
/// only after Phosphor confirmed it. The state is not saved: it ends with the shell.
class KeepAwakeController final : public QObject
{
    Q_OBJECT

public:
    /// Nothing when keep awake is on, or the message of an error.
    using Answer = std::move_only_function<void(std::expected<void, QString>)>;

    /// The longest time that turnOnFor() accepts.
    static constexpr int kMaxMinutes = 24 * 60;

    /// @p holds must outlive this object.
    explicit KeepAwakeController(IdleHolds& holds, QObject* parent = nullptr);
    ~KeepAwakeController() override;

    [[nodiscard]] bool isOn() const noexcept
    {
        return m_switch.isOn();
    }
    /// Keep awake waits for the answer of Phosphor.
    [[nodiscard]] bool isStarting() const noexcept
    {
        return m_isStarting;
    }
    /// The end in UTC. Not valid while keep awake is off or has no end.
    [[nodiscard]] const QDateTime& until() const noexcept
    {
        return m_switch.until();
    }

    /// Turns keep awake on for @p minutes, from 0 to kMaxMinutes. 0 is no end. The last call decides the end.
    void turnOnFor(int minutes, Answer answer = {});
    /// Turns keep awake off. A start that waits for Phosphor ends too, and its answer is an error.
    void turnOff();
    /// Compares the end with the clock, after the computer slept.
    void check();
    /// For tests: @p clock replaces the clock of the computer.
    void setClock(TimedSwitch::Clock clock);

Q_SIGNALS:
    /// The state or the end changed.
    void changed();
    /// Keep awake was on and Phosphor refused it after a new connection, so it is off now.
    void lost();

private:
    void onAnswer(std::expected<QString, QString> id);
    void onHoldsChanged();
    void onSwitchChanged();
    /// Ends the hold of a switch that is off.
    void releaseHold();

    IdleHolds& m_holds;
    TimedSwitch m_switch;
    /// The ID of the hold, also while the switch waits for the answer.
    QString m_hold;
    /// The end that the switch gets with the answer.
    QDateTime m_nextUntil;
    std::vector<Answer> m_answers;
    bool m_isStarting = false;
};

} // namespace PhosphorShellApp
