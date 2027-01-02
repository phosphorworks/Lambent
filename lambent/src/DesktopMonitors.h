// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorShellDesktop/DesktopMonitor.h>

#include <QList>
#include <QObject>
#include <QString>

#include <vector>

namespace PhosphorShellApp {

/// The grid of each monitor, as the layer with its icons tells it. A layer that goes away takes its grid with it. When
/// the scene loads again, the old and the new layer of a monitor are there for a moment, and the newer one counts.
class DesktopMonitors : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopMonitors)

public:
    explicit DesktopMonitors(QObject* parent = nullptr);

    [[nodiscard]] QList<PhosphorShellDesktop::DesktopMonitor> list() const;

    /// The grid of a layer. One with no cells is not in the list.
    Q_INVOKABLE void setGrid(QObject* layer, const QString& identity, const QString& name, int columns, int rows,
                             bool isPrimary);

Q_SIGNALS:
    void changed();

private:
    struct Grid
    {
        QObject* layer = nullptr;
        PhosphorShellDesktop::DesktopMonitor monitor;
    };

    void remove(QObject* layer);
    void update();

    std::vector<Grid> m_grids;
    QList<PhosphorShellDesktop::DesktopMonitor> m_list;
};

} // namespace PhosphorShellApp
