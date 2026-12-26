// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PowerPolicyController.h"

#include "IdleController.h"
#include "InhibitPortal.h"
#include "NotificationController.h"

#include <PhosphorPaths/SuiteDirectories.h>
#include <PhosphorServiceBrightness/BrightnessDevice.h>
#include <PhosphorServiceBrightness/BrightnessHost.h>
#include <PhosphorServiceUPower/UPowerDevice.h>
#include <PhosphorServiceUPower/UPowerHost.h>

#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QSaveFile>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace PhosphorShellApp {

namespace {

Q_LOGGING_CATEGORY(lcPowerPolicy, "lambent.powerpolicy", QtWarningMsg)

constexpr const char* kDefaultUPowerService = "org.freedesktop.UPower";
constexpr const char* kUPowerDeviceIface = "org.freedesktop.UPower.Device";
constexpr const char* kDbusPropertiesIface = "org.freedesktop.DBus.Properties";
constexpr const char* kDefaultLogindService = "org.freedesktop.login1";
constexpr const char* kLogindManagerPath = "/org/freedesktop/login1";
constexpr const char* kLogindManagerIface = "org.freedesktop.login1.Manager";
constexpr int kDbusCallTimeoutMs = 5000;

[[nodiscard]] PowerPolicyController::BatteryWarningLevel parseWarningLevel(uint raw) noexcept
{
    switch (raw) {
    case 1u:
        return PowerPolicyController::BatteryWarningLevel::Discharging;
    case 3u:
        return PowerPolicyController::BatteryWarningLevel::Low;
    case 4u:
        return PowerPolicyController::BatteryWarningLevel::Critical;
    case 5u:
        return PowerPolicyController::BatteryWarningLevel::Action;
    default:
        return PowerPolicyController::BatteryWarningLevel::None;
    }
}

[[nodiscard]] QString criticalActionToString(PowerPolicyController::CriticalAction action)
{
    switch (action) {
    case PowerPolicyController::CriticalAction::Suspend:
        return QStringLiteral("suspend");
    case PowerPolicyController::CriticalAction::Hibernate:
        return QStringLiteral("hibernate");
    case PowerPolicyController::CriticalAction::Ignore:
        return QStringLiteral("ignore");
    }
    return QStringLiteral("suspend");
}

[[nodiscard]] bool parseCriticalAction(const QString& raw, PowerPolicyController::CriticalAction& out)
{
    const QString lowered = raw.trimmed().toLower();
    if (lowered == QLatin1String("suspend")) {
        out = PowerPolicyController::CriticalAction::Suspend;
        return true;
    }
    if (lowered == QLatin1String("hibernate")) {
        out = PowerPolicyController::CriticalAction::Hibernate;
        return true;
    }
    if (lowered == QLatin1String("ignore") || lowered == QLatin1String("none")) {
        out = PowerPolicyController::CriticalAction::Ignore;
        return true;
    }
    return false;
}

[[nodiscard]] int clampRoundedPercent(double value) noexcept
{
    if (!std::isfinite(value)) {
        return 0;
    }
    return static_cast<int>(std::lround(std::clamp(value, 0.0, 100.0)));
}

} // namespace

PowerPolicyController::PowerPolicyController(IdleController* idleController, InhibitPortal* inhibitPortal,
                                             NotificationController* notificationController, QObject* parent)
    : PowerPolicyController(PhosphorPaths::appConfigDir() + QStringLiteral("/power-policy.json"),
                            QDBusConnection::systemBus(), QString::fromLatin1(kDefaultUPowerService),
                            QString::fromLatin1(kDefaultLogindService), idleController, inhibitPortal,
                            notificationController, QStringLiteral("/sys"), parent)
{
}

PowerPolicyController::PowerPolicyController(QString configPath, QDBusConnection systemBus, QString upowerService,
                                             QString logindService, IdleController* idleController,
                                             InhibitPortal* inhibitPortal,
                                             NotificationController* notificationController, QString sysfsRoot,
                                             QObject* parent)
    : QObject(parent)
    , m_configPath(std::move(configPath))
    , m_systemBus(std::move(systemBus))
    , m_upowerService(std::move(upowerService))
    , m_logindService(std::move(logindService))
    , m_sysfsRoot(std::move(sysfsRoot))
    , m_useDbusBackend(true)
    , m_idleController(idleController)
    , m_inhibitPortal(inhibitPortal)
    , m_notificationController(notificationController)
{
    initCommon();
    initDbusServices();
}

PowerPolicyController::PowerPolicyController(QString configPath, SystemBackend backend, IdleController* idleController,
                                             InhibitPortal* inhibitPortal, QObject* parent)
    : QObject(parent)
    , m_configPath(std::move(configPath))
    , m_useDbusBackend(false)
    , m_backend(std::move(backend))
    , m_idleController(idleController)
    , m_inhibitPortal(inhibitPortal)
{
    initCommon();
}

PowerPolicyController::~PowerPolicyController()
{
    m_criticalGraceTimer.stop();
    m_criticalGraceActive = false;
    if (!m_subscribedDisplayPath.isEmpty() && m_systemBus.isConnected()) {
        m_systemBus.disconnect(m_upowerService, m_subscribedDisplayPath, QString::fromLatin1(kDbusPropertiesIface),
                               QStringLiteral("PropertiesChanged"), this,
                               SLOT(handleDisplayPropertiesChanged(QString, QVariantMap, QStringList)));
        m_subscribedDisplayPath.clear();
    }
    if (m_displayDimmed) {
        (void)setDisplayDimmed(false);
    }
    detachIdleController();
}

