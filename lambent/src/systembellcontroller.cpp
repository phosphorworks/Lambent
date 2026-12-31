// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "SystemBellController.h"

#include "PhosphorLiveController.h"

#include <PhosphorPaths/SuiteDirectories.h>

#include <algorithm>
#include <utility>

namespace PhosphorShellApp {

namespace {

[[nodiscard]] int clampMinIntervalMs(qint64 value) noexcept
{
    return static_cast<int>(std::clamp<qint64>(value, 0, SystemBellController::MaxMinIntervalMs));
}

[[nodiscard]] int clampCueDurationMs(int value) noexcept
{
    return std::clamp(value, 50, SystemBellController::MaxVisualCueDurationMs);
}

} // namespace

SystemBellController::SystemBellController(QObject* parent)
    : QObject(parent)
    , m_config(PhosphorPaths::appConfigDir() + QStringLiteral("/bell.json"), BellSettings::Rules)
{
    init();
}

SystemBellController::SystemBellController(QString configPath, SoundPlayer soundPlayer, QObject* parent)
    : QObject(parent)
    , m_config(std::move(configPath), BellSettings::Rules)
    , m_soundPlayer(std::move(soundPlayer))
{
    init();
}

SystemBellController::~SystemBellController()
{
    m_visualCueTimer.stop();
    if (m_bellConnection) {
        QObject::disconnect(m_bellConnection);
    }
}

void SystemBellController::init()
{
    m_elapsedTimer.start();
    m_soundSearchDirs = BellSound::themeFolders();

    m_visualCueTimer.setSingleShot(true);
    m_visualCueTimer.setInterval(m_visualCueDurationMs);
    QObject::connect(&m_visualCueTimer, &QTimer::timeout, this, &SystemBellController::clearVisualCue);

    QObject::connect(&m_config, &ConfigFile::changed, this, &SystemBellController::applyConfig);
    readConfig();
}

void SystemBellController::attachCompositorLive(PhosphorLiveController* live)
{
    if (m_compositorLive.data() == live) {
        return;
    }
    if (m_bellConnection) {
        QObject::disconnect(m_bellConnection);
    }
    m_compositorLive = live;
    if (m_compositorLive) {
        m_bellConnection = QObject::connect(m_compositorLive, &PhosphorLiveController::systemBellRequested, this,
                                            &SystemBellController::handleBellEvent);
    }
}

void SystemBellController::setClockProvider(Clock clock)
{
    m_clock = std::move(clock);
}

void SystemBellController::setSoundSearchDirs(QStringList dirs)
{
    m_soundSearchDirs = std::move(dirs);
}

QString SystemBellController::visualCueStyle() const
{
    return m_reducedMotion ? QStringLiteral("static") : QStringLiteral("pulse");
}

void SystemBellController::setEnabled(bool enabled)
{
    if (m_enabled == enabled) {
        return;
    }
    m_enabled = enabled;
    if (!m_enabled) {
        clearVisualCue();
    }
    Q_EMIT configChanged();
}

void SystemBellController::setAudible(bool audible)
{
    if (m_audible == audible) {
        return;
    }
    m_audible = audible;
    Q_EMIT configChanged();
}

void SystemBellController::setVisual(bool visual)
{
    if (m_visual == visual) {
        return;
    }
    m_visual = visual;
    if (!m_visual) {
        clearVisualCue();
    }
    Q_EMIT configChanged();
}

void SystemBellController::setRespectDoNotDisturb(bool respect)
{
    if (m_respectDoNotDisturb == respect) {
        return;
    }
    m_respectDoNotDisturb = respect;
    if (m_respectDoNotDisturb && m_doNotDisturb) {
        clearVisualCue();
    }
    Q_EMIT configChanged();
}

void SystemBellController::setSoundPath(const QString& path)
{
    const QString trimmed = path.trimmed();
    if (m_soundPath == trimmed) {
        return;
    }
    m_soundPath = trimmed;
    Q_EMIT configChanged();
}

void SystemBellController::setMinIntervalMs(int intervalMs)
{
    const int clamped = clampMinIntervalMs(intervalMs);
    if (m_minIntervalMs == clamped) {
        return;
    }
    m_minIntervalMs = clamped;
    Q_EMIT configChanged();
}

void SystemBellController::setDoNotDisturb(bool enabled)
{
    if (m_doNotDisturb == enabled) {
        return;
    }
    m_doNotDisturb = enabled;
    if (m_doNotDisturb && m_respectDoNotDisturb) {
        clearVisualCue();
    }
    Q_EMIT doNotDisturbChanged();
}

void SystemBellController::setReducedMotion(bool reduced)
{
    if (m_reducedMotion == reduced) {
        return;
    }
    m_reducedMotion = reduced;
    Q_EMIT reducedMotionChanged();
    Q_EMIT visualCueStyleChanged();
}

void SystemBellController::setVisualCueDurationMs(int durationMs)
{
    const int clamped = clampCueDurationMs(durationMs);
    if (m_visualCueDurationMs == clamped) {
        return;
    }
    m_visualCueDurationMs = clamped;
    m_visualCueTimer.setInterval(m_visualCueDurationMs);
    Q_EMIT visualCueDurationMsChanged();
}

void SystemBellController::applyConfig()
{
    const bool prevEnabled = m_enabled;
    const bool prevAudible = m_audible;
    const bool prevVisual = m_visual;
    const bool prevRespectDnd = m_respectDoNotDisturb;
    const QString prevSoundPath = m_soundPath;
    const int prevMinIntervalMs = m_minIntervalMs;

    readConfig();

    if (!m_enabled || !m_visual || (m_respectDoNotDisturb && m_doNotDisturb)) {
        clearVisualCue();
    }

    if (prevEnabled != m_enabled || prevAudible != m_audible || prevVisual != m_visual
        || prevRespectDnd != m_respectDoNotDisturb || prevSoundPath != m_soundPath
        || prevMinIntervalMs != m_minIntervalMs) {
        Q_EMIT configChanged();
    }
}

void SystemBellController::readConfig()
{
    m_enabled = m_config.value(BellSettings::Enabled).toBool();
    m_audible = m_config.value(BellSettings::Audible).toBool();
    m_visual = m_config.value(BellSettings::Visual).toBool();
    m_respectDoNotDisturb = m_config.value(BellSettings::RespectDoNotDisturb).toBool();
    m_soundPath = m_config.value(BellSettings::SoundPath).toString().trimmed();
    m_minIntervalMs = m_config.value(BellSettings::MinInterval).toInt();
}

qint64 SystemBellController::nowMonotonicMs() const
{
    if (m_clock) {
        return m_clock();
    }
    return m_elapsedTimer.elapsed();
}

bool SystemBellController::handleBellEvent(const QVariantMap& payload)
{
    if (!m_enabled) {
        return false;
    }
    if (m_respectDoNotDisturb && m_doNotDisturb) {
        return false;
    }

    const qint64 nowMs = nowMonotonicMs();
    if (m_hasLastAcceptedBell && m_minIntervalMs > 0 && nowMs >= m_lastAcceptedBellMs
        && (nowMs - m_lastAcceptedBellMs) < m_minIntervalMs) {
        return false;
    }
    m_lastAcceptedBellMs = nowMs;
    m_hasLastAcceptedBell = true;

    const QString windowId = payload.value(QStringLiteral("windowId")).toString();
    const QString appId = payload.value(QStringLiteral("appId")).toString();
    const QString title = payload.value(QStringLiteral("title")).toString();
    const QString output = payload.value(QStringLiteral("output")).toString();
    const qint64 timestampMs = payload.value(QStringLiteral("timestampMs")).toLongLong();

    // Update all internal state before playing audio or emitting signals so
    // listeners observe a consistent snapshot regardless of signal order.
    ++m_bellCount;
    const bool activateVisual = m_visual;
    if (activateVisual) {
        m_visualCueActive = true;
        m_visualCueOutput = output;
        m_visualCueWindowId = windowId;
        m_visualCueAppId = appId;
        m_visualCueTitle = title;
        m_visualCueTimer.start(m_visualCueDurationMs);
    }

    if (m_audible) {
        const QString resolvedSound = BellSound::resolve(m_soundPath, m_soundSearchDirs);
        if (m_soundPlayer) {
            (void)m_soundPlayer(resolvedSound);
        } else {
            (void)m_sound.play(resolvedSound);
        }
    }

    const QPointer<SystemBellController> self(this);
    if (activateVisual) {
        Q_EMIT visualCueChanged();
        if (!self) {
            return true;
        }
    }
    Q_EMIT bellCountChanged();
    if (!self) {
        return true;
    }
    Q_EMIT bellRung(windowId, appId, title, output, timestampMs);
    return true;
}

void SystemBellController::clearVisualCue()
{
    m_visualCueTimer.stop();
    const bool changed = m_visualCueActive || !m_visualCueOutput.isEmpty() || !m_visualCueWindowId.isEmpty()
        || !m_visualCueAppId.isEmpty() || !m_visualCueTitle.isEmpty();
    if (!changed) {
        return;
    }
    m_visualCueActive = false;
    m_visualCueOutput.clear();
    m_visualCueWindowId.clear();
    m_visualCueAppId.clear();
    m_visualCueTitle.clear();
    Q_EMIT visualCueChanged();
}

} // namespace PhosphorShellApp
