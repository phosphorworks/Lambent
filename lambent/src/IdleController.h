// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "ConfigFile.h"
#include "SettingsTables.h"

#include <PhosphorServiceIdle/IdleService.h>
#include <PhosphorWayland/CompositorLost.h>
#include <PhosphorWayland/OutputPowerManager.h>

#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>

#include <functional>
#include <memory>

namespace PhosphorShellApp {

/**
 * @brief Process-global owner of Lambent's idle ladder and DPMS output power.
 *
 * Configures `PhosphorServiceIdle::IdleService` stages from
 * `~/.config/phosphor-works/lambent/idle.json` with separate AC and battery
 * timeout profiles (dim, lock, DPMS, and auto-suspend). Switches active stages
 * immediately when `onBattery` changes.
 *
 * Actions on stage reach:
 * - `dim`: dims display backlights through the dim handler and emits `dimRequested()`.
 * - `lock`: emits `lockRequested()`.
 * - `dpms`: turns outputs off through `PhosphorWayland::OutputPowerManager`
 *   (`zwlr_output_power_manager_v1`).
 * - `suspend`: respects `isSuspendInhibited()` and `IdleService::isInhibited()`,
 *   emits `suspendRequested()`, and invokes the suspend handler (`logind` Suspend).
 *
 * A timeout of 0 omits that stage completely. When a compositor owns session
 * idle timers (`compositorOwnsIdle == true`) and no user `idle.json` override
 * exists, the client-side ladder disarms cleanly to avoid duplicate locks or
 * competing DPMS transitions.
 */
class IdleController final : public QObject
{
    Q_OBJECT

    Q_PROPERTY(bool idleSupported READ isIdleSupported CONSTANT)
    Q_PROPERTY(bool idle READ isIdle NOTIFY idleChanged)
    Q_PROPERTY(bool inhibited READ isInhibited NOTIFY inhibitedChanged)
    Q_PROPERTY(bool suspendInhibited READ isSuspendInhibited NOTIFY suspendInhibitedChanged)
    Q_PROPERTY(QString currentStageName READ currentStageName NOTIFY idleChanged)
    Q_PROPERTY(QVariantList stages READ stages NOTIFY stagesChanged)
    Q_PROPERTY(bool outputPowerAvailable READ isOutputPowerAvailable NOTIFY outputPowerAvailableChanged)
    Q_PROPERTY(bool dimmed READ isDimmed NOTIFY dimmedChanged)
    Q_PROPERTY(bool dpmsOff READ isDpmsOff NOTIFY dpmsOffChanged)
    Q_PROPERTY(bool onBattery READ isOnBattery WRITE setOnBattery NOTIFY onBatteryChanged)
    Q_PROPERTY(int dimTimeoutSec READ dimTimeoutSec WRITE setDimTimeoutSec NOTIFY timeoutsChanged)
    Q_PROPERTY(int lockTimeoutSec READ lockTimeoutSec WRITE setLockTimeoutSec NOTIFY timeoutsChanged)
    Q_PROPERTY(int dpmsTimeoutSec READ dpmsTimeoutSec WRITE setDpmsTimeoutSec NOTIFY timeoutsChanged)
    Q_PROPERTY(int suspendTimeoutSec READ suspendTimeoutSec WRITE setSuspendTimeoutSec NOTIFY timeoutsChanged)
    Q_PROPERTY(int acDimTimeoutSec READ acDimTimeoutSec WRITE setAcDimTimeoutSec NOTIFY timeoutsChanged)
    Q_PROPERTY(int acLockTimeoutSec READ acLockTimeoutSec WRITE setAcLockTimeoutSec NOTIFY timeoutsChanged)
    Q_PROPERTY(int acDpmsTimeoutSec READ acDpmsTimeoutSec WRITE setAcDpmsTimeoutSec NOTIFY timeoutsChanged)
    Q_PROPERTY(int acSuspendTimeoutSec READ acSuspendTimeoutSec WRITE setAcSuspendTimeoutSec NOTIFY timeoutsChanged)
    Q_PROPERTY(int batteryDimTimeoutSec READ batteryDimTimeoutSec WRITE setBatteryDimTimeoutSec NOTIFY timeoutsChanged)
    Q_PROPERTY(
        int batteryLockTimeoutSec READ batteryLockTimeoutSec WRITE setBatteryLockTimeoutSec NOTIFY timeoutsChanged)
    Q_PROPERTY(
        int batteryDpmsTimeoutSec READ batteryDpmsTimeoutSec WRITE setBatteryDpmsTimeoutSec NOTIFY timeoutsChanged)
    Q_PROPERTY(int batterySuspendTimeoutSec READ batterySuspendTimeoutSec WRITE setBatterySuspendTimeoutSec NOTIFY
                   timeoutsChanged)
    Q_PROPERTY(
        bool compositorOwnsIdle READ compositorOwnsIdle WRITE setCompositorOwnsIdle NOTIFY compositorOwnsIdleChanged)
    Q_PROPERTY(bool hasUserConfig READ hasUserConfig NOTIFY timeoutsChanged)
    Q_PROPERTY(PhosphorServiceIdle::IdleService* service READ service CONSTANT)

public:
    static constexpr int DefaultAcDimTimeoutSec = IdleSettings::DefaultAcDimTimeoutSec;
    static constexpr int DefaultAcLockTimeoutSec = IdleSettings::DefaultAcLockTimeoutSec;
    static constexpr int DefaultAcDpmsTimeoutSec = IdleSettings::DefaultAcDpmsTimeoutSec;
    static constexpr int DefaultAcSuspendTimeoutSec = IdleSettings::DefaultAcSuspendTimeoutSec;

