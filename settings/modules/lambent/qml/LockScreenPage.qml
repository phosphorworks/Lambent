// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Design

LambentPage {
    id: root

    PageSection {
        page: root
        anchorIds: ["lockScreen"]
        text: qsTr("Lock screen")

        SettingGroup {
            width: parent.width

            ChoiceRow {
                page: root
                anchor: "lockLayout"
                text: qsTr("Layout")
                options: [
                    {
                        "value": "centered",
                        "text": qsTr("Centered")
                    },
                    {
                        "value": "split",
                        "text": qsTr("Split")
                    }
                ]
            }

            SwitchRow {
                page: root
                anchor: "lockMedia"
                text: qsTr("Media controls")
            }

            SwitchRow {
                page: root
                anchor: "lockNotifications"
                text: qsTr("Notifications")
            }
        }
    }
}
