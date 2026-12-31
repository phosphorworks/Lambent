// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

import QtQuick
import Phosphor.Design

// The time before one stage: a line for the power supply and one for the battery. A computer with no battery has one
// time, so the name of the stage is on its line.
Item {
    id: root

    // A LambentPage or a LambentExtension
    required property Item page
    required property string text
    required property string pluggedInAnchor
    required property string onBatteryAnchor

    width: parent ? parent.width : 0
    implicitHeight: lines.height

    Loader {
        id: lines

        width: parent.width
        sourceComponent: root.page.controller.hasBattery ? both : one
    }

    // A row has no line of its own as the first item of its parent.
    Rectangle {
        width: parent.width
        height: Metrics.lineWidth
        color: Theme.line
        visible: root.parent !== null && root.parent.children[0] !== root
    }

    component Time: SliderRow {
        from: 0
        to: 240
        unitScale: 60
        suffix: qsTr("min")
        fileSuffix: qsTr("s")
        offText: qsTr("Never")
    }

    Component {
        id: one

        Time {
            id: time

            page: root.page
            anchor: root.pluggedInAnchor
            text: root.text
            // The search has both times, and it finds the one that there is.
            Component.onCompleted: page.registerSearchAnchor(root.onBatteryAnchor, time)
        }
    }

    Component {
        id: both

        ExpandRow {
            text: root.text
            expanded: true

            Time {
                page: root.page
                anchor: root.pluggedInAnchor
                group: root.text
                text: qsTr("Plugged in")
            }

            Time {
                page: root.page
                anchor: root.onBatteryAnchor
                group: root.text
                text: qsTr("On battery")
            }
        }
    }
}
