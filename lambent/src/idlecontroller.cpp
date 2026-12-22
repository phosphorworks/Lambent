// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "IdleController.h"

#include <PhosphorPaths/SuiteDirectories.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QPointer>
#include <QSaveFile>

#include <algorithm>
#include <utility>
#include <vector>

namespace PhosphorShellApp {

namespace {

Q_LOGGING_CATEGORY(lcIdleController, "lambent.idle", QtWarningMsg)

[[nodiscard]] int clampTimeoutSec(qint64 seconds) noexcept
{
    return static_cast<int>(std::clamp<qint64>(seconds, 0, IdleController::MaxTimeoutSec));
}

bool readProfileObject(const QJsonObject& obj, IdleController::TimeoutProfile& profile,
                       const IdleController::TimeoutProfile& defaults)
{
    bool recognized = false;
    if (obj.contains(QLatin1String("dimTimeoutSec")) && obj.value(QLatin1String("dimTimeoutSec")).isDouble()) {
        profile.dimTimeoutSec =
            clampTimeoutSec(obj.value(QLatin1String("dimTimeoutSec")).toInteger(defaults.dimTimeoutSec));
        recognized = true;
    }
    if (obj.contains(QLatin1String("lockTimeoutSec")) && obj.value(QLatin1String("lockTimeoutSec")).isDouble()) {
        profile.lockTimeoutSec =
            clampTimeoutSec(obj.value(QLatin1String("lockTimeoutSec")).toInteger(defaults.lockTimeoutSec));
        recognized = true;
    }
    if (obj.contains(QLatin1String("dpmsTimeoutSec")) && obj.value(QLatin1String("dpmsTimeoutSec")).isDouble()) {
        profile.dpmsTimeoutSec =
            clampTimeoutSec(obj.value(QLatin1String("dpmsTimeoutSec")).toInteger(defaults.dpmsTimeoutSec));
        recognized = true;
    }
    if (obj.contains(QLatin1String("suspendTimeoutSec")) && obj.value(QLatin1String("suspendTimeoutSec")).isDouble()) {
        profile.suspendTimeoutSec =
            clampTimeoutSec(obj.value(QLatin1String("suspendTimeoutSec")).toInteger(defaults.suspendTimeoutSec));
        recognized = true;
    }
    return recognized;
}

[[nodiscard]] QJsonObject writeProfileObject(const IdleController::TimeoutProfile& profile)
{
    QJsonObject obj;
    obj.insert(QLatin1String("dimTimeoutSec"), profile.dimTimeoutSec);
    obj.insert(QLatin1String("lockTimeoutSec"), profile.lockTimeoutSec);
    obj.insert(QLatin1String("dpmsTimeoutSec"), profile.dpmsTimeoutSec);
    obj.insert(QLatin1String("suspendTimeoutSec"), profile.suspendTimeoutSec);
    return obj;
}

struct StageSpec
{
    int timeoutSec = 0;
    int orderRank = 0;
    QString name;
};

} // namespace

IdleController::IdleController(QObject* parent)
    : QObject(parent)
    , m_configPath(PhosphorPaths::appConfigDir() + QStringLiteral("/idle.json"))
    , m_outputPower(std::make_unique<PhosphorWayland::OutputPowerManager>(nullptr))
{
    m_powerBackend = PowerBackend{
        .isAvailable =
            [this]() {
                return m_outputPower && m_outputPower->isAvailable();
            },
        .setAllPower =
            [this](bool on) {
                return m_outputPower && m_outputPower->setAllOutputsPower(on);
            },
        .setOutputPower =
            [this](const QString& screenName, bool on) {
                return m_outputPower && m_outputPower->setOutputPower(screenName, on);
            },
    };
    QObject::connect(m_outputPower.get(), &PhosphorWayland::OutputPowerManager::availableChanged, this,
                     &IdleController::outputPowerAvailableChanged);
    init();
    m_compositorLostCookie = PhosphorWayland::addCompositorLostCallback([this]() {
        handleCompositorLost();
    });
}

IdleController::IdleController(QString configPath, PowerBackend backend, QObject* parent)
    : QObject(parent)
    , m_configPath(std::move(configPath))
    , m_powerBackend(std::move(backend))
{
    init();
}

IdleController::~IdleController()
{
    m_armRetryTimer.stop();
    if (m_compositorLostCookie != 0) {
        PhosphorWayland::removeCompositorLostCallback(m_compositorLostCookie);
        m_compositorLostCookie = 0;
    }
}

void IdleController::init()
{
    m_armRetryTimer.setSingleShot(true);
    m_armRetryTimer.setInterval(ArmRetryIntervalMs);
    QObject::connect(&m_armRetryTimer, &QTimer::timeout, this, &IdleController::retryArmStages);

    QObject::connect(&m_idle, &PhosphorServiceIdle::IdleService::stagesChanged, this, &IdleController::stagesChanged);
    QObject::connect(&m_idle, &PhosphorServiceIdle::IdleService::currentStageChanged, this,
                     &IdleController::idleChanged);
    QObject::connect(&m_idle, &PhosphorServiceIdle::IdleService::inhibitedChanged, this, [this]() {
        const QPointer<IdleController> self(this);
        Q_EMIT inhibitedChanged();
        if (self) {
            syncSuspendInhibited();
        }
    });
    QObject::connect(&m_idle, &PhosphorServiceIdle::IdleService::idled, this, &IdleController::handleStageReached);
    QObject::connect(&m_idle, &PhosphorServiceIdle::IdleService::resumed, this, &IdleController::handleResumed);

    m_lastSuspendInhibited = isSuspendInhibited();
    loadConfig();
    rebuildStages();
}

bool IdleController::isIdleSupported() const
{
    return m_idle.isSupported();
}

bool IdleController::isIdle() const
{
    return m_idle.isIdle();
}

bool IdleController::isInhibited() const
{
    return m_idle.isInhibited();
}

bool IdleController::isSuspendInhibited() const
{
    if (m_idle.isInhibited()) {
        return true;
    }
    return m_powerBackend.isSuspendInhibited ? m_powerBackend.isSuspendInhibited() : false;
}

QString IdleController::currentStageName() const
{
    return m_idle.currentStageName();
}

QVariantList IdleController::stages() const
{
    return m_idle.stages();
}

bool IdleController::isOutputPowerAvailable() const
{
    return m_powerBackend.isAvailable ? m_powerBackend.isAvailable() : false;
}

int IdleController::effectiveDimTimeoutSec() const noexcept
{
    if (m_compositorOwnsIdle && !m_hasUserConfig) {
        return 0;
    }
    return activeProfile().dimTimeoutSec;
}

int IdleController::effectiveLockTimeoutSec() const noexcept
{
    if (m_compositorOwnsIdle && !m_hasUserConfig) {
        return 0;
    }
    return activeProfile().lockTimeoutSec;
}

int IdleController::effectiveDpmsTimeoutSec() const noexcept
{
    if (m_compositorOwnsIdle && !m_hasUserConfig) {
        return 0;
    }
    return activeProfile().dpmsTimeoutSec;
}

int IdleController::effectiveSuspendTimeoutSec() const noexcept
{
    if (m_compositorOwnsIdle && !m_hasUserConfig) {
        return 0;
    }
    return activeProfile().suspendTimeoutSec;
}

void IdleController::setOnBattery(bool onBattery)
{
    if (m_onBattery == onBattery) {
        return;
    }
    const TimeoutProfile prevActive = activeProfile();
    m_onBattery = onBattery;
    const QPointer<IdleController> self(this);
    rebuildStages();
    if (!self) {
        return;
    }
    Q_EMIT onBatteryChanged();
    if (self && prevActive != activeProfile()) {
        Q_EMIT timeoutsChanged();
    }
}

void IdleController::updateProfileField(TimeoutProfile& profile, int TimeoutProfile::* field, int seconds)
{
    const int clamped = clampTimeoutSec(seconds);
    const bool changed = (profile.*field != clamped) || !m_hasUserConfig;
    if (!changed) {
        return;
    }
    profile.*field = clamped;
    m_hasUserConfig = true;
    saveConfig();
    const QPointer<IdleController> self(this);
    rebuildStages();
    if (self) {
        Q_EMIT timeoutsChanged();
    }
}

void IdleController::setDimTimeoutSec(int seconds)
{
    updateProfileField(m_onBattery ? m_batteryProfile : m_acProfile, &TimeoutProfile::dimTimeoutSec, seconds);
}

void IdleController::setLockTimeoutSec(int seconds)
{
    updateProfileField(m_onBattery ? m_batteryProfile : m_acProfile, &TimeoutProfile::lockTimeoutSec, seconds);
}

void IdleController::setDpmsTimeoutSec(int seconds)
{
    updateProfileField(m_onBattery ? m_batteryProfile : m_acProfile, &TimeoutProfile::dpmsTimeoutSec, seconds);
}

void IdleController::setSuspendTimeoutSec(int seconds)
{
    updateProfileField(m_onBattery ? m_batteryProfile : m_acProfile, &TimeoutProfile::suspendTimeoutSec, seconds);
}

void IdleController::setAcDimTimeoutSec(int seconds)
{
    updateProfileField(m_acProfile, &TimeoutProfile::dimTimeoutSec, seconds);
}

void IdleController::setAcLockTimeoutSec(int seconds)
{
    updateProfileField(m_acProfile, &TimeoutProfile::lockTimeoutSec, seconds);
}

void IdleController::setAcDpmsTimeoutSec(int seconds)
{
    updateProfileField(m_acProfile, &TimeoutProfile::dpmsTimeoutSec, seconds);
}

void IdleController::setAcSuspendTimeoutSec(int seconds)
{
    updateProfileField(m_acProfile, &TimeoutProfile::suspendTimeoutSec, seconds);
}

void IdleController::setBatteryDimTimeoutSec(int seconds)
{
    updateProfileField(m_batteryProfile, &TimeoutProfile::dimTimeoutSec, seconds);
}

void IdleController::setBatteryLockTimeoutSec(int seconds)
{
    updateProfileField(m_batteryProfile, &TimeoutProfile::lockTimeoutSec, seconds);
}

void IdleController::setBatteryDpmsTimeoutSec(int seconds)
{
    updateProfileField(m_batteryProfile, &TimeoutProfile::dpmsTimeoutSec, seconds);
}

void IdleController::setBatterySuspendTimeoutSec(int seconds)
{
    updateProfileField(m_batteryProfile, &TimeoutProfile::suspendTimeoutSec, seconds);
}

void IdleController::setCompositorOwnsIdle(bool owned)
{
    if (m_compositorOwnsIdle == owned) {
        return;
    }
    m_compositorOwnsIdle = owned;
    const QPointer<IdleController> self(this);
    rebuildStages();
    if (self) {
        Q_EMIT compositorOwnsIdleChanged();
    }
}

void IdleController::setDimHandler(std::function<bool(bool)> handler)
{
    m_powerBackend.setDimmed = std::move(handler);
}

void IdleController::setSuspendHandler(std::function<bool()> handler)
{
    m_powerBackend.requestSuspend = std::move(handler);
}

void IdleController::setSuspendInhibitedProvider(std::function<bool()> provider)
{
    m_powerBackend.isSuspendInhibited = std::move(provider);
    syncSuspendInhibited();
}

void IdleController::notifySuspendInhibitedChanged()
{
    syncSuspendInhibited();
}

int IdleController::inhibit()
{
    ++m_stageGeneration;
    ++m_ladderGeneration;
    m_suspendDeferredByInhibit = false;
    return m_idle.inhibit();
}

bool IdleController::release(int cookie)
{
    return m_idle.release(cookie);
}

bool IdleController::setAllOutputsPower(bool on)
{
    if (!m_powerBackend.setAllPower) {
        return false;
    }
    const bool ok = m_powerBackend.setAllPower(on);
    if (ok && on && m_dpmsOffByIdle) {
        m_dpmsOffByIdle = false;
        Q_EMIT dpmsOffChanged();
    }
    return ok;
}

bool IdleController::setOutputPower(const QString& screenName, bool on)
{
    if (screenName.isEmpty() || !m_powerBackend.setOutputPower) {
        return false;
    }
    return m_powerBackend.setOutputPower(screenName, on);
}

void IdleController::reloadConfig()
{
    const TimeoutProfile prevAc = m_acProfile;
    const TimeoutProfile prevBattery = m_batteryProfile;
    const bool prevHasUser = m_hasUserConfig;
    const QPointer<IdleController> self(this);
    loadConfig();
    rebuildStages();
    if (self && (prevAc != m_acProfile || prevBattery != m_batteryProfile || prevHasUser != m_hasUserConfig)) {
        Q_EMIT timeoutsChanged();
    }
}

void IdleController::handleStageReached(int stage)
{
    const QVariantList currentStages = m_idle.stages();
    if (stage <= 0 || currentStages.isEmpty() || m_idle.isInhibited()) {
        return;
    }
    const int capped = std::min(stage, static_cast<int>(currentStages.size()));
    const int start = std::max(1, m_lastHandledStage + 1);
    if (capped < start) {
        return;
    }

    const QPointer<IdleController> self(this);
    const quint64 gen = m_stageGeneration;

    for (int i = start; i <= capped; ++i) {
        if (!self || self->m_stageGeneration != gen || self->m_idle.isInhibited()) {
            return;
        }
        m_lastHandledStage = i;
        const QString name =
            currentStages[static_cast<qsizetype>(i - 1)].toMap().value(PhosphorServiceIdle::StageKey::Name).toString();
        if (name == QLatin1String("dim")) {
            if (m_powerBackend.setDimmed && m_powerBackend.setDimmed(true) && self && self->m_stageGeneration == gen
                && !m_dimmedByIdle) {
                m_dimmedByIdle = true;
                Q_EMIT dimmedChanged();
            }
            if (self && self->m_stageGeneration == gen && !self->m_idle.isInhibited()) {
                Q_EMIT dimRequested();
            }
        } else if (name == QLatin1String("lock")) {
            Q_EMIT lockRequested();
        } else if (name == QLatin1String("dpms")) {
            if (setAllOutputsPower(false) && self && self->m_stageGeneration == gen && !m_dpmsOffByIdle) {
                m_dpmsOffByIdle = true;
                Q_EMIT dpmsOffChanged();
            }
        } else if (name == QLatin1String("suspend")) {
            if (isSuspendInhibited()) {
                m_suspendDeferredByInhibit = true;
                qCDebug(lcIdleController) << "Idle auto-suspend deferred by active suspend or idle inhibitor";
                continue;
            }
            m_suspendDeferredByInhibit = false;
            executeSuspendStage();
        }
    }
}

void IdleController::executeSuspendStage()
{
    const QPointer<IdleController> self(this);
    const quint64 gen = m_stageGeneration;
    Q_EMIT suspendRequested();
    if (!self || self->m_stageGeneration != gen || self->m_idle.isInhibited() || self->isSuspendInhibited()) {
        return;
    }
    if (m_powerBackend.requestSuspend) {
        (void)m_powerBackend.requestSuspend();
    }
}

void IdleController::syncSuspendInhibited()
{
    const bool current = isSuspendInhibited();
    const bool changed = (current != m_lastSuspendInhibited);
    const bool released = m_lastSuspendInhibited && !current;
    m_lastSuspendInhibited = current;

    const QPointer<IdleController> self(this);
    if (changed) {
        Q_EMIT suspendInhibitedChanged();
        if (!self) {
            return;
        }
    }
    if (released && m_suspendDeferredByInhibit && !m_compositorLost && !m_idle.isInhibited() && !isSuspendInhibited()
        && effectiveSuspendTimeoutSec() > 0) {
        m_suspendDeferredByInhibit = false;
        executeSuspendStage();
    }
}

void IdleController::handleResumed()
{
    ++m_stageGeneration;
    m_lastHandledStage = 0;
    m_suspendDeferredByInhibit = false;
    const QPointer<IdleController> self(this);
    restoreBrightnessFromIdle();
    if (self) {
        wakeOutputsFromIdle();
    }
}

void IdleController::handleSystemResumed()
{
    const QPointer<IdleController> self(this);
    handleResumed();
    if (!self || m_compositorLost || m_idle.isInhibited() || !m_idle.isIdle()) {
        return;
    }
    const QVariantList desired = m_idle.stages();
    if (desired.isEmpty()) {
        return;
    }
    const quint64 ladderGen = m_ladderGeneration;
    // Clear and re-set so IdleService re-arms fresh timers after waking from sleep.
    // setStages({}) synchronously emits resumed() -> handleResumed() -> ++m_stageGeneration,
    // so guard with m_ladderGeneration (incremented only on ladder/inhibit/compositor changes).
    m_idle.setStages({});
    if (!self || self->m_compositorLost || self->m_idle.isInhibited() || self->m_ladderGeneration != ladderGen
        || !self->m_idle.stages().isEmpty()) {
        return;
    }
    m_idle.setStages(desired);
    if (!self || self->m_compositorLost || self->m_idle.isInhibited() || self->m_ladderGeneration != ladderGen) {
        return;
    }
    if (!m_idle.isArmed() && m_idle.isSupported() && !m_armRetryTimer.isActive()) {
        m_armRetries = 0;
        m_armRetryTimer.start();
    } else if (m_idle.isArmed()) {
        m_armRetryTimer.stop();
        m_armRetries = 0;
    }
}

void IdleController::loadConfig()
{
    m_acProfile = defaultAcProfile();
    m_batteryProfile = defaultBatteryProfile();
    m_hasUserConfig = false;

    if (m_configPath.isEmpty()) {
        return;
    }
    QFile file(m_configPath);
    if (!file.exists()) {
        return;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        qCWarning(lcIdleController) << "Could not open idle config:" << m_configPath << file.errorString();
        return;
    }
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        qCWarning(lcIdleController) << "Ignoring invalid idle config:" << m_configPath << err.errorString();
        return;
    }

