// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import Phosphor.Bar
import Phosphor.Design as Design
import Phosphor.Theme

// The bar for the Bar page of Appearance: the same regions, with the same widgets, as BarHost shows
// on the screen. It opens no panel.
Item {
    id: root

    // The part that the page changes: "left", "center" or "right". It has the ground of a selection.
    property string part: ""
    property string screenName: ""
    // Text, so that only a change of the bar makes the widgets again.
    readonly property string layoutText: JSON.stringify(Appearance.settings.barLayout)
    readonly property var layout: JSON.parse(layoutText)
    readonly property bool narrow: width < 760

    // The widgets are only a picture: they are not the ones that a command presses.
    QtObject {
        id: widgets
        function createWidgetFor(id: string, parent: Item): Item {
            return BarRegistry.createPreviewWidget(id, parent);
        }
    }
    readonly property var leftGroups: groupsOf("left")
    readonly property var centerGroups: groupsOf("center")
    readonly property var rightGroups: groupsOf("right")

    function groupsOf(name: string): var {
        return (layout[name] || []).filter(group => group.length > 0);
    }
    Design.Surface {
        anchors.fill: parent
        radius: Math.min(Design.Metrics.corners, height / 2)
    }
    Rectangle {
        readonly property Item region: root.part === "left" ? left : root.part === "center" ? center : right
        visible: root.part !== ""
        x: region.x - Design.Metrics.space4
        width: region.width + 2 * Design.Metrics.space4
        height: parent.height - 2 * Design.Metrics.space4
        anchors.verticalCenter: parent.verticalCenter
        radius: height / 2
        color: Design.Theme.selected
    }
    BarRegion {
        id: left
        objectName: "previewLeft"
        anchors.left: parent.left
        anchors.leftMargin: Design.Metrics.space8
        anchors.verticalCenter: parent.verticalCenter
        maximumWidth: Math.max(0, (parent.width - center.width) / 2 - Design.Metrics.space16)
        groups: root.leftGroups
        registry: widgets
        screenWidth: root.width
        screenName: root.screenName
        narrow: root.narrow
    }
    BarRegion {
        id: center
        objectName: "previewCenter"
        anchors.centerIn: parent
        maximumWidth: Math.max(0, parent.width * 0.34)
        groups: root.centerGroups
        registry: widgets
        screenWidth: root.width
        screenName: root.screenName
        narrow: root.narrow
    }
    BarRegion {
        id: right
        objectName: "previewRight"
        anchors.right: parent.right
        anchors.rightMargin: Design.Metrics.space8
        anchors.verticalCenter: parent.verticalCenter
        maximumWidth: Math.max(0, (parent.width - center.width) / 2 - Design.Metrics.space16)
        groups: root.rightGroups
        registry: widgets
        screenWidth: root.width
        screenName: root.screenName
        narrow: root.narrow
        overflowChipEnabled: true
    }
}
