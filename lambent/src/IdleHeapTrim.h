// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QObject>
#include <QTimer>

#include <chrono>
#include <functional>

namespace PhosphorShellApp {

/// Gives freed heap pages back to the kernel when no popout surface is left.
///
/// A popout builds and frees a large item tree in several threads. glibc keeps
/// the freed pages in the arena of each thread, so the resident size of the
/// shell grows with each open although nothing leaks. One `malloc_trim(0)`
/// returns those pages.
///
/// The trim runs once, on the thread of this object, a fixed time after the
/// count of live popout surfaces goes to zero. A surface that opens in that
/// time cancels it, and the next change to zero starts the time again. A
/// surface is live from its open to the end of its close animation, so no
/// trim runs while a popout opens, shows or closes. A trim during an open
/// costs frames. It takes each arena lock and the threads fault the pages
/// in again.
///
/// The shell also builds UI that is no popout surface. postpone() is for
/// that UI: a call inside the delay starts the delay again, so the trim does
/// not land in its build. This class knows none of that UI. Its owner
/// connects each signal that it wants covered, and UI without a connection
/// can still build while a trim runs.
///
/// The default trim does nothing where the C library is not glibc.
class IdleHeapTrim : public QObject
{
    Q_OBJECT
public:
    using Trim = std::function<void()>;

    /// Trims with `malloc_trim(0)` one second after the last surface is gone.
    explicit IdleHeapTrim(QObject* parent = nullptr);
    /// For tests: @p trim runs in place of `malloc_trim(0)`, @p delay after
    /// the last surface is gone. An empty @p trim makes this object inert.
    IdleHeapTrim(std::chrono::milliseconds delay, Trim trim, QObject* parent = nullptr);

    /// The count of popout surfaces that are open or still closing. It is
    /// no slot, so that only the owner of the popout transport reports it and
    /// the shell QML cannot.
    void setLiveSurfaces(int count);
    /// The time until the pending trim, or a negative time when none is pending.
    [[nodiscard]] std::chrono::milliseconds timeToTrim() const;

public Q_SLOTS:
    /// Starts the delay again when a trim is pending, and does nothing when
    /// none is. Call it when UI that is no popout surface opens or closes.
    void postpone();

private:
    QTimer m_timer;
    Trim m_trim;
    int m_liveSurfaces = 0;
};

} // namespace PhosphorShellApp
