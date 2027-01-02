// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopMonitors.h"

#include <algorithm>
#include <utility>

namespace PhosphorShellApp {

using PhosphorShellDesktop::DesktopMonitor;

DesktopMonitors::DesktopMonitors(QObject* parent)
    : QObject(parent)
{
}

QList<DesktopMonitor> DesktopMonitors::list() const
{
    return m_list;
}

void DesktopMonitors::setGrid(QObject* layer, const QString& identity, const QString& name, int columns, int rows,
                              bool isPrimary)
{
    if (!layer) {
        return;
    }
    auto grid = std::ranges::find(m_grids, layer, &Grid::layer);
    if (grid == m_grids.end()) {
        connect(layer, &QObject::destroyed, this, &DesktopMonitors::remove);
        grid = m_grids.insert(m_grids.end(), Grid{.layer = layer, .monitor = {}});
    }
    grid->monitor = DesktopMonitor{identity, name, columns, rows, isPrimary};
    update();
}

void DesktopMonitors::remove(QObject* layer)
{
    std::erase_if(m_grids, [layer](const Grid& grid) {
        return grid.layer == layer;
    });
    update();
}

void DesktopMonitors::update()
{
    QList<DesktopMonitor> list;
    for (const Grid& grid : m_grids) {
        const DesktopMonitor& monitor = grid.monitor;
        if (monitor.name.isEmpty() || monitor.columns <= 0 || monitor.rows <= 0) {
            continue;
        }
        const auto older = std::ranges::find(list, monitor.name, &DesktopMonitor::name);
        if (older != list.end()) {
            *older = monitor;
        } else {
            list.append(monitor);
        }
    }
    if (m_list != list) {
        m_list = std::move(list);
        Q_EMIT changed();
    }
}

} // namespace PhosphorShellApp
