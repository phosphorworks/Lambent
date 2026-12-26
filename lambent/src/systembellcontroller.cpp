// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "SystemBellController.h"

#include "PhosphorLiveController.h"

#include <PhosphorPaths/SuiteDirectories.h>

#include <QDir>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QProcess>
#include <QStandardPaths>

#include <algorithm>
#include <array>
#include <utility>

namespace PhosphorShellApp {

namespace {

Q_LOGGING_CATEGORY(lcSystemBell, "lambent.systembell", QtWarningMsg)

using Kind = ConfigRule::Kind;

constexpr QLatin1StringView kEnabled("enabled");
constexpr QLatin1StringView kAudible("audible");
constexpr QLatin1StringView kVisual("visual");
constexpr QLatin1StringView kRespectDoNotDisturb("respectDoNotDisturb");
constexpr QLatin1StringView kSoundPath("soundPath");
constexpr QLatin1StringView kMinInterval("minIntervalMs");

constexpr std::array kBellRules{
    ConfigRule{.path = kEnabled, .fallback = 1},
    ConfigRule{.path = kAudible, .fallback = 1},
    ConfigRule{.path = kVisual, .fallback = 1},
    ConfigRule{.path = kRespectDoNotDisturb, .fallback = 1},
    ConfigRule{.path = kSoundPath, .kind = Kind::Text, .maximum = SystemBellController::MaxSoundPathLength},
    ConfigRule{.path = kMinInterval,
               .kind = Kind::Integer,
               .fallback = SystemBellController::DefaultMinIntervalMs,
               .maximum = SystemBellController::MaxMinIntervalMs},
};

constexpr std::array<QLatin1String, 6> kFreedesktopBellRelativePaths{{
    QLatin1String("freedesktop/stereo/bell.oga"),
    QLatin1String("freedesktop/stereo/bell.ogg"),
    QLatin1String("freedesktop/stereo/bell.wav"),
    QLatin1String("freedesktop/bell.oga"),
    QLatin1String("freedesktop/bell.ogg"),
    QLatin1String("freedesktop/bell.wav"),
}};

[[nodiscard]] int clampMinIntervalMs(qint64 value) noexcept
{
    return static_cast<int>(std::clamp<qint64>(value, 0, SystemBellController::MaxMinIntervalMs));
}

[[nodiscard]] int clampCueDurationMs(int value) noexcept
{
    return std::clamp(value, 50, SystemBellController::MaxVisualCueDurationMs);
}

[[nodiscard]] bool isReadableRegularFile(const QString& path)
{
    if (path.isEmpty()) {
        return false;
    }
    const QFileInfo info(path);
    return info.exists() && info.isFile() && info.isReadable();
}

} // namespace

SystemBellController::SystemBellController(QObject* parent)
    : QObject(parent)
    , m_config(PhosphorPaths::appConfigDir() + QStringLiteral("/bell.json"), kBellRules)
{
    init();
}

SystemBellController::SystemBellController(QString configPath, SoundPlayer soundPlayer, QObject* parent)
    : QObject(parent)
    , m_config(std::move(configPath), kBellRules)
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
    cleanupActivePlayer();
}

