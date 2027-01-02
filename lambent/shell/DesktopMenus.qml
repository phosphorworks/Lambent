// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Desktop
import Phosphor.Service.Files

// The menu of the desktop of one monitor, and the keys for two of its entries. It fills `view`.
Item {
    id: root

    required property DesktopIcons view
    // The keys work while the wallpaper of this monitor has the keyboard and no name field is open.
    property bool hasKeyboard: false
    readonly property alias shown: menu.shown

    readonly property bool _isHomeFolder: DesktopFiles.state === Files.HomeFolder
    // In the order of DesktopSettings::SortKey. The menu has one value more, for no order.
    readonly property list<int> _sortKeys: [DesktopMenu.Name, DesktopMenu.Type, DesktopMenu.Size, DesktopMenu.Date]
    // The icons have the order of the settings. No signal tells a change, so it counts from when the menu opened.
    property bool _isSorted: false
    // Where the user opened the menu. New files go there.
    property point _cell: Qt.point(0, 0)

    signal wallpaperRequested

    // `position` is in `view`.
    function open(position: point): void {
        const cellAt = (space, size, count) => Math.max(0, Math.min(Math.floor(space / size), count - 1));
        _cell = Qt.point(cellAt(position.x - view.leftInset, view.cellWidth, view.columns), cellAt(position.y - view.topInset, view.cellHeight, view.rows));
        _isSorted = DesktopIconPlaces.isSorted();
        menu.open(position);
    }

    function close(): void {
        menu.close();
    }

    // The order of the files is new, so the icons go to their places in it. While they arrange automatically, they do
    // that on their own. A setting that could not be saved did not change, and then the icons keep their places.
    function _sort(isSaved: bool): void {
        if (!isSaved)
            return;
        DesktopIconPlaces.sortOnce();
        _isSorted = DesktopIconPlaces.isSorted();
    }

    DesktopMenu {
        id: menu

        objectName: "desktopMenu"
        anchors.fill: parent
        canPaste: DesktopClipboard.files.canPaste
        undo: DesktopFileTasks.undoKind
        templates: DesktopNewFiles.templates
        hasDisplays: SettingsPages.available
        hasAppearance: SettingsPages.available
        isHomeFolder: root._isHomeFolder
        iconSize: DesktopSettings.iconSize
        arrangeAutomatically: DesktopSettings.arrangeAutomatically
        alignToGrid: DesktopSettings.alignToGrid
        lockPlaces: DesktopSettings.lockPlaces
        previews: DesktopSettings.previews
        trashShown: DesktopSettings.trashShown
        iconsShown: DesktopSettings.iconsShown
        sortKey: root._isSorted ? root._sortKeys[DesktopSettings.sortKey] : DesktopMenu.NoSort
        reverseOrder: DesktopSettings.reverseOrder
        foldersFirst: DesktopSettings.foldersFirst

        onNewFolderRequested: DesktopNewFiles.makeFolder(root.view.monitor, root._cell)
        onNewTextFileRequested: DesktopNewFiles.makeTextFile(root.view.monitor, root._cell)
        onTemplateRequested: index => DesktopNewFiles.makeFromTemplate(index, root.view.monitor, root._cell)
        onNewAppLinkRequested: DesktopNewLinks.askForApp(root.view.monitor, root._cell)
        onNewLocationLinkRequested: DesktopNewLinks.askForLocation(root.view.monitor, root._cell)
        onPasteRequested: DesktopClipboard.paste(root.view.monitor)
        onUndoRequested: DesktopFileActions.undo()
        onSelectAllRequested: {
            // A key must not open or cut files that the user does not see.
            if (root.view.iconsShown && root.view.problem === DesktopIcons.NoProblem)
                DesktopSelection.selectAll();
        }
        onFilesRequested: DesktopFileOpener.openFolder()
        onTerminalRequested: DesktopFileOpener.openTerminal()
        onWallpaperRequested: root.wallpaperRequested()
        onDisplaysRequested: SettingsPages.openDisplays()
        onAppearanceRequested: SettingsPages.openAppearance()

        onIconSizeRequested: size => DesktopSettings.iconSize = size
        onArrangeAutomaticallyRequested: on => DesktopSettings.arrangeAutomatically = on
        onAlignToGridRequested: on => DesktopSettings.alignToGrid = on
        onLockPlacesRequested: on => DesktopSettings.lockPlaces = on
        onCleanUpRequested: DesktopIconPlaces.cleanUp()
        onPreviewsRequested: on => DesktopSettings.previews = on
        onTrashShownRequested: on => DesktopSettings.trashShown = on
        onIconsShownRequested: on => DesktopSettings.iconsShown = on

        onSortRequested: key => {
            const index = root._sortKeys.indexOf(key);
            DesktopSettings.sortKey = index;
            root._sort(DesktopSettings.sortKey === index);
        }
        onReverseOrderRequested: on => {
            DesktopSettings.reverseOrder = on;
            root._sort(DesktopSettings.reverseOrder === on);
        }
        onFoldersFirstRequested: on => {
            DesktopSettings.foldersFirst = on;
            root._sort(DesktopSettings.foldersFirst === on);
        }
    }

    // The field of a rename has an undo of its own. An open menu gets its keys only after the shortcuts of this window.
    Shortcut {
        autoRepeat: false
        enabled: root.hasKeyboard && !menu.shown && !root._isHomeFolder && DesktopFileActions.canUndo
        sequence: "Ctrl+Z"
        onActivated: DesktopFileActions.undo()
    }
    Shortcut {
        autoRepeat: false
        enabled: root.hasKeyboard && !menu.shown && !root._isHomeFolder
        sequence: "Ctrl+Shift+N"
        onActivated: DesktopNewFiles.makeFolder(root.view.monitor, Qt.point(0, 0))
    }
}
