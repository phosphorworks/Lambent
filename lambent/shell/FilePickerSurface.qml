// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Design as Design
import Phosphor.Ipc
import Phosphor.Popout

// Modal file picker host for org.freedesktop.impl.portal.FileChooser requests
// and direct lambentctl IPC commands. Mounts Design.FilePicker centered on
// screen through Popouts with Modal exclusivity.
Item {
    id: root

    property bool locked: false
    property string activeHandle: ""
    property bool _destroying: false

    Component.onCompleted: {
        if (FileChooserRegistry.active) {
            if (root.locked)
                FileChooserRegistry.abortAll();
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
        if (locked && FileChooserRegistry.active)
            FileChooserRegistry.abortAll();
    }

    Connections {
        target: Popouts

        function onPopoutClosed(popoutId: string, handle: string): void {
            if (popoutId !== "filepicker" || handle !== root.activeHandle)
                return;
            root.activeHandle = "";
            if (!root._destroying && FileChooserRegistry.active)
                FileChooserRegistry.abort();
        }
    }

    Connections {
        target: FileChooserRegistry

        function onActiveChanged(): void {
            if (root._destroying)
                return;
            if (FileChooserRegistry.active) {
                if (root.locked) {
                    FileChooserRegistry.abortAll();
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
        if (root._destroying || root.locked || !FileChooserRegistry.active || root.activeHandle !== "")
            return;
        const handle = Popouts.open({
            "popoutId": "filepicker",
            "content": pickerComponent,
            "anchor": PhosphorPopout.Anchor.ScreenCenter,
            "exclusive": PhosphorPopout.ExclusiveMode.Modal,
            "keyboardFocus": true,
            "exclusiveKeyboard": true,
            "dismissOnFocusLoss": false,
            "props": {
                "mode": FileChooserRegistry.mode,
                "title": FileChooserRegistry.title,
                "multiple": FileChooserRegistry.multiple,
                "activeFilterIndex": FileChooserRegistry.model.activeFilterIndex,
                "fileName": FileChooserRegistry.model.fileName
            }
        });
        if (handle === "") {
            if (FileChooserRegistry.active)
                FileChooserRegistry.abort();
            return;
        }
        root.activeHandle = handle;
    }

    Component {
        id: pickerComponent

        Design.FilePicker {
            currentPath: FileChooserRegistry.model.currentPath
            places: FileChooserRegistry.model.places
            breadcrumbs: FileChooserRegistry.model.breadcrumbs
            entries: FileChooserRegistry.model.entries
            filters: FileChooserRegistry.model.filters
            fileExists: FileChooserRegistry.model.fileExists
            choices: FileChooserRegistry.choices
            saveFiles: FileChooserRegistry.saveFiles
            conflictingFiles: FileChooserRegistry.model.conflictingSaveFiles

            Component.onCompleted: forceActiveFocus()

            onNavigateRequested: path => FileChooserRegistry.model.navigateTo(path)
            onFileSelected: paths => FileChooserRegistry.acceptFiles(paths)
            onSaveRequested: (name, replace) => FileChooserRegistry.acceptSave(name, replace)
            onSaveFilesRequested: (folderPath, replace) => FileChooserRegistry.acceptSaveFiles(folderPath, replace)
            onFolderSelected: path => FileChooserRegistry.acceptFolder(path)
            onNewFolderRequested: name => FileChooserRegistry.model.createFolder(name)
            onFilterChanged: index => FileChooserRegistry.model.activeFilterIndex = index
            onChoiceChanged: (id, value) => FileChooserRegistry.setChoiceValue(id, value)
            onEjectRequested: id => FileChooserRegistry.model.ejectDevice(id)
            onFileNameChanged: FileChooserRegistry.model.fileName = fileName
            onCancelled: FileChooserRegistry.cancel()
        }
    }

    IpcTarget {
        target: "filepicker"

        function open(path: string, title: string, multiple: bool): bool {
            if (root.locked)
                return false;
            return FileChooserRegistry.openInteractive("open", path || "", title || "", multiple === true, "");
        }

        function save(path: string, fileName: string, title: string): bool {
            if (root.locked)
                return false;
            return FileChooserRegistry.openInteractive("save", path || "", title || "", false, fileName || "");
        }

        function saveFiles(path: string, files: var, title: string): bool {
            if (root.locked)
                return false;
            const list = [];
            if (files && typeof files !== "string" && typeof files.length === "number") {
                for (let i = 0; i < files.length; ++i)
                    list.push(String(files[i]));
            }
            return FileChooserRegistry.openInteractiveSaveFiles(list, path || "", title || "");
        }

        function folder(path: string, title: string): bool {
            if (root.locked)
                return false;
            return FileChooserRegistry.openInteractive("folder", path || "", title || "", false, "");
        }

        function close(): void {
            FileChooserRegistry.cancel();
        }

        function status(): var {
            return FileChooserRegistry.status();
        }
    }
}
