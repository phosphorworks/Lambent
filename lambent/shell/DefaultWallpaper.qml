// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import Phosphor.Theme

// The wallpaper of a desktop for which the user chose none. It goes with the palette, and a palette
// without a picture of its own has the picture of the brand.
Image {
    readonly property string picture: ["wallpaper", "ember"].includes(Appearance.settings.palette) ? Appearance.settings.palette : "spectrum"

    source: "wallpapers/" + picture + ".png"
    fillMode: Image.PreserveAspectCrop
    asynchronous: true
    smooth: true
}
