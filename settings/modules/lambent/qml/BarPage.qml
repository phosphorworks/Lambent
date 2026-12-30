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
        pageId: "lambent:bar"
        Accessible.name: qsTr("Bar")
        builtInTabs: [
            {
                "id": "bar",
                "title": qsTr("Bar"),
                "component": barTab,
                "order": 0
            },
            {
                "id": "tray",
                "title": qsTr("Tray and status"),
                "component": trayTab,
                "order": 1
            },
            {
                "id": "usage",
                "title": qsTr("System usage"),
                "component": usageTab,
                "order": 2
            },
            {
                "id": "media",
                "title": qsTr("Media"),
                "component": mediaTab,
                "order": 3
            }
        ]
    }

    Component {
        id: barTab

        Column {
            spacing: Metrics.gapSection

            BarWidgets {
                width: parent.width
                page: root
            }

            PageSection {
                page: root
                anchorIds: ["barPlace"]
                text: qsTr("Position")

                SettingGroup {
                    width: parent.width

                    ChoiceRow {
                        page: root
                        anchor: "edge"
                        text: qsTr("Screen edge")
                        options: [
                            {
                                "value": "top",
                                "text": qsTr("Top")
                            },
                            {
                                "value": "bottom",
                                "text": qsTr("Bottom")
                            }
                        ]
                    }

                    SliderRow {
                        page: root
                        anchor: "barInset"
                        text: qsTr("Distance from edge")
                        from: 6
                        to: 30
                        suffix: "px"
                    }

                    SwitchRow {
                        page: root
                        anchor: "drawerFused"
                        text: qsTr("Attach popups to bar")
                    }
                }
            }
        }
    }

    Component {
        id: trayTab

        Column {
            spacing: Metrics.gapSection

            PageSection {
                page: root
                anchorIds: ["appIcons"]
                text: qsTr("Tray")

                SettingGroup {
                    width: parent.width

                    ChoiceRow {
                        page: root
                        anchor: "trayIcons"
                        text: qsTr("Icon colors")
                        options: [
                            {
                                "value": "symbolic",
                                "text": qsTr("Monochrome")
                            },
                            {
                                "value": "color",
                                "text": qsTr("Original")
                            }
                        ]
                    }

                    CountRow {
                        page: root
                        anchor: "trayLimit"
                        text: qsTr("Maximum visible icons")
                        from: 0
                        to: 4
                    }

                    SwitchRow {
                        page: root
                        anchor: "trayAttention"
                        text: qsTr("Bring up icons that need attention")
                    }

                    PolicyRows {
                        // With no app in the tray there is nothing to choose.
                        visible: entries.length > 0
                        page: root
                        anchor: "trayVisibility"
                        orderAnchor: "trayOrder"
                        text: qsTr("App icons")
                        entries: root.controller.trayApps
                        usesList: true
                        options: [
                            {
                                "value": "auto",
                                "text": qsTr("Automatic")
                            },
                            {
                                "value": "pinned",
                                "text": qsTr("Pinned")
                            },
                            {
                                "value": "overflow",
                                "text": qsTr("Drawer")
                            },
                            {
                                "value": "hidden",
                                "text": qsTr("Hidden")
                            }
                        ]
                    }
                }
            }

            PageSection {
                page: root
                anchorIds: ["statusIcons"]
                text: qsTr("Status")

                SettingGroup {
                    width: parent.width

                    CountRow {
                        page: root
                        anchor: "statusLimit"
                        text: qsTr("Maximum visible icons")
                        from: 2
                        to: 6
                    }

                    SwitchRow {
                        page: root
                        anchor: "statusBatteryPercent"
                        text: qsTr("Battery percentage")
                    }

                    PolicyRows {
                        readonly property var names: ({
                                "focus": qsTr("Do not disturb"),
                                "awake": qsTr("Keep awake"),
                                "wifi": qsTr("Wi-Fi"),
                                "audio": qsTr("Sound"),
                                "battery": qsTr("Battery"),
                                "bluetooth": qsTr("Bluetooth"),
                                "microphone": qsTr("Microphone"),
                                "power": qsTr("Power profile"),
                                "nightlight": qsTr("Night light"),
                                "airplane": qsTr("Airplane mode")
                            })

                        page: root
                        anchor: "statusVisibility"
                        orderAnchor: "statusOrder"
                        text: qsTr("Status icons")
                        entries: Array.from(root.controller.values.statusOrder).map(id => ({
                                    "key": id,
                                    "text": names[id] ?? id
                                }))
                        options: [
                            {
                                "value": "always",
                                "text": qsTr("Always")
                            },
                            {
                                "value": "auto",
                                "text": qsTr("Automatic")
                            },
                            {
                                "value": "hidden",
                                "text": qsTr("Hidden")
                            }
                        ]
                    }
                }
            }
        }
    }

    Component {
        id: usageTab

        Column {
            spacing: Metrics.gapSection

            PageSection {
                page: root
                anchorIds: ["systemUsage"]
                text: qsTr("System usage")

                SettingGroup {
                    width: parent.width

                    ChoiceRow {
                        page: root
                        anchor: "statsStyle"
                        text: qsTr("Style")
                        options: [
                            {
                                "value": "numbers",
                                "text": qsTr("Numbers")
                            },
                            {
                                "value": "meters",
                                "text": qsTr("Meters")
                            },
                            {
                                "value": "traces",
                                "text": qsTr("Graphs")
                            }
                        ]
                    }

                    ExpandRow {
                        id: shown

                        readonly property var metrics: Array.from(root.controller.values.statsMetrics)

                        text: qsTr("Shown values")
                        expanded: true
                        Component.onCompleted: root.registerSearchAnchor("statsMetrics", shown)

                        Repeater {
                            model: [
                                {
                                    "value": "cpu",
                                    "text": qsTr("CPU")
                                },
                                {
                                    "value": "gpu",
                                    "text": qsTr("GPU")
                                },
                                {
                                    "value": "memory",
                                    "text": qsTr("Memory")
                                },
                                {
                                    "value": "network",
                                    "text": qsTr("Network")
                                },
                                {
                                    "value": "storage",
                                    "text": qsTr("Storage")
                                }
                            ]

                            SettingRow {
                                id: metric

                                required property var modelData
                                readonly property bool isShown: shown.metrics.includes(modelData.value)

                                objectName: "metric-" + modelData.value
                                text: modelData.text
                                // The bar shows one value at least and three at most.
                                enabled: isShown ? shown.metrics.length > 1 : shown.metrics.length < 3

                                Style.Switch {
                                    checked: metric.isShown
                                    Accessible.name: qsTr("%1, %2").arg(shown.text).arg(metric.text)
                                    onToggled: {
                                        const name = metric.modelData.value;
                                        root.controller.values.statsMetrics = checked ? shown.metrics.concat([name]) : shown.metrics.filter(other => other !== name);
                                        checked = Qt.binding(() => metric.isShown);
                                    }
                                }
                            }
                        }
                    }

                    ValueListRow {
                        page: root
                        anchor: "statsGpuId"
                        text: qsTr("Graphics card")
                        options: [
                            {
                                "value": "",
                                "text": qsTr("Automatic")
                            }
                        ].concat(root.controller.graphicsCards.map(card => ({
                                    "value": card.id,
                                    "text": card.text
                                })))
                    }

                    ChoiceRow {
                        page: root
                        anchor: "statsMemoryUnit"
                        text: qsTr("Memory shown as")
                        options: [
                            {
                                "value": "percent",
                                "text": qsTr("Percent")
                            },
                            {
                                "value": "used",
                                "text": qsTr("Amount")
                            }
                        ]
                    }

                    SliderRow {
                        page: root
                        anchor: "statsInterval"
                        text: qsTr("Update interval")
                        from: 1
                        to: 10
                        suffix: qsTr("s")
                    }
                }
            }
        }
    }

    Component {
        id: mediaTab

        Column {
            spacing: Metrics.gapSection

            PageSection {
                page: root
                anchorIds: ["mediaPlayer"]
                text: qsTr("Media")

                SettingGroup {
                    width: parent.width

                    SwitchRow {
                        page: root
                        anchor: "media"
                        text: qsTr("Media controls")
                    }

                    ChoiceRow {
                        page: root
                        anchor: "visualizer"
                        text: qsTr("Visualizer")
                        options: [
                            {
                                "value": "bars",
                                "text": qsTr("Bars")
                            },
                            {
                                "value": "ribbon",
                                "text": qsTr("Ribbon")
                            },
                            {
                                "value": "halo",
                                "text": qsTr("Halo")
                            },
                            {
                                "value": "off",
                                "text": qsTr("Off")
                            }
                        ]
                    }
                }
            }
        }
    }
}
