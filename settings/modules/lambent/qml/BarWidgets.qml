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
    // The row that had the focus is gone.
    function _focusRow(index: int): void {
        Qt.callLater(() => {
            const row = actions.itemAt(Math.min(index, actions.count - 1));
            if (row)
                row.focusRemove();
            else
                root._focusHeader();
        });
    }
    function _focusHeader(): void {
        (add.enabled ? add : partChoice).forceActiveFocus(Qt.OtherFocusReason);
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
                menu.shown = false;
                root.part = value;
            }
        }

        Style.Button {
            id: add

            objectName: "addWidget"
            anchors.verticalCenter: parent.verticalCenter
            enabled: root.unused.length > 0
            text: qsTr("Add widget")
            onClicked: menu.openAt(add, partChoice.width + Metrics.gap, 0, "", root.unused.map(widget => ({
                        "id": widget.id,
                        "label": widget.text,
                        "icon": widget.icon
                    })))
        }
    }

    Item {
        width: parent.width
        // The menu goes over the list, and this is as high as the higher one of the two.
        implicitHeight: Math.max(list.implicitHeight, empty.visible ? empty.implicitHeight : 0, menu.shown ? menu.anchorY + menu.items.length * (Metrics.controlHeight + Metrics.space6) + 2 * Metrics.space6 : 0)

        ReorderList {
            id: list

            objectName: "barWidgets"
            width: parent.width - buttons.width - Metrics.space8
            model: root.widgets[root.part]
            onMoved: (from, to) => {
                const id = model[to].id;
                // The move replaced the binding.
                model = Qt.binding(() => root.widgets[root.part]);
                root.page.controller.moveWidget(id, root.part, to);
            }
        }

        Column {
            id: buttons

            anchors.right: parent.right

            Repeater {
                id: actions

                model: root.widgets[root.part]

                Row {
                    id: action

                    required property var modelData
                    required property int index

                    function focusRemove(): void {
                        removeButton.forceActiveFocus(Qt.OtherFocusReason);
                    }

                    height: Metrics.listRowHeight

                    IconButton {
                        id: moveButton

                        objectName: "move-" + action.modelData.id
                        anchors.verticalCenter: parent.verticalCenter
                        iconName: "more"
                        text: qsTr("Move %1 to another part").arg(action.modelData.text)
                        onClicked: menu.openAt(moveButton, buttons.x, action.y + action.height, action.modelData.id, root.parts.filter(part => part.value !== root.part).map(part => ({
                                    "id": "to-" + part.value,
                                    "label": qsTr("Move to: %1").arg(part.text),
                                    "icon": "bar"
                                })))
                    }

                    IconButton {
                        id: removeButton

                        objectName: "remove-" + action.modelData.id
                        anchors.verticalCenter: parent.verticalCenter
                        iconName: "close"
                        text: qsTr("Remove %1 from the bar").arg(action.modelData.text)
                        onClicked: {
                            // This row is gone after the change.
                            root._focusRow(action.index);
                            root.page.controller.moveWidget(action.modelData.id, "", -1);
                        }
                    }
                }
            }
        }

        EmptyState {
            id: empty

            width: parent.width
            visible: root.widgets[root.part].length === 0
            iconName: "bar"
            text: qsTr("No widgets in this section")
        }

        ContextMenu {
            id: menu

            // The widget that the menu moves. Empty while the menu adds one.
            property string widget: ""
            // The button that opened the menu, while it is still there.
            property Item opener: null

            function openAt(source: Item, x: real, y: real, id: string, entries: var): void {
                opener = source;
                widget = id;
                open(x, y, entries);
                currentIndex = 0;
                forceActiveFocus();
            }

            objectName: "widgetMenu"
            anchors.fill: parent
            z: 1
            accessibleName: widget ? qsTr("Move %1 to another part").arg(root._widget(widget).text) : qsTr("Add widget")
            onTriggered: id => {
                if (id.startsWith("to-")) {
                    opener = null;
                    root.page.controller.moveWidget(widget, id.slice(3), -1);
                } else {
                    root.page.controller.moveWidget(id, root.part, -1);
                }
            }
            onActiveFocusChanged: if (!activeFocus)
                shown = false
            // The change of the row comes after this signal.
            onClosed: Qt.callLater(() => {
                if (opener && opener.enabled)
                    opener.forceActiveFocus(Qt.OtherFocusReason);
                else
                    root._focusHeader();
            })
        }
    }
}
