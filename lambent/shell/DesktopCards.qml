// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Window
import Phosphor.Design as Design
import Phosphor.Desktop
import Phosphor.Service.Files
import Phosphor.Shell
import Phosphor.Theme

// The cards of the desktop above the windows: the file tasks at the place of the notifications of the primary monitor,
// and the questions, in the middle of the monitor on which the user started the action. One question shows at a time. A
// dialog comes before the question about a name that is taken, because the user can type in it just then. The
// properties ask nothing, so they come last.
Item {
    id: root

    property bool locked: false
    // The bars, whose drawers and notifications stay free.
    property var bars: []
    // The DesktopLayer of each monitor.
    property var layers: []
    property var surfaceEffects: ShellEffects

    function _hasMonitor(name: string): bool {
        return panels.count > 0 && Array.from(Application.screens).some(screen => screen.name === name);
    }

    // The question came while the user worked on the desktop, so it gets the keyboard at once. In another window, the
    // user can type, and the question gets the keyboard with a click.
    property bool _takesKeyboard: false
    // The next question of the same action mostly comes a moment after an answer. Until then, the surface of this
    // monitor stays. Else the window below would get the keyboard, and then the Return for that question. The wait has a
    // limit, because a large file can come first, and a surface that shows nothing must not hold the keyboard.
    property string _waitsOn: ""
    // What shows, and where: `what` is "dialog", "name" for the question about a name, or "" for nothing. With nothing,
    // `monitor` is the one that waits for the next question. The surfaces read only this value, so no surface goes for a
    // moment while one question follows another.
    property var _shown: ({
            "what": "",
            "number": 0,
            "monitor": ""
        })

    function _follow(): void {
        const asksName = DesktopFileTasks.conflict !== null;
        const hasDialog = DesktopDialogs.number !== 0;
        const isQuestion = hasDialog && DesktopDialogs.kind !== "Properties";
        if (isQuestion || asksName) {
            next.stop();
            _waitsOn = "";
        }
        // The file picker is a surface of its own with the keyboard, so each question waits for its end.
        const what = FileChooserRegistry.active ? "" : isQuestion ? "dialog" : asksName ? "name" : hasDialog && _waitsOn === "" ? "dialog" : "";
        const had = _shown.what !== "" || _shown.monitor !== "";
        // Also when an older question shows with no keyboard: the user started the new one on the desktop.
        if (what !== "" && layers.some(layer => layer.hasKeyboard))
            _takesKeyboard = true;
        else if (!had)
            _takesKeyboard = what !== "" && (answered.running || _gaveKeyboard);
        _shown = {
            "what": what,
            "number": what === "dialog" ? DesktopDialogs.number : 0,
            "monitor": what === "dialog" ? DesktopDialogs.monitor : what === "name" ? DesktopFileTasks.conflictMonitor : _waitsOn
        };
        if (what === "" && _waitsOn === "")
            _takesKeyboard = false;
    }

    // The dialog whose folder the user selects.
    property real _picksFor: 0
    // A question had the keyboard when the file picker came.
    property bool _gaveKeyboard: false
    // The surface of the question has the keyboard, also after a click.
    property bool _questionIsActive: false

    function _pickFolder(): void {
        if (FileChooserRegistry.active)
            return;
        _picksFor = DesktopDialogs.number;
        _gaveKeyboard = true;
        if (!FileChooserRegistry.openInteractive("folder", "", qsTr("Select a folder"))) {
            _picksFor = 0;
            _gaveKeyboard = false;
        }
    }

    // Another app can take the picker at once, so this looks at it after the signals.
    function _followPicker(): void {
        if (!FileChooserRegistry.active) {
            if (_gaveKeyboard)
                answered.restart();
            _gaveKeyboard = false;
        }
        _follow();
    }

    // `hasKeyboard`: the surface of the answer has it, also after a click.
    function _noteAnswer(hasKeyboard: bool): void {
        if (_takesKeyboard || hasKeyboard)
            answered.restart();
    }

    function _answer(monitor: string, number: real, choice: int, forAll: bool): void {
        if (!forAll && DesktopFileTasks.conflict?.others > 0) {
            _waitsOn = monitor;
            next.restart();
        }
        DesktopFileTasks.answer(number, choice, forAll);
    }

    Component.onCompleted: _follow()

    Connections {
        target: DesktopFileTasks

        function onConflictChanged(): void {
            root._follow();
        }
    }
    Connections {
        target: DesktopDialogs

        function onAsked(): void {
            root._follow();
        }
        function onNumberChanged(): void {
            root._follow();
        }
    }

    Connections {
        target: FileChooserRegistry

        function onOutcomeChanged(): void {
            const number = root._picksFor;
            root._picksFor = 0;
            if (number !== 0 && DesktopDialogs.number === number && FileChooserRegistry.lastOutcome === "accepted")
                DesktopNewLinks.keepTexts(number, DesktopDialogs.values.name ?? "", FileChooserRegistry.lastResultPaths[0] ?? "");
        }
        function onActiveChanged(): void {
            if (FileChooserRegistry.active) {
                root._gaveKeyboard = root._gaveKeyboard || root._takesKeyboard || root._questionIsActive;
                root._follow();
            } else {
                root._picksFor = 0;
                Qt.callLater(root._followPicker);
            }
        }
    }

    Timer {
        id: next

        interval: 1000
        onTriggered: {
            root._waitsOn = "";
            root._follow();
        }
    }

    // An answer can give another question after a look at the disk. The window below has the keyboard by then, and the
    // desktop does not get it back.
    Timer {
        id: answered

        interval: 1000
    }

    PerScreenPanels {
        id: panels

        model: PhosphorShell.screens

        delegate: PanelWindow {
            id: surface

            objectName: "desktopCards"

            readonly property string monitor: screen ? screen.name : ""
            readonly property bool isPrimary: Boolean(modelData && modelData.isPrimary)
            readonly property bool showsTasks: !root.locked && isPrimary && DesktopFileTasks.tasks.length > 0
            readonly property bool asks: _holdsQuestion && root._shown.what !== ""
            readonly property bool _isActive: asks && Window.active
            on_IsActiveChanged: root._questionIsActive = _isActive
            // A monitor can go away while its question has the keyboard.
            Component.onDestruction: if (_isActive)
                root._questionIsActive = false
            readonly property bool _holdsQuestion: {
                if (root.locked)
                    return false;
                const wanted = root._shown.monitor;
                if (root._shown.what === "")
                    return wanted !== "" && wanted === monitor;
                return root._hasMonitor(wanted) ? wanted === monitor : isPrimary;
            }

            readonly property var _bar: root.bars.find(bar => bar.screen === screen) ?? null
            readonly property real _barSpace: _bar ? _bar.thickness : 0
            readonly property rect _tasksRect: showsTasks ? Qt.rect(tasks.x, tasks.y, tasks.width, tasks.height) : Qt.rect(0, 0, 0, 0)
            readonly property Item _question: root._shown.what === "dialog" ? dialog : question
            readonly property rect _questionRect: asks ? Qt.rect(_question.x, _question.y, _question.width, _question.height) : Qt.rect(0, 0, 0, 0)
            readonly property bool _isBlurred: mapped && Appearance.settings.material !== "solid"

            // The card stays beside an open drawer, which can be a notification.
            function _tasksX(): real {
                const right = width - tasks.width - Design.Metrics.space16;
                const drawer = _bar ? _bar.drawerRect : Qt.rect(0, 0, 0, 0);
                const isBelow = drawer.width > 0 && drawer.x < right + tasks.width && right < drawer.x + drawer.width;
                return isBelow ? Math.max(Design.Metrics.space16, drawer.x - tasks.width - Design.Metrics.space16) : right;
            }

            function _applyBlur(): void {
                if (!root.surfaceEffects || !Window.window)
                    return;
                const none = Qt.rect(0, 0, 0, 0);
                root.surfaceEffects.setBlurBehind(surface, _isBlurred ? _tasksRect : none, _isBlurred ? _questionRect : none, Design.Metrics.radiusSurface);
            }

            function _answer(number: real, choice: int, forAll: bool): void {
                root._noteAnswer(Window.active);
                root._answer(monitor, number, choice, forAll);
            }

            function _focusQuestion(): void {
                if (!asks)
                    return;
                if (root._shown.what === "dialog")
                    dialog.focusCard();
                else
                    question.forceActiveFocus();
            }

            // A full-screen surface holds its buffers for as long as it is mapped.
            mapped: showsTasks || _holdsQuestion
            edge: PanelWindow.Top
            alignment: PanelWindow.Fill
            thickness: modelData.height
            panelLayer: PanelWindow.LayerOverlay
            exclusiveZoneEnabled: false
            keyboardFocus: !_holdsQuestion ? PanelWindow.None : root._takesKeyboard ? PanelWindow.Exclusive : PanelWindow.OnDemand
            // The menu of a text field can be larger than its card, and a click beside it closes it.
            readonly property bool _hasFieldMenu: {
                const menu = Design.TextMenus.current as Design.FieldMenu;
                return asks && menu !== null && menu.Window.window === Window.window && menu.isOpen();
            }
            inputRegion: _hasFieldMenu ? [Qt.rect(0, 0, width, height)] : [_tasksRect, _questionRect].filter(area => area.width > 0)

            on_TasksRectChanged: Qt.callLater(_applyBlur)
            on_QuestionRectChanged: Qt.callLater(_applyBlur)
            on_IsBlurredChanged: Qt.callLater(_applyBlur)
            onAsksChanged: Qt.callLater(_focusQuestion)
            on_QuestionChanged: Qt.callLater(_focusQuestion)
            Window.onWindowChanged: {
                Qt.callLater(_applyBlur);
                Qt.callLater(_focusQuestion);
            }

            FileTasks {
                id: tasks

                objectName: "fileTasks"
                x: surface._tasksX()
                y: Appearance.bottom ? surface.height - surface._barSpace - height - Design.Metrics.space16 : surface._barSpace + Design.Metrics.space16
                tasks: surface.showsTasks ? DesktopFileTasks.tasks : []
                onStopped: id => DesktopFileTasks.stop(id)
                onRetried: (id, fileNames) => DesktopFileTasks.retry(id, fileNames)
                onDismissed: id => DesktopFileTasks.dismiss(id)
            }

            DesktopDialogCard {
                id: dialog

                objectName: "desktopDialog"
                x: Math.round((surface.width - width) / 2)
                y: Math.round((surface.height - height) / 2)
                number: surface.asks ? root._shown.number : 0
                onAnswered: root._noteAnswer(surface.Window.active)
                onFolderRequested: root._pickFolder()
                maximumHeight: surface.height - 2 * Design.Metrics.space32
                onCardChanged: Qt.callLater(surface._focusQuestion)
            }

            NameConflictDialog {
                id: question

                objectName: "nameConflict"
                x: Math.round((surface.width - width) / 2)
                y: Math.round((surface.height - height) / 2)
                visible: surface.asks && root._shown.what === "name"
                conflict: visible ? DesktopFileTasks.conflict : null
                onDesktop: DesktopFileTasks.conflictIsOnDesktop
                canReplace: conflict?.canReplace ?? false
                onSkipRequested: (number, forAll) => surface._answer(number, Files.Skip, forAll)
                onKeepBothRequested: (number, forAll) => surface._answer(number, Files.KeepBoth, forAll)
                onReplaceRequested: (number, forAll) => surface._answer(number, Files.Replace, forAll)
            }
        }
    }
}
