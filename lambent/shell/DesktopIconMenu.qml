// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Desktop

// The menu of the selected icons on one monitor, and the keys for its entries that the icons do not have themselves.
// It fills `view`. What the icons ask too goes through the signals of `view`, so each action has one place.
Item {
    id: root

    required property DesktopIcons view
    // The keys work while the wallpaper of this monitor has the keyboard and no name field is open.
    property bool hasKeyboard: false
    readonly property alias shown: menu.shown
    // How long the menu waits for the apps or the actions of its icon, in ms. Rows that come later would move the
    // ones below the pointer. After this time, apps can still come into "Open with".
    property int waitLimit: 200

    // A key must not change files that the user does not see.
    readonly property bool _seesIcons: view.iconsShown && view.problem === DesktopIcons.NoProblem
    readonly property bool _hasKeys: hasKeyboard && !menu.shown && _seesIcons

    // Where the menu opens when the apps of its icon are there, and the icons that it is for.
    property point _position: Qt.point(0, 0)
    property var _names: []

    on_SeesIconsChanged: if (!_seesIcons)
        close()

    // `position` is in `view`.
    function open(position: point): void {
        close();
        _position = position;
        _names = Array.from(DesktopSelection.names);
        const isOne = DesktopSelection.count === 1;
        const isLooking = isOne ? DesktopEntryApps.look(DesktopSelection.names[0]) : DesktopEntryApps.look();
        if (isLooking)
            opening.start();
        else
            _show();
    }

    function close(): void {
        opening.stop();
        menu.close();
    }

    function _hasItsIcons(): bool {
        const names = DesktopSelection.names;
        return names.length === _names.length && _names.every((name, index) => DesktopSelection.isSameName(name, names[index]));
    }

    function _show(): void {
        opening.stop();
        menu.appActions = DesktopEntryApps.actions;
        menu.pinned = DesktopEntryApps.appId !== "" && LauncherCatalog.isPinned(DesktopEntryApps.appId);
        menu.openFor(DesktopSelection, _position);
    }

    function _fileIds(): list<string> {
        return DesktopSelection.values("fileId").map(id => id ?? "");
    }

    // The selected icons, when all of them are files. As in the menu, the trash and the link of an app have none.
    function _files(): list<var> {
        const kinds = DesktopSelection.values("kind");
        return kinds.includes(IconKind.Trash) || kinds.includes(IconKind.AppLink) ? [] : DesktopSelection.names;
    }

    function _duplicate(): void {
        DesktopFileTasks.duplicate(_files(), view.monitor);
    }

    // The link of an app goes to the trash too, and the app stays installed.
    function _remove(): void {
        const kinds = DesktopSelection.values("kind");
        if (kinds.length === 0 || kinds.includes(IconKind.Trash))
            return;
        if (kinds.every(kind => kind === IconKind.AppLink))
            view.removeRequested(DesktopSelection.names, _fileIds());
        else
            view.trashRequested(DesktopSelection.names, _fileIds());
    }

    function _showProperties(): void {
        DesktopProperties.show(DesktopSelection.names, view.monitor);
    }

    IconMenu {
        id: menu

        objectName: "iconMenu"
        anchors.fill: parent
        apps: DesktopEntryApps.apps
        canPin: DesktopEntryApps.appId !== ""
        canPaste: DesktopClipboard.files.canPaste
        trashIsEmpty: DesktopTrash.isEmpty

        onOpenRequested: root.view.openRequested(DesktopSelection.names)
        onOpenWithRequested: appId => DesktopFileOpener.open(DesktopSelection.names, appId, root.view.monitor)
        onOtherAppRequested: DesktopAppChoice.ask(DesktopSelection.names[0], root.view.monitor)
        onAppActionRequested: actionId => DesktopFileOpener.startAction(DesktopSelection.names[0], actionId, root.view.monitor)
        onTerminalRequested: DesktopFileOpener.openTerminal(DesktopSelection.names[0])
        onShowInFilesRequested: DesktopFileOpener.showInFolder(DesktopSelection.names[0])
        onShowOriginalRequested: DesktopFileOpener.showOriginal(DesktopSelection.names[0])
        onWallpaperRequested: DesktopWallpaper.set(DesktopSelection.names[0], root.view.monitor)
        onPinRequested: on => {
            if (LauncherCatalog.isPinned(DesktopEntryApps.appId) !== on)
                LauncherCatalog.togglePinned(DesktopEntryApps.appId);
        }
        onCopyPathRequested: DesktopClipboard.copyPaths(root._files())
        onCutRequested: root.view.cutRequested(DesktopSelection.names, root._fileIds())
        onCopyRequested: root.view.copyRequested(DesktopSelection.names)
        onPasteRequested: DesktopClipboard.pasteInto(DesktopSelection.names[0], root._fileIds()[0], root.view.monitor)
        onLaunchingRequested: on => {
            if (on)
                DesktopApprovals.ask(DesktopSelection.names[0], "", root.view.monitor);
            else
                DesktopApprovals.disallow(DesktopSelection.names[0]);
        }
        onDuplicateRequested: root._duplicate()
        onLinkRequested: DesktopFileTasks.makeLink(DesktopSelection.names[0])
        onArchiveRequested: DesktopFileTasks.pack(root._files(), root._fileIds(), root.view.monitor)
        onNewFolderRequested: DesktopDrops.moveToNewFolder(root._files(), root._fileIds(), root.view.monitor)
        onRenameRequested: root.view.renameSelected()
        onTrashRequested: root._remove()
        onRemoveRequested: root._remove()
        onEmptyTrashRequested: DesktopTrash.askToEmpty(root.view.monitor)
        onPropertiesRequested: root._showProperties()
    }

    // Each entry works on the selection, so the menu is only for the icons that it opened for. They can go away, and
    // the user or a new file can select others.
    Connections {
        target: DesktopSelection

        function onChanged(): void {
            if ((menu.shown || opening.running) && !root._hasItsIcons())
                root.close();
        }
        function onRenameStarted(): void {
            root.close();
        }
    }
    Connections {
        target: DesktopEntryApps

        // The menu of another monitor can look for the same icons.
        function onLooking(): void {
            root.close();
        }
        function onReady(): void {
            if (opening.running)
                root._show();
        }
    }
    Timer {
        id: opening

        interval: root.waitLimit
        onTriggered: root._show()
    }

    Shortcut {
        autoRepeat: false
        enabled: root._hasKeys
        sequence: "Delete"
        onActivated: root._remove()
    }
    Shortcut {
        autoRepeat: false
        enabled: root._hasKeys
        sequence: "Ctrl+D"
        onActivated: root._duplicate()
    }
    Shortcut {
        autoRepeat: false
        enabled: root._hasKeys
        sequence: "Ctrl+Shift+C"
        onActivated: DesktopClipboard.copyPaths(root._files())
    }
    Shortcut {
        autoRepeat: false
        enabled: root._hasKeys
        sequences: ["Alt+Return", "Alt+Enter"]
        onActivated: root._showProperties()
    }
}
