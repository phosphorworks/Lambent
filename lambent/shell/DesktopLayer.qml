// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Desktop
import Phosphor.Service.Files
import Phosphor.Shell

// The icons of one monitor, on its wallpaper. The files, the places and the actions belong to the process, and this
// layer shows them and passes on what the user asks.
DesktopIcons {
    id: layer

    // The QScreen of the wallpaper below. It is null when the monitor went away.
    required property var screen
    property bool isPrimary: false
    // The bar and the dock of this monitor, which are panel windows. The icons leave their space free.
    property var panels: []

    // The session is locked or the overview shows, so no menu can stay.
    property bool isCovered: false

    // A name field is open on a monitor. The selection belongs to all of them, so no key may change its files then.
    property bool isNaming: isRenaming

    // The new file that gets the field of a rename when its icon comes. Undefined when there is none.
    property var _madeName
    // The renames that this layer waits for: the id of the action, and the names of the request.
    property var _renames: ({})

    signal wallpaperRequested

    // The wallpaper of this monitor has the keyboard.
    readonly property bool hasKeyboard: Window.active

    readonly property string _identity: screen ? [screen.manufacturer, screen.model, screen.serialNumber].filter(part => part).join(" ") : ""

    function _space(edge: int): real {
        return panels.reduce((space, panel) => panel && panel.edge === edge && (panel.exclusiveZoneEnabled || panel.takesDesktopSpace === true) ? space + panel.thickness : space, inset);
    }

    function _tellGrid(): void {
        DesktopGrids.setGrid(layer, _identity, monitor, columns, rows, isPrimary);
    }

    // When this layer goes before the end, the card of the tasks tells what failed.
    function _waitForRename(id: real, names: var, newName: string): void {
        _renames[id] = {
            "names": names,
            "newName": newName
        };
        DesktopFileTasks.waitForRename(id, names, layer);
    }

    // The icon can come a moment after the file. A name that the user types in a field is not lost.
    function _nameNewFile(): void {
        if (_madeName !== undefined && (isRenaming || startRename(_madeName)))
            _madeName = undefined;
    }

    // The field shows only what the user can correct in it.
    function _fieldError(result: var): string {
        if (result.error === Files.Exists)
            return nameTakenText;
        return result.error === Files.InvalidName ? qsTr("The disk does not accept the name") : "";
    }

    places: DesktopIconPlaces
    selection: DesktopSelection
    monitor: screen ? screen.name : ""
    iconSize: DesktopSettings.iconSize
    previews: DesktopSettings.previews
    cutNames: DesktopClipboard.files.cutNames
    cutIds: DesktopClipboard.files.cutIds
    iconsShown: DesktopSettings.iconsShown && DesktopFiles.state !== Files.HomeFolder
    problem: {
        switch (DesktopFiles.state) {
        case Files.Missing:
            return DesktopIcons.Missing;
        case Files.NotAFolder:
            return DesktopIcons.NotAFolder;
        case Files.Unreadable:
            return DesktopIcons.Unreadable;
        }
        return DesktopIcons.NoProblem;
    }
    topInset: _space(PanelWindow.Top)
    bottomInset: _space(PanelWindow.Bottom)
    leftInset: _space(PanelWindow.Left)
    rightInset: _space(PanelWindow.Right)

    onColumnsChanged: _tellGrid()
    onRowsChanged: _tellGrid()
    onMonitorChanged: _tellGrid()
    onIsPrimaryChanged: _tellGrid()
    Component.onCompleted: _tellGrid()

    acceptsFiles: true
    sameDiskFolders: DesktopDrops.sameDisk.names
    fileListOf: names => DesktopDrops.fileListOf(names)
    fileShare: DesktopDrops.share
    onCopyHereRequested: (names, column, row) => DesktopDrops.copyHere(names, monitor, column, row)
    onCopyIntoRequested: (names, folder, folderId) => DesktopDrops.copyInto(names, folder, folderId, monitor)
    onMoveIntoRequested: (names, fileIds, folder, folderId) => DesktopDrops.moveInto(names, fileIds, folder, folderId, monitor)
    onFilesDropped: (paths, isMove, column, row) => DesktopDrops.takeFiles(paths, isMove, monitor, column, row)
    onFilesDroppedInto: (paths, isMove, folder, folderId) => DesktopDrops.takeFilesInto(paths, isMove, folder, folderId, monitor)
    onDragListRead: (id, list) => {
        const files = DesktopDrops.readList(list);
        if (files.reason !== undefined)
            refuseDragList(id, files.reason);
        else
            setDragList(id, files.paths, files.label, files.refusedFolders);
    }

    onFolderRequested: DesktopFiles.makeFolder()
    onOpenRequested: names => DesktopFileOpener.open(names, "", monitor)
    onRenameRequested: (name, newName) => {
        const fileId = selection.valuesOf([name], "fileId")[0] ?? "";
        _waitForRename(DesktopFileActions.rename(name, fileId, newName), [name], newName);
    }
    onRenameAllRequested: (names, fileIds, newName) => _waitForRename(DesktopFileActions.renameAll(names, fileIds, newName), names, newName)
    onCutRequested: (names, fileIds) => DesktopClipboard.files.cut(names, fileIds)
    onCopyRequested: names => DesktopClipboard.files.copy(names)
    onPasteRequested: DesktopClipboard.paste(monitor)
    onTrashRequested: (names, fileIds) => DesktopFileTasks.moveToTrash(names, fileIds, monitor)
    onRemoveRequested: (names, fileIds) => DesktopFileTasks.moveToTrash(names, fileIds, monitor)
    onMenuRequested: (position, onIcons) => {
        if (isCovered)
            return;
        // A field for a name would change the selection and take the keyboard from the menu.
        DesktopNewFiles.dropNameWishes();
        if (onIcons) {
            menus.close();
            iconMenu.open(position);
        } else {
            iconMenu.close();
            menus.open(position);
        }
    }
    onIsCoveredChanged: {
        if (isCovered) {
            menus.close();
            iconMenu.close();
        }
    }

    DesktopMenus {
        id: menus

        anchors.fill: parent
        view: layer
        hasKeyboard: layer.hasKeyboard && !layer.isNaming && !iconMenu.shown
        onWallpaperRequested: layer.wallpaperRequested()
    }

    DesktopIconMenu {
        id: iconMenu

        anchors.fill: parent
        view: layer
        hasKeyboard: layer.hasKeyboard && !layer.isNaming && !menus.shown
    }

    // An icon that does not come, for example because no cell is free, gets no field later.
    Timer {
        id: madeEnd

        interval: 5000
        onTriggered: layer._madeName = undefined
    }

    Connections {
        target: DesktopNewFiles

        function onMade(name: var, monitor: string): void {
            if (monitor !== layer.monitor)
                return;
            layer._madeName = name;
            madeEnd.restart();
            layer._nameNewFile();
        }
        function onNameWishesDropped(): void {
            layer._madeName = undefined;
        }
    }

    Connections {
        target: DesktopIconPlaces

        function onIconsChanged(): void {
            layer._nameNewFile();
        }
    }

    Connections {
        target: DesktopFileActions

        function onFinished(result: var): void {
            const rename = layer._renames[result.id];
            if (!rename)
                return;
            delete layer._renames[result.id];
            // For several files, an error in the field means that no file has a new name.
            const error = result.fileNames.length > 0 ? "" : layer._fieldError(result);
            // The card tells each error that the field does not show.
            if (!layer.finishRename(rename.names[0], rename.newName, error) || error === "")
                DesktopFileTasks.showRename(rename.names, result);
        }
    }
}