void PowerPolicyController::initCommon()
{
    m_criticalGraceTimer.setSingleShot(true);
    QObject::connect(&m_criticalGraceTimer, &QTimer::timeout, this, &PowerPolicyController::handleCriticalGraceTimeout);

    loadConfig();
    attachIdleController();

    if (m_inhibitPortal) {
        QObject::connect(m_inhibitPortal, &InhibitPortal::inhibitorsChanged, this, [this]() {
            const QPointer<PowerPolicyController> self(this);
            if (m_idleController) {
                m_idleController->notifySuspendInhibitedChanged();
            }
            // The countdown of a critical battery starts when the last app lets the computer sleep.
            if (self) {
                updateBatteryPolicy();
            }
        });
    }
}

QObject* PowerPolicyController::brightnessHost() const
{
    return m_brightnessHost.get();
}

void PowerPolicyController::initDbusServices()
{
    if (!m_sysfsRoot.isEmpty()) {
        // Construct sysfs BrightnessHost eagerly using the explicit 5-arg
        // constructor (no DDC/CI worker thread) so logind session resolution
        // finishes before the first idle dim stage fires.
        m_brightnessHost = std::make_unique<PhosphorServiceBrightness::BrightnessHost>(
            m_sysfsRoot, m_systemBus, m_logindService, QString(), this);
    }

    if (!m_upowerService.isEmpty()) {
        m_upower = std::make_unique<PhosphorServiceUPower::UPowerHost>(m_systemBus, m_upowerService, this);
        QObject::connect(m_upower.get(), &PhosphorServiceUPower::UPowerHost::availabilityChanged, this,
                         &PowerPolicyController::syncFromUPower);
        QObject::connect(m_upower.get(), &PhosphorServiceUPower::UPowerHost::onBatteryChanged, this,
                         &PowerPolicyController::syncFromUPower);
        QObject::connect(m_upower.get(), &PhosphorServiceUPower::UPowerHost::displayDeviceChanged, this,
                         &PowerPolicyController::watchDisplayDevice);
        watchDisplayDevice();
    }

    if (!m_logindService.isEmpty() && m_systemBus.isConnected()) {
        if (!m_systemBus.connect(m_logindService, QString::fromLatin1(kLogindManagerPath),
                                 QString::fromLatin1(kLogindManagerIface), QStringLiteral("PrepareForSleep"), this,
                                 SLOT(handlePrepareForSleep(bool)))) {
            qCWarning(lcPowerPolicy) << "Failed to subscribe to logind PrepareForSleep";
        }
    }

    refreshLogindCapabilities();
}

void PowerPolicyController::attachIdleController()
{
    if (!m_idleController) {
        return;
    }
    const QPointer<PowerPolicyController> self(this);
    m_idleController->setDimHandler([self](bool dimmed) {
        return self ? self->setDisplayDimmed(dimmed) : false;
    });
    m_idleController->setSuspendHandler([self]() {
        return self ? self->requestIdleSuspend() : false;
    });
    m_idleController->setSuspendInhibitedProvider([self]() {
        return self ? self->isSuspendInhibited() : false;
    });
    m_idleController->setOnBattery(isOnBattery());
}

void PowerPolicyController::detachIdleController()
{
    if (!m_idleController) {
        return;
    }
    m_idleController->setDimHandler({});
    m_idleController->setSuspendHandler({});
    m_idleController->setSuspendInhibitedProvider({});
}

bool PowerPolicyController::isSuspendInhibited() const
{
    if (m_inhibitPortal && (m_inhibitPortal->isSuspendInhibited() || m_inhibitPortal->isIdleInhibited())) {
        return true;
    }
    return false;
}

void PowerPolicyController::setLowBatteryThresholdPct(int percent)
{
    const int clamped = std::clamp(percent, MinLowBatteryThresholdPct, MaxLowBatteryThresholdPct);
    const int nextCritical = std::min(m_criticalBatteryThresholdPct, clamped - 1);
    if (m_lowBatteryThresholdPct == clamped && m_criticalBatteryThresholdPct == nextCritical) {
        return;
    }
    m_lowBatteryThresholdPct = clamped;
    m_criticalBatteryThresholdPct = std::max(MinCriticalBatteryThresholdPct, nextCritical);
    saveConfig();
    const QPointer<PowerPolicyController> self(this);
    Q_EMIT policyChanged();
    if (self && evaluateBatteryPolicy() && self) {
        Q_EMIT batteryStateChanged();
    }
}

void PowerPolicyController::setCriticalBatteryThresholdPct(int percent)
{
    const int maxCritical = std::max(MinCriticalBatteryThresholdPct, m_lowBatteryThresholdPct - 1);
    const int clamped = std::clamp(percent, MinCriticalBatteryThresholdPct, maxCritical);
    if (m_criticalBatteryThresholdPct == clamped) {
        return;
    }
    m_criticalBatteryThresholdPct = clamped;
    saveConfig();
    const QPointer<PowerPolicyController> self(this);
    Q_EMIT policyChanged();
    if (self && evaluateBatteryPolicy() && self) {
        Q_EMIT batteryStateChanged();
    }
}

void PowerPolicyController::setCriticalGraceSec(int seconds)
{
    const int clamped = std::clamp(seconds, 0, MaxCriticalGraceSec);
    if (m_criticalGraceSec == clamped) {
        return;
    }
    m_criticalGraceSec = clamped;
    saveConfig();
    Q_EMIT policyChanged();
}

