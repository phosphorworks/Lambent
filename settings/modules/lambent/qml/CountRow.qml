// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Style as Style

// A small whole number.
PageRow {
    id: root

    required property int from
    required property int to

    Style.SpinBox {
        from: root.from
        to: root.to
        value: root.value
        Accessible.name: root.label
        onValueModified: {
            root.write(value);
            value = Qt.binding(() => root.value);
        }
    }
}
