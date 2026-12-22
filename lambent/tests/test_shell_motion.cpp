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

#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusVariant>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTest>
#include <QTimer>
#include <QVariant>

#include <utility>

using namespace PhosphorShellApp;

namespace {

const QString FakeMotionPortalService = QStringLiteral("org.phosphor_works.Test.MotionSettings");
const QString FakeMotionPortalPath = QStringLiteral("/org/freedesktop/portal/desktop");

} // namespace

class FakeMotionSettingsPortal : public QObject, protected QDBusContext
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.Settings")
public:
    uint reducedMotion = 1u;
    bool enableAnimations = true;
    bool rejectReadOne = false;
    int delayMs = 0;
    int readOneCalls = 0;
    int readCalls = 0;

    void emitSettingChanged(const QString& ns, const QString& key, const QVariant& value)
    {
        Q_EMIT SettingChanged(ns, key, QDBusVariant(value));
    }

public Q_SLOTS:
    QDBusVariant ReadOne(const QString& ns, const QString& key)
    {
        ++readOneCalls;
        if (rejectReadOne) {
            sendErrorReply(QDBusError::UnknownMethod, QStringLiteral("No such method ReadOne"));
            return {};
        }
        answer(ns, key, /*doubleWrap=*/false);
        return {};
    }

    QDBusVariant Read(const QString& ns, const QString& key)
    {
        ++readCalls;
        answer(ns, key, /*doubleWrap=*/true);
        return {};
    }

Q_SIGNALS:
    void SettingChanged(const QString& ns, const QString& key, const QDBusVariant& value);

private:
    void answer(const QString& ns, const QString& key, bool doubleWrap)
    {
        setDelayedReply(true);
        const QDBusMessage request = message();
        QDBusConnection bus = connection();
        const uint capturedReduced = reducedMotion;
        const bool capturedEnable = enableAnimations;
        auto send = [request, bus, ns, key, doubleWrap, capturedReduced, capturedEnable]() mutable {
            QVariant value;
            if (ns == QLatin1String("org.freedesktop.appearance") && key == QLatin1String("reduced-motion")) {
                value = QVariant::fromValue(capturedReduced);
            } else if (ns == QLatin1String("org.gnome.desktop.interface")
                       && key == QLatin1String("enable-animations")) {
                value = QVariant::fromValue(capturedEnable);
            } else {
                bus.send(request.createErrorReply(QStringLiteral("org.freedesktop.portal.Error.NotFound"),
                                                  QStringLiteral("Requested setting not found")));
                return;
            }
            const QDBusVariant payload =
                doubleWrap ? QDBusVariant(QVariant::fromValue(QDBusVariant(value))) : QDBusVariant(value);
            bus.send(request.createReply(QVariant::fromValue(payload)));
        };
        if (delayMs > 0) {
            QTimer::singleShot(delayMs, this, std::move(send));
        } else {
            send();
        }
    }
};

class TestShellMotion : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // PHOSPHOR_REDUCED_MOTION is process-global. Clear it before and after
    // every slot so host environment values and earlier slots never leak into
    // tests that exercise the live D-Bus portal path.
    void init()
    {
        qunsetenv("PHOSPHOR_REDUCED_MOTION");
    }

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
        QTest::newRow("appearance unknown value") << appearance << reducedMotionKey << QVariant(2u) << true << false;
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

    void readPortalUsesReadOneAndFallsBackToReadOnV1Portal()
    {
        QDBusConnection clientBus = QDBusConnection::sessionBus();
        QDBusConnection portalBus =
            QDBusConnection::connectToBus(QDBusConnection::SessionBus, QStringLiteral("motion-portal"));
        auto disconnectBus = qScopeGuard([&portalBus]() {
            QDBusConnection::disconnectFromBus(portalBus.name());
        });
        QVERIFY(clientBus.isConnected());
        QVERIFY(portalBus.isConnected());

        FakeMotionSettingsPortal portal;
        QVERIFY(portalBus.registerService(FakeMotionPortalService));
        auto unregisterService = qScopeGuard([&portalBus]() {
            portalBus.unregisterService(FakeMotionPortalService);
        });
        QVERIFY(portalBus.registerObject(FakeMotionPortalPath, &portal,
                                         QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllSignals));
        auto unregisterObject = qScopeGuard([&portalBus]() {
            portalBus.unregisterObject(FakeMotionPortalPath);
        });

        // v2 portal: uses ReadOne (single-wrapped), never calls Read.
        {
            ShellMotion motion(clientBus, FakeMotionPortalService);
            QTRY_VERIFY(motion.reducedMotion());
            QTRY_COMPARE(portal.readOneCalls, 2);
            QCOMPARE(portal.readCalls, 0);
        }

        // Legacy v1 portal (ReadOne -> UnknownMethod): falls back to Read (double-wrapped).
        portal.rejectReadOne = true;
        portal.readOneCalls = 0;
        portal.readCalls = 0;
        {
            ShellMotion motion(clientBus, FakeMotionPortalService);
            QTRY_VERIFY(motion.reducedMotion());
            QTRY_COMPARE(portal.readOneCalls, 2);
            QTRY_COMPARE(portal.readCalls, 2);
        }

        // Generation guard: a live SettingChanged supersedes an in-flight ReadOne reply.
        portal.rejectReadOne = false;
        portal.reducedMotion = 1u;
        portal.enableAnimations = true;
        portal.delayMs = 150;
        portal.readOneCalls = 0;
        portal.readCalls = 0;
        {
            ShellMotion motion(clientBus, FakeMotionPortalService);
            QTRY_COMPARE(portal.readOneCalls, 2);
            // Live SettingChanged arrives before the delayed ReadOne reply.
            portal.emitSettingChanged(QStringLiteral("org.freedesktop.appearance"), QStringLiteral("reduced-motion"),
                                      QVariant(0u));
            // Wait past delayMs so the stale ReadOne reply (1u) arrives and must be ignored.
            QTest::qWait(250);
            QCOMPARE(motion.reducedMotion(), false);
        }
    }
};

QTEST_GUILESS_MAIN(TestShellMotion)

#include "test_shell_motion.moc"
