// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import Phosphor.Design as Design
import Phosphor.Shell
import Phosphor.Theme
import QtQuick

Item {
    id: root

    property bool locked: false

    readonly property bool hasRegistry: typeof SystemBellRegistry !== "undefined" && SystemBellRegistry !== null
    readonly property bool cueActive: hasRegistry && SystemBellRegistry.visualCueActive
    readonly property string cueOutput: hasRegistry ? SystemBellRegistry.visualCueOutput : ""
    readonly property string cueAppId: hasRegistry ? SystemBellRegistry.visualCueAppId : ""
    readonly property string cueTitle: hasRegistry ? SystemBellRegistry.visualCueTitle : ""
    readonly property bool reducedMotion: (hasRegistry && SystemBellRegistry.reducedMotion) || Design.Motion.reduced || !Appearance.motion
    readonly property string cueStyle: reducedMotion ? "static" : (hasRegistry ? SystemBellRegistry.visualCueStyle : "pulse")
    readonly property int cueRevision: hasRegistry ? SystemBellRegistry.bellCount : 0
    readonly property string trimmedTitle: cueTitle.trim()
    readonly property string trimmedAppId: cueAppId.trim()
    readonly property string cueLabel: trimmedTitle !== "" ? trimmedTitle : (trimmedAppId !== "" ? trimmedAppId : "System bell")

    function hasLiveScreenNamed(name: string): bool {
        if (name === "")
            return false;
        const screens = Qt.application.screens;
        for (let i = 0; i < screens.length; ++i) {
            if (screens[i] && screens[i].name === name)
                return true;
        }
        return false;
    }

    readonly property bool cueOutputKnown: panels.count >= 0 && root.hasLiveScreenNamed(root.cueOutput)

    PerScreenPanels {
        id: panels

        model: PhosphorShell.screens

        delegate: PanelWindow {
            id: surface

            objectName: "systemBellSurface"

            readonly property string screenName: screen ? screen.name : ""
            readonly property bool isPrimary: Boolean(modelData && modelData.isPrimary)
            readonly property bool matchesOutput: root.cueOutput === "" || (root.cueOutputKnown ? (screenName !== "" && root.cueOutput === screenName) : isPrimary)
            readonly property bool active: !root.locked && root.cueActive && matchesOutput
            readonly property int topOffset: Appearance.bottom ? Design.Metrics.space8 : Tokens.bar_thickness + Design.Metrics.space8

            function syncPulse(): void {
                if (!surface.active || root.reducedMotion || root.cueStyle === "static") {
                    pulseAnimation.stop();
                    cuePill.pulseOpacity = 1.0;
                } else {
                    pulseAnimation.restart();
                }
            }

            mapped: active
            edge: PanelWindow.Top
            alignment: PanelWindow.Fill
            thickness: surface.topOffset + cuePill.height + Design.Metrics.space8
            panelLayer: PanelWindow.LayerOverlay
            exclusiveZoneEnabled: false
            keyboardFocus: PanelWindow.None
            inputRegion: []

            onActiveChanged: surface.syncPulse()
            Component.onCompleted: surface.syncPulse()

            Connections {
                target: root

                function onCueRevisionChanged(): void {
                    surface.syncPulse();
                }

                function onReducedMotionChanged(): void {
                    surface.syncPulse();
                }

                function onCueStyleChanged(): void {
                    surface.syncPulse();
                }
            }

            Rectangle {
                id: cuePill

                objectName: "systemBellCuePill"

                property real pulseOpacity: 1.0
                readonly property real maxPillWidth: Math.max(0, surface.width - 2 * Design.Metrics.space16)

                anchors.top: parent.top
                anchors.topMargin: surface.topOffset
                anchors.horizontalCenter: parent.horizontalCenter
                height: Math.max(Design.Metrics.controlHeight + Design.Metrics.space4, contentRow.implicitHeight + 2 * Design.Metrics.space6)
                width: Math.min(maxPillWidth, contentRow.implicitWidth + 2 * Design.Metrics.padCard)
                radius: Math.min(height / 2, Math.max(Design.Metrics.radiusControl, Tokens.radius_container))
                color: Design.Theme.surface
                border.width: Design.Metrics.lineWidth
                border.color: root.reducedMotion ? Design.Theme.accent : Design.Theme.line
                visible: surface.active
                opacity: surface.active ? ((root.reducedMotion || root.cueStyle === "static") ? 1.0 : cuePill.pulseOpacity) : 0.0

                Accessible.role: Accessible.AlertMessage
                Accessible.name: root.cueLabel

                SequentialAnimation {
                    id: pulseAnimation

                    objectName: "systemBellPulseAnimation"
                    running: false

                    NumberAnimation {
                        target: cuePill
                        property: "pulseOpacity"
                        from: 0.72
                        to: 1.0
                        duration: Design.Motion.fadeFast
                        easing.type: Easing.OutCubic
                    }

                    NumberAnimation {
                        target: cuePill
                        property: "pulseOpacity"
                        from: 1.0
                        to: 0.88
                        duration: Design.Motion.fade
                        easing.type: Easing.InOutQuad
                    }
                }

                Row {
                    id: contentRow

                    anchors.centerIn: parent
                    spacing: Design.Metrics.gap

                    Rectangle {
                        width: Design.Metrics.space8
                        height: Design.Metrics.space8
                        radius: width / 2
                        anchors.verticalCenter: parent.verticalCenter
                        color: Design.Theme.accent
                    }

                    Text {
                        objectName: "systemBellCueText"

                        readonly property real maxTextWidth: Math.max(0, Math.min(Design.Metrics.readingWidth / 2, surface.width - 2 * Design.Metrics.space16 - 2 * Design.Metrics.padCard - Design.Metrics.space8 - Design.Metrics.gap))

                        anchors.verticalCenter: parent.verticalCenter
                        text: root.cueLabel
                        textFormat: Text.PlainText
                        color: Design.Theme.text
                        font.family: Tokens.font_family_ui
                        font.pixelSize: Tokens.font_size_body_m
                        font.weight: Design.Metrics.weightBody
                        elide: Text.ElideRight
                        maximumLineCount: 1
                        width: Math.min(implicitWidth, maxTextWidth)
                    }
                }
            }
        }
    }
}
