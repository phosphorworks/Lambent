// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "ConfigFile.h"
#include "SettingsTables.h"

#include <QDBusConnection>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>

#include <functional>
#include <memory>

namespace PhosphorServiceBrightness {
class BrightnessHost;
}

namespace PhosphorServiceUPower {
class UPowerDevice;
class UPowerHost;
}

namespace PhosphorShellApp {

class IdleController;
class InhibitPortal;
class NotificationController;

/**
 * @brief Process-global power policy owner for Lambent.
 *
 * Bridges UPower battery state, `IdleController` AC/battery timeout profiles,
 * sysfs display dimming, `InhibitPortal` suspend inhibition, desktop
 * notifications, and `org.freedesktop.login1.Manager` suspend/hibernate actions.
 *
 * Policy summary:
 * - Idle auto-suspend always respects `InhibitPortal::isSuspendInhibited()` and
 *   `InhibitPortal::isIdleInhibited()` (as well as `IdleService::isInhibited()`).
 * - Low battery (`<= lowBatteryThresholdPct` or `WarningLevel::Low`) sends one
 *   notification per discharge cycle and resets on AC plug-in or recharge above
 *   `lowBatteryThresholdPct + HysteresisPct`. It also comes after a critical
 *   countdown that stopped because the charge rose.
 * - Critical battery (`<= criticalBatteryThresholdPct` or
 *   `WarningLevel::Critical` / `Action`) sends one critical notification and
 *   starts a bounded grace countdown (`criticalGraceSec`). Plugging into AC
 *   cancels the countdown immediately. The notification names a countdown only
 *   while one runs. It goes with the countdown, and each new countdown sends a
 *   new one. When no sleep follows, one without a countdown takes its place.
 * - When the grace countdown expires while still discharging at critical level,
 *   the controller triggers `criticalAction` (`Suspend`, or `Hibernate` with
 *   automatic fallback to `Suspend` when hibernate is unavailable). By default
 *   (`overrideSuspendInhibitOnCritical == true`), critical-battery sleep
 *   overrides user-space suspend inhibitors to prevent abrupt power loss.
 * - All sleep calls invoke `logind` with `interactive = false`, which still
 *   fires `PrepareForSleep(true)` so `SessionLockCoordinator` locks the session
 *   before sleep.
 */
class PowerPolicyController final : public QObject
{
    Q_OBJECT

    Q_PROPERTY(bool hasBattery READ hasBattery NOTIFY batteryStateChanged)
    Q_PROPERTY(bool onBattery READ isOnBattery NOTIFY batteryStateChanged)
    Q_PROPERTY(bool discharging READ isDischarging NOTIFY batteryStateChanged)
    Q_PROPERTY(double batteryPercentage READ batteryPercentage NOTIFY batteryStateChanged)
    Q_PROPERTY(
        int lowBatteryThresholdPct READ lowBatteryThresholdPct WRITE setLowBatteryThresholdPct NOTIFY policyChanged)
    Q_PROPERTY(int criticalBatteryThresholdPct READ criticalBatteryThresholdPct WRITE setCriticalBatteryThresholdPct
                   NOTIFY policyChanged)
    Q_PROPERTY(int criticalGraceSec READ criticalGraceSec WRITE setCriticalGraceSec NOTIFY policyChanged)
    Q_PROPERTY(CriticalAction criticalAction READ criticalAction WRITE setCriticalAction NOTIFY policyChanged)
    Q_PROPERTY(bool overrideSuspendInhibitOnCritical READ overrideSuspendInhibitOnCritical WRITE
                   setOverrideSuspendInhibitOnCritical NOTIFY policyChanged)
    // The backlights and the keyboard lights of the machine, or null.
    Q_PROPERTY(QObject* brightnessHost READ brightnessHost CONSTANT)
    Q_PROPERTY(bool criticalGraceActive READ isCriticalGraceActive NOTIFY criticalGraceActiveChanged)
    Q_PROPERTY(bool lowWarningActive READ isLowWarningSent NOTIFY batteryStateChanged)
    Q_PROPERTY(bool criticalWarningActive READ isCriticalWarningSent NOTIFY batteryStateChanged)

public:
    enum class BatteryWarningLevel {
        None = 0,
        Discharging = 1,
        Low = 3,
        Critical = 4,
        Action = 5,
    };
    Q_ENUM(BatteryWarningLevel)

    enum class CriticalAction {
        Suspend = 0,
        Hibernate = 1,
        Ignore = 2,
    };
    Q_ENUM(CriticalAction)

