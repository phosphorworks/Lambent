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

namespace PhosphorShellApp {

namespace {

Q_LOGGING_CATEGORY(lcIdleController, "lambent.idle", QtWarningMsg)

[[nodiscard]] int clampTimeoutSec(qint64 seconds) noexcept
{
    return static_cast<int>(std::clamp<qint64>(seconds, 0, IdleController::MaxTimeoutSec));
}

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
    QObject::connect(&m_idle, &PhosphorServiceIdle::IdleService::inhibitedChanged, this,
                     &IdleController::inhibitedChanged);
    QObject::connect(&m_idle, &PhosphorServiceIdle::IdleService::idled, this, &IdleController::handleStageReached);
    QObject::connect(&m_idle, &PhosphorServiceIdle::IdleService::resumed, this, &IdleController::handleResumed);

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

int IdleController::effectiveLockTimeoutSec() const noexcept
{
    if (m_compositorOwnsIdle && !m_hasUserConfig) {
        return 0;
    }
    return m_lockTimeoutSec;
}

int IdleController::effectiveDpmsTimeoutSec() const noexcept
{
    if (m_compositorOwnsIdle && !m_hasUserConfig) {
        return 0;
    }
    return m_dpmsTimeoutSec;
}

void IdleController::setLockTimeoutSec(int seconds)
{
    const int clamped = clampTimeoutSec(seconds);
    const bool changed = (m_lockTimeoutSec != clamped) || !m_hasUserConfig;
    if (!changed) {
        return;
    }
    m_lockTimeoutSec = clamped;
    m_hasUserConfig = true;
    saveConfig();
    rebuildStages();
    Q_EMIT timeoutsChanged();
}

void IdleController::setDpmsTimeoutSec(int seconds)
{
    const int clamped = clampTimeoutSec(seconds);
    const bool changed = (m_dpmsTimeoutSec != clamped) || !m_hasUserConfig;
    if (!changed) {
        return;
    }
    m_dpmsTimeoutSec = clamped;
    m_hasUserConfig = true;
    saveConfig();
    rebuildStages();
    Q_EMIT timeoutsChanged();
}

void IdleController::setCompositorOwnsIdle(bool owned)
{
    if (m_compositorOwnsIdle == owned) {
        return;
    }
    m_compositorOwnsIdle = owned;
    rebuildStages();
    Q_EMIT compositorOwnsIdleChanged();
}

int IdleController::inhibit()
{
    ++m_stageGeneration;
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
    const int prevLock = m_lockTimeoutSec;
    const int prevDpms = m_dpmsTimeoutSec;
    const bool prevHasUser = m_hasUserConfig;
    loadConfig();
    rebuildStages();
    if (prevLock != m_lockTimeoutSec || prevDpms != m_dpmsTimeoutSec || prevHasUser != m_hasUserConfig) {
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
        if (name == QLatin1String("lock")) {
            Q_EMIT lockRequested();
        } else if (name == QLatin1String("dpms")) {
            if (setAllOutputsPower(false) && self && self->m_stageGeneration == gen && !m_dpmsOffByIdle) {
                m_dpmsOffByIdle = true;
                Q_EMIT dpmsOffChanged();
            }
        }
    }
}

void IdleController::handleResumed()
{
    ++m_stageGeneration;
    m_lastHandledStage = 0;
    wakeOutputsFromIdle();
}

void IdleController::loadConfig()
{
    m_lockTimeoutSec = DefaultLockTimeoutSec;
    m_dpmsTimeoutSec = DefaultDpmsTimeoutSec;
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
    if (obj.contains(QLatin1String("lockTimeoutSec")) && obj.value(QLatin1String("lockTimeoutSec")).isDouble()) {
        m_lockTimeoutSec = clampTimeoutSec(obj.value(QLatin1String("lockTimeoutSec")).toInteger(DefaultLockTimeoutSec));
        recognized = true;
    }
    if (obj.contains(QLatin1String("dpmsTimeoutSec")) && obj.value(QLatin1String("dpmsTimeoutSec")).isDouble()) {
        m_dpmsTimeoutSec = clampTimeoutSec(obj.value(QLatin1String("dpmsTimeoutSec")).toInteger(DefaultDpmsTimeoutSec));
        recognized = true;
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
    obj.insert(QLatin1String("lockTimeoutSec"), m_lockTimeoutSec);
    obj.insert(QLatin1String("dpmsTimeoutSec"), m_dpmsTimeoutSec);
    out.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    if (!out.commit()) {
        qCWarning(lcIdleController) << "Could not commit idle config:" << m_configPath << out.errorString();
    }
}

void IdleController::rebuildStages()
{
    const int lockSec = m_compositorLost ? 0 : effectiveLockTimeoutSec();
    const int dpmsSec = m_compositorLost ? 0 : effectiveDpmsTimeoutSec();

    QVariantList nextStages;
    if (lockSec > 0) {
        nextStages.append(QVariantMap{
            {PhosphorServiceIdle::StageKey::Name, QStringLiteral("lock")},
            {PhosphorServiceIdle::StageKey::TimeoutMs, static_cast<qint64>(lockSec) * 1000},
        });
    }
    if (dpmsSec > 0) {
        nextStages.append(QVariantMap{
            {PhosphorServiceIdle::StageKey::Name, QStringLiteral("dpms")},
            {PhosphorServiceIdle::StageKey::TimeoutMs, static_cast<qint64>(dpmsSec) * 1000},
        });
    }
    if (nextStages.size() == 2 && dpmsSec < lockSec) {
        nextStages.swapItemsAt(0, 1);
    }

    const bool changed = (nextStages != m_idle.stages());
    if (changed) {
        ++m_stageGeneration;
        m_lastHandledStage = 0;
    }
    m_idle.setStages(nextStages);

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

    if (dpmsSec <= 0 && m_dpmsOffByIdle) {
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
    m_compositorLost = true;
    m_armRetryTimer.stop();
    m_armRetries = 0;
    const bool wasPowerAvailable = isOutputPowerAvailable();
    m_outputPower.reset();
    if (wasPowerAvailable) {
        Q_EMIT outputPowerAvailableChanged();
    }
    ++m_stageGeneration;
    m_lastHandledStage = 0;
    m_idle.setStages({});
    if (m_dpmsOffByIdle) {
        m_dpmsOffByIdle = false;
        Q_EMIT dpmsOffChanged();
    }
}

void IdleController::wakeOutputsFromIdle()
{
    if (!m_dpmsOffByIdle) {
        return;
    }
    const bool woke = setAllOutputsPower(true);
    if (!woke && m_dpmsOffByIdle) {
        m_dpmsOffByIdle = false;
        Q_EMIT dpmsOffChanged();
    }
}

} // namespace PhosphorShellApp
