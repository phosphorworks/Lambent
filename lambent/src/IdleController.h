// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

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
 * `~/.config/phosphor-works/lambent/idle.json` (with 300s lock and 600s DPMS
 * defaults), emits `lockRequested()` when the lock stage fires, turns outputs
 * off through `PhosphorWayland::OutputPowerManager` (`zwlr_output_power_manager_v1`)
 * when the DPMS stage fires, and wakes outputs on activity resume.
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
    Q_PROPERTY(QString currentStageName READ currentStageName NOTIFY idleChanged)
    Q_PROPERTY(QVariantList stages READ stages NOTIFY stagesChanged)
    Q_PROPERTY(bool outputPowerAvailable READ isOutputPowerAvailable NOTIFY outputPowerAvailableChanged)
    Q_PROPERTY(bool dpmsOff READ isDpmsOff NOTIFY dpmsOffChanged)
    Q_PROPERTY(int lockTimeoutSec READ lockTimeoutSec WRITE setLockTimeoutSec NOTIFY timeoutsChanged)
    Q_PROPERTY(int dpmsTimeoutSec READ dpmsTimeoutSec WRITE setDpmsTimeoutSec NOTIFY timeoutsChanged)
    Q_PROPERTY(
        bool compositorOwnsIdle READ compositorOwnsIdle WRITE setCompositorOwnsIdle NOTIFY compositorOwnsIdleChanged)
    Q_PROPERTY(bool hasUserConfig READ hasUserConfig NOTIFY timeoutsChanged)
    Q_PROPERTY(PhosphorServiceIdle::IdleService* service READ service CONSTANT)

public:
    static constexpr int DefaultLockTimeoutSec = 300;
    static constexpr int DefaultDpmsTimeoutSec = 600;
    static constexpr int MaxTimeoutSec = 86400;
    static constexpr int ArmRetryIntervalMs = 250;
    static constexpr int MaxArmRetries = 20;

    struct PowerBackend
    {
        std::function<bool()> isAvailable;
        std::function<bool(bool)> setAllPower;
        std::function<bool(const QString&, bool)> setOutputPower;
    };

    explicit IdleController(QObject* parent = nullptr);
    IdleController(QString configPath, PowerBackend backend, QObject* parent = nullptr);
    ~IdleController() override;

    [[nodiscard]] bool isIdleSupported() const;
    [[nodiscard]] bool isIdle() const;
    [[nodiscard]] bool isInhibited() const;
    [[nodiscard]] QString currentStageName() const;
    [[nodiscard]] QVariantList stages() const;
    [[nodiscard]] bool isOutputPowerAvailable() const;
    [[nodiscard]] bool isDpmsOff() const noexcept
    {
        return m_dpmsOffByIdle;
    }
    [[nodiscard]] int lockTimeoutSec() const noexcept
    {
        return m_lockTimeoutSec;
    }
    [[nodiscard]] int dpmsTimeoutSec() const noexcept
    {
        return m_dpmsTimeoutSec;
    }
    [[nodiscard]] int effectiveLockTimeoutSec() const noexcept;
    [[nodiscard]] int effectiveDpmsTimeoutSec() const noexcept;
    [[nodiscard]] bool compositorOwnsIdle() const noexcept
    {
        return m_compositorOwnsIdle;
    }
    [[nodiscard]] bool hasUserConfig() const noexcept
    {
        return m_hasUserConfig;
    }
    [[nodiscard]] PhosphorServiceIdle::IdleService* service() noexcept
    {
        return &m_idle;
    }

    void setLockTimeoutSec(int seconds);
    void setDpmsTimeoutSec(int seconds);
    void setCompositorOwnsIdle(bool owned);

    Q_INVOKABLE int inhibit();
    Q_INVOKABLE bool release(int cookie);
    Q_INVOKABLE bool setAllOutputsPower(bool on);
    Q_INVOKABLE bool setOutputPower(const QString& screenName, bool on);
    Q_INVOKABLE void wakeOutputsFromIdle();
    Q_INVOKABLE void reloadConfig();

    /// Advance actions through 1-based @p stage of the active ladder.
    void handleStageReached(int stage);
    /// Reset idle action state and wake displays turned off by idle DPMS.
    void handleResumed();

Q_SIGNALS:
    void idleChanged();
    void inhibitedChanged();
    void stagesChanged();
    void outputPowerAvailableChanged();
    void dpmsOffChanged();
    void timeoutsChanged();
    void compositorOwnsIdleChanged();
    void lockRequested();

private:
    void init();
    void loadConfig();
    void saveConfig() const;
    void rebuildStages();
    void retryArmStages();
    void handleCompositorLost();

    QString m_configPath;
    PhosphorServiceIdle::IdleService m_idle;
    std::unique_ptr<PhosphorWayland::OutputPowerManager> m_outputPower;
    PowerBackend m_powerBackend;
    QTimer m_armRetryTimer;
    PhosphorWayland::CompositorLostCookie m_compositorLostCookie = 0;

    quint64 m_stageGeneration = 0;
    int m_lockTimeoutSec = DefaultLockTimeoutSec;
    int m_dpmsTimeoutSec = DefaultDpmsTimeoutSec;
    int m_lastHandledStage = 0;
    int m_armRetries = 0;
    bool m_hasUserConfig = false;
    bool m_compositorOwnsIdle = false;
    bool m_dpmsOffByIdle = false;
    bool m_compositorLost = false;
};

} // namespace PhosphorShellApp
