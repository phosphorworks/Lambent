// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

import QtQuick
import Phosphor.Design

// A row for each icon of the bar, with the choice when it shows. The user sorts the rows. The setting at `anchor` has
// the choices by the key of the icon, and the one at `orderAnchor` has the keys in their order.
ExpandRow {
    id: root

    required property LambentPage page
    required property string anchor
    required property string orderAnchor
    // Each { key, text }, in their order.
    required property var entries
    // Each { value, text }.
    required property var options
    // The choice of an icon that the setting does not name.
    property string fallback: "auto"
    // The choices show in a list and not side by side.
    property bool usesList: false
    readonly property var _policies: page.controller.values[anchor]
    readonly property var _defaults: page.controller.meta(anchor).defaultValue

    function _write(key: string, policy: string): void {
        const next = Object.assign({}, _policies);
        // The setting names no icon that has the usual choice, so a reset leaves nothing behind.
        if (policy === fallback && _defaults[key] === undefined)
            delete next[key];
        else
            next[key] = policy;
        page.controller.values[anchor] = next;
    }
    function _move(index: int, delta: int): void {
        const to = Math.max(0, Math.min(entries.length - 1, index + delta));
        if (to === index)
            return;
        const order = entries.map(entry => entry.key);
        order.splice(to, 0, order.splice(index, 1)[0]);
        page.controller.values[orderAnchor] = order;
    }
    // Changes only the rows that are different. The other ones keep the focus, an open list and a drag.
    function _syncRows(): void {
        for (let i = 0; i < entries.length; ++i) {
            let at = i;
            while (at < keys.count && keys.get(at).key !== entries[i].key)
                ++at;
            if (at === keys.count)
                keys.insert(i, {
                    "key": entries[i].key
                });
            else if (at !== i)
                keys.move(at, i, 1);
        }
        if (keys.count > entries.length)
            keys.remove(entries.length, keys.count - entries.length);
    }

    expanded: true
    onEntriesChanged: _syncRows()
    Component.onCompleted: {
        _syncRows();
        [anchor, orderAnchor].forEach(name => page.registerSearchAnchor(name, root));
    }

    ListModel {
        id: keys
    }

    Repeater {
        model: keys

        SettingRow {
            id: row

            required property int index
            required property string key
            readonly property string policy: root._policies[key] ?? root.fallback
            readonly property string label: qsTr("%1, %2").arg(root.text).arg(text)

            objectName: "policy-" + key
            text: root.entries.find(entry => entry.key === key)?.text ?? key
            modified: policy !== (root._defaults[key] ?? root.fallback)
            onReset: root._write(key, root._defaults[key] ?? root.fallback)

            Row {
                spacing: Metrics.space8

                Loader {
                    anchors.verticalCenter: parent.verticalCenter
                    sourceComponent: root.usesList ? listChoice : segments
                }

                SortGrip {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Move %1").arg(row.text)
                    onMoved: delta => root._move(row.index, delta)
                }
            }

            Component {
                id: segments

                Segmented {
                    label: row.label
                    options: root.options
                    value: row.policy
                    onPicked: picked => {
                        root._write(row.key, picked);
                        value = Qt.binding(() => row.policy);
                    }
                }
            }

            Component {
                id: listChoice

                ValueList {
                    options: root.options
                    value: row.policy
                    Accessible.name: row.label
                    onPicked: picked => root._write(row.key, picked)
                }
            }
        }
    }
}
