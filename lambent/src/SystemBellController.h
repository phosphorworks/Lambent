// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "ConfigFile.h"
#include "SettingsTables.h"

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>

#include <functional>

class QProcess;

namespace PhosphorShellApp {

class PhosphorLiveController;

/**
 * @brief Process-global handler for compositor system bell events
 *        (`xdg_system_bell_v1` forwarded over Phosphor IPC `session.systemBell`).
 *
 * Follows the settings in `~/.config/phosphor-works/lambent/bell.json`. A setter changes only the running state, until
 * the next change of that file.
 * Respects Do Not Disturb and reduced-motion preferences with monotonic rate
 * limiting. Plays non-blocking audible alerts and exposes visual cue state for
 * Lambent's shell overlay.
 */
class SystemBellController final : public QObject
{
    Q_OBJECT

    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY configChanged)
    Q_PROPERTY(bool audible READ audible WRITE setAudible NOTIFY configChanged)
    Q_PROPERTY(bool visual READ visual WRITE setVisual NOTIFY configChanged)
    Q_PROPERTY(bool respectDoNotDisturb READ respectDoNotDisturb WRITE setRespectDoNotDisturb NOTIFY configChanged)
    Q_PROPERTY(QString soundPath READ soundPath WRITE setSoundPath NOTIFY configChanged)
    Q_PROPERTY(int minIntervalMs READ minIntervalMs WRITE setMinIntervalMs NOTIFY configChanged)
    Q_PROPERTY(bool doNotDisturb READ doNotDisturb WRITE setDoNotDisturb NOTIFY doNotDisturbChanged)
    Q_PROPERTY(bool reducedMotion READ reducedMotion WRITE setReducedMotion NOTIFY reducedMotionChanged)
    Q_PROPERTY(bool visualCueActive READ visualCueActive NOTIFY visualCueChanged)
    Q_PROPERTY(QString visualCueOutput READ visualCueOutput NOTIFY visualCueChanged)
    Q_PROPERTY(QString visualCueWindowId READ visualCueWindowId NOTIFY visualCueChanged)
    Q_PROPERTY(QString visualCueAppId READ visualCueAppId NOTIFY visualCueChanged)
    Q_PROPERTY(QString visualCueTitle READ visualCueTitle NOTIFY visualCueChanged)
    Q_PROPERTY(QString visualCueStyle READ visualCueStyle NOTIFY visualCueStyleChanged)
    Q_PROPERTY(
        int visualCueDurationMs READ visualCueDurationMs WRITE setVisualCueDurationMs NOTIFY visualCueDurationMsChanged)
    Q_PROPERTY(int bellCount READ bellCount NOTIFY bellCountChanged)

public:
    static constexpr int DefaultMinIntervalMs = BellSettings::DefaultMinIntervalMs;
    static constexpr int MaxMinIntervalMs = BellSettings::MaxMinIntervalMs;
    static constexpr int MaxSoundPathLength = BellSettings::MaxSoundPathLength;
    static constexpr int DefaultVisualCueDurationMs = 450;
    static constexpr int MaxVisualCueDurationMs = 10000;

    /// Non-blocking sound player callback. Receives the resolved audio file path (or empty string).
    using SoundPlayer = std::function<bool(const QString& soundFile)>;
    /// Monotonic millisecond clock callback for deterministic rate limiting in tests.
    using Clock = std::function<qint64()>;

    explicit SystemBellController(QObject* parent = nullptr);
    SystemBellController(QString configPath, SoundPlayer soundPlayer, QObject* parent = nullptr);
    ~SystemBellController() override;

    void attachCompositorLive(PhosphorLiveController* live);
    void setClockProvider(Clock clock);
    void setSoundSearchDirs(QStringList dirs);

