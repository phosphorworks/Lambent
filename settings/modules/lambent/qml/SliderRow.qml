// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Style as Style

// A number on a slider. `unitScale` is the size of one step unit in the file: 60 for minutes over a setting in seconds.
//
// The file can hold a value between two steps or above `to`. The slider shows it as it is: seconds that are no whole
// minutes show as seconds, and the range grows. It does not become smaller again while the page is open, because the
// handle would move under the pointer.
PageRow {
    id: root

    required property real from
    required property real to
    property real stepSize: 1
    property int unitScale: 1
    property string suffix
    // The unit of the file, for a value that is no whole number of `suffix`.
    property string fileSuffix
    // The value that turns the setting off, and the word for it.
    property real offValue: 0
    property string offText
    // The greatest value that fits to the other settings.
    property real limit: Infinity
    readonly property real _shown: root.value / unitScale
    property real _highest: to

    function _format(number: real): string {
        if (number === offValue)
            return offText;
        const whole = Number.isInteger(number);
        const unit = whole ? suffix : fileSuffix;
        const count = whole ? number : Math.round(number * unitScale);
        return count.toLocaleString(slider.locale, "f", 0) + (unit === "%" ? "" : " ") + unit;
    }

    on_ShownChanged: {
        _highest = Math.max(_highest, Math.ceil(_shown));
        // The slider limits its value to its range, and the range can come after the value.
        if (slider)
            slider.value = Qt.binding(() => root._shown);
    }

    Style.Slider {
        id: slider

        from: root.from
        to: root._highest
        stepSize: root.stepSize
        value: root._shown
        suffix: root.suffix
        // A row with a word keeps its text for each number, because the width of the text sets the place of the track,
        // and that must not move under the pointer.
        format: root.offText !== "" ? root._format : null
        Accessible.name: root.label
        // A screen reader reads the number of the slider.
        Accessible.description: root.offText !== "" && value === root.offValue ? root.offText : ""
        onMoved: {
            root.write(Math.round(Math.min(value, root.limit) * root.unitScale));
            value = Qt.binding(() => root._shown);
        }
    }
}
