// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Design
import Phosphor.Style as Style

// Degrees with up to 7 decimals, which is about 1 cm on the ground. The buttons change whole degrees.
//
// `degrees` is undefined for a setting with no value. The box is empty then. It holds the smallest step above 0, so that
// a 0 of the user is a change.
Style.SpinBox {
    id: root

    property var degrees
    property int limit
    readonly property bool isSet: typeof degrees === "number"
    readonly property int _unit: 10000000

    signal picked(real degrees)

    from: -limit * _unit
    to: limit * _unit
    stepSize: _unit
    value: isSet ? Math.round(degrees * _unit) : 1
    suffix: "°"
    width: Math.max(implicitWidth, shown.advanceWidth + sign.advanceWidth + leftPadding + rightPadding + Metrics.space12)
    inputMethodHints: Qt.ImhFormattedNumbersOnly

    textFromValue: (number, locale) => {
        if (!isSet && number === 1)
            return "";
        const text = (number / _unit).toFixed(7).replace(/\.?0+$/, "");
        return text.replace(".", Qt.locale(locale.name).decimalPoint);
    }
    // A text that is no number changes nothing. The limit comes first, because the box makes a 32-bit number of the result.
    valueFromText: (text, locale) => {
        const number = Number(text.trim().replace(",", "."));
        if (text.trim() === "" || Number.isNaN(number))
            return value;
        return Math.round(Math.max(-limit, Math.min(limit, number)) * _unit);
    }
    validator: RegularExpressionValidator {
        regularExpression: /-?\d{0,3}([.,]\d{0,7})?/
    }

    onValueModified: {
        // A button counts from the value that stands for nothing.
        const exact = !isSet && (value - 1) % _unit === 0 ? value - 1 : value;
        picked(exact / _unit);
        value = Qt.binding(() => isSet ? Math.round(degrees * _unit) : 1);
    }

    TextMetrics {
        id: shown

        font: root.font
        text: root.displayText
    }

    TextMetrics {
        id: sign

        font: root.font
        text: root.suffix
    }
}