    static constexpr int DefaultLowBatteryThresholdPct = PowerPolicySettings::DefaultLowBatteryThresholdPct;
    static constexpr int DefaultCriticalBatteryThresholdPct = PowerPolicySettings::DefaultCriticalBatteryThresholdPct;
    static constexpr int MinLowBatteryThresholdPct = PowerPolicySettings::MinLowBatteryThresholdPct;
    static constexpr int MaxLowBatteryThresholdPct = PowerPolicySettings::MaxLowBatteryThresholdPct;
    static constexpr int MinCriticalBatteryThresholdPct = PowerPolicySettings::MinCriticalBatteryThresholdPct;
    static constexpr int HysteresisPct = 3;
    static constexpr int DefaultCriticalGraceSec = PowerPolicySettings::DefaultCriticalGraceSec;
    static constexpr int MaxCriticalGraceSec = PowerPolicySettings::MaxCriticalGraceSec;
    static constexpr bool DefaultOverrideSuspendInhibitOnCritical =
        PowerPolicySettings::DefaultOverrideSuspendInhibitOnCritical;

    struct BatterySnapshot
    {
        bool hasBattery = false;
        bool onBattery = false;
        bool discharging = false;
        double percentage = 100.0;
        BatteryWarningLevel warningLevel = BatteryWarningLevel::None;
        bool charging = false;
        /// 0: not known.
        int secondsToEmpty = 0;
        int secondsToFull = 0;

        bool operator==(const BatterySnapshot&) const noexcept = default;
    };

    struct SystemBackend
    {
        std::function<bool()> canSuspend = {};
        std::function<bool()> canHibernate = {};
        std::function<bool()> suspend = {};
        std::function<bool()> hibernate = {};
        std::function<bool(bool dimmed)> setDimmed = {};
        std::function<uint(const QString& summary, const QString& body, const QString& icon, int urgency,
                           uint replacesId)>
            notify = {};
        std::function<void(uint id)> dismissNotification = {};
    };

    /// Production constructor: connects to UPower and logind on the system bus
    /// and reads `~/.config/phosphor-works/lambent/power-policy.json`.
    PowerPolicyController(IdleController* idleController, InhibitPortal* inhibitPortal,
                          NotificationController* notificationController, QObject* parent = nullptr);

    /// Injectable D-Bus constructor for private-bus integration tests.
    /// Pass an empty @p sysfsRoot to disable sysfs backlight access in tests.
    PowerPolicyController(QString configPath, QDBusConnection systemBus, QString upowerService, QString logindService,
                          IdleController* idleController, InhibitPortal* inhibitPortal,
                          NotificationController* notificationController, QString sysfsRoot = {},
                          QObject* parent = nullptr);

    /// Pure injectable constructor for deterministic unit tests with no D-Bus.
    PowerPolicyController(QString configPath, SystemBackend backend, IdleController* idleController = nullptr,
                          InhibitPortal* inhibitPortal = nullptr, QObject* parent = nullptr);

    ~PowerPolicyController() override;

    [[nodiscard]] QObject* brightnessHost() const;
    [[nodiscard]] bool hasBattery() const noexcept
    {
        return m_batteryState.hasBattery;
    }
    [[nodiscard]] bool isOnBattery() const noexcept
    {
        return m_batteryState.hasBattery && m_batteryState.onBattery;
    }
    [[nodiscard]] bool isDischarging() const noexcept
    {
        return m_batteryState.hasBattery && m_batteryState.onBattery && m_batteryState.discharging;
    }
    [[nodiscard]] double batteryPercentage() const noexcept
    {
        return m_batteryState.percentage;
    }
    [[nodiscard]] BatterySnapshot batterySnapshot() const noexcept
    {
        return m_batteryState;
    }

    /// The settings of `power-policy.json`. A change of them changes the policy.
    [[nodiscard]] ConfigFile& config() noexcept
    {
        return m_config;
    }
    [[nodiscard]] int lowBatteryThresholdPct() const noexcept
    {
        return m_lowBatteryThresholdPct;
    }
    [[nodiscard]] int criticalBatteryThresholdPct() const noexcept
    {
        return m_criticalBatteryThresholdPct;
    }
    [[nodiscard]] int criticalGraceSec() const noexcept
    {
        return m_criticalGraceSec;
    }
    [[nodiscard]] CriticalAction criticalAction() const noexcept
    {
        return m_criticalAction;
    }
    [[nodiscard]] bool overrideSuspendInhibitOnCritical() const noexcept
    {
        return m_overrideSuspendInhibitOnCritical;
    }
    [[nodiscard]] bool isCriticalGraceActive() const noexcept
    {
        return m_criticalGraceActive;
    }
    [[nodiscard]] bool isLowWarningSent() const noexcept
    {
        return m_lowWarningSent;
    }
    [[nodiscard]] bool isCriticalWarningSent() const noexcept
    {
        return m_criticalWarningSent;
    }
    [[nodiscard]] bool isSuspendInhibited() const;
    /// False in a session that is a window of another one (IdleController::controlsComputer()). The shell then warns
    /// about the battery, but it does not let the computer sleep and does not dim its screen.
    [[nodiscard]] bool controlsComputer() const;

    void setLowBatteryThresholdPct(int percent);
    void setCriticalBatteryThresholdPct(int percent);
    void setCriticalGraceSec(int seconds);
    void setCriticalAction(CriticalAction action);
    void setOverrideSuspendInhibitOnCritical(bool overrideInhibit);