    const QJsonObject obj = doc.object();
    bool recognized = false;
    if (obj.contains(QLatin1String("ac")) && obj.value(QLatin1String("ac")).isObject()) {
        recognized =
            readProfileObject(obj.value(QLatin1String("ac")).toObject(), m_acProfile, defaultAcProfile()) || recognized;
    }
    if (obj.contains(QLatin1String("battery")) && obj.value(QLatin1String("battery")).isObject()) {
        recognized =
            readProfileObject(obj.value(QLatin1String("battery")).toObject(), m_batteryProfile, defaultBatteryProfile())
            || recognized;
    }
    m_hasUserConfig = recognized;
}

void IdleController::saveConfig() const
{
    if (m_configPath.isEmpty()) {
        return;
    }
    const QFileInfo info(m_configPath);
    if (!QDir().mkpath(info.absolutePath())) {
        qCWarning(lcIdleController) << "Could not create idle config directory:" << info.absolutePath();
        return;
    }
    QSaveFile out(m_configPath);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        qCWarning(lcIdleController) << "Could not write idle config:" << m_configPath << out.errorString();
        return;
    }
    QJsonObject obj;
    obj.insert(QLatin1String("ac"), writeProfileObject(m_acProfile));
    obj.insert(QLatin1String("battery"), writeProfileObject(m_batteryProfile));
    out.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    if (!out.commit()) {
        qCWarning(lcIdleController) << "Could not commit idle config:" << m_configPath << out.errorString();
    }
}

