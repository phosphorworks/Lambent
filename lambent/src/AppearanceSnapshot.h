// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QColor>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QVariantMap>

#include <optional>

namespace PhosphorShellApp {

/// The look that the shell gives to other programs, as plain data.
///
/// The IPC target `appearance` sends it to the apps of the suite, and the
/// settings portal makes `color-scheme`, `accent-color`, `contrast`, and
/// `reduced-motion` from it. Both read one snapshot, so no reader sees the
/// roles of one mode with the other mode.
struct AppearanceSnapshot
{
    /// The mode of the roles.
    bool dark = true;
    /// Role name to color: the role map of the appearance store, the input
    /// of Phosphor.Design's `Theme.palette`. Sorted, so that its JSON is
    /// the same for the same roles.
    QMap<QString, QColor> roles;
    /// The focus choice: 0 to 3 is a spectrum stop, -1 follows the theme.
    int focusStop = -1;
    /// The family of the interface font that the shell shows, also when the
    /// user selected none or one that is not installed.
    QString uiFont;
    /// The size of text in percent.
    int textScale = 100;
    /// The radius of the bar in logical pixels.
    int cornerRadius = 18;
    /// "comfortable" or "compact".
    QString density = QStringLiteral("comfortable");
    /// The shell follows the color scheme of the system. It is not on the
    /// wire. The settings portal then serves no `color-scheme`, so that the
    /// shell never follows its own value.
    bool followsSystem = false;
    /// `followsSystem` is a step of a preview that is not saved. It is not
    /// on the wire. The settings portal then serves no `color-scheme` and
    /// announces nothing for it until Apply.
    bool followIsDraft = false;
    /// Higher contrast preference for `org.freedesktop.appearance` `contrast`
    /// (`0` = no preference, `1` = higher contrast). Not on the IPC wire.
    bool highContrast = false;
    /// The user turned the animations of the shell off. For
    /// `org.freedesktop.appearance` `reduced-motion` (`0` = no preference,
    /// `1` = reduced motion), and `animations` on the IPC wire.
    bool reducedMotion = false;

    bool operator==(const AppearanceSnapshot&) const = default;
};

/// What the appearance store holds at one moment, as plain data.
struct AppearanceSource
{
    /// An appearance transaction is open (the picker).
    bool editing = false;
    /// The transaction holds a value that is not saved, a value that the
    /// app derives in the background included.
    bool dirty = false;
    bool dark = true;
    bool followsSystem = false;
    bool highContrast = false;
    bool reducedMotion = false;
    int focusStop = -1;
    /// The family in use, not the choice of the user.
    QString uiFont;
    int textScale = 100;
    int cornerRadius = 18;
    QString density = QStringLiteral("comfortable");
    /// The color roles of the store (Appearance::colorRoles).
    QMap<QString, QColor> roles;
};

namespace Appearance {

/// The version of the wire format. A change that adds a field or a role
/// keeps it. A change of what a field means raises it.
inline constexpr int WireVersion = 1;

/// A color on the wire: `#aarrggbb`, 9 characters, lower case, sRGB, 8 bits
/// for each channel, alpha first and not premultiplied (QColor::HexArgb).
[[nodiscard]] QString encodeColor(const QColor& color);

/// The colors as JSON: `{"version":1,"mode":"dark"|"light","roles":{..},"focusStop":n}`.
/// The D-Bus service gives this object.
[[nodiscard]] QJsonObject colorsToJson(const AppearanceSnapshot& snapshot);

/// The wire form of the IPC target: colorsToJson(), with
/// `"uiFont":family,"textScale":percent,"cornerRadius":pixels,"density":name,"animations":bool`.
[[nodiscard]] QJsonObject toJson(const AppearanceSnapshot& snapshot);

/// The colors of a role map of the appearance store
/// (`AppearanceStore::roles()`). An entry that is no color is left out: the
/// `dark` key of the map, which the snapshot carries as its mode.
[[nodiscard]] QMap<QString, QColor> colorRoles(const QVariantMap& roles);

/// The snapshot of `source`.
[[nodiscard]] AppearanceSnapshot snapshotOf(const AppearanceSource& source);

/// The snapshot to publish after the store changed.
///
/// Other programs see what is saved: a step of a preview is not published.
/// While a transaction holds an unsaved change, the published colors stay.
/// Apply and Revert end that state, and a change outside a transaction (a
/// result of PaletteGenerator, a wallpaper that a command sets) is published at
/// once.
/// `followsSystem` is always the live value: the settings portal must stop
/// serving `color-scheme` the moment the shell starts to read it. While that
/// value is a step of the preview, `followIsDraft` says so.
[[nodiscard]] std::optional<AppearanceSnapshot> nextSnapshot(const std::optional<AppearanceSnapshot>& published,
                                                             const AppearanceSource& source);

} // namespace Appearance
} // namespace PhosphorShellApp
