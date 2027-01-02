// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Desktop

// The dialog of DesktopDialogs that waits for the user, with the size of its card. Each number gets a new card, so
// nothing of the dialog before stays in it.
Item {
    id: root

    // The monitor of this card has the dialog.
    property bool holds: false
    // The room on the monitor.
    property real maximumHeight: 0

    property Item card: null

    function _componentOf(kind: string): Component {
        switch (kind) {
        case "AllowLaunch":
            return allowLaunch;
        case "OpenWith":
            return openWith;
        case "NoTrash":
            return noTrash;
        case "EmptyTrash":
            return emptyTrash;
        }
        return null;
    }

    function focusCard(): void {
        card?.forceActiveFocus();
    }

    width: card?.width ?? 0
    height: card?.height ?? 0

    Repeater {
        id: cards

        model: root.holds && DesktopDialogs.number !== 0 ? [DesktopDialogs.number] : []

        Loader {
            required property real modelData

            onLoaded: root.card = item
            // Not a binding: this card must not change for the next dialog.
            Component.onCompleted: sourceComponent = root._componentOf(DesktopDialogs.kind)
        }
    }

    Component {
        id: allowLaunch

        AllowLaunchDialog {
            objectName: "allowLaunch"
            info: DesktopDialogs.values.info ?? null
            storeUsable: DesktopDialogs.values.storeUsable ?? true
            homeFolder: DesktopApprovals.homeFolder
            maximumHeight: root.maximumHeight
            onAllowRequested: token => DesktopApprovals.allow(DesktopDialogs.number, token)
            onRejected: DesktopDialogs.close(DesktopDialogs.number)
        }
    }

    Component {
        id: openWith

        OpenWithDialog {
            objectName: "openWith"
            apps: DesktopDialogs.values.apps ?? []
            label: DesktopDialogs.values.label ?? ""
            mimeType: DesktopDialogs.values.mimeType ?? ""
            typeText: DesktopDialogs.values.typeText ?? ""
            onPicked: (appId, always) => DesktopAppChoice.pick(DesktopDialogs.number, appId, always)
            onRejected: DesktopDialogs.close(DesktopDialogs.number)
        }
    }

    Component {
        id: noTrash

        NoTrashDialog {
            objectName: "noTrash"
            label: DesktopDialogs.values.label ?? ""
            isFolder: DesktopDialogs.values.isFolder ?? false
            count: DesktopDialogs.values.count ?? 1
            onAccepted: DesktopDialogs.close(DesktopDialogs.number)
            onRejected: DesktopDialogs.close(DesktopDialogs.number)
        }
    }

    Component {
        id: emptyTrash

        EmptyTrashDialog {
            objectName: "emptyTrash"
            list: DesktopDialogs.values.list ?? null
            onEmptyRequested: listId => DesktopTrash.empty(DesktopDialogs.number, listId)
            onRejected: DesktopDialogs.close(DesktopDialogs.number)
        }
    }
}
