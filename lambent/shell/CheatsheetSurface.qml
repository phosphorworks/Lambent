// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import Phosphor.Dashboard
import Phosphor.Popout
import Phosphor.Shell

Item {
    id: root
    property bool locked: false
    // The monitor of the sheet that opened last.
    property string openScreen: ""
    onLockedChanged: if (locked)
        hide()

    Component {
        id: content
        Cheatsheet {
            id: sheet
            property var _popoutHost: null
            implicitWidth: Screen.width
            implicitHeight: Screen.height
            screenName: Screen.name
            // A popup creates its content outside this file, so the sheet gets this item as a property.
            property var surface: null
            onSurfaceChanged: sheet._tellScreen()
            onScreenNameChanged: sheet._tellScreen()
            function _tellScreen(): void {
                if (sheet.surface)
                    sheet.surface.openScreen = sheet.screenName;
            }
            map: screenName ? PlacementMap.forScreen(screenName) : null
            readonly property bool _compositorConnected: typeof CompositorLive !== "undefined" && CompositorLive !== null && CompositorLive.connected
            readonly property var _compositorRows: _compositorConnected && CompositorLive.shortcutRows ? CompositorLive.shortcutRows : []
            readonly property var _compositorShellBindings: _compositorConnected && CompositorLive.shellBindings ? CompositorLive.shellBindings : ({})
            readonly property bool _hasCompositorShortcuts: _compositorRows.length > 0 || Object.keys(_compositorShellBindings).length > 0
            catalog: _compositorConnected && _compositorRows.length > 0 ? CompositorLive.mergeShortcutCatalog(chords.rows) : chords.rows
            shellBindings: _compositorShellBindings
            overviewAvailable: _compositorConnected
            catalogAvailable: chords.available || _hasCompositorShortcuts
            catalogLoading: chords.loading
            catalogError: _hasCompositorShortcuts ? "" : chords.error
            layoutsAvailable: !!map && map.layoutsAvailable
            decoration: ShellChrome.decorationComponent
            surfaceEffects: ShellEffects
            open: true
            onRetryRequested: {
                chords.retry();
                if (_compositorConnected)
                    CompositorLive.refreshBinds();
            }
            onCloseRequested: {
                if (_popoutHost && _popoutHost.open)
                    Popouts.close(Popouts.handleFor("cheatsheet"));
            }
            onReleased: {
                // Close only this surface, never a newer instance with the same id.
                if (_popoutHost && _popoutHost.open)
                    _popoutHost.dismiss();
            }
            Connections {
                target: sheet._popoutHost
                function onOpenChanged(): void {
                    if (!sheet._popoutHost.open)
                        sheet.open = false;
                }
            }
            ShortcutCatalog {
                id: chords
            }
        }
    }

    function show(screenName = ""): bool {
        // A locked desktop or another modal intentionally consumes the request.
        // Returning false here would open the daemon fallback over that modal.
        if (root.locked || Popouts.modalActive)
            return true;
        if (Popouts.isOpen("cheatsheet"))
            return true;
        const target = screenName ? BarRegistry.screenNamed(screenName) : null;
        if (screenName && !target)
            return false;
        return Popouts.open({
            "popoutId": "cheatsheet",
            "content": content,
            "targetScreen": target,
            "anchor": PhosphorPopout.Anchor.ScreenCenter,
            "exclusive": PhosphorPopout.ExclusiveMode.Modal,
            "keyboardFocus": true,
            "exclusiveKeyboard": true,
            "dismissOnFocusLoss": false,
            "props": screenName ? {
                "surface": root,
                "screenName": screenName
            } : {
                "surface": root
            }
        }) !== "";
    }
    function toggle(screenName = ""): bool {
        if (Popouts.isOpen("cheatsheet")) {
            root.hide();
            return true;
        }
        return root.show(screenName);
    }
    function hide(): void {
        Popouts.close(Popouts.handleFor("cheatsheet"));
    }
}
