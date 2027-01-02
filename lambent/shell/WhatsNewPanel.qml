// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Design as Design
import Phosphor.Theme
import Phosphor.Widgets

// Narrow 340x420 release notes panel for the shell drawer, with no filter bar.
FocusScope {
    id: root

    property var releases: []
    property bool failed: false
    property real railT: 0.5
    property bool inDrawer: false
    readonly property real maximumHeight: Math.max(200, (Screen.height || 900) - Appearance.barHeight - 72)
    readonly property real _failedBodyHeight: Math.max(Design.Metrics.listRowHeight, 3 * Design.Metrics.lineBody + 2 * Design.Metrics.space12)

    signal closeRequested
    signal issueActivated(string number, string name)

    implicitWidth: 340
    implicitHeight: root.failed ? Math.min(root.maximumHeight, header.implicitHeight + Design.Metrics.space8 + root._failedBodyHeight + 2 * Design.Metrics.pad) : Math.min(420, root.maximumHeight)
    clip: root.inDrawer
    focus: true
    LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
    LayoutMirroring.childrenInherit: true

    Accessible.role: Accessible.Dialog
    Accessible.name: "What is new"

    Component.onCompleted: {
        if (visible)
            forceActiveFocus();
    }
    onVisibleChanged: {
        if (visible)
            forceActiveFocus();
    }
    onFailedChanged: {
        if (root.visible && !root.activeFocus)
            root.forceActiveFocus();
    }
    onReleasesChanged: {
        if (root.visible && !root.activeFocus)
            root.forceActiveFocus();
    }
    Connections {
        target: root.Window.window

        function onActiveFocusItemChanged(): void {
            if (!root.visible || !root.Window.window || !root.Window.window.active)
                return;
            const current = root.Window.window.activeFocusItem;
            if (current === null || current === root.Window.window.contentItem)
                root.forceActiveFocus();
        }
    }
    // The panel has the focus after it opens, so the release notes get the keys that scroll them from it.
    Keys.forwardTo: [notes]
    Keys.onEscapePressed: event => {
        root.closeRequested();
        event.accepted = true;
    }

    ShellSurface {
        anchors.fill: parent
        visible: !root.inDrawer
        railT: root.railT
    }

    Item {
        anchors.fill: parent
        anchors.margins: Design.Metrics.pad

        Design.PanelHeader {
            id: header

            objectName: "whatsNewHeader"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            canGoBack: false
            text: "What is new"

            Design.IconButton {
                objectName: "whatsNewCloseButton"
                iconName: "close"
                text: "Close"
                onClicked: root.closeRequested()
            }
        }

        Design.ReleaseNotes {
            id: notes

            objectName: "whatsNewReleaseNotes"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: header.bottom
            anchors.topMargin: Design.Metrics.space8
            anchors.bottom: parent.bottom
            clip: true
            filterVisible: false
            releases: root.releases
            failed: root.failed
            onIssueActivated: (number, name) => root.issueActivated(number, name)
        }
    }
}
