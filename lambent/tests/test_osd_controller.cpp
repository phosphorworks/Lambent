// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Unit tests for the OSD broker of the shell: which kinds it accepts, and the
// host fan-out that an IPC trigger rides. The panel that draws an OSD has its
// tests in the library that ships it.

#include "OsdController.h"

#include <QRegularExpression>
#include <QStringList>
#include <QTest>
#include <QVariant>

#include <memory>

using namespace PhosphorShellApp;

class TestOsdController : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void acceptsEveryKind();
    void refusesAnUnknownKind();
    void showFansOutToEveryHost();
    void mutedShowsAsOff();
    void showWithNoHostFails();
    void deadHostsAreDropped();
    void aCommandShowsItsOwnChange();
};

namespace {

// Stand-in for the drawer bridge of shell.qml: the same
// show(kind, value, active, targetScreen), recording what arrived. It draws
// on one screen only, so a target can refuse it. QVariant parameters
// because that is how a QML-declared function is exposed to invokeMethod,
// which is the path the controller takes.
class FakeHost : public QObject
{
    Q_OBJECT

public:
    QString screenName;
    QString lastKind;
    QVariant lastValue;
    QVariant lastActive;
    int calls = 0;

    Q_INVOKABLE QVariant show(const QVariant& kind, const QVariant& value, const QVariant& active,
                              const QVariant& targetScreen)
    {
        ++calls;
        const QString target = targetScreen.toString();
        if (!target.isEmpty() && target != screenName) {
            return false;
        }
        lastKind = kind.toString();
        lastValue = value;
        lastActive = active;
        return true;
    }
};

} // namespace

void TestOsdController::acceptsEveryKind()
{
    // Hand-written rather than read from kinds() alone, so adding or
    // dropping a kind has to be a deliberate edit in two places.
    const QStringList expected{
        QStringLiteral("volume"), QStringLiteral("brightness"), QStringLiteral("keyboard"),
        QStringLiteral("mic"),    QStringLiteral("micLevel"),   QStringLiteral("caps"),
    };
    QCOMPARE(OsdController::kinds(), expected);

    OsdController controller;
    FakeHost host;
    controller.attachHost(&host);
    for (const QString& kind : expected) {
        QVERIFY(controller.show(kind, 1, false, QString()));
        QCOMPARE(host.lastKind, kind);
    }
}

void TestOsdController::refusesAnUnknownKind()
{
    // The host accepts anything, so the controller itself must refuse. A
    // power profile is a kind of the panel and not of the broker.
    OsdController controller;
    FakeHost host;
    controller.attachHost(&host);
    for (const QString& kind : {QStringLiteral("nope"), QStringLiteral("profile"), QString()}) {
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("unknown OSD kind")));
        QVERIFY(!controller.show(kind, 1, false, QString()));
    }
    QCOMPARE(host.calls, 0);
}

void TestOsdController::mutedShowsAsOff()
{
    OsdController controller;
    FakeHost host;
    controller.attachHost(&host);
    QVERIFY(controller.show(QStringLiteral("volume"), 62, true));
    QCOMPARE(host.lastValue.toInt(), 0);
    QVERIFY(controller.show(QStringLiteral("mic"), 1, true));
    QCOMPARE(host.lastActive, QVariant(false));
    QVERIFY(controller.show(QStringLiteral("micLevel"), 62, true));
    QCOMPARE(host.lastValue.toInt(), 0);
    QVERIFY(!host.lastActive.isValid());
    // The other kinds cannot be muted.
    QVERIFY(controller.show(QStringLiteral("brightness"), 62, true));
    QCOMPARE(host.lastValue.toInt(), 62);
}

void TestOsdController::showFansOutToEveryHost()
{
    OsdController controller;
    FakeHost left;
    left.screenName = QStringLiteral("DP-1");
    FakeHost right;
    right.screenName = QStringLiteral("DP-2");
    controller.attachHost(&left);
    controller.attachHost(&right);
    // Attaching twice must not double the fan-out.
    controller.attachHost(&left);
    QCOMPARE(controller.hostCount(), 2);

    // Broadcast: both hosts hear it, a value-based kind carries no active.
    QVERIFY(controller.show(QStringLiteral("volume"), 62, false, QString()));
    QCOMPARE(left.calls, 1);
    QCOMPARE(right.calls, 1);
    QCOMPARE(left.lastKind, QStringLiteral("volume"));
    QCOMPARE(left.lastValue.toInt(), 62);
    QVERIFY(!left.lastActive.isValid());

    // A stateful kind reads the value as a toggle.
    QVERIFY(controller.show(QStringLiteral("mic"), 1, false, QString()));
    QCOMPARE(right.lastActive, QVariant(true));
    QVERIFY(controller.show(QStringLiteral("caps"), 0, false, QString()));
    QCOMPARE(right.lastActive, QVariant(false));

    // Targeted: every host is asked, only the named one accepts, and the
    // result is still true because one did.
    QVERIFY(controller.show(QStringLiteral("brightness"), 40, false, QStringLiteral("DP-2")));
    QCOMPARE(left.lastKind, QStringLiteral("caps"));
    QCOMPARE(right.lastKind, QStringLiteral("brightness"));

    // Refused by every host reports failure over the wire.
    QVERIFY(!controller.show(QStringLiteral("volume"), 1, false, QStringLiteral("DP-9")));

    controller.detachHost(&left);
    QCOMPARE(controller.hostCount(), 1);
    QVERIFY(controller.show(QStringLiteral("volume"), 10, false, QString()));
    QCOMPARE(left.calls, 5);
    QCOMPARE(right.calls, 6);
}

void TestOsdController::showWithNoHostFails()
{
    QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("no OSD host attached")));
    OsdController controller;
    QVERIFY(!controller.show(QStringLiteral("volume"), 50, false, QString()));
}

void TestOsdController::aCommandShowsItsOwnChange()
{
    const QString keyboard = QStringLiteral("keyboard");
    OsdController controller;
    QVERIFY(!controller.takeExpected(keyboard, 33));
    controller.expect(keyboard, 33);
    controller.expect(QStringLiteral("brightness"), 33);
    controller.expect(keyboard, 67);
    controller.expect(keyboard, 100);
    // The service told only the second change: that ends the wait for the first.
    QVERIFY(controller.takeExpected(keyboard, 67));
    QVERIFY(!controller.takeExpected(keyboard, 33));
    QVERIFY(!controller.takeExpected(keyboard, 67));
    controller.forgetExpected(keyboard);
    QVERIFY(!controller.takeExpected(keyboard, 100));
    QVERIFY(controller.takeExpected(QStringLiteral("brightness"), 33));
    // Without an answer the wait ends.
    controller.expect(keyboard, 33);
    QTest::qWait(OsdController::kAnswerMs + 50);
    QVERIFY(!controller.takeExpected(keyboard, 33));
}

void TestOsdController::deadHostsAreDropped()
{
    // A hot reload destroys every host; the controller outlives them and
    // must neither dereference nor count the corpse.
    OsdController controller;
    auto host = std::make_unique<FakeHost>();
    controller.attachHost(host.get());
    QCOMPARE(controller.hostCount(), 1);
    host.reset();
    QCOMPARE(controller.hostCount(), 0);
    QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("no OSD host attached")));
    QVERIFY(!controller.show(QStringLiteral("volume"), 50, false, QString()));
}

QTEST_GUILESS_MAIN(TestOsdController)

#include "test_osd_controller.moc"
