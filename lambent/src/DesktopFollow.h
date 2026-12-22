// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QCoreApplication>
#include <QVariant>

namespace PhosphorShellApp {

/// The shell publishes the desktop appearance, so no Theme of its process
/// reads the appearance socket: not the shell scene, and not a preview
/// engine. Phosphor.Design reads this property of the application
/// (DesktopAppearance in phosphor-components). Call it before any QML loads.
inline void turnDesktopFollowOff(QCoreApplication& app)
{
    app.setProperty("phosphorFollowDesktop", false);
}

} // namespace PhosphorShellApp
