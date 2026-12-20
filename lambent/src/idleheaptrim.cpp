// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "IdleHeapTrim.h"

#include <QElapsedTimer>
#include <QLoggingCategory>

#include <utility>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

namespace PhosphorShellApp {

namespace {

Q_LOGGING_CATEGORY(lcIdleHeapTrim, "phosphorshell.idleheaptrim")

constexpr std::chrono::milliseconds kIdleDelay{1000};
// A trim that takes longer than this gets a warning. Measured in a nested
// 3840x2160 session with 20 windows, 146 trims took 0.3 ms to 1.9 ms, so
// the usual trim logs nothing at the default level. Half a frame at 60 Hz
// on the thread that drives the scene is worth a line.
constexpr qint64 kSlowTrimUs = 8000;

IdleHeapTrim::Trim defaultTrim()
{
#if defined(__GLIBC__)
    return [] {
        QElapsedTimer elapsed;
        elapsed.start();
        malloc_trim(0);
        const qint64 us = elapsed.nsecsElapsed() / 1000;
        if (us > kSlowTrimUs) {
            qCWarning(lcIdleHeapTrim) << "malloc_trim took" << us << "us";
        } else {
            qCDebug(lcIdleHeapTrim) << "malloc_trim took" << us << "us";
        }
    };
#else
    return {};
#endif
}

} // namespace

IdleHeapTrim::IdleHeapTrim(QObject* parent)
    : IdleHeapTrim(kIdleDelay, defaultTrim(), parent)
{
}

IdleHeapTrim::IdleHeapTrim(std::chrono::milliseconds delay, Trim trim, QObject* parent)
    : QObject(parent)
    , m_trim(std::move(trim))
{
    m_timer.setSingleShot(true);
    // Precise, because a coarse timer moves its end to fit other timers, and
    // timeToTrim() would then not report the delay. The tests read it. One
    // single shot costs nothing.
    m_timer.setTimerType(Qt::PreciseTimer);
    m_timer.setInterval(delay);
    connect(&m_timer, &QTimer::timeout, this, [this] {
        m_trim();
    });
}

void IdleHeapTrim::setLiveSurfaces(int count)
{
    const bool wasLive = m_liveSurfaces > 0;
    m_liveSurfaces = count;
    if (count > 0) {
        m_timer.stop();
    } else if (wasLive && m_trim) {
        m_timer.start();
    }
}

std::chrono::milliseconds IdleHeapTrim::timeToTrim() const
{
    return m_timer.isActive() ? m_timer.remainingTimeAsDuration() : std::chrono::milliseconds(-1);
}

void IdleHeapTrim::postpone()
{
    if (m_timer.isActive()) {
        m_timer.start();
    }
}

} // namespace PhosphorShellApp