void PowerPolicyController::setCriticalAction(CriticalAction action)
{
    if (m_criticalAction == action) {
        return;
    }
    m_criticalAction = action;
    saveConfig();
    const QPointer<PowerPolicyController> self(this);
    Q_EMIT policyChanged();
    if (self) {
        updateBatteryPolicy();
    }
}

void PowerPolicyController::setOverrideSuspendInhibitOnCritical(bool overrideInhibit)
{
    if (m_overrideSuspendInhibitOnCritical == overrideInhibit) {
        return;
    }
    m_overrideSuspendInhibitOnCritical = overrideInhibit;
    saveConfig();
    const QPointer<PowerPolicyController> self(this);
    Q_EMIT policyChanged();
    if (self) {
        updateBatteryPolicy();
    }
}

void PowerPolicyController::updateBatteryPolicy()
{
    const QPointer<PowerPolicyController> self(this);
    if (evaluateBatteryPolicy() && self) {
        Q_EMIT batteryStateChanged();
    }
}

void PowerPolicyController::setCriticalGraceDelayMsForTesting(int delayMs)
{
    m_criticalGraceDelayOverrideMs = delayMs;
}

void PowerPolicyController::reloadConfig()
{
    const int prevLow = m_lowBatteryThresholdPct;
    const int prevCrit = m_criticalBatteryThresholdPct;
    const int prevGrace = m_criticalGraceSec;
    const CriticalAction prevAction = m_criticalAction;
    const bool prevOverride = m_overrideSuspendInhibitOnCritical;

    loadConfig();

    const bool changed = prevLow != m_lowBatteryThresholdPct || prevCrit != m_criticalBatteryThresholdPct
        || prevGrace != m_criticalGraceSec || prevAction != m_criticalAction
        || prevOverride != m_overrideSuspendInhibitOnCritical;
    if (changed) {
        const QPointer<PowerPolicyController> self(this);
        Q_EMIT policyChanged();
        if (self && evaluateBatteryPolicy() && self) {
            Q_EMIT batteryStateChanged();
        }
    }
}

void PowerPolicyController::loadConfig()
{
    m_lowBatteryThresholdPct = DefaultLowBatteryThresholdPct;
    m_criticalBatteryThresholdPct = DefaultCriticalBatteryThresholdPct;
    m_criticalGraceSec = DefaultCriticalGraceSec;
    m_criticalAction = CriticalAction::Suspend;
    m_overrideSuspendInhibitOnCritical = DefaultOverrideSuspendInhibitOnCritical;

    if (m_configPath.isEmpty()) {
        return;
    }
    QFile file(m_configPath);
    if (!file.exists()) {
        return;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        qCWarning(lcPowerPolicy) << "Could not open power policy config:" << m_configPath << file.errorString();
        return;
    }
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        qCWarning(lcPowerPolicy) << "Ignoring invalid power policy config:" << m_configPath << err.errorString();
        return;
    }

    const QJsonObject obj = doc.object();
    if (obj.contains(QLatin1String("lowBatteryThresholdPct"))
        && obj.value(QLatin1String("lowBatteryThresholdPct")).isDouble()) {
        m_lowBatteryThresholdPct = static_cast<int>(std::clamp<qint64>(
            obj.value(QLatin1String("lowBatteryThresholdPct")).toInteger(DefaultLowBatteryThresholdPct),
            MinLowBatteryThresholdPct, MaxLowBatteryThresholdPct));
    }
    if (obj.contains(QLatin1String("criticalBatteryThresholdPct"))
        && obj.value(QLatin1String("criticalBatteryThresholdPct")).isDouble()) {
        m_criticalBatteryThresholdPct = static_cast<int>(std::clamp<qint64>(
            obj.value(QLatin1String("criticalBatteryThresholdPct")).toInteger(DefaultCriticalBatteryThresholdPct),
            MinCriticalBatteryThresholdPct, std::max(MinCriticalBatteryThresholdPct, m_lowBatteryThresholdPct - 1)));
    } else if (m_criticalBatteryThresholdPct >= m_lowBatteryThresholdPct) {
        m_criticalBatteryThresholdPct = std::max(MinCriticalBatteryThresholdPct, m_lowBatteryThresholdPct - 1);
    }
    if (obj.contains(QLatin1String("criticalGraceSec")) && obj.value(QLatin1String("criticalGraceSec")).isDouble()) {
        m_criticalGraceSec = static_cast<int>(std::clamp<qint64>(
            obj.value(QLatin1String("criticalGraceSec")).toInteger(DefaultCriticalGraceSec), 0, MaxCriticalGraceSec));
    }
    if (obj.contains(QLatin1String("criticalAction")) && obj.value(QLatin1String("criticalAction")).isString()) {
        CriticalAction parsed = CriticalAction::Suspend;
        if (parseCriticalAction(obj.value(QLatin1String("criticalAction")).toString(), parsed)) {
            m_criticalAction = parsed;
        }
    }
    if (obj.contains(QLatin1String("overrideSuspendInhibitOnCritical"))
        && obj.value(QLatin1String("overrideSuspendInhibitOnCritical")).isBool()) {
        m_overrideSuspendInhibitOnCritical = obj.value(QLatin1String("overrideSuspendInhibitOnCritical")).toBool();
    }
}