    /// The settings of `bell.json`. A change of them changes the bell.
    [[nodiscard]] ConfigFile& config() noexcept
    {
        return m_config;
    }
    [[nodiscard]] bool enabled() const noexcept
    {
        return m_enabled;
    }
    [[nodiscard]] bool audible() const noexcept
    {
        return m_audible;
    }
    [[nodiscard]] bool visual() const noexcept
    {
        return m_visual;
    }
    [[nodiscard]] bool respectDoNotDisturb() const noexcept
    {
        return m_respectDoNotDisturb;
    }
    [[nodiscard]] QString soundPath() const
    {
        return m_soundPath;
    }
    [[nodiscard]] int minIntervalMs() const noexcept
    {
        return m_minIntervalMs;
    }
    [[nodiscard]] bool doNotDisturb() const noexcept
    {
        return m_doNotDisturb;
    }
    [[nodiscard]] bool reducedMotion() const noexcept
    {
        return m_reducedMotion;
    }
    [[nodiscard]] bool visualCueActive() const noexcept
    {
        return m_visualCueActive;
    }
    [[nodiscard]] QString visualCueOutput() const
    {
        return m_visualCueOutput;
    }
    [[nodiscard]] QString visualCueWindowId() const
    {
        return m_visualCueWindowId;
    }
    [[nodiscard]] QString visualCueAppId() const
    {
        return m_visualCueAppId;
    }
    [[nodiscard]] QString visualCueTitle() const
    {
        return m_visualCueTitle;
    }
    [[nodiscard]] QString visualCueStyle() const;
    [[nodiscard]] int visualCueDurationMs() const noexcept
    {
        return m_visualCueDurationMs;
    }
    [[nodiscard]] int bellCount() const noexcept
    {
        return m_bellCount;
    }

    void setEnabled(bool enabled);
    void setAudible(bool audible);
    void setVisual(bool visual);
    void setRespectDoNotDisturb(bool respect);
    void setSoundPath(const QString& path);
    void setMinIntervalMs(int intervalMs);
    void setDoNotDisturb(bool enabled);
    void setReducedMotion(bool reduced);
    void setVisualCueDurationMs(int durationMs);

    Q_INVOKABLE bool handleBellEvent(const QVariantMap& payload);
    Q_INVOKABLE void clearVisualCue();

    /// Resolve a custom sound path or discover a freedesktop bell sound in @p searchDirs.
    [[nodiscard]] static QString resolveSoundPath(const QString& configuredPath, const QStringList& searchDirs);
    /// Default freedesktop sound search directories derived from XDG data paths.
    [[nodiscard]] static QStringList defaultSoundSearchDirs();

Q_SIGNALS:
    void bellRung(const QString& windowId, const QString& appId, const QString& title, const QString& output,
                  qint64 timestampMs);
    void visualCueChanged();
    void bellCountChanged();
    void configChanged();
    void doNotDisturbChanged();
    void reducedMotionChanged();
    void visualCueStyleChanged();
    void visualCueDurationMsChanged();

private:
    void init();
    void readConfig();
    void applyConfig();
    [[nodiscard]] qint64 nowMonotonicMs() const;
    [[nodiscard]] bool playDefaultSound(const QString& soundFile);
    void cleanupActivePlayer();

    ConfigFile m_config;
    SoundPlayer m_soundPlayer;
    Clock m_clock;
    QStringList m_soundSearchDirs;
    QElapsedTimer m_elapsedTimer;
    QTimer m_visualCueTimer;
    QPointer<PhosphorLiveController> m_compositorLive;
    QMetaObject::Connection m_bellConnection;
    QPointer<QProcess> m_activePlayer;

    bool m_enabled = true;
    bool m_audible = true;
    bool m_visual = true;
    bool m_respectDoNotDisturb = true;
    QString m_soundPath;
    int m_minIntervalMs = DefaultMinIntervalMs;

    bool m_doNotDisturb = false;
    bool m_reducedMotion = false;
    bool m_visualCueActive = false;
    QString m_visualCueOutput;
    QString m_visualCueWindowId;
    QString m_visualCueAppId;
    QString m_visualCueTitle;
    int m_visualCueDurationMs = DefaultVisualCueDurationMs;
    int m_bellCount = 0;

    qint64 m_lastAcceptedBellMs = 0;
    bool m_hasLastAcceptedBell = false;
};

} // namespace PhosphorShellApp
