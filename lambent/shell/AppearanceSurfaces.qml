// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Window
import QtQuick.Layouts
import Phosphor.Bar
import Phosphor.Design as Design
import Phosphor.Shell
import Phosphor.Picker
import Phosphor.Theme
import Phosphor.Widgets

Item {
    id: root
    property bool locked: false
    property var surfaceEffects: ShellEffects
    // The desktop of a user who chose no wallpaper.
    Component {
        id: defaultWallpaper
        DefaultWallpaper {}
    }
    Component {
        id: realBar
        AppearanceBarPreview {
            screenName: PickerRegistry.selectedScreen
        }
    }
    PerScreenPanels {
        model: PhosphorShell.screens
        delegate: PanelWindow {
            id: surface
            objectName: "appearanceSurface"
            readonly property bool opened: !root.locked && PickerRegistry.openScreen === (screen ? screen.name : "") && PickerRegistry.openScreen !== ""
            // A full-screen surface holds its buffers for as long as it is mapped
            // (about 165 MB of video memory on a 4K output), so the picker has
            // one only while it is open.
            mapped: opened
            edge: PanelWindow.Top
            alignment: PanelWindow.Fill
            thickness: modelData.height
            panelLayer: PanelWindow.LayerOverlay
            exclusiveZoneEnabled: false
            keyboardFocus: opened ? PanelWindow.OnDemand : PanelWindow.None
            inputRegion: opened ? [Qt.rect(0, 0, width, height)] : []
            readonly property rect materialRect: PickerRegistry.desktopPreview ? Qt.rect(previewSurface.x, previewSurface.y, previewSurface.width, previewSurface.height) : Qt.rect(workspace.x, workspace.y, workspace.width, workspace.height)
            readonly property real materialRadius: Appearance.radius
            readonly property bool blurred: opened && Window.window && Window.window.visible && Appearance.settings.material !== "solid"
            function applyBlur(): void {
                if (!root.surfaceEffects || !surface.Window.window)
                    return;
                const region = blurred ? surface.mapToItem(null, materialRect.x, materialRect.y, materialRect.width, materialRect.height) : Qt.rect(0, 0, 0, 0);
                root.surfaceEffects.setBlurBehind(surface, region, Qt.rect(0, 0, 0, 0), materialRadius);
            }
            onMaterialRectChanged: Qt.callLater(applyBlur)
            onMaterialRadiusChanged: Qt.callLater(applyBlur)
            onBlurredChanged: applyBlur()
            Window.onWindowChanged: {
                Qt.callLater(applyBlur);
                // The surface is new on the first open, so the window arrives
                // after `opened` changed. Ask for focus again when it is there.
                surface.focusAppearance();
            }
            Connections {
                target: surface.Window.window
                function onVisibleChanged(): void {
                    if (surface.Window.window.visible)
                        surface.focusAppearance();
                }
            }
            Connections {
                target: root
                function onSurfaceEffectsChanged(): void {
                    surface.applyBlur();
                }
            }
            Keys.onEscapePressed: event => {
                if (opened)
                    PickerRegistry.hide();
                else
                    event.accepted = false;
            }
            Connections {
                target: PickerRegistry
                function onDesktopPreviewChanged() {
                    if (!surface.opened)
                        return;
                    surface.focusAppearance();
                }
            }
            onOpenedChanged: if (opened)
                focusAppearance()
            function focusAppearance() {
                Qt.callLater(() => {
                    if (!surface.opened)
                        return;
                    // The window is hidden during the desktop preview, so its buttons get the keyboard.
                    if (PickerRegistry.desktopPreview)
                        backToAppearance.forceActiveFocus(Qt.TabFocusReason);
                    else if (workspace.item)
                        workspace.item.forceActiveFocus();
                    if (surface.Window.window)
                        surface.Window.window.requestActivate();
                });
            }
            Component.onCompleted: if (opened)
                focusAppearance()
            Rectangle {
                anchors.fill: parent
                visible: surface.opened && !PickerRegistry.desktopPreview
                color: Qt.alpha(Appearance.recess, .26)
            }
            MouseArea {
                anchors.fill: parent
                enabled: surface.opened
                onClicked: PickerRegistry.hide()
            }
            Item {
                visible: surface.opened && PickerRegistry.desktopPreview
                x: 0
                y: Appearance.bottom ? 0 : Tokens.bar_thickness
                width: parent.width
                height: parent.height - Tokens.bar_thickness
                clip: true
                // Preserve the desktop's full-output crop while leaving the
                // real bar visible above this overlay.
                Loader {
                    y: -parent.y
                    width: surface.width
                    height: surface.height
                    active: surface.opened && PickerRegistry.desktopPreview && previewImage.path === ""
                    sourceComponent: defaultWallpaper
                }
                LookImage {
                    id: previewImage
                    y: -parent.y
                    width: surface.width
                    height: surface.height
                    visible: path !== ""
                    radius: 0
                    decodeWidth: surface.width * 2
                    path: {
                        const walls = Appearance.settings.wallpapers;
                        return (walls[PickerRegistry.openScreen] || walls[""] || {}).path || "";
                    }
                    fit: {
                        const walls = Appearance.settings.wallpapers;
                        return (walls[PickerRegistry.openScreen] || walls[""] || {}).fit || "fill";
                    }
                }
            }
            Loader {
                id: workspace
                objectName: "appearanceWorkspaceHost"
                active: surface.opened
                visible: surface.opened && !PickerRegistry.desktopPreview
                x: (parent.width - width) / 2
                // The place between the bar and the opposite edge of the screen.
                readonly property real barRoom: Appearance.barInset + Appearance.barHeight + 10
                readonly property real edgeRoom: 24
                y: Appearance.bottom ? edgeRoom : barRoom
                // The window has the size of its page. A page with no room scrolls.
                width: Math.min(item ? item.implicitWidth : 0, parent.width - 48)
                height: Math.min(item ? item.implicitHeight : 0, Math.max(280, parent.height - barRoom - edgeRoom))
                sourceComponent: AppearanceWorkspace {
                    controller: PickerRegistry
                    availableWidgets: BarRegistry.factoryIds
                    // Two items of one app have one setting. The list shows only for a bar with a tray, and without one
                    // TrayModel would tell the apps of a tray that is not there.
                    trayApps: !JSON.stringify(Appearance.settings.barLayout).includes('"tray"') ? [] : TrayModel.items.filter((entry, index, items) => items.findIndex(other => other.preferenceKey === entry.preferenceKey) === index).map(entry => ({
                                key: entry.preferenceKey,
                                text: TrayModel.title(entry)
                            }))
                    decoration: ShellChrome.decorationComponent
                    fallbackWallpaper: defaultWallpaper
                    windowGapAvailable: WindowGap.available
                    colorMode: ColorMode
                    barPreview: realBar
                }
                onLoaded: surface.focusAppearance()
            }
            ShellSurface {
                id: previewSurface
                objectName: "appearancePreviewActions"
                visible: surface.opened && PickerRegistry.desktopPreview
                anchors.horizontalCenter: parent.horizontalCenter
                y: Appearance.bottom ? parent.height - Tokens.bar_thickness - 84 : parent.height - 84
                width: previewActions.implicitWidth + 32
                height: 52
                RowLayout {
                    id: previewActions
                    anchors.centerIn: parent
                    spacing: 16
                    LookText {
                        text: qsTr("Previewing your desktop")
                    }
                    Design.PushButton {
                        id: backToAppearance
                        text: qsTr("Back to Appearance")
                        font.pixelSize: Math.round(Design.Metrics.textBody * Appearance.textScale)
                        onClicked: {
                            PickerRegistry.desktopPreview = false;
                            surface.focusAppearance();
                        }
                    }
                    Design.PushButton {
                        objectName: "applyInPreview"
                        text: qsTr("Apply changes")
                        font.pixelSize: Math.round(Design.Metrics.textBody * Appearance.textScale)
                        highlighted: true
                        enabled: AppearanceStore.dirty && !AppearanceLibrary.busy
                        onClicked: {
                            // The button goes off when all is saved, and an item that is off loses the keyboard.
                            backToAppearance.forceActiveFocus(focusReason);
                            PickerRegistry.apply();
                        }
                    }
                }
            }
        }
    }
}