void PowerPolicyController::saveConfig() const
{
    if (m_configPath.isEmpty()) {
        return;
    }
    const QFileInfo info(m_configPath);
    if (!QDir().mkpath(info.absolutePath())) {
        qCWarning(lcPowerPolicy) << "Could not create power policy config directory:" << info.absolutePath();
        return;
    }
    QSaveFile out(m_configPath);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        qCWarning(lcPowerPolicy) << "Could not write power policy config:" << m_configPath << out.errorString();
        return;
    }
    QJsonObject obj;
    obj.insert(QLatin1String("lowBatteryThresholdPct"), m_lowBatteryThresholdPct);
    obj.insert(QLatin1String("criticalBatteryThresholdPct"), m_criticalBatteryThresholdPct);
    obj.insert(QLatin1String("criticalGraceSec"), m_criticalGraceSec);
    obj.insert(QLatin1String("criticalAction"), criticalActionToString(m_criticalAction));
    obj.insert(QLatin1String("overrideSuspendInhibitOnCritical"), m_overrideSuspendInhibitOnCritical);
    out.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    if (!out.commit()) {
        qCWarning(lcPowerPolicy) << "Could not commit power policy config:" << m_configPath << out.errorString();
    }
}

void PowerPolicyController::watchDisplayDevice()
{
    if (m_displayDevice) {
        m_displayDevice->disconnect(this);
    }
    if (!m_subscribedDisplayPath.isEmpty() && m_systemBus.isConnected()) {
        m_systemBus.disconnect(m_upowerService, m_subscribedDisplayPath, QString::fromLatin1(kDbusPropertiesIface),
                               QStringLiteral("PropertiesChanged"), this,
                               SLOT(handleDisplayPropertiesChanged(QString, QVariantMap, QStringList)));
        m_subscribedDisplayPath.clear();
    }
    ++m_warningLevelGeneration;
    m_upowerWarningLevel = BatteryWarningLevel::None;

    m_displayDevice = m_upower ? m_upower->displayDevice() : nullptr;
    if (m_displayDevice) {
        using PhosphorServiceUPower::UPowerDevice;
        for (auto sig :
             {&UPowerDevice::percentageChanged, &UPowerDevice::stateChanged, &UPowerDevice::isPresentChanged,
              &UPowerDevice::typeChanged, &UPowerDevice::timeToEmptyChanged, &UPowerDevice::timeToFullChanged}) {
            QObject::connect(m_displayDevice, sig, this, &PowerPolicyController::syncFromUPower);
        }
        const QString path = m_displayDevice->dbusPath();
        if (!path.isEmpty() && !m_upowerService.isEmpty() && m_systemBus.isConnected()) {
            if (m_systemBus.connect(m_upowerService, path, QString::fromLatin1(kDbusPropertiesIface),
                                    QStringLiteral("PropertiesChanged"), this,
                                    SLOT(handleDisplayPropertiesChanged(QString, QVariantMap, QStringList)))) {
                m_subscribedDisplayPath = path;
            }
            queryDisplayWarningLevel(path);
        }
    }
    syncFromUPower();
}

void PowerPolicyController::queryDisplayWarningLevel(const QString& displayPath)
{
    if (displayPath.isEmpty() || m_upowerService.isEmpty() || !m_systemBus.isConnected()) {
        return;
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(m_upowerService, displayPath,
                                                      QString::fromLatin1(kDbusPropertiesIface), QStringLiteral("Get"));
    msg << QString::fromLatin1(kUPowerDeviceIface) << QStringLiteral("WarningLevel");
    const quint64 gen = m_warningLevelGeneration;
    const QPointer<PowerPolicyController> self(this);
    auto* watcher = new QDBusPendingCallWatcher(m_systemBus.asyncCall(msg, kDbusCallTimeoutMs), this);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, this, [self, gen](QDBusPendingCallWatcher* call) {
        call->deleteLater();
        if (!self || self->m_warningLevelGeneration != gen) {
            return;
        }
        const QDBusPendingReply<QDBusVariant> reply = *call;
        if (reply.isError()) {
            return;
        }
        const BatteryWarningLevel parsed = parseWarningLevel(reply.value().variant().toUInt());
        if (self->m_upowerWarningLevel != parsed) {
            self->m_upowerWarningLevel = parsed;
            self->syncFromUPower();
        }
    });
}

void PowerPolicyController::handleDisplayPropertiesChanged(const QString& iface, const QVariantMap& changed,
                                                           const QStringList& invalidated)
{
    if (iface != QLatin1String(kUPowerDeviceIface)) {
        return;
    }
    if (const auto it = changed.constFind(QStringLiteral("WarningLevel")); it != changed.constEnd()) {
        ++m_warningLevelGeneration;
        const BatteryWarningLevel parsed = parseWarningLevel(it.value().toUInt());
        if (m_upowerWarningLevel != parsed) {
            m_upowerWarningLevel = parsed;
            syncFromUPower();
        }
        return;
    }
    if (invalidated.contains(QStringLiteral("WarningLevel")) && !m_subscribedDisplayPath.isEmpty()) {
        queryDisplayWarningLevel(m_subscribedDisplayPath);
    }
}

void PowerPolicyController::handlePrepareForSleep(bool beforeSleep)
{
    const QPointer<PowerPolicyController> self(this);
    if (beforeSleep) {
        cancelCriticalGrace(/*emitCancelledSignal=*/true);
        return;
    }

    cancelCriticalGrace(/*emitCancelledSignal=*/false);
    if (!self) {
        return;
    }
    if (m_notificationController) {
        m_notificationController->checkDoNotDisturb();
        if (!self) {
            return;
        }
    }
    const bool warningCleared = m_criticalWarningSent;
    m_criticalActionTaken = false;
    m_criticalWarningSent = false;
    if (warningCleared) {
        dismissActiveBatteryNotification();
        Q_EMIT batteryStateChanged();
        if (!self) {
            return;
        }
    }
    if (m_upower) {
        m_upower->refresh();
    }
    refreshLogindCapabilities();
}

