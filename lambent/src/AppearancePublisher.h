// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "AppearanceSnapshot.h"

#include <QObject>

#include <optional>

namespace PhosphorShellApp {

/// The owner of the appearance that the shell publishes.
///
/// One snapshot, or none (before the first one, and after withdraw()). The
/// IPC target and the settings portal read it and follow changed().
class AppearancePublisher : public QObject
{
    Q_OBJECT
public:
    explicit AppearancePublisher(QObject* parent = nullptr);

    [[nodiscard]] const std::optional<AppearanceSnapshot>& snapshot() const
    {
        return m_snapshot;
    }

    /// Replaces the snapshot. Nothing happens for an equal one.
    void publish(const std::optional<AppearanceSnapshot>& snapshot);
    /// Takes the snapshot away, for a clean shutdown: readers go back to
    /// their own colors.
    void withdraw();

Q_SIGNALS:
    void changed();

private:
    std::optional<AppearanceSnapshot> m_snapshot;
};

} // namespace PhosphorShellApp
