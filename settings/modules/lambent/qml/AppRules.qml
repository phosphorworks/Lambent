// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

import QtQuick
import Phosphor.Design
import Phosphor.Style as Style

// What the shell does with the notifications of one app: a row for each app that has a rule.
PageSection {
    id: root

    readonly property QtObject _rules: page.controller.rules.model
    readonly property var _otherApps: page.controller.otherApps
    // The value of a row is the time in milliseconds, as in the file, or this one.
    readonly property int _hidden: -2

    function _openMenu(source: Item): void {
        const place = source.mapToItem(list, source.width, source.height);
        menu.openFor(source, place.x, place.y, qsTr("Add rule"), _otherApps.map(app => ({
                    "id": app.id,
                    "label": app.text,
                    "icon": app.icon
                })), id => page.controller.addRule(id));
    }
    // The row that had the focus is gone.
    function _focusRow(index: int): void {
        Qt.callLater(() => {
            const row = rows.itemAt(Math.min(index, rows.count - 1));
            if (row)
                row.focusRemove();
            else
                emptyAdd.forceActiveFocus(Qt.OtherFocusReason);
        });
    }

    anchorIds: ["notificationRules"]
    text: qsTr("App notifications")
    Component.onCompleted: page.controller.loadApps()

    Item {
        id: list

        width: parent.width
        implicitHeight: Math.max(group.visible ? group.implicitHeight : empty.implicitHeight, menu.menuBottom)

        SettingGroup {
            id: group

            width: parent.width
            visible: rows.count > 0

            Repeater {
                id: rows

                model: root._rules

                SettingRow {
                    id: rule

                    required property int index
                    required property string appId
                    required property string app
                    required property bool suppress
                    required property int timeout

                    function focusChoice(): void {
                        choice.forceActiveFocus(Qt.OtherFocusReason);
                    }
                    function focusRemove(): void {
                        remove.forceActiveFocus(Qt.OtherFocusReason);
                    }

                    objectName: "rule-" + appId
                    text: app

                    Row {
                        spacing: Metrics.space8

                        ValueList {
                            id: choice

                            anchors.verticalCenter: parent.verticalCenter
                            Accessible.name: rule.text
                            value: rule.suppress ? root._hidden : rule.timeout
                            otherText: qsTr("%1 s").arg(String(rule.timeout / 1000).replace(".", Qt.locale().decimalPoint))
                            options: [
                                {
                                    "value": -1,
                                    "text": qsTr("App default")
                                },
                                {
                                    "value": 5000,
                                    "text": qsTr("5 s")
                                },
                                {
                                    "value": 10000,
                                    "text": qsTr("10 s")
                                },
                                {
                                    "value": 0,
                                    "text": qsTr("Until dismissed")
                                },
                                {
                                    "value": root._hidden,
                                    "text": qsTr("Hidden")
                                }
                            ]
                            // A hidden app keeps its time.
                            onPicked: picked => root._rules.updateRule(rule.appId, picked === root._hidden, picked === root._hidden ? rule.timeout : picked)
                        }

                        Style.Button {
                            id: remove

                            objectName: "remove-" + rule.appId
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Remove")
                            Accessible.name: qsTr("%1, %2").arg(text).arg(rule.text)
                            onClicked: {
                                // This row is gone after the change.
                                root._focusRow(rule.index);
                                root._rules.removeRule(rule.appId);
                            }
                        }
                    }
                }
            }

            SettingRow {
                text: qsTr("Add rule")

                Style.Button {
                    id: add

                    objectName: "addRule"
                    enabled: root._otherApps.length > 0
                    text: qsTr("Add")
                    Accessible.name: qsTr("%1, %2").arg(qsTr("Add rule")).arg(text)
                    onClicked: root._openMenu(add)
                }
            }
        }

        EmptyState {
            id: empty

            width: parent.width
            visible: !group.visible
            iconName: "bell"
            text: qsTr("No app rules")

            Style.Button {
                id: emptyAdd

                objectName: "addFirstRule"
                enabled: root._otherApps.length > 0
                text: qsTr("Add")
                Accessible.name: qsTr("%1, %2").arg(qsTr("Add rule")).arg(text)
                onClicked: root._openMenu(emptyAdd)
            }
        }

        ListMenu {
            id: menu

            objectName: "ruleMenu"
            page: root.page
            rows: 10
            // The new rule is the first row, and that can be above the edge of the window.
            onFocusLost: {
                const rule = rows.itemAt(0);
                if (rule) {
                    rule.focusChoice();
                    root.page.reveal(rule);
                }
            }
        }
    }
}