void PowerPolicyController::syncFromUPower()
{
    BatterySnapshot snap;
    if (m_upower && m_upower->available()) {
        snap.onBattery = m_upower->onBattery();
        if (m_displayDevice && m_displayDevice->isPresent()) {
            using PhosphorServiceUPower::UPowerDevice;
            const auto devType = m_displayDevice->type();
            if (devType == UPowerDevice::Battery || devType == UPowerDevice::Ups) {
                snap.hasBattery = true;
                snap.percentage = m_displayDevice->percentage();
                const auto st = m_displayDevice->state();
                snap.discharging = (st == UPowerDevice::Discharging || st == UPowerDevice::Empty);
                snap.warningLevel = m_upowerWarningLevel;
                snap.charging = (st == UPowerDevice::Charging);
                snap.secondsToEmpty = qMax(0, qRound(m_displayDevice->timeToEmpty()));
                snap.secondsToFull = qMax(0, qRound(m_displayDevice->timeToFull()));
            }
        }
    }
    applyBatterySnapshot(snap);
}

void PowerPolicyController::applyBatterySnapshot(const BatterySnapshot& snapshot)
{
    BatterySnapshot normalized = snapshot;
    if (!normalized.hasBattery) {
        normalized.onBattery = false;
        normalized.discharging = false;
        normalized.warningLevel = BatteryWarningLevel::None;
        normalized.charging = false;
        normalized.secondsToEmpty = 0;
        normalized.secondsToFull = 0;
    } else if (!normalized.onBattery) {
        normalized.discharging = false;
    }

    const bool stateChanged = (m_batteryState != normalized);
    m_batteryState = normalized;

    const QPointer<PowerPolicyController> self(this);
    if (m_idleController) {
        m_idleController->setOnBattery(isOnBattery());
        if (!self) {
            return;
        }
    }

    const bool warningsChanged = evaluateBatteryPolicy();
    if (!self) {
        return;
    }

    if (stateChanged || warningsChanged) {
        Q_EMIT batteryStateChanged();
    }
}

