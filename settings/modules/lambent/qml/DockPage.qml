// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Design
import Phosphor.Style as Style

// The dock, and the apps in it. The bar can show the same apps with a widget, which has the settings of "Apps" too.
LambentPage {
    id: root

    PageSection {
        page: root
        anchorIds: ["dock", "dockEnabled"]
        text: qsTr("Dock")
        active: root.controller.values.dockEnabled

        trailing: Style.Switch {
            objectName: "dockEnabled"
            checked: root.controller.values.dockEnabled
            Accessible.name: qsTr("Dock")
            onToggled: {
                root.controller.values.dockEnabled = checked;
                checked = Qt.binding(() => root.controller.values.dockEnabled);
            }
        }

        SettingGroup {
            width: parent.width

            ChoiceRow {
                page: root
                anchor: "dockEdge"
                text: qsTr("Screen edge")
                options: [
                    {
                        "value": "bottom",
                        "text": qsTr("Bottom")
                    },
                    {
                        "value": "top",
                        "text": qsTr("Top")
                    },
                    {
                        "value": "left",
                        "text": qsTr("Left")
                    },
                    {
                        "value": "right",
                        "text": qsTr("Right")
                    }
                ]
            }

            SliderRow {
                page: root
                anchor: "dockIconSize"
                text: qsTr("Icon size")
                from: 32
                to: 64
                stepSize: 4
                suffix: "px"
            }

            SliderRow {
                page: root
                anchor: "dockMagnify"
                text: qsTr("Magnification")
                from: 100
                to: 200
                stepSize: 10
                suffix: "%"
                offValue: 100
                offText: qsTr("Off")
            }

            ChoiceRow {
                page: root
                anchor: "dockAutoHide"
                text: qsTr("Auto-hide")
                options: [
                    {
                        "value": "never",
                        "text": qsTr("Never")
                    },
                    {
                        "value": "dodge",
                        "text": qsTr("When a window overlaps")
                    },
                    {
                        "value": "always",
                        "text": qsTr("Always")
                    }
                ]
            }

            SwitchRow {
                page: root
                anchor: "dockDownloads"
                text: qsTr("Downloads")
            }

            SwitchRow {
                page: root
                anchor: "dockTrash"
                text: qsTr("Trash")
            }
        }
    }

    PageSection {
        page: root
        anchorIds: ["apps"]
        text: qsTr("Apps")

        SettingGroup {
            width: parent.width

            ChoiceRow {
                page: root
                anchor: "appsScope"
                text: qsTr("Show apps from")
                options: [
                    {
                        "value": "all",
                        "text": qsTr("All workspaces")
                    },
                    {
                        "value": "workspace",
                        "text": qsTr("This workspace")
                    }
                ]
            }

            ChoiceRow {
                page: root
                anchor: "appsGrouping"
                text: qsTr("App grouping")
                options: [
                    {
                        "value": "app",
                        "text": qsTr("One icon per app")
                    },
                    {
                        "value": "window",
                        "text": qsTr("One icon per window")
                    }
                ]
            }

            ExpandRow {
                id: marks

                text: qsTr("App indicators")
                expanded: true

                SwitchRow {
                    page: root
                    anchor: "appsNames"
                    group: marks.text
                    text: qsTr("Names")
                }

                SwitchRow {
                    page: root
                    anchor: "appsIndicators"
                    group: marks.text
                    text: qsTr("Running indicator")
                }

                SwitchRow {
                    page: root
                    anchor: "appsFocusPill"
                    group: marks.text
                    text: qsTr("Focused app frame")
                }

                SwitchRow {
                    page: root
                    anchor: "appsBadges"
                    group: marks.text
                    text: qsTr("Badges")
                }

                SwitchRow {
                    page: root
                    anchor: "appsCounts"
                    group: marks.text
                    text: qsTr("Badge count")
                }

                SwitchRow {
                    page: root
                    anchor: "appsLines"
                    group: marks.text
                    text: qsTr("Group separators")
                }

                SwitchRow {
                    page: root
                    anchor: "appsLively"
                    group: marks.text
                    text: qsTr("Icon animation")
                }
            }
        }
    }

    PinnedApps {
        page: root
    }
}
