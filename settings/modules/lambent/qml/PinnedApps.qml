// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Style as Style

// The apps that the dock and the bar always show, in their order.
PageSection {
    id: root

    anchorIds: ["pinned", "pinnedApps"]
    text: qsTr("Pinned apps")
    Component.onCompleted: page.controller.loadApps()

    trailing: Style.Button {
        id: pin

        objectName: "pinApp"
        enabled: root.page.controller.otherApps.length > 0
        text: qsTr("Pin app")
        onClicked: list.openMenu(pin, list.width, 0, text, root.page.controller.otherApps.map(app => ({
                    "id": app.id,
                    "label": app.text,
                    "icon": app.icon
                })), id => root.page.controller.pinApp(id))
    }

    EditableList {
        id: list

        listName: "pinnedApps"
        menuName: "pinMenu"
        menuRows: 10
        page: root.page
        width: parent.width
        rows: root.page.controller.pinnedApps.map(app => ({
                    "id": app.id,
                    "text": app.installed ? app.text : qsTr("%1 (not installed)").arg(app.text),
                    "icon": app.icon
                }))
        emptyIcon: "pin"
        emptyText: qsTr("No pinned apps")
        removeText: app => qsTr("Remove %1 from the pinned apps").arg(app.text)
        header: pin
        onMoved: (id, to) => root.page.controller.movePinnedApp(id, to)
        onRemoved: id => root.page.controller.unpinApp(id)
    }
}
