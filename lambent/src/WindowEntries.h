// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorWayland/ForeignToplevel.h>

#include <QScreen>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

/// Reads the lists of windows that the shell gets: the maps of
/// PhosphorLiveController::windows(), and the ForeignToplevel objects of
/// PhosphorShell::Toplevels.
namespace PhosphorShellApp::WindowEntries {

/// The first output of a window, or an empty text.
[[nodiscard]] inline QString outputName(const QVariantMap& entry)
{
    const QString single = entry.value(QLatin1String("output")).toString().trimmed();
    if (!single.isEmpty()) {
        return single;
    }
    const QVariantList outputs = entry.value(QLatin1String("outputs")).toList();
    for (const QVariant& item : outputs) {
        const QString name = item.toString().trimmed();
        if (!name.isEmpty()) {
            return name;
        }
    }
    return {};
}

[[nodiscard]] inline bool isFocused(const QVariantMap& entry)
{
    return entry.value(QLatin1String("focused")).toBool() || entry.value(QLatin1String("activated")).toBool();
}

/// The entries as maps, without the windows that are closed.
[[nodiscard]] inline QVariantList normalized(const QVariantList& raw)
{
    QVariantList out;
    out.reserve(raw.size());
    for (const QVariant& item : raw) {
        if (const auto* toplevel = qobject_cast<PhosphorWayland::ForeignToplevel*>(item.value<QObject*>())) {
            if (toplevel->isClosed()) {
                continue;
            }
            QStringList outputs;
            const QList<QScreen*> screens = toplevel->outputs();
            outputs.reserve(screens.size());
            for (const QScreen* screen : screens) {
                if (screen && !screen->name().isEmpty()) {
                    outputs.append(screen->name());
                }
            }
            out.append(QVariantMap{
                {QStringLiteral("appId"), toplevel->appId()},
                {QStringLiteral("outputs"), outputs},
                {QStringLiteral("activated"), toplevel->isActivated()},
            });
            continue;
        }
        const QVariantMap entry = item.toMap();
        if (!entry.isEmpty() && !entry.value(QLatin1String("closed")).toBool()) {
            out.append(entry);
        }
    }
    return out;
}

/// The output of the focused window, or an empty text.
[[nodiscard]] inline QString focusedOutput(const QVariantList& entries)
{
    for (const QVariant& item : entries) {
        const QVariantMap entry = item.toMap();
        if (entry.value(QLatin1String("closed")).toBool() || !isFocused(entry)) {
            continue;
        }
        const QString name = outputName(entry);
        if (!name.isEmpty()) {
            return name;
        }
    }
    return {};
}

} // namespace PhosphorShellApp::WindowEntries
