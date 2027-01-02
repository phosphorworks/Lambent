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

    on_SeesIconsChanged: if (!_seesIcons)
        menu.close()

    // `position` is in `view`.
    function open(position: point): void {
        menu.openFor(DesktopSelection, position);
    }

    function close(): void {
        menu.close();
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

        onOpenRequested: root.view.openRequested(DesktopSelection.names)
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
                menu.close();
        }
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
}
