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
    property int menuRows: 0
    property alias listName: list.objectName
    property alias menuName: menu.objectName
    readonly property int _menuRowHeight: Metrics.controlHeight + Metrics.space6
    readonly property real _menuBottom: menu.anchorY + _menuHeight(Math.min(menu.items.length, menuRows || menu.items.length))

    signal moved(id: string, to: int)
    signal removed(id: string)
    // `x` and `y` are the place for a menu of the button.
    signal moreClicked(button: Item, x: real, y: real, row: var)

    // Opens the menu for `source`. `picked` is a function of the ID of an entry.
    function openMenu(source: Item, x: real, y: real, name: string, entries: var, picked: var): void {
        menu.opener = source;
        menu.accessibleName = name;
        menu.picked = picked;
        menu.open(x, y, entries);
        menu.currentIndex = 0;
        menu.forceActiveFocus();
        _showMenu();
    }
    function _menuHeight(rows: int): real {
        return rows * _menuRowHeight + 2 * Metrics.space6;
    }
    function closeMenu(): void {
        menu.shown = false;
    }
    // The list gets higher for the menu, and that can be below the edge of the window.
    function _showMenu(): void {
        if (menu.shown)
            page.showItem(root, menu.anchorY - Metrics.listRowHeight, _menuBottom);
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
    implicitHeight: Math.max(list.implicitHeight, empty.visible ? empty.implicitHeight : 0, menu.shown ? _menuBottom : 0)

    Connections {
        target: root.page

        function onContentHeightChanged(): void {
            root._showMenu();
        }
    }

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

    ContextMenu {
        id: menu

        // The button that opened the menu, while it is still there.
        property Item opener: null
        property var picked: null

        anchors.fill: parent
        z: 1
        maxHeight: root.menuRows > 0 ? root._menuHeight(root.menuRows) : 0
        onTriggered: id => {
            // The change can take the row of the button away.
            if (opener !== root.header)
                opener = null;
            picked(id);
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