void SystemBellController::init()
{
    m_elapsedTimer.start();
    m_soundSearchDirs = defaultSoundSearchDirs();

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
    m_enabled = m_config.value(kEnabled).toBool();
    m_audible = m_config.value(kAudible).toBool();
    m_visual = m_config.value(kVisual).toBool();
    m_respectDoNotDisturb = m_config.value(kRespectDoNotDisturb).toBool();
    m_soundPath = m_config.value(kSoundPath).toString().trimmed();
    m_minIntervalMs = m_config.value(kMinInterval).toInt();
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
        const QString resolvedSound = resolveSoundPath(m_soundPath, m_soundSearchDirs);
        if (m_soundPlayer) {
            (void)m_soundPlayer(resolvedSound);
        } else {
            (void)playDefaultSound(resolvedSound);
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

QString SystemBellController::resolveSoundPath(const QString& configuredPath, const QStringList& searchDirs)
{
    const QString trimmed = configuredPath.trimmed();
    if (QDir::isAbsolutePath(trimmed) && isReadableRegularFile(trimmed)) {
        return QFileInfo(trimmed).absoluteFilePath();
    }
    for (const QString& dirPath : searchDirs) {
        if (dirPath.isEmpty()) {
            continue;
        }
        const QDir dir(dirPath);
        for (const QLatin1String rel : kFreedesktopBellRelativePaths) {
            const QString candidate = dir.filePath(QString(rel));
            if (isReadableRegularFile(candidate)) {
                return QFileInfo(candidate).absoluteFilePath();
            }
        }
    }
    return {};
}

QStringList SystemBellController::defaultSoundSearchDirs()
{
    QStringList dirs;
    const auto appendUnique = [&dirs](const QString& path) {
        const QString cleaned = QDir::cleanPath(path);
        if (!cleaned.isEmpty() && !dirs.contains(cleaned)) {
            dirs.append(cleaned);
        }
    };

    const QStringList dataLocations = QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation);
    for (const QString& base : dataLocations) {
        appendUnique(base + QStringLiteral("/sounds"));
    }
    appendUnique(QStringLiteral("/usr/share/sounds"));
    return dirs;
}

bool SystemBellController::playDefaultSound(const QString& soundFile)
{
    if (m_activePlayer && m_activePlayer->state() != QProcess::NotRunning) {
        return false;
    }
    if (!soundFile.isEmpty() && (!QDir::isAbsolutePath(soundFile) || soundFile.startsWith(QLatin1Char('-')))) {
        qCWarning(lcSystemBell) << "Ignoring invalid sound path:" << soundFile;
        return false;
    }

    QString program;
    QStringList args;

    if (!soundFile.isEmpty()) {
        if (const QString pwPlay = QStandardPaths::findExecutable(QStringLiteral("pw-play")); !pwPlay.isEmpty()) {
            program = pwPlay;
            args = QStringList{QStringLiteral("--"), soundFile};
        }
    }
    if (program.isEmpty()) {
        if (const QString canberra = QStandardPaths::findExecutable(QStringLiteral("canberra-gtk-play"));
            !canberra.isEmpty()) {
            program = canberra;
            if (!soundFile.isEmpty()) {
                args = QStringList{QStringLiteral("--file=") + soundFile};
            } else {
                args = QStringList{QStringLiteral("-i"), QStringLiteral("bell")};
            }
        }
    }
    if (program.isEmpty() && !soundFile.isEmpty()) {
        if (const QString paPlay = QStandardPaths::findExecutable(QStringLiteral("paplay")); !paPlay.isEmpty()) {
            program = paPlay;
            args = QStringList{QStringLiteral("--"), soundFile};
        }
    }

    if (program.isEmpty()) {
        return false;
    }

    auto* const proc = new QProcess(this);
    m_activePlayer = proc;
    proc->setProcessChannelMode(QProcess::ForwardedErrorChannel);
    QObject::connect(proc, &QProcess::finished, this, [this, proc](int, QProcess::ExitStatus) {
        if (m_activePlayer.data() == proc) {
            m_activePlayer.clear();
        }
        proc->deleteLater();
    });
    QObject::connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError) {
        if (proc->state() == QProcess::NotRunning) {
            if (m_activePlayer.data() == proc) {
                m_activePlayer.clear();
            }
            proc->deleteLater();
        }
    });
    proc->start(program, args, QIODevice::NotOpen);
    return true;
}

void SystemBellController::cleanupActivePlayer()
{
    if (!m_activePlayer) {
        return;
    }
    QProcess* const proc = m_activePlayer.data();
    m_activePlayer.clear();
    proc->disconnect(this);
    if (proc->state() != QProcess::NotRunning) {
        proc->terminate();
        if (!proc->waitForFinished(100)) {
            proc->kill();
            (void)proc->waitForFinished(100);
        }
    }
}

} // namespace PhosphorShellApp
