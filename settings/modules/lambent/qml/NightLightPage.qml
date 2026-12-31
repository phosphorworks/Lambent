// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Design
import Phosphor.Style as Style

LambentPage {
    id: root

    readonly property bool followsSun: controller.values.nightLightSchedule === "automatic"

    PageSection {
        page: root
        anchorIds: ["nightLight", "nightLightEnabled"]
        text: qsTr("Night light")
        active: root.controller.values.nightLightEnabled

        trailing: Style.Switch {
            objectName: "nightLightEnabled"
            checked: root.controller.values.nightLightEnabled
            Accessible.name: qsTr("Night light")
            onToggled: {
                root.controller.values.nightLightEnabled = checked;
                checked = Qt.binding(() => root.controller.values.nightLightEnabled);
            }
        }

        SettingGroup {
            width: parent.width

            SliderRow {
                page: root
                anchor: "nightLightTemperature"
                text: qsTr("Color temperature")
                from: 1000
                to: 6500
                stepSize: 100
                suffix: "K"
            }

            ChoiceRow {
                page: root
                anchor: "nightLightSchedule"
                text: qsTr("Schedule")
                options: [
                    {
                        "value": "automatic",
                        "text": qsTr("Sunset to sunrise")
                    },
                    {
                        "value": "custom",
                        "text": qsTr("Custom hours")
                    },
                    {
                        "value": "manual",
                        "text": qsTr("Always")
                    }
                ]
            }

            ExpandRow {
                id: hours

                // "Always" has no hours.
                visible: root.controller.values.nightLightSchedule === "custom"
                text: qsTr("Custom hours")
                expanded: true

                TimeRow {
                    page: root
                    anchor: "nightLightEvening"
                    group: hours.text
                    text: qsTr("Start")
                    unlike: root.controller.values.nightLightMorning
                    sameText: qsTr("Start and end must be different")
                }

                TimeRow {
                    page: root
                    anchor: "nightLightMorning"
                    group: hours.text
                    text: qsTr("End")
                    unlike: root.controller.values.nightLightEvening
                    sameText: qsTr("Start and end must be different")
                }
            }

            // The sunset needs a place, and no app finds the place by itself.
            LocationRow {
                visible: root.followsSun
                page: root
                latitudeAnchor: "nightLightLatitude"
                longitudeAnchor: "nightLightLongitude"
                text: qsTr("Location")
            }

            // A compositor can leave the colors of a screen alone. Its module has a switch for each screen.
            ExtensionRows {
                page: root
                pageId: "lambent:night-light"
                slot: "screens"
            }
        }
    }
}
