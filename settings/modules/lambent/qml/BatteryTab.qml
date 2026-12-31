// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Design

LambentExtension {
    id: root

    PageSection {
        page: root
        anchorIds: ["batteryPolicy"]
        text: qsTr("Battery")

        EmptyState {
            width: parent.width
            visible: !root.controller.hasBattery
            iconName: "battery"
            text: qsTr("This computer has no battery")
        }

        SettingGroup {
            width: parent.width
            visible: root.controller.hasBattery

            SliderRow {
                page: root
                anchor: "lowBatteryLevel"
                text: qsTr("Low battery level")
                from: 2
                to: 50
                suffix: "%"
            }

            SliderRow {
                page: root
                anchor: "criticalBatteryLevel"
                text: qsTr("Critical battery level")
                from: 1
                to: 49
                suffix: "%"
                limit: root.controller.values.lowBatteryLevel - 1
            }

            ChoiceRow {
                page: root
                anchor: "criticalAction"
                text: qsTr("Critical battery action")
                options: [
                    {
                        "value": "suspend",
                        "text": qsTr("Suspend")
                    },
                    {
                        "value": "hibernate",
                        "text": qsTr("Hibernate")
                    },
                    {
                        "value": "ignore",
                        "text": qsTr("Do nothing")
                    }
                ]
            }

            SliderRow {
                page: root
                anchor: "criticalDelay"
                text: qsTr("Action delay")
                from: 0
                to: 300
                stepSize: 5
                suffix: qsTr("s")
                offText: qsTr("Off")
            }

            SwitchRow {
                page: root
                anchor: "overrideSuspendInhibit"
                text: qsTr("Ignore suspend blocks at critical level")
            }
        }
    }
}