    static constexpr int DefaultBatteryDimTimeoutSec = IdleSettings::DefaultBatteryDimTimeoutSec;
    static constexpr int DefaultBatteryLockTimeoutSec = IdleSettings::DefaultBatteryLockTimeoutSec;
    static constexpr int DefaultBatteryDpmsTimeoutSec = IdleSettings::DefaultBatteryDpmsTimeoutSec;
    static constexpr int DefaultBatterySuspendTimeoutSec = IdleSettings::DefaultBatterySuspendTimeoutSec;

    static constexpr int DefaultDimTimeoutSec = DefaultAcDimTimeoutSec;
    static constexpr int DefaultLockTimeoutSec = DefaultAcLockTimeoutSec;
    static constexpr int DefaultDpmsTimeoutSec = DefaultAcDpmsTimeoutSec;
    static constexpr int DefaultSuspendTimeoutSec = DefaultAcSuspendTimeoutSec;

    static constexpr int MaxTimeoutSec = IdleSettings::MaxTimeoutSec;
    static constexpr int ArmRetryIntervalMs = 250;
    static constexpr int MaxArmRetries = 20;

    struct TimeoutProfile
    {
        int dimTimeoutSec = 0;
        int lockTimeoutSec = 0;
        int dpmsTimeoutSec = 0;
        int suspendTimeoutSec = 0;

        bool operator==(const TimeoutProfile&) const noexcept = default;
    };

    struct PowerBackend
    {
        std::function<bool()> isAvailable = {};
        std::function<bool(bool)> setAllPower = {};
        std::function<bool(const QString&, bool)> setOutputPower = {};
        std::function<bool(bool)> setDimmed = {};
        std::function<bool()> requestSuspend = {};
        std::function<bool()> isSuspendInhibited = {};
    };

    [[nodiscard]] static constexpr TimeoutProfile defaultAcProfile() noexcept
    {
        return TimeoutProfile{
            .dimTimeoutSec = DefaultAcDimTimeoutSec,
            .lockTimeoutSec = DefaultAcLockTimeoutSec,
            .dpmsTimeoutSec = DefaultAcDpmsTimeoutSec,
            .suspendTimeoutSec = DefaultAcSuspendTimeoutSec,
        };
    }

