// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Design

LambentExtension {
    id: root

    PageSection {
        page: root
        anchorIds: ["whenIdle"]
        text: qsTr("When idle")

        SettingGroup {
            width: parent.width

            IdleTimeRow {
                page: root
                text: qsTr("Dim screens")
                pluggedInAnchor: "pluggedInDim"
                onBatteryAnchor: "onBatteryDim"
            }

            IdleTimeRow {
                page: root
                text: qsTr("Lock screen")
                pluggedInAnchor: "pluggedInLock"
                onBatteryAnchor: "onBatteryLock"
            }

            IdleTimeRow {
                page: root
                text: qsTr("Turn off screens")
                pluggedInAnchor: "pluggedInScreensOff"
                onBatteryAnchor: "onBatteryScreensOff"
            }

            IdleTimeRow {
                page: root
                text: qsTr("Suspend")
                pluggedInAnchor: "pluggedInSuspend"
                onBatteryAnchor: "onBatterySuspend"
            }
        }
    }
}
