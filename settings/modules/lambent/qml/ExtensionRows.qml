// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Phosphor.Design
import Phosphor.Settings
import org.phosphor.control as PhosphorControl

// The rows that other modules add to a card of this page, at the extension point `slot`. ExtensionSlot is for sections
// between the cards, and names the module above each one. Here the rows look as the other rows of the card.
Item {
    id: root

    required property LambentPage page
    required property string pageId
    required property string slot
    readonly property PhosphorControl.ApplicationController _app: page.settingsApp as PhosphorControl.ApplicationController

    width: parent ? parent.width : 0
    implicitHeight: rows.height

    Column {
        id: rows

        width: parent.width

        Repeater {
            model: PhosphorControl.ExtensionSlotModel {
                settingsApp: root._app
                pageId: root.pageId
                slot: root.slot
            }

            delegate: ExtensionFrame {
                id: frame

                required property var model
                // The message in place of rows that cannot show. It is a card with an edge of its own.
                readonly property bool _message: frame.failed || frame.domain === null

                width: rows.width
                settingsApp: root._app
                modulePageAction: model.modulePageAction ?? ""
                showCaption: false

                // A row has no line of its own as the first item of its parent, and the first row of a section is one.
                Rectangle {
                    parent: lines
                    y: frame.y
                    width: parent.width
                    height: Metrics.lineWidth
                    color: Theme.line
                    visible: frame.visible && !frame._message
                }

                Item {
                    Layout.preferredHeight: Metrics.space8
                    visible: frame._message
                }
            }
        }
    }

    Item {
        id: lines

        width: parent.width
    }
}