    [[nodiscard]] static constexpr TimeoutProfile defaultBatteryProfile() noexcept
    {
        return TimeoutProfile{
            .dimTimeoutSec = DefaultBatteryDimTimeoutSec,
            .lockTimeoutSec = DefaultBatteryLockTimeoutSec,
            .dpmsTimeoutSec = DefaultBatteryDpmsTimeoutSec,
            .suspendTimeoutSec = DefaultBatterySuspendTimeoutSec,
        };
    }

    explicit IdleController(QObject* parent = nullptr);
    IdleController(QString configPath, PowerBackend backend, QObject* parent = nullptr);
    ~IdleController() override;

    [[nodiscard]] bool isIdleSupported() const;
    [[nodiscard]] bool isIdle() const;
    [[nodiscard]] bool isInhibited() const;
    [[nodiscard]] bool isSuspendInhibited() const;
    [[nodiscard]] QString currentStageName() const;
    [[nodiscard]] QVariantList stages() const;
    [[nodiscard]] bool isOutputPowerAvailable() const;
    [[nodiscard]] bool isDimmed() const noexcept
    {
        return m_dimmedByIdle;
    }
    [[nodiscard]] bool isDpmsOff() const noexcept
    {
        return m_dpmsOffByIdle;
    }
    [[nodiscard]] bool isOnBattery() const noexcept
    {
        return m_onBattery;
    }

    [[nodiscard]] TimeoutProfile acProfile() const noexcept
    {
        return m_acProfile;
    }
    [[nodiscard]] TimeoutProfile batteryProfile() const noexcept
    {
        return m_batteryProfile;
    }
    [[nodiscard]] const TimeoutProfile& activeProfile() const noexcept
    {
        return m_onBattery ? m_batteryProfile : m_acProfile;
    }

    [[nodiscard]] int dimTimeoutSec() const noexcept
    {
        return activeProfile().dimTimeoutSec;
    }
    [[nodiscard]] int lockTimeoutSec() const noexcept
    {
        return activeProfile().lockTimeoutSec;
    }
    [[nodiscard]] int dpmsTimeoutSec() const noexcept
    {
        return activeProfile().dpmsTimeoutSec;
    }
    [[nodiscard]] int suspendTimeoutSec() const noexcept
    {
        return activeProfile().suspendTimeoutSec;
    }

    [[nodiscard]] int acDimTimeoutSec() const noexcept
    {
        return m_acProfile.dimTimeoutSec;
    }
    [[nodiscard]] int acLockTimeoutSec() const noexcept
    {
        return m_acProfile.lockTimeoutSec;
    }
    [[nodiscard]] int acDpmsTimeoutSec() const noexcept
    {
        return m_acProfile.dpmsTimeoutSec;
    }
    [[nodiscard]] int acSuspendTimeoutSec() const noexcept
    {
        return m_acProfile.suspendTimeoutSec;
    }

    [[nodiscard]] int batteryDimTimeoutSec() const noexcept
    {
        return m_batteryProfile.dimTimeoutSec;
    }
    [[nodiscard]] int batteryLockTimeoutSec() const noexcept
    {
        return m_batteryProfile.lockTimeoutSec;
    }
    [[nodiscard]] int batteryDpmsTimeoutSec() const noexcept
    {
        return m_batteryProfile.dpmsTimeoutSec;
    }
    [[nodiscard]] int batterySuspendTimeoutSec() const noexcept
    {
        return m_batteryProfile.suspendTimeoutSec;
    }

    [[nodiscard]] int effectiveDimTimeoutSec() const noexcept;
    [[nodiscard]] int effectiveLockTimeoutSec() const noexcept;
    [[nodiscard]] int effectiveDpmsTimeoutSec() const noexcept;
    [[nodiscard]] int effectiveSuspendTimeoutSec() const noexcept;

