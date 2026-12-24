// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// The switch with an end time. The test moves the clock, so a suspend and a
// change of the clock need no real time.

#include "TimedSwitch.h"

#include <QSignalSpy>
#include <QTest>
#include <QTimeZone>
#include <QTimer>

#include <memory>

using namespace PhosphorShellApp;
using namespace std::chrono_literals;

class TestTimedSwitch : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init()
    {
        m_now = QDateTime(QDate(2026, 12, 23), QTime(10, 24), QTimeZone::UTC);
        m_switch = std::make_unique<TimedSwitch>();
        m_switch->setClock([this] {
            return m_now;
        });
    }

    void withNoEndItStaysOn()
    {
        m_switch->turnOn();
        m_now = m_now.addYears(1);
        m_switch->check();
        QVERIFY(m_switch->isOn());
        QVERIFY(!m_switch->until().isValid());
    }

    void itEndsAtItsTime()
    {
        QSignalSpy changed(m_switch.get(), &TimedSwitch::changed);
        const QDateTime end = m_now.addSecs(1800);
        m_switch->turnOn(end);
        QCOMPARE(m_switch->until(), end);
        QCOMPARE(changed.count(), 1);

        m_now = end.addMSecs(-1);
        m_switch->check();
        QVERIFY(m_switch->isOn());
        QCOMPARE(changed.count(), 1);

        m_now = end;
        m_switch->check();
        QVERIFY(!m_switch->isOn());
        QVERIFY(!m_switch->until().isValid());
        QCOMPARE(changed.count(), 2);
    }

    // The timer of the switch, and not a call of check(), finds the end.
    void theTimerFindsTheEnd()
    {
        const QDateTime end = m_now.addMSecs(20);
        m_switch->turnOn(end);
        // The timer comes before the end of a slow clock, and starts again.
        QTest::qWait(60);
        QVERIFY(m_switch->isOn());
        m_now = end;
        QTRY_VERIFY(!m_switch->isOn());
    }

    // The timer waits a limited time, so it finds a clock that jumps and a
    // suspend that no signal reports.
    void theTimerWaitsALimitedTime()
    {
        QCOMPARE(TimedSwitch::waitFor(m_now, m_now.addDays(1)), TimedSwitch::kMaximumWait);
        QCOMPARE(TimedSwitch::waitFor(m_now, m_now.addSecs(5)), 5000ms);
        QCOMPARE(TimedSwitch::waitFor(m_now, m_now.addSecs(-5)), 1ms);

        const auto* timer = m_switch->findChild<QTimer*>();
        QVERIFY(timer);
        m_switch->turnOn(m_now.addDays(1));
        QVERIFY(timer->isActive());
        QCOMPARE(timer->intervalAsDuration(), TimedSwitch::kMaximumWait);
        m_switch->turnOn();
        QVERIFY(!timer->isActive());
    }

    void aClockThatGoesBackKeepsTheEnd()
    {
        const QDateTime end = m_now.addSecs(1800);
        m_switch->turnOn(end);
        m_now = m_now.addSecs(-3600);
        m_switch->check();
        QVERIFY(m_switch->isOn());
        QCOMPARE(m_switch->until(), end);
    }

    // A change of the time zone moves the hour on the clock and not the end.
    void anotherTimeZoneKeepsTheEnd()
    {
        const QDateTime end = m_now.addSecs(1800);
        m_switch->turnOn(end);
        m_now = m_now.toTimeZone(QTimeZone::fromSecondsAheadOfUtc(9 * 3600));
        m_switch->check();
        QVERIFY(m_switch->isOn());
        m_now = m_now.addSecs(1800);
        m_switch->check();
        QVERIFY(!m_switch->isOn());
    }

    void anEndThatPassedTurnsItOff()
    {
        m_switch->turnOn();
        m_switch->turnOn(m_now);
        QVERIFY(!m_switch->isOn());
    }

    void onlyAChangeGivesASignal()
    {
        QSignalSpy changed(m_switch.get(), &TimedSwitch::changed);
        m_switch->turnOff();
        QCOMPARE(changed.count(), 0);
        m_switch->turnOn();
        m_switch->turnOn();
        QCOMPARE(changed.count(), 1);
        m_switch->turnOn(m_now.addSecs(60));
        QCOMPARE(changed.count(), 2);
        m_switch->turnOff();
        QCOMPARE(changed.count(), 3);
    }

    void tomorrow_data()
    {
        QTest::addColumn<QDateTime>("now");
        QTest::addColumn<QDateTime>("morning");
        const QTimeZone utc(QTimeZone::UTC);
        const auto at = [&utc](int day, int hour, int minute) {
            return QDateTime(QDate(2026, 12, day), QTime(hour, minute), utc);
        };
        QTest::newRow("in the evening") << at(23, 23, 0) << at(24, 6, 0);
        QTest::newRow("after midnight") << at(23, 1, 0) << at(23, 6, 0);
        QTest::newRow("1 hour before") << at(23, 5, 0) << at(23, 6, 0);
        QTest::newRow("less than 1 hour before") << at(23, 5, 1) << at(24, 6, 0);
        QTest::newRow("in the morning") << at(23, 6, 0) << at(24, 6, 0);

        // The night of the change to summer time has 23 hours, and the end stays at 06:00.
        const QTimeZone berlin("Europe/Berlin");
        if (berlin.isValid()) {
            const QDateTime evening(QDate(2026, 3, 28), QTime(22, 0), berlin);
            QTest::newRow("a change to summer time") << evening << evening.addSecs(7 * 3600);
        }
    }

    void tomorrow()
    {
        QFETCH(QDateTime, now);
        QFETCH(QDateTime, morning);
        const QDateTime found = TimedSwitch::tomorrow(now);
        QCOMPARE(found, morning);
        QCOMPARE(found.time(), QTime(TimedSwitch::kMorningHour, 0));
    }

    // A loop to the next morning must not wait for a time that never comes.
    void tomorrowOfNoTimeIsNoTime()
    {
        QVERIFY(!TimedSwitch::tomorrow(QDateTime()).isValid());
    }

private:
    QDateTime m_now;
    std::unique_ptr<TimedSwitch> m_switch;
};

QTEST_GUILESS_MAIN(TestTimedSwitch)

#include "test_timed_switch.moc"
