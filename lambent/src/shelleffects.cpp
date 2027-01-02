// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ShellEffects.h"

#include <PhosphorWayland/BackgroundEffect.h>

#include <QLoggingCategory>
#include <QPainterPath>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegion>

namespace {
Q_LOGGING_CATEGORY(lcEffects, "phosphorshell.effects")
QRegion roundedRegion(const QRect& rect, qreal radius)
{
    if (rect.isEmpty())
        return {};
    QPainterPath path;
    path.addRoundedRect(rect, radius, radius);
    return QRegion(path.toFillPolygon().toPolygon());
}
}

namespace PhosphorShellApp {

ShellEffects::ShellEffects(QObject* parent)
    : QObject(parent)
{
}

bool ShellEffects::setBlurBehind(QQuickItem* item, const QRect& region, const QRect& secondary, qreal radius,
                                 qreal secondaryRadius)
{
    QQuickWindow* window = item ? item->window() : nullptr;
    if (!window) {
        return false;
    }
    const QRegion blurred =
        roundedRegion(region, radius).united(roundedRegion(secondary, secondaryRadius < 0 ? radius : secondaryRadius));
    PhosphorWayland::BackgroundEffect::instance()->setBlurRegion(window, blurred);
    qCDebug(lcEffects) << (blurred.isEmpty() ? "blur off for" : "blur behind") << window->title() << region
                       << secondary;
    return true;
}

} // namespace PhosphorShellApp