    [[nodiscard]] bool compositorOwnsIdle() const noexcept
    {
        return m_compositorOwnsIdle;
    }
    [[nodiscard]] bool hasUserConfig() const noexcept
    {
        return m_hasUserConfig;
    }
    /// The settings of `idle.json`. A change of them changes the ladder.
    [[nodiscard]] ConfigFile& config() noexcept
    {
        return m_config;
    }
    /// True when Phosphor runs the idle times and the user has none here, so the times of this class have no effect.
    [[nodiscard]] bool isIdleOfCompositor() const noexcept
    {
        return m_compositorOwnsIdle && !m_hasUserConfig;
    }
    [[nodiscard]] PhosphorServiceIdle::IdleService* service() noexcept
    {
        return &m_idle;
    }

    void setOnBattery(bool onBattery);

    void setDimTimeoutSec(int seconds);
    void setLockTimeoutSec(int seconds);
    void setDpmsTimeoutSec(int seconds);
    void setSuspendTimeoutSec(int seconds);

    void setAcDimTimeoutSec(int seconds);
    void setAcLockTimeoutSec(int seconds);
    void setAcDpmsTimeoutSec(int seconds);
    void setAcSuspendTimeoutSec(int seconds);

    void setBatteryDimTimeoutSec(int seconds);
    void setBatteryLockTimeoutSec(int seconds);
    void setBatteryDpmsTimeoutSec(int seconds);
    void setBatterySuspendTimeoutSec(int seconds);

    void setCompositorOwnsIdle(bool owned);

    void setDimHandler(std::function<bool(bool)> handler);
    void setSuspendHandler(std::function<bool()> handler);
    void setSuspendInhibitedProvider(std::function<bool()> provider);
    void notifySuspendInhibitedChanged();

    Q_INVOKABLE int inhibit();
    Q_INVOKABLE bool release(int cookie);
    Q_INVOKABLE bool setAllOutputsPower(bool on);
    Q_INVOKABLE bool setOutputPower(const QString& screenName, bool on);
    Q_INVOKABLE void restoreBrightnessFromIdle();
    Q_INVOKABLE void wakeOutputsFromIdle();

    /// Advance actions through 1-based @p stage of the active ladder.
    void handleStageReached(int stage);
    /// Reset idle action state, restore dimmed displays, and wake displays turned off by idle DPMS.
    Q_INVOKABLE void handleResumed();
    /// Reset idle action state after system resume from sleep and re-arm the idle ladder if still idle.
    Q_INVOKABLE void handleSystemResumed();

Q_SIGNALS:
    void idleChanged();
    void inhibitedChanged();
    void suspendInhibitedChanged();
    void stagesChanged();
    void outputPowerAvailableChanged();
    void dimmedChanged();
    void dpmsOffChanged();
    void onBatteryChanged();
    void timeoutsChanged();
    void compositorOwnsIdleChanged();
    void dimRequested();
    void lockRequested();
    void suspendRequested();

private:
    void init();
    [[nodiscard]] TimeoutProfile profileOf(const QString& group) const;
    void readConfig();
    void applyConfig();
    void rebuildStages();
    void retryArmStages();
    void handleCompositorLost();
    void syncSuspendInhibited();
    void executeSuspendStage();
    void saveTimeout(bool onBattery, QLatin1StringView key, int seconds);

    ConfigFile m_config;
    PhosphorServiceIdle::IdleService m_idle;
    std::unique_ptr<PhosphorWayland::OutputPowerManager> m_outputPower;
    PowerBackend m_powerBackend;
    QTimer m_armRetryTimer;
    PhosphorWayland::CompositorLostCookie m_compositorLostCookie = 0;

    quint64 m_stageGeneration = 0;
    quint64 m_ladderGeneration = 0;
    TimeoutProfile m_acProfile = defaultAcProfile();
    TimeoutProfile m_batteryProfile = defaultBatteryProfile();
    int m_lastHandledStage = 0;
    int m_armRetries = 0;
    bool m_onBattery = false;
    bool m_hasUserConfig = false;
    bool m_compositorOwnsIdle = false;
    bool m_dimmedByIdle = false;
    bool m_dpmsOffByIdle = false;
    bool m_compositorLost = false;
    bool m_lastSuspendInhibited = false;
    bool m_suspendDeferredByInhibit = false;
};

} // namespace PhosphorShellApp
