// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Design

// The latitude and the longitude of one place.
SettingRow {
    id: root

    required property LambentPage page
    required property string latitudeAnchor
    required property string longitudeAnchor
    readonly property list<string> anchorIds: [latitudeAnchor, longitudeAnchor]

    modified: anchorIds.some(anchorId => page.controller.customized.includes(anchorId))
    onReset: page.controller.resetAnchors(anchorIds)

    Component.onCompleted: anchorIds.forEach(anchorId => page.registerSearchAnchor(anchorId, root))

    Row {
        spacing: Metrics.space8

        DegreesBox {
            limit: 90
            degrees: root.page.controller.values[root.latitudeAnchor]
            Accessible.name: qsTr("%1, %2").arg(root.text).arg(qsTr("Latitude"))
            onPicked: degrees => root.page.controller.values[root.latitudeAnchor] = degrees
        }

        DegreesBox {
            limit: 180
            degrees: root.page.controller.values[root.longitudeAnchor]
            Accessible.name: qsTr("%1, %2").arg(root.text).arg(qsTr("Longitude"))
            onPicked: degrees => root.page.controller.values[root.longitudeAnchor] = degrees
        }
    }
}
