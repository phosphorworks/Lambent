// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDBusArgument>
#include <QMetaType>

namespace PhosphorShellApp {

/// RGB color tuple (`(ddd)`) of the desktop portals: the color that
/// `org.freedesktop.impl.portal.Screenshot.PickColor` returns, and the
/// `accent-color` of `org.freedesktop.impl.portal.Settings`. Each channel is
/// normalized to `[0.0, 1.0]`. An accent out of that range means "not set".
struct PortalColor
{
    double red = 0.0;
    double green = 0.0;
    double blue = 0.0;

    [[nodiscard]] bool operator==(const PortalColor&) const = default;
};

QDBusArgument& operator<<(QDBusArgument& argument, const PortalColor& color);
const QDBusArgument& operator>>(const QDBusArgument& argument, PortalColor& color);

} // namespace PhosphorShellApp

Q_DECLARE_METATYPE(PhosphorShellApp::PortalColor)
