// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Design
import Phosphor.Style as Style

// A time of the day, such as 18:00. Each time that the user types goes to the setting at once. The field shows the
// setting again when the user leaves it, so a text that is no time is lost then.
PageRow {
    id: root

    // The setting that must have a different time, and the text for the same one.
    property var unlike
    property string sameText
    // The default is the time of the other setting, so the reset button changed nothing.
    property bool _resetRefused: false

    // The time in the text, or nothing.
    function _timeIn(text: string): string {
        const parts = /^\s*(\d{1,2}):(\d\d)\s*$/.exec(text);
        return parts && Number(parts[1]) < 24 && Number(parts[2]) < 60 ? parts[1].padStart(2, "0") + ":" + parts[2] : "";
    }

    Style.TextField {
        id: field

        readonly property string time: root._timeIn(text)

        width: 230
        height: Metrics.controlHeight
        text: root.value
        // The text of the user stays while the user types, also when the setting writes the same time differently.
        errorText: {
            if (root._resetRefused)
                return root.sameText;
            if (!activeFocus)
                return "";
            if (time !== "")
                return time === root.unlike ? root.sameText : "";
            // Not before the user typed as much as a time has.
            return text.trim().length < 5 ? "" : qsTr("Enter a time from 00:00 to 23:59");
        }
        Accessible.name: root.label
        onTextEdited: {
            root._resetRefused = false;
            // `time` changes after this signal.
            const typed = root._timeIn(text);
            if (typed !== "" && typed !== root.unlike)
                root.write(typed);
        }
        onActiveFocusChanged: text = activeFocus ? text : Qt.binding(() => root.value)
    }

    // After the reset of PageRow.
    onReset: _resetRefused = modified
    onUnlikeChanged: _resetRefused = false

    // A reset or a discard, also while the user is in the field.
    onValueChanged: {
        _resetRefused = false;
        if (field.activeFocus && value !== _timeIn(field.text))
            field.text = value;
    }
}
