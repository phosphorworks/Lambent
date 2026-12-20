// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// The timer logic of IdleHeapTrim, with a counter in place of malloc_trim:
// one trim after the last popout surface is gone, and none while one is live.

#include "IdleHeapTrim.h"

#include <QElapsedTimer>
#include <QTest>

#include <chrono>

using PhosphorShellApp::IdleHeapTrim;
using namespace std::chrono_literals;

namespace {
// Long against timer jitter, short for the test. Each wait below is a multiple.
constexpr auto kDelay = 60ms;
constexpr int kDelayMs = static_cast<int>(kDelay.count());
// The ceiling for a trim that must come. It is far above the delay, because
// a loaded runner can stall the test for a long time.
constexpr int kTrimCeilingMs = 5000;
} // namespace

class TestIdleHeapTrim : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void trimsOnceAfterTheLastClose();
    void noTrimBeforeAPopoutEverOpened();
    void anOpenInsideTheDelayCancelsTheTrim();
    void overlappingPopoutsGiveNoTrimWhileOneIsOpen();
    void postponeStartsAPendingDelayAgain();
    void postponeStartsNoTrimOfItsOwn();
    void anEmptyTrimIsInert();
};

void TestIdleHeapTrim::trimsOnceAfterTheLastClose()
{
    int trims = 0;
    IdleHeapTrim trim(kDelay, [&trims] {
        ++trims;
    });
    trim.setLiveSurfaces(1);
    QElapsedTimer sinceClose;
    sinceClose.start();
    trim.setLiveSurfaces(0);
    // The trim does not come at the close itself, because the delay runs
    // first. The check is a lower bound on the time, so a stall of the runner
    // cannot fail it.
    QCOMPARE(trims, 0);
    QTRY_COMPARE_WITH_TIMEOUT(trims, 1, kTrimCeilingMs);
    QVERIFY2(sinceClose.elapsed() >= kDelayMs * 9 / 10, "the trim came before the delay ended");
    // Once for each close, not on a repeat of the timer.
    QTest::qWait(kDelayMs * 4);
    QCOMPARE(trims, 1);
    // A second report of zero is no new close.
    trim.setLiveSurfaces(0);
    QTest::qWait(kDelayMs * 4);
    QCOMPARE(trims, 1);
}

void TestIdleHeapTrim::noTrimBeforeAPopoutEverOpened()
{
    int trims = 0;
    IdleHeapTrim trim(kDelay, [&trims] {
        ++trims;
    });
    trim.setLiveSurfaces(0);
    QTest::qWait(kDelayMs * 4);
    QCOMPARE(trims, 0);
}

void TestIdleHeapTrim::anOpenInsideTheDelayCancelsTheTrim()
{
    int trims = 0;
    IdleHeapTrim trim(kDelay, [&trims] {
        ++trims;
    });
    trim.setLiveSurfaces(1);
    trim.setLiveSurfaces(0);
    // The open follows the close with no pass of the event loop between them.
    trim.setLiveSurfaces(1);
    // The popout stays open far longer than the delay. No trim comes under it.
    QTest::qWait(kDelayMs * 5);
    QCOMPARE(trims, 0);
    // The next close starts the full delay again.
    QElapsedTimer sinceClose;
    sinceClose.start();
    trim.setLiveSurfaces(0);
    QTRY_COMPARE_WITH_TIMEOUT(trims, 1, kTrimCeilingMs);
    QVERIFY2(sinceClose.elapsed() >= kDelayMs * 9 / 10, "the delay did not start again at the second close");
}

void TestIdleHeapTrim::overlappingPopoutsGiveNoTrimWhileOneIsOpen()
{
    int trims = 0;
    IdleHeapTrim trim(kDelay, [&trims] {
        ++trims;
    });
    // A opens, B opens, A closes: B is still open.
    trim.setLiveSurfaces(1);
    trim.setLiveSurfaces(2);
    trim.setLiveSurfaces(1);
    QTest::qWait(kDelayMs * 5);
    QCOMPARE(trims, 0);
    // B closes and C opens at once, then A opens over it and C closes.
    trim.setLiveSurfaces(0);
    trim.setLiveSurfaces(1);
    trim.setLiveSurfaces(2);
    trim.setLiveSurfaces(1);
    QTest::qWait(kDelayMs * 5);
    QCOMPARE(trims, 0);
    // Only the close of the last one gives the trim.
    trim.setLiveSurfaces(0);
    QTRY_COMPARE_WITH_TIMEOUT(trims, 1, kTrimCeilingMs);
    QTest::qWait(kDelayMs * 4);
    QCOMPARE(trims, 1);
}

void TestIdleHeapTrim::postponeStartsAPendingDelayAgain()
{
    // This case does not wait for the trim and has no bound on the wall time.
    // The delay is far longer than the test, and the checks read the pending
    // time.
    constexpr auto kLongDelay = 60s;
    int trims = 0;
    IdleHeapTrim trim(kLongDelay, [&trims] {
        ++trims;
    });
    trim.setLiveSurfaces(1);
    trim.setLiveSurfaces(0);
    QTest::qWait(50);
    const auto before = trim.timeToTrim();
    QVERIFY(before > 0ms);
    QVERIFY2(before < kLongDelay, "the wait took no time from the pending delay");
    trim.postpone();
    const auto after = trim.timeToTrim();
    QVERIFY2(after > before, "the postpone did not start the delay again");
    QVERIFY(after >= kLongDelay * 9 / 10);
    QCOMPARE(trims, 0);
}

void TestIdleHeapTrim::postponeStartsNoTrimOfItsOwn()
{
    int trims = 0;
    IdleHeapTrim trim(kDelay, [&trims] {
        ++trims;
    });
    // No popout closed yet, then one is open. Nothing is pending in either state.
    QVERIFY(trim.timeToTrim() < 0ms);
    trim.postpone();
    QVERIFY(trim.timeToTrim() < 0ms);
    trim.setLiveSurfaces(1);
    trim.postpone();
    QVERIFY(trim.timeToTrim() < 0ms);
    // After the trim ran, nothing is pending again.
    trim.setLiveSurfaces(0);
    QVERIFY(trim.timeToTrim() >= 0ms);
    QTRY_COMPARE_WITH_TIMEOUT(trims, 1, kTrimCeilingMs);
    trim.postpone();
    QVERIFY(trim.timeToTrim() < 0ms);
    QTest::qWait(kDelayMs * 5);
    QCOMPARE(trims, 1);
}

void TestIdleHeapTrim::anEmptyTrimIsInert()
{
    // The state of the default object where the C library is not glibc.
    IdleHeapTrim trim(kDelay, {});
    trim.setLiveSurfaces(1);
    trim.setLiveSurfaces(0);
    QVERIFY(trim.timeToTrim() < 0ms);
}

QTEST_GUILESS_MAIN(TestIdleHeapTrim)
#include "test_idle_heap_trim.moc"
