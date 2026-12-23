// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The time of the drawer's OSD and arrival toast (TransientDrawer.qml): an
// OSD that covers a toast holds it, and the toast returns for its remaining
// time after the OSD, unless the user dismissed it, a newer toast came or
// the user opened a drawer.

#include <QElapsedTimer>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QSignalSpy>
#include <QTest>
#include <QVariantMap>

#include <memory>

class TestTransientDrawer : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();
    void aToastReturnsForItsRemainingTimeAfterTheOsd();
    void aRepeatedOsdHoldsTheToastOnce();
    void aToastWithoutALimitReturnsWithoutALimit();
    void aDismissedToastDoesNotReturn();
    void aNewerToastReplacesTheHeldOne();
    void aDrawerThatTheUserOpensDropsTheHeldToast();
    void anOsdAloneEnds();
    void anUpdateOfTheHeldToastWaitsForTheOsd();
    void thePointerStopsTheTimeOfAToast();
    void aCloseUnderThePointerStaysClosed();
    void theProgressFollowsTheTime();
    void whatsNewToastPausesUnderPointer();
    void whatsNewToastReturnsAfterOsdWithoutMarkingNotificationToastShown();

public Q_SLOTS:
    // What shell.qml does with a toast that returns: it shows it again.
    void reshow(const QVariant& spec, int durationMs);

private:
    [[nodiscard]] bool flash(const QString& id, int durationMs);
    [[nodiscard]] bool call(const char* function);
    [[nodiscard]] bool point(bool over);
    bool flag(const char* name) const
    {
        return m_drawer->property(name).toBool();
    }
    // The spec that the shell's drawer shows now.
    QVariant m_shown;
    std::unique_ptr<QQmlEngine> m_engine;
    std::unique_ptr<QObject> m_drawer;
};

void TestTransientDrawer::init()
{
    m_engine = std::make_unique<QQmlEngine>();
    QQmlComponent component(m_engine.get(), QUrl(QStringLiteral("qrc:/qt/qml/Lambent/Shell/TransientDrawer.qml")));
    m_drawer.reset(component.create());
    QVERIFY2(m_drawer, qPrintable(component.errorString()));
    m_shown = QVariant();
    QVERIFY(connect(m_drawer.get(), SIGNAL(toastReturned(QVariant, int)), this, SLOT(reshow(QVariant, int))));
}

void TestTransientDrawer::cleanup()
{
    m_drawer.reset();
    m_engine.reset();
}

bool TestTransientDrawer::flash(const QString& id, int durationMs)
{
    const QVariant next = QVariantMap{{QStringLiteral("id"), id}};
    if (!QMetaObject::invokeMethod(m_drawer.get(), "flash", Q_ARG(QVariant, next), Q_ARG(int, durationMs),
                                   Q_ARG(QVariant, m_shown)))
        return false;
    m_shown = next;
    return true;
}

bool TestTransientDrawer::call(const char* function)
{
    return QMetaObject::invokeMethod(m_drawer.get(), function);
}

bool TestTransientDrawer::point(bool over)
{
    // The drawer only compares the card with the last one.
    return QMetaObject::invokeMethod(m_drawer.get(), "setPointer", Q_ARG(QObject*, this), Q_ARG(bool, over));
}

void TestTransientDrawer::reshow(const QVariant& spec, int durationMs)
{
    QVERIFY(QMetaObject::invokeMethod(m_drawer.get(), "flash", Q_ARG(QVariant, spec), Q_ARG(int, durationMs),
                                      Q_ARG(QVariant, m_shown)));
    m_shown = spec;
}

