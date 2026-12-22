// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Ipc
import Phosphor.Popout

// Modal configuration host for org.freedesktop.impl.portal.GlobalShortcuts v2
// ConfigureShortcuts requests. Mounts GlobalShortcutsDialog centered on screen
// through Popouts with Modal exclusivity.
Item {
    id: root

    property bool locked: false
    property string activeHandle: ""
    property bool _destroying: false

    Component.onCompleted: {
        if (GlobalShortcutsRegistry.configureOpen) {
            if (root.locked)
                GlobalShortcutsRegistry.cancelConfigure();
            else
                Qt.callLater(root._openModal);
        }
    }

    Component.onDestruction: {
        root._destroying = true;
        if (root.activeHandle !== "") {
            const handle = root.activeHandle;
            root.activeHandle = "";
            Popouts.close(handle);
        }
    }

    onLockedChanged: {
        if (locked && GlobalShortcutsRegistry.configureOpen)
            GlobalShortcutsRegistry.cancelConfigure();
    }

    Connections {
        target: Popouts

        function onPopoutClosed(popoutId: string, handle: string): void {
            if (popoutId !== "globalshortcuts" || handle !== root.activeHandle)
                return;
            root.activeHandle = "";
            if (!root._destroying && GlobalShortcutsRegistry.configureOpen)
                GlobalShortcutsRegistry.cancelConfigure();
        }
    }

    Connections {
        target: GlobalShortcutsRegistry

        function onConfigureStateChanged(): void {
            if (root._destroying)
                return;
            if (GlobalShortcutsRegistry.configureOpen) {
                if (root.locked) {
                    GlobalShortcutsRegistry.cancelConfigure();
                    return;
                }
                Qt.callLater(root._openModal);
            } else if (root.activeHandle !== "") {
                const handle = root.activeHandle;
                root.activeHandle = "";
                Popouts.close(handle);
            }
        }
    }

    function _openModal(): void {
        if (root._destroying || root.locked || !GlobalShortcutsRegistry.configureOpen || root.activeHandle !== "")
            return;
        const handle = Popouts.open({
            "popoutId": "globalshortcuts",
            "content": dialogComponent,
            "anchor": PhosphorPopout.Anchor.ScreenCenter,
            "exclusive": PhosphorPopout.ExclusiveMode.Modal,
            "keyboardFocus": true,
            "exclusiveKeyboard": true,
            "dismissOnFocusLoss": false,
            "props": {
                "_sessionHandle": GlobalShortcutsRegistry.configureSessionHandle
            }
        });
        if (handle === "") {
            if (GlobalShortcutsRegistry.configureOpen)
                GlobalShortcutsRegistry.cancelConfigure();
            return;
        }
        root.activeHandle = handle;
    }

    Component {
        id: dialogComponent

        GlobalShortcutsDialog {
            id: dialog

            // Latched via Popouts.open props so the dialog freezes its displayed
            // content while the modal popout fades out on close.
            property string _sessionHandle: ""

            function _isLive(): bool {
                return GlobalShortcutsRegistry.configureOpen && dialog._sessionHandle !== "" && GlobalShortcutsRegistry.configureSessionHandle === dialog._sessionHandle;
            }

            function _syncState(): void {
                if (!dialog._isLive())
                    return;
                dialog.appId = GlobalShortcutsRegistry.configureAppId;
                dialog.saving = GlobalShortcutsRegistry.configureSaving;
            }

            function _syncShortcuts(): void {
                if (!dialog._isLive())
                    return;
                dialog.shortcuts = GlobalShortcutsRegistry.configureShortcuts;
                dialog.hasConflicts = GlobalShortcutsRegistry.configureHasConflicts;
            }

            function _syncError(): void {
                if (!dialog._isLive())
                    return;
                dialog.errorText = GlobalShortcutsRegistry.configureError;
            }

            isModifierKeyFn: key => GlobalShortcutsRegistry.isModifierKey(key)
            captureKeyFn: (shortcutId, key, modifiers) => GlobalShortcutsRegistry.captureConfigureShortcutKey(shortcutId, key, modifiers)

            Component.onCompleted: {
                if (dialog._sessionHandle === "")
                    dialog._sessionHandle = GlobalShortcutsRegistry.configureSessionHandle;
                dialog._syncState();
                dialog._syncShortcuts();
                dialog._syncError();
                dialog.forceActiveFocus();
            }

            Connections {
                target: GlobalShortcutsRegistry

                function onConfigureStateChanged(): void {
                    dialog._syncState();
                }

                function onConfigureShortcutsChanged(): void {
                    dialog._syncShortcuts();
                }

                function onConfigureErrorChanged(): void {
                    dialog._syncError();
                }

                function onConfigureFocusRequested(): void {
                    if (dialog._isLive())
                        dialog.forceActiveFocus();
                }
            }

            onClearShortcutRequested: shortcutId => GlobalShortcutsRegistry.setConfigureShortcutTrigger(shortcutId, "")
            onResetShortcutRequested: shortcutId => GlobalShortcutsRegistry.resetConfigureShortcut(shortcutId)
            onSaveRequested: GlobalShortcutsRegistry.commitConfigure()
            onCancelled: GlobalShortcutsRegistry.cancelConfigure()
        }
    }

    IpcTarget {
        target: "globalshortcuts"

        function status(): var {
            return GlobalShortcutsRegistry.status();
        }

        function shortcuts(): var {
            return GlobalShortcutsRegistry.configureShortcuts;
        }

        function setTrigger(id: string, trigger: string): bool {
            if (root.locked)
                return false;
            return GlobalShortcutsRegistry.setConfigureShortcutTrigger(id, trigger);
        }

        function save(): bool {
            if (root.locked)
                return false;
            return GlobalShortcutsRegistry.commitConfigure();
        }

        function cancel(): void {
            GlobalShortcutsRegistry.cancelConfigure();
        }
    }
}
