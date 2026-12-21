// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "IdleController.h"

#include <PhosphorPaths/SuiteDirectories.h>
#include <PhosphorServiceIdle/IdleService.h>

#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QVariantList>
#include <QVariantMap>

namespace {

struct RecordedPowerBackend
{
    bool available = true;
    QList<bool> allPowerCalls;
    QList<QPair<QString, bool>> singlePowerCalls;

    [[nodiscard]] PhosphorShellApp::IdleController::PowerBackend make()
    {
        return PhosphorShellApp::IdleController::PowerBackend{
            .isAvailable =
                [this]() {
                    return available;
                },
            .setAllPower =
                [this](bool on) {
                    allPowerCalls.append(on);
                    return available;
                },
            .setOutputPower =
                [this](const QString& screen, bool on) {
                    singlePowerCalls.append({screen, on});
                    return available;
                },
        };
    }
};

} // namespace

class TestIdleController final : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        PhosphorPaths::setAppDirectoryName(QStringLiteral("lambent"));
    }

    void defaultStagesLockDpmsAndResumeWake()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        RecordedPowerBackend power;

        PhosphorShellApp::IdleController ctrl(dir.filePath(QStringLiteral("idle.json")), power.make());
        QVERIFY(ctrl.isOutputPowerAvailable());
        QVERIFY(!ctrl.hasUserConfig());
        QCOMPARE(ctrl.lockTimeoutSec(), PhosphorShellApp::IdleController::DefaultLockTimeoutSec);
        QCOMPARE(ctrl.dpmsTimeoutSec(), PhosphorShellApp::IdleController::DefaultDpmsTimeoutSec);

        const QVariantList stages = ctrl.stages();
        QCOMPARE(stages.size(), 2);
        QCOMPARE(stages[0].toMap().value(PhosphorServiceIdle::StageKey::Name).toString(), QStringLiteral("lock"));
        QCOMPARE(stages[0].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 300000);
        QCOMPARE(stages[1].toMap().value(PhosphorServiceIdle::StageKey::Name).toString(), QStringLiteral("dpms"));
        QCOMPARE(stages[1].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 600000);

        QSignalSpy lockSpy(&ctrl, &PhosphorShellApp::IdleController::lockRequested);
        QSignalSpy dpmsSpy(&ctrl, &PhosphorShellApp::IdleController::dpmsOffChanged);

        // Stage 1 triggers lock only.
        ctrl.handleStageReached(1);
        QCOMPARE(lockSpy.count(), 1);
        QVERIFY(!ctrl.isDpmsOff());
        QVERIFY(power.allPowerCalls.isEmpty());

        // Stage 2 turns displays off through OutputPowerManager backend.
        ctrl.handleStageReached(2);
        QCOMPARE(lockSpy.count(), 1);
        QVERIFY(ctrl.isDpmsOff());
        QCOMPARE(dpmsSpy.count(), 1);
        QCOMPARE(power.allPowerCalls, QList<bool>{false});

        // Activity resume wakes outputs back up.
        ctrl.handleResumed();
        QVERIFY(!ctrl.isDpmsOff());
        QCOMPARE(dpmsSpy.count(), 2);
        QCOMPARE(power.allPowerCalls, (QList<bool>{false, true}));

        // Duplicate resume does not re-issue unnecessary DPMS wake calls.
        ctrl.handleResumed();
        QCOMPARE(power.allPowerCalls.size(), 2);
    }

    void equalTimeoutsRunBothActionsAndZeroDisablesStages()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString cfgPath = dir.filePath(QStringLiteral("idle.json"));
        RecordedPowerBackend power;

        PhosphorShellApp::IdleController ctrl(cfgPath, power.make());
        ctrl.setLockTimeoutSec(120);
        ctrl.setDpmsTimeoutSec(120);
        QVERIFY(ctrl.hasUserConfig());
        QCOMPARE(ctrl.stages().size(), 2);

        QSignalSpy lockSpy(&ctrl, &PhosphorShellApp::IdleController::lockRequested);
        // Jumping directly to stage 2 must still execute stage 1 ("lock") and stage 2 ("dpms").
        ctrl.handleStageReached(2);
        QCOMPARE(lockSpy.count(), 1);
        QVERIFY(ctrl.isDpmsOff());
        QCOMPARE(power.allPowerCalls, QList<bool>{false});

        // Disabling DPMS (0) while screens are off wakes them immediately and drops the DPMS stage.
        ctrl.setDpmsTimeoutSec(0);
        QVERIFY(!ctrl.isDpmsOff());
        QCOMPARE(power.allPowerCalls, (QList<bool>{false, true}));
        QCOMPARE(ctrl.stages().size(), 1);
        QCOMPARE(ctrl.stages().first().toMap().value(PhosphorServiceIdle::StageKey::Name).toString(),
                 QStringLiteral("lock"));

        // Setting lock timeout to 0 clears the ladder completely.
        ctrl.setLockTimeoutSec(0);
        QVERIFY(ctrl.stages().isEmpty());

        // Persisted JSON reloads cleanly in a new controller instance.
        PhosphorShellApp::IdleController reloaded(cfgPath, power.make());
        QVERIFY(reloaded.hasUserConfig());
        QCOMPARE(reloaded.lockTimeoutSec(), 0);
        QCOMPARE(reloaded.dpmsTimeoutSec(), 0);
        QVERIFY(reloaded.stages().isEmpty());
    }

    void compositorOwnershipDisarmsDefaultsWithoutOverridingUserConfig()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString cfgPath = dir.filePath(QStringLiteral("idle.json"));
        RecordedPowerBackend power;

        PhosphorShellApp::IdleController ctrl(cfgPath, power.make());
        QCOMPARE(ctrl.stages().size(), 2);

        // When Phosphor owns session idle and user has no idle.json, client ladder disarms.
        ctrl.setCompositorOwnsIdle(true);
        QVERIFY(ctrl.compositorOwnsIdle());
        QCOMPARE(ctrl.effectiveLockTimeoutSec(), 0);
        QCOMPARE(ctrl.effectiveDpmsTimeoutSec(), 0);
        QVERIFY(ctrl.stages().isEmpty());

        // Leaving Phosphor re-arms the default ladder.
        ctrl.setCompositorOwnsIdle(false);
        QCOMPARE(ctrl.stages().size(), 2);

        // Explicit user configuration overrides compositor deferral.
        ctrl.setCompositorOwnsIdle(true);
        QVERIFY(ctrl.stages().isEmpty());
        ctrl.setLockTimeoutSec(180);
        QVERIFY(ctrl.hasUserConfig());
        QCOMPARE(ctrl.effectiveLockTimeoutSec(), 180);
        QCOMPARE(ctrl.stages().size(), 2);
    }

    void invalidConfigFallsBackToDefaultsAndProductionCtorIsSafeOffscreen()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString cfgPath = dir.filePath(QStringLiteral("idle.json"));
        {
            QFile f(cfgPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("{ not valid json");
        }

        RecordedPowerBackend power;
        PhosphorShellApp::IdleController ctrl(cfgPath, power.make());
        QVERIFY(!ctrl.hasUserConfig());
        QCOMPARE(ctrl.lockTimeoutSec(), PhosphorShellApp::IdleController::DefaultLockTimeoutSec);
        QCOMPARE(ctrl.dpmsTimeoutSec(), PhosphorShellApp::IdleController::DefaultDpmsTimeoutSec);

        // Production constructor wires real PhosphorWayland::OutputPowerManager safely on offscreen QPA.
        PhosphorShellApp::IdleController prod;
        QVERIFY(!prod.isOutputPowerAvailable());
        QVERIFY(!prod.setAllOutputsPower(false));
    }

    void dpmsFailureReloadInvarianceWakeAndReentrantInhibit()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString cfgPath = dir.filePath(QStringLiteral("idle.json"));
        RecordedPowerBackend power;
        power.available = false;

        PhosphorShellApp::IdleController ctrl(cfgPath, power.make());
        QSignalSpy lockSpy(&ctrl, &PhosphorShellApp::IdleController::lockRequested);
        QSignalSpy dpmsSpy(&ctrl, &PhosphorShellApp::IdleController::dpmsOffChanged);

        // Stage 1 triggers lock. Unchanged reloadConfig() must not reset stage tracking or re-emit lockRequested().
        ctrl.handleStageReached(1);
        QCOMPARE(lockSpy.count(), 1);
        ctrl.reloadConfig();
        ctrl.handleStageReached(1);
        QCOMPARE(lockSpy.count(), 1);

        // When setAllOutputsPower(false) fails, dpmsOff stays false and dpmsOffChanged does not fire.
        ctrl.handleStageReached(2);
        QVERIFY(!ctrl.isDpmsOff());
        QCOMPARE(dpmsSpy.count(), 0);
        QCOMPARE(power.allPowerCalls, QList<bool>{false});

        // Reset and succeed with DPMS off, then wake explicitly via wakeOutputsFromIdle().
        ctrl.handleResumed();
        power.available = true;
        power.allPowerCalls.clear();
        ctrl.handleStageReached(2);
        QVERIFY(ctrl.isDpmsOff());
        QCOMPARE(dpmsSpy.count(), 1);
        QCOMPARE(power.allPowerCalls, QList<bool>{false});

        ctrl.wakeOutputsFromIdle();
        QVERIFY(!ctrl.isDpmsOff());
        QCOMPARE(dpmsSpy.count(), 2);
        QCOMPARE(power.allPowerCalls, (QList<bool>{false, true}));

        // Re-entrant inhibit() inside lockRequested must abort stage 2 DPMS.
        ctrl.handleResumed();
        power.allPowerCalls.clear();
        int cookie = 0;
        const QMetaObject::Connection conn =
            QObject::connect(&ctrl, &PhosphorShellApp::IdleController::lockRequested, &ctrl, [&ctrl, &cookie]() {
                cookie = ctrl.inhibit();
            });
        ctrl.handleStageReached(2);
        QObject::disconnect(conn);
        QVERIFY(cookie != 0);
        QVERIFY(ctrl.isInhibited());
        QVERIFY(!ctrl.isDpmsOff());
        QVERIFY(power.allPowerCalls.isEmpty());
        QVERIFY(ctrl.release(cookie));

        // When dpmsTimeoutSec < lockTimeoutSec, stages are sorted with DPMS first.
        // An unchanged reloadConfig() must match that sorted order and avoid re-running stage 1.
        ctrl.handleResumed();
        power.allPowerCalls.clear();
        ctrl.setLockTimeoutSec(600);
        ctrl.setDpmsTimeoutSec(120);
        QCOMPARE(ctrl.stages().size(), 2);
        QCOMPARE(ctrl.stages()[0].toMap().value(PhosphorServiceIdle::StageKey::Name).toString(),
                 QStringLiteral("dpms"));
        QCOMPARE(ctrl.stages()[1].toMap().value(PhosphorServiceIdle::StageKey::Name).toString(),
                 QStringLiteral("lock"));
        ctrl.handleStageReached(1);
        QVERIFY(ctrl.isDpmsOff());
        QCOMPARE(power.allPowerCalls, QList<bool>{false});
        ctrl.reloadConfig();
        ctrl.handleStageReached(1);
        QCOMPARE(power.allPowerCalls, QList<bool>{false});
    }
};

QTEST_MAIN(TestIdleController)
#include "test_idle_controller.moc"
