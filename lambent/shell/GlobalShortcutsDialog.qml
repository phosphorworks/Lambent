// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Templates as T
import Phosphor.Design as Design

// Modal configuration dialog for org.freedesktop.impl.portal.GlobalShortcuts v2.
// Lists every shortcut of the active session, lets the user record or clear key
// combinations with conflict detection, and emits save or cancel actions to the host.
Rectangle {
    id: root

    property string appId: ""
    property var shortcuts: []
    property string errorText: ""
    property bool hasConflicts: false
    property bool saving: false
    property string capturingId: ""
    property var isModifierKeyFn: null
    property var captureKeyFn: null

    property string _focusedShortcutId: ""
    property real _savedContentY: 0
    property bool _destroyed: false

    signal clearShortcutRequested(string shortcutId)
    signal resetShortcutRequested(string shortcutId)
    signal saveRequested
    signal cancelled

    readonly property bool hasShortcuts: shortcuts !== null && shortcuts !== undefined && shortcuts.length > 0
    readonly property string displayAppName: appId !== "" ? appId : "Application"

    function stopCapture(): void {
        root.capturingId = "";
    }

    function _hasShortcutId(targetId: string): bool {
        if (targetId === "" || !root.hasShortcuts)
            return false;
        for (let i = 0; i < root.shortcuts.length; ++i) {
            const item = root.shortcuts[i];
            if (item && String(item.id || "") === targetId)
                return true;
        }
        return false;
    }

    function _restoreAfterModelUpdate(targetId: string, savedY: real): void {
        if (root._destroyed || !root.visible)
            return;
        const maxY = Math.max(0, listFlickable.contentHeight - listFlickable.height);
        listFlickable.contentY = Math.max(0, Math.min(savedY, maxY));

        if (cancelButton.activeFocus || saveButton.activeFocus)
            return;

        if (targetId !== "") {
            for (let i = 0; i < shortcutRepeater.count; ++i) {
                const row = shortcutRepeater.itemAt(i);
                if (row && row.shortcutId === targetId) {
                    row.focusRecorder();
                    return;
                }
            }
        }
        if (!root.activeFocus)
            root.forceActiveFocus();
    }

    function _handleCapturedKey(shortcutId: string, event: var): void {
        event.accepted = true;
        const mods = event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier | Qt.ShiftModifier);
        const plain = mods === 0;
        if (event.key === Qt.Key_Escape && plain) {
            root.capturingId = "";
            return;
        }
        if ((event.key === Qt.Key_Backspace || event.key === Qt.Key_Delete) && plain) {
            root.capturingId = "";
            root.clearShortcutRequested(shortcutId);
            return;
        }
        if (root.isModifierKeyFn && root.isModifierKeyFn(event.key)) {
            return;
        }
        if (root.captureKeyFn && root.captureKeyFn(shortcutId, event.key, event.modifiers)) {
            root.capturingId = "";
        }
    }

    implicitWidth: 560
    implicitHeight: mainColumn.implicitHeight + 2 * Design.Metrics.space20
    radius: Design.Metrics.radiusSurface
    color: Design.Theme.surface
    border.width: Design.Metrics.lineWidth
    border.color: Design.Theme.line

    Accessible.role: Accessible.Dialog
    Accessible.name: "Global Shortcuts"
    Accessible.description: "Configure global shortcuts for " + root.displayAppName

    activeFocusOnTab: true
    Component.onDestruction: root._destroyed = true

    onShortcutsChanged: {
        if (root.capturingId !== "" && !root._hasShortcutId(root.capturingId))
            root.capturingId = "";
        const targetId = root._focusedShortcutId;
        const savedY = root._savedContentY;
        Qt.callLater(() => root._restoreAfterModelUpdate(targetId, savedY));
    }

    Keys.onEscapePressed: event => {
        if (event.isAutoRepeat) {
            event.accepted = true;
            return;
        }
        if (root.capturingId !== "") {
            root.capturingId = "";
            event.accepted = true;
            return;
        }
        if (!root.saving) {
            event.accepted = true;
            root.cancelled();
        }
    }
    Keys.onReturnPressed: event => {
        if (event.isAutoRepeat) {
            event.accepted = true;
            return;
        }
        if (root.capturingId !== "") {
            event.accepted = true;
            return;
        }
        if (root.hasShortcuts && !root.hasConflicts && !root.saving) {
            event.accepted = true;
            root.saveRequested();
        }
    }
    Keys.onEnterPressed: event => {
        if (event.isAutoRepeat) {
            event.accepted = true;
            return;
        }
        if (root.capturingId !== "") {
            event.accepted = true;
            return;
        }
        if (root.hasShortcuts && !root.hasConflicts && !root.saving) {
            event.accepted = true;
            root.saveRequested();
        }
    }

    onSavingChanged: {
        if (saving)
            root.capturingId = "";
    }

    Design.FocusRing {
        target: root
        around: root.radius
        visible: root.activeFocus
    }

    Column {
        id: mainColumn

        x: Design.Metrics.space20
        y: Design.Metrics.space20
        width: parent.width - 2 * Design.Metrics.space20
        spacing: Design.Metrics.gapLoose

        // Header
        Row {
            width: parent.width
            spacing: Design.Metrics.space12

            Rectangle {
                id: headerBadge

                width: 36
                height: 36
                radius: Design.Metrics.radiusControl
                color: Design.Theme.field
                anchors.verticalCenter: parent.verticalCenter

                Design.Icon {
                    anchors.centerIn: parent
                    name: "keyboard"
                    size: Design.Metrics.iconSize
                    color: Design.Theme.accent
                }
            }

            Column {
                width: parent.width - headerBadge.width - Design.Metrics.space12
                anchors.verticalCenter: parent.verticalCenter
                spacing: Design.Metrics.space2

                Text {
                    objectName: "globalShortcutsTitle"
                    width: parent.width
                    textFormat: Text.PlainText
                    text: "Global Shortcuts"
                    elide: Text.ElideRight
                    color: Design.Theme.text
                    font.family: Design.Metrics.fontUi
                    font.pixelSize: Design.Metrics.textHeading
                    font.weight: Design.Metrics.weightStrong

                    Accessible.role: Accessible.Heading
                    Accessible.name: text
                }

                Text {
                    objectName: "globalShortcutsAppId"
                    width: parent.width
                    textFormat: Text.PlainText
                    text: root.displayAppName
                    elide: Text.ElideRight
                    color: Design.Theme.muted
                    font.family: Design.Metrics.fontMono
                    font.pixelSize: Design.Metrics.textLabel
                    font.weight: Design.Metrics.weightBody
                }
            }
        }

        Text {
            width: parent.width
            visible: root.hasShortcuts
            textFormat: Text.PlainText
            text: "Select a shortcut to record a new key combination. Press Escape to cancel recording or Backspace to clear."
            wrapMode: Text.Wrap
            color: Design.Theme.muted
            font.family: Design.Metrics.fontUi
            font.pixelSize: Design.Metrics.textBody
            font.weight: Design.Metrics.weightBody
            lineHeight: Design.Metrics.lineBody
            lineHeightMode: Text.FixedHeight
        }

        // Shortcut list card
        Rectangle {
            width: parent.width
            implicitHeight: root.hasShortcuts ? Math.min(listColumn.implicitHeight, 360) : emptyState.implicitHeight
            height: implicitHeight
            radius: Design.Metrics.radiusCard
            color: Design.Theme.card
            clip: true

            Design.EmptyState {
                id: emptyState

                width: parent.width
                visible: !root.hasShortcuts
                iconName: "keyboard"
                text: "This application has no global shortcuts to configure."
            }

            Flickable {
                id: listFlickable

                function _ensureVisible(item: Item): void {
                    if (!item || listFlickable.height <= 0)
                        return;
                    const top = item.y;
                    const bottom = item.y + item.height;
                    if (top < listFlickable.contentY) {
                        listFlickable.contentY = Math.max(0, top);
                    } else if (bottom > listFlickable.contentY + listFlickable.height) {
                        const maxY = Math.max(0, listFlickable.contentHeight - listFlickable.height);
                        listFlickable.contentY = Math.min(maxY, bottom - listFlickable.height);
                    }
                }

                anchors.fill: parent
                visible: root.hasShortcuts
                contentWidth: width
                contentHeight: listColumn.implicitHeight
                boundsBehavior: Flickable.StopAtBounds
                clip: true

                onContentYChanged: {
                    if (root.hasShortcuts && listFlickable.contentHeight > listFlickable.height)
                        root._savedContentY = contentY;
                }

                Column {
                    id: listColumn

                    width: listFlickable.width

                    Repeater {
                        id: shortcutRepeater

                        model: root.shortcuts

                        Item {
                            id: rowItem

                            required property var modelData
                            required property int index

                            readonly property var entry: modelData || ({})
                            readonly property string shortcutId: String(entry.id || "")
                            readonly property string shortcutDescription: String(entry.description || "")
                            readonly property string primaryLabel: shortcutDescription !== "" ? shortcutDescription : shortcutId
                            readonly property bool showIdSubtitle: shortcutDescription !== "" && shortcutDescription !== shortcutId
                            readonly property string trigger: String(entry.trigger || "")
                            readonly property string triggerDescription: String(entry.triggerDescription || "")
                            readonly property bool modified: entry.modified === true
                            readonly property bool conflict: entry.conflict === true
                            readonly property string conflictWith: String(entry.conflictWith || "")
                            readonly property bool capturing: shortcutId !== "" && root.capturingId === shortcutId
                            readonly property list<string> displayKeys: triggerDescription !== "" ? triggerDescription.split("+") : []

                            function focusRecorder(): void {
                                recorder.forceActiveFocus();
                            }

                            objectName: "shortcutRow_" + shortcutId
                            width: listColumn.width
                            implicitHeight: Math.max(Design.Metrics.rowHeight, rowContent.implicitHeight + 2 * Design.Metrics.space10)
                            height: implicitHeight

                            Rectangle {
                                x: Design.Metrics.padCard
                                width: parent.width - 2 * Design.Metrics.padCard
                                height: Design.Metrics.lineWidth
                                color: Design.Theme.line
                                visible: rowItem.index > 0
                            }

                            Item {
                                id: rowContent

                                x: Design.Metrics.padCard
                                anchors.verticalCenter: parent.verticalCenter
                                width: parent.width - 2 * Design.Metrics.padCard
                                implicitHeight: Math.max(labelColumn.implicitHeight, controlsRow.implicitHeight)
                                height: implicitHeight

                                Column {
                                    id: labelColumn

                                    anchors.left: parent.left
                                    anchors.right: controlsRow.left
                                    anchors.rightMargin: Design.Metrics.space12
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: Design.Metrics.space2

                                    Text {
                                        width: parent.width
                                        textFormat: Text.PlainText
                                        text: rowItem.primaryLabel
                                        elide: Text.ElideRight
                                        color: Design.Theme.text
                                        font.family: Design.Metrics.fontUi
                                        font.pixelSize: Design.Metrics.textBody
                                        font.weight: Design.Metrics.weightStrong
                                    }

                                    Text {
                                        width: parent.width
                                        visible: rowItem.showIdSubtitle && !rowItem.conflict
                                        textFormat: Text.PlainText
                                        text: rowItem.shortcutId
                                        elide: Text.ElideRight
                                        color: Design.Theme.muted
                                        font.family: Design.Metrics.fontMono
                                        font.pixelSize: Design.Metrics.textCaption
                                        font.weight: Design.Metrics.weightBody
                                    }

                                    Text {
                                        width: parent.width
                                        visible: rowItem.conflict
                                        textFormat: Text.PlainText
                                        text: rowItem.conflictWith !== "" ? ("Conflicts with " + rowItem.conflictWith) : "Duplicate shortcut"
                                        elide: Text.ElideRight
                                        color: Design.Theme.danger
                                        font.family: Design.Metrics.fontUi
                                        font.pixelSize: Design.Metrics.textCaption
                                        font.weight: Design.Metrics.weightStrong
                                    }
                                }

                                Row {
                                    id: controlsRow

                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: Design.Metrics.space6

                                    Design.IconButton {
                                        id: resetButton

                                        objectName: "resetShortcut_" + rowItem.shortcutId
                                        anchors.verticalCenter: parent.verticalCenter
                                        visible: rowItem.modified && !rowItem.capturing
                                        enabled: !root.saving
                                        iconName: "restart"
                                        text: "Reset " + rowItem.primaryLabel
                                        onActiveFocusChanged: {
                                            if (activeFocus) {
                                                root._focusedShortcutId = rowItem.shortcutId;
                                                listFlickable._ensureVisible(rowItem);
                                            }
                                        }
                                        onClicked: {
                                            root.capturingId = "";
                                            root.resetShortcutRequested(rowItem.shortcutId);
                                        }
                                        Keys.onReturnPressed: event => {
                                            if (event.isAutoRepeat) {
                                                event.accepted = true;
                                                return;
                                            }
                                            root.capturingId = "";
                                            root.resetShortcutRequested(rowItem.shortcutId);
                                            event.accepted = true;
                                        }
                                        Keys.onEnterPressed: event => {
                                            if (event.isAutoRepeat) {
                                                event.accepted = true;
                                                return;
                                            }
                                            root.capturingId = "";
                                            root.resetShortcutRequested(rowItem.shortcutId);
                                            event.accepted = true;
                                        }
                                    }

                                    Design.IconButton {
                                        id: clearButton

                                        objectName: "clearShortcut_" + rowItem.shortcutId
                                        anchors.verticalCenter: parent.verticalCenter
                                        visible: rowItem.trigger !== "" && !rowItem.capturing
                                        enabled: !root.saving
                                        iconName: "close"
                                        text: "Clear " + rowItem.primaryLabel
                                        onActiveFocusChanged: {
                                            if (activeFocus) {
                                                root._focusedShortcutId = rowItem.shortcutId;
                                                listFlickable._ensureVisible(rowItem);
                                            }
                                        }
                                        onClicked: {
                                            root.capturingId = "";
                                            root.clearShortcutRequested(rowItem.shortcutId);
                                        }
                                        Keys.onReturnPressed: event => {
                                            if (event.isAutoRepeat) {
                                                event.accepted = true;
                                                return;
                                            }
                                            root.capturingId = "";
                                            root.clearShortcutRequested(rowItem.shortcutId);
                                            event.accepted = true;
                                        }
                                        Keys.onEnterPressed: event => {
                                            if (event.isAutoRepeat) {
                                                event.accepted = true;
                                                return;
                                            }
                                            root.capturingId = "";
                                            root.clearShortcutRequested(rowItem.shortcutId);
                                            event.accepted = true;
                                        }
                                    }

                                    T.Control {
                                        id: recorder

                                        objectName: "recordShortcut_" + rowItem.shortcutId
                                        anchors.verticalCenter: parent.verticalCenter
                                        enabled: !root.saving
                                        implicitWidth: Math.max(116, implicitContentWidth + leftPadding + rightPadding)
                                        implicitHeight: Design.Metrics.controlHeight
                                        leftPadding: Design.Metrics.space8
                                        rightPadding: Design.Metrics.space8
                                        activeFocusOnTab: true
                                        focusPolicy: Qt.StrongFocus

                                        Accessible.role: Accessible.Button
                                        Accessible.name: rowItem.primaryLabel + " shortcut"
                                        Accessible.description: rowItem.capturing ? "Press the keys of the shortcut" : (rowItem.triggerDescription !== "" ? rowItem.triggerDescription : "Unbound")
                                        Accessible.onPressAction: {
                                            recorder.forceActiveFocus();
                                            root.capturingId = rowItem.shortcutId;
                                        }

                                        Keys.onPressed: event => {
                                            if (event.isAutoRepeat) {
                                                event.accepted = true;
                                                return;
                                            }
                                            if (rowItem.capturing) {
                                                root._handleCapturedKey(rowItem.shortcutId, event);
                                                return;
                                            }
                                            if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Space) {
                                                root.capturingId = rowItem.shortcutId;
                                                event.accepted = true;
                                            }
                                        }

                                        onActiveFocusChanged: {
                                            if (activeFocus) {
                                                root._focusedShortcutId = rowItem.shortcutId;
                                                listFlickable._ensureVisible(rowItem);
                                            } else if (rowItem.capturing) {
                                                root.capturingId = "";
                                            }
                                        }

                                        TapHandler {
                                            enabled: !root.saving
                                            onTapped: {
                                                recorder.forceActiveFocus(Qt.MouseFocusReason);
                                                root.capturingId = rowItem.capturing ? "" : rowItem.shortcutId;
                                            }
                                        }

                                        contentItem: Item {
                                            implicitWidth: rowItem.capturing || rowItem.displayKeys.length === 0 ? hintText.implicitWidth + Design.Metrics.space8 : keycapRow.implicitWidth
                                            implicitHeight: Math.max(keycapRow.implicitHeight, hintText.implicitHeight)

                                            Row {
                                                id: keycapRow

                                                anchors.centerIn: parent
                                                visible: !rowItem.capturing && rowItem.displayKeys.length > 0
                                                spacing: Design.Metrics.space4

                                                Repeater {
                                                    model: rowItem.displayKeys

                                                    Design.Keycap {
                                                        required property string modelData

                                                        text: modelData
                                                    }
                                                }
                                            }

                                            Text {
                                                id: hintText

                                                anchors.centerIn: parent
                                                visible: !keycapRow.visible
                                                textFormat: Text.PlainText
                                                text: rowItem.capturing ? "Press keys" : "Unbound"
                                                color: rowItem.capturing ? Design.Theme.focus : Design.Theme.muted
                                                font.family: Design.Metrics.fontUi
                                                font.pixelSize: Design.Metrics.textLabel
                                                font.weight: rowItem.capturing ? Design.Metrics.weightStrong : Design.Metrics.weightBody
                                            }
                                        }

                                        background: Rectangle {
                                            radius: Design.Metrics.radiusControl - 1
                                            opacity: recorder.enabled ? 1 : Design.Theme.disabled
                                            color: rowItem.capturing ? Design.Theme.tint(Design.Theme.focus, 0.14) : rowItem.conflict ? Design.Theme.tint(Design.Theme.danger, 0.12) : recorder.hovered ? Design.Theme.track : Design.Theme.field
                                            border.width: rowItem.capturing || rowItem.conflict ? Design.Metrics.focusWidth : 0
                                            border.color: rowItem.capturing ? Design.Theme.focus : Design.Theme.danger

                                            Behavior on color {
                                                Design.Tint {}
                                            }

                                            Design.FocusRing {
                                                target: recorder
                                                around: parent.radius
                                                visible: recorder.visualFocus && !rowItem.capturing
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // Inline error or conflict banner
        Design.InlineMessage {
            objectName: "globalShortcutsError"
            width: parent.width
            visible: root.errorText !== ""
            kind: "error"
            text: root.errorText
        }

        // Footer actions
        Item {
            width: parent.width
            height: Math.max(statusRow.implicitHeight, buttonRow.implicitHeight)

            Row {
                id: statusRow

                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                spacing: Design.Metrics.space8
                visible: root.saving

                Design.Spinner {
                    anchors.verticalCenter: parent.verticalCenter
                }

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    textFormat: Text.PlainText
                    text: "Saving shortcuts"
                    color: Design.Theme.muted
                    font.family: Design.Metrics.fontUi
                    font.pixelSize: Design.Metrics.textLabel
                    font.weight: Design.Metrics.weightBody
                }
            }

            Row {
                id: buttonRow

                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: Design.Metrics.gap

                Design.PushButton {
                    id: cancelButton

                    objectName: "cancelButton"
                    flat: true
                    enabled: !root.saving
                    text: root.hasShortcuts ? "Cancel" : "Close"
                    onActiveFocusChanged: {
                        if (activeFocus)
                            root._focusedShortcutId = "";
                    }
                    onClicked: root.cancelled()
                    Keys.onReturnPressed: root.cancelled()
                    Keys.onEnterPressed: root.cancelled()
                }

                Design.PushButton {
                    id: saveButton

                    objectName: "saveButton"
                    visible: root.hasShortcuts
                    highlighted: true
                    enabled: !root.saving && !root.hasConflicts
                    text: "Save"
                    onActiveFocusChanged: {
                        if (activeFocus)
                            root._focusedShortcutId = "";
                    }
                    onClicked: root.saveRequested()
                    Keys.onReturnPressed: root.saveRequested()
                    Keys.onEnterPressed: root.saveRequested()
                }
            }
        }
    }
}