bool PowerPolicyController::evaluateBatteryPolicy()
{
    const QPointer<PowerPolicyController> self(this);
    const bool prevLowSent = m_lowWarningSent;
    const bool prevCritSent = m_criticalWarningSent;
    const auto warningsChanged = [this, prevLowSent, prevCritSent]() noexcept {
        return m_lowWarningSent != prevLowSent || m_criticalWarningSent != prevCritSent;
    };

    // Desktop (no battery) or plugged into AC: reset all discharge-cycle latches
    // and cancel any active critical countdown immediately.
    if (!m_batteryState.hasBattery || !m_batteryState.onBattery) {
        const bool hadGrace = m_criticalGraceActive;
        cancelCriticalGrace(/*emitCancelledSignal=*/hadGrace);
        if (!self) {
            return false;
        }
        if (m_lowWarningSent || m_criticalWarningSent || m_criticalActionTaken) {
            m_lowWarningSent = false;
            m_criticalWarningSent = false;
            m_criticalActionTaken = false;
            dismissActiveBatteryNotification();
        }
        return warningsChanged();
    }

    // Cancel any active countdown and dismiss stale countdown text when critical action is Ignore.
    if (m_criticalAction == CriticalAction::Ignore && m_criticalGraceActive) {
        cancelCriticalGrace(/*emitCancelledSignal=*/true);
        if (!self) {
            return false;
        }
        withdrawCriticalWarning();
    }

    // On battery, but not actively discharging (e.g. charging / fully charged):
    // cancel any pending critical countdown and wait.
    if (!m_batteryState.discharging) {
        if (m_criticalGraceActive) {
            cancelCriticalGrace(/*emitCancelledSignal=*/true);
            if (!self) {
                return false;
            }
            withdrawCriticalWarning();
        }
        return warningsChanged();
    }

    const bool validPct = std::isfinite(m_batteryState.percentage) && m_batteryState.percentage >= 0.0;
    const double pct = validPct ? std::clamp(m_batteryState.percentage, 0.0, 100.0) : -1.0;

    // The critical warning that is out names a countdown that stopped. The low
    // warning takes its place, or it goes.
    bool staleCriticalWarning = false;

    // Hysteresis reset if charge rises back above threshold + hysteresis (for example,
    // after a load spike ends or a hot-swappable battery is attached).
    if (validPct) {
        if (pct >= static_cast<double>(m_criticalBatteryThresholdPct + HysteresisPct)
            && m_batteryState.warningLevel < BatteryWarningLevel::Critical) {
            // Also with no warning out: an action that failed late has none.
            m_criticalActionTaken = false;
            if (m_criticalGraceActive) {
                cancelCriticalGrace(/*emitCancelledSignal=*/true);
                if (!self) {
                    return false;
                }
            }
            if (m_criticalWarningSent) {
                m_criticalWarningSent = false;
                m_lowWarningSent = false;
                staleCriticalWarning = true;
            }
        }
        if (m_lowWarningSent && pct >= static_cast<double>(m_lowBatteryThresholdPct + HysteresisPct)
            && m_batteryState.warningLevel < BatteryWarningLevel::Low) {
            m_lowWarningSent = false;
            dismissActiveBatteryNotification();
        }
    }

    const bool isCritical = (m_batteryState.warningLevel >= BatteryWarningLevel::Critical)
        || (validPct && pct <= static_cast<double>(m_criticalBatteryThresholdPct));

    if (isCritical) {
        const int roundedPct = validPct ? clampRoundedPercent(pct) : m_criticalBatteryThresholdPct;
        // Suppress a separate low-battery notification once critical level is reached.
        m_lowWarningSent = true;

        // No countdown runs while an app holds off the sleep.
        const bool countsDown = !m_criticalActionTaken && m_criticalAction != CriticalAction::Ignore
            && (m_overrideSuspendInhibitOnCritical || !isSuspendInhibited());
        const bool willHibernate = (m_criticalAction == CriticalAction::Hibernate) && canHibernateResolved();
        // The warning that is out names a countdown that does not come, does not name the one that starts now, or
        // names a different action.
        if (m_criticalWarningSent && !m_criticalActionTaken
            && ((!m_criticalGraceActive && m_criticalWarningCountsDown != countsDown)
                || (m_criticalWarningCountsDown && countsDown && m_criticalWarningHibernates != willHibernate))) {
            withdrawCriticalWarning();
            m_lowWarningSent = true;
        }

        if (!m_criticalWarningSent) {
            m_criticalWarningSent = true;
            m_criticalWarningCountsDown = countsDown;
            m_criticalWarningHibernates = willHibernate;
            // An update of a warning that the user has read shows no popup, so this one is new.
            dismissActiveBatteryNotification();
            const int seconds = m_criticalGraceActive
                ? static_cast<int>(std::ceil(m_criticalGraceTimer.remainingTime() / 1000.0))
                : m_criticalGraceSec;
            QString body;
            if (!countsDown) {
                body = QStringLiteral("Battery is at %1%. Connect power now.").arg(roundedPct);
            } else {
                if (seconds == 1) {
                    body = willHibernate
                        ? QStringLiteral("Battery is at %1%. The system hibernates in 1 second.").arg(roundedPct)
                        : QStringLiteral("Battery is at %1%. The system suspends in 1 second.").arg(roundedPct);
                } else if (seconds > 1) {
                    body = willHibernate ? QStringLiteral("Battery is at %1%. The system hibernates in %2 seconds.")
                                               .arg(roundedPct)
                                               .arg(seconds)
                                         : QStringLiteral("Battery is at %1%. The system suspends in %2 seconds.")
                                               .arg(roundedPct)
                                               .arg(seconds);
                } else {
                    body = willHibernate
                        ? QStringLiteral("Battery is at %1%. The system hibernates now.").arg(roundedPct)
                        : QStringLiteral("Battery is at %1%. The system suspends now.").arg(roundedPct);
                }
            }
            sendBatteryNotification(QStringLiteral("Battery critically low"), body, QStringLiteral("battery-caution"),
                                    /*urgency=*/2);
            if (!self) {
                return false;
            }
            Q_EMIT criticalBatteryWarned(roundedPct, seconds);
            if (!self) {
                return false;
            }
        }

        if (countsDown && !m_criticalGraceActive) {
            const int delayMs =
                m_criticalGraceDelayOverrideMs >= 0 ? m_criticalGraceDelayOverrideMs : (m_criticalGraceSec * 1000);
            if (delayMs <= 0) {
                if (!executeCriticalAction() && self) {
                    replaceCriticalWarning();
                }
            } else {
                startCriticalGrace();
            }
            if (!self) {
                return false;
            }
        }
        return warningsChanged();
    }

    // If battery recovered above critical (even within hysteresis), make sure no
    // stale grace countdown remains running.
    if (m_criticalGraceActive && validPct && pct > static_cast<double>(m_criticalBatteryThresholdPct)
        && m_batteryState.warningLevel < BatteryWarningLevel::Critical) {
        cancelCriticalGrace(/*emitCancelledSignal=*/true);
        if (!self) {
            return false;
        }
        m_criticalWarningSent = false;
        m_lowWarningSent = false;
        staleCriticalWarning = true;
    }

    const bool isLow = (m_batteryState.warningLevel == BatteryWarningLevel::Low)
        || (validPct && pct <= static_cast<double>(m_lowBatteryThresholdPct));

    if (isLow && !m_lowWarningSent) {
        m_lowWarningSent = true;
        const int roundedPct = validPct ? clampRoundedPercent(pct) : m_lowBatteryThresholdPct;
        sendBatteryNotification(QStringLiteral("Battery low"),
                                QStringLiteral("Battery is at %1%. Connect power soon.").arg(roundedPct),
                                QStringLiteral("battery-low"), /*urgency=*/1);
        if (!self) {
            return false;
        }
        Q_EMIT lowBatteryWarned(roundedPct);
        if (!self) {
            return false;
        }
    } else if (staleCriticalWarning) {
        dismissActiveBatteryNotification();
    }
    return warningsChanged();
}

void PowerPolicyController::startCriticalGrace()
{
    if (m_criticalGraceActive) {
        return;
    }
    const int delayMs =
        m_criticalGraceDelayOverrideMs >= 0 ? m_criticalGraceDelayOverrideMs : (m_criticalGraceSec * 1000);
    m_criticalGraceActive = true;
    m_criticalGraceTimer.start(std::max(1, delayMs));
    Q_EMIT criticalGraceActiveChanged();
}

void PowerPolicyController::cancelCriticalGrace(bool emitCancelledSignal)
{
    m_criticalGraceTimer.stop();
    if (!m_criticalGraceActive) {
        return;
    }
    m_criticalGraceActive = false;
    const QPointer<PowerPolicyController> self(this);
    Q_EMIT criticalGraceActiveChanged();
    if (self && emitCancelledSignal) {
        Q_EMIT criticalCountdownCancelled();
    }
}