    /// Inject a battery snapshot directly (for unit tests and UPower sync).
    void applyBatterySnapshot(const BatterySnapshot& snapshot);

    /// Override grace timer duration in milliseconds for fast deterministic tests.
    /// Pass a negative value to restore using `criticalGraceSec * 1000`.
    void setCriticalGraceDelayMsForTesting(int delayMs);

    Q_INVOKABLE bool requestIdleSuspend();
    Q_INVOKABLE bool triggerCriticalPowerActionNow();

public Q_SLOTS:
    /// Handle logind `PrepareForSleep(beforeSleep)` transitions. After a resume, do not
    /// disturb compares its end with the clock before the policy reads the battery again.
    void handlePrepareForSleep(bool beforeSleep);

Q_SIGNALS:
    /// The computer slept and is awake again.
    void resumed();
    void batteryStateChanged();
    void policyChanged();
    void criticalGraceActiveChanged();
    void lowBatteryWarned(int percentage);
    void criticalBatteryWarned(int percentage, int graceSec);
    void criticalCountdownCancelled();
    void criticalActionTriggered(PhosphorShellApp::PowerPolicyController::CriticalAction action);

private Q_SLOTS:
    void handleDisplayPropertiesChanged(const QString& iface, const QVariantMap& changed,
                                        const QStringList& invalidated);

private:
    enum class LogindAvailability {
        Unknown,
        Yes,
        No,
        NotApplicable,
        Challenge,
    };

    struct SavedBacklight
    {
        int savedRaw = 0;
        int dimmedRaw = 0;
    };

    void initCommon();
    void initDbusServices();
    void attachIdleController();
    void detachIdleController();
    void readConfig();
    void applyConfig();
    void syncFromUPower();
    void watchDisplayDevice();
    void queryDisplayWarningLevel(const QString& displayPath);
    void refreshLogindCapabilities();
    void queryLogindCapability(const QString& method, LogindAvailability* target);
    [[nodiscard]] bool canHibernateResolved() const;
    [[nodiscard]] bool canSuspendResolved() const;
    bool invokeSuspendAction();
    bool invokeHibernateAction(bool fallbackToSuspend);
    bool callLogindPowerAction(const QString& method, bool fallbackToSuspend);
    bool setDisplayDimmed(bool dimmed);
    bool evaluateBatteryPolicy();
    void startCriticalGrace();
    void cancelCriticalGrace(bool emitCancelledSignal);
    void handleCriticalGraceTimeout();
    void updateBatteryPolicy();
    void onControlsComputerChanged();
    void withdrawCriticalWarning();
    void replaceCriticalWarning();
    void dismissActiveBatteryNotification();
    void sendBatteryNotification(const QString& summary, const QString& body, const QString& icon, int urgency);
    [[nodiscard]] bool executeCriticalAction();

    ConfigFile m_config;
    QDBusConnection m_systemBus = QDBusConnection(QString());
    QString m_upowerService;
    QString m_logindService;
    QString m_sysfsRoot;
    QString m_subscribedDisplayPath;
    bool m_useDbusBackend = false;

    SystemBackend m_backend;
    QPointer<IdleController> m_idleController;
    QPointer<InhibitPortal> m_inhibitPortal;
    QPointer<NotificationController> m_notificationController;

    std::unique_ptr<PhosphorServiceUPower::UPowerHost> m_upower;
    QPointer<PhosphorServiceUPower::UPowerDevice> m_displayDevice;
    std::unique_ptr<PhosphorServiceBrightness::BrightnessHost> m_brightnessHost;
    QHash<QString, SavedBacklight> m_savedBacklights;
    bool m_displayDimmed = false;

    LogindAvailability m_canSuspend = LogindAvailability::Unknown;
    LogindAvailability m_canHibernate = LogindAvailability::Unknown;
    BatteryWarningLevel m_upowerWarningLevel = BatteryWarningLevel::None;
    quint64 m_warningLevelGeneration = 0;

    BatterySnapshot m_batteryState;
    int m_lowBatteryThresholdPct = DefaultLowBatteryThresholdPct;
    int m_criticalBatteryThresholdPct = DefaultCriticalBatteryThresholdPct;
    int m_criticalGraceSec = DefaultCriticalGraceSec;
    int m_criticalGraceDelayOverrideMs = -1;
    CriticalAction m_criticalAction = CriticalAction::Suspend;
    bool m_overrideSuspendInhibitOnCritical = DefaultOverrideSuspendInhibitOnCritical;

    QTimer m_criticalGraceTimer;
    bool m_criticalGraceActive = false;
    bool m_lowWarningSent = false;
    bool m_criticalWarningSent = false;
    bool m_criticalWarningCountsDown = false;
    bool m_criticalWarningHibernates = false;
    bool m_criticalActionTaken = false;
    uint m_activeNotificationId = 0;
};

} // namespace PhosphorShellApp
