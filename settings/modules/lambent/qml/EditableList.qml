// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

import QtQuick
import Phosphor.Design

// A list in an order that the user sets, with buttons at the end of each row. Its menu opens over the list, for a button
// of a row or of the header.
Item {
    id: root

    required property LambentPage page
    // Each { id, text, icon }.
    required property var rows
    required property string emptyIcon
    required property string emptyText
    // The names of the buttons of a row, each a function of the row. With no `moreText`, a row has one button.
    required property var removeText
    property var moreText: null
    // The control above the list that gets the focus when the row with the focus is gone.
    required property Item header
    // A menu with more entries scrolls. With 0 it shows all.
    property alias menuRows: menu.rows
    property alias listName: list.objectName
    property alias menuName: menu.objectName

    signal moved(id: string, to: int)
    signal removed(id: string)
    // `x` and `y` are the place for a menu of the button.
    signal moreClicked(button: Item, x: real, y: real, row: var)

    function openMenu(source: Item, x: real, y: real, name: string, entries: var, picked: var): void {
        menu.openFor(source, x, y, name, entries, picked);
    }
    function closeMenu(): void {
        menu.shown = false;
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
        if (header.enabled)
            header.forceActiveFocus(Qt.OtherFocusReason);
        else if (actions.count > 0)
            _focusRow(actions.count - 1);
    }

    // The menu goes over the list, and this is as high as the higher one of the two.
    implicitHeight: Math.max(list.implicitHeight, empty.visible ? empty.implicitHeight : 0, menu.menuBottom)

    ReorderList {
        id: list

        width: parent.width - buttons.width - Metrics.space8
        model: root.rows
        onMoved: (from, to) => {
            const id = model[to].id;
            // The move replaced the binding.
            model = Qt.binding(() => root.rows);
            root.moved(id, to);
        }
    }

    Column {
        id: buttons

        anchors.right: parent.right

        Repeater {
            id: actions

            model: root.rows

            Row {
                id: action

                required property var modelData
                required property int index

                function focusRemove(): void {
                    removeButton.forceActiveFocus(Qt.OtherFocusReason);
                }

                height: Metrics.listRowHeight

                IconButton {
                    id: moreButton

                    objectName: "move-" + action.modelData.id
                    anchors.verticalCenter: parent.verticalCenter
                    visible: root.moreText !== null
                    iconName: "more"
                    text: root.moreText?.(action.modelData) ?? ""
                    onClicked: root.moreClicked(moreButton, buttons.x, action.y + action.height, action.modelData)
                }

                IconButton {
                    id: removeButton

                    objectName: "remove-" + action.modelData.id
                    anchors.verticalCenter: parent.verticalCenter
                    iconName: "close"
                    text: root.removeText(action.modelData)
                    onClicked: {
                        // This row is gone after the change.
                        root._focusRow(action.index);
                        root.removed(action.modelData.id);
                    }
                }
            }
        }
    }

    EmptyState {
        id: empty

        width: parent.width
        visible: root.rows.length === 0
        iconName: root.emptyIcon
        text: root.emptyText
    }

    ListMenu {
        id: menu

        page: root.page
        lasting: root.header
        onFocusLost: root._focusHeader()
    }
}