void PowerPolicyController::handleCriticalGraceTimeout()
{
    if (!m_criticalGraceActive) {
        return;
    }
    m_criticalGraceActive = false;
    const QPointer<PowerPolicyController> self(this);
    Q_EMIT criticalGraceActiveChanged();
    if (!self) {
        return;
    }

    if (!isDischarging() || m_criticalAction == CriticalAction::Ignore || m_criticalActionTaken) {
        return;
    }
    const bool validPct = std::isfinite(m_batteryState.percentage) && m_batteryState.percentage >= 0.0;
    const bool stillCritical = (m_batteryState.warningLevel >= BatteryWarningLevel::Critical)
        || (validPct && m_batteryState.percentage <= static_cast<double>(m_criticalBatteryThresholdPct));
    if (!stillCritical) {
        return;
    }

    if (!executeCriticalAction() && self) {
        replaceCriticalWarning();
    }
}

bool PowerPolicyController::triggerCriticalPowerActionNow()
{
    const QPointer<PowerPolicyController> self(this);
    cancelCriticalGrace(/*emitCancelledSignal=*/false);
    if (!self) {
        return false;
    }
    if (executeCriticalAction()) {
        return true;
    }
    if (self) {
        replaceCriticalWarning();
    }
    return false;
}

bool PowerPolicyController::executeCriticalAction()
{
    if (m_criticalAction == CriticalAction::Ignore) {
        return false;
    }
    if (!m_overrideSuspendInhibitOnCritical && isSuspendInhibited()) {
        qCInfo(lcPowerPolicy) << "Critical battery sleep suppressed by active suspend inhibitor";
        return false;
    }

    m_criticalActionTaken = true;
    const QPointer<PowerPolicyController> self(this);

    if (m_criticalAction == CriticalAction::Hibernate) {
        if (canHibernateResolved() && invokeHibernateAction(/*fallbackToSuspend=*/true)) {
            if (self) {
                Q_EMIT criticalActionTriggered(CriticalAction::Hibernate);
            }
            return true;
        }
        qCInfo(lcPowerPolicy) << "Hibernate is unavailable on critical battery. Falling back to suspend.";
    }

    const bool ok = invokeSuspendAction();
    if (ok && self) {
        Q_EMIT criticalActionTriggered(CriticalAction::Suspend);
    }
    return ok;
}

bool PowerPolicyController::requestIdleSuspend()
{
    if (isSuspendInhibited()) {
        qCDebug(lcPowerPolicy) << "Idle auto-suspend suppressed by active inhibitor";
        return false;
    }
    if (!canSuspendResolved()) {
        qCWarning(lcPowerPolicy) << "Idle auto-suspend skipped: suspend is not supported";
        return false;
    }
    return invokeSuspendAction();
}

void PowerPolicyController::refreshLogindCapabilities()
{
    if (!m_useDbusBackend || m_logindService.isEmpty() || !m_systemBus.isConnected()) {
        return;
    }
    queryLogindCapability(QStringLiteral("CanSuspend"), &m_canSuspend);
    queryLogindCapability(QStringLiteral("CanHibernate"), &m_canHibernate);
}

void PowerPolicyController::queryLogindCapability(const QString& method, LogindAvailability* target)
{
    QDBusMessage msg = QDBusMessage::createMethodCall(m_logindService, QString::fromLatin1(kLogindManagerPath),
                                                      QString::fromLatin1(kLogindManagerIface), method);
    auto* watcher = new QDBusPendingCallWatcher(m_systemBus.asyncCall(msg, kDbusCallTimeoutMs), this);
    const QPointer<PowerPolicyController> self(this);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, this, [self, target](QDBusPendingCallWatcher* call) {
        call->deleteLater();
        if (!self) {
            return;
        }
        const QDBusPendingReply<QString> reply = *call;
        const QString value = reply.isError() ? QString() : reply.value().trimmed().toLower();
        if (value == QLatin1String("yes")) {
            *target = LogindAvailability::Yes;
        } else if (value == QLatin1String("no")) {
            *target = LogindAvailability::No;
        } else if (value == QLatin1String("na")) {
            *target = LogindAvailability::NotApplicable;
        } else if (value == QLatin1String("challenge")) {
            *target = LogindAvailability::Challenge;
        } else {
            *target = LogindAvailability::Unknown;
        }
        // The warning of the countdown that runs can name a different action now. With no countdown, the battery
        // state can be from before a sleep, and it must not start one.
        if (self->m_criticalGraceActive) {
            self->updateBatteryPolicy();
        }
    });
}

bool PowerPolicyController::canSuspendResolved() const
{
    if (!m_useDbusBackend) {
        return m_backend.canSuspend ? m_backend.canSuspend() : static_cast<bool>(m_backend.suspend);
    }
    return m_canSuspend != LogindAvailability::No && m_canSuspend != LogindAvailability::NotApplicable;
}

bool PowerPolicyController::canHibernateResolved() const
{
    if (!m_useDbusBackend) {
        return m_backend.canHibernate ? m_backend.canHibernate() : false;
    }
    return m_canHibernate == LogindAvailability::Yes;
}

bool PowerPolicyController::invokeSuspendAction()
{
    if (!m_useDbusBackend) {
        return m_backend.suspend ? m_backend.suspend() : false;
    }
    return callLogindPowerAction(QStringLiteral("Suspend"), /*fallbackToSuspend=*/false);
}

bool PowerPolicyController::invokeHibernateAction(bool fallbackToSuspend)
{
    if (!m_useDbusBackend) {
        return m_backend.hibernate ? m_backend.hibernate() : false;
    }
    return callLogindPowerAction(QStringLiteral("Hibernate"), fallbackToSuspend);
}

