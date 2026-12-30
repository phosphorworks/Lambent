// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

import QtQuick
import Phosphor.Design
import Phosphor.Style as Style

// The widgets of the bar. The user selects a part, and the list has the widgets of that part in their order.
Column {
    id: root

    required property LambentPage page
    property string part: "left"
    readonly property var parts: [
        {
            "value": "left",
            "text": qsTr("Left")
        },
        {
            "value": "center",
            "text": qsTr("Center")
        },
        {
            "value": "right",
            "text": qsTr("Right")
        }
    ]
    // The widgets of the shell.
    readonly property var known: [
        {
            "id": "launcher",
            "text": qsTr("Launcher"),
            "icon": "phosphor"
        },
        {
            "id": "appstrip",
            "text": qsTr("Apps"),
            "icon": "more"
        },
        {
            "id": "workspaces",
            "text": qsTr("Workspaces"),
            "icon": "tray"
        },
        {
            "id": "placementmap",
            "text": qsTr("Window map"),
            "icon": "tiling"
        },
        {
            "id": "compositor",
            "text": qsTr("Window layout"),
            "icon": "tiling"
        },
        {
            "id": "focusedapp",
            "text": qsTr("Focused app"),
            "icon": "window"
        },
        {
            "id": "clock",
            "text": qsTr("Clock"),
            "icon": "clock"
        },
        {
            "id": "media",
            "text": qsTr("Media"),
            "icon": "music"
        },
        {
            "id": "tray",
            "text": qsTr("Tray"),
            "icon": "tray"
        },
        {
            "id": "systemmetrics",
            "text": qsTr("System usage"),
            "icon": "chip"
        },
        {
            "id": "controlcenter",
            "text": qsTr("Quick settings"),
            "icon": "wifi"
        },
        {
            "id": "notification",
            "text": qsTr("Notifications"),
            "icon": "bell"
        },
        {
            "id": "appearance",
            "text": qsTr("Appearance"),
            "icon": "palette"
        },
        {
            "id": "power",
            "text": qsTr("Power"),
            "icon": "power"
        },
        {
            "id": "spacer",
            "text": qsTr("Space"),
            "icon": "minus"
        }
    ]
    readonly property var widgets: {
        const layout = page.controller.values.barLayout;
        const result = {};
        for (const region of ["left", "center", "right"])
            result[region] = Array.from(layout[region]).reduce((ids, group) => ids.concat(Array.from(group)), []).map(id => root._widget(id));
        return result;
    }
    readonly property var unused: {
        const used = widgets.left.concat(widgets.center, widgets.right).map(widget => widget.id);
        return known.filter(widget => !used.includes(widget.id));
    }

    // A widget that the page does not know shows with its ID.
    function _widget(id: string): var {
        return known.find(widget => widget.id === id) ?? {
            "id": id,
            "text": id,
            "icon": "box"
        };
    }

    spacing: Metrics.gapSection
    Component.onCompleted: ["barWidgets", "barLayout"].forEach(name => page.registerSearchAnchor(name, root))

    BarPicture {
        width: parent.width
        widgets: root.widgets
        part: root.part
    }

    Row {
        spacing: Metrics.gap

        Segmented {
            id: partChoice

            objectName: "barPart"
            anchors.verticalCenter: parent.verticalCenter
            label: qsTr("Bar section")
            options: root.parts
            value: root.part
            onPicked: value => {
                list.closeMenu();
                root.part = value;
            }
        }

        Style.Button {
            id: add

            objectName: "addWidget"
            anchors.verticalCenter: parent.verticalCenter
            enabled: root.unused.length > 0
            text: qsTr("Add widget")
            onClicked: list.openMenu(add, partChoice.width + Metrics.gap, 0, text, root.unused.map(widget => ({
                        "id": widget.id,
                        "label": widget.text,
                        "icon": widget.icon
                    })), id => root.page.controller.moveWidget(id, root.part, -1))
        }
    }

    EditableList {
        id: list

        listName: "barWidgets"
        menuName: "widgetMenu"
        page: root.page
        width: parent.width
        rows: root.widgets[root.part]
        emptyIcon: "bar"
        emptyText: qsTr("No widgets in this section")
        moreText: widget => qsTr("Move %1 to another part").arg(widget.text)
        removeText: widget => qsTr("Remove %1 from the bar").arg(widget.text)
        header: add.enabled ? add : partChoice
        onMoved: (id, to) => root.page.controller.moveWidget(id, root.part, to)
        onRemoved: id => root.page.controller.moveWidget(id, "", -1)
        onMoreClicked: (button, x, y, widget) => openMenu(button, x, y, moreText(widget), root.parts.filter(part => part.value !== root.part).map(part => ({
                        "id": part.value,
                        "label": qsTr("Move to: %1").arg(part.text),
                        "icon": "bar"
                    })), part => root.page.controller.moveWidget(widget.id, part, -1))
    }
}
