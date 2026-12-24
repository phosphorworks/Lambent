// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "AppearanceSnapshot.h"

#include <algorithm>

namespace PhosphorShellApp::Appearance {

QString encodeColor(const QColor& color)
{
    return color.toRgb().name(QColor::HexArgb);
}

QJsonObject colorsToJson(const AppearanceSnapshot& snapshot)
{
    QJsonObject roles;
    for (auto it = snapshot.roles.cbegin(); it != snapshot.roles.cend(); ++it) {
        roles.insert(it.key(), encodeColor(it.value()));
    }
    return QJsonObject{
        {QStringLiteral("version"), WireVersion},
        {QStringLiteral("mode"), snapshot.dark ? QStringLiteral("dark") : QStringLiteral("light")},
        {QStringLiteral("roles"), roles},
        {QStringLiteral("focusStop"), snapshot.focusStop},
    };
}

QJsonObject toJson(const AppearanceSnapshot& snapshot)
{
    QJsonObject json = colorsToJson(snapshot);
    json.insert(QStringLiteral("uiFont"), snapshot.uiFont);
    json.insert(QStringLiteral("textScale"), snapshot.textScale);
    json.insert(QStringLiteral("cornerRadius"), snapshot.cornerRadius);
    json.insert(QStringLiteral("density"), snapshot.density);
    json.insert(QStringLiteral("animations"), !snapshot.reducedMotion);
    return json;
}

QMap<QString, QColor> colorRoles(const QVariantMap& roles)
{
    QMap<QString, QColor> colors;
    for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
        // A color, or the text of one. Another type (the bool `dark`) would
        // convert to a color by accident.
        const int type = it.value().metaType().id();
        if (it.key().isEmpty() || (type != QMetaType::QColor && type != QMetaType::QString)) {
            continue;
        }
        const QColor color = it.value().value<QColor>();
        if (color.isValid()) {
            colors.insert(it.key(), color.toRgb());
        }
    }
    return colors;
}

AppearanceSnapshot snapshotOf(const AppearanceSource& source)
{
    AppearanceSnapshot snapshot;
    snapshot.dark = source.dark;
    snapshot.focusStop = std::clamp(source.focusStop, -1, 3);
    snapshot.uiFont = source.uiFont;
    snapshot.textScale = source.textScale;
    snapshot.cornerRadius = source.cornerRadius;
    snapshot.density = source.density;
    snapshot.followsSystem = source.followsSystem;
    snapshot.highContrast = source.highContrast;
    snapshot.reducedMotion = source.reducedMotion;
    snapshot.roles = source.roles;
    return snapshot;
}

std::optional<AppearanceSnapshot> nextSnapshot(const std::optional<AppearanceSnapshot>& published,
                                               const AppearanceSource& source)
{
    if (!source.editing || !source.dirty) {
        return snapshotOf(source);
    }
    if (!published) {
        return std::nullopt;
    }
    AppearanceSnapshot kept = *published;
    // What the kept snapshot said when it was saved: a draft keeps it.
    const bool saved = kept.followIsDraft ? !kept.followsSystem : kept.followsSystem;
    kept.followsSystem = source.followsSystem;
    kept.followIsDraft = source.followsSystem != saved;
    return kept;
}

} // namespace PhosphorShellApp::Appearance
