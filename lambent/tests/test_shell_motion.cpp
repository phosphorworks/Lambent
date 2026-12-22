// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The shell's motion root: the settle spring is registered under its
// profile path with a spring curve, the QML defaults publish and
// unpublish cleanly, and the portal's two motion keys decode to the
// reduced-motion verdict the theme expects.

#include "ShellMotion.h"

#include <PhosphorAnimation/PhosphorCurve.h>
#include <PhosphorAnimation/Profile.h>

#include <QDBusVariant>
#include <QSignalSpy>
#include <QTest>
#include <QVariant>

using namespace PhosphorShellApp;

class TestShellMotion : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // Every slot that constructs a ShellMotion sets PHOSPHOR_REDUCED_MOTION,
    // which is process-global. (portalKeysDecode and its _data build no
    // ShellMotion and set nothing.)
    // Without this the last value written leaked into whatever ran next, and
    // the suite only stayed correct because Qt runs private slots in
    // declaration order and the one slot that sets "1" resets it by hand.
    // Restoring here removes the dependency on that ordering.
    void cleanup()
    {
        qunsetenv("PHOSPHOR_REDUCED_MOTION");
    }

    void settleIsASpringAtItsPath()
    {
        qputenv("PHOSPHOR_REDUCED_MOTION", "0");
        ShellMotion motion;
        const auto profile = motion.profileRegistry()->resolve(ShellMotion::settlePath());
        QVERIFY(profile.has_value());
        QVERIFY(profile->curve);
        QCOMPARE(profile->curve->typeId(), QStringLiteral("spring"));
        QCOMPARE(profile->effectiveDuration(), 250.0);
        // Inheritance-aware resolution (what a Behavior binding uses) lands
        // on the same curve.
        const auto resolved = motion.profileRegistry()->resolveWithInheritance(ShellMotion::settlePath());
        QVERIFY(resolved.curve);
        QCOMPARE(resolved.curve->typeId(), QStringLiteral("spring"));
    }

    void publishInstallsAndClearsTheDefaults()
    {
        qputenv("PHOSPHOR_REDUCED_MOTION", "0");
        {
            ShellMotion motion;
            QVERIFY(PhosphorAnimation::PhosphorProfileRegistry::defaultRegistry() == nullptr);
            motion.publish();
            QCOMPARE(PhosphorAnimation::PhosphorProfileRegistry::defaultRegistry(), motion.profileRegistry());
            QCOMPARE(PhosphorAnimation::PhosphorCurve::defaultRegistry(), motion.curveRegistry());
            motion.publish(); // idempotent
            QCOMPARE(PhosphorAnimation::PhosphorProfileRegistry::defaultRegistry(), motion.profileRegistry());
        }
        // Destruction unpublishes.
        QVERIFY(PhosphorAnimation::PhosphorProfileRegistry::defaultRegistry() == nullptr);
        QVERIFY(PhosphorAnimation::PhosphorCurve::defaultRegistry() == nullptr);
    }

    void environmentOverrideWins()
    {
        qputenv("PHOSPHOR_REDUCED_MOTION", "1");
        ShellMotion reduced;
        QVERIFY(reduced.reducedMotion());
        qputenv("PHOSPHOR_REDUCED_MOTION", "0");
        ShellMotion full;
        QVERIFY(!full.reducedMotion());
    }

    void portalKeysDecode_data()
    {
        QTest::addColumn<QString>("ns");
        QTest::addColumn<QString>("key");
        QTest::addColumn<QVariant>("value");
        QTest::addColumn<bool>("known");
        QTest::addColumn<bool>("reduced");

        const QString appearance = QStringLiteral("org.freedesktop.appearance");
        const QString reducedMotionKey = QStringLiteral("reduced-motion");
        const QString gnome = QStringLiteral("org.gnome.desktop.interface");
        const QString gnomeKey = QStringLiteral("enable-animations");
        const QString kde = QStringLiteral("org.kde.kdeglobals.KDE");
        const QString kdeKey = QStringLiteral("AnimationDurationFactor");

        QTest::newRow("appearance no preference") << appearance << reducedMotionKey << QVariant(0u) << true << false;
        QTest::newRow("appearance reduced") << appearance << reducedMotionKey << QVariant(1u) << true << true;
        QTest::newRow("appearance wrapped")
            << appearance << reducedMotionKey << QVariant::fromValue(QDBusVariant(QVariant(1u))) << true << true;
        QTest::newRow("appearance double wrapped")
            << appearance << reducedMotionKey
            << QVariant::fromValue(QDBusVariant(QVariant::fromValue(QDBusVariant(QVariant(0u))))) << true << false;
        QTest::newRow("appearance unknown value") << appearance << reducedMotionKey << QVariant(2u) << false << false;
        QTest::newRow("appearance signed int rejected")
            << appearance << reducedMotionKey << QVariant(1) << false << false;
        QTest::newRow("appearance wrong type")
            << appearance << reducedMotionKey << QVariant(QStringLiteral("1")) << false << false;
        QVariant deepWrapped(1u);
        for (int i = 0; i < 5; ++i) {
            deepWrapped = QVariant::fromValue(QDBusVariant(deepWrapped));
        }
        QTest::newRow("appearance over-wrapped rejected")
            << appearance << reducedMotionKey << deepWrapped << false << false;
        QTest::newRow("gnome off") << gnome << gnomeKey << QVariant(false) << true << true;
        QTest::newRow("gnome on") << gnome << gnomeKey << QVariant(true) << true << false;
        QTest::newRow("gnome string rejected")
            << gnome << gnomeKey << QVariant(QStringLiteral("false")) << false << false;
        QTest::newRow("gnome int rejected") << gnome << gnomeKey << QVariant(0) << false << false;
        QTest::newRow("kde ignored") << kde << kdeKey << QVariant(0.0) << false << false;
        QTest::newRow("other key") << appearance << QStringLiteral("color-scheme") << QVariant(1u) << false << false;
    }

    void portalKeysDecode()
    {
        QFETCH(QString, ns);
        QFETCH(QString, key);
        QFETCH(QVariant, value);
        QFETCH(bool, known);
        QFETCH(bool, reduced);
        const auto verdict = ShellMotion::reducedMotionFor(ns, key, value);
        QCOMPARE(verdict.has_value(), known);
        if (known) {
            QCOMPARE(*verdict, reduced);
        }
    }

    void appearancePrecedenceOverGnomeRegardlessOfArrivalOrder()
    {
        const QString appearance = QStringLiteral("org.freedesktop.appearance");
        const QString reducedMotionKey = QStringLiteral("reduced-motion");
        const QString gnome = QStringLiteral("org.gnome.desktop.interface");
        const QString gnomeKey = QStringLiteral("enable-animations");

        // Order A: appearance arrives first (no preference), then GNOME (animations disabled).
        // Standard freedesktop appearance wins.
        qputenv("PHOSPHOR_REDUCED_MOTION", "0");
        {
            ShellMotion motion;
            QSignalSpy spy(&motion, &ShellMotion::reducedMotionChanged);
            motion.applyPortalSetting(appearance, reducedMotionKey, QVariant(0u));
            QCOMPARE(motion.reducedMotion(), false);
            motion.applyPortalSetting(gnome, gnomeKey, QVariant(false));
            QCOMPARE(motion.reducedMotion(), false);
            QCOMPARE(spy.count(), 0);

            // Live change on appearance takes effect immediately.
            motion.applyPortalSetting(appearance, reducedMotionKey, QVariant(1u));
            QCOMPARE(motion.reducedMotion(), true);
            QCOMPARE(spy.count(), 1);
        }

        // Order B: GNOME arrives first (animations disabled), then appearance (no preference).
        // Appearance overrides GNOME cleanly.
        {
            ShellMotion motion;
            QSignalSpy spy(&motion, &ShellMotion::reducedMotionChanged);
            motion.applyPortalSetting(gnome, gnomeKey, QVariant(false));
            QCOMPARE(motion.reducedMotion(), true);
            QCOMPARE(spy.count(), 1);

            motion.applyPortalSetting(appearance, reducedMotionKey, QVariant(0u));
            QCOMPARE(motion.reducedMotion(), false);
            QCOMPARE(spy.count(), 2);

            // Subsequent GNOME updates do not override an active appearance preference.
            motion.applyPortalSetting(gnome, gnomeKey, QVariant(true));
            QCOMPARE(motion.reducedMotion(), false);
            QCOMPARE(spy.count(), 2);
        }
    }
};

QTEST_GUILESS_MAIN(TestShellMotion)

#include "test_shell_motion.moc"