void TestTransientDrawer::aToastReturnsForItsRemainingTimeAfterTheOsd()
{
    QSignalSpy returned(m_drawer.get(), SIGNAL(toastReturned(QVariant, int)));
    QSignalSpy ended(m_drawer.get(), SIGNAL(ended()));
    QSignalSpy toastShown(m_drawer.get(), SIGNAL(toastShownChanged()));
    QElapsedTimer clock;
    clock.start();
    QVERIFY(flash(QStringLiteral("toast"), 1500));
    QVERIFY(flag("toastShown"));
    QTest::qWait(300);
    QVERIFY(flash(QStringLiteral("osd"), 400));
    const qint64 elapsed = clock.elapsed();
    QVERIFY(flag("holdingToast"));
    QTRY_COMPARE_WITH_TIMEOUT(returned.count(), 1, 3000);
    QCOMPARE(returned.first().at(0).toMap().value(QStringLiteral("id")).toString(), QStringLiteral("toast"));
    // 1500 ms, less the time that the toast showed before the OSD: at least
    // 300 ms, and at most what the test measured (2 ms for the rounding of
    // the wall clock).
    const int remaining = returned.first().at(1).toInt();
    QVERIFY2(remaining >= 1500 - elapsed - 2 && remaining <= 1200 + 1,
             qPrintable(QStringLiteral("%1 after %2 ms").arg(remaining).arg(elapsed)));
    QCOMPARE(ended.count(), 0);
    QVERIFY(!flag("holdingToast"));
    QCOMPARE(m_shown.toMap().value(QStringLiteral("id")).toString(), QStringLiteral("toast"));
    // The notification host saw a toast all the time: it keeps the toast's
    // notification.
    QVERIFY(flag("toastShown"));
    QCOMPARE(toastShown.count(), 1);
    // Then the toast ends after the rest of its time.
    QTRY_COMPARE_WITH_TIMEOUT(ended.count(), 1, 3000);
    QCOMPARE(returned.count(), 1);
}

void TestTransientDrawer::aRepeatedOsdHoldsTheToastOnce()
{
    QSignalSpy returned(m_drawer.get(), SIGNAL(toastReturned(QVariant, int)));
    QSignalSpy ended(m_drawer.get(), SIGNAL(ended()));
    QVERIFY(flash(QStringLiteral("toast"), 1500));
    QVERIFY(flash(QStringLiteral("osd"), 1000));
    QTest::qWait(200);
    // A volume key that repeats shows the OSD again before it ends.
    QCOMPARE(returned.count(), 0);
    QVERIFY(flash(QStringLiteral("osd"), 1000));
    QVERIFY(flag("holdingToast"));
    QTRY_COMPARE_WITH_TIMEOUT(returned.count(), 1, 3000);
    QVERIFY(returned.first().at(1).toInt() > 1300);
    QCOMPARE(ended.count(), 0);
    // The toast returns once, then ends.
    QTRY_COMPARE_WITH_TIMEOUT(ended.count(), 1, 3000);
    QCOMPARE(returned.count(), 1);
}

void TestTransientDrawer::aToastWithoutALimitReturnsWithoutALimit()
{
    QSignalSpy returned(m_drawer.get(), SIGNAL(toastReturned(QVariant, int)));
    QSignalSpy ended(m_drawer.get(), SIGNAL(ended()));
    QVERIFY(flash(QStringLiteral("toast"), 0));
    QVERIFY(flash(QStringLiteral("osd"), 400));
    QTRY_COMPARE_WITH_TIMEOUT(returned.count(), 1, 3000);
    QCOMPARE(returned.first().at(1).toInt(), 0);
    QTest::qWait(600);
    QCOMPARE(ended.count(), 0);
    QVERIFY(flag("toastShown"));
}

void TestTransientDrawer::aDismissedToastDoesNotReturn()
{
    QSignalSpy returned(m_drawer.get(), SIGNAL(toastReturned(QVariant, int)));
    QSignalSpy ended(m_drawer.get(), SIGNAL(ended()));
    QVERIFY(flash(QStringLiteral("toast"), 1500));
    QVERIFY(flash(QStringLiteral("osd"), 400));
    // The user dismissed it, or its notification expired.
    QVERIFY(call("dropToast"));
    QVERIFY(!flag("toastShown"));
    QTRY_COMPARE_WITH_TIMEOUT(ended.count(), 1, 3000);
    QCOMPARE(returned.count(), 0);
}