void IdleController::rebuildStages()
{
    const int dimSec = m_compositorLost ? 0 : effectiveDimTimeoutSec();
    const int lockSec = m_compositorLost ? 0 : effectiveLockTimeoutSec();
    const int dpmsSec = m_compositorLost ? 0 : effectiveDpmsTimeoutSec();
    const int suspendSec = m_compositorLost ? 0 : effectiveSuspendTimeoutSec();

    std::vector<StageSpec> specs;
    specs.reserve(4);
    if (dimSec > 0) {
        specs.push_back(StageSpec{.timeoutSec = dimSec, .orderRank = 0, .name = QStringLiteral("dim")});
    }
    if (lockSec > 0) {
        specs.push_back(StageSpec{.timeoutSec = lockSec, .orderRank = 1, .name = QStringLiteral("lock")});
    }
    if (dpmsSec > 0) {
        specs.push_back(StageSpec{.timeoutSec = dpmsSec, .orderRank = 2, .name = QStringLiteral("dpms")});
    }
    if (suspendSec > 0) {
        specs.push_back(StageSpec{.timeoutSec = suspendSec, .orderRank = 3, .name = QStringLiteral("suspend")});
    }
    std::stable_sort(specs.begin(), specs.end(), [](const StageSpec& a, const StageSpec& b) {
        if (a.timeoutSec != b.timeoutSec) {
            return a.timeoutSec < b.timeoutSec;
        }
        return a.orderRank < b.orderRank;
    });

    QVariantList nextStages;
    nextStages.reserve(static_cast<qsizetype>(specs.size()));
    for (const StageSpec& spec : specs) {
        nextStages.append(QVariantMap{
            {PhosphorServiceIdle::StageKey::Name, spec.name},
            {PhosphorServiceIdle::StageKey::TimeoutMs, static_cast<qint64>(spec.timeoutSec) * 1000},
        });
    }

    const QPointer<IdleController> self(this);
    const bool changed = (nextStages != m_idle.stages());
    if (changed) {
        ++m_stageGeneration;
        ++m_ladderGeneration;
        m_lastHandledStage = 0;
        m_suspendDeferredByInhibit = false;
    }
    if (suspendSec <= 0) {
        m_suspendDeferredByInhibit = false;
    }
    m_idle.setStages(nextStages);
    if (!self) {
        return;
    }

    if (!m_compositorLost && !nextStages.isEmpty() && m_idle.isSupported() && !m_idle.isInhibited()
        && !m_idle.isArmed()) {
        if (changed) {
            m_armRetries = 0;
        }
        if (m_armRetries < MaxArmRetries && !m_armRetryTimer.isActive()) {
            m_armRetryTimer.start();
        }
    } else {
        m_armRetryTimer.stop();
        m_armRetries = 0;
    }

    if (dimSec <= 0 && m_dimmedByIdle) {
        restoreBrightnessFromIdle();
    }
    if (self && dpmsSec <= 0 && m_dpmsOffByIdle) {
        wakeOutputsFromIdle();
    }
}

