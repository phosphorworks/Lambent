// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Dialogs
import Phosphor.Design
import Phosphor.Style as Style

// The sound file of the bell. With no file, the bell has the sound of the theme.
PageRow {
    id: root

    Row {
        spacing: Metrics.space8

        Style.TextField {
            height: Metrics.controlHeight
            anchors.verticalCenter: parent.verticalCenter
            width: 230
            // The limit of the file.
            maximumLength: 4096
            text: root.value
            placeholderText: qsTr("From sound theme")
            // Not while the user types the path.
            errorText: activeFocus || root.page.controller.isSoundFile(root.value) ? "" : qsTr("No sound file at this path")
            Accessible.name: root.label
            onTextEdited: {
                root.write(text);
                text = Qt.binding(() => root.value);
            }
        }

        Style.Button {
            objectName: "browseSound"
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("Browse")
            Accessible.name: qsTr("%1, %2").arg(text).arg(root.label)
            onClicked: dialog.open()
        }

        IconButton {
            objectName: "playSound"
            anchors.verticalCenter: parent.verticalCenter
            iconName: "play"
            text: qsTr("Play %1").arg(root.text)
            onClicked: root.page.controller.playSound()
        }
    }

    FileDialog {
        id: dialog

        objectName: "soundDialog"
        title: root.text
        nameFilters: [qsTr("Sound files (%1)").arg("*.oga *.ogg *.wav *.flac *.opus *.mp3"), qsTr("All files (%1)").arg("*")]
        onAccepted: root.page.controller.setSoundFile(selectedFile)
    }
}
