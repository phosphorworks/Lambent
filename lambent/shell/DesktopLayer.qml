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

    // The renames that this layer waits for: the id of the action, and the names of the request.
    property var _renames: ({})

    readonly property string _identity: screen ? [screen.manufacturer, screen.model, screen.serialNumber].filter(part => part).join(" ") : ""

    function _space(edge: int): real {
        return panels.reduce((space, panel) => panel && panel.edge === edge && (panel.exclusiveZoneEnabled || panel.takesDesktopSpace === true) ? space + panel.thickness : space, inset);
    }

    function _tellGrid(): void {
        DesktopGrids.setGrid(layer, _identity, monitor, columns, rows, isPrimary);
    }

    function _waitForRename(id: real, name: var, newName: string): void {
        _renames[id] = {
            "name": name,
            "newName": newName
        };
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

    onFolderRequested: DesktopFiles.makeFolder()
    onOpenRequested: names => DesktopFileOpener.open(names)
    onRenameRequested: (name, newName) => {
        const fileId = selection.valuesOf([name], "fileId")[0] ?? "";
        _waitForRename(DesktopFileActions.rename(name, fileId, newName), name, newName);
    }
    onRenameAllRequested: (names, fileIds, newName) => _waitForRename(DesktopFileActions.renameAll(names, fileIds, newName), names[0], newName)

    Connections {
        target: DesktopFileActions

        function onFinished(result: var): void {
            const rename = layer._renames[result.id];
            if (!rename)
                return;
            delete layer._renames[result.id];
            // For several files, an error in the field means that no file has a new name.
            layer.finishRename(rename.name, rename.newName, result.fileNames.length > 0 ? "" : layer._fieldError(result));
        }
    }
}