void IdleController::retryArmStages()
{
    if (m_compositorLost || m_idle.isArmed() || !m_idle.isSupported() || m_idle.isInhibited()) {
        m_armRetries = 0;
        return;
    }
    const QVariantList desired = m_idle.stages();
    if (desired.isEmpty()) {
        m_armRetries = 0;
        return;
    }
    ++m_armRetries;
    const QPointer<IdleController> self(this);
    const quint64 gen = m_stageGeneration;
    // Clear and re-set so IdleService::setStages() does not swallow identical stages.
    m_idle.setStages({});
    if (!self || self->m_stageGeneration != gen || self->m_compositorLost || self->m_idle.isInhibited()) {
        return;
    }
    m_idle.setStages(desired);
    if (!self || self->m_stageGeneration != gen || self->m_compositorLost || self->m_idle.isInhibited()) {
        return;
    }
    if (!m_idle.isArmed() && m_armRetries < MaxArmRetries) {
        m_armRetryTimer.start();
    } else if (m_idle.isArmed()) {
        m_armRetries = 0;
    }
}

void IdleController::handleCompositorLost()
{
    const QPointer<IdleController> self(this);
    m_compositorLost = true;
    m_armRetryTimer.stop();
    m_armRetries = 0;
    const bool wasPowerAvailable = isOutputPowerAvailable();
    m_outputPower.reset();
    if (wasPowerAvailable) {
        Q_EMIT outputPowerAvailableChanged();
        if (!self) {
            return;
        }
    }
    ++m_stageGeneration;
    ++m_ladderGeneration;
    m_lastHandledStage = 0;
    m_suspendDeferredByInhibit = false;
    m_idle.setStages({});
    if (!self) {
        return;
    }
    restoreBrightnessFromIdle();
    if (self && m_dpmsOffByIdle) {
        m_dpmsOffByIdle = false;
        Q_EMIT dpmsOffChanged();
    }
}

void IdleController::restoreBrightnessFromIdle()
{
    if (!m_dimmedByIdle) {
        return;
    }
    m_dimmedByIdle = false;
    if (m_powerBackend.setDimmed) {
        (void)m_powerBackend.setDimmed(false);
    }
    Q_EMIT dimmedChanged();
}

void IdleController::wakeOutputsFromIdle()
{
    const QPointer<IdleController> self(this);
    restoreBrightnessFromIdle();
    if (!self || !m_dpmsOffByIdle) {
        return;
    }
    const bool woke = setAllOutputsPower(true);
    if (self && !woke && m_dpmsOffByIdle) {
        m_dpmsOffByIdle = false;
        Q_EMIT dpmsOffChanged();
    }
}

} // namespace PhosphorShellApp
