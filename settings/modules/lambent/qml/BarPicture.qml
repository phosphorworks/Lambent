// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

import QtQuick
import Phosphor.Design

// The bar with the icons of its widgets. The part that the list below shows has the accent color.
Rectangle {
    id: root

    // The widgets of each part, each { id, text, icon }.
    required property var widgets
    required property string part

    height: 72
    radius: Metrics.radiusCard
    color: Theme.desktop
    Accessible.role: Accessible.Graphic
    Accessible.name: qsTr("The bar")

    Rectangle {
        id: bar

        x: Metrics.space12
        y: Metrics.space12
        width: parent.width - 2 * Metrics.space12
        height: 32
        radius: height / 2
        color: Theme.shellSurface
        border.width: Metrics.lineWidth
        border.color: Theme.line

        Repeater {
            model: ["left", "center", "right"]

            Row {
                id: region

                required property string modelData
                required property int index

                x: index === 0 ? Metrics.space8 : index === 1 ? (bar.width - width) / 2 : bar.width - width - Metrics.space8
                anchors.verticalCenter: parent.verticalCenter
                spacing: Metrics.space4

                Repeater {
                    model: root.widgets[region.modelData]

                    Rectangle {
                        id: widget

                        required property var modelData

                        width: 26
                        height: 22
                        radius: height / 2
                        color: region.modelData === root.part ? Theme.selected : "transparent"

                        Icon {
                            anchors.centerIn: parent
                            name: widget.modelData.icon
                            size: Metrics.iconSmall
                            color: region.modelData === root.part ? Theme.accent : Theme.muted
                        }
                    }
                }
            }
        }
    }
}
