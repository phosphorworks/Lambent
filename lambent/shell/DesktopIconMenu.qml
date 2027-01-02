// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Desktop

// The menu of the selected icons on one monitor, and the keys for its entries that the icons do not have themselves.
// It fills `view`. What the icons ask too goes through the signals of `view`, so each action has one place.
Item {
    id: root

    required property DesktopIcons view
    // The keys work while the wallpaper of this monitor has the keyboard.
    property bool hasKeyboard: false
    readonly property alias shown: menu.shown

    // A key must not change files that the user does not see.
    readonly property bool _seesIcons: view.iconsShown && view.problem === DesktopIcons.NoProblem
    readonly property bool _hasKeys: hasKeyboard && !menu.shown && !view.isRenaming && _seesIcons

    // Where the menu opens when the actions of its app link are there.
    property point _position: Qt.point(0, 0)

    on_SeesIconsChanged: if (!_seesIcons)
        close()

    // `position` is in `view`. The menu of an app link waits a moment for the actions of the app, because rows that
    // come later would move the ones below the pointer.
    function open(position: point): void {
        close();
        _position = position;
        const isOne = DesktopSelection.count === 1;
        const isLooking = isOne ? DesktopEntryApps.look(DesktopSelection.names[0]) : DesktopEntryApps.look();
        if (isLooking && DesktopSelection.values("kind")[0] === IconKind.AppLink)
            opening.start();
        else
            _show();
    }

    function close(): void {
        opening.stop();
        menu.close();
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

    IconMenu {
        id: menu

        objectName: "iconMenu"
        anchors.fill: parent
        apps: DesktopEntryApps.apps
        canPin: DesktopEntryApps.appId !== ""

        onOpenRequested: root.view.openRequested(DesktopSelection.names)
        onOpenWithRequested: appId => DesktopFileOpener.open(DesktopSelection.names, appId)
        onAppActionRequested: actionId => DesktopFileOpener.startAction(DesktopSelection.names[0], actionId)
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
        onDuplicateRequested: root._duplicate()
        onArchiveRequested: DesktopFileTasks.pack(root._files(), root._fileIds(), root.view.monitor)
        onRenameRequested: root.view.renameSelected()
        onTrashRequested: root._remove()
        onRemoveRequested: root._remove()
    }

    // The files of an open menu can go away.
    Connections {
        target: DesktopSelection

        function onChanged(): void {
            if (DesktopSelection.count === 0)
                root.close();
        }
    }
    Connections {
        target: DesktopEntryApps

        function onReady(): void {
            if (opening.running)
                root._show();
        }
    }
    Timer {
        id: opening

        interval: 200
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
}
