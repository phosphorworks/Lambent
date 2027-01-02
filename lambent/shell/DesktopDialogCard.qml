// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Desktop

// The dialog of DesktopDialogs that waits for the user, with the size of its card. Each number gets a new card, so
// nothing of the dialog before stays in it, and each answer has the number of its own card.
Item {
    id: root

    // The dialog that shows here. 0 is none.
    property real number: 0
    // The room on the monitor.
    property real maximumHeight: 0

    property Item card: null

    // The user gave an answer that can give another question.
    signal answered
    // The user wants to select the folder of a new link.
    signal folderRequested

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
        case "LinkToApp":
            return linkToApp;
        case "LinkToLocation":
            return linkToLocation;
        case "Properties":
            return properties;
        }
        return null;
    }

    function focusCard(): void {
        card?.forceActiveFocus();
    }

    width: card?.width ?? 0
    height: card?.height ?? 0

    Repeater {
        model: root.number !== 0 ? [root.number] : []

        Loader {
            required property real modelData

            onLoaded: {
                item.number = modelData;
                root.card = item;
            }
            // Not a binding: this card must not change for the next dialog.
            Component.onCompleted: sourceComponent = root._componentOf(DesktopDialogs.kind)
        }
    }

    Component {
        id: allowLaunch

        AllowLaunchDialog {
            property real number: 0

            objectName: "allowLaunch"
            info: DesktopDialogs.values.info ?? null
            storeUsable: DesktopDialogs.values.storeUsable ?? true
            homeFolder: DesktopApprovals.homeFolder
            maximumHeight: root.maximumHeight
            onAllowRequested: token => {
                root.answered();
                DesktopApprovals.allow(number, token);
            }
            onRejected: DesktopDialogs.close(number)
        }
    }

    Component {
        id: openWith

        OpenWithDialog {
            property real number: 0

            objectName: "openWith"
            apps: DesktopDialogs.values.apps ?? []
            label: DesktopDialogs.values.label ?? ""
            count: DesktopDialogs.values.count ?? 1
            mimeType: DesktopDialogs.values.mimeType ?? ""
            typeText: DesktopDialogs.values.typeText ?? ""
            onPicked: (appId, always) => {
                root.answered();
                DesktopAppChoice.pick(number, appId, always);
            }
            onRejected: DesktopDialogs.close(number)
        }
    }

    Component {
        id: noTrash

        NoTrashDialog {
            property real number: 0

            objectName: "noTrash"
            label: DesktopDialogs.values.label ?? ""
            isFolder: DesktopDialogs.values.isFolder ?? false
            count: DesktopDialogs.values.count ?? 1
            onAccepted: DesktopDialogs.close(number)
            onRejected: DesktopDialogs.close(number)
        }
    }

    Component {
        id: emptyTrash

        EmptyTrashDialog {
            property real number: 0

            objectName: "emptyTrash"
            list: DesktopDialogs.values.list ?? null
            onEmptyRequested: listId => {
                root.answered();
                DesktopTrash.empty(number, listId);
            }
            onRejected: DesktopDialogs.close(number)
        }
    }

    Connections {
        target: DesktopNewLinks

        function onRefused(number: real, problem: string): void {
            if (root.card !== null && root.card.number === number)
                root.card.showProblem(problem);
        }
    }

    Component {
        id: linkToApp

        LinkToAppDialog {
            property real number: 0

            objectName: "linkToApp"
            apps: DesktopDialogs.values.apps ?? []
            onPicked: appId => DesktopNewLinks.addApp(number, appId)
            onRejected: DesktopDialogs.close(number)
        }
    }

    Component {
        id: linkToLocation

        LinkToLocationDialog {
            property real number: 0

            objectName: "linkToLocation"
            // Not bindings: the user changes the texts. The first change writes both, so read both before it.
            Component.onCompleted: {
                const texts = DesktopDialogs.values;
                name = texts.name ?? "";
                address = texts.address ?? "";
            }
            onNameChanged: DesktopNewLinks.keepTexts(number, name, address)
            onAddressChanged: DesktopNewLinks.keepTexts(number, name, address)
            onAddRequested: (name, address) => DesktopNewLinks.addLocation(number, name, address)
            onFolderRequested: root.folderRequested()
            onRejected: DesktopDialogs.close(number)
        }
    }

    Component {
        id: properties

        PropertiesDialog {
            property real number: 0

            objectName: "properties"
            facts: DesktopDialogs.values.facts ?? null
            previewPath: DesktopDialogs.values.previewPath ?? ""
            maximumHeight: root.maximumHeight
            onLaunchingRequested: allow => {
                if (allow)
                    DesktopApprovals.ask(DesktopDialogs.values.fileName, "", DesktopDialogs.monitor);
                else
                    DesktopApprovals.disallow(DesktopDialogs.values.fileName);
            }
            onAccepted: DesktopDialogs.close(number)
            onRejected: DesktopDialogs.close(number)
        }
    }
}
