// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Design
import Phosphor.Settings

// A page of Lambent: its sections in one column, as wide as a page of the settings app. The host gives `controller`,
// which has the values, and `settingsApp`. Each row and section registers its anchors here for the search.
SettingsFlickable {
    id: root

    required property QtObject controller
    required property QtObject settingsApp
    default property alias sections: column.data

    // The host has a margin around the page already.
    pageMargin: 0
    naturalContentHeight: column.height

    Column {
        id: column

        x: root.centeredContentX
        width: root.centeredContentWidth
        spacing: Metrics.gapSection
    }
}