void TestTransientDrawer::aNewerToastReplacesTheHeldOne()
{
    QSignalSpy returned(m_drawer.get(), SIGNAL(toastReturned(QVariant, int)));
    QSignalSpy ended(m_drawer.get(), SIGNAL(ended()));
    QVERIFY(flash(QStringLiteral("toast"), 1500));
    QVERIFY(flash(QStringLiteral("osd"), 1000));
    QVERIFY(flash(QStringLiteral("toast"), 400));
    QVERIFY(!flag("holdingToast"));
    QVERIFY(flag("toastShown"));
    QTRY_COMPARE_WITH_TIMEOUT(ended.count(), 1, 3000);
    QCOMPARE(returned.count(), 0);
}

void TestTransientDrawer::aDrawerThatTheUserOpensDropsTheHeldToast()
{
    QSignalSpy returned(m_drawer.get(), SIGNAL(toastReturned(QVariant, int)));
    QSignalSpy ended(m_drawer.get(), SIGNAL(ended()));
    QVERIFY(flash(QStringLiteral("toast"), 1500));
    QVERIFY(flash(QStringLiteral("osd"), 400));
    QVERIFY(call("stop"));
    QVERIFY(!flag("toastShown"));
    QTest::qWait(700);
    QCOMPARE(returned.count(), 0);
    QCOMPARE(ended.count(), 0);
}

void TestTransientDrawer::anOsdAloneEnds()
{
    QSignalSpy returned(m_drawer.get(), SIGNAL(toastReturned(QVariant, int)));
    QSignalSpy ended(m_drawer.get(), SIGNAL(ended()));
    QVERIFY(flash(QStringLiteral("osd"), 400));
    QVERIFY(!flag("toastShown"));
    QTRY_COMPARE_WITH_TIMEOUT(ended.count(), 1, 3000);
    QCOMPARE(returned.count(), 0);
}

void TestTransientDrawer::anUpdateOfTheHeldToastWaitsForTheOsd()
{
    QSignalSpy returned(m_drawer.get(), SIGNAL(toastReturned(QVariant, int)));
    // No toast is held: the caller shows the update.
    const QVariant updated = QVariantMap{{QStringLiteral("id"), QStringLiteral("toast")},
                                         {QStringLiteral("summary"), QStringLiteral("updated")}};
    bool held = true;
    QVERIFY(QMetaObject::invokeMethod(m_drawer.get(), "replaceHeld", Q_RETURN_ARG(bool, held), Q_ARG(QVariant, updated),
                                      Q_ARG(int, 3000)));
    QCOMPARE(held, false);
    QVERIFY(flash(QStringLiteral("toast"), 1500));
    QVERIFY(flash(QStringLiteral("osd"), 1000));
    QVERIFY(QMetaObject::invokeMethod(m_drawer.get(), "replaceHeld", Q_RETURN_ARG(bool, held), Q_ARG(QVariant, updated),
                                      Q_ARG(int, 3000)));
    QCOMPARE(held, true);
    // The OSD keeps its time, and the toast returns with the update.
    QTest::qWait(200);
    QCOMPARE(returned.count(), 0);
    QTRY_COMPARE_WITH_TIMEOUT(returned.count(), 1, 3000);
    QCOMPARE(returned.first().at(0).toMap().value(QStringLiteral("summary")).toString(), QStringLiteral("updated"));
    QCOMPARE(returned.first().at(1).toInt(), 3000);
}