bool PowerPolicyController::callLogindPowerAction(const QString& method, bool fallbackToSuspend)
{
    if (m_logindService.isEmpty() || !m_systemBus.isConnected()) {
        qCWarning(lcPowerPolicy) << "logind" << method << "skipped: system bus is not connected";
        return false;
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(m_logindService, QString::fromLatin1(kLogindManagerPath),
                                                      QString::fromLatin1(kLogindManagerIface), method);
    // Unattended policy actions never request interactive polkit dialogs.
    msg << false;
    auto* watcher = new QDBusPendingCallWatcher(m_systemBus.asyncCall(msg, kDbusCallTimeoutMs), this);
    const QPointer<PowerPolicyController> self(this);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, this,
                     [self, method, fallbackToSuspend](QDBusPendingCallWatcher* call) {
                         call->deleteLater();
                         if (!self) {
                             return;
                         }
                         const QDBusPendingReply<> reply = *call;
                         if (reply.isError()) {
                             qCWarning(lcPowerPolicy) << "logind" << method << "failed:" << reply.error().message();
                             if (fallbackToSuspend && method != QLatin1String("Suspend")) {
                                 qCInfo(lcPowerPolicy) << "Falling back to logind Suspend";
                                 (void)self->callLogindPowerAction(QStringLiteral("Suspend"),
                                                                   /*fallbackToSuspend=*/false);
                             } else {
                                 self->replaceCriticalWarning();
                             }
                         }
                     });
    return true;
}

bool PowerPolicyController::setDisplayDimmed(bool dimmed)
{
    if (!m_useDbusBackend) {
        if (!m_backend.setDimmed) {
            return false;
        }
        const bool ok = m_backend.setDimmed(dimmed);
        if (ok) {
            m_displayDimmed = dimmed;
        }
        return ok;
    }

    if (!m_brightnessHost) {
        return false;
    }

    using PhosphorServiceBrightness::BrightnessDevice;
    if (dimmed) {
        if (m_displayDimmed) {
            return true;
        }
        m_savedBacklights.clear();
        bool dimmedAny = false;
        for (BrightnessDevice* dev : m_brightnessHost->devices()) {
            if (!dev || dev->kind() != BrightnessDevice::Display || dev->maxBrightness() <= 0) {
                continue;
            }
            dev->refresh();
            const int raw = dev->brightness();
            const int max = dev->maxBrightness();
            const int floorRaw = std::max(1, static_cast<int>(std::lround(static_cast<double>(max) * 0.05)));
            const int targetRaw = std::max(floorRaw, static_cast<int>(std::lround(static_cast<double>(raw) * 0.25)));
            if (targetRaw >= raw) {
                continue;
            }
            m_savedBacklights.insert(dev->id(), SavedBacklight{.savedRaw = raw, .dimmedRaw = targetRaw});
            dev->setBrightness(targetRaw);
            dimmedAny = true;
        }
        m_displayDimmed = dimmedAny;
        return dimmedAny;
    }

    if (!m_displayDimmed) {
        return false;
    }
    for (BrightnessDevice* dev : m_brightnessHost->devices()) {
        if (!dev || dev->kind() != BrightnessDevice::Display) {
            continue;
        }
        const auto it = m_savedBacklights.constFind(dev->id());
        if (it == m_savedBacklights.constEnd()) {
            continue;
        }
        dev->refresh();
        const int currentRaw = dev->brightness();
        // Restore only if the panel is still at the dimmed value (within +/-1 for driver
        // rounding) or at the saved value (async dim write still in flight). Preserve manual
        // brightness changes made while dimmed.
        if (std::abs(currentRaw - it->dimmedRaw) <= 1 || currentRaw == it->savedRaw) {
            dev->setBrightness(it->savedRaw);
        }
    }
    m_savedBacklights.clear();
    m_displayDimmed = false;
    return true;
}

void PowerPolicyController::sendBatteryNotification(const QString& summary, const QString& body, const QString& icon,
                                                    int urgency)
{
    if (!m_useDbusBackend) {
        if (m_backend.notify) {
            m_activeNotificationId = m_backend.notify(summary, body, icon, urgency, m_activeNotificationId);
        }
        return;
    }
    if (m_notificationController) {
        m_activeNotificationId =
            m_notificationController->sendWithOptions(summary, body, icon, urgency, m_activeNotificationId);
    }
}

// The critical popup stays until the user acts, and its text names a countdown
// that does not run any more. The next countdown sends a new warning.
void PowerPolicyController::withdrawCriticalWarning()
{
    m_criticalWarningSent = false;
    // A battery that is still low gets the low warning again.
    m_lowWarningSent = false;
    dismissActiveBatteryNotification();
}

// The computer does not sleep after the countdown, so the warning without a
// countdown takes the place of the shown one.
void PowerPolicyController::replaceCriticalWarning()
{
    // A failed idle suspend does not stop the countdown that runs.
    if (m_criticalGraceActive || !m_criticalWarningSent || !m_criticalWarningCountsDown) {
        return;
    }
    withdrawCriticalWarning();
    const QPointer<PowerPolicyController> self(this);
    (void)evaluateBatteryPolicy();
    if (self) {
        Q_EMIT batteryStateChanged();
    }
}

void PowerPolicyController::dismissActiveBatteryNotification()
{
    if (m_activeNotificationId == 0) {
        return;
    }
    const uint id = m_activeNotificationId;
    m_activeNotificationId = 0;
    if (!m_useDbusBackend) {
        if (m_backend.dismissNotification) {
            m_backend.dismissNotification(id);
        }
        return;
    }
    if (m_notificationController) {
        m_notificationController->dismissPopup(id);
    }
}

} // namespace PhosphorShellApp
