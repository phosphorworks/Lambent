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
    bool dimAvailable = true;
    bool suspendInhibited = false;
    bool suspendResult = true;
    QList<bool> allPowerCalls;
    QList<QPair<QString, bool>> singlePowerCalls;
    QList<bool> dimCalls;
    int suspendCalls = 0;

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
            .setDimmed =
                [this](bool dimmed) {
                    dimCalls.append(dimmed);
                    return dimAvailable;
                },
            .requestSuspend =
                [this]() {
                    ++suspendCalls;
                    return suspendResult;
                },
            .isSuspendInhibited =
                [this]() {
                    return suspendInhibited;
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

    void defaultStagesDimLockDpmsSuspendAndResumeWake()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        RecordedPowerBackend power;

        PhosphorShellApp::IdleController ctrl(dir.filePath(QStringLiteral("idle.json")), power.make());
        // The span of the shared table itself, not a copy of it.
        QCOMPARE(ctrl.config().rules().data(), PhosphorShellApp::IdleSettings::Rules.data());
        QCOMPARE(ctrl.config().rules().size(), PhosphorShellApp::IdleSettings::Rules.size());
        QVERIFY(ctrl.isOutputPowerAvailable());
        QVERIFY(!ctrl.hasUserConfig());
        QVERIFY(!ctrl.isOnBattery());
        QCOMPARE(ctrl.dimTimeoutSec(), PhosphorShellApp::IdleController::DefaultAcDimTimeoutSec);
        QCOMPARE(ctrl.lockTimeoutSec(), PhosphorShellApp::IdleController::DefaultLockTimeoutSec);
        QCOMPARE(ctrl.dpmsTimeoutSec(), PhosphorShellApp::IdleController::DefaultDpmsTimeoutSec);
        QCOMPARE(ctrl.suspendTimeoutSec(), PhosphorShellApp::IdleController::DefaultAcSuspendTimeoutSec);

        const QVariantList stages = ctrl.stages();
        QCOMPARE(stages.size(), 4);
        QCOMPARE(stages[0].toMap().value(PhosphorServiceIdle::StageKey::Name).toString(), QStringLiteral("dim"));
        QCOMPARE(stages[0].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 240000);
        QCOMPARE(stages[1].toMap().value(PhosphorServiceIdle::StageKey::Name).toString(), QStringLiteral("lock"));
        QCOMPARE(stages[1].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 300000);
        QCOMPARE(stages[2].toMap().value(PhosphorServiceIdle::StageKey::Name).toString(), QStringLiteral("dpms"));
        QCOMPARE(stages[2].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 600000);
        QCOMPARE(stages[3].toMap().value(PhosphorServiceIdle::StageKey::Name).toString(), QStringLiteral("suspend"));
        QCOMPARE(stages[3].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 1800000);

        QSignalSpy dimSpy(&ctrl, &PhosphorShellApp::IdleController::dimRequested);
        QSignalSpy dimmedSpy(&ctrl, &PhosphorShellApp::IdleController::dimmedChanged);
        QSignalSpy lockSpy(&ctrl, &PhosphorShellApp::IdleController::lockRequested);
        QSignalSpy dpmsSpy(&ctrl, &PhosphorShellApp::IdleController::dpmsOffChanged);
        QSignalSpy suspendSpy(&ctrl, &PhosphorShellApp::IdleController::suspendRequested);

        // Stage 1 triggers screen dim only.
        ctrl.handleStageReached(1);
        QCOMPARE(dimSpy.count(), 1);
        QVERIFY(ctrl.isDimmed());
        QCOMPARE(dimmedSpy.count(), 1);
        QCOMPARE(power.dimCalls, QList<bool>{true});
        QCOMPARE(lockSpy.count(), 0);
        QVERIFY(!ctrl.isDpmsOff());
        QCOMPARE(power.suspendCalls, 0);

        // Stage 2 triggers lock only.
        ctrl.handleStageReached(2);
        QCOMPARE(lockSpy.count(), 1);
        QVERIFY(!ctrl.isDpmsOff());
        QVERIFY(power.allPowerCalls.isEmpty());
        QCOMPARE(power.suspendCalls, 0);

        // Stage 3 turns displays off through OutputPowerManager backend.
        ctrl.handleStageReached(3);
        QCOMPARE(lockSpy.count(), 1);
        QVERIFY(ctrl.isDpmsOff());
        QCOMPARE(dpmsSpy.count(), 1);
        QCOMPARE(power.allPowerCalls, QList<bool>{false});
        QCOMPARE(power.suspendCalls, 0);

        // Stage 4 triggers idle auto-suspend.
        ctrl.handleStageReached(4);
        QCOMPARE(suspendSpy.count(), 1);
        QCOMPARE(power.suspendCalls, 1);

        // Activity resume restores brightness and wakes outputs back up.
        ctrl.handleResumed();
        QVERIFY(!ctrl.isDimmed());
        QCOMPARE(dimmedSpy.count(), 2);
        QCOMPARE(power.dimCalls, (QList<bool>{true, false}));
        QVERIFY(!ctrl.isDpmsOff());
        QCOMPARE(dpmsSpy.count(), 2);
        QCOMPARE(power.allPowerCalls, (QList<bool>{false, true}));

        // Duplicate resume does not re-issue unnecessary dim or DPMS wake calls.
        ctrl.handleResumed();
        QCOMPARE(power.dimCalls.size(), 2);
        QCOMPARE(power.allPowerCalls.size(), 2);

        // After resume, a new idle cycle re-triggers all stages cleanly.
        ctrl.handleStageReached(4);
        QCOMPARE(dimSpy.count(), 2);
        QCOMPARE(lockSpy.count(), 2);
        QVERIFY(ctrl.isDimmed());
        QVERIFY(ctrl.isDpmsOff());
        QCOMPARE(suspendSpy.count(), 2);
        QCOMPARE(power.suspendCalls, 2);
    }

    void acAndBatteryProfileSwitchingAndPersistence()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString cfgPath = dir.filePath(QStringLiteral("idle.json"));
        RecordedPowerBackend power;

        PhosphorShellApp::IdleController ctrl(cfgPath, power.make());
        QSignalSpy onBatterySpy(&ctrl, &PhosphorShellApp::IdleController::onBatteryChanged);
        QSignalSpy timeoutsSpy(&ctrl, &PhosphorShellApp::IdleController::timeoutsChanged);
        QSignalSpy stagesSpy(&ctrl, &PhosphorShellApp::IdleController::stagesChanged);

        // Switching to battery immediately reconfigures IdleService stages to tighter battery defaults.
        ctrl.setOnBattery(true);
        QVERIFY(ctrl.isOnBattery());
        QCOMPARE(onBatterySpy.count(), 1);
        QCOMPARE(timeoutsSpy.count(), 1);
        QCOMPARE(stagesSpy.count(), 1);
        QCOMPARE(ctrl.dimTimeoutSec(), PhosphorShellApp::IdleController::DefaultBatteryDimTimeoutSec);
        QCOMPARE(ctrl.lockTimeoutSec(), PhosphorShellApp::IdleController::DefaultBatteryLockTimeoutSec);
        QCOMPARE(ctrl.dpmsTimeoutSec(), PhosphorShellApp::IdleController::DefaultBatteryDpmsTimeoutSec);
        QCOMPARE(ctrl.suspendTimeoutSec(), PhosphorShellApp::IdleController::DefaultBatterySuspendTimeoutSec);

        const QVariantList batteryStages = ctrl.stages();
        QCOMPARE(batteryStages.size(), 4);
        QCOMPARE(batteryStages[0].toMap().value(PhosphorServiceIdle::StageKey::Name).toString(), QStringLiteral("dim"));
        QCOMPARE(batteryStages[0].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 120000);
        QCOMPARE(batteryStages[1].toMap().value(PhosphorServiceIdle::StageKey::Name).toString(),
                 QStringLiteral("lock"));
        QCOMPARE(batteryStages[1].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 180000);
        QCOMPARE(batteryStages[2].toMap().value(PhosphorServiceIdle::StageKey::Name).toString(),
                 QStringLiteral("dpms"));
        QCOMPARE(batteryStages[2].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 300000);
        QCOMPARE(batteryStages[3].toMap().value(PhosphorServiceIdle::StageKey::Name).toString(),
                 QStringLiteral("suspend"));
        QCOMPARE(batteryStages[3].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 600000);

        // Customize both profiles independently and verify persistence.
        ctrl.setAcDimTimeoutSec(180);
        ctrl.setAcLockTimeoutSec(360);
        ctrl.setAcDpmsTimeoutSec(720);
        ctrl.setAcSuspendTimeoutSec(0);
        ctrl.setBatteryDimTimeoutSec(60);
        ctrl.setBatteryLockTimeoutSec(90);
        ctrl.setBatteryDpmsTimeoutSec(150);
        ctrl.setBatterySuspendTimeoutSec(300);

        // While on battery, active stages reflect the battery profile (4 stages).
        QCOMPARE(ctrl.stages().size(), 4);
        QCOMPARE(ctrl.stages()[3].toMap().value(PhosphorServiceIdle::StageKey::TimeoutMs).toLongLong(), 300000);

        // Switching back to AC immediately reflects the AC profile (suspend disabled -> 3 stages).
        ctrl.setOnBattery(false);
        QCOMPARE(ctrl.stages().size(), 3);
        QCOMPARE(ctrl.dimTimeoutSec(), 180);
        QCOMPARE(ctrl.lockTimeoutSec(), 360);
        QCOMPARE(ctrl.dpmsTimeoutSec(), 720);
        QCOMPARE(ctrl.suspendTimeoutSec(), 0);

        // Persisted JSON reloads both AC and battery profiles cleanly.
        PhosphorShellApp::IdleController reloaded(cfgPath, power.make());
        QVERIFY(reloaded.hasUserConfig());
        QCOMPARE(reloaded.acDimTimeoutSec(), 180);
        QCOMPARE(reloaded.acLockTimeoutSec(), 360);
        QCOMPARE(reloaded.acDpmsTimeoutSec(), 720);
        QCOMPARE(reloaded.acSuspendTimeoutSec(), 0);
        QCOMPARE(reloaded.batteryDimTimeoutSec(), 60);
        QCOMPARE(reloaded.batteryLockTimeoutSec(), 90);
        QCOMPARE(reloaded.batteryDpmsTimeoutSec(), 150);
        QCOMPARE(reloaded.batterySuspendTimeoutSec(), 300);
    }

    void suspendInhibitionAndZeroDisable()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        RecordedPowerBackend power;
        power.suspendInhibited = true;

        PhosphorShellApp::IdleController ctrl(dir.filePath(QStringLiteral("idle.json")), power.make());
        QVERIFY(ctrl.isSuspendInhibited());

        QSignalSpy lockSpy(&ctrl, &PhosphorShellApp::IdleController::lockRequested);
        QSignalSpy suspendSpy(&ctrl, &PhosphorShellApp::IdleController::suspendRequested);
        QSignalSpy suspendInhibitSpy(&ctrl, &PhosphorShellApp::IdleController::suspendInhibitedChanged);

        // No-op notifySuspendInhibitedChanged() must not emit when state is unchanged.
        ctrl.notifySuspendInhibitedChanged();
        QCOMPARE(suspendInhibitSpy.count(), 0);

        // Suspend inhibitor allows dim/lock/dpms to run, and defers the suspend stage.
        ctrl.handleStageReached(4);
        QVERIFY(ctrl.isDimmed());
        QCOMPARE(lockSpy.count(), 1);
        QVERIFY(ctrl.isDpmsOff());
        QCOMPARE(suspendSpy.count(), 0);
        QCOMPARE(power.suspendCalls, 0);

        // Releasing InhibitSuspend while still idle immediately fires the deferred suspend.
        power.suspendInhibited = false;
        ctrl.notifySuspendInhibitedChanged();
        QVERIFY(!ctrl.isSuspendInhibited());
        QCOMPARE(suspendInhibitSpy.count(), 1);
        QCOMPARE(suspendSpy.count(), 1);
        QCOMPARE(power.suspendCalls, 1);

        // Another no-op notification must not re-emit or re-suspend.
        ctrl.notifySuspendInhibitedChanged();
        QCOMPARE(suspendInhibitSpy.count(), 1);
        QCOMPARE(power.suspendCalls, 1);

        // User activity (handleResumed) while deferred clears the deferral so releasing
        // InhibitSuspend later does NOT unexpectedly suspend.
        ctrl.handleResumed();
        power.suspendInhibited = true;
        ctrl.notifySuspendInhibitedChanged();
        QCOMPARE(suspendInhibitSpy.count(), 2);
        ctrl.handleStageReached(4);
        QCOMPARE(power.suspendCalls, 1);

        ctrl.handleResumed();
        power.suspendInhibited = false;
        ctrl.notifySuspendInhibitedChanged();
        QCOMPARE(suspendInhibitSpy.count(), 3);
        QCOMPARE(suspendSpy.count(), 1);
        QCOMPARE(power.suspendCalls, 1);

        // Acquiring and releasing an idle cookie via inhibit()/release() toggles suspendInhibitedChanged.
        const int idleCookie = ctrl.inhibit();
        QVERIFY(idleCookie != 0);
        QVERIFY(ctrl.isSuspendInhibited());
        QCOMPARE(suspendInhibitSpy.count(), 4);
        QVERIFY(ctrl.release(idleCookie));
        QVERIFY(!ctrl.isSuspendInhibited());
        QCOMPARE(suspendInhibitSpy.count(), 5);

        // handleSystemResumed() wakes dimmed/DPMS outputs, preserves stages, and resets tracking for the next cycle.
        ctrl.handleStageReached(4);
        QCOMPARE(suspendSpy.count(), 2);
        QCOMPARE(power.suspendCalls, 2);
        QVERIFY(ctrl.isDimmed());
        QVERIFY(ctrl.isDpmsOff());
        ctrl.handleSystemResumed();
        QVERIFY(!ctrl.isDimmed());
        QVERIFY(!ctrl.isDpmsOff());
        QCOMPARE(ctrl.stages().size(), 4);

        // Re-acquiring suspend inhibition inside suspendInhibitedChanged() must not emit suspendRequested().
        power.suspendInhibited = true;
        ctrl.notifySuspendInhibitedChanged();
        ctrl.handleStageReached(4);
        QCOMPARE(suspendSpy.count(), 2);
        QCOMPARE(power.suspendCalls, 2);
        bool* suspendInhibitedFlag = &power.suspendInhibited;
        const QMetaObject::Connection reacquireConn = QObject::connect(
            &ctrl, &PhosphorShellApp::IdleController::suspendInhibitedChanged, &ctrl, [suspendInhibitedFlag]() {
                *suspendInhibitedFlag = true;
            });
        power.suspendInhibited = false;
        ctrl.notifySuspendInhibitedChanged();
        QObject::disconnect(reacquireConn);
        QCOMPARE(suspendSpy.count(), 2);
        QCOMPARE(power.suspendCalls, 2);

        // Re-entrant suspend inhibition inside suspendRequested() aborts requestSuspend().
        ctrl.handleResumed();
        power.suspendInhibited = false;
        ctrl.notifySuspendInhibitedChanged();
        const QMetaObject::Connection conn = QObject::connect(
            &ctrl, &PhosphorShellApp::IdleController::suspendRequested, &ctrl, [suspendInhibitedFlag]() {
                *suspendInhibitedFlag = true;
            });
        ctrl.handleStageReached(4);
        QObject::disconnect(conn);
        QCOMPARE(suspendSpy.count(), 3);
        QCOMPARE(power.suspendCalls, 2);

        // Setting suspendTimeoutSec to 0 removes the suspend stage completely.
        power.suspendInhibited = false;
        ctrl.notifySuspendInhibitedChanged();
        ctrl.setSuspendTimeoutSec(0);
        QCOMPARE(ctrl.stages().size(), 3);
        for (const QVariant& item : ctrl.stages()) {
            QVERIFY(item.toMap().value(PhosphorServiceIdle::StageKey::Name).toString() != QStringLiteral("suspend"));
        }
    }

    void equalTimeoutsRunAllActionsAndZeroDisablesStages()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString cfgPath = dir.filePath(QStringLiteral("idle.json"));
        RecordedPowerBackend power;

        PhosphorShellApp::IdleController ctrl(cfgPath, power.make());
        ctrl.setDimTimeoutSec(120);
        ctrl.setLockTimeoutSec(120);
        ctrl.setDpmsTimeoutSec(120);
        ctrl.setSuspendTimeoutSec(120);
        QVERIFY(ctrl.hasUserConfig());
        QCOMPARE(ctrl.stages().size(), 4);
        QCOMPARE(ctrl.stages()[0].toMap().value(PhosphorServiceIdle::StageKey::Name).toString(), QStringLiteral("dim"));
        QCOMPARE(ctrl.stages()[1].toMap().value(PhosphorServiceIdle::StageKey::Name).toString(),
                 QStringLiteral("lock"));
        QCOMPARE(ctrl.stages()[2].toMap().value(PhosphorServiceIdle::StageKey::Name).toString(),
                 QStringLiteral("dpms"));
        QCOMPARE(ctrl.stages()[3].toMap().value(PhosphorServiceIdle::StageKey::Name).toString(),
                 QStringLiteral("suspend"));

        QSignalSpy lockSpy(&ctrl, &PhosphorShellApp::IdleController::lockRequested);
        // Jumping directly to stage 4 must execute dim, lock, dpms, and suspend in order.
        ctrl.handleStageReached(4);
        QVERIFY(ctrl.isDimmed());
        QCOMPARE(lockSpy.count(), 1);
        QVERIFY(ctrl.isDpmsOff());
        QCOMPARE(power.allPowerCalls, QList<bool>{false});
        QCOMPARE(power.suspendCalls, 1);

        // Disabling dim (0) while dimmed restores brightness immediately and drops the dim stage.
        ctrl.setDimTimeoutSec(0);
        QVERIFY(!ctrl.isDimmed());
        QCOMPARE(power.dimCalls, (QList<bool>{true, false}));
        QCOMPARE(ctrl.stages().size(), 3);

        // Disabling DPMS (0) while screens are off wakes them immediately and drops the DPMS stage.
        ctrl.setDpmsTimeoutSec(0);
        QVERIFY(!ctrl.isDpmsOff());
        QCOMPARE(power.allPowerCalls, (QList<bool>{false, true}));
        QCOMPARE(ctrl.stages().size(), 2);

        // Setting remaining timeouts to 0 clears the ladder completely.
        ctrl.setSuspendTimeoutSec(0);
        ctrl.setLockTimeoutSec(0);
        QVERIFY(ctrl.stages().isEmpty());

        // Persisted JSON reloads cleanly in a new controller instance.
        PhosphorShellApp::IdleController reloaded(cfgPath, power.make());
        QVERIFY(reloaded.hasUserConfig());
        QCOMPARE(reloaded.dimTimeoutSec(), 0);
        QCOMPARE(reloaded.lockTimeoutSec(), 0);
        QCOMPARE(reloaded.dpmsTimeoutSec(), 0);
        QCOMPARE(reloaded.suspendTimeoutSec(), 0);
        QVERIFY(reloaded.stages().isEmpty());
    }

    void compositorOwnershipDisarmsDefaultsWithoutOverridingUserConfig()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString cfgPath = dir.filePath(QStringLiteral("idle.json"));
        RecordedPowerBackend power;

        PhosphorShellApp::IdleController ctrl(cfgPath, power.make());
        QCOMPARE(ctrl.stages().size(), 4);

        // When Phosphor owns session idle and user has no idle.json, client ladder disarms.
        ctrl.setCompositorOwnsIdle(true);
        QVERIFY(ctrl.compositorOwnsIdle());
        QCOMPARE(ctrl.effectiveDimTimeoutSec(), 0);
        QCOMPARE(ctrl.effectiveLockTimeoutSec(), 0);
        QCOMPARE(ctrl.effectiveDpmsTimeoutSec(), 0);
        QCOMPARE(ctrl.effectiveSuspendTimeoutSec(), 0);
        QVERIFY(ctrl.stages().isEmpty());

        // Leaving Phosphor re-arms the default ladder.
        ctrl.setCompositorOwnsIdle(false);
        QCOMPARE(ctrl.stages().size(), 4);

        // Explicit user configuration overrides compositor deferral.
        ctrl.setCompositorOwnsIdle(true);
        QVERIFY(ctrl.stages().isEmpty());
        ctrl.setLockTimeoutSec(180);
        QVERIFY(ctrl.hasUserConfig());
        QCOMPARE(ctrl.effectiveLockTimeoutSec(), 180);
        QCOMPARE(ctrl.stages().size(), 4);
    }

    void invalidConfigKeepsTheSettingsAndProductionCtorIsSafeOffscreen()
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
        QCOMPARE(ctrl.dimTimeoutSec(), PhosphorShellApp::IdleController::DefaultAcDimTimeoutSec);
        QCOMPARE(ctrl.lockTimeoutSec(), PhosphorShellApp::IdleController::DefaultLockTimeoutSec);
        QCOMPARE(ctrl.dpmsTimeoutSec(), PhosphorShellApp::IdleController::DefaultDpmsTimeoutSec);
        QCOMPARE(ctrl.suspendTimeoutSec(), PhosphorShellApp::IdleController::DefaultAcSuspendTimeoutSec);

        // Later, each mistake keeps the times from before, and the other changes count.
        const auto write = [&cfgPath](const QByteArray& text) {
            QFile f(cfgPath);
            return f.open(QIODevice::WriteOnly) && f.write(text) == text.size();
        };
        QVERIFY(write(R"({"ac": {"dimTimeoutSec": 70, "lockTimeoutSec": 80}})"));
        QSignalSpy changedSpy(&ctrl, &PhosphorShellApp::IdleController::timeoutsChanged);
        ctrl.config().load();
        QCOMPARE(changedSpy.count(), 1);
        QVERIFY(ctrl.hasUserConfig());
        QCOMPARE(ctrl.dimTimeoutSec(), 70);
        QVERIFY(write(R"({"ac": {"dimTimeoutSec": -1, "lockTimeoutSec": 90}})"));
        ctrl.config().load();
        QCOMPARE(ctrl.dimTimeoutSec(), 70);
        QCOMPARE(ctrl.lockTimeoutSec(), 90);
        QVERIFY(write("{"));
        ctrl.config().load();
        QCOMPARE(ctrl.dimTimeoutSec(), 70);
        QCOMPARE(ctrl.lockTimeoutSec(), 90);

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
        ctrl.setDimTimeoutSec(0);
        ctrl.setSuspendTimeoutSec(0);
        QSignalSpy lockSpy(&ctrl, &PhosphorShellApp::IdleController::lockRequested);
        QSignalSpy dpmsSpy(&ctrl, &PhosphorShellApp::IdleController::dpmsOffChanged);

        // Stage 1 triggers lock. A read of an unchanged file must not reset stage tracking or re-emit lockRequested().
        ctrl.handleStageReached(1);
        QCOMPARE(lockSpy.count(), 1);
        ctrl.config().load();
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
        // A read of an unchanged file must match that sorted order and avoid re-running stage 1.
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
        ctrl.config().load();
        ctrl.handleStageReached(1);
        QCOMPARE(power.allPowerCalls, QList<bool>{false});
    }
};

QTEST_MAIN(TestIdleController)
#include "test_idle_controller.moc"