void TestTransientDrawer::thePointerStopsTheTimeOfAToast()
{
    QSignalSpy ended(m_drawer.get(), SIGNAL(ended()));
    QVERIFY(flash(QStringLiteral("toast"), 600));
    QTest::qWait(100);
    QVERIFY(point(true));
    QVERIFY(flag("paused"));
    const double left = m_drawer->property("progress").toDouble();
    QTest::qWait(900);
    QCOMPARE(ended.count(), 0);
    QCOMPARE(m_drawer->property("progress").toDouble(), left);
    // An OSD holds the toast for the time that was left.
    QSignalSpy returned(m_drawer.get(), SIGNAL(toastReturned(QVariant, int)));
    QVERIFY(flash(QStringLiteral("osd"), 400));
    QVERIFY(!flag("paused"));
    QTRY_COMPARE_WITH_TIMEOUT(returned.count(), 1, 3000);
    const int rest = returned.first().at(1).toInt();
    QVERIFY2(rest > 300 && rest <= 501, qPrintable(QString::number(rest)));
    // The pointer is still there, so the toast waits again.
    QVERIFY(flag("paused"));
    QTest::qWait(700);
    QCOMPARE(ended.count(), 0);
    QVERIFY(point(false));
    QVERIFY(!flag("paused"));
    QTRY_COMPARE_WITH_TIMEOUT(ended.count(), 1, 3000);
}

void TestTransientDrawer::aCloseUnderThePointerStaysClosed()
{
    QSignalSpy ended(m_drawer.get(), SIGNAL(ended()));
    QVERIFY(flash(QStringLiteral("toast"), 400));
    QVERIFY(point(true));
    QVERIFY(call("stop"));
    QVERIFY(!flag("paused"));
    QTest::qWait(700);
    QCOMPARE(ended.count(), 0);
}

void TestTransientDrawer::theProgressFollowsTheTime()
{
    QCOMPARE(m_drawer->property("progress").toDouble(), -1.0);
    QVERIFY(flash(QStringLiteral("toast"), 1000));
    QCOMPARE(m_drawer->property("progress").toDouble(), 1.0);
    QTRY_VERIFY_WITH_TIMEOUT(m_drawer->property("progress").toDouble() < 0.7, 900);
    // A toast that returns after an OSD keeps the scale of its whole time.
    QVERIFY(flash(QStringLiteral("osd"), 400));
    QCOMPARE(m_drawer->property("progress").toDouble(), -1.0);
    QTRY_VERIFY_WITH_TIMEOUT(m_drawer->property("progress").toDouble() >= 0, 1000);
    QVERIFY(m_drawer->property("progress").toDouble() < 0.75);
    // A toast with no limit has no line.
    QVERIFY(flash(QStringLiteral("toast"), 0));
    QCOMPARE(m_drawer->property("progress").toDouble(), -1.0);
}

void TestTransientDrawer::whatsNewToastPausesUnderPointer()
{
    QSignalSpy ended(m_drawer.get(), SIGNAL(ended()));
    QVERIFY(flash(QStringLiteral("whats-new-toast"), 600));
    QVERIFY(!flag("toastShown"));
    QTest::qWait(100);
    QVERIFY(point(true));
    QVERIFY(flag("paused"));
    QTest::qWait(800);
    QCOMPARE(ended.count(), 0);
    QVERIFY(point(false));
    QVERIFY(!flag("paused"));
    QTRY_COMPARE_WITH_TIMEOUT(ended.count(), 1, 3000);
}

void TestTransientDrawer::whatsNewToastReturnsAfterOsdWithoutMarkingNotificationToastShown()
{
    QSignalSpy returned(m_drawer.get(), SIGNAL(toastReturned(QVariant, int)));
    QSignalSpy ended(m_drawer.get(), SIGNAL(ended()));
    QVERIFY(flash(QStringLiteral("whats-new-toast"), 1500));
    QVERIFY(!flag("toastShown"));
    QTest::qWait(200);
    QVERIFY(flash(QStringLiteral("osd"), 400));
    QVERIFY(flag("holdingToast"));
    QVERIFY(!flag("toastShown"));
    QTRY_COMPARE_WITH_TIMEOUT(returned.count(), 1, 3000);
    QCOMPARE(returned.first().at(0).toMap().value(QStringLiteral("id")).toString(), QStringLiteral("whats-new-toast"));
    QVERIFY(!flag("holdingToast"));
    QVERIFY(!flag("toastShown"));
    QTRY_COMPARE_WITH_TIMEOUT(ended.count(), 1, 3000);
}

QTEST_GUILESS_MAIN(TestTransientDrawer)

#include "test_transient_drawer.moc"
