// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

import QtQuick
import Phosphor.Design
import Phosphor.Settings
import Phosphor.Style as Style

LambentPage {
    id: root

    TabExtensionSlot {
        width: parent.width
        settingsApp: root.settingsApp
        pageId: "lambent:notifications"
        Accessible.name: qsTr("Notifications")
        builtInTabs: [
            {
                "id": "notifications",
                "title": qsTr("Notifications"),
                "component": notificationsTab,
                "order": 0
            },
            {
                "id": "bell",
                "title": qsTr("Bell"),
                "component": bellTab,
                "order": 1
            }
        ]
    }

    Component {
        id: notificationsTab

        Column {
            spacing: Metrics.gapSection

            PageSection {
                page: root
                anchorIds: ["notificationList"]
                text: qsTr("Notifications")

                SettingGroup {
                    width: parent.width

                    ChoiceRow {
                        page: root
                        anchor: "notificationGrouping"
                        text: qsTr("Sort by")
                        options: [
                            {
                                "value": "app",
                                "text": qsTr("App")
                            },
                            {
                                "value": "time",
                                "text": qsTr("Time")
                            }
                        ]
                    }

                    SwitchRow {
                        page: root
                        anchor: "notificationPreviews"
                        text: qsTr("Message previews")
                    }
                }
            }

            AppRules {
                page: root
            }
        }
    }

    Component {
        id: bellTab

        PageSection {
            page: root
            anchorIds: ["bell", "bellEnabled"]
            text: qsTr("Bell")
            active: root.controller.values.bellEnabled

            trailing: Style.Switch {
                objectName: "bellEnabled"
                checked: root.controller.values.bellEnabled
                Accessible.name: qsTr("Bell")
                onToggled: {
                    root.controller.values.bellEnabled = checked;
                    checked = Qt.binding(() => root.controller.values.bellEnabled);
                }
            }

            SettingGroup {
                width: parent.width

                SwitchRow {
                    page: root
                    anchor: "bellAudible"
                    text: qsTr("Sound")
                }

                SoundFileRow {
                    page: root
                    anchor: "bellSoundPath"
                    text: qsTr("Sound file")
                }

                SwitchRow {
                    page: root
                    anchor: "bellVisual"
                    text: qsTr("Flash")
                }

                SwitchRow {
                    page: root
                    anchor: "bellRespectDoNotDisturb"
                    text: qsTr("Silence in Do not disturb")
                }
            }
        }
    }
}
